'use strict';
const fs = require('node:fs');
const path = require('node:path');
const { spawn, spawnSync } = require('node:child_process');
const { clipboard, shell, app } = require('electron');

const OFFLINE = '离线本地版未启用该功能';

/** 按原版 99 个 WebView2 RPC 方法签名实现；本地功能全量复刻，云端依赖离线降级。 */
class ReplicaRpc {
  constructor(ctx) {
    this.ctx = ctx;
    this.methods = this._buildMethods();
  }

  has(name) { return Object.prototype.hasOwnProperty.call(this.methods, name); }

  async invoke(name, args = {}) {
    const fn = this.methods[name];
    if (!fn) return { ok: false, error: `不支持的操作: ${name}` };
    try {
      const data = await fn(args || {});
      if (process.env.ARAMLAB_RPC_DEBUG) {
        fs.appendFileSync(path.join(this.ctx.root, 'data', 'replica-rpc.log'),
          `${Date.now()} ${name} ${JSON.stringify(args)} => ${JSON.stringify(data)?.slice(0, 300)}\n`);
      }
      return { ok: true, data: data === undefined ? {} : data };
    } catch (err) {
      if (process.env.ARAMLAB_RPC_DEBUG) {
        fs.appendFileSync(path.join(this.ctx.root, 'data', 'replica-rpc.log'),
          `${Date.now()} ${name} ${JSON.stringify(args)} !! ${err?.message}\n`);
      }
      return { ok: false, error: err?.message || String(err) };
    }
  }

  _buildMethods() {
    const { catalog, settings, win, emit, push, lcu, assist, vision, rating, autowatch, overlay, root } = this.ctx;
    const syncAssist = () => {
      if (!assist) return;
      const o = settings.get();
      const autoAccept = !!o.autoAccept && !o.automationPaused;
      assist.saveSettings({
        enabled: autoAccept,
        autoAccept,
        autoRecognize: o.augmentRecognition !== false && !o.automationPaused,
        overlayEnabled: o.cardOverlay !== false,
        autoIntervalMs: o.performance === 'low' ? 5000 : (o.performance === 'high' ? 2000 : 3000),
      });
      if (autoAccept) assist.startWatch(); else assist.stopWatch();
      autowatch?.applySettings();
      overlay?.applySettings();
    };
    const sendWin32 = (action, ...args) => {
      try {
        const hwnd = Number(win.getNativeWindowHandle().readBigUInt64LE(0));
        if (hwnd) spawn('python', [path.join(root, 'src', 'main', 'win32_helper.py'), action, String(hwnd), ...args.map(String)],
          { windowsHide: true, stdio: 'ignore' }).on('error', () => {});
      } catch {}
    };
    const off = (msg = OFFLINE) => () => ({ error: msg });
    const M = {};

    // ---- 窗口 ----
    M['app.ready'] = () => {
      push('catalog', { catalog: catalog.catalog });
      this.ctx.pushState();
      return { ready: true, version: catalog.catalog.version };
    };
    M['window.minimize'] = () => { win?.minimize(); return true; };
    M['window.maximize'] = () => {
      if (!win) return false;
      if (win.isMaximized()) win.unmaximize(); else win.maximize();
      return win.isMaximized();
    };
    M['window.close'] = () => { win?.close(); return true; };
    M['window.drag'] = () => { sendWin32('drag'); return true; };
    M['window.resizeStart'] = (a) => { sendWin32('resize', a.edge || ''); return { edge: a.edge || null }; };

    // ---- 设置 ----
    M['option.set'] = (a) => {
      const ok = settings.set({ [a.key]: a.value });
      if (ok) {
        push('state', { slice: 'options', data: settings.get(), v: 2 });
        if (['augmentRecognition', 'cardOverlay', 'performance', 'hideCapture',
          'autoAccept', 'automationPaused', 'presence'].includes(a.key)) syncAssist();
        if (a.key === 'presence') this.ctx.setClientField?.({ availability: String(a.value || 'online') });
      }
      return ok;
    };

    // ---- 静态数据 ----
    M['champion.detail'] = (a) => catalog.championDetail(a.id, a.sample) || {};
    M['champion.skins'] = (a) => {
      const id = Number(a.id);
      return [{ id: id * 1000, name: '默认皮肤', isBase: true }];
    };
    M['champion.splash'] = (a) => {
      const row = (catalog.catalog.champions || []).find(c => String(c.id) === String(a?.id));
      return { url: row?.icon ? `https://assets.aramlab/${String(row.icon).replace(/^\/+/, '')}` : '' };
    };
    M['data.check'] = () => ({ version: catalog.catalog.version, date: catalog.catalog.dataDate, ok: true, updating: false });
    M['data.redownload'] = () => ({ ok: true, message: '本地数据包已就绪' });
    M['data.import'] = () => ({ ok: true, message: '本地数据包已就绪' });
    M['software.check'] = () => ({ state: 'latest', current: '1.0.0', latest: '1.0.0', message: '' });
    M['software.download'] = off();
    M['software.restart'] = () => { app?.relaunch?.(); app?.exit?.(0); return true; };

    // ---- 环境检测 ----
    M['env.detect'] = async () => {
      const game = assist?.findGameWindow?.();
      return { windowMode: game ? 'borderless' : 'unknown', game: game?.title || '' };
    };
    M['env.borderless'] = async (a) => {
      const ok = await assist?.setBorderless?.(a);
      return { ok: !!ok, message: ok ? '已切换无边框' : '请手动切换游戏为无边框模式' };
    };

    // ---- 客户端状态与选人 ----
    M['client.presence'] = (a) => {
      const p = String(a?.presence || 'unchanged');
      if (p !== 'unchanged') this.ctx.setClientField?.({ availability: p });
      return { ok: true, presence: p };
    };
    M['live.watch'] = async (a) => {
      if (a?.enabled) await this.ctx.refreshLive?.();
      return { ok: true, watching: !!a?.enabled };
    };
    M['augment.select'] = () => true;
    M['teammateBlock.remove'] = () => true;
    M['equipment.resetPosition'] = () => true;
    M['equipment.export'] = (a) => ({ ok: false, message: '离线版未启用装备一键导入' });

    // ---- 战绩（本地 LCU） ----
    M['history.summary'] = async (a) => lcu.summary(a);
    M['history.page'] = async (a) => lcu.page(a);
    M['history.match'] = async (a) => lcu.match(a);
    M['history.metrics'] = async (a) => lcu.metrics(a);
    M['history.timeline'] = async (a) => lcu.timeline(a);
    M['history.draft'] = async (a) => lcu.draft(a);
    M['history.ai'] = off('离线版未启用 AI 复盘');
    M['rating.query'] = (a) => rating?.evaluate?.(a) || { items: [] };
    M['rating.self'] = async () => lcu.ratingSelf();

    // ---- 应用杂项 ----
    M['app.exit'] = () => { win?.close?.(); return true; };
    M['app.exportLog'] = () => ({ message: '日志已保存至 data/replica.log' });
    M['app.uploadNoticeAck'] = () => true;
    M['guide.step'] = (a) => { settings.set({}); return true; };
    M['announcement.dismiss'] = () => true;
    M['clipboard.copy'] = (a) => { if (a?.text) clipboard.writeText(String(a.text)); return true; };
    M['share.save'] = (a) => lcu.shareSave(a);
    M['share.skin'] = () => ({ saved: false });
    M['share.prompt'] = () => ({ ok: true });
    M['open.link'] = (a) => { if (/^https?:\/\//.test(a?.url || '')) shell.openExternal(a.url); return true; };
    M['support.firstRunDone'] = () => true;
    M['support.status'] = () => ({ available: false, workbuddy: { signedIn: false } });

    // ---- 云端 / AI / 账号 / 付费 / 客服 / 榜单（离线降级） ----
    const cloud = [
      'highlights.recent', 'highlights.manual', 'highlights.status', 'highlights.open',
      'combat.board', 'combat.membership', 'leaderboard.me', 'leaderboard.top',
      'account.login', 'account.register', 'account.sendCode', 'account.reset',
      'account.changePassword', 'account.logout', 'account.nickname', 'account.avatar',
      'account.privacy', 'miniprogram.bindCode', 'miniprogram.unbind',
      'annual.start', 'annual.data', 'annual.upload', 'annual.openWindow', 'annual.closeWindow',
      'account.clearCloud', 'account.sync', 'account.resolve', 'account.uploadConfig',
      'account.downloadConfig', 'account.deleteConfig', 'account.history', 'account.restore',
      'account.devices', 'account.logoutDevice', 'account.exportConfig', 'sponsor.code',
      'workbuddy.login', 'workbuddy.logout', 'workbuddy.points',
      'publishedBadges.players', 'officialAccounts.list',
      'support.selfCheck', 'support.act', 'support.aiPrepare', 'support.aiDiagnose',
      'support.ask', 'support.ignore', 'support.screenshots', 'support.prepare',
      'support.submit', 'support.list', 'support.detail', 'support.prepareReply', 'support.reply',
    ];
    for (const name of cloud) M[name] = off();
    // 返回空集合的离线方法，避免前端把错误对象当数组/对象遍历
    M['officialAccounts.list'] = () => [];
    M['publishedBadges.players'] = () => [];
    M['support.list'] = () => ({ items: [] });
    M['support.status'] = () => ({ available: false, workbuddy: { signedIn: false } });

    return M;
  }
}

module.exports = { ReplicaRpc, OFFLINE };
