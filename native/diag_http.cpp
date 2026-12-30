#include <windows.h>
#include <winhttp.h>
#include <cstdio>
#include <string>
#include "http.h"
#include "lcu.h"
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "wbemuuid.lib")

static void CALLBACK statusCb(HINTERNET h, DWORD_PTR ctx, DWORD status, LPVOID info, DWORD len) {
    if (status == WINHTTP_CALLBACK_STATUS_SECURE_FAILURE) {
        printf("SECURE_FAILURE reason=0x%lx\n", info ? (unsigned long)*(DWORD*)info : 0UL);
        DWORD f = SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
                  SECURITY_FLAG_IGNORE_UNKNOWN_CA | 0x00000020;
        printf("cb setFlags=%lu err=%lu\n", WinHttpSetOption(h, WINHTTP_OPTION_SECURITY_FLAGS, &f, sizeof(f)), GetLastError());
    } else if (status == WINHTTP_CALLBACK_STATUS_SENDING_REQUEST) {
        printf("cb sending\n");
    }
}

int main() {
    // discover token via WMI-equivalent passed on command line for this diagnostic
    const wchar_t* tok = L"cmlvdDpienh4UEdnQ1pCRzN1VWtCRUlOVHZR";
    HINTERNET s = WinHttpOpen(L"diag/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0);
    printf("open=%p err=%lu\n", s, GetLastError());
    DWORD flags = SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
             SECURITY_FLAG_IGNORE_UNKNOWN_CA;
    printf("flags=%x\n", flags);
    HINTERNET c = WinHttpConnect(s, L"127.0.0.1", 54051, 0);
    printf("connect=%p err=%lu\n", c, GetLastError());
    HINTERNET r = WinHttpOpenRequest(c, L"GET", L"/lol-gameflow/v1/gameflow-phase", nullptr,
                                     nullptr, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    printf("openReq=%p err=%lu\n", r, GetLastError());
    WinHttpSetStatusCallback(r, statusCb, WINHTTP_CALLBACK_FLAG_SECURE_FAILURE | WINHTTP_CALLBACK_FLAG_SEND_REQUEST, 0);
    printf("setReqFlags=%lu err=%lu\n", WinHttpSetOption(r, WINHTTP_OPTION_SECURITY_FLAGS, &flags, sizeof(flags)), GetLastError());
    std::wstring auth = L"Authorization: Basic ";
    auth += tok;
    printf("auth=%lu err=%lu\n", WinHttpAddRequestHeaders(r, auth.c_str(), -1, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE), GetLastError());
    BOOL ok1 = WinHttpSendRequest(r, nullptr, 0, nullptr, 0, 0, 0);
    printf("send=%lu err=%lu\n", ok1, GetLastError());
    BOOL ok2 = WinHttpReceiveResponse(r, nullptr);
    printf("recv=%lu err=%lu\n", ok2, GetLastError());
    DWORD st = 0, sz = sizeof(st);
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &st, &sz, WINHTTP_NO_HEADER_INDEX);
    printf("status=%lu\n", st);
    DWORD av = 0;
    while (WinHttpQueryDataAvailable(r, &av) && av) {
        std::string b(av, 0); DWORD got = 0;
        WinHttpReadData(r, &b[0], av, &got);
        printf("body=%.*s\n", (int)got, b.data());
    }
    WinHttpCloseHandle(r); WinHttpCloseHandle(c); WinHttpCloseHandle(s);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    LcuCred cred = discoverLcu();
    printf("discovered port=%d token=%s\n", cred.port, cred.token.c_str());
    HttpReply rep = lcuGet(cred.token, cred.port, "/lol-gameflow/v1/gameflow-phase", 800);
    printf("lcuGet status=%d body=%s err=%lu\n", rep.status, rep.body.c_str(), GetLastError());
    return 0;
}
