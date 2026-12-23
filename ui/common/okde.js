(function () {
  "use strict";
  if (window.OKDE) return;

  /* Compatibility shims for older WebKit (QtWebKit 5.212). */
  if (window.NodeList && !NodeList.prototype.forEach)
    NodeList.prototype.forEach = Array.prototype.forEach;
  if (window.HTMLCollection && !HTMLCollection.prototype.forEach)
    HTMLCollection.prototype.forEach = Array.prototype.forEach;
  if (window.Element && !Element.prototype.closest) {
    Element.prototype.closest = function (sel) {
      var el = this;
      while (el && el.nodeType === 1) {
        if (el.matches ? el.matches(sel) : (el.msMatchesSelector && el.msMatchesSelector(sel))) return el;
        el = el.parentElement || el.parentNode;
      }
      return null;
    };
  }

  var readyFns = [];
  var pendingEvents = [];

  var readyPromise = new Promise(function (resolve, reject) {
    function done() {
      if (window.okde && window.okde.ready) {
        readyFns.forEach(function (fn) { try { fn(); } catch (e) { console.error(e); } });
        resolve(window.okde);
      }
    }
    if (window.okde && window.okde.ready) {
      done();
      return;
    }
    window.addEventListener("okde-ready", done, { once: true });
    setTimeout(function () {
      if (window.okde && window.okde.ready) return;
      reject({ code: "BRIDGE_TIMEOUT", message: "无法连接 ok-de 原生桥（QWebChannel 未就绪）" });
    }, 15000);
  });

  function attachPending() {
    pendingEvents.forEach(function (p) {
      window.okde.on(p.event, p.cb);
    });
    pendingEvents = [];
  }
  readyPromise.then(attachPending).catch(function () {});

  function escapeHtml(s) {
    return String(s == null ? "" : s)
      .replace(/&/g, "&amp;")
      .replace(/</g, "&lt;")
      .replace(/>/g, "&gt;")
      .replace(/"/g, "&quot;")
      .replace(/'/g, "&#39;");
  }

  function formatSize(n) {
    n = Number(n) || 0;
    if (n < 1024) return n + " B";
    if (n < 1024 * 1024) return (n / 1024).toFixed(1) + " KB";
    if (n < 1024 * 1024 * 1024) return (n / 1024 / 1024).toFixed(1) + " MB";
    return (n / 1024 / 1024 / 1024).toFixed(2) + " GB";
  }

  function formatTime(sec) {
    var d = new Date((Number(sec) || 0) * 1000);
    if (isNaN(d.getTime())) return "";
    function p(n) { return n < 10 ? "0" + n : "" + n; }
    return d.getFullYear() + "-" + p(d.getMonth() + 1) + "-" + p(d.getDate()) + " " +
      p(d.getHours()) + ":" + p(d.getMinutes());
  }

  function errorText(err) {
    if (!err) return "未知错误";
    if (typeof err === "string") return err;
    return (err.code ? err.code + ": " : "") + (err.message || JSON.stringify(err));
  }

  var icons = {
    folder: '<svg viewBox="0 0 16 16" width="16" height="16"><path fill="#e0b84b" stroke="#8c6a17" d="M1 4h5l1.3 1.6H15v8.4H1z"/><path fill="#f3d77a" d="M2 6h12v6.5H2z"/></svg>',
    file: '<svg viewBox="0 0 16 16" width="16" height="16"><path fill="#f7f7f2" stroke="#777" d="M3 1.5h7l3 3v10H3z"/><path fill="#d8d8d0" d="M10 1.5v3h3"/></svg>',
    symlink: '<svg viewBox="0 0 16 16" width="16" height="16"><path fill="#cfe3f7" stroke="#456" d="M3 4h6v2H5v6h6V8h2v6H3z"/><path fill="#456" d="M10 1l4 3-4 3z"/></svg>',
    computer: '<svg viewBox="0 0 48 48" width="48" height="48"><rect x="5" y="8" width="38" height="25" rx="2" fill="#d9e2ea" stroke="#405060" stroke-width="2"/><rect x="8" y="11" width="32" height="19" fill="#2c6fb3"/><path d="M15 38h18l3 5H12z" fill="#aab4be" stroke="#405060" stroke-width="2"/></svg>',
    terminal: '<svg viewBox="0 0 48 48" width="48" height="48"><rect x="4" y="7" width="40" height="32" rx="2" fill="#20242a" stroke="#555" stroke-width="2"/><path d="M10 15l7 7-7 7M21 29h12" fill="none" stroke="#d8e6c8" stroke-width="3" stroke-linecap="round"/></svg>',
    settings: '<svg viewBox="0 0 48 48" width="48" height="48"><circle cx="24" cy="24" r="17" fill="#c8d3de" stroke="#405060" stroke-width="2"/><circle cx="24" cy="24" r="8" fill="#6f8ca8" stroke="#405060" stroke-width="2"/><path d="M24 4v8M24 36v8M4 24h8M36 24h8M10 10l6 6M32 32l6 6M38 10l-6 6M16 32l-6 6" stroke="#405060" stroke-width="3"/></svg>',
    files: '<svg viewBox="0 0 48 48" width="48" height="48"><path d="M4 11h17l4 5h19v25H4z" fill="#e5be58" stroke="#866314" stroke-width="2"/><path d="M6 18h36v20H6z" fill="#f5db8d"/></svg>',
    launcher: '<svg viewBox="0 0 48 48" width="48" height="48"><path d="M6 6h16v16H6zM26 6h16v16H26zM6 26h16v16H6zM26 26h16v16H26z" fill="#dce8f5" stroke="#3d6c9c" stroke-width="2"/></svg>',
    trash: '<svg viewBox="0 0 48 48" width="48" height="48"><path d="M12 14h24l-2 28H14z" fill="#cfd6dc" stroke="#4c565f" stroke-width="2"/><path d="M9 10h30v5H9zM19 6h10v4H19z" fill="#aeb8c2" stroke="#4c565f" stroke-width="2"/><path d="M19 20v17M24 20v17M29 20v17" stroke="#68727c" stroke-width="2"/></svg>',
    power: '<svg viewBox="0 0 24 24" width="20" height="20"><path d="M12 3v9" stroke="#b03a2e" stroke-width="3" stroke-linecap="round"/><path d="M6.5 6.5a8 8 0 1 0 11 0" fill="none" stroke="#b03a2e" stroke-width="2.5" stroke-linecap="round"/></svg>'
  };

  var OKDE_OBJ = {
    ready: readyPromise,
    call: function (method, params) {
      return readyPromise.then(function () {
        if (!window.okde || !window.okde.call) throw { code: "BRIDGE_UNAVAILABLE", message: "原生桥不可用" };
        return window.okde.call(method, params || {});
      });
    },
    on: function (event, cb) {
      if (window.okde && window.okde.ready) {
        return window.okde.on(event, cb);
      }
      pendingEvents.push({ event: event, cb: cb });
      return function () {};
    },
    escape: escapeHtml,
    formatSize: formatSize,
    formatTime: formatTime,
    errorText: errorText,
    icon: function (name, size) {
      var html = icons[name] || icons.file;
      if (size) {
        return html.replace(/width="\d+" height="\d+"/, 'width="' + size + '" height="' + size + '"');
      }
      return html;
    }
  };
  window.OKDE = OKDE_OBJ;

  function applyAppearance(settings) {
    var theme = settings && settings.theme === "classic-blue" ? "classic-blue" : "redflag-classic";
    document.documentElement.setAttribute("data-theme", theme);
  }
  function refreshAppearance() {
    OKDE_OBJ.call("settings.get", {}).then(applyAppearance).catch(function () {});
  }
  OKDE_OBJ.on("settings.changed", refreshAppearance);
  readyPromise.then(refreshAppearance).catch(function () {});

  function initWindowEnhancements() {
    document.querySelectorAll(".window").forEach(function (win) {
      if (win.dataset.okdeEnhanced) return;
      win.dataset.okdeEnhanced = "1";
      var title = win.querySelector(".titlebar");
      var btns = win.querySelector(".win-btns");
      var toggleMax = function () {
        OKDE_OBJ.call("shell.toggleMaximize", {}).catch(function () {});
      };
      if (btns && !btns.querySelector(".win-btn.max")) {
        var maxBtn = document.createElement("button");
        maxBtn.className = "win-btn max";
        maxBtn.title = "最大化 / 还原";
        maxBtn.textContent = "□";
        var closeBtn = btns.querySelector(".win-btn.close");
        btns.insertBefore(maxBtn, closeBtn || null);
        maxBtn.addEventListener("click", function (ev) {
          ev.stopPropagation();
          toggleMax();
        });
      }
      var grip = document.createElement("div");
      grip.className = "resize-grip";
      grip.title = "拖动调整窗口大小";
      win.appendChild(grip);

      var hasPointer = typeof window.PointerEvent !== "undefined";
      var evDown = hasPointer ? "pointerdown" : "mousedown";
      var evMove = hasPointer ? "pointermove" : "mousemove";
      var evUp = hasPointer ? "pointerup" : "mouseup";
      var evCancel = hasPointer ? "pointercancel" : "mouseup";

      var endEvents = hasPointer ? ["pointerup", "pointercancel"] : ["mouseup"];
      var addDocEnd = function (fn) {
        endEvents.forEach(function (name) { document.addEventListener(name, fn); });
      };
      var removeDocEnd = function (fn) {
        endEvents.forEach(function (name) { document.removeEventListener(name, fn); });
      };

      if (title) {
        title.addEventListener("dblclick", function (ev) {
          if (ev.target.closest && ev.target.closest(".win-btn")) return;
          toggleMax();
        });
        var dragging = false, lastX = 0, lastY = 0, accX = 0, accY = 0, raf = 0;
        var flushMove = function () {
          raf = 0;
          if (!accX && !accY) return;
          var dx = accX, dy = accY;
          accX = 0; accY = 0;
          OKDE_OBJ.call("shell.moveSurface", { dx: dx, dy: dy }).catch(function () {});
        };
        var onTitleMove = function (ev) {
          if (!dragging) return;
          var dx = ev.screenX - lastX, dy = ev.screenY - lastY;
          lastX = ev.screenX; lastY = ev.screenY;
          if (dx || dy) {
            accX += dx; accY += dy;
            if (!raf) raf = requestAnimationFrame(flushMove);
          }
        };
        var endDrag = function (ev) {
          if (!dragging) return;
          dragging = false;
          document.removeEventListener(evMove, onTitleMove);
          removeDocEnd(endDrag);
          if (hasPointer) { try { title.releasePointerCapture(ev.pointerId); } catch (e) {} }
          if (accX || accY) flushMove();
        };
        title.addEventListener(evDown, function (ev) {
          if (ev.button !== 0 || (ev.target.closest && ev.target.closest(".win-btn"))) return;
          dragging = true;
          lastX = ev.screenX; lastY = ev.screenY;
          accX = 0; accY = 0;
          if (hasPointer) { try { title.setPointerCapture(ev.pointerId); } catch (e) {} }
          document.addEventListener(evMove, onTitleMove);
          addDocEnd(endDrag);
          ev.preventDefault();
        });
      }

      var resizing = false, rLastX = 0, rLastY = 0, rAccX = 0, rAccY = 0, rRaf = 0;
      var flushResize = function () {
        rRaf = 0;
        if (!rAccX && !rAccY) return;
        var dx = rAccX, dy = rAccY;
        rAccX = 0; rAccY = 0;
        OKDE_OBJ.call("shell.resizeSurface", { dw: dx, dh: dy }).catch(function () {});
      };
      var onGripMove = function (ev) {
        if (!resizing) return;
        var dx = ev.screenX - rLastX, dy = ev.screenY - rLastY;
        rLastX = ev.screenX; rLastY = ev.screenY;
        if (dx || dy) {
          rAccX += dx; rAccY += dy;
          if (!rRaf) rRaf = requestAnimationFrame(flushResize);
        }
      };
      var endResize = function (ev) {
        if (!resizing) return;
        resizing = false;
        document.removeEventListener(evMove, onGripMove);
        removeDocEnd(endResize);
        if (hasPointer) { try { grip.releasePointerCapture(ev.pointerId); } catch (e) {} }
        if (rAccX || rAccY) flushResize();
      };
      grip.addEventListener(evDown, function (ev) {
        if (ev.button !== 0) return;
        resizing = true;
        rLastX = ev.screenX; rLastY = ev.screenY;
        rAccX = 0; rAccY = 0;
        if (hasPointer) { try { grip.setPointerCapture(ev.pointerId); } catch (e) {} }
        document.addEventListener(evMove, onGripMove);
        addDocEnd(endResize);
        ev.preventDefault();
        ev.stopPropagation();
      });
    });
  }

  if (document.readyState === "loading")
    document.addEventListener("DOMContentLoaded", initWindowEnhancements);
  else
    initWindowEnhancements();
})();