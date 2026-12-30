'use strict';
const fs = require('node:fs');
const path = require('node:path');

const TIER_ORDER = { S: 0, A: 1, B: 2, C: 3, D: 4 };

/** 基于本地 stats.zip 统计的海克斯卡评级与推荐（确定性规则，无大模型）。 */
class RatingService {
  constructor(root) {
    this.root = root;
    this.loaded = false;
    this.global = {};
    this.byChampion = {};
    this.combinations = [];
    this.comboIndex = new Map();
  }

  /** 首次评级/查询时再加载 5MB 统计文件，避免拖慢启动。 */
  _ensure() {
    if (this.loaded) return;
    const file = path.join(this.root, 'data', 'augment-ratings.json');
    const raw = JSON.parse(fs.readFileSync(file, 'utf8'));
    this.global = raw.global;
    this.byChampion = raw.byChampion;
    this.combinations = raw.combinations || [];
    this.comboIndex = new Map();
    for (const c of this.combinations) {
      const [a, b] = c.ids;
      for (const [k, v] of [[`${a}|${b}`, b], [`${b}|${a}`, a]]) {
        if (!this.comboIndex.has(k)) this.comboIndex.set(k, []);
        this.comboIndex.get(k).push({ withId: v, winRate: c.winRate, sampleCount: c.sampleCount });
      }
    }
    this.loaded = true;
  }

  _tierFromScore(score, sampleCount) {
    if (score == null) return '?';
    if (sampleCount < 300) {
      if (score >= 0.55) return 'S?';
      if (score >= 0.52) return 'A?';
      return 'B?';
    }
    if (score >= 0.535) return 'S';
    if (score >= 0.515) return 'A';
    if (score >= 0.495) return 'B';
    if (score >= 0.475) return 'C';
    return 'D';
  }

  /** 对识别出的 3 张卡（或任意数量）做评级与推荐。 */
  evaluate({ augmentIds = [], championId = null, pickedIds = [], sample = 'all' } = {}) {
    this._ensure();
    const unique = [...new Set(augmentIds.map(String).filter(Boolean))];
    const champRows = championId ? new Map((this.byChampion[String(championId)] || []).map(r => [r.id, r])) : null;
    const picked = [...new Set(pickedIds.map(String).filter(Boolean))];

    const items = unique.map(id => {
      const g = this.global[id] || null;
      const cr = champRows ? champRows.get(id) : null;
      const base = g ? g.augmentWinRate : null;
      const effective = cr ? cr.score : base;
      const baseline = championId && cr ? cr.winRate - cr.delta : 0.5;
      const delta = effective != null ? effective - baseline : null;

      // 协同：与已选海克斯的配对统计
      let synergyBonus = 0;
      const synergies = [];
      if (picked.length && this.comboIndex.has(id)) {
        for (const p of picked) {
          const hits = (this.comboIndex.get(id) || []).filter(x => x.withId === p);
          for (const h of hits) {
            const weight = Math.min(1, h.sampleCount / 500);
            const bonus = Math.max(0, (h.winRate - 0.5)) * weight * 0.35;
            synergyBonus += bonus;
            synergies.push({ withId: p, withName: (this.global[p] || {}).name || `#${p}`, winRate: h.winRate, sampleCount: h.sampleCount });
          }
        }
      }
      const finalScore = effective != null ? effective + synergyBonus : null;
      const tier = champRows && cr ? (cr.augmentTier || this._tierFromScore(effective, cr.sampleCount))
        : (g ? (g.augmentTier || this._tierFromScore(effective, g.sampleCount)) : '?');

      const reasons = [];
      if (effective != null) reasons.push(`全局胜率 ${(effective * 100).toFixed(2)}%`);
      if (cr) reasons.push(`该英雄适配 ${(cr.winRate * 100).toFixed(2)}%（${cr.sampleCount.toLocaleString()} 场）`);
      if (delta != null) reasons.push(`${delta >= 0 ? '+' : ''}${(delta * 100).toFixed(2)}pp`);
      if (synergies.length) reasons.push(`已选组合协同 +${(synergyBonus * 100).toFixed(2)}pp`);

      return {
        id,
        name: g ? g.name : `#${id}`,
        slug: g ? g.slug : '',
        icon: g ? g.icon : null,
        rarity: g ? g.rarity : null,
        tooltip: g ? g.tooltip : '',
        augmentWinRate: base,
        augmentRank: g ? g.augmentRank : null,
        augmentTier: g ? g.augmentTier : null,
        globalSampleCount: g ? g.sampleCount : 0,
        champion: cr ? {
          winRate: cr.winRate, tier: cr.tier, rank: cr.rank,
          sampleCount: cr.sampleCount, pickRate: cr.pickRate,
          score: cr.score, delta: cr.delta, availableStages: cr.availableStages,
        } : null,
        availableStages: g ? g.availableStages : [],
        bestChampions: g ? g.bestChampions : [],
        synergies,
        synergyBonus: Number(synergyBonus.toFixed(4)),
        effectiveWinRate: effective,
        score: finalScore,
        tier,
        reasons,
      };
    });

    items.sort((a, b) => (b.score ?? -1) - (a.score ?? -1));
    const best = items.length >= 2 ? items[0] : null;
    for (const it of items) it.recommended = !!(best && it.id === best.id && (it.score ?? 0) > 0.5);
    return { items, championId, sample, pickedIds: picked, recommendedId: best && best.recommended ? best.id : null };
  }

  /** 海克斯排行榜：可按英雄、稀有度、排序筛选。 */
  rankings({ championId = null, rarity = '', sort = 'winRate', query = '', limit = 60 } = {}) {
    this._ensure();
    let rows;
    if (championId && this.byChampion[String(championId)]) {
      rows = this.byChampion[String(championId)].map(r => {
        const g = this.global[r.id] || {};
        return {
          id: r.id, name: g.name || `#${r.id}`, icon: g.icon, rarity: g.rarity,
          tooltip: g.tooltip, championWinRate: r.winRate, championTier: r.tier,
          championRank: r.rank, score: r.score, delta: r.delta,
          sampleCount: r.sampleCount, augmentWinRate: r.augmentWinRate,
          augmentTier: r.augmentTier, augmentRank: r.augmentRank,
          globalSampleCount: g.sampleCount || 0,
        };
      });
    } else {
      rows = Object.values(this.global).filter(g => g.augmentWinRate != null).map(g => ({
        id: g.id, name: g.name, icon: g.icon, rarity: g.rarity, tooltip: g.tooltip,
        championWinRate: null, championTier: null, championRank: null,
        score: g.augmentWinRate, delta: g.augmentWinRate - 0.5,
        sampleCount: g.sampleCount, augmentWinRate: g.augmentWinRate,
        augmentTier: g.augmentTier, augmentRank: g.augmentRank,
        globalSampleCount: g.sampleCount,
      }));
    }
    const q = String(query || '').trim().toLowerCase();
    if (rarity) rows = rows.filter(r => r.rarity === rarity);
    if (q) rows = rows.filter(r => r.name.toLowerCase().includes(q) || r.id === q);
    const key = ['score', 'sampleCount', 'augmentRank', 'championRank'].includes(sort) ? sort : 'score';
    if (key === 'augmentRank' || key === 'championRank') {
      rows.sort((a, b) => (a[key] ?? 9999) - (b[key] ?? 9999));
    } else {
      rows.sort((a, b) => (b[key] ?? -1) - (a[key] ?? -1));
    }
    return rows.slice(0, Math.min(Number(limit) || 60, 300));
  }

  synergiesFor(id) {
    this._ensure();
    return (this.comboIndex.get(String(id)) || []).slice().sort((a, b) => b.sampleCount - a.sampleCount).slice(0, 12)
      .map(x => ({ ...x, withName: (this.global[x.withId] || {}).name || `#${x.withId}` }));
  }
}

module.exports = { RatingService };
