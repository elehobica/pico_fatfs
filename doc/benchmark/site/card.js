/*------------------------------------------------------
 Copyright (c) 2026, Elehobica
 Released under the BSD-2-Clause
 refer to https://opensource.org/licenses/BSD-2-Clause
------------------------------------------------------
*/
// Benchmark of one card (card.html#card=N). Shared part: common.js
(() => {
  "use strict";
  const B = window.Bench;
  const D = B.D;
  const OPS = ["write", "read"];
  const METRICS = ["speed", "latency"];

  const state = {
    card: D.cards[0].no,
    metrics: new Set(["speed", "latency"]),  // speed and / or latency, one chart each (speed above latency)
    range: "band",
    sizes: new Set(D.sizes),
    boards: new Set(D.boards.map(b => b.id)),
    ifs: new Set(D.ifs.map(i => i.id)),
  };

  // ---- state <-> URL hash ----
  function saveHash() {
    const p = new URLSearchParams();
    p.set("card", state.card);
    p.set("metric", [...state.metrics].join(","));
    p.set("range", state.range);
    p.set("size", [...state.sizes].join(","));
    p.set("board", [...state.boards].join(","));
    p.set("if", [...state.ifs].join(","));
    history.replaceState(null, "", "#" + p.toString());
  }
  function loadHash() {
    const p = new URLSearchParams(location.hash.slice(1));
    const list = (key, conv, valid) => {
      if (!p.has(key)) return null;
      return new Set(p.get(key).split(",").filter(s => s !== "").map(conv).filter(v => valid.includes(v)));
    };
    const no = Number(p.get("card"));
    if (D.cards.some(c => c.no === no)) state.card = no;
    state.metrics = list("metric", String, METRICS) || state.metrics;
    if (B.RANGES.includes(p.get("range"))) state.range = p.get("range");
    state.sizes = list("size", Number, D.sizes) || state.sizes;
    state.boards = list("board", String, D.boards.map(b => b.id)) || state.boards;
    state.ifs = list("if", String, D.ifs.map(i => i.id)) || state.ifs;
  }
  const card = () => D.cards.find(c => c.no === state.card);

  // DOM helper for HTML elements
  function h(tag, attrs = {}, ...children) {
    const e = document.createElement(tag);
    for (const [k, v] of Object.entries(attrs)) {
      if (k === "class") e.className = v; else e.setAttribute(k, v);
    }
    e.append(...children.filter(c => c !== null && c !== undefined));
    return e;
  }

  // the clock the card was accessed at, from the "Operation" line of the log
  function clockOf(clk) {
    const spi = clk.match(/clk_fast:\s*([\d.]+ MHz)/);
    if (spi) return spi[1];
    const sdio = clk.match(/clk:\s*([\d.]+ MHz)(?:\s*\(([^,)]+))?/);
    return sdio ? (sdio[2] ? `${sdio[1]}, ${sdio[2]}` : sdio[1]) : clk;
  }

  // ---- card information ----
  function renderInfo(c) {
    document.title = `${c.no} ${c.name} - pico_fatfs benchmark`;
    document.getElementById("card-title").textContent = `${c.no}  ${c.name}`;
    const nav = (id, d, label) => {
      // cyclic: the last card is followed by the first one
      const n = D.cards.length;
      const i = (D.cards.findIndex(x => x.no === c.no) + d + n) % n;
      const span = document.getElementById(id);
      span.replaceChildren();
      if (n > 1) {
        const t = D.cards[i];
        const a = h("a", { href: B.cardUrl(t) }, d < 0 ? `${label} ${t.no}  ${t.name}` : `${t.no}  ${t.name} ${label}`);
        a.addEventListener("click", e => { e.preventDefault(); state.card = t.no; update(); window.scrollTo(0, 0); window.benchPageView(); });
        span.append(a);
      }
    };
    nav("nav-prev", -1, "<");
    nav("nav-next", 1, ">");

    const sp = c.spec || {}, info = c.info || {};
    const rows = [
      ["Vendor", sp.vendor], ["Name", sp.name], ["Capacity", sp.capacity], ["P/N", sp.pn],
      ["Standard", sp.standard], ["Format", sp.format],
      ["Card ID", info.id], ["Card size", info.size && info.size.replace(/\s*\(GB = 1E9 bytes\)/, "")],
    ];
    const dl = h("dl");
    rows.forEach(([k, v]) => { if (v && v !== "-") dl.append(h("dt", {}, k), h("dd", {}, v)); });
    dl.append(h("dt", {}, "Logs"), h("dd", {}, h("a", { href: B.logUrl(c), target: "_blank" }, "doc/benchmark/" + c.folder)));
    const box = document.getElementById("card-info");
    box.replaceChildren(c.image ? h("img", { src: c.image, alt: c.name }) : h("div"), dl);
  }

  // ---- controls ----
  function toggle(set, v, on) { on ? set.add(v) : set.delete(v); update(); }
  function buildControls() {
    document.querySelectorAll('input[name="metric"]').forEach(r => {
      r.checked = state.metrics.has(r.value);
      r.addEventListener("change", () => toggle(state.metrics, r.value, r.checked));
    });
    const rs = document.getElementById("range");
    rs.value = state.range;
    rs.addEventListener("change", () => { state.range = rs.value; update(); });
    const fs = document.getElementById("f-size");
    D.sizes.forEach(s => B.checkbox(fs, `${s} bytes`, state.sizes.has(s), on => toggle(state.sizes, s, on)));
    const fb = document.getElementById("f-board");
    D.boards.forEach(b => B.checkbox(fb, b.label, state.boards.has(b.id), on => toggle(state.boards, b.id, on)));
    const fi = document.getElementById("f-if");
    D.ifs.forEach(i => B.checkbox(fi, i.label, state.ifs.has(i.id), on => toggle(state.ifs, i.id, on)));
  }

  // ---- charts: one per metric (speed above latency); one group per size, panels Write and Read ----
  function renderChart(c, ser, sizes) {
    const box = document.getElementById("chart");
    box.replaceChildren();
    const metrics = METRICS.filter(m => state.metrics.has(m));
    if (!metrics.length) {
      box.append(h("div", { class: "empty" }, "Select speed and / or latency."));
      return;
    }
    metrics.forEach(metric => {
      const div = h("div", { class: "chart" });
      box.append(div);
      B.renderBarChart(div, {
        ser, metric, range: state.range, labelW: 110,
        ariaLabel: `${c.name} ${metric}`,
        emptyText: "Select at least one size, board and interface.",
        groups: sizes.map(size => ({ size, label: `${size} bytes` })),
        panels: OPS.map(op => ({ op, title: metric === "speed"
          ? `f_${op}()  [KB/s]` : `Latency of f_${op}()  [us]` })),
        statsOf: (g, p, s) => B.stats(c, s.board, s.iface, g.size, p.op, metric),
        tipHead: (g, p, s) => `<b>${B.boardLabel(s.board)} ${B.ifLabel(s.iface)}</b>, ${g.size} bytes, ${p.op}`,
      });
    });
  }

  // ---- results table: every log of the card ----
  function renderResults(c) {
    const t = h("table");
    const head1 = t.insertRow(), head2 = t.insertRow();
    const th = (row, text, attrs = {}) => row.append(h("th", attrs, text));
    ["Board", "Interface", "Size", "Clock"].forEach(x => th(head1, x, { rowspan: 2 }));
    th(head1, "Speed [KB/s]", { colspan: 4, class: "group" });
    th(head1, "Latency [us]", { colspan: 4, class: "group" });
    ["Write", "Read", "Write", "Read"].forEach(x => th(head2, x, { colspan: 2, class: "sub" }));
    // two cells each: the median (aligned on the right) and the range (aligned on the left)
    const cells = (med, lo, hi) => med === undefined
      ? [h("td", { class: "med" }, "-"), h("td", { class: "rng" })]
      : [h("td", { class: "med" }, h("b", {}, B.fmt(med))), h("td", { class: "rng" }, `(${B.fmt(lo)} - ${B.fmt(hi)})`)];
    const speed = st => st ? cells(st.med, st.min, st.max) : cells();
    const lat = st => st ? cells(st.latMed, st.latMin, st.latMax) : cells();
    // the same order as the charts: per size, then per interface (Pico, Pico 2)
    D.sizes.forEach(size => D.ifs.forEach(i => D.boards.forEach(b => {
      const log = c.logs[`${b.id}_${i.id}_${size}`];
      if (!log) return;
      const w = B.stats(c, b.id, i.id, size, "write", "speed"), r = B.stats(c, b.id, i.id, size, "read", "speed");
      const row = t.insertRow();
      const td = (...x) => row.append(h("td", {}, ...x));
      const sw = h("i", { class: "swatch" });
      sw.style.background = B.fill(b.id, i.id);
      td(sw, b.label);
      td(i.label);
      td(String(size));
      const clk = h("span", { title: log.clk + (log.pad ? `\nSCK / CLK pad: ${log.pad}` : "") }, clockOf(log.clk));
      td(clk);
      row.append(...speed(w), ...speed(r), ...lat(w), ...lat(r));
    })));
    document.getElementById("results").replaceChildren(t);
  }

  // ---- passes of each log ----
  function renderPasses(c) {
    const box = document.getElementById("passes");
    box.replaceChildren();
    D.ifs.forEach(i => D.boards.forEach(b => D.sizes.forEach(size => {
      const key = `${b.id}_${i.id}_${size}`;
      const log = c.logs[key];
      if (!log) return;
      const t = h("table");
      const head = t.insertRow();
      ["Pass", "Write KB/s", "max us", "min us", "avg us", "Read KB/s", "max us", "min us", "avg us"]
        .forEach(x => head.append(h("th", {}, x)));
      const n = Math.max(log.write.length, log.read.length);
      for (let k = 0; k < n; k++) {
        const row = t.insertRow();
        row.append(h("td", {}, String(k + 1)));
        [log.write[k], log.read[k]].forEach(v => (v || [null, null, null, null]).forEach(x =>
          row.append(h("td", {}, x === null ? "-" : B.fmt(x)))));
      }
      box.append(h("div", { class: "pass-log" },
        h("div", { class: "pass-head" }, `${b.label} ${i.label}, ${size} bytes `,
          h("a", { href: B.logFileUrl(c, key), target: "_blank" }, "log")),
        t));
    })));
  }

  function update() {
    saveHash();
    const c = card();
    const ser = B.series(state.boards, state.ifs);
    const sizes = D.sizes.filter(s => state.sizes.has(s));
    renderInfo(c);
    B.renderLegend(document.getElementById("legend"), ser);
    renderChart(c, ser, sizes);
    renderResults(c);
    renderPasses(c);
  }

  loadHash();
  buildControls();
  update();
  window.benchPageView();
  let timer = 0;
  window.addEventListener("resize", () => { clearTimeout(timer); timer = setTimeout(update, 100); });
})();
