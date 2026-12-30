#pragma once
#include <windows.h>
#include <string>
#include <functional>
#include "json.h"

// Native WebView2 host that loads the original WebUI verbatim and bridges
// window.chrome.webview.postMessage ({type:'call',v:2,id,method,args}) to C++.
class WebUiHost {
public:
    ~WebUiHost();
    bool init(HWND mainWnd, const std::wstring& root);
    void postMessage(const J& msg);
    bool ready() const { return webview_ != nullptr; }
    void setCallHandler(std::function<J(const J&)> fn) { callHandler_ = std::move(fn); }
    void resize();
    void onEnvironment(HRESULT hr, void* env);
    void onController(HRESULT hr, void* controller);
    void onWebMessage(void* args);
    void probe();

private:
    HWND mainWnd_ = nullptr;
    std::wstring root_;
    HMODULE loader_ = nullptr;
    void* env_ = nullptr;
    void* controller_ = nullptr;
    void* webview_ = nullptr;
    std::function<J(const J&)> callHandler_;

    void injectBridge();
    void pushStateAndCatalog();
};
