'use strict';
const { app, BrowserWindow, ipcMain, protocol, shell, dialog, nativeImage } = require('electron');
const path = require('node:path');
const fs = require('node:fs');
const { DataService } = require('./data.cjs');
const { AssistService } = require('./assist.cjs');
const { RatingService } = require('./rating.cjs');
const { VisionService } = require('./vision.cjs');
const { AutoWatchService } = require('./autowatch.cjs');
const { HistoryService } = require('./history.cjs');
const { OverlayService } = require('./overlay.cjs');

const ROOT = path.resolve(__dirname, '..', '..');
const RENDERER = path.join(ROOT, 'src', 'renderer');
const ASSETS = path.join(ROOT, 'assets');

protocol.registerSchemesAsPrivileged([{
  scheme: 'aramlab',
  privileges: { standard: true, secure: true, supportFetchAPI: true, corsEnabled: true, allowServiceWorkers: false },
}]);

let win = null;
let data = null;
let assist = null;
let rating = null;
let vision = null;
let autowatch = null;
let history = null;
let overlay = null;

const emit = (channel, payload) => {
  if (win && !win.isDestroyed()) win.webContents.send(channel, payload);
  if (channel === 'auto:overlay' && overlay) overlay.update(payload);
};

function mime(p) {
  const ext = path.extname(p).toLowerCase();
  return {
    '.html': 'text/html; charset=utf-8', '.css': 'text/css; charset=utf-8',
    '.js': 'text/javascript; charset=utf-8', '.json': 'application/json; charset=utf-8',
    '.webp': 'image/webp', '.png': 'image/png', '.svg': 'image/svg+xml',
    '.woff2': 'font/woff2', '.ico': 'image/x-icon',
  }[ext] || 'application/octet-stream';
}

function safeResolve(base, rel) {
  const clean = decodeURIComponent(rel).replace(/\\/g, '/').replace(/^\/+/, '');
  const full = path.resolve(base, clean);
  if (!full.startsWith(path.resolve(base) + path.sep)) return null;
  return full;
}

function registerProtocol() {
  protocol.handle('aramlab', async (req) => {
    const url = new URL(req.url);
    const base = url.hostname === 'asset' ? ASSETS : RENDERER;
    const rel = url.hostname === 'asset' ? url.pathname.replace(/^\/asset\//, '') : url.pathname;
    const full = safeResolve(base, rel || (url.hostname === 'asset' ? '' : 'index.html'));
    if (!full || !fs.existsSync(full) || fs.statSync(full).isDirectory()) {
      return new Response('Not found', { status: 404 });
    }
    return new Response(fs.readFileSync(full), {
      headers: { 'Content-Type': mime(full), 'Access-Control-Allow-Origin': '*' },
    });
  });
}

function registerIpc() {
  const h = (channel, fn) => ipcMain.handle(channel, async (_e, ...args) => {
    try { return { ok: true, data: await fn(...args) }; }
    catch (err) { return { ok: false, error: err.message }; }
  });
  h('data:snapshot', () => data.getSnapshot());
  h('data:overview', () => data.getOverview());
  h('data:champions', (opts) => data.getChampions(opts || {}));
  h('data:championDetail', (id) => data.getChampionDetail(id));
  h('data:augments', (opts) => data.getAugments(opts || {}));
  h('data:items', (opts) => data.getItems(opts || {}));
  h('data:spells', () => data.getSpells());
  h('data:roles', () => data.getRoles());

  h('assist:settings', () => assist.getSettings());
  h('assist:saveSettings', (patch) => {
    const s = assist.saveSettings(patch || {});
    if (patch && 'autoAlwaysOnTop' in patch && win && !win.isDestroyed()) {
      win.setAlwaysOnTop(!!s.autoAlwaysOnTop, 'floating');
    }
    if (autowatch) autowatch.applySettings();
    if (overlay) overlay.applySettings();
    return s;
  });
  h('assist:windows', () => assist.listWindows());
  h('assist:findGame', () => assist.findGameWindow());
  h('assist:focus', (hwnd) => assist.focusWindow(hwnd));
  h('assist:click', (x, y) => assist.click(x, y));
  h('assist:key', (vk) => assist.pressKey(vk));
  h('assist:start', () => assist.startWatch());
  h('assist:stop', () => assist.stopWatch());
  h('assist:log', () => assist.getLog());

  // 本地 ONNX 视觉识别 + 海克斯评级推荐
  h('vision:status', () => vision.status());
  h('vision:analyzeFile', async () => {
    const r = await dialog.showOpenDialog(win, {
      title: '选择海克斯卡牌截图',
      filters: [{ name: '图片', extensions: ['png', 'jpg', 'jpeg', 'webp', 'bmp'] }],
      properties: ['openFile'],
    });
    if (r.canceled || !r.filePaths.length) return null;
    return vision.analyzeImage(r.filePaths[0], assist.getSettings().confThresh);
  });
  h('vision:analyzePath', (imagePath) => vision.analyzeImage(imagePath, assist.getSettings().confThresh));
  h('vision:analyzeClipboard', () => {
    const img = nativeImage.readFromClipboard?.();
    if (!img || img.isEmpty()) throw new Error('剪贴板中没有图片');
    const png = img.toPNG();
    return vision.analyzeBase64(png.toString('base64'), assist.getSettings().confThresh);
  });
  h('vision:capture', async (opts = {}) => {
    const s = assist.getSettings();
    const delay = Math.max(0, Number(opts.delayMs ?? s.captureDelayMs ?? 1200));
    const region = opts.region !== undefined ? opts.region : s.captureRegion;
    if (win && delay > 0) {
      win.hide();
      await new Promise(r => setTimeout(r, delay));
    }
    let result;
    try {
      result = await vision.captureAndAnalyze(region, s.confThresh, opts.windowTitle || '');
    } finally {
      if (win && !win.isDestroyed()) win.show();
    }
    return result;
  });
  h('rating:evaluate', (args) => rating.evaluate(args || {}));
  h('rating:rankings', (args) => rating.rankings(args || {}));
  h('rating:synergies', (id) => rating.synergiesFor(id));

  // 游戏中自动识别
  h('auto:status', () => autowatch.status());
  h('auto:start', () => autowatch.start());
  h('auto:stop', () => autowatch.stop());
  h('auto:history', () => autowatch.history());
  h('auto:clearHistory', () => autowatch.clearHistory());
  h('overlay:status', () => overlay.status());
  h('overlay:preview', () => overlay.preview());

  // 战绩查询（只读 LCU 本地接口）
  h('history:status', () => history.status());
  h('history:champSelect', () => history.champSelect());
  h('history:matches', (opts) => history.matches(opts || {}));
  h('history:summary', (opts) => history.summary(opts || {}));
  h('history:match', (id) => history.match(id));
  h('history:import', (raw) => history.importMatches(raw));
  h('history:importFile', async () => {
    const r = await dialog.showOpenDialog(win, {
      title: '导入 LCU 战绩 JSON',
      filters: [{ name: 'JSON', extensions: ['json'] }],
      properties: ['openFile'],
    });
    if (r.canceled || !r.filePaths.length) return null;
    return history.importMatches(JSON.parse(fs.readFileSync(r.filePaths[0], 'utf8')));
  });
}

function createWindow() {
  win = new BrowserWindow({
    width: 1320, height: 840, minWidth: 960, minHeight: 640,
    backgroundColor: '#f5f6f9',
    title: '海克斯大乱斗助手 · 本地识别版',
    autoHideMenuBar: true,
    webPreferences: {
      preload: path.join(__dirname, 'preload.cjs'),
      contextIsolation: true,
      nodeIntegration: false,
      sandbox: true,
    },
  });
  if (assist.getSettings().autoAlwaysOnTop) win.setAlwaysOnTop(true, 'floating');
  win.loadURL('aramlab://app/index.html');
  win.webContents.setWindowOpenHandler(({ url }) => {
    if (url.startsWith('https://')) shell.openExternal(url);
    return { action: 'deny' };
  });
  win.on('closed', () => {
    win = null;
    if (overlay) overlay.stop();
    if (process.platform !== 'darwin') app.quit();
  });
}

app.whenReady().then(() => {
  data = new DataService(ROOT);
  assist = new AssistService(ROOT);
  rating = new RatingService(ROOT);
  vision = new VisionService(ROOT);
  history = new HistoryService(ROOT, data, rating);
  autowatch = new AutoWatchService(ROOT, assist, vision, emit, history, rating, data);
  overlay = new OverlayService(ROOT, assist, autowatch);
  registerProtocol();
  registerIpc();
  createWindow();
  if (assist.getSettings().autoRecognize) autowatch.start();
  if (assist.getSettings().overlayEnabled) overlay.start();
  app.on('activate', () => { if (!win) createWindow(); });
});

app.on('window-all-closed', () => {
  if (autowatch) autowatch.stop();
  if (overlay) overlay.stop();
  if (assist) assist.dispose();
  if (vision) vision.dispose();
  if (process.platform !== 'darwin') app.quit();
});
