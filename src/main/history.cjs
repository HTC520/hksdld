'use strict';
const https = require('node:https');
const fs = require('node:fs');
const path = require('node:path');
const { spawnSync } = require('node:child_process');

const QUEUE_NAMES = {
  2400: '海克斯大乱斗',
  450: '极地大乱斗',
  420: '召唤师峡谷排位',
  430: '召唤师峡谷匹配',
  440: '极地大乱斗',
  1700: '竞技场',
  1900: '斗魂竞技场',
};

/** 只读访问英雄联盟客户端本地 LCU 接口查询战绩；不上传、不修改游戏状态。 */
class HistoryService {
  constructor(root, data, rating) {
    this.root = root;
    this.data = data;
    this.rating = rating;
    try {
      this.augmentBrief = JSON.parse(fs.readFileSync(path.join(root, 'data', 'augment-brief.json'), 'utf8'));
    } catch { this.augmentBrief = {}; }
    this.auth = null;
    this.authFailAt = 0;
    this.localFile = path.join(root, 'data', 'local-matches.json');
  }

  _probeLockfile(file) {
    try {
      const txt = fs.readFileSync(file, 'utf8').trim();
      const parts = txt.split(':');
      if (parts.length >= 4 && /^\d+$/.test(parts[2]) && parts[3]) {
        return { port: Number(parts[2]), token: parts[3], source: 'lockfile' };
      }
    } catch {}
    return null;
  }

  _probeProcess() {
    try {
      const ps = spawnSync('powershell', [
        '-NoProfile', '-NonInteractive', '-Command',
        "(Get-CimInstance Win32_Process -Filter \"Name='LeagueClientUx.exe'\").CommandLine",
      ], { encoding: 'utf8', timeout: 6000, windowsHide: true });
      const line = (ps.stdout || '').replace(/[\r\n]+/g, ' ');
      const port = line.match(/--app-port=(\d+)/);
      const token = line.match(/--remoting-auth-token=([^\s"]+)/);
      if (port && token) return { port: Number(port[1]), token: token[1], source: 'process' };
    } catch {}
    return null;
  }

  _ensureAuth(force = false) {
    if (this.auth && !force) return this.auth;
    // 客户端未启动时避免每轮重复拉起 PowerShell 阻塞主进程
    if (!force && Date.now() - this.authFailAt < 5000) return null;
    const candidates = [];
    try {
      const out = spawnSync('powershell', [
        '-NoProfile', '-NonInteractive', '-Command',
        "(Get-CimInstance Win32_Process -Filter \"Name='LeagueClientUx.exe'\").ExecutablePath",
      ], { encoding: 'utf8', timeout: 6000, windowsHide: true });
      const exe = (out.stdout || '').trim().split(/\r?\n/)[0];
      if (exe) {
        const dir = path.dirname(exe);
        candidates.push(path.join(dir, 'LeagueClient.lockfile'));
        candidates.push(path.join(dir, '..', 'LeagueClient.lockfile'));
      }
    } catch {}
    for (const f of candidates) {
      const hit = this._probeLockfile(f);
      if (hit) { this.auth = hit; return this.auth; }
    }
    const proc = this._probeProcess();
    if (proc) { this.auth = proc; this.authFailAt = 0; return this.auth; }
    this.auth = null;
    this.authFailAt = Date.now();
    return null;
  }

  _request(method, endpoint, auth = this.auth, timeout = 8000) {
    return new Promise((resolve, reject) => {
      if (!auth) return reject(new Error('客户端未运行'));
      const authHeader = 'Basic ' + Buffer.from(`riot:${auth.token}`).toString('base64');
      const req = https.request({
        host: '127.0.0.1', port: auth.port, path: endpoint, method,
        rejectUnauthorized: false, timeout,
        headers: { Authorization: authHeader, Accept: 'application/json', 'Content-Type': 'application/json' },
      }, res => {
        let body = '';
        res.setEncoding('utf8');
        res.on('data', c => { body += c; });
        res.on('end', () => {
          if (res.statusCode >= 400) {
            let msg = `LCU ${res.statusCode}`;
            try { msg = JSON.parse(body).message || msg; } catch {}
            return reject(new Error(msg));
          }
          try { resolve(body ? JSON.parse(body) : {}); }
          catch (e) { reject(e); }
        });
      });
      req.on('timeout', () => req.destroy(new Error('LCU 请求超时')));
      req.on('error', reject);
      req.end();
    });
  }

  async status() {
    const auth = this._ensureAuth();
    if (!auth) return { connected: false, summoner: null, port: null, source: null };
    if (auth.summoner && Date.now() - (auth.summonerAt || 0) < 15000) {
      return { connected: true, summoner: auth.summoner, port: auth.port, source: auth.source };
    }
    try {
      const me = await this._request('GET', '/lol-summoner/v1/current-summoner', auth);
      auth.puuid = me.puuid;
      auth.summoner = {
        puuid: me.puuid,
        gameName: me.gameName || me.displayName || me.internalName || '',
        tagLine: me.tagLine || '',
        level: me.summonerLevel,
        profileIconId: me.profileIconId,
      };
      auth.summonerAt = Date.now();
      return { connected: true, summoner: auth.summoner, port: auth.port, source: auth.source };
    } catch (e) {
      this.auth = null;
      return { connected: false, error: e.message, summoner: null, port: null, source: null };
    }
  }

  _augmentInfo(id) {
    const idStr = String(id || '');
    const g = this.augmentBrief?.[idStr] || this.rating.global?.[idStr] || {};
    const res = this.data.res.augments[idStr] || {};
    return {
      id: idStr,
      name: g.name || res.name || `#${idStr}`,
      tier: g.augmentTier || null,
      winRate: g.augmentWinRate ?? null,
      icon: g.icon || res.icon || null,
      rarity: g.rarity || null,
    };
  }

  _normalize(g, puuid) {
    const identities = g.participantIdentities || [];
    const me = identities.find(p => p.player?.puuid === puuid) || identities[0];
    const pid = me?.participantId;
    const p = (g.participants || []).find(x => x.participantId === pid) || (g.participants || [])[0];
    const st = p?.stats || {};
    const augIds = [1, 2, 3, 4, 5, 6].map(i => st[`playerAugment${i}`]).filter(x => x && Number(x) > 0);
    const items = [0, 1, 2, 3, 4, 5, 6].map(i => st[`item${i}`]).filter(x => x > 0 && this.data.res.items[String(x)]);
    const champ = this.data.res.champions[String(p?.championId)] || {};
    const kills = st.kills || 0, deaths = st.deaths || 0, assists = st.assists || 0;
    return {
      gameId: g.gameId,
      queueId: g.queueId,
      mode: g.gameMode,
      queueName: QUEUE_NAMES[g.queueId] || g.gameMode || `队列 ${g.queueId}`,
      win: !!st.win,
      endResult: g.endOfGameResult || '',
      championId: String(p?.championId || ''),
      championName: champ.name || `#${p?.championId}`,
      championIcon: champ.icon || null,
      summonerName: me?.player?.gameName || me?.player?.summonerName || '',
      kills, deaths, assists,
      kda: deaths ? (kills + assists) / deaths : (kills + assists),
      level: st.champLevel || 0,
      goldEarned: st.goldEarned || 0,
      damageToChampions: st.totalDamageDealtToChampions || 0,
      durationSec: g.gameDuration || 0,
      createdAt: g.gameCreation || 0,
      gameVersion: g.gameVersion || '',
      augments: augIds.map(id => this._augmentInfo(id)),
      items: items.map(id => ({ id, name: this.data.res.items[String(id)]?.name || `#${id}`, icon: this.data.res.items[String(id)]?.icon || null })),
      spells: [p.spell1Id, p.spell2Id].filter(Boolean).map(id => ({ id, name: this.data.res.spells[String(id)]?.name || `#${id}` })),
    };
  }

  async matches({ limit = 30, queue = '' } = {}) {
    const st = await this.status();
    if (!st.connected) {
      return { connected: false, error: st.error || '未检测到英雄联盟客户端', summoner: null, matches: this._localMatches(queue), total: 0, source: 'local' };
    }
    const auth = this._ensureAuth();
    const end = Math.max(1, Math.min(100, Number(limit) || 30));
    const raw = await this._request('GET', `/lol-match-history/v1/products/lol/${auth.puuid}/matches?begIndex=0&endIndex=${end}`, auth);
    let rows = (raw?.games?.games || []).map(g => this._normalize(g, auth.puuid));
    const total = raw?.games?.gameCount ?? rows.length;
    if (queue === '2400') rows = rows.filter(m => m.queueId === 2400);
    else if (queue === '450') rows = rows.filter(m => m.queueId === 450 || m.queueId === 440);
    else if (queue === 'aram') rows = rows.filter(m => [2400, 450, 440].includes(m.queueId));
    return { connected: true, summoner: st.summoner, matches: rows, total, source: 'lcu' };
  }

  _localMatches(queue = '') {
    try {
      let rows = JSON.parse(fs.readFileSync(this.localFile, 'utf8'));
      if (!Array.isArray(rows)) rows = rows.games?.games || [];
      rows = rows.map(g => this._normalize(g, null));
      if (queue === '2400') rows = rows.filter(m => m.queueId === 2400);
      else if (queue === '450') rows = rows.filter(m => m.queueId === 450 || m.queueId === 440);
      else if (queue === 'aram') rows = rows.filter(m => [2400, 450, 440].includes(m.queueId));
      return rows;
    } catch { return []; }
  }

  importMatches(raw) {
    const arr = Array.isArray(raw) ? raw : (raw?.games?.games || raw?.matches || []);
    if (!Array.isArray(arr) || !arr.length) throw new Error('未找到可导入的对局数组');
    fs.writeFileSync(this.localFile, JSON.stringify(arr, null, 2), 'utf8');
    return { imported: arr.length };
  }

  async summary(opts = {}) {
    const res = await this.matches(opts);
    const rows = res.matches;
    const n = rows.length;
    const wins = rows.filter(m => m.win).length;
    const avg = (fn) => n ? rows.reduce((a, m) => a + fn(m), 0) / n : 0;
    const champCount = new Map(), augmentCount = new Map();
    for (const m of rows) {
      champCount.set(m.championId, (champCount.get(m.championId) || 0) + 1);
      for (const a of m.augments) augmentCount.set(a.id, (augmentCount.get(a.id) || 0) + 1);
    }
    const topChampions = [...champCount.entries()].sort((a, b) => b[1] - a[1]).slice(0, 5).map(([id, count]) => ({
      id, count, winRate: rows.filter(m => m.championId === id).filter(m => m.win).length / Math.max(1, rows.filter(m => m.championId === id).length),
      ...this.data.res.champions[id],
    }));
    const topAugments = [...augmentCount.entries()].sort((a, b) => b[1] - a[1]).slice(0, 6).map(([id, count]) => ({
      ...this._augmentInfo(id), count,
      winRate: rows.filter(m => m.augments.some(a => a.id === id)).filter(m => m.win).length / Math.max(1, rows.filter(m => m.augments.some(a => a.id === id)).length),
    }));
    return {
      connected: res.connected,
      error: res.error || null,
      summoner: res.summoner,
      source: res.source,
      total: res.total,
      games: n,
      wins,
      winRate: n ? wins / n : 0,
      avgKills: avg(m => m.kills),
      avgDeaths: avg(m => m.deaths),
      avgAssists: avg(m => m.assists),
      avgKda: avg(m => m.kda),
      avgDurationSec: avg(m => m.durationSec),
      avgGold: avg(m => m.goldEarned),
      recentWinRate: rows.slice(0, 5).length ? rows.slice(0, 5).filter(m => m.win).length / Math.min(5, rows.length) : 0,
      topChampions,
      topAugments,
      matches: rows,
    };
  }

  async match(gameId) {
    const st = await this.status();
    if (!st.connected) throw new Error('客户端未运行，无法查询单场详情');
    const raw = await this._request('GET', `/lol-match-history/v1/games/${encodeURIComponent(gameId)}`);
    const puuid = st.summoner?.puuid;
    const me = (raw.participantIdentities || []).find(p => p.player?.puuid === puuid);
    const myPid = me?.participantId;
    const participants = (raw.participants || []).map(p => {
      const ident = (raw.participantIdentities || []).find(x => x.participantId === p.participantId);
      const stt = p.stats || {};
      const champ = this.data.res.champions[String(p.championId)] || {};
      const augIds = [1, 2, 3, 4, 5, 6].map(i => stt[`playerAugment${i}`]).filter(x => x && Number(x) > 0);
      return {
        participantId: p.participantId,
        isSelf: p.participantId === myPid,
        teamId: p.teamId,
        championId: String(p.championId),
        championName: champ.name || `#${p.championId}`,
        championIcon: champ.icon || null,
        summonerName: ident?.player?.gameName || ident?.player?.summonerName || '',
        win: !!stt.win,
        kills: stt.kills || 0, deaths: stt.deaths || 0, assists: stt.assists || 0,
        goldEarned: stt.goldEarned || 0,
        level: stt.champLevel || 0,
        augments: augIds.map(id => this._augmentInfo(id)),
        items: [0, 1, 2, 3, 4, 5, 6].map(i => stt[`item${i}`]).filter(x => x > 0 && this.data.res.items[String(x)]).map(id => ({
          id, name: this.data.res.items[String(id)].name, icon: this.data.res.items[String(id)].icon || null,
        })),
      };
    });
    return {
      ...this._normalize(raw, puuid),
      participants,
      teams: raw.teams || [],
    };
  }

  _championBrief(id) {
    const info = this.data.res.champions[String(id)] || {};
    const row = this.data.rankById.get(Number(id)) || null;
    return {
      championId: String(id),
      championName: info.name || `#${id}`,
      championTitle: info.title || '',
      championIcon: info.icon || null,
      roles: info.roles || [],
      tier: row?.tier || null,
      rank: row?.rank || null,
      winRate: row?.winRate ?? null,
      pickRate: row?.pickRate ?? null,
      sampleCount: row?.sampleCount ?? 0,
    };
  }

  /** 只读 LCU 选人会话，拿到当前正在选择/已锁定的英雄，用于实时展示英雄评级。 */
  async champSelect() {
    const st = await this.status();
    if (!st.connected) return { active: false, connected: false, championId: null };
    const auth = this._ensureAuth();
    let session = null;
    try { session = await this._request('GET', '/lol-champ-select/v1/session', auth, 2500); } catch {}
    if (session && session.localPlayerCellId !== undefined && session.localPlayerCellId !== null) {
      const cell = (session.cell || []).find(c => c.cellId === session.localPlayerCellId);
      let cid = cell?.championId || session.mySelection?.championId || null;
      if (!cid || Number(cid) <= 0) {
        for (const group of (session.actions || [])) {
          const a = group.find(x => x.actorCellId === session.localPlayerCellId && x.type === 'pick' && Number(x.championId) > 0);
          if (a) { cid = a.championId; break; }
        }
      }
      const brief = cid && Number(cid) > 0 ? this._championBrief(cid) : null;
      return { active: true, phase: 'champ_select', connected: true, ...(brief || { championId: null }) };
    }
    try {
      const cid = await this._request('GET', '/lol-champ-select/v1/current-champion', auth, 2500);
      if (Number(cid) > 0) return { active: true, phase: 'in_game', connected: true, ...this._championBrief(cid) };
    } catch {}
    return { active: false, connected: true, championId: null };
  }
}

module.exports = { HistoryService, QUEUE_NAMES };
