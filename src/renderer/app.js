const api = window.aramlab;
const $ = (s) => document.querySelector(s);
const esc = (s) => String(s ?? '').replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
const asset = (rel) => rel ? `aramlab://asset/pack/${String(rel).replace(/^\/+/, '')}` : '';
const pct = (v) => `${((v ?? 0) * 100).toFixed(2)}%`;

const PAGES = [
  ['recognize', '识别与辅助'],
  ['history', '战绩查询'],
  ['rankings', '海克斯评级'],
  ['champions', '英雄'],
  ['items', '装备'],
  ['settings', '设置'],
];
let current = 'recognize';
let renderSeq = 0;
let assistTimer = null;
let champTimer = null;
let lastAutoChampId = null;
let autoState = null;
const recState = { championId: null, pickedIds: [], ocrCards: [], elapsedMs: 0, confidence: 0.25 };

async function call(fn, ...args) {
  const r = await fn(...args);
  if (!r || !r.ok) throw new Error(r?.error || '调用失败');
  return r.data;
}
function toast(msg) {
  const el = $('#toast');
  el.textContent = msg;
  el.classList.remove('hidden');
  clearTimeout(toast._t);
  toast._t = setTimeout(() => el.classList.add('hidden'), 2600);
}

function renderNav() {
  $('#nav-items').innerHTML = PAGES.map(([id, label]) =>
    `<button data-page="${id}" class="${id === current ? 'active' : ''}"><span class="dot"></span>${label}</button>`
  ).join('');
  $('#page-title').textContent = PAGES.find(p => p[0] === current)[1];
  $('#nav-items').querySelectorAll('button').forEach(b => b.onclick = () => {
    current = b.dataset.page;
    renderNav();
    render();
  });
}

async function render() {
  const seq = ++renderSeq;
  if (champTimer) { clearInterval(champTimer); champTimer = null; }
  if (assistTimer) { clearInterval(assistTimer); assistTimer = null; }
  const box = $('#content');
  box.innerHTML = '<div class="card">加载中…</div>';
  try {
    if (current === 'recognize') return await pageRecognize(box);
    if (current === 'history') return await pageHistory(box);
    if (current === 'rankings') return await pageRankings(box);
    if (current === 'champions') return await pageChampions(box);
    if (current === 'items') return await pageItems(box);
    if (current === 'settings') return await pageSettings(box);
  } catch (e) {
    if (seq !== renderSeq) return;
    box.innerHTML = `<div class="card" style="color:var(--red)">加载失败：${esc(e.message)}</div>`;
  }
}

const RARITY_CN = { silver: '银色', gold: '金色', prismatic: '棱彩' };
const tierClass = (t) => `tier-${String(t || '?').replace(/[^A-Za-z?]/g, '')}`;
const deltaText = (d) => d == null ? '—' : `${d >= 0 ? '+' : ''}${(d * 100).toFixed(2)}pp`;

async function championOptions(selected) {
  const champs = await call(api.data.champions, { sort: 'rank', limit: 300 });
  return `<option value="">全局统计（不限英雄）</option>` + champs.map(c =>
    `<option value="${c.id}" ${String(c.id) === String(selected || '') ? 'selected' : ''}>${esc(c.name)} · ${c.tier} ${pct(c.winRate)}</option>`
  ).join('');
}

function renderRecResults(box) {
  const area = $('#rec-results');
  if (!area) return;
  const cards = recState.ocrCards || [];
  if (!cards.length) {
    area.innerHTML = `<div class="card" style="color:var(--muted);line-height:1.9">
      游戏中开启「自动识别」后，会在海克斯三选一界面自动抓屏并即时刷新下方推荐；也可手动「截取屏幕识别」「导入截图」或「剪贴板识别」。<br />
      本地 ONNX 模型检测卡牌 → PP-OCR 识别名称 → 结合统计胜率给出评级与推荐；首次识别需加载约 42 MB 模型（1–3 秒），之后常驻内存。
    </div>`;
    return;
  }
  const ids = cards.map(c => c.augmentId).filter(Boolean);
  const picked = recState.pickedIds;
  api.rating.evaluate({ augmentIds: ids, championId: recState.championId || null, pickedIds: picked })
    .then(ev => {
      const byId = new Map(ev.items.map(x => [x.id, x]));
      area.innerHTML = `<div class="section-title">识别结果 · ${cards.length} 张卡 · 耗时 ${recState.elapsedMs} ms</div>
        <div class="grid-rec">${cards.map((c, i) => {
          const r = c.augmentId ? byId.get(c.augmentId) : null;
          const rarity = r?.rarity || '';
          return `<div class="rec-card ${r?.recommended ? 'best' : ''} ${!r ? 'unknown' : ''}">
            ${r?.recommended ? '<span class="rec-best-tag">推荐</span>' : ''}
            <div class="rec-head">
              <img class="rec-icon" src="${asset(r?.icon)}" alt="" />
              <div style="min-width:0">
                <div class="rec-name">${esc(r?.name || c.augmentName || '未识别')}</div>
                <div class="rec-sub">${rarity ? `<span class="rarity-${rarity}">${RARITY_CN[rarity] || rarity}</span> · ` : ''}置信度 ${pct(c.matchScore || 0)}</div>
              </div>
              <div class="rec-tier tier ${tierClass(r?.tier)}">${esc(r?.tier || '?')}</div>
            </div>
            <div class="rec-metrics">
              <div>胜率<b class="${(r?.effectiveWinRate ?? 0) >= 0.5 ? 'win-up' : 'win-down'}">${r?.effectiveWinRate != null ? pct(r.effectiveWinRate) : '—'}</b></div>
              <div>相对基准<b>${deltaText(r?.delta ?? (r?.effectiveWinRate != null ? r.effectiveWinRate - 0.5 : null))}</b></div>
              <div>全局排名<b>${r?.augmentRank ? '#' + r.augmentRank : '—'}</b></div>
              <div>样本<b>${r?.globalSampleCount ? Number(r.globalSampleCount).toLocaleString() : '—'}</b></div>
            </div>
            ${r?.reasons?.length ? `<div class="rec-reasons">${r.reasons.map(esc).join(' · ')}</div>` : ''}
            ${r?.tooltip ? `<div class="rec-desc">${esc(r.tooltip)}</div>` : (c.ocrLines.length ? `<div class="rec-desc">OCR: ${c.ocrLines.map(x => esc(x.text)).join(' / ')}</div>` : '')}
            <details style="color:var(--muted);font-size:11px"><summary>OCR 明细（${c.ocrLines.length} 行）</summary>
              ${c.ocrLines.map(l => `<div style="margin-top:3px">${esc(l.text)} <span class="badge">${pct(l.score)}</span>${l.match ? `<span class="badge ok">${esc(l.match.name)} ${pct(l.match.score)}</span>` : ''}</div>`).join('') || '<div>无文本行</div>'}
            </details>
            <div class="rec-actions">
              ${r ? `<button class="btn ${picked.includes(r.id) ? 'primary' : ''}" data-pick="${r.id}">${picked.includes(r.id) ? '已选中' : '标记为已选'}</button>` : ''}
              ${r ? `<button class="btn" data-detail="${r.id}">评级详情</button>` : ''}
            </div>
          </div>`;
        }).join('')}</div>
        <div class="section-title">本局已选海克斯（影响协同加成）</div>
        <div class="card"><div class="picked-bar" id="picked-bar">
          ${picked.length ? picked.map(id => {
            const g = ev.items.find(x => x.id === id);
            return `<span class="chip"><img src="${asset(g?.icon)}" alt="" />${esc(g?.name || '#' + id)}<button data-remove="${id}">×</button></span>`;
          }).join('') : '<span style="color:var(--muted)">暂无已选。识别后点击「标记为已选」，下一轮会按组合胜率计算协同加成。</span>'}
          <button class="btn" id="clear-picked" style="margin-left:auto">清空</button>
        </div></div>`;
      area.querySelectorAll('[data-pick]').forEach(b => b.onclick = () => {
        const id = b.dataset.pick;
        recState.pickedIds = recState.pickedIds.includes(id) ? recState.pickedIds.filter(x => x !== id) : [...recState.pickedIds, id];
        renderRecResults(box);
      });
      area.querySelectorAll('[data-remove]').forEach(b => b.onclick = () => {
        recState.pickedIds = recState.pickedIds.filter(x => x !== b.dataset.remove);
        renderRecResults(box);
      });
      area.querySelectorAll('[data-detail]').forEach(b => b.onclick = () => showAugmentDetail(b.dataset.detail));
      const clr = $('#clear-picked');
      if (clr) clr.onclick = () => { recState.pickedIds = []; renderRecResults(box); };
    })
    .catch(e => { area.innerHTML = `<div class="card" style="color:var(--red)">评级失败：${esc(e.message)}</div>`; });
}

async function pollChampSelect() {
  try {
    const c = await call(api.history.champSelect);
    if (current !== 'recognize' || !$('#champ-status')) return;
    const statusEl = $('#champ-status');
    const detailEl = $('#champ-detail');
    if (!c.active) {
      statusEl.className = 'badge';
      statusEl.textContent = c.connected ? '未在选人/对局中' : '客户端未运行';
      lastAutoChampId = null;
      return;
    }
    statusEl.className = 'badge ok';
    statusEl.textContent = c.phase === 'champ_select' ? '正在选人' : '对局中';
    if (!c.championId) {
      detailEl.innerHTML = '<div class="auto-info" style="margin-top:8px">已进入选人阶段，尚未锁定英雄…</div>';
      return;
    }
    const cid = String(c.championId);
    if (cid !== lastAutoChampId) {
      lastAutoChampId = cid;
      recState.championId = cid;
      const sel = $('#champion');
      if (sel) sel.value = cid;
      await call(api.assist.saveSettings, { championId: cid });
      renderRecResults($('#content'));
    }
    if ($('#champ-detail')?.dataset.champ === cid) return;
    detailEl.dataset.champ = cid;
    const top = await call(api.rating.rankings, { championId: cid, limit: 4, sort: 'score' });
    detailEl.innerHTML = `
      <div style="display:flex;align-items:center;gap:14px;margin-top:12px;flex-wrap:wrap">
        <img src="${asset(c.championIcon)}" style="width:56px;height:56px;border-radius:8px;background:#e9edf3" />
        <div><div style="font-size:16px;font-weight:700">${esc(c.championName)} <span class="tier tier-${c.tier || '?'}">${esc(c.tier || '?')}</span></div>
          <div class="auto-info">${esc(c.championTitle || '')} · 排名 #${c.rank ?? '—'} · 胜率 <b class="${(c.winRate ?? 0) >= .5 ? 'win-up' : 'win-down'}">${pct(c.winRate)}</b> · 选取率 ${pct(c.pickRate)} · ${Number(c.sampleCount).toLocaleString()} 场</div></div>
        <button class="btn" id="champ-detail-btn" style="margin-left:auto">英雄详情</button>
      </div>
      ${top.length ? `<div class="auto-info" style="margin-top:10px">该英雄适配最高的海克斯：${top.map(a => `<span class="chip" style="cursor:pointer" data-aug="${a.id}"><img class="aug-icon" src="${asset(a.icon)}" alt="" />${esc(a.name)} <span class="tier tier-${a.augmentTier || '?'}">${esc(a.augmentTier || '?')}</span> ${pct(a.score)}</span>`).join('')}</div>` : ''}`;
    $('#champ-detail-btn').onclick = () => showChampion(cid);
    detailEl.querySelectorAll('[data-aug]').forEach(el => el.onclick = () => showAugmentDetail(el.dataset.aug));
  } catch {}
}

async function pageRecognize(box) {
  const [s, status, ast] = await Promise.all([call(api.assist.settings), call(api.vision.status), call(api.auto.status)]);
  autoState = ast;
  recState.confidence = s.confThresh ?? 0.25;
  const region = s.captureRegion;
  box.innerHTML = `
    <div class="card" style="margin-bottom:14px">
      <div class="auto-panel">
        <strong>游戏中自动识别</strong>
        <button class="switch ${s.autoRecognize ? 'on' : ''}" id="sw-auto" title="开启/关闭自动识别"></button>
        <span class="badge" id="auto-phase"><span class="status-dot ${s.autoRecognize && ast.running ? '' : 'off'}"></span>${s.autoRecognize ? esc(ast.phase || '监听中') : '自动识别已暂停'}</span>
        <label style="color:var(--muted)">轮询间隔(ms)</label>
        <input type="number" id="auto-interval" min="1500" max="10000" step="500" value="${s.autoIntervalMs ?? 3000}" style="min-width:90px;width:90px" />
        <label style="color:var(--muted);display:flex;align-items:center;gap:6px"><input type="checkbox" id="auto-fg" ${s.autoOnlyForeground ? 'checked' : ''} style="min-width:auto;width:auto" />仅游戏前台</label>
        <label style="color:var(--muted);display:flex;align-items:center;gap:6px"><input type="checkbox" id="auto-top" ${s.autoAlwaysOnTop ? 'checked' : ''} style="min-width:auto;width:auto" />窗口置顶</label>
        <button class="btn" id="auto-history" style="margin-left:auto">识别记录</button>
      </div>
      <div class="auto-info" style="margin-top:8px">低配省电模式：仅一条调度循环，大厅不抓屏、选人结果缓存、选卡后冷却跳帧；游戏前台时本地 ONNX 识别三选一海克斯并刷新推荐，不读内存、不注入进程。</div>
      <div class="auto-info" style="margin-top:8px;display:flex;align-items:center;gap:10px;flex-wrap:wrap">
        <label style="display:flex;align-items:center;gap:6px;font-weight:700;color:var(--text)"><input type="checkbox" id="ov-enabled" ${s.overlayEnabled !== false ? 'checked' : ''} style="min-width:auto;width:auto" />原版风格评级浮窗</label>
        <button class="btn" id="ov-preview">预览浮窗</button>
        <span class="badge" id="ov-status">选英雄贴靠客户端显示数据条 · 选海克斯在卡片正下方显示评级角标</span>
      </div>
    </div>
    <div class="card" id="champ-card" style="margin-bottom:14px">
      <div class="auto-panel">
        <strong>选英雄实时评级</strong>
        <span class="badge" id="champ-status">等待客户端…</span>
        <span class="auto-info">进入选人阶段自动识别英雄，显示 S/A/B/C/D 评级、胜率、排名与该英雄推荐海克斯，并同步到识别推荐</span>
      </div>
      <div id="champ-detail"></div>
    </div>
    <div id="auto-history-holder"></div>
    <div class="card" style="margin-bottom:16px">
      <div class="toolbar" style="margin-bottom:10px">
        <select id="champion" style="min-width:220px">${await championOptions(s.championId)}</select>
        <button class="btn primary" id="btn-capture">截取屏幕识别</button>
        <button class="btn" id="btn-file">导入截图识别</button>
        <button class="btn" id="btn-clip">剪贴板识别</button>
        <button class="btn" id="btn-region">${region ? '已设区域' : '设置抓屏区域'}</button>
        <span class="badge ok" id="vision-status"><span class="status-dot"></span>${esc(status.backend)}</span>
      </div>
      <div class="toolbar" style="margin-bottom:0">
        <label style="color:var(--muted)">检测阈值</label>
        <input type="number" id="conf" step="0.05" min="0.05" max="0.9" value="${recState.confidence}" style="min-width:80px;width:80px" />
        <label style="color:var(--muted)">抓屏延迟(ms)</label>
        <input type="number" id="delay" min="0" max="10000" step="200" value="${s.captureDelayMs ?? 1200}" style="min-width:90px;width:90px" />
        <span class="badge" id="region-info">${region ? `区域 ${region.x},${region.y} ${region.w}×${region.h}` : '游戏窗口区域'}</span>
        <span id="rec-status" style="color:var(--muted)"></span>
      </div>
    </div>
    <div id="region-holder"></div>
    <div id="rec-results"></div>
    <details class="card" style="margin-top:16px">
      <summary style="cursor:pointer;font-weight:700">客户端辅助（自动接受对局 / 按键模拟）</summary>
      <div id="assist-holder" style="margin-top:10px"></div>
    </details>`;

  $('#sw-auto').onclick = async () => {
    const next = !$('#sw-auto').classList.contains('on');
    $('#sw-auto').classList.toggle('on', next);
    await call(api.assist.saveSettings, { autoRecognize: next });
    autoState = await call(api.auto.status);
    syncAutoUI();
    toast(next ? '游戏中自动识别已开启' : '自动识别已暂停');
  };
  $('#auto-interval').onchange = async e => {
    await call(api.assist.saveSettings, { autoIntervalMs: Math.max(1500, Math.min(10000, Number(e.target.value) || 3000)) });
    toast('轮询间隔已保存');
  };
  $('#auto-fg').onchange = async e => { await call(api.assist.saveSettings, { autoOnlyForeground: e.target.checked }); toast('已保存'); };
  $('#auto-top').onchange = async e => { await call(api.assist.saveSettings, { autoAlwaysOnTop: e.target.checked }); toast('已保存'); };
  $('#ov-enabled').onchange = async e => { await call(api.assist.saveSettings, { overlayEnabled: e.target.checked }); toast(e.target.checked ? '游戏内浮窗已开启' : '游戏内浮窗已关闭'); };
  $('#ov-preview').onclick = async () => { await call(api.overlay.preview); toast('浮窗预览 6 秒：先选人数据条，后卡片评级角标'); };
  $('#auto-history').onclick = async () => {
    const holder = $('#auto-history-holder');
    if (holder.innerHTML) { holder.innerHTML = ''; return; }
    const rows = await call(api.auto.history);
    holder.innerHTML = `<div class="card" style="margin-bottom:14px"><div class="toolbar" style="margin-bottom:8px">
      <strong>自动识别记录（最近 ${rows.length} 次）</strong><button class="btn danger" id="auto-clear" style="margin-left:auto">清空记录</button></div>
      ${rows.length ? rows.slice(0, 30).map(r => `<div class="form-row"><label>${new Date(r.at).toLocaleString('zh-CN')}</label>
        <span>${(r.cards || []).map(c => esc(c.augmentName || c.augmentId || '?')).join(' / ')}</span></div>`).join('') : '<div style="color:var(--muted)">暂无自动识别记录</div>'}
    </div>`;
    $('#auto-clear').onclick = async () => { await call(api.auto.clearHistory); holder.innerHTML = ''; toast('已清空'); };
  };

  $('#champion').onchange = async e => {
    recState.championId = e.target.value || null;
    await call(api.assist.saveSettings, { championId: recState.championId });
    renderRecResults(box);
  };
  $('#conf').onchange = async e => {
    recState.confidence = Math.min(0.9, Math.max(0.05, Number(e.target.value) || 0.25));
    await call(api.assist.saveSettings, { confThresh: recState.confidence });
    toast('阈值已保存');
  };
  $('#delay').onchange = async e => {
    await call(api.assist.saveSettings, { captureDelayMs: Math.max(0, Number(e.target.value) || 0) });
    toast('延迟已保存');
  };
  $('#btn-region').onclick = () => {
    const cur = region || { x: 0, y: 0, w: 0, h: 0 };
    const html = `<div class="card" style="margin-bottom:16px"><div class="toolbar" style="margin-bottom:0">
      <span style="color:var(--muted)">区域坐标 X Y 宽 高（全 0 = 全屏）</span>
      <input type="number" id="rx" value="${cur.x}" style="width:80px;min-width:80px" />
      <input type="number" id="ry" value="${cur.y}" style="width:80px;min-width:80px" />
      <input type="number" id="rw" value="${cur.w}" style="width:80px;min-width:80px" />
      <input type="number" id="rh" value="${cur.h}" style="width:80px;min-width:80px" />
      <button class="btn primary" id="save-region">保存</button><button class="btn" id="cancel-region">取消</button>
    </div></div>`;
    const holder = $('#region-holder');
    if (holder) { holder.innerHTML = html; }
    $('#save-region').onclick = async () => {
      const x = Number($('#rx').value) || 0, y = Number($('#ry').value) || 0;
      const w = Number($('#rw').value) || 0, h = Number($('#rh').value) || 0;
      const next = (w > 0 && h > 0) ? { x, y, w, h } : null;
      await call(api.assist.saveSettings, { captureRegion: next });
      toast(next ? '抓屏区域已保存' : '已恢复全屏');
      await pageRecognize(box);
    };
    $('#cancel-region').onclick = () => { const el = $('#region-holder'); if (el) el.innerHTML = ''; };
  };

  const run = async (fn) => {
    const st = $('#rec-status');
    st.textContent = '识别中（首次加载模型约需 1–3 秒）…';
    try {
      const r = await fn();
      if (!r || !r.ok) throw new Error(r?.error || '识别失败');
      recState.ocrCards = r.cards || [];
      recState.elapsedMs = r.elapsedMs || 0;
      st.textContent = `检测到 ${recState.ocrCards.length} 张卡`;
      renderRecResults(box);
    } catch (e) {
      st.textContent = '';
      toast('识别失败：' + e.message);
    }
  };
  $('#btn-capture').onclick = () => run(() => api.vision.capture({ delayMs: Number($('#delay').value) || 0 }));
  $('#btn-file').onclick = () => run(() => api.vision.analyzeFile());
  $('#btn-clip').onclick = () => run(() => api.vision.analyzeClipboard());

  mountAssistSection($('#assist-holder'), s);
  renderRecResults(box);
  await pollChampSelect();
  champTimer = setInterval(() => pollChampSelect().catch(() => {}), 5000);
}

async function pageHistory(box) {
  const [st, s] = await Promise.all([call(api.history.status), call(api.assist.settings)]);
  if (current !== 'history') return;
  let state = { queue: s.historyQueue ?? '2400', limit: s.historyLimit ?? 40 };
  box.innerHTML = `
    <div class="card" style="margin-bottom:14px">
      <div class="auto-panel">
        <strong>战绩查询</strong>
        <span class="badge ${st.connected ? 'ok' : 'off'}">${st.connected ? '已连接本地客户端' : '客户端未运行'}</span>
        ${st.summoner ? `<span>${esc(st.summoner.gameName)}${st.summoner.tagLine ? '#' + esc(st.summoner.tagLine) : ''} · Lv.${st.summoner.level}</span>` : ''}
        <span class="auto-info" style="margin-left:auto">只读本地 LCU 接口，不上传战绩</span>
      </div>
    </div>
    <div class="toolbar">
      <select id="h-queue">
        <option value="2400">海克斯大乱斗</option>
        <option value="aram">全部大乱斗</option>
        <option value="450">极地大乱斗</option>
        <option value="">全部模式</option>
      </select>
      <select id="h-limit"><option value="20">最近 20 场</option><option value="40">最近 40 场</option><option value="80">最近 80 场</option></select>
      <button class="btn primary" id="h-refresh">刷新战绩</button>
      <button class="btn" id="h-import">导入战绩 JSON</button>
      <span class="badge" id="h-source"></span>
    </div>
    <div id="h-body"></div>`;
  $('#h-queue').value = state.queue;
  $('#h-limit').value = String(state.limit);
  $('#h-queue').onchange = async e => { state.queue = e.target.value; await call(api.assist.saveSettings, { historyQueue: state.queue }); load(); };
  $('#h-limit').onchange = async e => { state.limit = Number(e.target.value); await call(api.assist.saveSettings, { historyLimit: state.limit }); load(); };
  $('#h-refresh').onclick = () => load();
  $('#h-import').onclick = async () => {
    try {
      const out = await call(api.history.importFile);
      if (out) { toast(`已导入 ${out.imported} 场战绩`); load(); }
    } catch (e) { toast('导入失败：' + e.message); }
  };

  const load = async () => {
    const body = $('#h-body');
    if (!body) return;
    body.innerHTML = '<div class="card">加载战绩中…</div>';
    try {
      const sum = await call(api.history.summary, state);
      if (current !== 'history' || !$('#h-body')) return;
      $('#h-source').textContent = sum.source === 'lcu' ? `本地客户端 · 共 ${sum.total} 场` : `离线导入数据 · ${sum.games} 场`;
      const stat = (label, value, sub) => `<div class="card"><div class="stat-label">${label}</div><div class="stat-value">${value}</div><div class="stat-sub">${sub}</div></div>`;
      const trend = sum.matches.slice(0, 10).reverse().map(m => `<i class="${m.win ? 'w' : 'l'}">${m.win ? '胜' : '负'}</i>`).join('');
      body.innerHTML = `
        <div class="cards stat-grid">
          ${stat('场次 / 胜场', `${sum.games} / ${sum.wins}`, sum.connected ? '来自本地客户端战绩' : '来自导入数据')}
          ${stat('胜率', pct(sum.winRate), `近 5 场 ${pct(sum.recentWinRate)}`)}
          ${stat('平均 KDA', sum.avgKda.toFixed(2), `${sum.avgKills.toFixed(1)} / ${sum.avgDeaths.toFixed(1)} / ${sum.avgAssists.toFixed(1)}`)}
          ${stat('平均时长', `${Math.round(sum.avgDurationSec / 60)} 分钟`, `场均经济 ${Math.round(sum.avgGold).toLocaleString()}`)}
        </div>
        <div class="section-title">最近战绩走势</div>
        <div class="card"><div class="trend-dots">${trend || '<span style="color:var(--muted)">暂无对局</span>'}</div></div>
        ${sum.topChampions.length ? `<div class="section-title">常用英雄</div><div class="card" style="display:flex;gap:12px;flex-wrap:wrap">
          ${sum.topChampions.map(c => `<div style="display:flex;align-items:center;gap:6px"><img src="${asset(c.icon)}" style="width:32px;height:32px;border-radius:5px" />${esc(c.name)} <span class="badge">${c.count} 场</span><span class="${c.winRate >= .5 ? 'win-up' : 'win-down'}">${pct(c.winRate)}</span></div>`).join('')}
        </div>` : ''}
        ${sum.topAugments.length ? `<div class="section-title">最常拿到 / 选中的海克斯</div><div class="card" style="display:flex;gap:10px;flex-wrap:wrap">
          ${sum.topAugments.map(a => `<span class="chip" style="cursor:pointer" data-aug="${a.id}"><img class="aug-icon" src="${asset(a.icon)}" alt="" />${esc(a.name)} ${a.tier ? `<span class="tier tier-${a.tier}">${a.tier}</span>` : ''}<span class="badge">${a.count} 场 · ${pct(a.winRate)}</span></span>`).join('')}
        </div>` : ''}
        <div class="section-title">对局列表（点击查看详情）</div>
        <div class="card"><table><thead><tr><th>时间</th><th>模式</th><th>结果</th><th>英雄</th><th>KDA</th><th>海克斯</th><th>时长</th></tr></thead><tbody>
          ${sum.matches.map(m => `<tr data-game="${m.gameId}" style="cursor:pointer">
            <td>${new Date(m.createdAt).toLocaleString('zh-CN', { month: '2-digit', day: '2-digit', hour: '2-digit', minute: '2-digit' })}</td>
            <td>${esc(m.queueName)}</td>
            <td class="${m.win ? 'result-win' : 'result-loss'}">${m.win ? '胜利' : '失败'}</td>
            <td style="display:flex;align-items:center;gap:7px"><img src="${asset(m.championIcon)}" style="width:28px;height:28px;border-radius:4px" />${esc(m.championName)}</td>
            <td class="kda">${m.kills}/${m.deaths}/${m.assists}</td>
            <td>${m.augments.length ? m.augments.map(a => `<span class="chip" style="margin:1px 2px 1px 0">${esc(a.name)}${a.tier ? ` <span class="tier tier-${a.tier}">${a.tier}</span>` : ''}</span>`).join('') : '<span style="color:var(--muted)">—</span>'}</td>
            <td>${Math.round(m.durationSec / 60)} 分</td>
          </tr>`).join('') || '<tr><td colspan="7" style="color:var(--muted)">暂无战绩。启动英雄联盟客户端后点击「刷新战绩」，或导入 LCU 战绩 JSON。</td></tr>'}
        </tbody></table></div>`;
      body.querySelectorAll('tr[data-game]').forEach(tr => tr.onclick = () => showMatchDetail(tr.dataset.game));
      body.querySelectorAll('[data-aug]').forEach(el => el.onclick = () => showAugmentDetail(el.dataset.aug));
    } catch (e) {
      body.innerHTML = `<div class="card" style="color:var(--red)">战绩加载失败：${esc(e.message)}</div>`;
    }
  };
  await load();
}

async function showMatchDetail(gameId) {
  try {
    const d = await call(api.history.match, gameId);
    const me = d.participants?.find(p => p.isSelf) || {};
    const teams = [100, 200].map(tid => {
      const rows = (d.participants || []).filter(p => p.teamId === tid);
      if (!rows.length) return '';
      return `<div class="section-title">${tid === 100 ? '蓝色方' : '红色方'}</div><div class="card"><table><thead><tr><th>召唤师</th><th>英雄</th><th>KDA</th><th>经济</th><th>海克斯</th></tr></thead><tbody>
        ${rows.map(p => `<tr style="${p.isSelf ? 'background:rgba(169,118,27,.08);font-weight:500' : ''}">
          <td>${esc(p.summonerName || '—')}${p.isSelf ? ' <span class="badge ok">我</span>' : ''}</td>
          <td style="display:flex;align-items:center;gap:6px"><img src="${asset(p.championIcon)}" style="width:26px;height:26px;border-radius:4px" />${esc(p.championName)}</td>
          <td class="kda">${p.kills}/${p.deaths}/${p.assists}</td><td>${p.goldEarned.toLocaleString()}</td>
          <td>${p.augments.map(a => esc(a.name)).join(' / ') || '—'}</td></tr>`).join('')}
      </tbody></table></div>`;
    }).join('');
    $('#drawer').innerHTML = `
      <div class="drawer-head"><img src="${asset(me.championIcon || d.championIcon)}" alt="" />
        <div><h2>${esc(d.queueName)} · <span class="${d.win ? 'result-win' : 'result-loss'}">${d.win ? '胜利' : '失败'}</span></h2>
        <div class="sb">${new Date(d.createdAt).toLocaleString('zh-CN')} · ${Math.round(d.durationSec / 60)} 分钟 · ${esc(d.gameVersion)}</div></div>
        <button class="close" id="close-drawer">关闭</button></div>
      <div class="cards stat-grid">
        <div class="card"><div class="stat-label">KDA</div><div class="stat-value">${me.kills}/${me.deaths}/${me.assists}</div><div class="stat-sub">等级 ${me.level}</div></div>
        <div class="card"><div class="stat-label">经济</div><div class="stat-value">${(me.goldEarned || 0).toLocaleString()}</div><div class="stat-sub">本场金币</div></div>
      </div>
      <div class="section-title">本场海克斯（点击查看评级）</div>
      <div class="card">${(me.augments || d.augments || []).length ? (me.augments || d.augments).map(a =>
        `<div class="form-row" style="cursor:pointer" data-detail="${a.id}"><label>${esc(a.name)}</label>
          ${a.tier ? `<span class="tier tier-${a.tier}">${a.tier}</span>` : ''}
          <span class="badge">${a.winRate != null ? pct(a.winRate) : '—'}</span></div>`).join('') : '<span class="badge">无记录</span>'}</div>
      <div class="section-title">本场装备</div>
      <div class="card" style="display:flex;gap:8px;flex-wrap:wrap">${(me.items || d.items || []).map(i => `<span class="chip"><img src="${asset(i.icon)}" alt="" />${esc(i.name)}</span>`).join('') || '<span class="badge">无记录</span>'}</div>
      ${teams}`;
    $('#drawer').classList.remove('hidden');
    $('#close-drawer').onclick = () => $('#drawer').classList.add('hidden');
    $('#drawer').querySelectorAll('[data-detail]').forEach(el => el.onclick = () => showAugmentDetail(el.dataset.detail));
  } catch (e) { toast('详情加载失败：' + e.message); }
}

async function pageRankings(box) {
  const s = await call(api.assist.settings);
  let state = { championId: s.championId || null, rarity: '', sort: 'score', query: '', limit: 60 };
  box.innerHTML = `
    <div class="toolbar">
      <select id="champion" style="min-width:210px">${await championOptions(state.championId)}</select>
      <select id="rarity"><option value="">全部稀有度</option><option value="silver">银色</option><option value="gold">金色</option><option value="prismatic">棱彩</option></select>
      <select id="sort"><option value="score">按适配胜率</option><option value="sampleCount">按样本数</option><option value="augmentRank">按全局排名</option><option value="championRank">按英雄内排名</option></select>
      <input id="q" placeholder="搜索海克斯名称" />
      <span class="badge" id="cnt"></span>
    </div>
    <div class="card"><table><thead><tr><th>级</th><th>海克斯</th><th>适配胜率</th><th>相对基准</th><th>全局胜率</th><th>样本</th><th>全局排名</th></tr></thead><tbody id="rows"></tbody></table></div>`;
  const load = async () => {
    const rows = await call(api.rating.rankings, state);
    $('#cnt').textContent = `${rows.length} 条` + (state.championId ? ' · 按英雄适配（贝叶斯平滑）' : ' · 全英雄统计');
    $('#rows').innerHTML = rows.map(r => `<tr data-aug="${r.id}" style="cursor:pointer">
      <td><span class="tier tier-${r.augmentTier || '?'}">${esc(r.augmentTier || '?')}</span></td>
      <td style="display:flex;align-items:center;gap:8px"><img class="aug-icon" src="${asset(r.icon)}" style="width:30px;height:30px" />${esc(r.name)} <span class="badge rarity-${r.rarity || ''}">${RARITY_CN[r.rarity] || ''}</span></td>
      <td class="${(r.score ?? 0) >= 0.5 ? 'win-up' : 'win-down'}"><b>${pct(r.score)}</b>${r.championWinRate != null ? `<div class="sb" style="color:var(--muted);font-size:10px">原始 ${pct(r.championWinRate)}</div>` : ''}</td>
      <td class="${(r.delta ?? 0) >= 0 ? 'win-up' : 'win-down'}">${deltaText(r.delta)}</td>
      <td>${r.augmentWinRate != null ? pct(r.augmentWinRate) : '—'}</td>
      <td>${Number(r.sampleCount || 0).toLocaleString()}</td>
      <td>${r.augmentRank ? '#' + r.augmentRank : '—'}</td>
    </tr>`).join('');
    $('#rows').querySelectorAll('[data-aug]').forEach(tr => tr.onclick = () => showAugmentDetail(tr.dataset.aug));
  };
  $('#champion').onchange = e => { state.championId = e.target.value || null; load(); };
  $('#rarity').onchange = e => { state.rarity = e.target.value; load(); };
  $('#sort').onchange = e => { state.sort = e.target.value; load(); };
  $('#q').oninput = e => { state.query = e.target.value; load(); };
  await load();
}

async function showAugmentDetail(id) {
  const [ev, syn] = await Promise.all([
    call(api.rating.evaluate, { augmentIds: [id] }),
    call(api.rating.synergies, id),
  ]);
  const r = ev.items[0];
  if (!r) { toast('无该海克斯数据'); return; }
  $('#drawer').innerHTML = `
    <div class="drawer-head"><img class="aug-icon" src="${asset(r.icon)}" alt="" style="width:64px;height:64px;border-radius:8px" /><div><h2>${esc(r.name)}</h2>
      <div class="sb"><span class="rarity-${r.rarity || ''}">${RARITY_CN[r.rarity] || ''}</span> · 全局排名 ${r.augmentRank ? '#' + r.augmentRank : '—'} · 胜率 ${r.augmentWinRate != null ? pct(r.augmentWinRate) : '—'}</div></div>
      <button class="close" id="close-drawer">关闭</button></div>
    <div class="card" style="line-height:1.8">${esc(r.tooltip || '暂无描述')}</div>
    <div class="section-title">评级与样本</div>
    <div class="card"><div class="form-row"><label>综合评级</label><span class="tier tier ${tierClass(r.tier)}" style="font-size:16px">${esc(r.tier)}</span></div>
      <div class="form-row"><label>全局样本</label><span>${Number(r.globalSampleCount || 0).toLocaleString()} 场</span></div>
      <div class="form-row"><label>可用阶段</label><span>${(r.availableStages || []).map(x => '阶段 ' + x).join(' / ') || '—'}</span></div>
      ${r.champion ? `<div class="form-row"><label>当前英雄适配</label><span>${pct(r.champion.winRate)}（${Number(r.champion.sampleCount).toLocaleString()} 场，${deltaText(r.champion.delta)}）</span></div>` : ''}
    </div>
    ${r.bestChampions?.length ? `<div class="section-title">适配最佳英雄</div><div class="card">${r.bestChampions.map(c => `<div class="form-row"><label>${esc(c.name)}</label><span class="win-up">${pct(c.winRate)}</span><span class="badge">${deltaText(c.delta)}</span><span class="badge">${Number(c.sampleCount).toLocaleString()} 场</span></div>`).join('')}</div>` : ''}
    <div class="section-title">高频组合协同</div>
    <div class="card">${syn.length ? syn.map(x => `<div class="form-row"><label>${esc(x.withName)}</label><span class="${x.winRate >= .5 ? 'win-up' : 'win-down'}">${pct(x.winRate)}</span><span class="badge">${Number(x.sampleCount).toLocaleString()} 场</span></div>`).join('') : '暂无足够样本'}</div>`;
  $('#drawer').classList.remove('hidden');
  $('#close-drawer').onclick = () => $('#drawer').classList.add('hidden');
}

async function pageChampions(box) {
  const roles = await call(api.data.roles);
  let state = { query: '', sort: 'rank', tier: '' };
  box.innerHTML = `
    <div class="toolbar">
      <input id="q" placeholder="搜索英雄名称 / 称号 / 拼音 / ID" />
      <select id="sort"><option value="rank">按排名</option><option value="winRate">按胜率</option><option value="pickRate">按选取率</option><option value="sampleCount">按样本数</option></select>
      <select id="tier"><option value="">全部评级</option>${['S', 'A', 'B', 'C', 'D'].map(t => `<option value="${t}">${t} 级</option>`).join('')}</select>
      <span class="badge" id="cnt"></span>
    </div>
    <div id="list" class="grid-champ"></div>`;
  const load = async () => {
    const rows = await call(api.data.champions, state);
    $('#cnt').textContent = `${rows.length} 个英雄 · ${Object.keys(roles).length} 类定位`;
    $('#list').innerHTML = rows.map(c => `<div class="champ" data-id="${c.id}">
      <img src="${asset(c.icon)}" alt="" />
      <div style="min-width:0"><div class="nm">${esc(c.name)}</div><div class="sb"><span class="tier tier-${c.tier}">${c.tier}</span> #${c.rank} · ${esc(c.title)}</div></div>
      <div class="wr ${c.winRate >= .5 ? 'win-up' : 'win-down'}">${pct(c.winRate)}<div class="sb">${pct(c.pickRate)}</div></div>
    </div>`).join('');
    $('#list').querySelectorAll('.champ').forEach(el => el.onclick = () => showChampion(el.dataset.id));
  };
  $('#q').oninput = e => { state.query = e.target.value; load(); };
  $('#sort').onchange = e => { state.sort = e.target.value; load(); };
  $('#tier').onchange = e => { state.tier = e.target.value; load(); };
  await load();
}

async function showChampion(id) {
  const d = await call(api.data.championDetail, id);
  if (!d) { toast('无该英雄统计详情'); return; }
  const st = d.stats;
  const res = d.resource || {};
  const skills = d.skills || {};
  const rect = (title, rows, render) => `<div class="section-title">${title}</div><div class="card">${rows && rows.length ? rows.slice(0, 10).map(render).join('') : '<span class="badge">无数据</span>'}</div>`;
  const s = st.champion?.stats || {};
  $('#drawer').innerHTML = `
    <div class="drawer-head"><img src="${asset(res.icon)}" alt="" /><div><h2>${esc(res.name || '#' + id)}</h2><div class="sb">${esc(res.title || '')} · ${(res.roles || []).join(' / ')}</div></div>
      <button class="close" id="close-drawer">关闭</button></div>
    <div class="cards stat-grid">
      <div class="card"><div class="stat-label">胜率</div><div class="stat-value ${s.winRate >= .5 ? 'win-up' : 'win-down'}">${pct(s.winRate)}</div><div class="stat-sub">排名 #${st.champion?.rank} · ${st.champion?.tier}</div></div>
      <div class="card"><div class="stat-label">选取率</div><div class="stat-value">${pct(s.pickRate)}</div><div class="stat-sub">${Number(s.sampleCount || 0).toLocaleString()} 场</div></div>
      <div class="card"><div class="stat-label">KDA</div><div class="stat-value">${(s.kda || 0).toFixed(2)}</div><div class="stat-sub">${s.kills} / ${s.deaths} / ${s.assists}</div></div>
      <div class="card"><div class="stat-label">平均经济</div><div class="stat-value">${Math.round(s.goldEarned || 0).toLocaleString()}</div><div class="stat-sub">参团率 ${pct(s.killParticipation)}</div></div>
    </div>
    <div class="section-title">技能</div><div class="card" style="display:flex;gap:10px;flex-wrap:wrap">
      ${Object.entries(skills).map(([k, v]) => `<div style="text-align:center;width:56px"><img src="${asset(v.icon)}" style="width:48px;height:48px;border-radius:6px" /><div class="sb">${k} · ${esc(v.name || '')}</div></div>`).join('')}
    </div>
    ${rect('召唤师技能 · 使用频率', st.summoners, r => `<div class="form-row"><label>${(r.spells || []).map(x => d.spells?.[x.id]?.name || '#' + x.id).join(' + ')}</label><span>${pct(r.winRate)}</span><span class="badge">${pct(r.pickRate)}</span></div>`)}
    ${rect('常见海克斯 · 使用频率', st.augments, r => `<div class="form-row"><label>${esc(r.name || '#' + (r.id || ''))}</label><span>${pct(r.winRate)}</span><span class="badge">${pct(r.pickRate)}</span></div>`)}
    ${rect('常见装备 · 使用频率', st.items, r => `<div class="form-row"><label>${esc(r.name || '#' + (r.id || ''))}</label><span>${pct(r.winRate)}</span><span class="badge">${pct(r.pickRate)}</span></div>`)}
    ${rect('出装方案 · 使用频率', st.builds, r => `<div class="form-row"><label>${(r.items || []).map(x => '#' + (x.id ?? x)).join(' · ') || esc(r.name || '方案')}</label><span>${pct(r.winRate)}</span><span class="badge">${pct(r.pickRate)}</span></div>`)}`;
  $('#drawer').classList.remove('hidden');
  $('#close-drawer').onclick = () => $('#drawer').classList.add('hidden');
}

async function pageItems(box) {
  box.innerHTML = `<div class="toolbar"><input id="q" placeholder="搜索装备名称" /><span class="badge" id="cnt"></span></div><div id="list" class="grid-items"></div>`;
  const load = async () => {
    const rows = await call(api.data.items, { query: $('#q').value });
    $('#cnt').textContent = `${rows.length} 件装备`;
    $('#list').innerHTML = rows.map(i => `<div class="item"><img src="${asset(i.icon)}" alt="" /><div><div class="nm">${esc(i.name)}</div><div class="sb">${i.priceTotal ? i.priceTotal + ' 金币' : '不可购买'}</div></div></div>`).join('');
  };
  $('#q').oninput = load;
  await load();
}

/** 客户端辅助（已合并进「识别与辅助」页，不包含客户端窗口列表） */
function mountAssistSection(holder, s) {
  let watchOn = false;
  holder.innerHTML = `
    <div class="form-row"><label>启用辅助<span class="hint">关闭时所有自动动作均不执行</span></label><button class="switch ${s.enabled ? 'on' : ''}" id="sw-enabled"></button></div>
    <div class="form-row"><label>自动接受对局<span class="hint">检测到标题含「接受 / Accept」的窗口时触发，不会读取游戏内存</span></label><button class="switch ${s.autoAccept ? 'on' : ''}" id="sw-accept"></button></div>
    <div class="form-row"><label>接受方式：按键 VK<span class="hint">默认 32 = 空格</span></label><input type="number" id="vk" value="${s.acceptKeyVK}" /></div>
    <div class="form-row"><label>或点击屏幕坐标<span class="hint">留空则用上面的按键；坐标需按你的屏幕分辨率校准</span></label>
      <input type="number" id="cx" placeholder="X" value="${s.acceptClick?.x ?? ''}" style="width:80px" />
      <input type="number" id="cy" placeholder="Y" value="${s.acceptClick?.y ?? ''}" style="width:80px" /></div>
    <div class="form-row"><label>轮询间隔（毫秒）</label><input type="number" id="poll" value="${s.pollMs}" /></div>
    <div style="display:flex;gap:10px;margin-top:14px"><button class="btn primary" id="save">保存设置</button><button class="btn" id="watch">启动监听</button></div>
    <div class="section-title">手动操作与日志</div>
    <div class="card" style="margin-top:10px">
      <div style="display:flex;gap:10px;flex-wrap:wrap;margin-bottom:12px">
        <button class="btn" id="test-key">发送空格键</button>
        <button class="btn danger" id="clear-log">清空日志</button>
      </div>
      <div class="log" id="log"></div>
    </div>`;

  const refreshLog = async () => {
    const log = $('#log');
    if (!log) return;
    const rows = await call(api.assist.log);
    log.innerHTML = rows.map(r => `[${r.time}] ${esc(r.msg)}`).join('<br>') || '<span class="badge">暂无操作记录</span>';
    log.scrollTop = log.scrollHeight;
  };
  const toggle = (id, key) => {
    const el = $(id);
    el.onclick = async () => {
      const next = !el.classList.contains('on');
      el.classList.toggle('on', next);
      await call(api.assist.saveSettings, { [key]: next });
      toast('已切换');
    };
  };
  toggle('#sw-enabled', 'enabled');
  toggle('#sw-accept', 'autoAccept');
  $('#save').onclick = async () => {
    const x = $('#cx').value.trim(), y = $('#cy').value.trim();
    const patch = {
      acceptKeyVK: Number($('#vk').value) || 32,
      pollMs: Math.max(500, Number($('#poll').value) || 1500),
      acceptClick: (x !== '' && y !== '') ? { x: Number(x), y: Number(y) } : null,
    };
    await call(api.assist.saveSettings, patch);
    toast('设置已保存');
    await refreshLog();
  };
  $('#watch').onclick = async () => {
    watchOn = !watchOn;
    await call(watchOn ? api.assist.start : api.assist.stop);
    $('#watch').textContent = watchOn ? '停止监听' : '启动监听';
    $('#watch').classList.toggle('primary', !watchOn);
    toast(watchOn ? '监听已启动' : '监听已停止');
  };
  $('#test-key').onclick = async () => { await call(api.assist.key, 32); await refreshLog(); };
  $('#clear-log').onclick = async () => { await refreshLog(); };
  refreshLog().catch(() => {});
  assistTimer = setInterval(() => {
    if (current === 'recognize' && $('#log')) refreshLog().catch(() => {});
    else { clearInterval(assistTimer); assistTimer = null; }
  }, 3000);
}

async function pageSettings(box) {
  const snap = await call(api.data.snapshot);
  box.innerHTML = `
    <div class="section-title">版本信息</div>
    <div class="card">
      <div class="form-row"><label>数据版本</label><span class="badge ok">${esc(snap.gameVersion)} · ${esc(snap.dataDate)}</span></div>
      <div class="form-row"><label>样本总量</label><span>${snap.allMatches.toLocaleString()} 场（高分段 ${snap.highMatches.toLocaleString()}）</span></div>
      <div class="form-row"><label>数据快照构建时间</label><span>${new Date(snap.buildTimeUnixMs).toLocaleString('zh-CN')}</span></div>
    </div>
    <div class="section-title">本版本边界</div>
    <div class="card" style="line-height:1.9;color:var(--muted)">
      · 核心：本地 ONNX 视觉识别（YOLO 卡牌检测 + PP-OCRv6 文本识别）＋ 基于 <code>data/stats.zip</code> 的海克斯卡评级与推荐<br />
      · 游戏中自动识别：定时抓取游戏窗口并自动识别海克斯三选一，去重后即时刷新推荐（可在识别与辅助页开关）<br />
      · 选英雄实时评级：只读 LCU 选人会话，自动显示当前英雄 S/A/B/C/D 评级、胜率、排名与适配最高的海克斯<br />
      · 战绩查询：只读本地 LCU 接口读取当前召唤师海克斯大乱斗战绩，可导入 JSON 离线查看；不上传、不联网<br />
      · 已移除：联网账号、云同步、设备管理、付费入口，以及大模型 AI 诊断 / AI 问答<br />
      · 保留：英雄评级与详情、海克斯评级榜、装备图鉴、窗口级客户端辅助<br />
      · 全部模型与数据都在本地 <code>models/</code> 与 <code>data/</code>；不读游戏内存、不注入进程
    </div>`;
}

function syncAutoUI() {
  const el = $('#auto-phase');
  if (!el || !autoState) return;
  const running = autoState.enabled && autoState.running;
  el.innerHTML = `<span class="status-dot ${running ? '' : 'off'}"></span>${running ? esc(autoState.phase || '监听中') : '自动识别已暂停'}${autoState.game ? ` · ${esc(autoState.game.process || autoState.game.title)}` : ''}`;
  const sw = $('#sw-auto');
  if (sw) sw.classList.toggle('on', !!autoState.enabled);
  const ov = $('#ov-status');
  if (ov) ov.textContent = autoState.overlay && autoState.overlay !== 'hidden'
    ? `浮窗显示中：${autoState.overlay === 'champion' ? '英雄评级' : '海克斯评级'}`
    : '选英雄显示三候选评级 · 选卡显示三选一推荐';
}

api.on('auto:status', s => { autoState = s; syncAutoUI(); });
api.on('auto:result', payload => {
  recState.ocrCards = payload.cards || [];
  recState.elapsedMs = payload.elapsedMs || 0;
  if (current === 'recognize') {
    const st = $('#rec-status');
    if (st) st.textContent = `自动识别 · ${recState.ocrCards.length} 张卡`;
    renderRecResults($('#content'));
  }
  toast(`游戏中自动识别到 ${recState.ocrCards.length} 张海克斯卡，已更新推荐`);
});

api.auto.status().then(s => { autoState = s; syncAutoUI(); }).catch(() => {});
call(api.data.snapshot).then(snap => {
  $('#version').textContent = `数据版本 ${snap.gameVersion} · ${snap.dataDate} · ${(snap.allMatches / 1e6).toFixed(1)}M 场`;
}).catch(() => {});

renderNav();
render();
