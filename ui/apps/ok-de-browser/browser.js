(function () {
  "use strict";

  var HOME = "start.html";
  var frame = document.getElementById("browser-frame");
  var addr = document.getElementById("addr");
  var statusEl = document.getElementById("status-text");
  var historyStack = [{ url: HOME, title: "起始页" }];
  var historyIndex = 0;
  var loadTimer = 0;

  function setStatus(s) { statusEl.textContent = s; }

  function updateNavButtons() {
    document.getElementById("btn-back").disabled = historyIndex <= 0;
    document.getElementById("btn-forward").disabled = historyIndex >= historyStack.length - 1;
  }

  function isHttpUrl(u) {
    return /^https?:\/\//i.test(u || "");
  }

  function normalizeInput(raw) {
    var s = String(raw || "").trim();
    if (!s) return null;
    if (s === HOME) return { url: HOME };
    if (/^[a-z][a-z0-9+.\-]*:/i.test(s)) {
      if (isHttpUrl(s) && !/\s/.test(s)) return { url: s };
      return { error: "仅支持 http:// 或 https:// 网址，已拦截：" + s.split(":")[0] + ":" };
    }
    /* looks like a host */
    if (/^[^\s\/?#]+(\.[^\s\/?#]+)+(:\d+)?(\/.*)?$/.test(s)) {
      return { url: "https://" + s };
    }
    /* search */
    return { url: "https://duckduckgo.com/?q=" + encodeURIComponent(s), search: true };
  }

  function loadUrl(url, pushHistory) {
    if (loadTimer) { clearTimeout(loadTimer); loadTimer = 0; }
    addr.value = url === HOME ? "" : url;
    if (pushHistory) {
      historyStack = historyStack.slice(0, historyIndex + 1);
      historyStack.push({ url: url });
      historyIndex = historyStack.length - 1;
    }
    updateNavButtons();
    setStatus("正在加载…");
    frame.src = url;
    loadTimer = setTimeout(function () {
      loadTimer = 0;
      if (isHttpUrl(url)) setStatus("页面已提交加载；若网络不可达或站点拒绝嵌入，请检查网络或改用其他站点");
      else setStatus("就绪");
    }, 12000);
  }

  function navigateFromInput() {
    var raw = addr.value;
    var r = normalizeInput(raw);
    if (!r) { setStatus("请输入网址或关键词"); return; }
    if (r.error) { setStatus(r.error); return; }
    loadUrl(r.url, true);
  }

  function goHome() {
    addr.value = "";
    loadUrl(HOME, true);
  }

  function bind() {
    document.getElementById("close-win").addEventListener("click", function () {
      OKDE.call("shell.requestClose", {}).catch(function () {});
    });
    document.getElementById("btn-go").addEventListener("click", navigateFromInput);
    addr.addEventListener("keydown", function (ev) {
      if (ev.keyCode === 13) { ev.preventDefault(); navigateFromInput(); }
    });
    document.getElementById("btn-home").addEventListener("click", goHome);
    document.getElementById("btn-reload").addEventListener("click", function () {
      var cur = historyStack[historyIndex] ? historyStack[historyIndex].url : HOME;
      setStatus("正在刷新…");
      try {
        frame.contentWindow.location.reload();
      } catch (e) {
        frame.src = cur;
      }
    });
    document.getElementById("btn-back").addEventListener("click", function () {
      if (historyIndex <= 0) return;
      historyIndex--;
      var u = historyStack[historyIndex].url;
      addr.value = u === HOME ? "" : u;
      updateNavButtons();
      setStatus("正在加载…");
      frame.src = u;
    });
    document.getElementById("btn-forward").addEventListener("click", function () {
      if (historyIndex >= historyStack.length - 1) return;
      historyIndex++;
      var u = historyStack[historyIndex].url;
      addr.value = u === HOME ? "" : u;
      updateNavButtons();
      setStatus("正在加载…");
      frame.src = u;
    });
    frame.addEventListener("load", function () {
      if (loadTimer) { clearTimeout(loadTimer); loadTimer = 0; }
      var cur = historyStack[historyIndex] ? historyStack[historyIndex].url : HOME;
      if (cur === HOME) {
        setStatus("就绪");
      } else {
        try {
          var href = frame.contentWindow.location.href;
          if (href && href !== "about:blank") {
            if (isHttpUrl(href) && href !== cur) {
              historyStack[historyIndex].url = href;
              addr.value = href;
            }
            setStatus("加载完成");
          } else {
            setStatus("加载完成");
          }
        } catch (e) {
          /* cross-origin: expected for external pages */
          setStatus("加载完成（外部页面）");
        }
      }
    });
    document.addEventListener("keydown", function (ev) {
      if ((ev.ctrlKey || ev.metaKey) && ev.keyCode === 76) {
        ev.preventDefault();
        addr.focus();
        addr.select();
      } else if ((ev.ctrlKey || ev.metaKey) && ev.keyCode === 82) {
        ev.preventDefault();
        document.getElementById("btn-reload").click();
      } else if ((ev.ctrlKey || ev.metaKey) && ev.keyCode === 72) {
        ev.preventDefault();
        goHome();
      } else if (ev.keyCode === 27) {
        setStatus("就绪");
      }
    });
    updateNavButtons();
    setStatus("就绪");
  }

  function init() {
    bind();
    OKDE.call("app.info", {}).then(function (info) {
      var args = (info && info.args) || [];
      for (var i = 0; i < args.length; i++) {
        var r = normalizeInput(args[i]);
        if (r && r.url) { loadUrl(r.url, true); return; }
      }
    }).catch(function () {});
  }

  init();
})();