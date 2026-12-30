'use strict';
const { contextBridge, ipcRenderer } = require('electron');

const call = (channel, ...args) => ipcRenderer.invoke(channel, ...args);

contextBridge.exposeInMainWorld('aramlab', {
  data: {
    snapshot: () => call('data:snapshot'),
    overview: () => call('data:overview'),
    champions: (opts) => call('data:champions', opts),
    championDetail: (id) => call('data:championDetail', id),
    augments: (opts) => call('data:augments', opts),
    items: (opts) => call('data:items', opts),
    spells: () => call('data:spells'),
    roles: () => call('data:roles'),
  },
  assist: {
    settings: () => call('assist:settings'),
    saveSettings: (patch) => call('assist:saveSettings', patch),
    windows: () => call('assist:windows'),
    findGame: () => call('assist:findGame'),
    focus: (hwnd) => call('assist:focus', hwnd),
    click: (x, y) => call('assist:click', x, y),
    key: (vk) => call('assist:key', vk),
    start: () => call('assist:start'),
    stop: () => call('assist:stop'),
    log: () => call('assist:log'),
  },
  vision: {
    status: () => call('vision:status'),
    analyzeFile: () => call('vision:analyzeFile'),
    analyzePath: (p) => call('vision:analyzePath', p),
    analyzeClipboard: () => call('vision:analyzeClipboard'),
    capture: (opts) => call('vision:capture', opts),
  },
  rating: {
    evaluate: (args) => call('rating:evaluate', args),
    rankings: (args) => call('rating:rankings', args),
    synergies: (id) => call('rating:synergies', id),
  },
  auto: {
    status: () => call('auto:status'),
    start: () => call('auto:start'),
    stop: () => call('auto:stop'),
    history: () => call('auto:history'),
    clearHistory: () => call('auto:clearHistory'),
  },
  overlay: {
    status: () => call('overlay:status'),
    preview: () => call('overlay:preview'),
  },
  history: {
    status: () => call('history:status'),
    champSelect: () => call('history:champSelect'),
    matches: (opts) => call('history:matches', opts),
    summary: (opts) => call('history:summary', opts),
    match: (id) => call('history:match', id),
    import: (raw) => call('history:import', raw),
    importFile: () => call('history:importFile'),
  },
  on: (channel, listener) => {
    if (channel !== 'auto:result' && channel !== 'auto:status') return () => {};
    const wrapped = (_e, payload) => listener(payload);
    ipcRenderer.on(channel, wrapped);
    return () => ipcRenderer.removeListener(channel, wrapped);
  },
});
