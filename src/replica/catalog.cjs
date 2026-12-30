'use strict';
const fs = require('node:fs');
const path = require('node:path');
const { ZipReader } = require('../main/zip.cjs');

/** 由原版数据包构建与原版 WebView2 宿主完全一致的 catalog 消息。 */
class CatalogService {
  constructor(root) {
    this.root = root;
    this.resDir = path.join(root, 'data', 'resources', 'zh-CN', 'resources');
    this.statsZip = new ZipReader(path.join(root, 'data', 'stats.zip'));
    this.snapshot = JSON.parse(fs.readFileSync(path.join(root, 'data', 'snapshot.json'), 'utf8'));
    this.catalog = this._build();
    this.champById = new Map(this.catalog.champions.map(c => [Number(c.id), c]));
    this.detailCache = new Map();
  }

  _res(name) {
    return JSON.parse(fs.readFileSync(path.join(this.resDir, name), 'utf8'));
  }

  _build() {
    const champs = this._res('champions.json');
    const skills = this._res('champion-skills.json');
    const items = this._res('items.json');
    const augments = this._res('augments.json');
    const spells = this._res('summoner-spells.json');
    const archetypes = this._res('archetypes.json');
    const roles = this._res('roles.json');
    const maps = this._res('maps.json');

    const champions = Object.entries(champs).map(([id, v]) => ({
      id: Number(id),
      ...v,
      skills: skills[id] || {},
    })).sort((a, b) => a.id - b.id);

    const allRank = this.statsZip.readJson('stats/all/champion-rankings.json')?.rows || [];
    const highRank = this.statsZip.readJson('stats/high/champion-rankings.json')?.rows || [];
    const allAvg = this.statsZip.readJson('stats/all/champion-performance-averages.json')?.averages || {};
    const highAvg = this.statsZip.readJson('stats/high/champion-performance-averages.json')?.averages || {};
    const rarity = this.statsZip.readJson('stats/all/augment-rarity.json');

    // 稀有度映射到海克斯字典
    const rarityByStage = {};
    for (const [stage, blk] of Object.entries(rarity?.stages || {})) {
      for (const row of blk.rows || []) {
        (rarityByStage[row.rarity] ||= []).push(Number(stage));
      }
    }
    const augMap = {};
    let extra = {};
    try { extra = JSON.parse(fs.readFileSync(path.join(this.root, 'data', 'augment-rarity.json'), 'utf8')) || {}; } catch {}
    for (const [id, v] of Object.entries(augments)) {
      augMap[id] = {
        id: Number(id),
        ...v,
        rarity: extra[id] || v.rarity || undefined,
        stages: rarityByStage,
      };
    }

    return {
      version: this.snapshot.gameVersion || '16.23',
      key: `${this.snapshot.gameVersion || '16.23'}-${this.snapshot.dataDate || 'local'}`,
      dataDate: this.snapshot.dataDate || '',
      date: this.snapshot.dataDate || '2026-01-01',
      matches: this.snapshot.allMatches || 0,
      highMatches: this.snapshot.highMatches || 0,
      assetBase: 'https://assets.aramlab/',
      champions,
      items,
      augments: augMap,
      spells,
      archetypes,
      roles,
      maps,
      rankings: {
        all: allRank.map(r => ({ ...r, games: r.sampleCount ?? r.games ?? 0 })),
        high: highRank.map(r => ({ ...r, games: r.sampleCount ?? r.games ?? 0 })),
      },
      averages: { all: allAvg, high: highAvg },
      samples: { all: true, high: highRank.length > 0 },
    };
  }

  championDetail(id, sample = 'all') {
    const sampleKey = sample === 'high' ? 'high' : 'all';
    const cacheKey = `${Number(id)}|${sampleKey}`;
    if (this.detailCache.has(cacheKey)) return this.detailCache.get(cacheKey);
    const key = `stats/${sampleKey}/champion-details/${Number(id)}.json`;
    const d = this.statsZip.readJson(key);
    if (!d) return null;
    const aug = (x) => ({
      ...x,
      games: x.sampleCount ?? x.games ?? 0,
      rarity: this.catalog.augments[String(x.id)]?.rarity || undefined,
    });
    const stats = { ...(d.champion?.stats || {}), games: d.champion?.stats?.sampleCount ?? 0 };
    const skills = (d.skills || []).map(x => ({ ...x, games: x.sampleCount ?? 0 }));
    const summoners = (d.summoners || []).map(x => ({ ...x, games: x.sampleCount ?? 0 }));
    const builds = (d.builds?.filtered?.archetypes || []).map(a => ({
      ...a, games: a.sampleCount ?? 0,
      profiles: (a.profiles || []).map(p => ({
        ...p, games: p.sampleCount ?? 0,
        items: (p.itemSet || []).map(i => i.id),
        routes: (p.routes || []).map(r => ({
          ...r, games: r.sampleCount ?? 0,
          order: (r.purchaseOrder || []).map(i => i.id),
          later: r.later || [],
          starters: r.starters || [],
        })),
      })),
    }));
    const baseWin = stats.winRate ?? 0.5;
    const routines = (d.augmentCombinations || []).slice(0, 40).map((c, i) => {
      const ids = c.augmentIds || [];
      const lift = (c.winRate ?? baseWin) - baseWin;
      const rating = lift >= 0.09 ? 'SSS' : lift >= 0.06 ? 'SS' : lift >= 0.04 ? 'S' : lift >= 0.02 ? 'A' : 'B';
      return {
        id: `combo-${i}-${ids.join('-')}`,
        title: ids.map(x => this.catalog.augments[String(x)]?.name || `#${x}`).join(' + '),
        rating,
        liftPp: lift * 100,
        winRate: c.winRate ?? 0,
        games: c.sampleCount ?? 0,
        core: ids.map(x => ({ id: x, name: this.catalog.augments[String(x)]?.name || `#${x}` })),
        optional: [],
      };
    });
    const stages = {};
    for (const [k, arr] of Object.entries(d.augments?.stages || {})) {
      stages[k] = (arr || []).map(aug);
    }
    const out = {
      champion: Number(id),
      sample: sampleKey,
      stats,
      augments: (d.augments?.all || []).map(aug),
      stages,
      skills,
      summoners,
      spells: summoners,
      builds,
      routines,
      items: d.items || {},
    };
    if (this.detailCache.size > 200) this.detailCache.clear();
    this.detailCache.set(cacheKey, out);
    return out;
  }

  champion(id) { return this.champById.get(Number(id)) || null; }
}

module.exports = { CatalogService };
