'use strict';
const fs = require('node:fs');
const path = require('node:path');
const { ZipReader } = require('./zip.cjs');

/** 纯本地静态数据服务：英雄/强化/装备图鉴 + 统计查询，不含任何 AI/推荐/网络同步。 */
class DataService {
  constructor(root) {
    this.root = root;
    this.dataDir = path.join(root, 'data');
    this.assetsDir = path.join(root, 'assets');
    this.resDir = path.join(this.dataDir, 'resources', 'zh-CN', 'resources');
    this.packDir = path.join(this.assetsDir, 'pack');
    this.zip = new ZipReader(path.join(this.dataDir, 'stats.zip'));

    const readRes = (name) => JSON.parse(fs.readFileSync(path.join(this.resDir, name), 'utf8'));
    this.res = {
      champions: readRes('champions.json'),
      skills: readRes('champion-skills.json'),
      augments: readRes('augments.json'),
      items: readRes('items.json'),
      spells: readRes('summoner-spells.json'),
      roles: readRes('roles.json'),
      maps: readRes('maps.json'),
      archetypes: readRes('archetypes.json'),
    };
    this.snapshot = JSON.parse(fs.readFileSync(path.join(this.dataDir, 'snapshot.json'), 'utf8'));

    this.rankings = this.zip.readJson('stats/all/champion-rankings.json').rows;
    this.averages = this.zip.readJson('stats/all/champion-performance-averages.json').averages;
    this.rarity = this.zip.readJson('stats/all/augment-rarity.json');
    this.rankById = new Map(this.rankings.map(r => [r.id, r]));
    this.detailCache = new Map();
  }

  getSnapshot() {
    return {
      dataDate: this.snapshot.dataDate,
      gameVersion: this.snapshot.gameVersion,
      allMatches: this.snapshot.allMatches,
      highMatches: this.snapshot.highMatches,
      buildTimeUnixMs: this.snapshot.buildTimeUnixMs,
      counts: {
        champions: Object.keys(this.res.champions).length,
        augments: Object.keys(this.res.augments).length,
        items: Object.keys(this.res.items).length,
      },
    };
  }

  getOverview() {
    return {
      snapshot: this.getSnapshot(),
      averages: this.averages,
      rarityStages: this.rarity.stages,
      topChampions: this.rankings.slice(0, 10).map(r => this._championRow(r)),
    };
  }

  _championRow(rankRow) {
    const id = String(rankRow.id);
    const info = this.res.champions[id] || {};
    return {
      id,
      name: info.name || `#${id}`,
      title: info.title || '',
      slug: info.slug || '',
      icon: info.icon || null,
      roles: info.roles || [],
      rank: rankRow.rank,
      tier: rankRow.tier,
      winRate: rankRow.winRate,
      pickRate: rankRow.pickRate,
      blueWinRate: rankRow.blueWinRate,
      redWinRate: rankRow.redWinRate,
      sampleCount: rankRow.sampleCount,
    };
  }

  getChampions({ query = '', sort = 'rank', tier = '', limit = 300 } = {}) {
    let rows = this.rankings.map(r => this._championRow(r));
    if (query) {
      const q = String(query).trim().toLowerCase();
      rows = rows.filter(c => c.name.toLowerCase().includes(q) || c.title.toLowerCase().includes(q) || c.slug.toLowerCase().includes(q) || c.id === q);
    }
    if (tier) rows = rows.filter(c => c.tier === tier);
    const key = ['rank', 'winRate', 'pickRate', 'sampleCount'].includes(sort) ? sort : 'rank';
    rows.sort((a, b) => key === 'rank' ? a.rank - b.rank : (b[key] ?? 0) - (a[key] ?? 0));
    return rows.slice(0, Math.min(Number(limit) || 300, 500));
  }

  getChampionDetail(id) {
    const key = String(id);
    const name = `stats/all/champion-details/${key}.json`;
    if (!this.zip.has(name)) return null;
    if (!this.detailCache.has(key)) this.detailCache.set(key, this.zip.readJson(name));
    const detail = this.detailCache.get(key);
    return {
      id: key,
      resource: this.res.champions[key] || null,
      skills: this.res.skills[key] || null,
      rankRow: this.rankById.get(Number(key)) || null,
      stats: detail,
    };
  }

  getAugments({ query = '', rarity = '' } = {}) {
    const rows = Object.entries(this.res.augments).map(([id, a]) => ({
      id,
      name: a.name || `#${id}`,
      slug: a.slug || '',
      icon: a.icon || null,
      tooltip: this._tooltipText(a.tooltip),
    }));
    const q = String(query).trim().toLowerCase();
    return rows.filter(a => (!q || a.name.toLowerCase().includes(q) || a.slug.toLowerCase().includes(q)) && (!rarity || a.name.includes(rarity))).sort((a, b) => a.name.localeCompare(b.name, 'zh-CN'));
  }

  getItems({ query = '' } = {}) {
    const rows = Object.entries(this.res.items).map(([id, it]) => ({
      id,
      name: it.name || `#${id}`,
      icon: it.icon || null,
      priceTotal: it.priceTotal || 0,
      categories: it.categories || [],
    }));
    const q = String(query).trim().toLowerCase();
    return rows.filter(i => !q || i.name.toLowerCase().includes(q)).sort((a, b) => a.name.localeCompare(b.name, 'zh-CN'));
  }

  getSpells() {
    return Object.entries(this.res.spells).map(([id, s]) => ({ id, name: s.name || `#${id}`, icon: s.icon || null }));
  }

  getRoles() { return this.res.roles; }

  _tooltipText(tooltip) {
    if (!tooltip || !Array.isArray(tooltip.blocks)) return '';
    return tooltip.blocks.map(b => (b.spans || []).map(s => s.text || s.label || '').join('')).filter(Boolean).join(' ');
  }

  assetPath(rel) {
    const clean = String(rel || '').replace(/\\/g, '/').replace(/^\/+/, '');
    const full = path.resolve(this.packDir, clean);
    if (!full.startsWith(path.resolve(this.packDir) + path.sep)) return null;
    return fs.existsSync(full) ? full : null;
  }
}

module.exports = { DataService };
