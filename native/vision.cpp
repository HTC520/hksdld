#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "vision.h"
#include "http.h"
#include <algorithm>
#include <vector>
#include <cstdio>
#include <cmath>

static void (*g_visionLog)(const std::string&) = nullptr;
void setVisionLog(void (*fn)(const std::string&)) { g_visionLog = fn; }
static void vlog(const std::string& s) { if (g_visionLog) g_visionLog(s); }

static std::string narrow(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

// The vision script needs cv2 + onnxruntime + Pillow. The interpreter first on
// PATH is often a bare system Python without those packages, so prefer any
// bundled runtime that actually ships the dependencies.
static bool hasVisionDeps(const std::wstring& py) {
    size_t pos = py.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return false;
    std::wstring dir = py.substr(0, pos) + L"\\Lib\\site-packages\\";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"cv2*").c_str(), &fd);
    bool cv = h != INVALID_HANDLE_VALUE;
    if (cv) FindClose(h);
    if (!cv) return false;
    HANDLE h2 = FindFirstFileW((dir + L"onnxruntime*").c_str(), &fd);
    bool ort = h2 != INVALID_HANDLE_VALUE;
    if (ort) FindClose(h2);
    return ort;
}

// Resolve the Python interpreter to an absolute path: bundled runtimes with the
// vision dependencies first, then the normal PATH lookup as fallback.
static std::wstring resolvePython() {
    std::vector<std::wstring> candidates;
    wchar_t profile[MAX_PATH];
    DWORD pn = GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH);
    if (pn && pn < MAX_PATH) {
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((std::wstring(profile) +
            L"\\.workbuddy\\binaries\\python\\versions\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY && fd.cFileName[0] != L'.') {
                    std::wstring p = std::wstring(profile) +
                        L"\\.workbuddy\\binaries\\python\\versions\\" + fd.cFileName + L"\\python.exe";
                    if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES)
                        candidates.push_back(p);
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    for (const auto& p : candidates)
        if (hasVisionDeps(p)) return p;
    wchar_t buf[MAX_PATH];
    DWORD n = SearchPathW(nullptr, L"python.exe", nullptr, MAX_PATH, buf, nullptr);
    if (n && n < MAX_PATH) {
        std::wstring sys(buf);
        if (hasVisionDeps(sys)) return sys;
    }
    if (!candidates.empty()) return candidates[0];
    if (n && n < MAX_PATH) return std::wstring(buf);
    return L"python.exe";
}

static std::wstring processImageName(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return L"";
    wchar_t buf[MAX_PATH]; DWORD n = MAX_PATH;
    BOOL ok = QueryFullProcessImageNameW(h, 0, buf, &n);
    CloseHandle(h);
    if (!ok) return L"";
    std::wstring p(buf, n);
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? p : p.substr(s + 1);
}

bool VisionWorker::ensureStarted(const std::wstring& root) {
    if (hProc && WaitForSingleObject(hProc, 0) == WAIT_TIMEOUT) return true;
    stop();
    root_ = root;

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE childInR = nullptr, childOutW = nullptr;
    // CreatePipe(readEnd, writeEnd, ...). The child's stdin must be a read
    // handle and the parent's hIn a write handle; conversely the child's stdout
    // must be a write handle and the parent's hOut a read handle.
    if (!CreatePipe(&childInR, &hIn, &sa, 0)) return false;
    if (!CreatePipe(&hOut, &childOutW, &sa, 0)) { CloseHandle(hIn); CloseHandle(childInR); hIn = nullptr; return false; }
    SetHandleInformation(hIn, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(hOut, HANDLE_FLAG_INHERIT, 0);

    std::wstring script = root + L"\\src\\main\\vision.py";
    std::wstring py = resolvePython();
    std::wstring cmdline = L"\"" + py + L"\" -u \"" + script + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = childInR;
    si.hStdOutput = childOutW;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, &cmdline[0], nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW, nullptr, root.c_str(), &si, &pi);
    CloseHandle(childInR);
    CloseHandle(childOutW);
    if (!ok) {
        CloseHandle(hIn); CloseHandle(hOut); hIn = hOut = nullptr;
        vlog("vision worker CreateProcess failed err=" + std::to_string(GetLastError()) +
             " cmd=" + narrow(py));
        return false;
    }
    CloseHandle(pi.hThread);
    hProc = pi.hProcess;
    lastUsed = GetTickCount();
    vlog("vision worker started pid=" + std::to_string(pi.dwProcessId) +
         " py=" + narrow(py));
    return true;
}

J VisionWorker::request(const J& req, int timeoutMs) {
    if (!hProc || !hIn || !hOut) return J();
    std::string line = req.dump() + "\n";
    DWORD written = 0;
    if (!WriteFile(hIn, line.data(), (DWORD)line.size(), &written, nullptr)) {
        vlog("vision request WriteFile failed err=" + std::to_string(GetLastError()));
        stop();
        return J();
    }
    lastUsed = GetTickCount();
    std::string buf;
    DWORD start = GetTickCount();
    char tmp[8192];
    while (GetTickCount() - start < (DWORD)timeoutMs) {
        DWORD avail = 0;
        if (!PeekNamedPipe(hOut, nullptr, 0, nullptr, &avail, nullptr) || !avail) {
            if (WaitForSingleObject(hProc, 0) == WAIT_OBJECT_0) {
                vlog("vision worker exited while waiting for reply");
                stop();
                return J();
            }
            Sleep(15);
            continue;
        }
        DWORD got = 0;
        if (!ReadFile(hOut, tmp, std::min<DWORD>(avail, sizeof(tmp)), &got, nullptr) || !got) break;
        buf.append(tmp, got);
        size_t nl = buf.find('\n');
        if (nl != std::string::npos) {
            return J::parse(buf.substr(0, nl));
        }
    }
    vlog("vision request timeout " + std::to_string(timeoutMs) + "ms");
    return J();
}

bool VisionWorker::post(const J& req) {
    if (!hProc || !hIn) return false;
    std::string line = req.dump() + "\n";
    DWORD written = 0;
    if (!WriteFile(hIn, line.data(), (DWORD)line.size(), &written, nullptr)) {
        vlog("vision post WriteFile failed err=" + std::to_string(GetLastError()));
        stop();
        return false;
    }
    lastUsed = GetTickCount();
    return true;
}

bool VisionWorker::poll(J& out) {
    if (!hProc || !hOut) return false;
    DWORD avail = 0;
    if (!PeekNamedPipe(hOut, nullptr, 0, nullptr, &avail, nullptr)) { stop(); return false; }
    if (avail) {
        char tmp[8192];
        DWORD got = 0;
        if (!ReadFile(hOut, tmp, std::min<DWORD>(avail, sizeof(tmp)), &got, nullptr) || !got) {
            stop();
            return false;
        }
        rx_.append(tmp, got);
        size_t nl = rx_.find('\n');
        if (nl != std::string::npos) {
            out = J::parse(rx_.substr(0, nl));
            rx_.erase(0, nl + 1);
            return true;
        }
    } else if (WaitForSingleObject(hProc, 0) == WAIT_OBJECT_0) {
        vlog("vision worker exited while waiting for reply");
        stop();
        return false;
    }
    return false;
}

void VisionWorker::stop() {
    if (hProc) { TerminateProcess(hProc, 0); CloseHandle(hProc); hProc = nullptr; }
    if (hIn) { CloseHandle(hIn); hIn = nullptr; }
    if (hOut) { CloseHandle(hOut); hOut = nullptr; }
    rx_.clear();
}

struct GameFindCtx {
    HWND best = nullptr;
    std::string diag;
};

static BOOL CALLBACK findGameWindow(HWND h, LPARAM lp) {
    GameFindCtx* c = (GameFindCtx*)lp;
    if (!IsWindowVisible(h) || IsIconic(h)) return TRUE;
    wchar_t title[512];
    GetWindowTextW(h, title, 512);
    std::wstring t(title);
    wchar_t cls[256];
    GetClassNameW(h, cls, 256);
    RECT r;
    GetWindowRect(h, &r);
    int w = r.right - r.left, hh = r.bottom - r.top;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    std::wstring img = processImageName(pid);
    if (t.find(L"League of Legends") == std::wstring::npos &&
        img.find(L"League of Legends") == std::wstring::npos) return TRUE;
    c->diag += "{hwnd=" + std::to_string((uintptr_t)h) + " title=" + narrow(t) +
               " class=" + narrow(cls) + " pid=" + std::to_string(pid) +
               " img=" + narrow(img) + " size=" + std::to_string(w) + "x" + std::to_string(hh) + "} ";
    // The Tencent CN game window is "League of Legends (TM) Client" /
    // RiotWindowClass running League of Legends.exe, while the client UI window
    // is "League of Legends" / RCLIENT running LeagueClientUx.exe. Decide by
    // process image, never by the word "Client" in the title.
    bool isClient = (std::wstring(cls) == L"RCLIENT" ||
                     img.find(L"LeagueClient") != std::wstring::npos);
    bool isGame = (img.find(L"League of Legends") != std::wstring::npos && !isClient);
    if (isGame && w >= 400 && hh >= 300 && !c->best) c->best = h;
    return TRUE;
}

// Grab the game window straight from the desktop DC and store it as a 24/32bpp
// BMP. Doing this in-process (GDI) avoids the fragile Python screenshot helper,
// which can fail with an access error while a game is running fullscreen.
static bool captureWindowNative(const RECT& wr, const std::wstring& outPath) {
    int w = wr.right - wr.left, h = wr.bottom - wr.top;
    if (w < 400 || h < 300 || w > 7680 || h > 4320) return false;
    HDC screen = GetDC(nullptr);
    if (!screen) return false;
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;   // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!mem || !bmp || !bits) {
        if (bmp) DeleteObject(bmp);
        if (mem) DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        return false;
    }
    HGDIOBJ old = SelectObject(mem, bmp);
    BOOL ok = BitBlt(mem, 0, 0, w, h, screen, wr.left, wr.top, SRCCOPY | CAPTUREBLT);
    GdiFlush();
    // Reject all-black grabs (exclusive fullscreen hand-off) so the caller can
    // fall back to the Python helper.
    long long lit = 0;
    if (ok) {
        const unsigned char* px = (const unsigned char*)bits;
        int step = std::max(1, (w * h) / 4000);
        for (int i = 0; i < w * h; i += step) {
            if (px[i * 4] | px[i * 4 + 1] | px[i * 4 + 2]) ++lit;
        }
    }
    bool saved = false;
    if (ok && lit > 20) {
        BITMAPFILEHEADER fh{};
        BITMAPINFOHEADER ih{};
        ih.biSize = sizeof(BITMAPINFOHEADER);
        ih.biWidth = w;
        ih.biHeight = h;          // bottom-up file layout
        ih.biPlanes = 1;
        ih.biBitCount = 32;
        ih.biCompression = BI_RGB;
        ih.biSizeImage = (DWORD)(w * h * 4);
        fh.bfType = 0x4D42;       // 'BM'
        fh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
        fh.bfSize = fh.bfOffBits + ih.biSizeImage;
        FILE* f = nullptr;
        if (_wfopen_s(&f, outPath.c_str(), L"wb") == 0 && f) {
            fwrite(&fh, sizeof(fh), 1, f);
            fwrite(&ih, sizeof(ih), 1, f);
            const unsigned char* px = (const unsigned char*)bits;
            size_t stride = (size_t)w * 4;
            for (int row = h - 1; row >= 0; --row)
                fwrite(px + (size_t)row * stride, stride, 1, f);
            saved = true;
            fclose(f);
        }
    }
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    if (!saved) DeleteFileW(outPath.c_str());
    return saved;
}

bool captureGameWindow(const std::wstring& root, const std::wstring& outPath,
                       HWND* gameHwndOut, int* originX, int* originY) {
    HWND game = findGameWindowHandle();
    if (!game) {
        vlog("vision capture: no visible game window");
        return false;
    }
    if (gameHwndOut) *gameHwndOut = game;
    RECT wr;
    GetWindowRect(game, &wr);
    if (originX) *originX = wr.left;
    if (originY) *originY = wr.top;

    DeleteFileW(outPath.c_str());   // never accept a stale capture

    // 1) Native GDI capture (no subprocess). Works for windowed/borderless games.
    if (captureWindowNative(wr, outPath)) return true;

    vlog("vision capture: native grab empty, falling back to capture.py");
    std::wstring cap = root + L"\\src\\main\\capture.py";
    std::wstring py = resolvePython();
    std::wstring cmd = L"\"" + py + L"\" -u \"" + cap + L"\" \"" + outPath +
                       L"\" --hwnd " + std::to_wstring((uintptr_t)game);
    STARTUPINFOW si{}; si.cb = sizeof(si); si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, root.c_str(), &si, &pi)) {
        vlog("vision capture: CreateProcess failed err=" + std::to_string(GetLastError()));
        return false;
    }
    WaitForSingleObject(pi.hProcess, 6000);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    bool ok = GetFileAttributesExW(outPath.c_str(), GetFileExInfoStandard, &fad) &&
              fad.nFileSizeLow > 1024;
    static HWND lastLogged = nullptr;
    if (!ok || lastLogged != game) {
        lastLogged = game;
        vlog("vision capture ok=" + std::to_string(ok) + " hwnd=" + std::to_string((uintptr_t)game) +
             " origin=" + std::to_string(wr.left) + "," + std::to_string(wr.top) +
             " size=" + std::to_string(wr.right - wr.left) + "x" + std::to_string(wr.bottom - wr.top) +
             " exit=" + std::to_string(code) + " bytes=" +
             std::to_string(ok ? fad.nFileSizeLow : 0));
    }
    return ok;
}

HWND findGameWindowHandle() {
    GameFindCtx ctx;
    EnumWindows(findGameWindow, (LPARAM)&ctx);
    if (!ctx.best && !ctx.diag.empty()) {
        static std::string lastDiag;
        if (ctx.diag != lastDiag) {
            lastDiag = ctx.diag;
            vlog("vision capture: no visible game window; lol-candidates=" + ctx.diag);
        }
    }
    return ctx.best;
}

bool captureCardFingerprint(HWND game, std::vector<unsigned char>& out) {
    if (!game || IsIconic(game)) return false;
    RECT r;
    if (!GetWindowRect(game, &r)) return false;
    int w = r.right - r.left, h = r.bottom - r.top;
    if (w < 400 || h < 300) return false;

    // Only the upper part of the three card slots (icon + name). The rating
    // badges sit at each card's bottom-right corner, so excluding that strip
    // prevents the overlay itself from triggering another recognition.
    int sx = r.left + (int)(w * 0.22), sy = r.top + (int)(h * 0.16);
    int sw = (int)(w * 0.56), sh = (int)(h * 0.30);
    const int FW = 48, FH = 24;

    HDC screen = GetDC(nullptr);
    if (!screen) return false;
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = FW;
    bi.bmiHeader.biHeight = -FH;   // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!mem || !bmp || !bits) {
        if (bmp) DeleteObject(bmp);
        if (mem) DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        return false;
    }
    HGDIOBJ old = SelectObject(mem, bmp);
    SetStretchBltMode(mem, COLORONCOLOR);
    BOOL ok = StretchBlt(mem, 0, 0, FW, FH, screen, sx, sy, sw, sh, SRCCOPY);
    out.assign(FW * FH, 0);
    if (ok) {
        const unsigned char* px = (const unsigned char*)bits;
        for (int i = 0; i < FW * FH; ++i) {
            unsigned b = px[i * 4], g = px[i * 4 + 1], rr = px[i * 4 + 2];
            out[i] = (unsigned char)((rr * 30 + g * 59 + b * 11) / 100);
        }
    }
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return ok ? true : false;
}

// Three title strips calibrated from the original native UI at 1920x1080.
// (YOLO boxes on the live three-card capture: x=470/812/1154, y=209..687;
//  the augment name sits at y=425..454, i.e. x+25, y+216, 249x29.)
// Slightly taller ROI (44px) tolerates small DPI / window-origin differences.
static const int kRoiX[3] = { 495, 837, 1179 };
static const int kRoiY = 418, kRoiW = 249, kRoiH = 44;

bool captureTitleProbe(HWND game, TitleProbe& out) {
    out.valid = false;
    if (!game || IsIconic(game)) return false;
    RECT r;
    if (!GetWindowRect(game, &r)) return false;
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    if (sw < 400 || sh < 300) return false;
    float sx = (float)sw / 1920.0f, sy = (float)sh / 1080.0f;
    const int TW = TitleProbe::SW, TH = TitleProbe::SH;

    HDC screen = GetDC(nullptr);
    if (!screen) return false;
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = TW;
    bi.bmiHeader.biHeight = -TH;   // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!mem || !bmp || !bits) {
        if (bmp) DeleteObject(bmp);
        if (mem) DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        return false;
    }
    HGDIOBJ old = SelectObject(mem, bmp);
    SetStretchBltMode(mem, COLORONCOLOR);
    bool ok = true;
    for (int i = 0; i < TitleProbe::SLOT && ok; ++i) {
        int x = r.left + (int)(kRoiX[i] * sx);
        int y = r.top + (int)(kRoiY * sy);
        int w = (int)(kRoiW * sx), h = (int)(kRoiH * sy);
        ok = StretchBlt(mem, 0, 0, TW, TH, screen, x, y, w, h, SRCCOPY) ? true : false;
        if (!ok) break;
        const unsigned char* px = (const unsigned char*)bits;
        int dark = 0;
        for (int k = 0; k < TW * TH; ++k) {
            // Same luma weights as the reference locator (r*29+g*150+b*77)>>8.
            int g = (px[k * 4 + 2] * 29 + px[k * 4 + 1] * 150 + px[k * 4] * 77) >> 8;
            out.sig[i][k] = (unsigned char)g;
            if (g < 70) ++dark;
        }
        out.dark[i] = dark * 100 / (TW * TH);
    }
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    out.valid = ok;
    return ok;
}
