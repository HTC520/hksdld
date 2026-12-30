#include "webui.h"
#include "http.h"
#include <algorithm>
#include <cstdio>

// vtable indices verified against WebView2.h (SDK 1.0.4191.47)
static constexpr int ENV_CREATE_CONTROLLER = 3;
static constexpr int CTL_PUT_IS_VISIBLE = 4;
static constexpr int CTL_PUT_BOUNDS = 6;
static constexpr int CTL_GET_WEBVIEW = 25;
static constexpr int WV_GET_SETTINGS = 3;
static constexpr int WV_NAVIGATE = 5;
static constexpr int WV_ADD_SCRIPT_ON_DOC = 27;
static constexpr int WV_EXECUTE_SCRIPT = 29;
static constexpr int WV_ADD_WEB_MESSAGE = 34;
static constexpr int SET_PUT_SCRIPT_ENABLED = 4;
static constexpr int SET_PUT_WEBMESSAGE_ENABLED = 6;
static constexpr int MSG_TRY_GET_STRING = 5;

static void dbg(const char* s) {
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    std::wstring path(p);
    size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return;
    path = path.substr(0, pos) + L"\\data\\webview2.log";
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD n = 0;
        WriteFile(h, s, (DWORD)strlen(s), &n, nullptr);
        WriteFile(h, "\n", 1, &n, nullptr);
        CloseHandle(h);
    }
}

typedef HRESULT(STDMETHODCALLTYPE* CreateEnvFn)(PCWSTR, PCWSTR, void*, void*);

template <typename Fn, typename... Args>
static HRESULT vtCall(void* iface, int idx, Args... args) {
    if (!iface) return E_POINTER;
    void** tbl = *(void***)iface;
    return ((Fn*)tbl[idx])(iface, args...);
}

struct ComHandler {
    void** vt;
    ULONG ref;
    static HRESULT STDMETHODCALLTYPE qi(void* self, REFIID, void** ppv) {
        *ppv = self;
        ((ComHandler*)self)->ref++;
        return S_OK; // accept any IID from the WebView2 runtime
    }
    static ULONG STDMETHODCALLTYPE addref(void* self) { return ++((ComHandler*)self)->ref; }
    static ULONG STDMETHODCALLTYPE release(void* self) {
        ComHandler* h = (ComHandler*)self;
        ULONG r = --h->ref;
        if (r == 0) delete h;
        return r;
    }
    static void init(ComHandler* h, void** table) { h->vt = table; h->ref = 1; }
};

struct EnvHandler : ComHandler {
    WebUiHost* host;
    static void** buildTable();
    static HRESULT STDMETHODCALLTYPE invoke(void* self, HRESULT hr, void* env);
};
struct CtlHandler : ComHandler {
    WebUiHost* host;
    static void** buildTable();
    static HRESULT STDMETHODCALLTYPE invoke(void* self, HRESULT hr, void* ctl);
};
struct MsgHandler : ComHandler {
    WebUiHost* host;
    static void** buildTable();
    static HRESULT STDMETHODCALLTYPE invoke(void* self, void* sender, void* args);
};
struct ScriptHandler : ComHandler {
    static void** buildTable();
    static HRESULT STDMETHODCALLTYPE invoke(void* self, HRESULT hr, void* result);
};
struct NavHandler : ComHandler {
    WebUiHost* host;
    static void** buildTable();
    static HRESULT STDMETHODCALLTYPE invoke(void* self, void* sender, HRESULT hr, void* args);
};

static void** makeTable(void* invokeFn) {
    static void** tables[16];
    static int n = 0;
    void** t = new void*[4];
    t[0] = (void*)ComHandler::qi;
    t[1] = (void*)ComHandler::addref;
    t[2] = (void*)ComHandler::release;
    t[3] = invokeFn;
    tables[n++] = t;
    return t;
}

void** EnvHandler::buildTable() { return makeTable((void*)&EnvHandler::invoke); }
void** CtlHandler::buildTable() { return makeTable((void*)&CtlHandler::invoke); }
void** MsgHandler::buildTable() { return makeTable((void*)&MsgHandler::invoke); }
void** ScriptHandler::buildTable() { return makeTable((void*)&ScriptHandler::invoke); }
void** NavHandler::buildTable() { return makeTable((void*)&NavHandler::invoke); }
HRESULT STDMETHODCALLTYPE ScriptHandler::invoke(void*, HRESULT hr, void* result) {
    char buf[512];
    std::snprintf(buf, sizeof(buf), "scriptDone hr=0x%08x result=%s", (unsigned)hr,
                  result ? toUtf8((const wchar_t*)result).c_str() : "(null)");
    dbg(buf);
    return S_OK;
}
HRESULT STDMETHODCALLTYPE NavHandler::invoke(void* self, void*, HRESULT hr, void*) {
    char buf[128];
    std::snprintf(buf, sizeof(buf), "navCompleted hr=0x%08x", (unsigned)hr);
    dbg(buf);
    ((NavHandler*)self)->host->probe();
    return S_OK;
}

HRESULT STDMETHODCALLTYPE EnvHandler::invoke(void* self, HRESULT hr, void* env) {
    EnvHandler* h = (EnvHandler*)self;
    h->host->onEnvironment(hr, env);
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CtlHandler::invoke(void* self, HRESULT hr, void* ctl) {
    CtlHandler* h = (CtlHandler*)self;
    h->host->onController(hr, ctl);
    return S_OK;
}
HRESULT STDMETHODCALLTYPE MsgHandler::invoke(void* self, void*, void* args) {
    MsgHandler* h = (MsgHandler*)self;
    h->host->onWebMessage(args);
    return S_OK;
}

WebUiHost::~WebUiHost() {
    if (webview_) ((ComHandler*)webview_)->release(webview_);
    if (controller_) ((ComHandler*)controller_)->release(controller_);
    if (env_) ((ComHandler*)env_)->release(env_);
    if (loader_) FreeLibrary(loader_);
}

bool WebUiHost::init(HWND mainWnd, const std::wstring& root) {
    mainWnd_ = mainWnd;
    root_ = root;
    wchar_t sysDir[MAX_PATH];
    GetSystemDirectoryW(sysDir, MAX_PATH);
    std::wstring loaderPath = std::wstring(sysDir) + L"\\WebView2Loader.dll";
    if (GetFileAttributesW(loaderPath.c_str()) == INVALID_FILE_ATTRIBUTES)
        loaderPath = root + L"\\WebView2Loader.dll";
    loader_ = LoadLibraryW(loaderPath.c_str());
    dbg(loader_ ? "loader ok" : "loader failed");
    if (!loader_) return false;
    CreateEnvFn createEnv = (CreateEnvFn)GetProcAddress(loader_, "CreateCoreWebView2EnvironmentWithOptions");
    char buf[256];
    std::snprintf(buf, sizeof(buf), "createEnv=%p", (void*)createEnv);
    dbg(buf);
    if (!createEnv) return false;
    EnvHandler* h = new EnvHandler();
    EnvHandler::init(h, EnvHandler::buildTable());
    h->host = this;
    std::wstring udf = root + L"\\data\\webview2-data";
    std::wstring browserDir = L"C:\\Program Files (x86)\\Microsoft\\EdgeWebView\\Application\\159.0.4402.78";
    const wchar_t* bdir = (GetFileAttributesW((browserDir + L"\\EBWebView").c_str()) != INVALID_FILE_ATTRIBUTES)
        ? browserDir.c_str() : nullptr;
    HRESULT hr = createEnv(bdir, udf.c_str(), nullptr, h);
    std::snprintf(buf, sizeof(buf), "createEnv hr=0x%08x bdir=%d", (unsigned)hr, bdir ? 1 : 0);
    dbg(buf);
    if (FAILED(hr)) { h->release(h); return false; }
    return true;
}

void WebUiHost::onEnvironment(HRESULT hr, void* env) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "onEnvironment hr=0x%08x env=%p", (unsigned)hr, env);
    dbg(buf);
    if (FAILED(hr) || !env) return;
    env_ = env;
    ((ComHandler*)env_)->addref(env_);
    CtlHandler* h = new CtlHandler();
    CtlHandler::init(h, CtlHandler::buildTable());
    h->host = this;
    HRESULT chr = vtCall<HRESULT(STDMETHODCALLTYPE)(void*, HWND, void*)>(env_, ENV_CREATE_CONTROLLER, mainWnd_, h);
    std::snprintf(buf, sizeof(buf), "createController hr=0x%08x", (unsigned)chr);
    dbg(buf);
}

void WebUiHost::onController(HRESULT hr, void* ctl) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "onController hr=0x%08x ctl=%p", (unsigned)hr, ctl);
    dbg(buf);
    if (FAILED(hr) || !ctl) return;
    controller_ = ctl;
    ((ComHandler*)controller_)->addref(controller_);
    vtCall<HRESULT(STDMETHODCALLTYPE)(void*, void**)>(controller_, CTL_GET_WEBVIEW, &webview_);
    if (webview_) ((ComHandler*)webview_)->addref(webview_);
    std::snprintf(buf, sizeof(buf), "webview=%p", webview_); dbg(buf);
    void* settings = nullptr;
    if (SUCCEEDED(vtCall<HRESULT(STDMETHODCALLTYPE)(void*, void**)>(webview_, WV_GET_SETTINGS, &settings)) && settings) {
        vtCall<HRESULT(STDMETHODCALLTYPE)(void*, BOOL)>(settings, SET_PUT_SCRIPT_ENABLED, TRUE);
        vtCall<HRESULT(STDMETHODCALLTYPE)(void*, BOOL)>(settings, SET_PUT_WEBMESSAGE_ENABLED, TRUE);
    }
    MsgHandler* mh = new MsgHandler();
    MsgHandler::init(mh, MsgHandler::buildTable());
    mh->host = this;
    __int64 token = 0;
    HRESULT mhr = vtCall<HRESULT(STDMETHODCALLTYPE)(void*, void*, __int64*)>(webview_, WV_ADD_WEB_MESSAGE, mh, &token);
    char mbuf[128]; std::snprintf(mbuf, sizeof(mbuf), "addWebMessage hr=0x%08x", (unsigned)mhr); dbg(mbuf);
    NavHandler* nh = new NavHandler();
    NavHandler::init(nh, NavHandler::buildTable());
    nh->host = this;
    vtCall<HRESULT(STDMETHODCALLTYPE)(void*, void*, __int64*)>(webview_, 15, nh, &token);
    injectBridge();
    resize();
    HRESULT vhr = vtCall<HRESULT(STDMETHODCALLTYPE)(void*, BOOL)>(controller_, CTL_PUT_IS_VISIBLE, TRUE);
    RECT rb{};
    HRESULT bhr = vtCall<HRESULT(STDMETHODCALLTYPE)(void*, RECT*)>(controller_, 5, &rb);
    std::snprintf(buf, sizeof(buf), "visible hr=0x%08x getBounds hr=0x%08x rect=%d,%d,%d,%d",
                  (unsigned)vhr, (unsigned)bhr, (int)rb.left, (int)rb.top, (int)rb.right, (int)rb.bottom);
    dbg(buf);
    std::wstring url = L"file:///" + root_;
    for (auto& c : url) if (c == L'\\') c = L'/';
    url += L"/webui/index.html";
    HRESULT nhr = vtCall<HRESULT(STDMETHODCALLTYPE)(void*, LPCWSTR)>(webview_, 6, L"<html><body style='background:#123'><h1 style='color:#fff'>HELLO NATIVE</h1></body></html>");
    std::snprintf(buf, sizeof(buf), "navigate hr=0x%08x", (unsigned)nhr); dbg(buf);
}

static ScriptHandler* getScriptHandler() {
    static ScriptHandler* h = []() {
        auto* p = new ScriptHandler();
        ScriptHandler::init(p, ScriptHandler::buildTable());
        return p;
    }();
    return h;
}

void WebUiHost::injectBridge() {
    static const wchar_t* JS = L"(function(){"
        L"var orig=window.chrome&&window.chrome.webview;if(!orig)return;"
        L"var nativePost=orig.postMessage.bind(orig);var ls=[];"
        L"var host={postMessage:function(m){nativePost(m);},"
        L"addEventListener:function(t,fn){if(t==='message'&&typeof fn==='function')ls.push(fn);},"
        L"removeEventListener:function(t,fn){if(t==='message'){var i=ls.indexOf(fn);if(i>=0)ls.splice(i,1);}}};"
        L"try{Object.defineProperty(window.chrome,'webview',{value:host,configurable:true,writable:true});}"
        L"catch(e){try{Object.defineProperty(window,'chrome',{value:{webview:host},configurable:true});}catch(e2){}}"
        L"window.__aramPush=function(s){var d=(typeof s==='string')?JSON.parse(s):s;"
        L"ls.slice().forEach(function(fn){try{fn({data:d});}catch(e){}});};"
        L"window.addEventListener('error',function(e){try{nativePost({type:'__err',msg:String(e.message)+' @'+e.filename+':'+e.lineno});}catch(x){}});"
        L"window.addEventListener('unhandledrejection',function(e){try{nativePost({type:'__err',msg:'reject:'+String(e.reason)});}catch(x){}});"
        L"try{localStorage.removeItem('aramlab.guide.resumeStep.v1');}catch(e){}"
        L"})();";
    HRESULT h1 = vtCall<HRESULT(STDMETHODCALLTYPE)(void*, LPCWSTR, void*)>(webview_, WV_ADD_SCRIPT_ON_DOC, JS, nullptr);
    HRESULT h2 = vtCall<HRESULT(STDMETHODCALLTYPE)(void*, LPCWSTR, void*)>(webview_, WV_EXECUTE_SCRIPT, JS, getScriptHandler());
    char buf[128];
    std::snprintf(buf, sizeof(buf), "bridge hr=0x%08x/0x%08x", (unsigned)h1, (unsigned)h2);
    dbg(buf);
}

void WebUiHost::resize() {
    if (!controller_) return;
    RECT rc;
    GetClientRect(mainWnd_, &rc);
    vtCall<HRESULT(STDMETHODCALLTYPE)(void*, RECT)>(controller_, CTL_PUT_BOUNDS, rc);
}

void WebUiHost::probe() {
    static const wchar_t* JS = L"JSON.stringify({url:location.href,"
        L"len:document.body?document.body.innerHTML.length:-1,"
        L"title:document.title,bridge:!!window.__aramPush,"
        L"hasCw:!!(window.chrome&&window.chrome.webview)})";
    vtCall<HRESULT(STDMETHODCALLTYPE)(void*, LPCWSTR, void*)>(webview_, WV_EXECUTE_SCRIPT, JS, getScriptHandler());
}

void WebUiHost::postMessage(const J& msg) {
    if (!webview_) return;
    std::wstring js = L"window.__aramPush&&window.__aramPush(" + toWide(msg.dump()) + L")";
    vtCall<HRESULT(STDMETHODCALLTYPE)(void*, LPCWSTR, void*)>(webview_, WV_EXECUTE_SCRIPT, js.c_str(), getScriptHandler());
}

void WebUiHost::onWebMessage(void* args) {
    if (!args) return;
    LPWSTR str = nullptr;
    HRESULT hr = vtCall<HRESULT(STDMETHODCALLTYPE)(void*, LPWSTR*)>(args, MSG_TRY_GET_STRING, &str);
    if (FAILED(hr) || !str) return;
    std::string text = toUtf8(str);
    CoTaskMemFree(str);
    J msg = J::parse(text);
    if (msg.dstr("type") == "__err") {
        std::string e = "JSERR: " + msg.dstr("msg");
        dbg(e.c_str());
        return;
    }
    if (text.size() < 300) dbg(text.c_str());
    if (msg.dstr("type") != "call") return;
    J reply;
    reply["v"] = 2;
    reply["type"] = "reply";
    reply["id"] = msg.at("id");
    if (callHandler_) {
        J data = callHandler_(msg);
        const J* err = data.get("error");
        if (err && err->isStr() && data.o.size() == 1) {
            reply["ok"] = false;
            reply["error"] = err->s;
        } else {
            reply["ok"] = true;
            reply["data"] = data;
        }
    } else {
        reply["ok"] = true;
        reply["data"] = J();
    }
    postMessage(reply);
}
