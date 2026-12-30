'use strict';
/** 注入 window.chrome.webview，逐字节兼容原版 WebView2 RPC 客户端协议。 */
const { ipcRenderer } = require('electron');

const listeners = new Set();
const host = {
  postMessage(msg) {
    try { ipcRenderer.invoke('webview:call', msg); } catch {}
  },
  addEventListener(type, fn) {
    if (type === 'message' && typeof fn === 'function') listeners.add(fn);
  },
  removeEventListener(type, fn) {
    if (type === 'message') listeners.delete(fn);
  },
};

try {
  if (!window.chrome) window.chrome = {};
  Object.defineProperty(window.chrome, 'webview', {
    value: host, configurable: true, writable: true, enumerable: true,
  });
} catch (e) {
  console.error('[bridge] 注入 window.chrome.webview 失败', e);
}

try { localStorage.removeItem('aramlab.guide.resumeStep.v1'); } catch {}

ipcRenderer.on('webview:push', (_e, data) => {
  for (const fn of listeners) {
    try { fn({ data }); } catch {}
  }
});
