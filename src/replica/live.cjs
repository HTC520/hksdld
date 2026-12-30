'use strict';

/**
 * 把本地只读 LCU 会话映射成原版 client / live 状态切片。
 * 仅读取本机 LeagueClient 的只读端点，供原版选人评级面板、阵容与十人数据面板使用。
 */
class LiveStateService {
  constructor(history) {
    this.history = history;
    this.last = null;
    this.lastAt = 0;
    this.pending = false;
  }

  _req(endpoint, auth, timeout = 1800) {
    return this.history._request('GET', endpoint, auth, timeout).catch(() => null);
  }

  _cell(entry, localCellId, team, side) {
    const cid = Number(entry?.championId) > 0 ? String(entry.championId) : '';
    return {
      champion: cid,
      me: Number(entry?.cellId) === Number(localCellId),
      name: '',
      party: '',
      team,
      side,
      items: [],
      augments: [],
      summonerId: entry?.summonerId || null,
    };
  }

  async poll(force = false) {
    const now = Date.now();
    if (!force && now - this.lastAt < 2800) return this.last;
    if (this.pending) return this.last;
    this.pending = true;
    try {
      const st = await this.history.status();
      if (!st.connected) {
        this.lastAt = now;
        this.last = {
          client: {
            connected: false, phase: 'None', queueName: '', gameId: '',
            champion: '', side: '', availability: 'offline',
            allies: [], enemies: [], summonerRevision: 0, searchSeconds: 0,
          },
          live: { selected: [], stage: 0, roster: [], readState: 'waiting', recognition: 'on' },
        };
        return this.last;
      }
      const auth = this.history._ensureAuth();
      const [phaseRaw, gameflow, cs, currentChampion, chatMe] = await Promise.all([
        this._req('/lol-gameflow/v1/gameflow-phase', auth),
        this._req('/lol-gameflow/v1/session', auth),
        this._req('/lol-champ-select/v1/session', auth),
        this._req('/lol-champ-select/v1/current-champion', auth),
        this._req('/lol-chat/v1/me', auth),
      ]);
      const phase = typeof phaseRaw === 'string' ? phaseRaw : 'None';
      const gameId = String(gameflow?.gameData?.gameId || '');
      const queueId = gameflow?.gameData?.queueId;
      let queueName = '';
      if (phase === 'ChampSelect') queueName = '海克斯大乱斗';
      else if (phase === 'InProgress') queueName = ({ 2400: '海克斯大乱斗', 450: '极地大乱斗', 440: '极地大乱斗' })[queueId] || '对局中';
      else if (phase === 'Lobby' || phase === 'Matchmaking') queueName = '大厅';

      const client = {
        connected: true,
        phase,
        queueName,
        gameId: /^[1-9][0-9]{0,23}$/.test(gameId) ? gameId : '',
        champion: '',
        side: '',
        availability: chatMe?.availability || 'online',
        allies: [],
        enemies: [],
        summonerRevision: (auth.puuid || '').length || 1,
        searchSeconds: 0,
      };
      const live = { selected: [], stage: 0, roster: [], readState: 'waiting', recognition: 'on' };

      const myTeam = Array.isArray(cs?.myTeam) ? cs.myTeam : [];
      const theirTeam = Array.isArray(cs?.theirTeam) ? cs.theirTeam : [];
      const localCellId = cs?.localPlayerCellId;
      const side = myTeam.some(c => c.cellId === localCellId) ? 'blue' : 'red';

      if (myTeam.length || theirTeam.length) {
        const allies = myTeam.map(c => this._cell(c, localCellId, 'ally', side));
        const enemies = theirTeam.map(c => this._cell(c, localCellId, 'enemy', side === 'blue' ? 'red' : 'blue'));
        const me = allies.find(c => c.me);
        this.lastRoster = [...allies, ...enemies];
        client.allies = allies;
        client.enemies = enemies;
        client.side = side;
        client.champion = me?.champion || '';
        live.selected = [...allies, ...enemies].map(c => c.champion).filter(Boolean);
        live.stage = 2;
        live.roster = this.lastRoster;
        live.readState = me?.champion ? 'ok' : 'waiting';
      } else if (Number(currentChampion) > 0) {
        const cid = String(currentChampion);
        const roster = (this.lastRoster || []).map(c => ({ ...c }));
        const mine = roster.find(c => c.me);
        if (mine) mine.champion = cid;
        else roster.push({ champion: cid, me: true, name: '', party: '', team: 'ally', side: 'blue', items: [], augments: [], summonerId: null });
        client.champion = cid;
        client.allies = roster.filter(c => c.team === 'ally');
        client.enemies = roster.filter(c => c.team === 'enemy');
        client.side = roster.find(c => c.me)?.side || 'blue';
        live.selected = roster.map(c => c.champion).filter(Boolean);
        live.roster = roster;
        live.stage = 0;
        live.readState = 'ok';
      }

      this.lastAt = now;
      this.last = { client, live };
      return this.last;
    } finally {
      this.pending = false;
    }
  }
}

module.exports = { LiveStateService };
