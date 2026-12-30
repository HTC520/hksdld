'use strict';
const fs = require('node:fs');
const path = require('node:path');
const { spawnSync } = require('node:child_process');

const DEFAULT_SETTINGS = {
  enabled: false,
  autoAccept: false,
  acceptKeyVK: 32,          // Space
  acceptClick: null,        // optional { x, y } screen coordinates
  acceptTitleKeywords: ['接受对局', 'Accept Match', '接受', 'Accept'],
  windowKeywords: ['League of Legends', '英雄联盟', 'Riot Client'],
  pollMs: 1500,
  // 本地 ONNX 视觉识别设置
  confThresh: 0.25,
  captureRegion: null,      // { x, y, w, h } 屏幕坐标，null 表示全屏
  captureDelayMs: 1200,
  championId: null,         // 当前英雄 ID，用于英雄适配评分
  // 游戏中自动识别（仿原版 choiceMonitor）
  autoRecognize: true,
  autoIntervalMs: 3000,
  autoHeroIntervalMs: 4000,
  autoOnlyForeground: true,
  autoMinCards: 2,
  autoCooldownMs: 10000,
  autoAlwaysOnTop: false,
  autoGameKeywords: ['League of Legends', '英雄联盟'],
  // 游戏内浮窗（默认开启，显示选人/海克斯评级）
  overlayEnabled: true,
  overlayPosition: 'top-right',   // top-right / top-left / bottom-right / bottom-left
  overlayOpacity: 0.96,
};

/** 窗口级桌面辅助：仅按用户显式配置做按键/点击模拟，不读内存、不注入进程。 */
class AssistService {
  constructor(root, python = 'python') {
    this.python = python;
    this.helper = path.join(__dirname, 'win32_helper.py');
    this.settingsFile = path.join(root, 'data', 'assist-settings.json');
    this.settings = this._load();
    this.timer = null;
    this.log = [];
    this.lastActionAt = 0;
    this.winCache = { at: 0, windows: [] };
    this.fgCache = { at: 0, window: null };
    this.snapCache = { at: 0, value: null };
  }

  _load() {
    try {
      return { ...DEFAULT_SETTINGS, ...JSON.parse(fs.readFileSync(this.settingsFile, 'utf8')) };
    } catch {
      return { ...DEFAULT_SETTINGS };
    }
  }

  saveSettings(patch) {
    this.settings = { ...this.settings, ...patch };
    fs.writeFileSync(this.settingsFile, JSON.stringify(this.settings, null, 2), 'utf8');
    this._log('设置已保存');
    return this.settings;
  }

  getSettings() { return { ...this.settings }; }
  getLog() { return this.log.slice(-100); }

  _log(msg) {
    this.log.push({ time: new Date().toLocaleTimeString('zh-CN', { hour12: false }), msg });
    if (this.log.length > 200) this.log.shift();
  }

  _call(...args) {
    const r = spawnSync(this.python, [this.helper, ...args.map(String)], { encoding: 'utf8', timeout: 8000 });
    if (r.error) return { ok: false, error: r.error.message };
    try { return JSON.parse(r.stdout); } catch { return { ok: false, error: r.stderr || r.stdout }; }
  }

  /** 单次 spawn 同时取窗口列表与前台窗口，减少低配机器上的 python 进程抖动。 */
  snapshot() {
    const now = Date.now();
    if (this.snapCache.value && now - this.snapCache.at < 800) return this.snapCache.value;
    const r = this._call('snapshot');
    const value = {
      windows: r.ok ? (r.windows || []) : [],
      foreground: r.ok ? (r.foreground || null) : null,
    };
    this.snapCache = { at: now, value };
    this.winCache = { at: now, windows: value.windows };
    this.fgCache = { at: now, window: value.foreground };
    return value;
  }

  listWindows() {
    const now = Date.now();
    if (now - this.winCache.at < 800) return this.winCache.windows;
    return this.snapshot().windows;
  }

  findGameWindow() {
    const kws = this.settings.windowKeywords.map(k => k.toLowerCase());
    return this.listWindows().find(w => {
      const s = `${w.title} ${w.process}`.toLowerCase();
      return kws.some(k => s.includes(k));
    }) || null;
  }

  foregroundWindow() {
    const now = Date.now();
    if (now - this.fgCache.at < 600) return this.fgCache.window;
    return this.snapshot().foreground;
  }
  focusWindow(hwnd) { return this._call('focus', hwnd); }
  click(x, y) { this._log(`点击 (${x}, ${y})`); return this._call('click', x, y); }
  pressKey(vk) { this._log(`按键 VK=${vk}`); return this._call('key', vk); }

  startWatch() {
    if (this.timer) return { ok: true, running: true };
    this.timer = setInterval(() => this._tick(), Math.max(500, this.settings.pollMs || 1500));
    this._log('窗口监听已启动');
    return { ok: true, running: true };
  }

  stopWatch() {
    if (this.timer) { clearInterval(this.timer); this.timer = null; this._log('窗口监听已停止'); }
    return { ok: true, running: false };
  }

  _tick() {
    if (!this.settings.enabled || !this.settings.autoAccept) return;
    const now = Date.now();
    if (now - this.lastActionAt < 3000) return;
    const wins = this.listWindows();
    const kws = this.settings.acceptTitleKeywords.map(k => k.toLowerCase());
    const hit = wins.find(w => kws.some(k => w.title.toLowerCase().includes(k)));
    if (!hit) return;
    this.lastActionAt = now;
    this.focusWindow(hit.hwnd);
    if (this.settings.acceptClick) {
      this.click(this.settings.acceptClick.x, this.settings.acceptClick.y);
    } else {
      this.pressKey(this.settings.acceptKeyVK);
    }
    this._log(`匹配到「${hit.title}」，已执行接受动作`);
  }

  dispose() { this.stopWatch(); }
}

module.exports = { AssistService, DEFAULT_SETTINGS };
