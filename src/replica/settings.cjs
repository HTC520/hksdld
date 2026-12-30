'use strict';
const fs = require('node:fs');
const path = require('node:path');

const DEFAULTS = {
  automationPaused: false, instantPick: true, instantSwap: true,
  autoBenchList: false, autoBenchDelay: 0, autoBenchPriority: [],
  autoSpells: true, flashSlot: 'none', spellPolicy: 'winrate',
  injectItems: true, autoAccept: true, acceptDelay: 1,
  presence: 'unchanged', autoCloseFinishedGame: false, autoPlayAgain: false,
  lobbyInvites: 'off', autoSubmitHighlights: false, highlightShowTag: false,
  spellTimer: false, spellTimerHotkey: [17, 84], autoHonor: false,
  teammateReputation: false, teammateBlock: false, sharePrompt: false,
  honorPolicy: 'party_first', language: 'zh-CN', theme: 'system',
  closeAction: 'exit', startWithWindows: false, performance: 'normal',
  captureMode: 'auto', hideCapture: true, matchUpload: false,
  dataPanel: true, teamSide: true, premade: true, recent: true,
  leaderboard: false, spellHint: true, liveEquipment: true,
  openingEquipment: true, shopPanel: true, equipmentOpacity: 22,
  equipmentInterval: 2, equipmentLinger: 3, panelHotkey: [9],
  augmentRecognition: true, comboHint: true, skillHint: true,
  gamePremade: true, cardOverlay: true, cardWinRate: true,
  cardPickRate: true, cardDelta: true, lowSampleHint: true,
  lowSampleThreshold: 600, cardBadge: 'combo', sample: 'high',
  homeBackground: '',
};

class ReplicaSettings {
  constructor(root) {
    this.file = path.join(root, 'data', 'replica-settings.json');
    this.values = { ...DEFAULTS };
    try {
      const saved = JSON.parse(fs.readFileSync(this.file, 'utf8'));
      if (saved && typeof saved === 'object') Object.assign(this.values, saved);
    } catch {}
    // 离线版关闭云端相关默认行为
    this.values.matchUpload = false;
    this.values.autoSubmitHighlights = false;
  }

  get() { return { ...this.values }; }

  set(patch) {
    if (!patch || typeof patch !== 'object' || Array.isArray(patch)) return false;
    let changed = false;
    for (const [k, v] of Object.entries(patch)) {
      if (!(k in DEFAULTS)) continue;
      const def = DEFAULTS[k];
      if (Array.isArray(def)) {
        if (!Array.isArray(v)) continue;
      } else if (typeof def === 'boolean') {
        if (typeof v !== 'boolean') continue;
      } else if (typeof def === 'number') {
        if (typeof v !== 'number' || !Number.isFinite(v)) continue;
      } else if (typeof v !== 'string') continue;
      this.values[k] = v;
      changed = true;
    }
    if (changed) {
      try { fs.writeFileSync(this.file, JSON.stringify(this.values, null, 2), 'utf8'); } catch {}
    }
    return changed;
  }
}

module.exports = { ReplicaSettings, DEFAULTS };
