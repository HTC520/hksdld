#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <wrl.h>
#include <wrl/client.h>
#include "sdk/include/WebView2.h"
#include <cstdio>
#include <string>

using namespace Microsoft::WRL;

static void dbg(const char* s) {
    HANDLE h = CreateFileW(L"D:\\AI\\aramlab-lite\\data\\official.log", FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) { DWORD n; WriteFile(h, s, (DWORD)strlen(s), &n, nullptr); WriteFile(h, "\n", 1, &n, nullptr); CloseHandle(h); }
}
#define CHECK(hr) do { HRESULT _h=(hr); char b[256]; std::snprintf(b,sizeof(b),"%s line %d hr=0x%08x",#hr,__LINE__,(unsigned)_h); dbg(b); } while(0)

static HWND g_wnd;
static ComPtr<ICoreWebView2Controller> g_ctl;
static ComPtr<ICoreWebView2> g_wv;

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    WNDCLASSW wc{};
    wc.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT {
        if (m == WM_CLOSE) { PostQuitMessage(0); return 0; }
        return DefWindowProcW(h, m, w, l);
    };
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"OfficialWV";
    RegisterClassW(&wc);
    g_wnd = CreateWindowW(L"OfficialWV", L"OFFICIAL WEBVIEW2", WS_OVERLAPPEDWINDOW, 100, 100, 600, 400,
                          nullptr, nullptr, wc.hInstance, nullptr);
    ShowWindow(g_wnd, SW_SHOW);
    dbg("start");
    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, L"D:\\AI\\aramlab-lite\\data\\official-data", nullptr,
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [](HRESULT hr, ICoreWebView2Environment* env) -> HRESULT {
                char b[256]; std::snprintf(b, sizeof(b), "env cb hr=0x%08x", (unsigned)hr); dbg(b);
                if (FAILED(hr)) return S_OK;
                CHECK(env->CreateCoreWebView2Controller(g_wnd,
                    Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                        [](HRESULT hr, ICoreWebView2Controller* ctl) -> HRESULT {
                            char b[256]; std::snprintf(b, sizeof(b), "ctl cb hr=0x%08x", (unsigned)hr); dbg(b);
                            if (FAILED(hr)) return S_OK;
                            g_ctl = ctl;
                            CHECK(g_ctl->get_CoreWebView2(&g_wv));
                            RECT rc; GetClientRect(g_wnd, &rc);
                            CHECK(g_ctl->put_Bounds(rc));
                            CHECK(g_ctl->put_IsVisible(TRUE));
                            CHECK(g_wv->NavigateToString(L"<html><body style='background:#123'><h1 style='color:#fff'>HELLO OFFICIAL</h1></body></html>"));
                            return S_OK;
                        }).Get()));
                return S_OK;
            }).Get());
    CHECK(hr);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) DispatchMessageW(&m);
    CoUninitialize();
    return 0;
}
