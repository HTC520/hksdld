'use strict';
const { contextBridge, ipcRenderer } = require('electron');

contextBridge.exposeInMainWorld('overlayAPI', {
  onUpdate: (cb) => ipcRenderer.on('overlay:update', (_e, payload) => cb(payload)),
});
