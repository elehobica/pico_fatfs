/*------------------------------------------------------
 Copyright (c) 2026, Elehobica
 Released under the BSD-2-Clause
 refer to https://opensource.org/licenses/BSD-2-Clause
------------------------------------------------------
*/
// theme: "auto" (follow the OS / browser), "light" or "dark"; set before the first paint to avoid a flash
(function () {
  const KEY = "pico_fatfs_bench_theme";
  const mq = matchMedia("(prefers-color-scheme: dark)");
  let pref = "auto";
  try { pref = localStorage.getItem(KEY) || "auto"; } catch (e) {}
  // "theme=light" or "theme=dark" in the URL hash overrides it without saving (used for the screenshots)
  const forced = new URLSearchParams(location.hash.slice(1)).get("theme");
  if (forced === "light" || forced === "dark") pref = forced;
  function apply() {
    document.documentElement.dataset.theme = pref === "auto" ? (mq.matches ? "dark" : "light") : pref;
    document.querySelectorAll(".theme button").forEach(b => b.setAttribute("aria-pressed", String(b.value === pref)));
  }
  mq.addEventListener("change", apply);
  window.setTheme = function (p) {
    pref = p;
    try { localStorage.setItem(KEY, p); } catch (e) {}
    apply();
  };
  apply();
  document.addEventListener("DOMContentLoaded", apply);
})();
