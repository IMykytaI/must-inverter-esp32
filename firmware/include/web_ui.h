#pragma once
#include <pgmspace.h>

static const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="uk">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Інвертор MUST</title>
<style>
  :root { --bg:#0f172a; --card:#1e293b; --border:#334155; --text:#f1f5f9; --muted:#94a3b8; --ok:#22c55e; --warn:#f59e0b; --err:#ef4444; --acc:#38bdf8; }
  * { box-sizing:border-box; margin:0; padding:0; font-family:system-ui,-apple-system,sans-serif; }
  body { background:var(--bg); color:var(--text); padding:18px 16px 28px; max-width:900px; margin:auto; }
  header { display:flex; justify-content:space-between; align-items:center; flex-wrap:wrap; gap:10px; margin-bottom:16px; }
  .title { display:flex; align-items:center; gap:10px; }
  .dot { width:10px; height:10px; border-radius:50%; background:var(--muted); flex-shrink:0; }
  .dot.ok { background:var(--ok); box-shadow:0 0 8px rgba(34,197,94,.6); }
  .dot.err { background:var(--err); box-shadow:0 0 8px rgba(239,68,68,.6); }
  h1 { font-size:1.2rem; font-weight:700; }
  .nav { display:flex; align-items:center; gap:8px; flex-wrap:wrap; }
  .pill { padding:5px 12px; border-radius:999px; font-size:.8rem; font-weight:600; background:var(--card); border:1px solid var(--border); color:var(--text); text-decoration:none; }
  .pill.line { background:rgba(34,197,94,.14); border-color:rgba(34,197,94,.35); color:var(--ok); }
  .pill.batt { background:rgba(245,158,11,.14); border-color:rgba(245,158,11,.35); color:var(--warn); }
  .pill.err  { background:rgba(239,68,68,.14); border-color:rgba(239,68,68,.35); color:var(--err); }
  .pill.link:hover { background:#334155; }
  .alert { display:none; margin-bottom:14px; padding:12px 14px; border-radius:12px; font-size:.88rem; font-weight:600; border:1px solid; }
  .alert.err { background:rgba(239,68,68,.15); border-color:rgba(239,68,68,.5); color:#fecaca; }
  .alert.warn { background:rgba(245,158,11,.15); border-color:rgba(245,158,11,.5); color:#fde68a; }
  .grid { display:grid; grid-template-columns:repeat(2, 1fr); gap:14px; margin-bottom:16px; }
  @media (max-width: 620px) { .grid { grid-template-columns:1fr; } }
  .card { background:var(--card); border:1px solid var(--border); border-radius:16px; padding:18px; display:flex; flex-direction:column; gap:8px; }
  .label { font-size:.76rem; text-transform:uppercase; letter-spacing:.06em; color:var(--muted); font-weight:600; display:flex; justify-content:space-between; gap:8px; }
  .big { font-size:2rem; font-weight:700; color:var(--text); line-height:1.1; }
  .big .unit { font-size:1.05rem; font-weight:500; color:var(--muted); margin-left:4px; }
  .meta { font-size:.86rem; color:var(--muted); display:flex; flex-wrap:wrap; gap:5px 14px; }
  .meta strong { color:#e2e8f0; font-weight:600; }
  .bar-bg { height:6px; background:#0f172a; border-radius:999px; overflow:hidden; margin-top:2px; }
  .bar-fill { height:100%; width:0%; background:var(--acc); border-radius:999px; transition:width .3s ease; }
  .panel { background:var(--card); border:1px solid var(--border); border-radius:16px; padding:16px 18px; margin-bottom:16px; }
  .panel-head { display:flex; justify-content:space-between; align-items:center; flex-wrap:wrap; gap:8px; margin-bottom:12px; }
  .panel-head h2 { font-size:.82rem; text-transform:uppercase; letter-spacing:.06em; color:var(--muted); }
  .legend { display:flex; gap:14px; font-size:.78rem; color:var(--muted); align-items:center; }
  .lg-dot { display:inline-block; width:9px; height:9px; border-radius:50%; margin-right:5px; }
  canvas { width:100%; height:190px; display:block; }
  .btn-sm { padding:5px 11px; border-radius:8px; background:#334155; color:var(--text); text-decoration:none; font-size:.78rem; font-weight:600; }
  .btn-sm:hover { background:#475569; }
  table { width:100%; border-collapse:collapse; font-size:.84rem; }
  th, td { text-align:left; padding:7px 8px; border-bottom:1px solid #263449; }
  th { color:var(--muted); font-weight:600; font-size:.78rem; }
  td.num, th.num { text-align:right; font-variant-numeric:tabular-nums; }
  tr.today td { color:#fff; font-weight:600; background:rgba(56,189,248,.07); }
  footer { margin-top:6px; display:flex; justify-content:space-between; flex-wrap:wrap; gap:8px; font-size:.8rem; color:var(--muted); padding:0 4px; }
</style>
</head>
<body>
  <header>
    <div class="title">
      <span id="dot" class="dot"></span>
      <h1>⚡ Інвертор MUST</h1>
    </div>
    <div class="nav">
      <span id="modePill" class="pill">Завантаження...</span>
      <a href="/stats" class="pill link">📊 Статистика</a>
      <a href="/settings" class="pill link">⚙ Налаштування</a>
      <a href="/dev" class="pill link">Dev</a>
      <a href="/update" class="pill link">OTA</a>
    </div>
  </header>

  <div id="alertBox" class="alert"></div>

  <main class="grid">
    <section class="card">
      <div class="label"><span>🔋 Батарея</span><span id="battEst"></span></div>
      <div class="big" id="battMain">--<span class="unit">В</span></div>
      <div class="bar-bg" id="socBarWrap" style="display:none;"><div id="socBar" class="bar-fill"></div></div>
      <div class="meta">
        <span id="battSub1">Напруга: <strong>--</strong></span>
        <span id="battSub2"></span>
      </div>
    </section>

    <section class="card">
      <div class="label"><span>🏠 Навантаження</span><span id="loadToday">Сьогодні: --</span></div>
      <div class="big" id="loadMain">--<span class="unit">Вт</span></div>
      <div class="bar-bg"><div id="loadBar" class="bar-fill"></div></div>
      <div class="meta">
        <span>Повна: <strong id="loadVa">-- ВА</strong></span>
        <span>Завантаження: <strong id="loadPct">--%</strong></span>
      </div>
    </section>

    <section class="card">
      <div class="label"><span>🔌 Мережа</span><span id="gridToday">Сьогодні: --</span></div>
      <div class="big" id="gridMain">--<span class="unit">В</span></div>
      <div class="meta">
        <span id="gridDir">З мережі: <strong>--</strong></span>
        <span>Струм: <strong id="gridI">-- А</strong></span>
      </div>
    </section>

    <section class="card">
      <div class="label"><span>🌡️ Температура</span><span id="outVTop"></span></div>
      <div class="big" id="tempMain">--<span class="unit">°C</span></div>
      <div class="meta">
        <span>Трансформатор: <strong id="tempTr">-- °C</strong></span>
        <span id="tempExtra">Зарядник: <strong>-- °C</strong></span>
      </div>
    </section>
  </main>

  <section class="panel">
    <div class="panel-head">
      <h2>📈 Історія за 24 години</h2>
      <div class="legend">
        <span><i class="lg-dot" style="background:var(--ok)"></i>Заряд (%)</span>
        <span><i class="lg-dot" style="background:var(--acc)"></i>Навантаження (Вт)</span>
        <span><i class="lg-dot" style="background:rgba(245,158,11,.35)"></i>Від АКБ</span>
      </div>
    </div>
    <canvas id="histChart"></canvas>
  </section>

  <section class="panel">
    <div class="panel-head">
      <h2>📊 Споживання по днях</h2>
      <a class="btn-sm" href="/api/stats.csv" download>⬇ Завантажити CSV</a>
    </div>
    <div style="overflow-x:auto;">
      <table>
        <thead>
          <tr>
            <th>Дата</th>
            <th class="num">Всього (дім)</th>
            <th class="num">З мережі</th>
            <th class="num">Від АКБ</th>
            <th class="num">Без світла</th>
            <th class="num" id="costColHead" style="display:none;">Вартість</th>
          </tr>
        </thead>
        <tbody id="statsBody">
          <tr><td colspan="6" style="color:var(--muted);">Завантаження...</td></tr>
        </tbody>
      </table>
    </div>
  </section>

  <footer>
    <span id="footStatus">Очікування даних...</span>
    <span id="footUpdated"></span>
  </footer>

<script>
const $ = id => document.getElementById(id);

function fmtDur(sec) {
  const m = Math.floor(sec / 60);
  if (m < 1) return '<1 хв';
  const h = Math.floor(m / 60);
  const rm = m % 60;
  return h > 0 ? `${h} год ${rm} хв` : `${rm} хв`;
}

function formatMode(code) {
  const map = {
    0: ['Увімкнення', ''],
    1: ['Самотест', ''],
    2: ['Від батареї', 'batt'],
    3: ['Від мережі', 'line'],
    4: ['Байпас', 'line'],
    5: ['Вимкнений', 'err'],
    6: ['Зарядка', 'line']
  };
  return map[code] || ['Режим ' + code, ''];
}

function battPowerLabel(w) {
  if (w > 15) return `Заряд: <strong>${w} Вт</strong>`;
  if (w < -15) return `Розряд: <strong>${Math.abs(w)} Вт</strong>`;
  return `Очікування: <strong>${w} Вт</strong>`;
}

function updateAlert(d) {
  const box = $('alertBox');
  const hasErr = d.fault_valid && (d.err1 || d.err2 || d.err3);
  const hasWarn = d.fault_valid && (d.warn1 || d.warn2);
  if (!hasErr && !hasWarn) {
    box.style.display = 'none';
    return;
  }
  const parts = [];
  if (d.err1) parts.push('Err1: 0x' + d.err1.toString(16).toUpperCase());
  if (d.err2) parts.push('Err2: 0x' + d.err2.toString(16).toUpperCase());
  if (d.err3) parts.push('Err3: 0x' + d.err3.toString(16).toUpperCase());
  if (d.warn1) parts.push('Warn1: 0x' + d.warn1.toString(16).toUpperCase());
  if (d.warn2) parts.push('Warn2: 0x' + d.warn2.toString(16).toUpperCase());
  box.className = 'alert ' + (hasErr ? 'err' : 'warn');
  box.textContent = (hasErr ? '⚠️ Аварія інвертора: ' : '⚡ Попередження: ') + parts.join(' • ') + ' (деталі в /dev)';
  box.style.display = 'block';
}

async function refreshTelemetry() {
  try {
    const r = await fetch('/api/telemetry', { cache: 'no-store' });
    const d = await r.json();

    $('dot').className = 'dot ' + (d.valid ? 'ok' : 'err');
    if (d.valid) {
      const [label, cls] = formatMode(d.work_state);
      const dur = d.mode_dur_s >= 60 ? (' • ' + fmtDur(d.mode_dur_s)) : '';
      $('modePill').textContent = label + dur;
      $('modePill').className = 'pill ' + cls;
    } else {
      $('modePill').textContent = 'Немає звʼязку';
      $('modePill').className = 'pill err';
    }

    updateAlert(d);

    if (d.bms_valid && d.bms_soc >= 0) {
      $('battMain').innerHTML = d.bms_soc + '<span class="unit">%</span>';
      $('socBarWrap').style.display = 'block';
      $('socBar').style.width = Math.min(100, Math.max(0, d.bms_soc)) + '%';
      $('socBar').style.background = d.bms_soc <= 20 ? 'var(--err)' : (d.bms_soc <= 40 ? 'var(--warn)' : 'var(--ok)');
      $('battSub1').innerHTML = `Напруга: <strong>${d.battery_v.toFixed(1)} В</strong>`;
      $('battSub2').innerHTML = battPowerLabel(d.battery_w);
    } else {
      $('battMain').innerHTML = d.battery_v.toFixed(1) + '<span class="unit">В</span>';
      $('socBarWrap').style.display = 'none';
      $('battSub1').innerHTML = battPowerLabel(d.battery_w);
      $('battSub2').innerHTML = '';
    }

    if (d.est_dir < 0 && d.est_min >= 0) {
      $('battEst').textContent = '~' + fmtDur(d.est_min * 60);
    } else if (d.est_dir > 0 && d.est_min >= 0) {
      $('battEst').textContent = 'До 100%: ~' + fmtDur(d.est_min * 60);
    } else if (d.bms_soh > 0) {
      $('battEst').textContent = 'SOH: ' + d.bms_soh + '%';
    } else {
      $('battEst').textContent = '';
    }

    $('loadMain').innerHTML = d.load_w + '<span class="unit">Вт</span>';
    $('loadVa').textContent = d.load_va + ' ВА';
    $('loadPct').textContent = d.load_pct + '%';
    $('loadBar').style.width = Math.min(100, Math.max(0, d.load_pct)) + '%';
    $('loadBar').style.background = d.load_pct >= 80 ? 'var(--err)' : (d.load_pct >= 60 ? 'var(--warn)' : 'var(--acc)');
    $('loadToday').textContent = `Сьогодні: ${d.today_load_kwh.toFixed(2)} кВт·год`;

    $('gridMain').innerHTML = d.grid_v.toFixed(1) + '<span class="unit">В</span>';
    if (d.grid_w < 0) {
      $('gridDir').innerHTML = `З мережі: <strong>${Math.abs(d.grid_w)} Вт</strong>`;
    } else if (d.grid_w > 0) {
      $('gridDir').innerHTML = `У мережу: <strong>${d.grid_w} Вт</strong>`;
    } else {
      $('gridDir').innerHTML = `З мережі: <strong>0 Вт</strong>`;
    }
    $('gridI').textContent = d.grid_i.toFixed(1) + ' А';
    const costPart = d.tariff_active ? ` • ~${d.today_cost.toFixed(2)}` : '';
    $('gridToday').textContent = `Сьогодні: ${d.today_grid_kwh.toFixed(2)} кВт·год${costPart}`;

    const maxTemp = Math.max(d.temp_ac, d.temp_dc);
    $('tempMain').innerHTML = maxTemp + '<span class="unit">°C</span>';
    $('tempTr').textContent = d.temp_tr + ' °C';
    $('outVTop').textContent = `Вихід: ${d.inverter_v.toFixed(0)} В`;
    if (d.chg_temp_valid) {
      $('tempExtra').innerHTML = `Зарядник: <strong>${d.chg_rad_temp} °C</strong>`;
    } else {
      $('tempExtra').innerHTML = `DC: <strong>${d.temp_dc} °C</strong>`;
    }

    $('footStatus').textContent = d.valid ? 'RS485 підключено' : ('Помилка RS485: ' + d.last_error);
    $('footUpdated').textContent = 'Оновлено ' + new Date().toLocaleTimeString();
  } catch (_) {
    $('dot').className = 'dot err';
    $('modePill').textContent = 'Немає звʼязку';
    $('modePill').className = 'pill err';
    $('footStatus').textContent = 'Не вдалося зʼєднатися з ESP32';
  }
}

let lastPoints = [];

function drawChart() {
  const cv = $('histChart');
  const dpr = window.devicePixelRatio || 1;
  const w = cv.clientWidth || 600;
  const h = cv.clientHeight || 190;
  cv.width = w * dpr;
  cv.height = h * dpr;
  const ctx = cv.getContext('2d');
  ctx.scale(dpr, dpr);
  ctx.clearRect(0, 0, w, h);

  const pad = { l: 38, r: 46, t: 12, b: 24 };
  const pw = w - pad.l - pad.r;
  const ph = h - pad.t - pad.b;

  ctx.strokeStyle = '#263449';
  ctx.lineWidth = 1;
  ctx.font = '11px system-ui,sans-serif';
  ctx.fillStyle = '#94a3b8';

  const maxW = Math.max(1000, ...lastPoints.map(p => p[2]), 500);
  const scaleW = Math.ceil(maxW / 500) * 500;

  for (let i = 0; i <= 4; i++) {
    const y = pad.t + (ph * i) / 4;
    ctx.beginPath();
    ctx.moveTo(pad.l, y);
    ctx.lineTo(w - pad.r, y);
    ctx.stroke();

    ctx.textAlign = 'right';
    ctx.fillText((100 - i * 25) + '%', pad.l - 6, y + 4);
    ctx.textAlign = 'left';
    ctx.fillText(Math.round(scaleW * (1 - i / 4)) + 'W', w - pad.r + 6, y + 4);
  }

  if (lastPoints.length < 2) {
    ctx.textAlign = 'center';
    ctx.fillStyle = '#94a3b8';
    ctx.fillText('Збираємо точки графіка (крок 2 хв)...', w / 2, h / 2);
    return;
  }

  const n = lastPoints.length;
  const xAt = i => pad.l + (pw * i) / (n - 1);

  ctx.fillStyle = 'rgba(245,158,11,0.16)';
  for (let i = 0; i < n; i++) {
    if (lastPoints[i][3] === 1) {
      const x1 = xAt(i);
      const x2 = (i < n - 1) ? xAt(i + 1) : x1 + 2;
      ctx.fillRect(x1, pad.t, Math.max(2, x2 - x1), ph);
    }
  }

  ctx.strokeStyle = '#38bdf8';
  ctx.lineWidth = 2;
  ctx.beginPath();
  lastPoints.forEach((p, i) => {
    const x = xAt(i);
    const y = pad.t + ph * (1 - Math.min(1, p[2] / scaleW));
    if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
  });
  ctx.stroke();

  ctx.strokeStyle = '#22c55e';
  ctx.lineWidth = 2;
  let started = false;
  ctx.beginPath();
  lastPoints.forEach((p, i) => {
    if (p[1] < 0) { started = false; return; }
    const x = xAt(i);
    const y = pad.t + ph * (1 - p[1] / 100);
    if (!started) { ctx.moveTo(x, y); started = true; } else { ctx.lineTo(x, y); }
  });
  ctx.stroke();

  // X-axis time ticks: prioritize first & last, draw middle only if it fits cleanly
  ctx.fillStyle = '#94a3b8';
  const makeTick = (idx, align) => {
    const ep = lastPoints[idx][0];
    if (!ep) return null;
    const x = xAt(idx);
    const lbl = new Date(ep * 1000).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' });
    const tw = ctx.measureText(lbl).width;
    const left = align === 'left' ? x : (align === 'center' ? x - tw / 2 : x - tw);
    return { x, lbl, align, left, right: left + tw };
  };

  const firstTick = makeTick(0, 'left');
  const lastTick  = makeTick(n - 1, 'right');
  const midIdx    = Math.floor((n - 1) / 2);
  const midTick   = (n >= 3 && midIdx > 0 && midIdx < n - 1) ? makeTick(midIdx, 'center') : null;

  if (firstTick) {
    ctx.textAlign = firstTick.align;
    ctx.fillText(firstTick.lbl, firstTick.x, h - 6);
  }
  if (lastTick && (!firstTick || lastTick.left >= firstTick.right + 12)) {
    ctx.textAlign = lastTick.align;
    ctx.fillText(lastTick.lbl, lastTick.x, h - 6);
  }
  if (midTick &&
      (!firstTick || midTick.left >= firstTick.right + 12) &&
      (!lastTick  || midTick.right <= lastTick.left - 12)) {
    ctx.textAlign = midTick.align;
    ctx.fillText(midTick.lbl, midTick.x, h - 6);
  }
}

async function refreshHistory() {
  try {
    const r = await fetch('/api/history', { cache: 'no-store' });
    const d = await r.json();
    lastPoints = d.points || [];
    drawChart();
  } catch (_) {}
}

async function refreshStats() {
  try {
    const r = await fetch('/api/stats', { cache: 'no-store' });
    const d = await r.json();
    const days = d.days || [];
    const showCost = !!d.tariff_active;
    $('costColHead').style.display = showCost ? '' : 'none';

    if (!days.length) {
      $('statsBody').innerHTML = `<tr><td colspan="${showCost ? 6 : 5}" style="color:var(--muted);">Даних ще немає</td></tr>`;
      return;
    }
    $('statsBody').innerHTML = days.slice(0, 14).map(row => `
      <tr class="${row.today ? 'today' : ''}">
        <td>${row.today ? (row.date + ' (сьогодні)') : row.date}</td>
        <td class="num">${row.load_kwh.toFixed(2)} кВт·год</td>
        <td class="num">${row.grid_kwh.toFixed(2)} кВт·год</td>
        <td class="num">${row.dis_kwh.toFixed(2)} кВт·год</td>
        <td class="num">${row.batt_min > 0 ? fmtDur(row.batt_min * 60) : '—'}</td>
        ${showCost ? `<td class="num">${row.cost.toFixed(2)}</td>` : ''}
      </tr>
    `).join('');
  } catch (_) {}
}

window.addEventListener('resize', drawChart);
refreshTelemetry();
refreshHistory();
refreshStats();
setInterval(refreshTelemetry, 2000);
setInterval(refreshHistory, 30000);
setInterval(refreshStats, 15000);
</script>
</body>
</html>
)rawliteral";

static const char SETTINGS_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="uk">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Налаштування MUST</title>
<style>
  :root { --bg:#0f172a; --card:#1e293b; --border:#334155; --text:#f1f5f9; --muted:#94a3b8; --ok:#22c55e; --warn:#f59e0b; --err:#ef4444; --acc:#38bdf8; }
  * { box-sizing:border-box; margin:0; padding:0; font-family:system-ui,-apple-system,sans-serif; }
  body { background:var(--bg); color:var(--text); padding:18px 16px 32px; max-width:820px; margin:auto; }
  header { display:flex; justify-content:space-between; align-items:center; flex-wrap:wrap; gap:10px; margin-bottom:18px; }
  h1 { font-size:1.2rem; }
  .nav { display:flex; gap:8px; flex-wrap:wrap; }
  .pill { padding:5px 12px; border-radius:999px; font-size:.8rem; font-weight:600; background:var(--card); border:1px solid var(--border); color:var(--text); text-decoration:none; }
  .pill:hover { background:#334155; }
  .banner { display:none; margin-bottom:14px; padding:11px 14px; border-radius:12px; font-size:.85rem; background:rgba(245,158,11,.14); border:1px solid rgba(245,158,11,.45); color:#fde68a; }
  .panel { background:var(--card); border:1px solid var(--border); border-radius:14px; padding:18px; margin-bottom:14px; }
  .panel h2 { font-size:.82rem; text-transform:uppercase; letter-spacing:.06em; color:var(--muted); margin-bottom:14px; }
  .row { display:grid; grid-template-columns:repeat(auto-fit,minmax(220px,1fr)); gap:12px 16px; margin-bottom:12px; }
  .row.grid-2 { grid-template-columns:repeat(2, minmax(160px, 1fr)); }
  @media (max-width: 520px) { .row.grid-2 { grid-template-columns:1fr; } }
  .row:last-child { margin-bottom:0; }
  label { display:flex; flex-direction:column; gap:5px; font-size:.84rem; color:#cbd5e1; }
  .hint { font-size:.75rem; color:var(--muted); }
  input[type=text], input[type=password], input[type=number], select {
    background:#0f172a; border:1px solid var(--border); border-radius:9px; padding:9px 11px; color:var(--text); font-size:.9rem; outline:none;
  }
  input:focus, select:focus { border-color:var(--acc); }
  .chk { flex-direction:row; align-items:center; gap:8px; cursor:pointer; padding-top:6px; }
  .actions { display:flex; gap:10px; flex-wrap:wrap; align-items:center; margin-top:16px; }
  .btn { padding:10px 18px; border:none; border-radius:10px; font-weight:700; font-size:.9rem; cursor:pointer; }
  .btn-primary { background:var(--acc); color:#0f172a; }
  .btn-sec { background:#334155; color:var(--text); }
  .btn-danger { background:rgba(239,68,68,.18); color:#fca5a5; border:1px solid rgba(239,68,68,.4); }
  .btn:hover { filter:brightness(1.08); }
  .btn:disabled { opacity:.5; cursor:not-allowed; }
  .status { font-size:.86rem; min-height:1.2em; }
  .status.ok { color:var(--ok); }
  .status.err { color:var(--err); }
</style>
</head>
<body>
  <header>
    <h1>⚙ Налаштування</h1>
    <div class="nav">
      <a href="/" class="pill">← Головна</a>
      <a href="/stats" class="pill">📊 Статистика</a>
      <a href="/dev" class="pill">Dev</a>
      <a href="/update" class="pill">OTA</a>
    </div>
  </header>

  <div id="defPassWarn" class="banner">
    ⚠️ Зараз встановлено стандартний пароль адмінки (<code>admin</code>). Рекомендується змінити його в блоці «Безпека» нижче.
  </div>

  <form id="cfgForm">
    <section class="panel">
      <h2>🌐 Мережа та час</h2>
      <div class="row">
        <label>Wi-Fi SSID
          <input id="wifi_ssid" type="text" maxlength="32" placeholder="Назва мережі">
        </label>
        <label>Wi-Fi Пароль
          <input id="wifi_pass" type="password" maxlength="64" placeholder="Залишити порожнім = без змін">
          <span id="wifiPassHint" class="hint"></span>
        </label>
      </div>
      <div class="row">
        <label>NTP-сервер (час)
          <input id="ntp_server" type="text" maxlength="64" placeholder="pool.ntp.org">
          <span class="hint">Або локальний IP роутера (напр. 192.168.2.1)</span>
        </label>
      </div>
    </section>

    <section class="panel">
  <h2>🔐 Безпека (логін: admin)</h2>
  <div class="row">
    <label>Поточний пароль
      <input id="current_admin_pass" type="password" maxlength="32" placeholder="Потрібен для зміни пароля">
    </label>
    <label>Новий пароль (мін. 4 символи)
      <input id="admin_pass" type="password" maxlength="32" placeholder="Порожнє = без змін">
    </label>
    <label>Повторити новий пароль
      <input id="confirm_admin_pass" type="password" maxlength="32" placeholder="Підтвердження нового пароля">
    </label>
  </div>
</section>

    <section class="panel">
      <h2>🔋 Батарея та тариф</h2>
      <div class="row">
        <label>Ємність батареї (Вт·год)
          <input id="batt_wh" type="number" min="100" max="60000" step="10">
          <span class="hint">Напр. 51.2V × 100Ah = 5120 Вт·год</span>
        </label>
        <label>Нижній резерв SOC (%)
          <input id="reserve_soc" type="number" min="0" max="50" step="1">
          <span class="hint">Прогноз часу роботи рахується до цього відсотка</span>
        </label>
      </div>
      <div class="row">
        <label>Тариф за 1 кВт·год (основний / день)
          <input id="tariff_day" type="number" min="0" max="10000" step="0.01" placeholder="0 = не рахувати">
          <span class="hint">Будь-яка валюта; множиться на енергію з мережі</span>
        </label>
        <label>Нічний тариф 23:00–07:00 (опціонально)
          <input id="tariff_night" type="number" min="0" max="10000" step="0.01" placeholder="0 = єдиний тариф">
          <span class="hint">Залиш 0, якщо тариф однаковий цілодобово</span>
        </label>
      </div>
    </section>

    <section class="panel">
      <h2>🔌 Modbus RS485</h2>
      <div class="row">
        <label>Slave ID інвертора
          <input id="slave_id" type="number" min="1" max="247" step="1">
          <span class="hint">Зазвичай 4 (рідше 1)</span>
        </label>
        <label>Швидкість (Baud Rate)
          <select id="baud_rate">
            <option value="19200">19200 (стандарт MUST)</option>
            <option value="9600">9600</option>
            <option value="38400">38400</option>
          </select>
        </label>
      </div>
    </section>

    <section class="panel">
      <h2>🤖 Telegram-бот та Away-режим</h2>
      <div class="row">
        <label class="chk">
          <input id="tg_enabled" type="checkbox"> Увімкнути сповіщення Telegram
        </label>
        <label class="chk">
          <input id="away_enabled" type="checkbox"> 🚪 Режим «Пішов з дому» (Away)
        </label>
      </div>
      <div class="row">
        <label>Bot Token (від @BotFather)
          <input id="tg_token" type="password" maxlength="64" placeholder="Порожнє = без змін">
          <span id="tgTokHint" class="hint"></span>
        </label>
        <label>Дозволені Chat ID (через кому)
          <input id="tg_chat_ids" type="text" maxlength="64" placeholder="123456789">
        </label>
      </div>
      <div class="row grid-2">
        <label>Поріг заряду 1 (%)
          <input id="tg_low_soc1" type="number" min="0" max="95">
        </label>
        <label>Поріг заряду 2 (%) — критичний
          <input id="tg_low_soc2" type="number" min="0" max="95">
        </label>
        <label>Тихі години: з (год)
          <input id="tg_quiet_start" type="number" min="0" max="23">
        </label>
        <label>Тихі години: до (год)
          <input id="tg_quiet_end" type="number" min="0" max="23">
        </label>
      </div>
      <div class="row" style="margin-top:12px;">
        <label>Away: поріг навантаження (Вт)
          <input id="away_max_load_w" type="number" min="50" max="10000" step="10">
          <span class="hint">Тривога, якщо в режимі Away споживання вище цього порогу</span>
        </label>
        <label>Away: затримка (хв)
          <input id="away_delay_min" type="number" min="1" max="120" step="1">
          <span class="hint">Ігнорує короткі піки (холодильник тощо)</span>
        </label>
      </div>
      <div class="actions" style="margin-top:12px;">
        <button type="button" class="btn btn-sec" onclick="sendTgTest()">📨 Надіслати тест у Telegram</button>
      </div>
    </section>

    <div class="actions">
      <button id="saveBtn" type="submit" class="btn btn-primary">💾 Зберегти налаштування</button>
      <span id="status" class="status"></span>
    </div>
  </form>

  <section class="panel" style="margin-top:18px;">
    <h2>🛠️ Система</h2>
    <div class="actions" style="margin-top:0;">
      <button type="button" class="btn btn-sec" onclick="sysAction('/api/system/reboot', 'Перезавантажити ESP32?')">🔄 Перезавантажити</button>
      <button type="button" class="btn btn-sec" onclick="sysAction('/api/system/reset-stats', 'Очистити всю статистику кВт·год?')">🗑️ Очистити статистику</button>
      <button type="button" class="btn btn-sec" onclick="sysAction('/api/system/reset-password', 'Скинути пароль адмінки/OTA на стандартний (admin)?')">🔑 Скинути пароль (admin)</button>
      <button type="button" class="btn btn-danger" onclick="sysAction('/api/system/factory-reset', 'Скинути всі налаштування (Wi-Fi, паролі, тариф) до заводських?')">⚠️ Скинути налаштування</button>
    </div>
    <p class="hint" style="margin-top:10px;">Апаратне скидання: затисни кнопку BOOT на платі на 5 секунд.</p>
  </section>

<script>
const $ = id => document.getElementById(id);

function numInt(id, fallback) {
  const v = parseInt($(id).value, 10);
  return Number.isNaN(v) ? fallback : v;
}

function setStatus(msg, cls = '') {
  $('status').textContent = msg;
  $('status').className = 'status ' + cls;
}

async function loadSettings() {
  try {
    const r = await fetch('/api/settings', { cache: 'no-store' });
    const d = await r.json();
    $('defPassWarn').style.display = d.is_default_pass ? 'block' : 'none';
    $('wifi_ssid').value           = d.wifi_ssid || '';
    $('wifiPassHint').textContent  = d.wifi_pass_set ? 'Пароль збережено у NVS' : 'Пароль не задано';
    $('ntp_server').value          = d.ntp_server || 'pool.ntp.org';
    $('batt_wh').value             = d.batt_wh;
    $('reserve_soc').value         = d.reserve_soc;
    $('tariff_day').value          = d.tariff_day;
    $('tariff_night').value        = d.tariff_night;
    $('slave_id').value            = d.slave_id;
    $('baud_rate').value           = String(d.baud_rate);
    $('tg_enabled').checked        = !!d.tg_enabled;
    $('tgTokHint').textContent     = d.tg_token_set ? 'Токен збережено у NVS' : 'Токен не задано';
    $('tg_chat_ids').value         = d.tg_chat_ids || '';
    $('tg_low_soc1').value         = d.tg_low_soc1;
    $('tg_low_soc2').value         = d.tg_low_soc2;
    $('tg_quiet_start').value      = d.tg_quiet_start;
    $('tg_quiet_end').value        = d.tg_quiet_end;
    $('away_enabled').checked      = !!d.away_enabled;
    $('away_max_load_w').value     = d.away_max_load_w;
    $('away_delay_min').value      = d.away_delay_min;
  } catch (_) {
    setStatus('Не вдалося завантажити налаштування', 'err');
  }
}

$('cfgForm').addEventListener('submit', async e => {
  e.preventDefault();

  const curPass  = $('current_admin_pass')?.value ?? '';
  const newPass  = $('admin_pass')?.value ?? '';
  const confPass = $('confirm_admin_pass')?.value ?? '';

  if (newPass.length > 0 || confPass.length > 0) {
    if (!curPass) {
      setStatus('Введіть поточний пароль для його зміни', 'err');
      return;
    }
    if (newPass.length < 4) {
      setStatus('Новий пароль має містити мінімум 4 символи', 'err');
      return;
    }
    if (newPass !== confPass) {
      setStatus('Нові паролі не збігаються', 'err');
      return;
    }
  }

  $('saveBtn').disabled = true;
  setStatus('Збереження...');

  const payload = {
    wifi_ssid:          $('wifi_ssid').value.trim(),
    wifi_pass:          $('wifi_pass').value,
    current_admin_pass: curPass,
    admin_pass:         newPass,
    confirm_admin_pass: confPass,
    ntp_server:         $('ntp_server').value.trim(),
    batt_wh:            numInt('batt_wh', 5120),
    reserve_soc:        numInt('reserve_soc', 10),
    tariff_day:         parseFloat($('tariff_day').value) || 0,
    tariff_night:       parseFloat($('tariff_night').value) || 0,
    slave_id:           numInt('slave_id', 4),
    baud_rate:          numInt('baud_rate', 19200),
    tg_enabled:         $('tg_enabled').checked,
    tg_token:           $('tg_token').value.trim(),
    tg_chat_ids:        $('tg_chat_ids').value.trim(),
    tg_low_soc1:        numInt('tg_low_soc1', 20),
    tg_low_soc2:        numInt('tg_low_soc2', 10),
    tg_quiet_start:     numInt('tg_quiet_start', 23),
    tg_quiet_end:       numInt('tg_quiet_end', 7),
    away_enabled:       $('away_enabled').checked,
    away_max_load_w:    numInt('away_max_load_w', 450),
    away_delay_min:     numInt('away_delay_min', 10)
  };

  try {
    const r = await fetch('/api/settings', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(payload)
    });
    const d = await r.json();
    if (!r.ok || !d.ok) {
      setStatus('Помилка: ' + (d.error || r.status), 'err');
    } else if (d.reboot) {
      setStatus('Збережено! Перезавантаження ESP32 для застосування мережі/Modbus...', 'ok');
      setTimeout(() => { location.href = '/'; }, 4000);
    } else if (d.pass_changed) {
      setStatus('Пароль змінено! Оновлюємо сторінку для повторного входу...', 'ok');
      setTimeout(() => { location.reload(); }, 1500);
    } else {
      $('wifi_pass').value = '';
      $('current_admin_pass').value = '';
      $('admin_pass').value = '';
      $('confirm_admin_pass').value = '';
      $('tg_token').value = '';
      setStatus('Налаштування збережено та застосовано!', 'ok');
      loadSettings();
    }
  } catch (_) {
    setStatus('Помилка зʼєднання з ESP32', 'err');
  } finally {
    $('saveBtn').disabled = false;
  }
});

async function sendTgTest() {
  setStatus('Надсилаємо тест у Telegram...');
  try {
    const r = await fetch('/api/telegram/test', { method: 'POST' });
    const d = await r.json();
    if (r.ok && d.ok) {
      setStatus('Тестове повідомлення поставлено в чергу — перевір Telegram (1–3 с)!', 'ok');
    } else {
      setStatus('Помилка: ' + (d.error || r.status), 'err');
    }
  } catch (_) {
    setStatus('Помилка зʼєднання з ESP32', 'err');
  }
}

async function sysAction(url, confirmMsg) {
  if (!confirm(confirmMsg)) return;
  try {
    const r = await fetch(url, { method: 'POST' });
    if (r.ok) {
      if (url.includes('reset-password')) {
        setStatus('Пароль скинуто на "admin". Оновлюємо сторінку...', 'ok');
        setTimeout(() => { location.reload(); }, 1500);
      } else if (url.includes('reboot') || url.includes('factory')) {
        setStatus('Перезавантаження пристрою...', 'ok');
        setTimeout(() => { location.href = '/'; }, 4000);
      } else {
        setStatus('Команду виконано.', 'ok');
      }
    } else {
      setStatus('Помилка виконання (' + r.status + ')', 'err');
    }
  } catch (_) {
    setStatus('Пристрій перезавантажується...', 'ok');
  }
}

loadSettings();
</script>
</body>
</html>
)rawliteral";

static const char DEV_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="uk">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>MUST Dev Diagnostics</title>
<style>
  :root { --bg:#0f172a; --card:#1e293b; --border:#334155; --text:#f1f5f9; --muted:#94a3b8; --ok:#22c55e; --err:#ef4444; --acc:#38bdf8; }
  * { box-sizing:border-box; margin:0; padding:0; font-family:system-ui,-apple-system,sans-serif; }
  body { background:var(--bg); color:var(--text); padding:16px; max-width:980px; margin:auto; }
  header { display:flex; justify-content:space-between; align-items:center; flex-wrap:wrap; gap:8px; margin-bottom:16px; }
  h1 { font-size:1.15rem; }
  .nav { display:flex; gap:8px; align-items:center; flex-wrap:wrap; }
  .pill { padding:4px 11px; border-radius:999px; font-size:.8rem; font-weight:600; background:#1e293b; border:1px solid var(--border); color:var(--text); text-decoration:none; }
  .pill.ok { background:rgba(34,197,94,.18); color:var(--ok); border-color:rgba(34,197,94,.4); }
  .pill.err { background:rgba(239,68,68,.18); color:var(--err); border-color:rgba(239,68,68,.4); }
  .pill.link:hover { background:#334155; }
  .panel { background:var(--card); border:1px solid var(--border); border-radius:12px; padding:14px; margin-bottom:14px; }
  .panel h2 { font-size:.8rem; text-transform:uppercase; letter-spacing:.06em; color:var(--muted); margin-bottom:10px; }
  .kv-grid { display:grid; grid-template-columns:repeat(auto-fit,minmax(220px,1fr)); gap:8px 16px; font-size:.85rem; }
  .kv { display:flex; justify-content:space-between; gap:10px; padding:5px 0; border-bottom:1px solid #263449; }
  .kv span:first-child { color:var(--muted); }
  .mono { font-family:ui-monospace,Consolas,monospace; color:#e2e8f0; word-break:break-all; }
  .controls { display:flex; gap:10px; align-items:center; flex-wrap:wrap; margin-bottom:10px; }
  button { background:#334155; color:var(--text); border:none; padding:7px 13px; border-radius:8px; cursor:pointer; font-size:.82rem; font-weight:600; }
  button:hover { background:#475569; }
  label.chk { font-size:.82rem; color:var(--muted); display:flex; align-items:center; gap:6px; cursor:pointer; }
  table { width:100%; border-collapse:collapse; font-size:.8rem; }
  th, td { text-align:left; padding:5px 8px; border-bottom:1px solid #263449; }
  th { color:var(--muted); font-weight:600; }
  tr:hover { background:rgba(56,189,248,.06); }
</style>
</head>
<body>
  <header>
    <h1>🛠️ MUST Dev &amp; Modbus Console</h1>
    <div class="nav">
      <span id="connBadge" class="pill">---</span>
      <a href="/" class="pill link">← Головна</a>
      <a href="/stats" class="pill link">📊 Статистика</a>
      <a href="/settings" class="pill link">⚙ Налаштування</a>
      <a href="/update" class="pill link">OTA</a>
    </div>
  </header>

  <section class="panel">
    <h2>Detailed Telemetry</h2>
    <div class="kv-grid">
      <div class="kv"><span>WorkState (raw)</span><span id="vState" class="mono">--</span></div>
      <div class="kv"><span>Bus Voltage</span><span id="vBus" class="mono">--</span></div>
      <div class="kv"><span>Battery (Inv) V / W / I</span><span id="vBatt" class="mono">--</span></div>
      <div class="kv"><span>BMS SOC / SOH (113/114)</span><span id="vBms" class="mono">--</span></div>
      <div class="kv"><span>Inverter Out V / I / W</span><span id="vInv" class="mono">--</span></div>
      <div class="kv"><span>Grid V / I</span><span id="vGridVI" class="mono">--</span></div>
      <div class="kv"><span>Grid P / S</span><span id="vGridPS" class="mono">--</span></div>
      <div class="kv"><span>Load P / S / Q</span><span id="vLoadPSQ" class="mono">--</span></div>
      <div class="kv"><span>Inv Temps (AC / Tr / DC)</span><span id="vTemps" class="mono">--</span></div>
      <div class="kv"><span>Charger Temps (15209/10)</span><span id="vChgTemp" class="mono">--</span></div>
      <div class="kv"><span>Errors (25261..63)</span><span id="vErrs" class="mono">--</span></div>
      <div class="kv"><span>Warnings (25265..66)</span><span id="vWarns" class="mono">--</span></div>
    </div>
  </section>

  <section class="panel">
    <h2>Modbus &amp; System Diagnostics</h2>
    <div class="kv"><span>Last status</span><span id="dErr" class="mono">--</span></div>
    <div class="kv"><span>Packets (OK / Err)</span><span id="dCnt" class="mono">--</span></div>
    <div class="kv"><span>Last RX hex</span><span id="dHex" class="mono">--</span></div>
    <div class="kv"><span>NTP / RSSI / Uptime / Heap</span><span id="dSys" class="mono">--</span></div>
    <div class="kv"><span>Telegram (Sent / Err)</span><span id="dTg" class="mono">--</span></div>
  </section>

  <section class="panel">
    <h2>Raw Holding Registers</h2>
    <div class="controls">
      <button onclick="loadRaw()">Refresh Raw Registers</button>
      <label class="chk"><input id="autoRaw" type="checkbox"> Auto-refresh (4s)</label>
    </div>
    <div id="rawBox" class="mono" style="color:var(--muted);">Loading...</div>
  </section>

<script>
const $ = id => document.getElementById(id);

const REG_NAMES = {
  113:   'BMS SOC (%)',
  114:   'BMS SOH (%)',
  15209: 'Charger Radiator Temp (C)',
  15210: 'Charger External Temp (C)',
  25201: 'WorkState',
  25202: 'AC Voltage Grade (V)',
  25203: 'Rated Power (VA)',
  25205: 'Battery Voltage (x0.1 V)',
  25206: 'Inverter Voltage (x0.1 V)',
  25207: 'Grid Voltage (x0.1 V)',
  25208: 'Bus Voltage (x0.1 V)',
  25209: 'Control Current (x0.1 A)',
  25210: 'Inverter Current (x0.1 A)',
  25211: 'Grid Current (x0.1 A)',
  25212: 'Load Current (x0.1 A)',
  25213: 'PInverter (W)',
  25214: 'PGrid (W, - = from grid)',
  25215: 'PLoad (W)',
  25216: 'Load Percent (%)',
  25217: 'SInverter (VA)',
  25218: 'SGrid (VA)',
  25219: 'SLoad (VA)',
  25221: 'QInverter (var)',
  25222: 'QGrid (var)',
  25223: 'QLoad (var)',
  25225: 'Inverter Freq (x0.01 Hz)',
  25226: 'Grid Freq (x0.01 Hz)',
  25233: 'AC Radiator Temp (C)',
  25234: 'Transformer Temp (C)',
  25235: 'DC Radiator Temp (C)',
  25261: 'Error Message 1',
  25262: 'Error Message 2',
  25263: 'Error Message 3',
  25264: 'Reserved',
  25265: 'Warning Message 1',
  25266: 'Warning Message 2',
  25273: 'Battery Power (W)',
  25274: 'Battery Current (A)'
};

const hex4 = v => '0x' + v.toString(16).toUpperCase().padStart(4, '0');

async function fetchTelemetry() {
  try {
    const r = await fetch('/api/telemetry', { cache: 'no-store' });
    const d = await r.json();

    $('connBadge').textContent = d.valid ? 'RS485 ONLINE' : 'RS485 OFFLINE';
    $('connBadge').className = 'pill ' + (d.valid ? 'ok' : 'err');

    $('vState').textContent = `${d.work_state_str} (${d.work_state})`;
    $('vBus').textContent = `${d.bus_v.toFixed(1)} V`;
    $('vBatt').textContent = `${d.battery_v.toFixed(1)} V / ${d.battery_w} W / ${d.battery_i_raw} A`;
    $('vBms').textContent = d.bms_valid ? `${d.bms_soc}% / ${d.bms_soh >= 0 ? d.bms_soh + '%' : '--'}` : 'no reply';
    $('vInv').textContent = `${d.inverter_v.toFixed(1)} V / ${d.inverter_i.toFixed(1)} A / ${d.inverter_w} W`;
    $('vGridVI').textContent = `${d.grid_v.toFixed(1)} V / ${d.grid_i.toFixed(1)} A`;
    $('vGridPS').textContent = `${d.grid_w} W / ${d.grid_va} VA`;
    $('vLoadPSQ').textContent = `${d.load_w} W / ${d.load_va} VA / ${d.load_var} var`;
    $('vTemps').textContent = `${d.temp_ac}°C / ${d.temp_tr}°C / ${d.temp_dc}°C`;
    $('vChgTemp').textContent = d.chg_temp_valid ? `${d.chg_rad_temp}°C / ${d.chg_ext_temp}°C` : 'no reply';
    $('vErrs').textContent = d.fault_valid ? `${hex4(d.err1)} ${hex4(d.err2)} ${hex4(d.err3)}` : 'no reply';
    $('vWarns').textContent = d.fault_valid ? `${hex4(d.warn1)} ${hex4(d.warn2)}` : 'no reply';

    const total = d.ok_count + d.err_count;
    const errPct = total ? ((d.err_count / total) * 100).toFixed(1) : '0.0';
    $('dErr').textContent = d.last_error + (d.exc_code ? ` (exc ${d.exc_code})` : '');
    $('dCnt').textContent = `${d.ok_count} / ${d.err_count} (${errPct}% err)`;
    $('dHex').textContent = d.last_rx_hex || '(empty)';
    $('dSys').textContent = `${d.time_synced ? 'NTP OK' : 'No NTP'} / ${d.rssi} dBm / ${d.uptime_s}s / ${Math.round(d.free_heap / 1024)} KB`;
    $('dTg').textContent = `${d.tg_sent || 0} / ${d.tg_err || 0}` + (d.tg_last_err ? ` (${d.tg_last_err})` : '');
    } catch (_) {
    $('connBadge').textContent = 'WEB ERR';
    $('connBadge').className = 'pill err';
    }
}

async function loadRaw() {
  try {
    const r = await fetch('/api/raw', { cache: 'no-store' });
    const d = await r.json();
    let html = '<table><tr><th>Addr</th><th>Name</th><th>Uint16</th><th>Int16</th><th>Hex</th></tr>';
    const addRow = (addr, v) => {
      const s = v > 32767 ? v - 65536 : v;
      const name = REG_NAMES[addr] || '';
      html += `<tr><td class="mono">${addr}</td><td>${name}</td><td class="mono">${v}</td><td class="mono">${s}</td><td class="mono">${hex4(v)}</td></tr>`;
    };
    const addRows = (start, arr) => arr.forEach((v, i) => addRow(start + i, v));

    if (d.bms_valid) addRows(d.bms_start, d.bms);
    if (d.chg_valid) addRows(d.chg_start, d.chg);
    addRows(d.main_start, d.main);
    if (d.fault_valid) addRows(d.fault_start, d.fault);
    addRows(d.batt_start, d.batt);

    html += '</table>';
    $('rawBox').innerHTML = html;
  } catch (_) {
    $('rawBox').textContent = 'Failed to load raw registers';
  }
}

fetchTelemetry();
loadRaw();
setInterval(fetchTelemetry, 2000);
setInterval(() => { if ($('autoRaw').checked) loadRaw(); }, 4000);
</script>
</body>
</html>
)rawliteral";

static const char OTA_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="uk">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>MUST OTA Update</title>
<style>
  :root { --bg:#0f172a; --card:#1e293b; --border:#334155; --text:#f1f5f9; --muted:#94a3b8; --ok:#22c55e; --err:#ef4444; --acc:#38bdf8; }
  * { box-sizing:border-box; margin:0; padding:0; font-family:system-ui,-apple-system,sans-serif; }
  body { background:var(--bg); color:var(--text); min-height:100vh; display:flex; align-items:center; justify-content:center; padding:16px; }
  .card { background:var(--card); border:1px solid var(--border); border-radius:14px; padding:24px; width:100%; max-width:460px; }
  h1 { font-size:1.2rem; margin-bottom:6px; }
  .sub { font-size:.85rem; color:var(--muted); margin-bottom:18px; }
  .drop { border:2px dashed #475569; border-radius:12px; padding:32px 16px; text-align:center; cursor:pointer; transition:.15s; background:rgba(15,23,42,.45); }
  .drop.over { border-color:var(--acc); background:rgba(56,189,248,.12); }
  .drop strong { display:block; font-size:.95rem; margin-bottom:6px; }
  .drop span { font-size:.8rem; color:var(--muted); }
  input[type=file] { display:none; }
  .file-info { margin-top:14px; padding:10px 12px; border-radius:10px; background:#0f172a; border:1px solid var(--border); font-size:.84rem; display:none; justify-content:space-between; gap:10px; }
  .btn { margin-top:14px; width:100%; padding:10px 14px; border:none; border-radius:10px; background:var(--acc); color:#0f172a; font-weight:700; font-size:.92rem; cursor:pointer; }
  .btn:disabled { opacity:.4; cursor:not-allowed; }
  .bar-wrap { margin-top:14px; background:#0f172a; border-radius:999px; height:10px; overflow:hidden; display:none; }
  .bar { height:100%; width:0%; background:var(--acc); transition:width .1s linear; }
  .status { margin-top:12px; font-size:.85rem; min-height:1.2em; color:var(--muted); }
  .status.ok { color:var(--ok); }
  .status.err { color:var(--err); }
  .links { margin-top:16px; display:flex; justify-content:space-between; font-size:.85rem; }
  .links a { color:var(--acc); text-decoration:none; }
</style>
</head>
<body>
  <div class="card">
    <h1>Оновлення прошивки (OTA)</h1>
    <div class="sub">Перетягни <code>firmware.bin</code>, перевір файл і натисни кнопку</div>

    <div id="drop" class="drop">
      <strong>Перетягни firmware.bin сюди</strong>
      <span>або клікни для вибору файлу</span>
      <input id="fileInput" type="file" accept=".bin">
    </div>

    <div id="fileInfo" class="file-info">
      <span id="fileName"></span>
      <span id="fileSize" style="color:var(--muted);"></span>
    </div>

    <button id="flashBtn" class="btn" disabled>Flash Firmware</button>

    <div id="barWrap" class="bar-wrap"><div id="bar" class="bar"></div></div>
    <div id="status" class="status"></div>

    <div class="links">
      <a href="/">← Головна</a>
      <a href="/stats">Статистика</a>
      <a href="/settings">Налаштування</a>
      <a href="/dev">Dev →</a>
    </div>
  </div>

<script>
const drop = document.getElementById('drop');
const input = document.getElementById('fileInput');
const fileInfo = document.getElementById('fileInfo');
const fileName = document.getElementById('fileName');
const fileSize = document.getElementById('fileSize');
const flashBtn = document.getElementById('flashBtn');
const barWrap = document.getElementById('barWrap');
const bar = document.getElementById('bar');
const statusEl = document.getElementById('status');

let selectedFile = null;

function setStatus(msg, cls = '') {
  statusEl.textContent = msg;
  statusEl.className = 'status ' + cls;
}

function selectFile(file) {
  if (!file) return;
  if (!file.name.toLowerCase().endsWith('.bin')) {
    selectedFile = null;
    fileInfo.style.display = 'none';
    flashBtn.disabled = true;
    setStatus('Потрібен саме .bin файл (firmware.bin)', 'err');
    return;
  }
  selectedFile = file;
  fileName.textContent = file.name;
  fileSize.textContent = `${Math.round(file.size / 1024)} KB`;
  fileInfo.style.display = 'flex';
  flashBtn.disabled = false;
  setStatus('Файл готовий. Натисни "Flash Firmware" для прошивки.');
}

function waitAndRedirect() {
  setTimeout(async () => {
    try {
      const r = await fetch('/api/telemetry', { cache: 'no-store' });
      if (r.ok) { location.href = '/'; return; }
    } catch (_) {}
    waitAndRedirect();
  }, 1500);
}

flashBtn.addEventListener('click', () => {
  if (!selectedFile) return;

  const fd = new FormData();
  fd.append('firmware', selectedFile, selectedFile.name);

  const xhr = new XMLHttpRequest();
  xhr.open('POST', '/update?size=' + encodeURIComponent(selectedFile.size), true);

  flashBtn.disabled = true;
  barWrap.style.display = 'block';
  bar.style.width = '0%';
  setStatus(`Завантаження ${selectedFile.name}...`);

  xhr.upload.onprogress = e => {
    if (!e.lengthComputable) return;
    const pct = Math.round((e.loaded / e.total) * 100);
    bar.style.width = pct + '%';
    setStatus(`Завантаження: ${pct}% (${Math.round(e.loaded / 1024)} / ${Math.round(e.total / 1024)} KB)`);
  };

  xhr.onload = () => {
    if (xhr.status === 200) {
      bar.style.width = '100%';
      setStatus('Оновлено! Перезавантаження ESP32...', 'ok');
      setTimeout(waitAndRedirect, 2500);
    } else {
      flashBtn.disabled = false;
      setStatus(`Помилка (${xhr.status}): ${xhr.responseText}`, 'err');
    }
  };

  xhr.onerror = () => {
    flashBtn.disabled = false;
    setStatus('Втрачено зʼєднання під час завантаження', 'err');
  };
  xhr.send(fd);
});

drop.addEventListener('click', () => input.click());
input.addEventListener('change', () => selectFile(input.files[0]));

['dragenter', 'dragover'].forEach(ev =>
  drop.addEventListener(ev, e => { e.preventDefault(); drop.classList.add('over'); })
);
['dragleave', 'drop'].forEach(ev =>
  drop.addEventListener(ev, e => { e.preventDefault(); drop.classList.remove('over'); })
);
drop.addEventListener('drop', e => selectFile(e.dataTransfer.files[0]));
</script>
</body>
</html>
)rawliteral";