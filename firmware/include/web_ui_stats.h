#pragma once
#include <pgmspace.h>

static const char STATS_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="uk">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Статистика MUST</title>
<style>
  :root {
    --bg:#0f172a; --card:#1e293b; --border:#334155; --text:#f1f5f9;
    --muted:#94a3b8; --ok:#22c55e; --warn:#f59e0b; --err:#ef4444;
    --acc:#38bdf8; --night:#818cf8;
  }
  * { box-sizing:border-box; margin:0; padding:0; font-family:system-ui,-apple-system,sans-serif; }
  body { background:var(--bg); color:var(--text); padding:18px 16px 32px; max-width:960px; margin:auto; }
  header { display:flex; justify-content:space-between; align-items:center; flex-wrap:wrap; gap:10px; margin-bottom:16px; }
  h1 { font-size:1.2rem; font-weight:700; }
  .nav { display:flex; align-items:center; gap:8px; flex-wrap:wrap; }
  .pill { padding:5px 12px; border-radius:999px; font-size:.8rem; font-weight:600; background:var(--card); border:1px solid var(--border); color:var(--text); text-decoration:none; }
  .pill:hover { background:#334155; }
  .toolbar { display:flex; justify-content:space-between; align-items:center; flex-wrap:wrap; gap:10px; margin-bottom:14px; }
  .seg { display:inline-flex; background:var(--card); border:1px solid var(--border); border-radius:10px; padding:3px; gap:3px; }
  .seg button { background:transparent; border:none; color:var(--muted); padding:6px 12px; border-radius:7px; font-size:.8rem; font-weight:600; cursor:pointer; transition:.15s; }
  .seg button.active { background:#334155; color:var(--text); }
  .seg button:hover:not(.active) { color:var(--text); }
  .btn-sm { padding:7px 13px; border-radius:9px; background:#334155; color:var(--text); text-decoration:none; font-size:.8rem; font-weight:600; display:inline-flex; align-items:center; gap:6px; }
  .btn-sm:hover { background:#475569; }
  .kpi-grid { display:grid; grid-template-columns:repeat(4, 1fr); gap:12px; margin-bottom:16px; }
  @media (max-width: 820px) { .kpi-grid { grid-template-columns:repeat(2, 1fr); } }
  @media (max-width: 480px) { .kpi-grid { grid-template-columns:1fr; } }
  .card { background:var(--card); border:1px solid var(--border); border-radius:14px; padding:15px 16px; display:flex; flex-direction:column; gap:6px; }
  .label { font-size:.73rem; text-transform:uppercase; letter-spacing:.06em; color:var(--muted); font-weight:600; }
  .big { font-size:1.55rem; font-weight:700; line-height:1.15; font-variant-numeric:tabular-nums; }
  .big .unit { font-size:.9rem; font-weight:500; color:var(--muted); margin-left:3px; }
  .sub { font-size:.78rem; color:var(--muted); line-height:1.35; }
  .sub strong { color:#e2e8f0; font-weight:600; }
  .sub a { color:var(--acc); text-decoration:none; }
  .panel { background:var(--card); border:1px solid var(--border); border-radius:16px; padding:16px 18px; margin-bottom:16px; position:relative; }
  .panel-head { display:flex; justify-content:space-between; align-items:center; flex-wrap:wrap; gap:10px; margin-bottom:12px; }
  .panel-head h2 { font-size:.82rem; text-transform:uppercase; letter-spacing:.06em; color:var(--muted); }
  .legend { display:flex; gap:14px; flex-wrap:wrap; font-size:.78rem; color:var(--muted); margin-bottom:8px; }
  .lg-dot { display:inline-block; width:9px; height:9px; border-radius:3px; margin-right:5px; vertical-align:middle; }
  .chart-wrap { position:relative; width:100%; }
  canvas { width:100%; height:240px; display:block; touch-action:pan-y; }
  .tip {
    position:absolute; pointer-events:none; display:none; z-index:10;
    background:#0b1220; border:1px solid #475569; border-radius:10px;
    padding:9px 11px; font-size:.78rem; line-height:1.45; color:var(--text);
    box-shadow:0 8px 24px rgba(0,0,0,.45); min-width:165px;
  }
  .tip-title { font-weight:700; margin-bottom:4px; color:#fff; border-bottom:1px solid #263449; padding-bottom:3px; }
  .tip-row { display:flex; justify-content:space-between; gap:12px; font-variant-numeric:tabular-nums; }
  .tip-row span:first-child { color:var(--muted); }
  table { width:100%; border-collapse:collapse; font-size:.83rem; }
  th, td { text-align:left; padding:7px 8px; border-bottom:1px solid #263449; white-space:nowrap; }
  th { color:var(--muted); font-weight:600; font-size:.76rem; }
  td.num, th.num { text-align:right; font-variant-numeric:tabular-nums; }
  tr.today td { color:#fff; font-weight:600; background:rgba(56,189,248,.07); }
  tfoot tr td { border-top:1px solid #475569; border-bottom:none; font-weight:700; color:#e2e8f0; background:rgba(15,23,42,.35); }
  tfoot tr.avg td { border-top:1px solid #263449; font-weight:600; color:var(--muted); }
</style>
</head>
<body>
  <header>
    <h1>📊 Статистика енергії</h1>
    <div class="nav">
      <a href="/" class="pill">← Головна</a>
      <a href="/settings" class="pill">⚙ Налаштування</a>
      <a href="/dev" class="pill">Dev</a>
      <a href="/update" class="pill">OTA</a>
    </div>
  </header>

  <div class="toolbar">
    <div class="seg" id="rangeSeg">
      <button data-days="7">7 днів</button>
      <button data-days="14" class="active">14 днів</button>
      <button data-days="31">30 днів</button>
    </div>
    <a class="btn-sm" href="/api/stats.csv" download>⬇ Завантажити CSV</a>
  </div>

  <section class="kpi-grid">
    <div class="card">
      <div class="label">🏠 Спожито домом</div>
      <div class="big" id="kpiLoad">--<span class="unit">кВт·год</span></div>
      <div class="sub" id="kpiLoadSub">Середнє: --</div>
    </div>
    <div class="card">
      <div class="label">🔌 З мережі</div>
      <div class="big" id="kpiGrid">--<span class="unit">кВт·год</span></div>
      <div class="sub" id="kpiGridSub">--</div>
    </div>
    <div class="card">
      <div class="label">💰 Вартість</div>
      <div class="big" id="kpiCost">--</div>
      <div class="sub" id="kpiCostSub">--</div>
    </div>
    <div class="card">
      <div class="label">🔋 Без світла</div>
      <div class="big" id="kpiOutage">--</div>
      <div class="sub" id="kpiBattSub">Від АКБ: --</div>
    </div>
  </section>

  <section class="panel">
    <div class="panel-head">
      <h2 id="chartTitle">Споживання по днях</h2>
      <div class="seg" id="modeSeg">
        <button data-mode="energy" class="active">Енергія</button>
        <button data-mode="outage">Без світла</button>
        <button data-mode="cost">Вартість</button>
      </div>
    </div>
    <div class="legend" id="chartLegend"></div>
    <div class="chart-wrap">
      <canvas id="barChart"></canvas>
      <div id="chartTip" class="tip"></div>
    </div>
  </section>

  <section class="panel">
    <div class="panel-head">
      <h2>📅 Детальна таблиця</h2>
      <span id="daysCountLabel" style="font-size:.78rem;color:var(--muted);"></span>
    </div>
    <div style="overflow-x:auto;">
      <table>
        <thead>
          <tr>
            <th>Дата</th>
            <th class="num">Всього (дім)</th>
            <th class="num">З мережі</th>
            <th class="num">Ніч</th>
            <th class="num">Заряд АКБ</th>
            <th class="num">Від АКБ</th>
            <th class="num">Без світла</th>
            <th class="num" id="costTh" style="display:none;">Вартість</th>
          </tr>
        </thead>
        <tbody id="tblBody">
          <tr><td colspan="8" style="color:var(--muted);">Завантаження...</td></tr>
        </tbody>
        <tfoot id="tblFoot"></tfoot>
      </table>
    </div>
  </section>

<script>
const $ = id => document.getElementById(id);

let rawData = { tariff_active: false, tariff_day: 0, tariff_night: 0, days: [] };
let selectedRange = 14;
let chartMode = 'energy';
let chartSlots = [];
let hoverIdx = -1;

function fmtDur(min) {
  const m = Math.round(min || 0);
  if (m <= 0) return '—';
  const h = Math.floor(m / 60);
  const rm = m % 60;
  return h > 0 ? `${h} год ${rm} хв` : `${rm} хв`;
}

function shortDate(d) {
  return (d && d.length >= 10) ? `${d.slice(8, 10)}.${d.slice(5, 7)}` : (d || '—');
}

function getSlice() {
  return (rawData.days || []).slice(0, selectedRange);
}

function renderKPIs(rows) {
  const n = rows.length || 1;
  const sum = key => rows.reduce((a, r) => a + (Number(r[key]) || 0), 0);

  const loadSum  = sum('load_kwh');
  const gridSum  = sum('grid_kwh');
  const nightSum = sum('grid_night_kwh');
  const chgSum   = sum('chg_kwh');
  const disSum   = sum('dis_kwh');
  const battMin  = sum('batt_min');
  const costSum  = sum('cost');
  const daySum   = Math.max(0, gridSum - nightSum);

  $('kpiLoad').innerHTML = `${loadSum.toFixed(2)}<span class="unit">кВт·год</span>`;
  $('kpiLoadSub').innerHTML = `Середнє: <strong>${(loadSum / n).toFixed(2)}</strong> кВт·год/день`;

  $('kpiGrid').innerHTML = `${gridSum.toFixed(2)}<span class="unit">кВт·год</span>`;
  if (nightSum > 0.005) {
    const nightPct = gridSum > 0 ? Math.round((nightSum / gridSum) * 100) : 0;
    $('kpiGridSub').innerHTML = `День: <strong>${daySum.toFixed(2)}</strong> • Ніч: <strong>${nightSum.toFixed(2)}</strong> (${nightPct}%)`;
  } else {
    $('kpiGridSub').innerHTML = `Середнє: <strong>${(gridSum / n).toFixed(2)}</strong> кВт·год/день`;
  }

  if (rawData.tariff_active) {
    $('kpiCost').textContent = costSum.toFixed(2);
    const rateTxt = rawData.tariff_night > 0
      ? `${rawData.tariff_day.toFixed(2)} / ${rawData.tariff_night.toFixed(2)}`
      : `${rawData.tariff_day.toFixed(2)}`;
    $('kpiCostSub').innerHTML = `Середнє: <strong>${(costSum / n).toFixed(2)}</strong>/день • Тариф ${rateTxt}`;
  } else {
    $('kpiCost').textContent = '—';
    $('kpiCostSub').innerHTML = `Тариф не задано (<a href="/settings">налаштувати</a>)`;
  }

  $('kpiOutage').textContent = battMin > 0 ? fmtDur(battMin) : '0 хв';
  $('kpiBattSub').innerHTML = `Від АКБ: <strong>${disSum.toFixed(2)}</strong> • Заряд: <strong>${chgSum.toFixed(2)}</strong> кВт·год`;
}

function updateLegend() {
  const el = $('chartLegend');
  if (chartMode === 'energy') {
    $('chartTitle').textContent = 'Енергія по днях (кВт·год)';
    el.innerHTML = `
      <span><i class="lg-dot" style="background:var(--acc)"></i>Дім</span>
      <span><i class="lg-dot" style="background:var(--ok)"></i>Мережа (день)</span>
      <span><i class="lg-dot" style="background:var(--night)"></i>Мережа (ніч)</span>
      <span><i class="lg-dot" style="background:var(--warn)"></i>Від АКБ</span>
    `;
  } else if (chartMode === 'outage') {
    $('chartTitle').textContent = 'Час без світла по днях (год)';
    el.innerHTML = `<span><i class="lg-dot" style="background:var(--warn)"></i>Робота від батареї (години)</span>`;
  } else {
    $('chartTitle').textContent = 'Орієнтовна вартість по днях';
    el.innerHTML = `<span><i class="lg-dot" style="background:var(--ok)"></i>Вартість енергії з мережі</span>`;
  }
}

function niceMax(val, minTop) {
  const v = Math.max(val, minTop);
  const mag = Math.pow(10, Math.floor(Math.log10(v)));
  const norm = v / mag;
  const step = norm <= 1.2 ? 1.2 : (norm <= 2 ? 2 : (norm <= 5 ? 5 : 10));
  return Math.ceil((v / (step * mag / 4))) * (step * mag / 4);
}

function drawChart() {
  updateLegend();
  const cv = $('barChart');
  const dpr = window.devicePixelRatio || 1;
  const w = cv.clientWidth || 600;
  const h = cv.clientHeight || 240;
  cv.width = w * dpr;
  cv.height = h * dpr;
  const ctx = cv.getContext('2d');
  ctx.scale(dpr, dpr);
  ctx.clearRect(0, 0, w, h);

  const rows = getSlice().slice().reverse(); // chronological: oldest -> today
  chartSlots = [];

  if (!rows.length) {
    ctx.fillStyle = '#94a3b8';
    ctx.font = '13px system-ui,sans-serif';
    ctx.textAlign = 'center';
    ctx.fillText('Немає даних для відображення', w / 2, h / 2);
    return;
  }

  if (chartMode === 'cost' && !rawData.tariff_active) {
    ctx.fillStyle = '#94a3b8';
    ctx.font = '13px system-ui,sans-serif';
    ctx.textAlign = 'center';
    ctx.fillText('Вкажіть тариф у /settings, щоб бачити графік вартості', w / 2, h / 2);
    return;
  }

  const pad = { l: 46, r: 14, t: 14, b: 28 };
  const pw = w - pad.l - pad.r;
  const ph = h - pad.t - pad.b;

  let maxVal = 0;
  if (chartMode === 'energy') {
    rows.forEach(r => { maxVal = Math.max(maxVal, r.load_kwh, r.grid_kwh, r.dis_kwh); });
    maxVal = niceMax(maxVal * 1.1, 1);
  } else if (chartMode === 'outage') {
    rows.forEach(r => { maxVal = Math.max(maxVal, (r.batt_min || 0) / 60); });
    maxVal = niceMax(maxVal * 1.15, 1);
  } else {
    rows.forEach(r => { maxVal = Math.max(maxVal, r.cost || 0); });
    maxVal = niceMax(maxVal * 1.15, 5);
  }

  // Grid lines & Y-axis labels
  ctx.strokeStyle = '#263449';
  ctx.lineWidth = 1;
  ctx.font = '11px system-ui,sans-serif';
  ctx.fillStyle = '#94a3b8';

  for (let i = 0; i <= 4; i++) {
    const y = pad.t + (ph * i) / 4;
    ctx.beginPath();
    ctx.moveTo(pad.l, y);
    ctx.lineTo(w - pad.r, y);
    ctx.stroke();

    const val = maxVal * (1 - i / 4);
    const lbl = chartMode === 'outage'
      ? (val >= 10 ? Math.round(val) + 'г' : val.toFixed(1) + 'г')
      : (val >= 100 ? Math.round(val) : val.toFixed(1));
    ctx.textAlign = 'right';
    ctx.fillText(lbl, pad.l - 7, y + 4);
  }

  const n = rows.length;
  const slotW = pw / n;
  const maxGroupW = chartMode === 'energy' ? 46 : 32;
  const groupW = Math.min(maxGroupW, Math.max(8, slotW * 0.72));
  const labelEvery = Math.max(1, Math.ceil(44 / slotW));

  const yOf = v => pad.t + ph * (1 - Math.min(1, Math.max(0, v) / maxVal));

  rows.forEach((r, i) => {
    const sx = pad.l + i * slotW;
    const cx = sx + slotW / 2;
    chartSlots.push({ x0: sx, x1: sx + slotW, cx, row: r });

    if (i === hoverIdx) {
      ctx.fillStyle = 'rgba(148,163,184,0.10)';
      ctx.fillRect(sx + 1, pad.t, Math.max(2, slotW - 2), ph);
    }

    const gx = cx - groupW / 2;

    if (chartMode === 'energy') {
      const gap = groupW >= 18 ? 2 : 1;
      const bw = Math.max(2, (groupW - gap * 2) / 3);

      // Bar 1: Home Load
      const yLoad = yOf(r.load_kwh);
      ctx.fillStyle = '#38bdf8';
      ctx.fillRect(gx, yLoad, bw, pad.t + ph - yLoad);

      // Bar 2: Grid (stacked Day + Night)
      const nightKwh = Math.min(r.grid_kwh, r.grid_night_kwh || 0);
      const dayKwh = Math.max(0, r.grid_kwh - nightKwh);
      const yNight = yOf(nightKwh);
      const yTotalGrid = yOf(dayKwh + nightKwh);
      if (nightKwh > 0.001) {
        ctx.fillStyle = '#818cf8';
        ctx.fillRect(gx + bw + gap, yNight, bw, pad.t + ph - yNight);
      }
      if (dayKwh > 0.001) {
        ctx.fillStyle = '#22c55e';
        ctx.fillRect(gx + bw + gap, yTotalGrid, bw, yNight - yTotalGrid);
      }

      // Bar 3: Battery Discharge
      const yDis = yOf(r.dis_kwh);
      ctx.fillStyle = '#f59e0b';
      ctx.fillRect(gx + (bw + gap) * 2, yDis, bw, pad.t + ph - yDis);
    } else if (chartMode === 'outage') {
      const hrs = (r.batt_min || 0) / 60;
      const y = yOf(hrs);
      ctx.fillStyle = '#f59e0b';
      ctx.fillRect(gx, y, groupW, pad.t + ph - y);
    } else {
      const y = yOf(r.cost || 0);
      ctx.fillStyle = '#22c55e';
      ctx.fillRect(gx, y, groupW, pad.t + ph - y);
    }

    // X-axis labels
    if (i % labelEvery === 0 || i === n - 1) {
      ctx.fillStyle = r.today ? '#f1f5f9' : '#94a3b8';
      ctx.textAlign = 'center';
      ctx.fillText(shortDate(r.date), cx, h - 8);
    }
  });
}

function showTooltip(idx) {
  const tip = $('chartTip');
  if (idx < 0 || idx >= chartSlots.length) {
    tip.style.display = 'none';
    return;
  }
  const slot = chartSlots[idx];
  const r = slot.row;
  const night = Math.min(r.grid_kwh, r.grid_night_kwh || 0);
  const day = Math.max(0, r.grid_kwh - night);

  let html = `<div class="tip-title">${r.date}${r.today ? ' (сьогодні)' : ''}</div>`;
  html += `<div class="tip-row"><span>Дім:</span><strong>${r.load_kwh.toFixed(2)} кВт·год</strong></div>`;
  html += `<div class="tip-row"><span>З мережі:</span><strong>${r.grid_kwh.toFixed(2)} кВт·год</strong></div>`;
  if (night > 0.005) {
    html += `<div class="tip-row"><span>День / Ніч:</span><strong>${day.toFixed(2)} / ${night.toFixed(2)}</strong></div>`;
  }
  html += `<div class="tip-row"><span>Від АКБ:</span><strong>${r.dis_kwh.toFixed(2)} кВт·год</strong></div>`;
  html += `<div class="tip-row"><span>Без світла:</span><strong>${fmtDur(r.batt_min)}</strong></div>`;
  if (rawData.tariff_active) {
    html += `<div class="tip-row"><span>Вартість:</span><strong>${r.cost.toFixed(2)}</strong></div>`;
  }
  tip.innerHTML = html;
  tip.style.display = 'block';

  const wrapW = $('barChart').clientWidth || 600;
  const tipW = tip.offsetWidth || 175;
  let left = slot.cx + 12;
  if (left + tipW > wrapW - 6) left = slot.cx - tipW - 12;
  if (left < 6) left = 6;
  tip.style.left = left + 'px';
  tip.style.top = '12px';
}

function handlePointer(clientX) {
  const cv = $('barChart');
  const rect = cv.getBoundingClientRect();
  const x = clientX - rect.left;
  let found = -1;
  for (let i = 0; i < chartSlots.length; i++) {
    if (x >= chartSlots[i].x0 && x <= chartSlots[i].x1) { found = i; break; }
  }
  if (found !== hoverIdx) {
    hoverIdx = found;
    drawChart();
  }
  showTooltip(found);
}

function renderTable(rows) {
  const showCost = !!rawData.tariff_active;
  $('costTh').style.display = showCost ? '' : 'none';
  $('daysCountLabel').textContent = `Записів: ${rows.length}`;

  if (!rows.length) {
    $('tblBody').innerHTML = `<tr><td colspan="${showCost ? 8 : 7}" style="color:var(--muted);">Даних ще немає</td></tr>`;
    $('tblFoot').innerHTML = '';
    return;
  }

  $('tblBody').innerHTML = rows.map(r => `
    <tr class="${r.today ? 'today' : ''}">
      <td>${r.today ? (r.date + ' (сьогодні)') : r.date}</td>
      <td class="num">${r.load_kwh.toFixed(2)} кВт·год</td>
      <td class="num">${r.grid_kwh.toFixed(2)} кВт·год</td>
      <td class="num">${(r.grid_night_kwh || 0).toFixed(2)}</td>
      <td class="num">${(r.chg_kwh || 0).toFixed(2)}</td>
      <td class="num">${r.dis_kwh.toFixed(2)}</td>
      <td class="num">${fmtDur(r.batt_min)}</td>
      ${showCost ? `<td class="num">${r.cost.toFixed(2)}</td>` : ''}
    </tr>
  `).join('');

  const n = rows.length;
  const sum = k => rows.reduce((a, r) => a + (Number(r[k]) || 0), 0);
  const sLoad = sum('load_kwh'), sGrid = sum('grid_kwh'), sNight = sum('grid_night_kwh');
  const sChg = sum('chg_kwh'), sDis = sum('dis_kwh'), sMin = sum('batt_min'), sCost = sum('cost');

  $('tblFoot').innerHTML = `
    <tr>
      <td>Разом (${n} дн.)</td>
      <td class="num">${sLoad.toFixed(2)} кВт·год</td>
      <td class="num">${sGrid.toFixed(2)} кВт·год</td>
      <td class="num">${sNight.toFixed(2)}</td>
      <td class="num">${sChg.toFixed(2)}</td>
      <td class="num">${sDis.toFixed(2)}</td>
      <td class="num">${fmtDur(sMin)}</td>
      ${showCost ? `<td class="num">${sCost.toFixed(2)}</td>` : ''}
    </tr>
    <tr class="avg">
      <td>Середнє / день</td>
      <td class="num">${(sLoad / n).toFixed(2)} кВт·год</td>
      <td class="num">${(sGrid / n).toFixed(2)} кВт·год</td>
      <td class="num">${(sNight / n).toFixed(2)}</td>
      <td class="num">${(sChg / n).toFixed(2)}</td>
      <td class="num">${(sDis / n).toFixed(2)}</td>
      <td class="num">${fmtDur(sMin / n)}</td>
      ${showCost ? `<td class="num">${(sCost / n).toFixed(2)}</td>` : ''}
    </tr>
  `;
}

function renderAll() {
  const rows = getSlice();
  renderKPIs(rows);
  drawChart();
  renderTable(rows);
}

async function loadStats() {
  try {
    const r = await fetch('/api/stats', { cache: 'no-store' });
    rawData = await r.json();
    renderAll();
  } catch (_) {}
}

$('rangeSeg').addEventListener('click', e => {
  const btn = e.target.closest('button');
  if (!btn) return;
  selectedRange = parseInt(btn.dataset.days, 10) || 14;
  $('rangeSeg').querySelectorAll('button').forEach(b => b.classList.toggle('active', b === btn));
  hoverIdx = -1;
  showTooltip(-1);
  renderAll();
});

$('modeSeg').addEventListener('click', e => {
  const btn = e.target.closest('button');
  if (!btn) return;
  chartMode = btn.dataset.mode;
  $('modeSeg').querySelectorAll('button').forEach(b => b.classList.toggle('active', b === btn));
  hoverIdx = -1;
  showTooltip(-1);
  drawChart();
});

const cv = $('barChart');
cv.addEventListener('mousemove', e => handlePointer(e.clientX));
cv.addEventListener('mouseleave', () => { hoverIdx = -1; drawChart(); showTooltip(-1); });
cv.addEventListener('touchstart', e => { if (e.touches[0]) handlePointer(e.touches[0].clientX); }, { passive: true });
cv.addEventListener('touchmove', e => { if (e.touches[0]) handlePointer(e.touches[0].clientX); }, { passive: true });
window.addEventListener('resize', drawChart);

loadStats();
setInterval(loadStats, 30000);
</script>
</body>
</html>
)rawliteral";