#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#define CALL __stdcall
#include <cstdio>
#include <string>

static void dbg(const char* s) {
    HANDLE h = CreateFileW(L"D:\\AI\\aramlab-lite\\data\\minwebview.log", FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) { DWORD n; WriteFile(h, s, (DWORD)strlen(s), &n, nullptr); WriteFile(h, "\n", 1, &n, nullptr); CloseHandle(h); }
}
typedef HRESULT(CALL* CreateEnvFn)(PCWSTR, PCWSTR, void*, void*);

struct H {
    void** vt; ULONG ref;
    static HRESULT CALL qi(void* s, REFIID, void** p) { *p = s; return ++((H*)s)->ref; }
    static ULONG CALL addref(void* s) { return ++((H*)s)->ref; }
    static ULONG CALL release(void* s) { return --((H*)s)->ref; }
};
struct EH : H { static void** tbl; static HRESULT CALL inv(void* s, HRESULT hr, void* env); };
struct CH : H { static void** tbl; static HRESULT CALL inv(void* s, HRESULT hr, void* ctl); };
void** mk(void* fn) { void** t = new void*[4]; t[0]=(void*)H::qi; t[1]=(void*)H::addref; t[2]=(void*)H::release; t[3]=fn; return t; }
void** EH::tbl = mk((void*)EH::inv);
void** CH::tbl = mk((void*)CH::inv);

static HWND g_wnd;
typedef HRESULT(CALL* FnCreateCtl)(void*, HWND, void*);
typedef HRESULT(CALL* FnGetWV)(void*, void**);
typedef HRESULT(CALL* FnPutBounds)(void*, RECT);
typedef HRESULT(CALL* FnPutVisible)(void*, BOOL);
typedef HRESULT(CALL* FnNavStr)(void*, LPCWSTR);
typedef HRESULT(CALL* FnVerStr)(void*, LPCWSTR*);
typedef HRESULT(CALL* FnAddProcFailed)(void*, void*, __int64*);
typedef HRESULT(CALL* FnAddNavCompleted)(void*, void*, __int64*);
typedef HRESULT(CALL* FnExecScript)(void*, LPCWSTR, void*);

struct PH : H { static void** tbl; static HRESULT CALL inv(void* s, void* sender, void* args); };
struct NH : H { static void** tbl; static HRESULT CALL inv(void* s, void* sender, void* args); };
void** ptbl = mk((void*)PH::inv);
void** ntbl = mk((void*)NH::inv);
HRESULT CALL PH::inv(void*, void*, void* args) {
    char b[256]; std::snprintf(b, sizeof(b), "PROCESS FAILED args=%p", args); dbg(b);
    return S_OK;
}
HRESULT CALL NH::inv(void*, void*, void* args) {
    char b[256]; std::snprintf(b, sizeof(b), "NAV COMPLETED args=%p", args); dbg(b);
    return S_OK;
}
HRESULT CALL EH::inv(void*, HRESULT hr, void* env) {
    char b[128]; std::snprintf(b, sizeof(b), "env hr=0x%08x p=%p", (unsigned)hr, env); dbg(b);
    if (FAILED(hr)) return S_OK;
    LPCWSTR ver = nullptr;
    ((FnVerStr)(*(void***)env)[5])(env, &ver);
    char vb[256]; std::snprintf(vb, sizeof(vb), "runtime=%ls", ver ? ver : L"(null)"); dbg(vb);
    H::addref(env);
    H* h = new CH(); h->vt = CH::tbl; h->ref = 1;
    HRESULT r = ((FnCreateCtl)(*(void***)env)[3])(env, g_wnd, h);
    std::snprintf(b, sizeof(b), "createCtl hr=0x%08x", (unsigned)r); dbg(b);
    return S_OK;
}
HRESULT CALL CH::inv(void*, HRESULT hr, void* ctl) {
    char b[128]; std::snprintf(b, sizeof(b), "ctl hr=0x%08x p=%p", (unsigned)hr, ctl); dbg(b);
    if (FAILED(hr)) return S_OK;
    void* wv = nullptr;
    HRESULT h1 = ((FnGetWV)(*(void***)ctl)[25])(ctl, &wv);
    if (SUCCEEDED(h1) && wv) { H::addref(ctl); H::addref(wv); }
    RECT rc; GetClientRect(g_wnd, &rc);
    HRESULT h2 = ((FnPutBounds)(*(void***)ctl)[6])(ctl, rc);
    HRESULT h3 = ((FnPutVisible)(*(void***)ctl)[4])(ctl, TRUE);
    __int64 tk = 0;
    PH* ph = new PH(); ph->vt = ptbl; ph->ref = 1;
    HRESULT hp = ((FnAddProcFailed)(*(void***)wv)[25])(wv, ph, &tk);
    NH* nh = new NH(); nh->vt = ntbl; nh->ref = 1;
    HRESULT hn = ((FnAddNavCompleted)(*(void***)wv)[15])(wv, nh, &tk);
    HRESULT r = ((FnNavStr)(*(void***)wv)[6])(wv, L"<html><body style='background:#123'><h1 style='color:#fff'>HELLO NATIVE</h1></body></html>");
    std::snprintf(b, sizeof(b), "getWV=0x%08x bounds=0x%08x vis=0x%08x procFailed=0x%08x navDone=0x%08x navToString=0x%08x wv=%p",
                  (unsigned)h1, (unsigned)h2, (unsigned)h3, (unsigned)hp, (unsigned)hn, (unsigned)r, wv); dbg(b);
    return S_OK;
}
LRESULT CALLBACK WP(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_CLOSE) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, w, l);
}
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    WNDCLASSW wc{}; wc.lpfnWndProc = WP; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"MinWV";
    RegisterClassW(&wc);
    g_wnd = CreateWindowW(L"MinWV", L"MIN WEBVIEW2", WS_OVERLAPPEDWINDOW, 100, 100, 600, 400, nullptr, nullptr, wc.hInstance, nullptr);
    ShowWindow(g_wnd, SW_SHOW);
    HMODULE mod = LoadLibraryW(L"WebView2Loader.dll");
    dbg(mod ? "loader ok" : "loader fail");
    auto fn = (CreateEnvFn)GetProcAddress(mod, "CreateCoreWebView2EnvironmentWithOptions");
    H* eh = new EH(); eh->vt = EH::tbl; eh->ref = 1;
    HRESULT r = fn(L"C:\\Program Files (x86)\\Microsoft\\EdgeWebView\\Application\\159.0.4402.72",
                   L"D:\\AI\\aramlab-lite\\data\\minwv-data3", nullptr, eh);
    char b[128]; std::snprintf(b, sizeof(b), "createEnv hr=0x%08x", (unsigned)r); dbg(b);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) DispatchMessageW(&m);
    return 0;
}
