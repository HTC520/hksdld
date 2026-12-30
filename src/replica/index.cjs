'use strict';
const { app, BrowserWindow, ipcMain, protocol } = require('electron');
const http = require('node:http');
const path = require('node:path');
const fs = require('node:fs');

const ROOT = path.resolve(__dirname, '..', '..');
const LOG_FILE = path.join(ROOT, 'data', 'replica.log');
const logError = (tag, err) => {
  try {
    fs.appendFileSync(LOG_FILE, `[${new Date().toISOString()}] ${tag}: ${err?.stack || err?.reason || err}\n`, 'utf8');
  } catch {}
};
process.on('uncaughtException', (e) => logError('uncaughtException', e));
process.on('unhandledRejection', (e) => logError('unhandledRejection', e));
app.on('render-process-gone', (_e, _w, d) => logError('render-process-gone', d));
const { CatalogService } = require('./catalog.cjs');
const { ReplicaSettings } = require('./settings.cjs');
const { ReplicaRpc } = require('./rpc.cjs');
const { LcuAdapter } = require('./lcu.cjs');
const { LiveStateService } = require('./live.cjs');
const { DataService } = require('../main/data.cjs');
const { AssistService } = require('../main/assist.cjs');
const { RatingService } = require('../main/rating.cjs');
const { VisionService } = require('../main/vision.cjs');
const { HistoryService } = require('../main/history.cjs');
const { AutoWatchService } = require('../main/autowatch.cjs');
const { OverlayService } = require('../main/overlay.cjs');

protocol.registerSchemesAsPrivileged([{
  scheme: 'aramlab',
  privileges: { standard: true, secure: true, supportFetchAPI: true, corsEnabled: true, codeCache: true, allowServiceWorkers: false },
}]);

let win = null;
let staticServer = null;
let staticPort = 0;
let rpc = null;
let ctxRef = null;
let state = {};
let stateTimer = null;
let liveState = null;

function mime(p) {
  const ext = path.extname(p).toLowerCase();
  return {
    '.html': 'text/html; charset=utf-8', '.css': 'text/css; charset=utf-8',
    '.js': 'text/javascript; charset=utf-8', '.json': 'application/json; charset=utf-8',
    '.webp': 'image/webp', '.png': 'image/png', '.svg': 'image/svg+xml',
    '.woff2': 'font/woff2', '.ico': 'image/x-icon', '.jpg': 'image/jpeg',
  }[ext] || 'application/octet-stream';
}

function safeResolve(base, rel) {
  const clean = decodeURIComponent(rel).replace(/\\/g, '/').replace(/^\/+/, '');
  const full = path.resolve(base, clean);
  if (!full.startsWith(path.resolve(base) + path.sep)) return null;
  return full;
}

// 静态文件内存缓存（上限 48MB，避免每次同步读盘拖慢低配启动）
const fileCache = new Map();
let cacheBytes = 0;
const CACHE_LIMIT = 48 * 1024 * 1024;
function readCached(full) {
  const hit = fileCache.get(full);
  if (hit) return hit;
  const st = fs.statSync(full);
  if (st.size > 2 * 1024 * 1024) return fs.readFileSync(full);
  const buf = fs.readFileSync(full);
  if (cacheBytes + buf.length > CACHE_LIMIT) {
    fileCache.clear();
    cacheBytes = 0;
  }
  fileCache.set(full, buf);
  cacheBytes += buf.length;
  return buf;
}

function registerProtocol() {
  const webuiDir = path.join(ROOT, 'webui');
  const assetPack = path.join(ROOT, 'assets', 'pack');
  const rendererDir = path.join(ROOT, 'src', 'renderer');
  const serve = (base, rel) => {
    const full = safeResolve(base, rel || 'index.html');
    if (!full || !fs.existsSync(full) || fs.statSync(full).isDirectory()) {
      return new Response('Not found', { status: 404 });
    }
    return new Response(readCached(full), {
      headers: { 'Content-Type': mime(full), 'Access-Control-Allow-Origin': '*' },
    });
  };
  protocol.handle('aramlab', async (req) => {
    const u = new URL(req.url);
    if (u.hostname === 'asset') return serve(assetPack, u.pathname.replace(/^\/asset\//, ''));
    if (u.hostname === 'app') return serve(rendererDir, u.pathname);
    return serve(webuiDir, u.pathname);
  });
  // 原版 CSP 允许 https://assets.aramlab；直接以本地图标包响应该域名
  protocol.interceptBufferProtocol('https', (req, cb) => {
    try {
      const u = new URL(req.url);
      if (u.hostname === 'assets.aramlab') {
        const full = safeResolve(assetPack, u.pathname);
        if (full && fs.existsSync(full)) {
          return cb({ data: readCached(full), mimeType: mime(full).split(';')[0] });
        }
      }
    } catch {}
    cb({ data: Buffer.from('Not found'), mimeType: 'text/plain', statusCode: 404 });
  });
}

/** 以本机回环 HTTP 提供原版 WebUI，让 V8 Code Cache 与 HTTP 缓存生效（自定义协议不写 JS code cache）。 */
function startStaticServer() {
  const webuiDir = path.join(ROOT, 'webui');
  return new Promise((resolve) => {
    const srv = http.createServer((req, res) => {
      try {
        const u = new URL(req.url, 'http://127.0.0.1');
        const full = safeResolve(webuiDir, u.pathname === '/' ? 'index.html' : u.pathname);
        if (!full || !fs.existsSync(full) || fs.statSync(full).isDirectory()) {
          res.writeHead(404); return res.end('Not found');
        }
        res.writeHead(200, {
          'Content-Type': mime(full),
          'Cache-Control': 'public, max-age=86400',
          'Access-Control-Allow-Origin': '*',
        });
        res.end(readCached(full));
      } catch {
        res.writeHead(404); res.end('Not found');
      }
    });
    srv.listen(0, '127.0.0.1', () => {
      staticServer = srv;
      staticPort = srv.address().port;
      resolve();
    });
  });
}

function push(kind, data) {
  if (!win || win.isDestroyed()) return;
  const msg = { v: 2, type: kind, ...data };
  win.webContents.send('webview:push', msg);
}

function pushState(slices) {
  const list = slices || Object.keys(state);
  for (const slice of list) {
    if (state[slice] !== undefined) push('state', { slice, data: state[slice] });
  }
}

function setClientField(patch) {
  const client = { ...state.client, ...patch };
  if (JSON.stringify(client) === JSON.stringify(state.client)) return;
  state.client = client;
  push('state', { slice: 'client', data: client });
}

async function refreshLive(ctx) {
  const s = await liveState?.poll(true);
  if (!s) return;
  setClientField(s.client);
  const live = {
    ...state.live, ...s.live,
    recognition: ctx.settings.get().augmentRecognition ? (ctx.autowatch?.state?.running ? 'on' : 'paused') : 'off',
  };
  if (JSON.stringify(live) !== JSON.stringify(state.live)) {
    state.live = live;
    push('state', { slice: 'live', data: live });
  }
}

function buildInitialState(ctx) {
  const { catalog, settings, assist } = ctx;
  return {
    client: {
      connected: false, phase: 'None', queueName: '', gameId: '',
      champion: '', side: '', availability: 'ready', skinId: 0,
      allies: [], enemies: [], summonerRevision: 0, searchSeconds: 0,
    },
    live: { selected: [], stage: 0, roster: [], readState: 'waiting', recognition: 'on' },
    options: settings.get(),
    features: {
      history: { open: true },
      routines: { open: true },
      highlights: { open: false, reason: '离线本地版' },
      annualReport: { open: false },
      combatBoard: { open: false, reason: '离线本地版' },
      supportAi: { open: false },
      boundAccountSwitch: { open: false },
      miniprogramBind: { open: false },
      publishedHighlightBadge: { open: false },
      quickQueue: { open: true },
      benchSwapNoDelay: { open: true },
    },
    data: {
      key: catalog.catalog.key, version: catalog.catalog.version,
      date: catalog.catalog.dataDate, updating: false, failed: false,
      progress: -1, message: '',
    },
    software: { state: 'latest', current: '1.0.0', message: '', paused: false, inGame: false, forced: false, panAvailable: false },
    env: { windowMode: 'unknown', detect: 'unknown' },
    ai: { loggedIn: false, points: 0, account: null },
    account: {
      loggedIn: false, available: false, email: '', nickname: '',
      sync: { enabled: false, state: 'off' },
      sponsor: false, miniprogram: { bound: false }, teammateBlock: {},
    },
    app: {
      announcements: [], groupCodes: [], guideStep: -1, maximized: false,
      navigate: null, newDots: [], officialAccountsRevision: 0,
      sponsors: [], toast: null, uploadNotice: false,
    },
    assistant: { enabled: false, firstRun: false, alerts: [], checks: { checkedAt: 0, problems: [], reminders: [] }, skin: { id: 'red', base: 'mascot/' } },
    annual: { state: 'off', year: 0, player: null },
  };
}

function updateLiveState(ctx) {
  if (!win || win.isDestroyed()) return;
  const { settings, autowatch, assist } = ctx;
  // 由异步轮询更新 client / live / env（LCU 只读，节流在 LiveStateService 内）
  (async () => {
    try {
      const s = await liveState.poll();
      if (!s) return;
      const client = { ...state.client, ...s.client };
      if (JSON.stringify(client) !== JSON.stringify(state.client)) {
        state.client = client;
        push('state', { slice: 'client', data: client });
      }
      const live = {
        ...state.live,
        ...s.live,
        recognition: settings.get().augmentRecognition ? (autowatch?.state?.running ? 'on' : 'paused') : 'off',
      };
      if (JSON.stringify(live) !== JSON.stringify(state.live)) {
        state.live = live;
        push('state', { slice: 'live', data: live });
      }
      const env = { windowMode: autowatch?.state?.game ? 'borderless' : 'unknown' };
      if (JSON.stringify(env) !== JSON.stringify(state.env)) {
        state.env = env;
        push('state', { slice: 'env', data: env });
      }
    } catch {}
  })();
}

function createWindow() {
  win = new BrowserWindow({
    width: 1440, height: 900, minWidth: 1024, minHeight: 680,
    frame: false, backgroundColor: '#0b0c10',
    title: '海克斯大乱斗助手 · 本地复刻版',
    show: false,
    webPreferences: {
      preload: path.join(__dirname, 'bridge.cjs'),
      contextIsolation: false,
      nodeIntegration: false,
      sandbox: false,
    },
  });
  win.webContents.on('dom-ready', () => {
    try {
      win.webContents.insertCSS('[data-guide="nav-highlights"], [data-guide="nav-account"], [data-guide="assistant-entry"], [data-guide="self-check-ai"], nav > :nth-child(n+4) { display: none !important; }');
      win.webContents.executeJavaScript(fs.readFileSync(path.join(__dirname, 'offline-ui.js'), 'utf8'));
    } catch {}
  });
  win.webContents.on('did-finish-load', () => {
    push('catalog', { catalog: ctxRef.catalog.catalog });
    pushState();
  });
  win.loadURL(`http://127.0.0.1:${staticPort}/index.html`);
  win.once('ready-to-show', () => win.show());
  win.on('maximize', () => push('state', { slice: 'app', data: { ...state.app, maximized: true } }));
  win.on('unmaximize', () => push('state', { slice: 'app', data: { ...state.app, maximized: false } }));
  win.on('closed', () => {
    win = null;
    if (stateTimer) { clearInterval(stateTimer); stateTimer = null; }
    if (overlay) overlay.stop();
    if (process.platform !== 'darwin') app.quit();
  });
}

let overlay = null;
let autowatch = null;
let vision = null;
let assist = null;

if (!app.requestSingleInstanceLock()) {
  app.quit();
} else {
app.on('second-instance', () => {
  if (win && !win.isDestroyed()) {
    if (win.isMinimized()) win.restore();
    win.focus();
  }
});

app.whenReady().then(async () => {
  const catalog = new CatalogService(ROOT);
  const settings = new ReplicaSettings(ROOT);
  const data = new DataService(ROOT);
  assist = new AssistService(ROOT);
  const rating = new RatingService(ROOT);
  vision = new VisionService(ROOT);
  const history = new HistoryService(ROOT, data, rating);
  const lcu = new LcuAdapter(ROOT, history, catalog, rating);
  liveState = new LiveStateService(history);
  const emit = (channel, payload) => {
    if (channel === 'auto:overlay' && overlay) overlay.update(payload);
  };
  autowatch = new AutoWatchService(ROOT, assist, vision, emit, history, rating, data);
  overlay = new OverlayService(ROOT, assist, autowatch);

  const ctx = {
    root: ROOT, catalog, settings, history, lcu, liveState, assist, vision, rating, autowatch, overlay,
    get win() { return win; }, push, pushState, setClientField, refreshLive: () => refreshLive(ctx),
  };
  ctxRef = ctx;
  state = buildInitialState(ctx);
  rpc = new ReplicaRpc(ctx);

  ipcMain.handle('webview:call', async (_e, msg) => {
    if (!msg || msg.v !== 2 || typeof msg.method !== 'string') return;
    const id = Number(msg.id);
    const res = await rpc.invoke(msg.method, msg.args || {});
    push('reply', { id, ok: res.ok, ...(res.ok ? { data: res.data } : { error: res.error }) });
  });

  registerProtocol();
  await startStaticServer();
  createWindow();
  push('catalog', { catalog: catalog.catalog });
  pushState();
  const o = settings.get();
  const autoAccept = !!o.autoAccept && !o.automationPaused;
  assist.saveSettings({
    enabled: autoAccept,
    autoAccept,
    autoRecognize: o.augmentRecognition !== false && !o.automationPaused,
    overlayEnabled: o.cardOverlay !== false,
    autoIntervalMs: o.performance === 'low' ? 5000 : (o.performance === 'high' ? 2000 : 3000),
  });
  if (autoAccept) assist.startWatch();
  if (o.augmentRecognition !== false && !o.automationPaused) autowatch.start();
  overlay.start();
  stateTimer = setInterval(() => updateLiveState(ctx), 5000);
  updateLiveState(ctx);
});

app.on('window-all-closed', () => {
  if (autowatch) autowatch.stop();
  if (overlay) overlay.stop();
  if (vision) vision.dispose();
  if (assist) assist.dispose();
  if (staticServer) { staticServer.close(); staticServer = null; }
  if (process.platform !== 'darwin') app.quit();
});
}
