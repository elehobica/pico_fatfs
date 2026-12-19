/*------------------------------------------------------
 Copyright (c) 2026, Elehobica
 Released under the BSD-2-Clause
 refer to https://opensource.org/licenses/BSD-2-Clause
------------------------------------------------------
*/
// Google Analytics 4 of the benchmark pages. Not loaded for a local copy (file://, localhost).
// The pages call window.benchPageView() after rendering, so that the page view carries the title of the card.
(function () {
  const ID = "G-JQY4JT0TGL";
  const local = location.protocol === "file:" || ["localhost", "127.0.0.1"].includes(location.hostname);
  window.benchPageView = function () {};
  if (local) return;
  const s = document.createElement("script");
  s.async = true;
  s.src = "https://www.googletagmanager.com/gtag/js?id=" + ID;
  document.head.appendChild(s);
  window.dataLayer = window.dataLayer || [];
  window.gtag = function () { window.dataLayer.push(arguments); };
  window.gtag("js", new Date());
  window.gtag("config", ID, { send_page_view: false });
  window.benchPageView = function () {
    window.gtag("event", "page_view", {
      page_title: document.title,
      page_location: location.origin + location.pathname + location.hash,
    });
  };
})();
