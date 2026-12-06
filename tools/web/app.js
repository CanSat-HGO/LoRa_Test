"use strict";
// CanSat Bodenstation – Frontend (ohne Build-Schritt, ohne Chart-Bibliothek)

const COLORS = {
  green: "#3fb950", orange: "#f0883e", blue: "#58a6ff", red: "#f85149",
  purple: "#bc8cff", yellow: "#d29922", cyan: "#39c5cf",
};
const STALE_S = 8;     // ab hier gilt die Verbindung als "verzögert" (Teensy sendet alle 5 s)
const LOST_S = 20;     // ab hier als "verloren"

const state = {
  records: [],
  stats: null,
  windowS: 300,
  serverOffset: 0,     // Serverzeit - Browserzeit
  home: null,          // eigener Standort {lat, lon}
  baseT: 0,            // Bezugszeitpunkt fuer "ueber Start" / Max-Hoehe
};

// Erster Datensatz ab dem Bezugszeitpunkt (nach QNH-Wechsel oder "Start = jetzt")
function baseRecs() {
  return state.records.filter((r) => r.t >= state.baseT);
}

// ---------------------------------------------------------------------------
// Hilfsfunktionen
// ---------------------------------------------------------------------------
const $ = (id) => document.getElementById(id);
const num = (v) => v !== null && v !== undefined && Number.isFinite(v);
const fmt = (v, d = 1) => (num(v) ? v.toFixed(d) : "–");
const now = () => Date.now() / 1000 + state.serverOffset;

function lastValid(key) {
  for (let i = state.records.length - 1; i >= 0; i--) {
    const v = state.records[i][key];
    if (num(v)) return { v, rec: state.records[i] };
  }
  return null;
}

function haversine(a, b) {
  const R = 6371000, rad = Math.PI / 180;
  const dLat = (b.lat - a.lat) * rad, dLon = (b.lon - a.lon) * rad;
  const h = Math.sin(dLat / 2) ** 2 + Math.cos(a.lat * rad) * Math.cos(b.lat * rad) * Math.sin(dLon / 2) ** 2;
  return 2 * R * Math.asin(Math.sqrt(h));
}

function bearing(a, b) {
  const rad = Math.PI / 180;
  const y = Math.sin((b.lon - a.lon) * rad) * Math.cos(b.lat * rad);
  const x = Math.cos(a.lat * rad) * Math.sin(b.lat * rad) -
            Math.sin(a.lat * rad) * Math.cos(b.lat * rad) * Math.cos((b.lon - a.lon) * rad);
  return (Math.atan2(y, x) / rad + 360) % 360;
}

function compass(deg) {
  return ["N", "NO", "O", "SO", "S", "SW", "W", "NW"][Math.round(deg / 45) % 8];
}

function fmtDist(m) {
  if (!num(m)) return "–";
  return m >= 1000 ? `${(m / 1000).toFixed(2)} km` : `${m.toFixed(0)} m`;
}

function fmtDuration(s) {
  if (!num(s) || s < 0) return "–";
  s = Math.floor(s);
  const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60), sec = s % 60;
  const mm = String(m).padStart(2, "0"), ss = String(sec).padStart(2, "0");
  return h ? `${h}:${mm}:${ss}` : `${mm}:${ss}`;
}

// Steigrate per linearer Regression über die letzten ~4 s
function varioAt(i) {
  const recs = state.records, t1 = recs[i].t;
  let n = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
  for (let j = i; j >= 0 && t1 - recs[j].t <= 4.5; j--) {
    const y = recs[j].hoehe_m;
    if (!num(y)) continue;
    const x = recs[j].t - t1;
    n++; sx += x; sy += y; sxx += x * x; sxy += x * y;
  }
  if (n < 2) return null;
  const d = n * sxx - sx * sx;
  return d === 0 ? null : (n * sxy - sx * sy) / d;
}

function enrich(i) {
  const r = state.records[i];
  r.vario = varioAt(i);
  r.gap = i > 0 ? r.t - state.records[i - 1].t : null;
  const prev = i > 0 ? state.records[i - 1].zaehler : null;
  r.lostHere = num(prev) && num(r.zaehler) && r.zaehler > prev + 1 ? r.zaehler - prev - 1 : 0;
}

// ---------------------------------------------------------------------------
// Diagramme (Canvas)
// ---------------------------------------------------------------------------
class LineChart {
  constructor(canvas, series, opts = {}) {
    this.c = canvas;
    this.ctx = canvas.getContext("2d");
    this.series = series;          // [{key, color, label, bars?}]
    this.opts = opts;              // {unit, decimals, zeroLine, minSpan}
    this.hoverX = null;
    canvas.addEventListener("mousemove", (e) => { this.hoverX = e.offsetX; this.draw(); });
    canvas.addEventListener("mouseleave", () => { this.hoverX = null; this.draw(); });
    new ResizeObserver(() => this.draw()).observe(canvas);
  }

  draw() {
    const c = this.c, ctx = this.ctx, dpr = window.devicePixelRatio || 1;
    const W = c.clientWidth, H = c.clientHeight;
    if (!W || !H) return;
    if (c.width !== Math.round(W * dpr) || c.height !== Math.round(H * dpr)) {
      c.width = Math.round(W * dpr); c.height = Math.round(H * dpr);
    }
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, W, H);

    const recs = state.records;
    const tEnd = recs.length ? Math.max(now(), recs[recs.length - 1].t) : now();
    // Fenster nie vor dem ersten Datenpunkt beginnen lassen (sonst klebt die Kurve rechts)
    const tFirst = recs.length ? recs[0].t : tEnd - 60;
    const tStart = state.windowS ? Math.max(tEnd - state.windowS, Math.min(tFirst, tEnd - 30)) : tFirst;
    const vis = recs.filter((r) => r.t >= tStart);

    let lo = Infinity, hi = -Infinity;
    for (const r of vis) for (const s of this.series) {
      const v = r[s.key];
      if (num(v)) { lo = Math.min(lo, v); hi = Math.max(hi, v); }
    }
    const L = 52, R = 10, T = 10, B = 22;
    const pw = W - L - R, ph = H - T - B;

    ctx.font = "11px -apple-system, Segoe UI, sans-serif";
    ctx.fillStyle = "#8b98a8";
    if (!Number.isFinite(lo)) {
      ctx.textAlign = "center";
      ctx.fillText("keine Daten", W / 2, H / 2);
      return;
    }
    if (this.opts.zeroLine) { lo = Math.min(lo, 0); hi = Math.max(hi, 0); }
    const minSpan = this.opts.minSpan ?? 1;
    if (hi - lo < minSpan) { const m = (hi + lo) / 2; lo = m - minSpan / 2; hi = m + minSpan / 2; }
    const pad = (hi - lo) * 0.08; lo -= pad; hi += pad;

    const X = (t) => L + ((t - tStart) / Math.max(1e-6, tEnd - tStart)) * pw;
    const Y = (v) => T + (1 - (v - lo) / (hi - lo)) * ph;

    // Gitter + Achsen
    ctx.strokeStyle = "#222a35"; ctx.lineWidth = 1;
    ctx.textAlign = "right"; ctx.textBaseline = "middle";
    const yTicks = niceTicks(lo, hi, Math.max(2, Math.floor(ph / 40)));
    for (const v of yTicks) {
      const y = Math.round(Y(v)) + 0.5;
      ctx.beginPath(); ctx.moveTo(L, y); ctx.lineTo(W - R, y); ctx.stroke();
      ctx.fillText(formatTick(v, yTicks), L - 6, y);
    }
    ctx.textAlign = "center"; ctx.textBaseline = "top";
    const span = tEnd - tStart;
    const step = [5, 10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600].find((s) => span / s <= Math.max(2, pw / 90)) || 7200;
    for (let t = Math.ceil(tStart / step) * step; t <= tEnd; t += step) {
      const x = Math.round(X(t)) + 0.5;
      ctx.beginPath(); ctx.moveTo(x, T); ctx.lineTo(x, T + ph); ctx.stroke();
      ctx.fillText(clockLabel(t, step), x, T + ph + 5);
    }
    if (this.opts.zeroLine && lo < 0 && hi > 0) {
      ctx.strokeStyle = "#3a4555";
      ctx.beginPath(); ctx.moveTo(L, Y(0)); ctx.lineTo(W - R, Y(0)); ctx.stroke();
    }

    // Datenreihen (Lücken > 3× Median-Abstand werden nicht verbunden)
    ctx.save();
    ctx.beginPath(); ctx.rect(L, T, pw, ph); ctx.clip();
    const gapLimit = Math.max(8, 3 * medianGap(vis));
    for (const s of this.series) {
      ctx.strokeStyle = s.color; ctx.fillStyle = s.color; ctx.lineWidth = 1.8;
      if (s.bars) {
        for (const r of vis) if (num(r[s.key]) && r[s.key] > 0) {
          const x = X(r.t);
          ctx.fillRect(x - 1.5, Y(r[s.key]), 3, Y(Math.max(lo, 0)) - Y(r[s.key]));
        }
        continue;
      }
      ctx.beginPath();
      let pen = false, lastT = null;
      for (const r of vis) {
        const v = r[s.key];
        if (!num(v)) { pen = false; continue; }
        const x = X(r.t), y = Y(v);
        if (pen && lastT !== null && r.t - lastT > gapLimit) pen = false;
        pen ? ctx.lineTo(x, y) : ctx.moveTo(x, y);
        pen = true; lastT = r.t;
      }
      ctx.stroke();
      if (vis.length < 120) for (const r of vis) if (num(r[s.key])) {
        ctx.beginPath(); ctx.arc(X(r.t), Y(r[s.key]), 1.8, 0, 2 * Math.PI); ctx.fill();
      }
    }
    ctx.restore();

    // Hover: nächster Datensatz
    if (this.hoverX !== null && this.hoverX > L && vis.length) {
      const tH = tStart + ((this.hoverX - L) / pw) * (tEnd - tStart);
      let best = vis[0];
      for (const r of vis) if (Math.abs(r.t - tH) < Math.abs(best.t - tH)) best = r;
      const x = X(best.t);
      ctx.strokeStyle = "#8b98a8"; ctx.setLineDash([3, 3]);
      ctx.beginPath(); ctx.moveTo(x, T); ctx.lineTo(x, T + ph); ctx.stroke(); ctx.setLineDash([]);
      const lines = [clockLabel(best.t, 1)];
      for (const s of this.series) {
        const v = best[s.key];
        lines.push(`${s.label ? s.label + ": " : ""}${num(v) ? v.toFixed(this.opts.decimals ?? 1) : "–"} ${this.opts.unit || ""}`);
      }
      ctx.font = "12px -apple-system, Segoe UI, sans-serif";
      const bw = Math.max(...lines.map((l) => ctx.measureText(l).width)) + 14, bh = lines.length * 16 + 8;
      const bx = x + 10 + bw > W ? x - bw - 10 : x + 10;
      ctx.fillStyle = "rgba(13,17,23,.92)"; ctx.strokeStyle = "#262f3b";
      ctx.fillRect(bx, T + 4, bw, bh); ctx.strokeRect(bx, T + 4, bw, bh);
      ctx.textAlign = "left"; ctx.textBaseline = "top";
      lines.forEach((l, i) => {
        ctx.fillStyle = i === 0 ? "#8b98a8" : (this.series[i - 1]?.color || "#e6edf3");
        ctx.fillText(l, bx + 7, T + 8 + i * 16);
      });
    }
  }
}

function medianGap(recs) {
  if (recs.length < 3) return 2;
  const g = [];
  for (let i = 1; i < recs.length; i++) g.push(recs[i].t - recs[i - 1].t);
  g.sort((a, b) => a - b);
  return g[Math.floor(g.length / 2)];
}

function niceTicks(lo, hi, n) {
  const raw = (hi - lo) / n, mag = 10 ** Math.floor(Math.log10(raw));
  const step = [1, 2, 2.5, 5, 10].map((m) => m * mag).find((s) => s >= raw) || raw;
  const out = [];
  for (let v = Math.ceil(lo / step) * step; v <= hi + 1e-9; v += step) out.push(+v.toPrecision(12));
  return out;
}

function formatTick(v, ticks) {
  const step = ticks.length > 1 ? Math.abs(ticks[1] - ticks[0]) : 1;
  const d = step >= 1 ? 0 : Math.min(3, Math.ceil(-Math.log10(step)));
  return v.toFixed(d);
}

function clockLabel(t, step) {
  const d = new Date(t * 1000);
  const hh = String(d.getHours()).padStart(2, "0"), mm = String(d.getMinutes()).padStart(2, "0");
  const ss = String(d.getSeconds()).padStart(2, "0");
  return step >= 60 ? `${hh}:${mm}` : `${hh}:${mm}:${ss}`;
}

const charts = [
  new LineChart($("chAlt"), [
    { key: "gps_hoehe_m", color: COLORS.orange, label: "GPS" },
    { key: "hoehe_m", color: COLORS.green, label: "Baro" }], { unit: "m", minSpan: 5 }),
  new LineChart($("chVario"), [{ key: "vario", color: COLORS.cyan }], { unit: "m/s", zeroLine: true, minSpan: 2 }),
  new LineChart($("chTemp"), [{ key: "temp_c", color: COLORS.red }], { unit: "°C", decimals: 2, minSpan: 0.5 }),
  new LineChart($("chPress"), [{ key: "druck_hpa", color: COLORS.blue }], { unit: "hPa", decimals: 2, minSpan: 0.5 }),
  new LineChart($("chFreq"), [{ key: "freq_hz", color: COLORS.purple }], { unit: "Hz", minSpan: 50 }),
  new LineChart($("chLink"), [
    { key: "gap", color: COLORS.blue, label: "Abstand" },
    { key: "lostHere", color: COLORS.red, label: "verloren", bars: true }], { unit: "", minSpan: 2, zeroLine: true }),
];

// ---------------------------------------------------------------------------
// Karte
// ---------------------------------------------------------------------------
const mapView = (() => {
  const info = $("mapInfo");
  let map = null, track = null, trackCasing = null, marker = null, startMarker = null, homeMarker = null, homeLine = null;
  const hasLeaflet = typeof window.L !== "undefined";

  if (hasLeaflet) {
    map = L.map("map", { zoomControl: true, attributionControl: true }).setView([51.16, 10.45], 6);
    const osm = L.tileLayer("https://{s}.tile.openstreetmap.org/{z}/{x}/{y}.png", {
      maxZoom: 19, attribution: "© OpenStreetMap",
    });
    const sat = L.tileLayer("https://server.arcgisonline.com/ArcGIS/rest/services/World_Imagery/MapServer/tile/{z}/{y}/{x}", {
      maxZoom: 19, attribution: "© Esri",
    });
    osm.addTo(map);
    L.control.layers({ "Karte": osm, "Satellit": sat }, null, { position: "topright" }).addTo(map);
    L.control.scale({ imperial: false }).addTo(map);
    trackCasing = L.polyline([], { color: "#ffffff", weight: 7, opacity: 0.85 }).addTo(map);
    track = L.polyline([], { color: "#d6336c", weight: 4, opacity: 1 }).addTo(map);
    new ResizeObserver(() => map.invalidateSize()).observe($("map"));
  } else {
    $("map").hidden = true;
    $("trackFallback").hidden = false;
  }

  let firstFix = true;

  function points() {
    return state.records.filter((r) => num(r.lat) && num(r.lon)).map((r) => [r.lat, r.lon]);
  }

  function update() {
    const pts = points();
    const last = pts.length ? { lat: pts[pts.length - 1][0], lon: pts[pts.length - 1][1] } : null;
    const satRec = lastValid("sats");

    if (!last) {
      info.innerHTML = `Warte auf GPS-Fix… (${satRec ? satRec.v.toFixed(0) : 0} Satelliten)`;
    } else {
      const start = { lat: pts[0][0], lon: pts[0][1] };
      let html = `<b>${last.lat.toFixed(6)}, ${last.lon.toFixed(6)}</b> · ${fmtDist(haversine(start, last))} vom Start` +
        ` · <a href="https://www.google.com/maps?q=${last.lat},${last.lon}" target="_blank" rel="noopener">Google Maps</a>`;
      if (state.home) {
        const d = haversine(state.home, last), b = bearing(state.home, last);
        html += `<br>Von mir: <b>${fmtDist(d)}</b> Richtung <b>${b.toFixed(0)}° ${compass(b)}</b>`;
      }
      info.innerHTML = html;
    }

    if (!hasLeaflet) return drawFallback(pts);
    track.setLatLngs(pts);
    trackCasing.setLatLngs(pts);
    if (last) {
      const ll = [last.lat, last.lon];
      if (!marker) {
        marker = L.circleMarker(ll, { radius: 8, color: "#fff", weight: 2, fillColor: COLORS.red, fillOpacity: 1 }).addTo(map);
        startMarker = L.circleMarker(pts[0], { radius: 6, color: "#fff", weight: 2, fillColor: COLORS.green, fillOpacity: 1 })
          .bindTooltip("Start").addTo(map);
      }
      marker.setLatLng(ll);
      const alt = lastValid("hoehe_m");
      marker.bindTooltip(`CanSat · ${alt ? alt.v.toFixed(0) + " m" : ""}`);
      if (firstFix) { map.setView(ll, 16); firstFix = false; }
      else if ($("follow").checked) map.panTo(ll, { animate: true });
    }
    if (state.home) {
      const h = [state.home.lat, state.home.lon];
      if (!homeMarker) {
        homeMarker = L.circleMarker(h, { radius: 6, color: "#fff", weight: 2, fillColor: COLORS.blue, fillOpacity: 1 })
          .bindTooltip("Ich").addTo(map);
        homeLine = L.polyline([], { color: COLORS.blue, weight: 2, dashArray: "6 6" }).addTo(map);
      }
      homeMarker.setLatLng(h);
      homeLine.setLatLngs(last ? [h, [last.lat, last.lon]] : []);
    }
  }

  // Ohne Internet: einfache Spur auf Canvas (Meter relativ zum Start)
  function drawFallback(pts) {
    const c = $("trackFallback"), ctx = c.getContext("2d"), dpr = window.devicePixelRatio || 1;
    const W = c.clientWidth, H = c.clientHeight;
    c.width = W * dpr; c.height = H * dpr; ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.fillStyle = "#0b0f14"; ctx.fillRect(0, 0, W, H);
    ctx.fillStyle = "#8b98a8"; ctx.font = "12px sans-serif";
    ctx.fillText("Offline – Karte nicht verfügbar, Spur relativ zum Start (Norden oben)", 10, 18);
    if (pts.length < 1) return;
    const o = { lat: pts[0][0], lon: pts[0][1] };
    const xy = pts.map(([la, lo]) => [
      (lo - o.lon) * 111320 * Math.cos(o.lat * Math.PI / 180), (la - o.lat) * 110540]);
    const ext = Math.max(50, ...xy.map(([x, y]) => Math.max(Math.abs(x), Math.abs(y)))) * 1.2;
    const s = Math.min(W, H) / 2 / ext, cx = W / 2, cy = H / 2;
    ctx.strokeStyle = COLORS.orange; ctx.lineWidth = 2; ctx.beginPath();
    xy.forEach(([x, y], i) => (i ? ctx.lineTo(cx + x * s, cy - y * s) : ctx.moveTo(cx + x * s, cy - y * s)));
    ctx.stroke();
    ctx.fillStyle = COLORS.green; ctx.beginPath(); ctx.arc(cx, cy, 5, 0, 7); ctx.fill();
    const [lx, ly] = xy[xy.length - 1];
    ctx.fillStyle = COLORS.red; ctx.beginPath(); ctx.arc(cx + lx * s, cy - ly * s, 6, 0, 7); ctx.fill();
    ctx.fillStyle = "#8b98a8"; ctx.fillText(`Maßstab: ${(ext / 1.2).toFixed(0)} m bis Rand`, 10, H - 10);
  }

  return { update, invalidate: () => map && map.invalidateSize() };
})();

// ---------------------------------------------------------------------------
// Kennzahlen
// ---------------------------------------------------------------------------
function tile(k, v, unit, s = "", cls = "") {
  return `<div class="tile ${cls}"><div class="k">${k}</div><div class="v">${v}${unit ? `<small>${unit}</small>` : ""}</div><div class="s">${s}</div></div>`;
}

function renderTiles() {
  const recs = state.records;
  const alt = lastValid("hoehe_m"), temp = lastValid("temp_c"), p = lastValid("druck_hpa");
  const hum = lastValid("feuchte"), freq = recs.length ? recs[recs.length - 1].freq_hz : null;
  const heading = lastValid("heading_deg"), roll = lastValid("roll_deg"), pitch = lastValid("pitch_deg");
  const gyroX = lastValid("gyro_x_dps"), gyroY = lastValid("gyro_y_dps"), gyroZ = lastValid("gyro_z_dps");
  const sats = lastValid("sats"), gpsAlt = lastValid("gps_hoehe_m");
  const vario = recs.length ? recs[recs.length - 1].vario : null;

  const base = baseRecs();
  const baseAlt = base.find((r) => num(r.hoehe_m))?.hoehe_m ?? null;
  let maxAlt = null;
  for (const r of base) if (num(r.hoehe_m)) maxAlt = maxAlt === null ? r.hoehe_m : Math.max(maxAlt, r.hoehe_m);
  const pts = recs.filter((r) => num(r.lat) && num(r.lon));
  const dist = pts.length > 1 ? haversine(pts[0], pts[pts.length - 1]) : null;
  const hasFix = pts.length && now() - pts[pts.length - 1].t < 10;

  let phase = "–";
  if (num(vario)) phase = vario > 2 ? "Aufstieg" : vario < -2 ? "Sinkflug" : "ruhig";

  const s = state.stats || {};
  const total = (s.received || 0) + (s.lost || 0);
  const quality = total ? (100 * (s.received || 0)) / total : null;

  $("tiles").innerHTML = [
    tile("Höhe (Baro)", fmt(alt?.v, 1), "m", num(baseAlt) && alt ? `${fmt(alt.v - baseAlt, 1)} m über Start` : ""),
    tile("Steigrate", num(vario) ? (vario > 0 ? "+" : "") + vario.toFixed(1) : "–", "m/s", phase,
         num(vario) ? (vario > 2 ? "up" : vario < -2 ? "down" : "") : ""),
    tile("Max. Höhe", fmt(maxAlt, 1), "m", num(maxAlt) && num(baseAlt) ? `+${(maxAlt - baseAlt).toFixed(0)} m über Start` : ""),
    tile("Temperatur", fmt(temp?.v, 2), "°C", num(hum?.v) ? `Luftfeuchte ${hum.v.toFixed(1)} %` : ""),
    tile("Luftdruck", fmt(p?.v, 2), "hPa", state.stats?.qnh?.hpa ? `QNH ${state.stats.qnh.hpa.toFixed(1)} hPa` : ""),
    tile("GPS", hasFix ? "Fix" : "kein Fix", "", `${sats ? sats.v.toFixed(0) : 0} Satelliten${gpsAlt ? ` · ${gpsAlt.v.toFixed(0)} m` : ""}`,
         hasFix ? "up" : (recs.length ? "alert" : "")),
    tile("Distanz vom Start", dist !== null ? fmtDist(dist).split(" ")[0] : "–", dist !== null ? fmtDist(dist).split(" ")[1] : "", pts.length ? `${pts.length} Positionen` : ""),
    tile("Frequenz", fmt(freq, 0), "Hz", num(freq) ? "" : "still / keine Daten"),
    tile("BNO055 · Kurs", fmt(heading?.v, 1), "°",
      heading ? `Roll ${fmt(roll?.v, 1)}° · Pitch ${fmt(pitch?.v, 1)}°` : "nicht angeschlossen"),
    tile("Gyro X/Y/Z", gyroX ? fmt(gyroX.v, 1) : "–", "°/s",
      gyroX ? `${fmt(gyroY?.v, 1)} / ${fmt(gyroZ?.v, 1)} °/s` : ""),
    tile("Empfang", quality !== null ? quality.toFixed(0) : "–", "%", `${s.received || 0} ok · ${s.lost || 0} verloren`,
         quality !== null && quality < 80 ? "alert" : ""),
  ].join("");
}

// ---------------------------------------------------------------------------
// Verbindung / Kopfzeile
// ---------------------------------------------------------------------------
function renderStatus() {
  const s = state.stats;
  if (!s) return;
  const modeTxt = { serial: "Live", demo: "Demo", replay: "Wiedergabe" }[s.mode] || s.mode;
  $("source").textContent = `${modeTxt} · ${s.source || "–"}${s.csv ? " · " + s.csv : ""}`;
  $("dlBtn").style.display = s.csv ? "" : "none";

  const age = s.last_rx ? now() - s.last_rx : null;
  const pill = $("linkPill");
  let cls = "bad", txt = "kein Signal";
  if (s.mode === "serial" && !s.connected) { cls = "bad"; txt = "Stick getrennt"; }
  else if (age === null) { cls = "warn"; txt = "warte auf Daten"; }
  else if (age < STALE_S) { cls = "ok"; txt = "Verbindung OK"; }
  else if (age < LOST_S) { cls = "warn"; txt = "verzögert"; }
  else { cls = "bad"; txt = "Signal verloren"; }
  pill.className = `link-pill ${cls}`;
  $("linkText").textContent = txt;
  $("pktAge").textContent = age === null ? "–" : `vor ${age < 60 ? age.toFixed(1) + " s" : fmtDuration(age)}`;

  const first = state.records[0];
  $("missionTime").textContent = first ? fmtDuration(now() - first.t) : "00:00";

  const recent = state.records.filter((r) => now() - r.t <= 60).length;
  const gaps = state.records.slice(-30).map((r) => r.gap).filter(num);
  const avgGap = gaps.length ? gaps.reduce((a, b) => a + b, 0) / gaps.length : null;
  $("linkStats").innerHTML = [
    ["Pakete/min", recent],
    ["Ø Abstand", avgGap ? avgGap.toFixed(1) + " s" : "–"],
    ["Verworfen", s.rejected],
    ["Teensy-Neustarts", s.restarts],
  ].map(([k, v]) => `<div><span class="k">${k}</span><b>${v}</b></div>`).join("");

  const q = s.qnh || {};
  const qs = $("qnhState");
  qs.className = `qnh-state ${q.state || ""}`;
  qs.textContent = q.state === "sending" ? `sende… (${q.tries})` : q.msg || "";
  $("qnhForm").querySelector("button").disabled = !s.can_send;
  $("qnhForm").title = s.can_send ? "Relativer Luftdruck (NHN) vom Wetterbericht – wird per Funk an den Teensy geschickt"
                                  : "Nur im Live-Betrieb mit verbundenem Stick möglich";
}

// ---------------------------------------------------------------------------
// Log
// ---------------------------------------------------------------------------
function addLog(e) {
  if (e.kind === "ack" && e.text.startsWith("ACK,QNH")) { state.baseT = e.t; dirty = true; }
  const el = $("log");
  const row = document.createElement("div");
  row.className = `row ${e.kind}`;
  const t = new Date(e.t * 1000).toLocaleTimeString("de-DE");
  const prefix = { rx: "", bad: "verworfen: ", ack: "← ", tx: "→ ", info: "", err: "" }[e.kind] ?? "";
  row.innerHTML = `<span class="t">${t}</span>`;
  row.append(prefix + e.text);
  el.append(row);
  while (el.childElementCount > 400) el.firstChild.remove();
  if (!$("logPause").checked) el.scrollTop = el.scrollHeight;
}

// ---------------------------------------------------------------------------
// Datenfluss
// ---------------------------------------------------------------------------
let dirty = true;

function addRecord(r) {
  state.records.push(r);
  enrich(state.records.length - 1);
  dirty = true;
}

async function init() {
  const res = await fetch("/api/state");
  const snap = await res.json();
  state.stats = snap.stats;
  state.serverOffset = snap.stats.now - Date.now() / 1000;
  state.records = [];
  for (const r of snap.records) addRecord(r);
  $("log").innerHTML = "";
  snap.log.forEach(addLog);
  connectEvents();
}

function connectEvents() {
  const es = new EventSource("/api/events");
  es.onmessage = (m) => {
    const e = JSON.parse(m.data);
    if (e.type === "rec") addRecord(e.rec);
    else if (e.type === "log") addLog(e);
    else if (e.type === "status") {
      state.stats = e.stats;
      state.serverOffset = e.stats.now - Date.now() / 1000;
    }
  };
  es.onerror = () => {
    $("linkPill").className = "link-pill bad";
    $("linkText").textContent = "Server nicht erreichbar";
  };
}

function frame() {
  if (dirty) {
    charts.forEach((c) => c.draw());
    mapView.update();
    renderTiles();
    dirty = false;
  }
  renderStatus();
}

// ---------------------------------------------------------------------------
// Bedienung
// ---------------------------------------------------------------------------
document.querySelectorAll("#windowSel button").forEach((b) => b.addEventListener("click", () => {
  document.querySelectorAll("#windowSel button").forEach((x) => x.classList.toggle("on", x === b));
  state.windowS = +b.dataset.w;
  try { localStorage.setItem("windowS", b.dataset.w); } catch (_) {}
  dirty = true;
}));
try {
  const w = localStorage.getItem("windowS");
  if (w !== null) document.querySelector(`#windowSel button[data-w="${w}"]`)?.click();
} catch (_) {}

document.querySelectorAll(".panel .max").forEach((b) => b.addEventListener("click", () => {
  const p = b.closest(".panel");
  const on = !p.classList.contains("maxed");
  document.querySelectorAll(".panel.maxed").forEach((x) => x.classList.remove("maxed"));
  p.classList.toggle("maxed", on);
  b.textContent = on ? "✕" : "⤢";
  setTimeout(() => { mapView.invalidate(); dirty = true; }, 50);
}));
document.addEventListener("keydown", (e) => {
  if (e.key === "Escape") document.querySelectorAll(".panel.maxed .max").forEach((b) => b.click());
});

$("qnhForm").addEventListener("submit", async (e) => {
  e.preventDefault();
  const hpa = parseFloat($("qnhInput").value);
  const qs = $("qnhState");
  if (!(hpa >= 900 && hpa <= 1100)) { qs.className = "qnh-state error"; qs.textContent = "900–1100 hPa"; return; }
  const res = await fetch("/api/qnh", { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify({ hpa }) });
  if (!res.ok) { qs.className = "qnh-state error"; qs.textContent = (await res.json()).error || "Fehler"; }
});

$("zeroBtn").addEventListener("click", () => {
  state.baseT = state.records.length ? state.records[state.records.length - 1].t : now();
  dirty = true;
});

$("myPosBtn").addEventListener("click", () => {
  if (!navigator.geolocation) return alert("Standort wird von diesem Browser nicht unterstützt.");
  $("myPosBtn").textContent = "📍 suche…";
  navigator.geolocation.watchPosition(
    (p) => { state.home = { lat: p.coords.latitude, lon: p.coords.longitude }; $("myPosBtn").textContent = "📍 Standort aktiv"; dirty = true; },
    (err) => { $("myPosBtn").textContent = "📍 Mein Standort"; alert("Standort nicht verfügbar: " + err.message); },
    { enableHighAccuracy: true, maximumAge: 5000 });
});

init().catch((e) => {
  $("linkText").textContent = "Server nicht erreichbar";
  console.error(e);
});
setInterval(frame, 500);
setInterval(() => { dirty = true; }, 2000);   // Zeitachse weiterlaufen lassen
