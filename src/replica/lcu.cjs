'use strict';
const fs = require('node:fs');
const path = require('node:path');

/** 把本地只读 LCU 数据转换成原版战绩 RPC 的数据结构。 */
class LcuAdapter {
  constructor(root, history, catalog, rating) {
    this.root = root;
    this.history = history;
    this.catalog = catalog;
    this.rating = rating;
    this.cache = { at: 0, rows: [], profile: null, connected: false };
    this.shareDir = path.join(root, 'data', 'shares');
  }

  _auth() { return this.history._ensureAuth(true); }

  _req(method, endpoint, auth, timeout = 8000) {
    return this.history._request(method, endpoint, auth, timeout);
  }

  _fmtTime(ts) {
    const d = new Date(ts || Date.now());
    const p = (n) => String(n).padStart(2, '0');
    return `${d.getFullYear()}/${p(d.getMonth() + 1)}/${p(d.getDate())} ${p(d.getHours())}:${p(d.getMinutes())}`;
  }

  _queueName(q) {
    return this.history.constructor.NAME_MAP?.[q]
      || ({ 2400: '海克斯大乱斗', 450: '极地大乱斗', 440: '极地大乱斗' })[q]
      || `队列 ${q}`;
  }

  async _load(force = false) {
    const now = Date.now();
    if (!force && now - this.cache.at < 15000) return this.cache;
    const st = await this.history.status();
    if (!st.connected) {
      this.cache = { at: now, rows: [], profile: null, connected: false };
      return this.cache;
    }
    const auth = this.history._ensureAuth();
    const raw = await this._req('GET', `/lol-match-history/v1/products/lol/${auth.puuid}/matches?begIndex=0&endIndex=100`, auth);
    const games = raw?.games?.games || [];
    const me = st.summoner;
    const rows = games.map(g => this._row(g, auth.puuid));
    const profile = {
      name: me.gameName ? `${me.gameName}#${me.tagLine || ''}` : (me.displayName || ''),
      region: 'CN',
      puuid: auth.puuid,
      level: me.level || 0,
      profileIconId: me.profileIconId || 0,
      nameWithTag: me.gameName ? `${me.gameName}#${me.tagLine || ''}` : '',
    };
    this.cache = { at: now, rows, profile, connected: true };
    return this.cache;
  }

  _score(st) {
    const k = st.kills || 0, d = st.deaths || 0, a = st.assists || 0;
    const v = (k + a) / Math.max(1, d) * 1.15 + (st.win ? 1.2 : 0);
    return Math.round(Math.min(10, Math.max(1, v)) * 10) / 10;
  }

  _augIds(g, pid) {
    const p = (g.participants || []).find(x => x.participantId === pid);
    const st = p?.stats || {};
    return [1, 2, 3, 4, 5, 6].map(i => Number(st[`playerAugment${i}`]) || 0).filter(x => x > 0);
  }

  _row(g, puuid) {
    const identities = g.participantIdentities || [];
    const me = identities.find(p => p.player?.puuid === puuid) || identities[0];
    const pid = me?.participantId;
    const p = (g.participants || []).find(x => x.participantId === pid) || {};
    const st = p.stats || {};
    const name = me?.player?.gameName ? `${me.player.gameName}#${me.player.tagLine || ''}`
      : (me?.player?.summonerName || '');
    return {
      gameId: String(g.gameId),
      matchKey: String(g.gameId),
      champion: Number(p.championId) || 0,
      win: !!st.win,
      queueName: this._queueName(g.queueId),
      mode: g.queueId === 2400 ? 'mayhem' : ([450, 440].includes(g.queueId) ? 'aram' : (g.gameMode || '')),
      duration: g.gameDuration || 0,
      kills: st.kills || 0,
      deaths: st.deaths || 0,
      assists: st.assists || 0,
      damage: st.totalDamageDealtToChampions || 0,
      gold: st.goldEarned || 0,
      level: st.champLevel || 0,
      time: this._fmtTime(g.gameCreation),
      timestamp: g.gameCreation || 0,
      augments: this._augIds(g, pid),
      badges: [],
      score: this._score(st),
      region: 'CN',
      name,
      puuid: me?.player?.puuid || puuid,
    };
  }

  async summary(args = {}) {
    const c = await this._load();
    if (!c.profile) throw new Error('未检测到英雄联盟客户端');
    const wins = c.rows.filter(r => r.win).length;
    const avgKda = c.rows.length ? c.rows.reduce((a, r) => a + (r.kills + r.assists) / Math.max(1, r.deaths), 0) / c.rows.length : 0;
    const recent = c.rows.slice(0, 10).map(r => !!r.win);
    let streak = 0;
    if (recent.length) {
      const first = recent[0];
      for (const w of recent) { if (w === first) streak += 1; else break; }
      streak = first ? streak : -streak;
    }
    return {
      ...c.profile,
      total: c.rows.length,
      games: c.rows.length,
      wins,
      losses: c.rows.length - wins,
      winRate: c.rows.length ? wins / c.rows.length : 0,
      avgKda: Math.round(avgKda * 100) / 100,
      recent,
      streak,
    };
  }

  async page(args = {}) {
    const c = await this._load();
    const pageSize = Math.max(1, Math.min(200, Number(args.count) || 20));
    const page = Math.max(0, Number(args.page) || 0);
    const rows = c.rows.slice(page * pageSize, (page + 1) * pageSize);
    return {
      rows,
      total: c.rows.length,
      page,
      pages: Math.max(1, Math.ceil(c.rows.length / pageSize)),
      hasMore: (page + 1) * pageSize < c.rows.length,
      more: (page + 1) * pageSize < c.rows.length,
    };
  }

  async match(args = {}) {
    const id = String(args.gameId || '');
    if (!id || !/^\d{1,32}$/.test(id)) throw new Error('无效的对局 ID');
    const c = await this._load();
    const row = c.rows.find(r => r.gameId === id);
    const auth = this._auth();
    if (!auth) throw new Error('客户端未运行');
    const raw = await this._req('GET', `/lol-match-history/v1/games/${encodeURIComponent(id)}`, auth);
    const identities = raw.participantIdentities || [];
    const me = identities.find(p => p.player?.puuid === auth.puuid);
    const myPid = me?.participantId;
    const myTeam = (raw.participants || []).find(p => p.participantId === myPid)?.teamId
      || (raw.participants || []).find(p => p.teamId === 100)?.teamId || 100;
    const players = (raw.participants || []).map(p => {
      const ident = identities.find(x => x.participantId === p.participantId);
      const st = p.stats || {};
      const nm = ident?.player?.gameName
        ? `${ident.player.gameName}#${ident.player.tagLine || ''}`
        : (ident?.player?.summonerName || '');
      const k = st.kills || 0, d = st.deaths || 0, a = st.assists || 0;
      return {
        participantId: p.participantId,
        champion: Number(p.championId) || 0,
        me: p.participantId === myPid,
        team: p.teamId === myTeam ? 'ally' : 'enemy',
        side: p.teamId === 100 ? 'blue' : 'red',
        name: nm,
        win: !!st.win,
        kills: k,
        deaths: d,
        assists: a,
        damage: st.totalDamageDealtToChampions || 0,
        taken: st.totalDamageTaken || 0,
        gold: st.goldEarned || 0,
        level: st.champLevel || 0,
        killParticipation: null,
        score: this._score(st),
        items: [0, 1, 2, 3, 4, 5, 6].map(i => st[`item${i}`]).filter(x => x > 0),
        augments: [1, 2, 3, 4, 5, 6].map(i => Number(st[`playerAugment${i}`]) || 0).filter(x => x > 0),
        badges: [],
      };
    });
    const info = (team) => {
      const ps = players.filter(p => p.team === team);
      const kills = ps.reduce((s, p) => s + p.kills, 0);
      for (const p of ps) p.killParticipation = (p.kills + p.assists) / Math.max(1, kills);
      return {
        win: ps.some(p => p.win),
        kills,
        gold: ps.reduce((s, p) => s + p.gold, 0),
      };
    };
    const mine = players.find(p => p.me) || {};
    return {
      ...(row || {}),
      gameId: id,
      matchKey: id,
      champion: mine.champion || row?.champion || 0,
      win: mine.win ?? row?.win,
      kills: mine.kills ?? row?.kills ?? 0,
      deaths: mine.deaths ?? row?.deaths ?? 0,
      assists: mine.assists ?? row?.assists ?? 0,
      damage: mine.damage ?? row?.damage ?? 0,
      augments: mine.augments?.length ? mine.augments : (row?.augments || []),
      queueName: row?.queueName || this._queueName(raw.queueId),
      duration: raw.gameDuration || row?.duration || 0,
      time: row?.time || this._fmtTime(raw.gameCreation),
      allies: info('ally'),
      enemies: info('enemy'),
      players,
    };
  }

  async metrics(args = {}) { return []; }
  async timeline(args = {}) { return null; }
  async draft(args = {}) { return null; }
  async ratingSelf() {
    const p = await this.summary();
    return { name: p.name, region: p.region, wins: p.wins, losses: p.losses, total: p.total, winRate: p.winRate };
  }

  shareSave(args = {}) {
    try {
      fs.mkdirSync(this.shareDir, { recursive: true });
      const buf = Buffer.from(String(args.data || ''), 'base64');
      const file = path.join(this.shareDir, `${String(args.id || 'share').replace(/[^A-Za-z0-9_-]/g, '')}-${Number(args.part) || 0}.png`);
      fs.writeFileSync(file, buf);
      return { path: file, ok: true };
    } catch (e) {
      return { ok: false, error: e.message };
    }
  }
}

module.exports = { LcuAdapter };
