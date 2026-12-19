/*------------------------------------------------------
 Copyright (c) 2026, Elehobica
 Released under the BSD-2-Clause
 refer to https://opensource.org/licenses/BSD-2-Clause
------------------------------------------------------
*/
// Benchmark of all the cards (index.html). Shared part: common.js
(() => {
  "use strict";
  const B = window.Bench;
  const D = B.D;

  const state = {
    op: "write",
    metric: "speed",  // speed (KB/s) or latency (us of a single call)
    sizes: new Set(D.sizes),
    boards: new Set(D.boards.map(b => b.id)),
    ifs: new Set(D.ifs.map(i => i.id)),
    cards: new Set(D.cards.map(c => c.no)),
    range: "band",  // what the bar shows: band / whisker (median with min - max), median, average, best or worst
    // order of the cards: by card number, or by the performance (average of the bars shown for each card)
    sort: "number",
  };
  const SORTS = ["number", "asc", "desc"];

  // ---- state <-> URL hash (to share a selection by link) ----
  function saveHash() {
    const p = new URLSearchParams();
    p.set("op", state.op);
    p.set("metric", state.metric);
    p.set("size", [...state.sizes].join(","));
    p.set("board", [...state.boards].join(","));
    p.set("if", [...state.ifs].join(","));
    p.set("card", [...state.cards].join(","));
    p.set("range", state.range);
    p.set("sort", state.sort);
    history.replaceState(null, "", "#" + p.toString());
  }
  function loadHash() {
    const p = new URLSearchParams(location.hash.slice(1));
    const list = (key, conv, valid) => {
      if (!p.has(key)) return null;
      return new Set(p.get(key).split(",").filter(s => s !== "").map(conv).filter(v => valid.includes(v)));
    };
    if (["write", "read"].includes(p.get("op"))) state.op = p.get("op");
    if (["speed", "latency"].includes(p.get("metric"))) state.metric = p.get("metric");
    if (B.RANGES.includes(p.get("range"))) state.range = p.get("range");
    if (SORTS.includes(p.get("sort"))) state.sort = p.get("sort");
    state.sizes = list("size", Number, D.sizes) || state.sizes;
    state.boards = list("board", String, D.boards.map(b => b.id)) || state.boards;
    state.ifs = list("if", String, D.ifs.map(i => i.id)) || state.ifs;
    state.cards = list("card", Number, D.cards.map(c => c.no)) || state.cards;
  }

  const vendorOf = c => c.name.split(" ")[0];
  const stats = (c, s, size) => B.stats(c, s.board, s.iface, size, state.op, state.metric);

  // ---- controls ----
  function toggle(set, v, on) { on ? set.add(v) : set.delete(v); update(); }

  function buildControls() {
    document.querySelectorAll('input[name="op"]').forEach(r => {
      r.checked = r.value === state.op;
      r.addEventListener("change", () => { state.op = r.value; update(); });
    });
    document.querySelectorAll('input[name="metric"]').forEach(r => {
      r.checked = r.value === state.metric;
      r.addEventListener("change", () => { state.metric = r.value; update(); });
    });
    const rs = document.getElementById("range");
    rs.value = state.range;
    rs.addEventListener("change", () => { state.range = rs.value; update(); });
    const so = document.getElementById("sort");
    so.value = state.sort;
    so.addEventListener("change", () => { state.sort = so.value; update(); });
    const fs = document.getElementById("f-size");
    D.sizes.forEach(s => B.checkbox(fs, `${s} bytes`, state.sizes.has(s), on => toggle(state.sizes, s, on)));
    const fb = document.getElementById("f-board");
    D.boards.forEach(b => B.checkbox(fb, b.label, state.boards.has(b.id), on => toggle(state.boards, b.id, on)));
    const fi = document.getElementById("f-if");
    D.ifs.forEach(i => B.checkbox(fi, i.label, state.ifs.has(i.id), on => toggle(state.ifs, i.id, on)));

    const list = document.getElementById("card-list");
    const boxes = new Map();
    D.cards.forEach(c => boxes.set(c.no, B.checkbox(list, `${c.no}  ${c.name}`, state.cards.has(c.no),
      on => toggle(state.cards, c.no, on))));
    const btns = document.getElementById("card-buttons");
    const setCards = nos => {
      state.cards = new Set(nos);
      boxes.forEach((b, no) => { b.checked = state.cards.has(no); });
      update();
    };
    const addBtn = (label, fn) => {
      const b = document.createElement("button");
      b.type = "button";
      b.textContent = label;
      b.addEventListener("click", fn);
      btns.appendChild(b);
    };
    addBtn("All", () => setCards(D.cards.map(c => c.no)));
    addBtn("None", () => setCards([]));
    [...new Set(D.cards.map(vendorOf))].sort().forEach(v =>
      addBtn(`${v} only`, () => setCards(D.cards.filter(c => vendorOf(c) === v).map(c => c.no))));
  }

  // ---- chart: one group per card, one panel per size ----
  function renderChart(ser, cards, sizes) {
    B.renderBarChart(document.getElementById("chart"), {
      ser, metric: state.metric, range: state.range, labelW: 300,
      ariaLabel: `${state.op} ${state.metric}`,
      emptyText: "Select at least one size, board, interface and SD card.",
      groups: cards.map(c => ({ card: c, label: `${c.no}  ${c.name}`, image: c.image, href: B.cardUrl(c),
        title: "Details of this card" })),
      panels: sizes.map(size => ({ size, title: state.metric === "speed"
        ? `${size} bytes per f_${state.op}()  [KB/s]` : `Latency of f_${state.op}() of ${size} bytes  [us]` })),
      statsOf: (g, p, s) => stats(g.card, s, p.size),
      tipHead: (g, p, s) => `<b>${g.label}</b><br>${B.boardLabel(s.board)} ${B.ifLabel(s.iface)}, ${p.size} bytes, ${state.op}`,
    });
  }

  function renderTable(ser, cards, sizes) {
    const t = document.createElement("table");
    const head = t.insertRow();
    ["Card", "Board / Interface", "Size", `Median ${B.unit(state.metric)}`, "Average", "Best", "Worst"].forEach(h => {
      const th = document.createElement("th");
      th.textContent = h;
      head.appendChild(th);
    });
    cards.forEach(c => ser.forEach(s => sizes.forEach(size => {
      const st = stats(c, s, size);
      if (!st) return;
      const r = t.insertRow();
      [`${c.no}  ${c.name}`, `${B.boardLabel(s.board)} ${B.ifLabel(s.iface)}`, size,
        B.fmt(st.v.med), B.fmt(st.v.avg), B.fmt(st.v.best), B.fmt(st.v.worst)]
        .forEach(v => { r.insertCell().textContent = v; });
    })));
    document.getElementById("table").replaceChildren(t);
  }

  // simple average of the values the bars show for the card (selected series and sizes):
  // the median for Band and Whisker, otherwise the selected median, average, best or worst; cards without data go last
  function sortKey(c, ser, sizes) {
    const v = [];
    ser.forEach(s => sizes.forEach(size => {
      const st = stats(c, s, size);
      if (st) v.push(B.barValue(st, state.range));
    }));
    return v.length ? B.mean(v) : null;
  }
  function sortCards(cards, ser, sizes) {
    if (state.sort === "number") return cards;
    // by the performance: a shorter latency is a better performance
    const sign = (state.sort === "asc" ? 1 : -1) * (state.metric === "speed" ? 1 : -1);
    const key = new Map(cards.map(c => [c.no, sortKey(c, ser, sizes)]));
    return [...cards].sort((a, b) => {
      const ka = key.get(a.no), kb = key.get(b.no);
      if (ka === null || kb === null) return (ka === null) - (kb === null) || a.no - b.no;
      return sign * (ka - kb) || a.no - b.no;
    });
  }

  function update() {
    saveHash();
    const ser = B.series(state.boards, state.ifs);
    const sizes = D.sizes.filter(s => state.sizes.has(s));
    const cards = sortCards(D.cards.filter(c => state.cards.has(c.no)), ser, sizes);
    B.renderLegend(document.getElementById("legend"), ser);
    renderChart(ser, cards, sizes);
    renderTable(ser, cards, sizes);
  }

  // digest view for the screenshots in the README: only the title, the legend and the chart
  if (new URLSearchParams(location.hash.slice(1)).get("digest") === "true") document.body.classList.add("digest");
  loadHash();
  buildControls();
  update();
  window.benchPageView();
  let timer = 0;
  window.addEventListener("resize", () => { clearTimeout(timer); timer = setTimeout(update, 100); });
})();
