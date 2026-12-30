'use strict';
const { BrowserWindow, screen } = require('electron');
const { spawn } = require('node:child_process');
const path = require('node:path');

/**
 * 原版风格浮窗：整屏透明置顶、鼠标穿透的显示层。
 * 海克斯三选一按 YOLO 卡片框在每张卡正下方画评级角标（与原版一致）；
 * 选英雄阶段贴靠客户端旁显示英雄数据条。
 * 自身不设定时抓屏/推理/请求 LCU，数据由统一调度器 autowatch 通过 update() 推送。
 */
class OverlayService {
  constructor(root, assist, autowatch) {
    this.root = root;
    this.assist = assist;
    this.autowatch = autowatch;
    this.win = null;
    this.enabled = false;
    this.lastPayload = '';
    this.lastState = { visible: false, kind: 'hidden', updatedAt: 0 };
    this.topmostTimer = null;
    this.previewTimers = [];
  }

  _ensureWindow() {
    if (this.win && !this.win.isDestroyed()) return this.win;
    const disp = screen.getPrimaryDisplay().bounds;
    this.win = new BrowserWindow({
      x: disp.x, y: disp.y, width: disp.width, height: disp.height,
      frame: false, transparent: true,
      alwaysOnTop: true, focusable: false,
      skipTaskbar: true, resizable: false, movable: false,
      minimizable: false, maximizable: false,
      hasShadow: false, show: false,
      backgroundColor: '#00000000',
      webPreferences: {
        preload: path.join(__dirname, 'overlay-preload.cjs'),
        contextIsolation: true,
        nodeIntegration: false,
        sandbox: true,
      },
    });
    this.win.setAlwaysOnTop(true, 'screen-saver');
    this.win.setVisibleOnAllWorkspaces(true, { visibleOnFullScreen: true });
    this.win.setIgnoreMouseEvents(true, { forward: true });
    this.win.loadURL('aramlab://app/overlay.html');
    this.win.on('closed', () => { this.win = null; });
    return this.win;
  }

  /** 用 Win32 SetWindowPos(HWND_TOPMOST) 把浮窗强行压过无边框/全屏游戏。 */
  _forceTopmost() {
    if (!this.win || this.win.isDestroyed() || !this.win.isVisible()) return;
    try {
      const hwnd = Number(this.win.getNativeWindowHandle().readBigUInt64LE(0));
      if (hwnd) {
        const p = spawn('python', [path.join(__dirname, 'win32_helper.py'), 'topmost', String(hwnd)],
          { windowsHide: true, stdio: 'ignore' });
        p.on('error', () => {});
      }
    } catch {}
  }

  _startTopmostGuard() {
    if (this.topmostTimer) return;
    this._forceTopmost();
    this.topmostTimer = setInterval(() => this._forceTopmost(), 3000);
  }

  _stopTopmostGuard() {
    if (this.topmostTimer) { clearInterval(this.topmostTimer); this.topmostTimer = null; }
  }

  /** 懒创建浮窗窗口：仅在真正有评级内容需要显示时才起渲染进程，低配启动更轻。 */
  start() { this.enabled = true; }
  stop() { this.enabled = false; this._hide(); }
  applySettings() {
    if (this.assist.getSettings().overlayEnabled) this.start();
    else this.stop();
  }

  status() {
    return { ...this.lastState, enabled: !!this.assist.getSettings().overlayEnabled };
  }

  _clearPreview() {
    for (const t of this.previewTimers) clearTimeout(t);
    this.previewTimers = [];
  }

  _render(payload, kind = payload?.kind) {
    this._ensureWindow();
    if (!this.win.isVisible()) {
      this.win.showInactive();
      this.win.setAlwaysOnTop(true, 'screen-saver');
      this.win.setVisibleOnAllWorkspaces(true, { visibleOnFullScreen: true });
    }
    this.win.webContents.send('overlay:update', payload);
    this._startTopmostGuard();
    this.lastState = { visible: true, kind, updatedAt: Date.now() };
  }

  /** 接收统一调度器的评级数据，仅在内容变化时刷新渲染。 */
  update(payload) {
    if (!this.enabled) return;
    if (!payload) { this._hide(); return; }
    this._clearPreview();
    try {
      const json = JSON.stringify(payload);
      if (json === this.lastPayload && this.win.isVisible()) return;
      this.lastPayload = json;
      this._render(payload);
    } catch {}
  }

  /** 预览：先展示选人数据条 3 秒，再展示卡片角标 3 秒，随后自动隐藏。 */
  preview() {
    this._ensureWindow();
    this._clearPreview();
    const brief = (id) => this.autowatch?._championBrief(id) || { id, name: `#${id}`, tier: '?', rank: null, winRate: null, sampleCount: 0 };
    const disp = screen.getPrimaryDisplay().bounds;
    const rect = [disp.x + 120, disp.y + 60, disp.x + disp.width - 420, disp.y + disp.height - 80];
    const heroes = { kind: 'champion', title: '浮窗预览 · 选英雄', sub: '示例',
      heroes: ['805', '55', '81'].map(brief), recommendedId: '805', gameRect: rect };
    const badges = { kind: 'augment', title: '浮窗预览 · 卡片角标', sub: '示例', gameRect: rect,
      items: [
        { id: '1133', name: '魔法飞弹', tier: 'B', score: 0.483, bbox: [260, 140, 580, 640] },
        { id: '1074', name: '缩小射线', tier: 'D', score: 0.464, bbox: [620, 140, 940, 640] },
        { id: '1358', name: '弹球', tier: 'C', score: 0.447, bbox: [980, 140, 1300, 640] },
      ] };
    this.lastPayload = JSON.stringify(heroes);
    this._render(heroes, 'preview');
    this.previewTimers.push(setTimeout(() => {
      if (!this.enabled) return;
      this.lastPayload = JSON.stringify(badges);
      this._render(badges, 'preview');
    }, 3000));
    this.previewTimers.push(setTimeout(() => { if (this.enabled) this._hide(); }, 6500));
    return { ok: true, enabled: !!this.assist.getSettings().overlayEnabled };
  }

  _hide() {
    this._clearPreview();
    this.lastPayload = '';
    this._stopTopmostGuard();
    this.lastState = { ...this.lastState, visible: false, kind: 'hidden', updatedAt: Date.now() };
    if (this.win && !this.win.isDestroyed() && this.win.isVisible()) this.win.hide();
  }
}

module.exports = { OverlayService };
