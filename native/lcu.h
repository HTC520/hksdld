#pragma once
#include <windows.h>
#include <winternl.h>
#include <tlhelp32.h>
#include <shlobj.h>
#include <wbemcli.h>
#include <vector>
#include <string>
#include "http.h"
#pragma comment(lib, "wbemuuid.lib")

struct LcuCred {
    int port = 0;
    std::string token; // "riot:<password>" base64
    bool valid() const { return port > 0 && !token.empty(); }
};

inline std::string base64Encode(const std::string& in) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    int i = 0;
    while (i < (int)in.size()) {
        unsigned a = (unsigned char)in[i++];
        bool hasB = i < (int)in.size();
        unsigned b = hasB ? (unsigned char)in[i++] : 0;
        bool hasC = i < (int)in.size();
        unsigned c = hasC ? (unsigned char)in[i++] : 0;
        out += tbl[a >> 2];
        out += tbl[((a & 3) << 4) | (b >> 4)];
        out += hasB ? tbl[((b & 15) << 2) | (c >> 6)] : '=';
        out += hasC ? tbl[c & 63] : '=';
    }
    return out;
}

// Read another process's Unicode command line via PEB (works when privilege matches).
inline std::wstring readProcessCommandLine(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!h) return L"";
    typedef NTSTATUS(NTAPI* PFN_NtQueryInformationProcess)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    PFN_NtQueryInformationProcess pNt = (PFN_NtQueryInformationProcess)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess");
    struct PEB_BASIC { BYTE Reserved1[2]; BYTE BeingDebugged; BYTE Reserved2[1]; PVOID Reserved3[2]; PVOID Ldr; PVOID ProcessParameters; };
    struct RTL_USER_PROCESS_PARAMETERS { BYTE Reserved1[16]; PVOID Reserved2[10]; UNICODE_STRING ImagePathName; UNICODE_STRING CommandLine; };
    std::wstring cmd;
    if (pNt) {
        PEB_BASIC peb{}; ULONG ret = 0;
        if (pNt(h, 0, &peb, sizeof(peb), &ret) == 0 && peb.ProcessParameters) {
            RTL_USER_PROCESS_PARAMETERS params{};
            if (ReadProcessMemory(h, peb.ProcessParameters, &params, sizeof(params), nullptr) && params.CommandLine.Length) {
                std::vector<wchar_t> buf(params.CommandLine.Length / sizeof(wchar_t) + 1, 0);
                if (ReadProcessMemory(h, params.CommandLine.Buffer, buf.data(), params.CommandLine.Length, nullptr))
                    cmd.assign(buf.data());
            }
        }
    }
    CloseHandle(h);
    return cmd;
}

inline std::string extractArg(const std::wstring& cmd, const std::string& key) {
    std::wstring wkey = toWide(key);
    size_t pos = cmd.find(wkey);
    if (pos == std::wstring::npos) return "";
    pos += wkey.size();
    size_t end = pos;
    while (end < cmd.size() && cmd[end] != L' ' && cmd[end] != L'"' && cmd[end] != L'\t') ++end;
    return toUtf8(cmd.substr(pos, end - pos));
}

// WMI Win32_Process.CommandLine: works when direct PEB ReadProcessMemory is blocked
// (sandboxed / protected processes / Tencent LCU without lockfile).
inline std::wstring readProcessCommandLineWmi(const wchar_t* processName) {
    std::wstring cmd;
    IWbemLocator* loc = nullptr;
    IWbemServices* svc = nullptr;
    IEnumWbemClassObject* en = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&loc)))) return cmd;
    BSTR ns = SysAllocString(L"ROOT\\CIMV2");
    if (ns && SUCCEEDED(loc->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &svc))) {
        CoSetProxyBlanket(svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                          RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
        std::wstring q = L"SELECT CommandLine FROM Win32_Process WHERE Name='";
        q += processName;
        q += L"'";
        BSTR qs = SysAllocString(q.c_str());
        BSTR ql = SysAllocString(L"WQL");
        if (qs && ql && SUCCEEDED(svc->ExecQuery(ql, qs,
                WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &en))) {
            IWbemClassObject* obj = nullptr;
            ULONG ret = 0;
            while (SUCCEEDED(en->Next(WBEM_INFINITE, 1, &obj, &ret)) && ret && obj) {
                VARIANT v; VariantInit(&v);
                if (SUCCEEDED(obj->Get(L"CommandLine", 0, &v, nullptr, nullptr)) &&
                    v.vt == VT_BSTR && v.bstrVal) {
                    std::wstring c = v.bstrVal;
                    if (!extractArg(c, "--app-port=").empty() &&
                        !extractArg(c, "--remoting-auth-token=").empty()) {
                        cmd = c;
                        VariantClear(&v);
                        obj->Release();
                        break;
                    }
                }
                VariantClear(&v);
                obj->Release();
            }
        }
        if (qs) SysFreeString(qs);
        if (ql) SysFreeString(ql);
    }
    if (ns) SysFreeString(ns);
    if (en) en->Release();
    if (svc) svc->Release();
    if (loc) loc->Release();
    return cmd;
}

inline LcuCred credFromCommandLine(const std::wstring& cmd) {
    LcuCred cred;
    std::string port = extractArg(cmd, "--app-port=");
    std::string tok = extractArg(cmd, "--remoting-auth-token=");
    if (!port.empty() && !tok.empty()) {
        cred.port = atoi(port.c_str());
        cred.token = base64Encode("riot:" + tok);
    }
    return cred;
}

inline LcuCred discoverLcu() {
    LcuCred cred;
    // 1) LeagueClientUx.exe command line via PEB (fast, no COM)
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{}; pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                std::wstring exe = pe.szExeFile;
                for (auto& c : exe) c = (wchar_t)towlower(c);
                if (exe == L"leagueclientux.exe" || exe == L"leagueclient.exe") {
                    cred = credFromCommandLine(readProcessCommandLine(pe.th32ProcessID));
                    if (cred.valid()) { CloseHandle(snap); return cred; }
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }
    // 1b) WMI fallback (Tencent LCU has no lockfile; PEB may be blocked)
    cred = credFromCommandLine(readProcessCommandLineWmi(L"LeagueClientUx.exe"));
    if (cred.valid()) return cred;
    cred = credFromCommandLine(readProcessCommandLineWmi(L"LeagueClient.exe"));
    if (cred.valid()) return cred;
    // 2) lockfile candidates
    wchar_t localAppData[MAX_PATH];
    if (SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localAppData) == S_OK) {
        std::vector<std::wstring> files = {
            std::wstring(localAppData) + L"\\Riot Games\\Riot Client\\Config\\local.lock",
            std::wstring(localAppData) + L"\\Riot Games\\League of Legends\\LeagueClient.lockfile",
        };
        for (const auto& f : files) {
            std::string raw = readAllText(f);
            if (raw.empty()) continue;
            size_t p1 = raw.find(':'), p2 = raw.find(':', p1 + 1), p3 = raw.find(':', p2 + 1);
            if (p1 == std::string::npos || p2 == std::string::npos || p3 == std::string::npos) continue;
            std::string port = raw.substr(p2 + 1, p3 - p2 - 1);
            std::string pass = raw.substr(p3 + 1);
            while (!pass.empty() && (pass.back() == '\r' || pass.back() == '\n')) pass.pop_back();
            if (!port.empty() && !pass.empty()) {
                cred.port = atoi(port.c_str());
                cred.token = base64Encode("riot:" + pass);
                if (cred.valid()) return cred;
            }
        }
    }
    return cred;
}
