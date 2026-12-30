'use strict';
const fs = require('node:fs');
const path = require('node:path');

/**
 * 统一低配游戏监控调度器：
 * 全程序只有这一条抓屏 / ONNX 推理循环，单次抓屏复用（YOLO 快速筛选 + 按需 PP-OCR），
 * LCU 阶段仅作加速提示而非硬门控，即使 LCU 暂时不可用也能自动弹出浮窗。
 * 仅本地窗口层抓屏 + 只读 LCU 接口，不读游戏内存、不注入进程、不联网。
 */
class AutoWatchService {
  constructor(root, assist, vision, emit, history = null, rating = null, data = null) {
    this.root = root;
    this.assist = assist;
    this.vision = vision;
    this.history = history;
    this.rating = rating;
    this.data = data;
    this.emit = emit || (() => {});
    this.historyFile = path.join(root, 'data', 'auto-history.json');
    this.timer = null;
    this.busy = false;
    this.idleTicks = 0;
    this.lastCaptureAt = 0;
    this.csCache = { at: 0, value: null };
    this.heroPayload = null;
    this.heroSignature = '';
    this.heroAt = 0;
    this.lastOverlayJson = '';
    this.state = {
      running: false,
      phase: 'idle',
      game: null,
      lastAt: 0,
      lastSignature: '',
      detections: 0,
      lastError: '',
      lastCards: [],
    };
  }

  status() {
    const s = this.assist.getSettings();
    return {
      ...this.state,
      enabled: !!s.autoRecognize,
      intervalMs: s.autoIntervalMs,
      onlyForeground: !!s.autoOnlyForeground,
      alwaysOnTop: !!s.autoAlwaysOnTop,
      threshold: s.confThresh,
      overlay: this.lastOverlayKind || 'hidden',
    };
  }

  history() {
    try { return JSON.parse(fs.readFileSync(this.historyFile, 'utf8')); }
    catch { return []; }
  }

  clearHistory() {
    try { fs.unlinkSync(this.historyFile); } catch {}
    return [];
  }

  start() {
    if (this.state.running) return this.status();
    this.state.running = true;
    this._schedule(0);
    this._publish();
    return this.status();
  }

  /** 自调度：没有游戏窗口时降到 6 秒轮询，避免低配空转反复枚举窗口。 */
  _schedule(delay) {
    if (!this.state.running) return;
    this.timer = setTimeout(async () => {
      if (!this.state.running) return;
      await this._tick();
      if (!this.state.running) return;
      const s = this.assist.getSettings();
      const base = Math.max(1500, Math.min(10000, Number(s.autoIntervalMs) || 3000));
      this._schedule(this.state.game ? base : Math.max(base, 6000));
    }, delay);
  }

  stop() {
    this.state.running = false;
    if (this.timer) { clearTimeout(this.timer); this.timer = null; }
    this.state.phase = 'paused';
    this._publish();
    this._publishOverlay(null);
    return this.status();
  }

  applySettings() {
    const s = this.assist.getSettings();
    if (s.autoRecognize && !this.state.running) this.start();
    else if (!s.autoRecognize && this.state.running) this.stop();
    this._publish();
    return this.status();
  }

  _publish() { this.emit('auto:status', this.status()); }
  _publishOverlay(payload) {
    const json = payload ? JSON.stringify(payload) : '';
    this.lastOverlayKind = payload ? payload.kind : 'hidden';
    if (json === this.lastOverlayJson) return;
    this.lastOverlayJson = json;
    this.emit('auto:overlay', payload);
  }

  /** 有效窗口：排除最小化到 -32000 的窗口与尺寸过小的窗口。 */
  _validWindow(w) {
    const r = w?.rect;
    return Array.isArray(r) && r.length === 4 && (r[2] - r[0]) >= 400 && (r[3] - r[1]) >= 300 && r[0] > -10000;
  }

  /** 查找游戏进程窗口；选英雄阶段游戏本体尚未启动，回退到 LeagueClientUx 大窗口。 */
  _findGame() {
    const s = this.assist.getSettings();
    const kws = (s.autoGameKeywords || ['League of Legends', '英雄联盟']).map(k => String(k).toLowerCase());
    const wins = this.assist.listWindows().filter(w => this._validWindow(w));
    return wins.find(w => /^league of legends\.exe$/i.test(w.process || ''))
      || wins.find(w => /^leagueclientux\.exe$/i.test(w.process || '')
        && (kws.some(k => (w.title || '').toLowerCase().includes(k)) || (w.title || '').trim() === ''))
      || wins.find(w => kws.some(k => `${w.title} ${w.process}`.toLowerCase().includes(k)))
      || null;
  }

  /** 前台判定放宽：同进程子窗口或游戏/客户端任一窗口在前台即算数。 */
  _isForeground(game) {
    const fg = this.assist.foregroundWindow();
    if (!fg) return true;
    if (fg.hwnd === game.hwnd) return true;
    const gp = (game.process || '').toLowerCase();
    const fp = (fg.process || '').toLowerCase();
    const allowed = ['league of legends.exe', 'leagueclientux.exe'];
    return allowed.includes(fp) && (gp === fp || gp === 'leagueclientux.exe');
  }

  _region(s, game) {
    const rect = game.rect || [];
    return s.captureRegion || (rect.length === 4 && rect[2] > rect[0] && rect[3] > rect[1]
      ? { x: rect[0], y: rect[1], w: rect[2] - rect[0], h: rect[3] - rect[1] }
      : null);
  }

  _championBrief(id) {
    const row = this.data?.rankById.get(Number(id));
    const info = this.data?.res.champions[String(id)] || {};
    return {
      id: String(id),
      name: info.name || `#${id}`,
      icon: info.icon || null,
      title: info.title || '',
      tier: row?.tier || '?',
      rank: row?.rank ?? null,
      winRate: row?.winRate ?? null,
      pickRate: row?.pickRate ?? null,
      sampleCount: row?.sampleCount ?? 0,
    };
  }

  _buildHeroPayload(heroes, title, sub) {
    const best = heroes.slice().sort((a, b) => (a.rank ?? 999) - (b.rank ?? 999))[0];
    const payload = {
      kind: 'champion', title, sub,
      heroes, recommendedId: best?.id || null,
      gameRect: this.state.game?.rect || null,
    };
    if (heroes.length === 1 && this.rating) {
      payload.topAugments = this.rating.rankings({ championId: heroes[0].id, limit: 3, sort: 'score' });
    }
    return payload;
  }

  _buildAugmentPayload(cards, cs, s) {
    const ids = cards.map(c => String(c.augmentId || '')).filter(Boolean);
    if (!this.rating || !ids.length) return null;
    const championId = cs?.championId || s.championId || null;
    const ev = this.rating.evaluate({ augmentIds: ids, championId });
    const byId = new Map(cards.map(c => [String(c.augmentId || ''), c]));
    return {
      kind: 'augment', title: '海克斯三选一 · 评级推荐',
      sub: ev.championId ? `适配 ${this._championBrief(ev.championId).name}` : '全局胜率统计',
      gameRect: this.state.captureRect || this.state.game?.rect || null,
      items: ev.items.map(it => {
        const c = byId.get(String(it.id));
        return {
          id: it.id, name: it.name, icon: it.icon, rarity: it.rarity,
          tier: it.tier, score: it.effectiveWinRate, recommended: it.recommended,
          pickRate: it.champion?.pickRate ?? null, sampleCount: it.globalSampleCount,
          bbox: c?.bbox || null,
        };
      }),
    };
  }

  async _champSelect() {
    if (!this.history) return null;
    const now = Date.now();
    if (now - this.csCache.at < 1000) return this.csCache.value;
    let value = null;
    try { value = await this.history.champSelect(); } catch {}
    this.csCache = { at: now, value };
    return value;
  }

  async _tick() {
    const s = this.assist.getSettings();
    if (!s.autoRecognize || this.busy) return;
    this.busy = true;
    try {
      const game = this._findGame();
      this.state.game = game ? { title: game.title, process: game.process, hwnd: game.hwnd, rect: game.rect } : null;
      if (!game) {
        this.heroSignature = '';
        this._setPhase('等待游戏窗口');
        this._publishOverlay(null);
        return;
      }
      if (s.autoOnlyForeground && !this._isForeground(game)) {
        this._setPhase('等待游戏切到前台');
        this._publishOverlay(null);
        return;
      }
      const cs = await this._champSelect();
      const phase = cs?.active ? cs.phase : (cs?.connected ? 'lobby' : 'unknown');
      // 阶段切换立即探测，不再等待上一阶段的节流间隔
      if (this._lastPhase !== phase) {
        this._lastPhase = phase;
        this.lastCaptureAt = 0;
        this.heroAt = 0;
        this.heroPayload = null;
        this.heroSignature = '';
        this.idleTicks = 0;
      }
      // 大厅（客户端窗口且 LCU 明确 lobby）零推理；LCU 不可用时仍启用视觉探测兜底
      if (phase === 'lobby' && /^leagueclientux\.exe$/i.test(game.process || '')) {
        this.heroSignature = '';
        this._setPhase('等待对局');
        this._publishOverlay(null);
        return;
      }
      await this._tickProbe(s, game, cs, phase);
    } catch (err) {
      this.state.lastError = err.message;
      this._setPhase('识别异常');
    } finally {
      this.busy = false;
    }
  }

  /** 单次抓屏复用：先快速 YOLO 判卡，未命中再按需 PP-OCR 判英雄；LCU 结果只作优先级提示。 */
  async _tickProbe(s, game, cs, phase) {
    const now = Date.now();
    const minCards = Math.max(1, Number(s.autoMinCards) || 2);
    const heroInterval = Math.max(3000, Number(s.autoHeroIntervalMs) || 4000);
    const cardCooldown = Math.max(8000, Number(s.autoCooldownMs) || 10000);
    const baseInterval = Math.max(1500, Number(s.autoIntervalMs) || 3000);

    // 已识别的同一轮海克斯卡：冷却期内直接复用浮窗，不抓屏
    if (this.state.lastCards.length >= minCards && now - this.state.lastAt < cardCooldown) {
      this._publishOverlay(this._buildAugmentPayload(this.state.lastCards, cs, s));
      this._setPhase('当前选择已识别');
      return;
    }
    // 选人阶段候选未变：复用已缓存的英雄评级浮窗
    if (this.heroPayload && now - this.heroAt < heroInterval) {
      this._publishOverlay(this.heroPayload);
      this._setPhase('选英雄 · 等待候选变化');
      return;
    }
    const gap = this.idleTicks > 1 ? Math.max(baseInterval, 5000) : baseInterval;
    if (now - this.lastCaptureAt < gap) return;
    this.lastCaptureAt = now;

    const region = this._region(s, game);
    this.state.captureRect = region
      ? [region.x, region.y, region.x + region.w, region.y + region.h]
      : (game.rect || null);
    const shot = await this.vision.captureFrame(region, '', game.hwnd);
    if (!shot) {
      this.state.lastError = '截屏失败';
      this._setPhase('识别失败');
      return;
    }
    try {
      // 选人阶段（或 LCU 不可用）优先做英雄 OCR；游戏中优先做快速 YOLO 卡牌检测
      const preferHeroes = phase === 'champ_select' || (!cs?.championId && phase === 'unknown');
      if (preferHeroes) {
        if (await this._probeHeroes(shot, s, cs)) return;
        if (phase === 'champ_select') {
          // 选人阶段没读到英雄名也别反复空跑 OCR
          this.heroAt = now;
          if (cs?.championId && this.data) {
            this.heroPayload = this._buildHeroPayload([this._championBrief(cs.championId)], '已锁定英雄 · 评级速览', '海克斯大乱斗');
            this._publishOverlay(this.heroPayload);
            this._setPhase('已锁定英雄');
          } else {
            this.heroPayload = null;
            this._publishOverlay(null);
            this._setPhase('选英雄 · 等待候选');
          }
          return;
        }
      }
      if (await this._probeCards(shot, s, cs, minCards)) return;
      if (!preferHeroes && await this._probeHeroes(shot, s, cs)) return;

      this.idleTicks += 1;
      this.heroSignature = '';
      // 原版逻辑：选卡画面消失后卡片角标即刻隐藏
      this._publishOverlay(null);
      this._setPhase('游戏中 · 等待选卡');
    } finally {
      this.vision.releaseFrame(shot);
    }
  }

  async _probeHeroes(shot, s, cs) {
    const r = await this.vision.analyzeHeroesFile(shot.path);
    const heroes = (r?.heroes || [])
      .filter(h => !this.data || this.data.rankById.has(Number(h.id)))
      .slice(0, 3)
      .map(h => this.data ? this._championBrief(h.id) : { id: h.id, name: h.name });
    const sig = heroes.map(h => h.id).join('|');
    if (heroes.length >= 2) {
      const now = Date.now();
      if (sig !== this.heroSignature || !this.heroPayload) {
        this.heroSignature = sig;
        this.heroAt = now;
        this.heroPayload = this._buildHeroPayload(heroes, '选英雄 · 评级速览', `${heroes.length} 个候选`);
      }
      this._publishOverlay(this.heroPayload);
      this._setPhase(`选英雄 · ${heroes.length} 个候选`);
      return true;
    }
    return false;
  }

  async _probeCards(shot, s, cs, minCards) {
    const now = Date.now();
    const r = await this.vision.analyzeImage(shot.path, s.confThresh ?? 0.25);
    if (!r || !r.ok) {
      this.state.lastError = r?.error || '识别失败';
      this._setPhase('识别失败');
      return false;
    }
    this.state.lastError = '';
    const cards = r.cards || [];
    if (cards.length < minCards) return false;

    this.idleTicks = 0;
    const sig = cards.map(c => String(c.augmentId || c.augmentName || '')).filter(Boolean).sort().join('|');
    if (sig && sig === this.state.lastSignature && now - this.state.lastAt < (Number(s.autoCooldownMs) || 10000)) {
      this._setPhase('当前选择已识别');
      return true;
    }
    this.state.lastSignature = sig;
    this.state.lastAt = now;
    this.state.lastCards = cards;
    this.state.detections += 1;
    this._setPhase(`已识别 ${cards.length} 张卡`);
    const payload = {
      cards,
      elapsedMs: r.elapsedMs || 0,
      at: now,
      game: this.state.game,
      signature: sig,
      detections: this.state.detections,
    };
    this._appendHistory(payload);
    this.emit('auto:result', payload);
    this._publishOverlay(this._buildAugmentPayload(cards, cs, s));
    return true;
  }

  _setPhase(phase) {
    if (this.state.phase === phase) return;
    this.state.phase = phase;
    this._publish();
  }

  _appendHistory(payload) {
    try {
      const rows = this.history();
      rows.unshift({
        at: payload.at,
        detections: payload.detections,
        cards: payload.cards.map(c => ({ augmentId: c.augmentId, augmentName: c.augmentName, matchScore: c.matchScore })),
      });
      fs.writeFileSync(this.historyFile, JSON.stringify(rows.slice(0, 200), null, 2), 'utf8');
    } catch {}
  }
}

module.exports = { AutoWatchService };
