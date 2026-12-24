(function () {
  "use strict";

  var contentEl = document.getElementById("content");
  var statusEl = document.getElementById("status");
  var saveBtn = document.getElementById("save");
  var section = "appearance";
  var current = {};
  var draft = {};
  var apps = [];
  var monitors = [];
  var sysinfo = {};
  var dirty = false;
  var clockTimer = null;

  var DEFAULT_APPS = [
    ["defaults.editor", "文本编辑器"],
    ["defaults.browser", "浏览器"],
    ["defaults.calendar", "日历"],
    ["defaults.video", "视频播放器"],
    ["defaults.music", "音乐播放器"],
    ["defaults.mail", "邮件"]
  ];

  function getPath(obj, path) {
    var parts = String(path || "").split(".");
    var cur = obj;
    for (var i = 0; i < parts.length; i++) {
      if (cur == null || typeof cur !== "object") return undefined;
      cur = cur[parts[i]];
    }
    return cur;
  }

  function setPath(obj, path, value) {
    var parts = String(path || "").split(".");
    var cur = obj;
    for (var i = 0; i < parts.length - 1; i++) {
      if (!cur[parts[i]] || typeof cur[parts[i]] !== "object") cur[parts[i]] = {};
      cur = cur[parts[i]];
    }
    cur[parts[parts.length - 1]] = value;
  }

  function clone(obj) {
    return JSON.parse(JSON.stringify(obj || {}));
  }

  function setStatus(text, isError) {
    statusEl.textContent = text || "";
    statusEl.className = isError ? "app-error" : "app-hint";
  }

  function markDirty() {
    dirty = true;
    setStatus("有未保存的修改");
  }

  function el(tag, cls, text) {
    var n = document.createElement(tag);
    if (cls) n.className = cls;
    if (text != null) n.textContent = text;
    return n;
  }

  function row(labelText, control, hintText) {
    var r = el("div", "app-row");
    var l = el("label", "", labelText);
    r.appendChild(l);
    r.appendChild(control);
    var wrap = el("div", "");
    wrap.appendChild(r);
    if (hintText) wrap.appendChild(el("div", "app-hint", hintText));
    wrap.style.marginBottom = "10px";
    return wrap;
  }

  function inputFor(key, type, opts) {
    var val = getPath(draft, key);
    var input;
    if (opts && opts.options) {
      input = el("select", "app-select");
      opts.options.forEach(function (o) {
        var opt = el("option", "", o[1]);
        opt.value = o[0];
        input.appendChild(opt);
      });
      input.value = val == null ? (opts.fallback || opts.options[0][0]) : String(val);
      input.addEventListener("change", function () {
        setPath(draft, key, input.value);
        if (opts.after) opts.after(input.value);
        markDirty();
      });
      return input;
    }
    if (type === "bool") {
      input = el("input", "");
      input.type = "checkbox";
      input.checked = val !== false;
      input.addEventListener("change", function () {
        setPath(draft, key, !!input.checked);
        markDirty();
      });
      return input;
    }
    if (type === "int") {
      var wrap = el("div", "app-row");
      wrap.style.margin = "0";
      input = el("input", "");
      input.type = "range";
      input.min = String(opts.min);
      input.max = String(opts.max);
      input.step = String(opts.step || 1);
      input.value = String(Number(val != null ? val : opts.fallback) || 0);
      var shown = el("span", "", input.value);
      input.addEventListener("input", function () {
        shown.textContent = input.value;
        setPath(draft, key, Number(input.value));
        if (opts.after) opts.after(Number(input.value));
        markDirty();
      });
      wrap.appendChild(input);
      wrap.appendChild(shown);
      return wrap;
    }
    input = el("input", "app-input");
    input.type = "text";
    input.value = val == null ? "" : String(val);
    input.style.width = "100%";
    input.addEventListener("input", function () {
      setPath(draft, key, input.value);
      if (opts && opts.after) opts.after(input.value);
      markDirty();
    });
    return input;
  }

  function stopClock() {
    if (clockTimer) { clearInterval(clockTimer); clockTimer = null; }
  }

  function formatClockDate(d) {
    var fmt = String(getPath(draft, "date.format") || "YYYY-MM-DD");
    function p(n) { return n < 10 ? "0" + n : "" + n; }
    var y = d.getFullYear(), mo = p(d.getMonth() + 1), da = p(d.getDate());
    if (fmt === "YYYY/MM/DD") return y + "/" + mo + "/" + da;
    if (fmt === "MM-DD") return mo + "-" + da;
    return y + "-" + mo + "-" + da;
  }

  function formatClockTime(d) {
    var fmt = String(getPath(draft, "clock.format") || "24h");
    function p(n) { return n < 10 ? "0" + n : "" + n; }
    if (fmt === "12h") {
      var h = d.getHours();
      var ap = h >= 12 ? "下午" : "上午";
      h = h % 12; if (h === 0) h = 12;
      return ap + " " + p(h) + ":" + p(d.getMinutes()) + ":" + p(d.getSeconds());
    }
    return p(d.getHours()) + ":" + p(d.getMinutes()) + ":" + p(d.getSeconds());
  }

  function updateWallpaperPreview() {
    var path = String(getPath(draft, "wallpaper") || "");
    var pre = document.getElementById("wallpaper-preview");
    if (!pre) return;
    if (!path) {
      pre.style.backgroundImage = "";
      return;
    }
    var url = path.indexOf("file://") === 0 ? path : "file://" + path.split("/").map(function (part) {
      return encodeURIComponent(part);
    }).join("/");
    pre.style.backgroundImage = 'url("' + url.replace(/"/g, "%22") + '")';
  }

  function renderAppearance() {
    contentEl.appendChild(el("h2", "app-title", "外观"));
    var theme = inputFor("theme", "string", {
      options: [["redflag-classic", "红旗 4.1 经典蓝"], ["classic-blue", "经典蓝（简）"]]
    });
    contentEl.appendChild(row("界面主题", theme, "主题会立即应用到桌面、任务栏和所有 ok-de 应用。"));
    var wp = inputFor("wallpaper", "string", { after: updateWallpaperPreview });
    var wrap = row("桌面壁纸", wp, "输入已有图片的绝对路径；留空恢复默认蓝色壁纸。");
    var reset = el("button", "app-btn", "恢复默认壁纸");
    reset.addEventListener("click", function () {
      setPath(draft, "wallpaper", "");
      var inp = wrap.querySelector("input");
      if (inp) inp.value = "";
      updateWallpaperPreview();
      markDirty();
    });
    wrap.appendChild(reset);
    var pre = el("div", "app-card"); pre.id = "wallpaper-preview";
    wrap.appendChild(pre);
    contentEl.appendChild(wrap);
    updateWallpaperPreview();
  }

  function renderDisplay() {
    contentEl.appendChild(el("h2", "app-title", "显示"));
    contentEl.appendChild(el("div", "app-hint", "显示器列表来自 ok-de-wmhelper 的 XRandR 查询；当前版本提供只读状态，分辨率和旋转请通过 X11 显示工具调整。"));
    if (!monitors.length) {
      contentEl.appendChild(el("div", "app-empty", "未读取到显示器信息"));
    }
    monitors.forEach(function (m, i) {
      var card = el("div", "monitor-card");
      var title = (m.name || m.output || ("显示器 " + (i + 1))) + (m.primary ? "（主显示器）" : "");
      card.appendChild(el("div", "", title)).style.fontWeight = "bold";
      var info = el("div", "app-hint");
      info.textContent = (m.width || 0) + " × " + (m.height || 0) +
        "  @ (" + (m.x || 0) + ", " + (m.y || 0) + ")" +
        (m.refresh ? "  " + m.refresh + " Hz" : "") +
        (m.currentMode ? "  模式 " + m.currentMode : "");
      card.appendChild(info);
      contentEl.appendChild(card);
    });
    var refresh = el("button", "app-btn", "重新查询显示器");
    refresh.addEventListener("click", function () {
      OKDE.call("monitors.list").then(function (list) {
        monitors = list || [];
        render();
      }).catch(function (err) { setStatus("显示器查询失败: " + OKDE.errorText(err), true); });
    });
    contentEl.appendChild(refresh);
  }

  function renderPanel() {
    contentEl.appendChild(el("h2", "app-title", "桌面与任务栏"));
    contentEl.appendChild(row("任务栏高度", inputFor("panel.height", "int", { min: 24, max: 64, step: 1, fallback: 34 }), "像素，范围 24–64；保存后任务栏会立即调整。"));
    contentEl.appendChild(row("任务栏位置", inputFor("panel.position", "string", {
      options: [["bottom", "底部"], ["top", "顶部"]]
    }), "任务栏贴靠屏幕顶部或底部。"));
    contentEl.appendChild(row("显示任务栏时钟", inputFor("panel.showClock", "bool", {}), "关闭后隐藏任务栏右侧的日期和时间。"));
    contentEl.appendChild(row("显示任务栏窗口按钮", inputFor("panel.showTasks", "bool", {}), "关闭后任务栏只保留快捷启动和时钟。"));
    contentEl.appendChild(row("桌面图标尺寸", inputFor("desktop.iconSize", "int", { min: 32, max: 96, step: 4, fallback: 56 }), "像素，范围 32–96。"));
    contentEl.appendChild(row("显示桌面图标", inputFor("desktop.showIcons", "bool", {}), "关闭后桌面只显示背景壁纸。"));
  }

  function appNameById(id) {
    for (var i = 0; i < apps.length; i++) if (apps[i].id === id) return apps[i].name;
    return id;
  }

  function renderDefaults() {
    contentEl.appendChild(el("h2", "app-title", "默认应用"));
    contentEl.appendChild(el("div", "app-hint", "默认应用保存的是 .desktop 条目 ID；可选列表由 ok-de-backendd 扫描系统与用户 applications 目录得到。"));
    var currentIds = {};
    apps.forEach(function (a) { currentIds[a.id] = true; });
    DEFAULT_APPS.forEach(function (pair) {
      var key = pair[0];
      var opts = [["", "未指定"]];
      apps.forEach(function (a) { opts.push([a.id, a.name + "（" + a.id + "）"]); });
      var val = String(getPath(draft, key) || "");
      if (val && !currentIds[val]) opts.push([val, val + "（当前配置，未安装）"]);
      var sel = inputFor(key, "string", { options: opts });
      contentEl.appendChild(row(pair[1], sel, "当前值：" + (val ? appNameById(val) : "未指定")));
    });
    var missing = apps.filter(function (a) { return String(a.id).indexOf("ok-de-") === 0; });
    contentEl.appendChild(el("div", "app-hint", "已扫描到 " + apps.length + " 个应用条目，其中 ok-de 应用 " + missing.length + " 个。"));
  }

  function renderDateTime() {
    contentEl.appendChild(el("h2", "app-title", "日期与时间"));
    var preview = el("div", "clock-preview", "");
    preview.id = "clock-preview";
    contentEl.appendChild(preview);
    contentEl.appendChild(row("时间格式", inputFor("clock.format", "string", {
      options: [["24h", "24 小时制"], ["12h", "12 小时制"]]
    }), "任务栏时钟按此格式显示。"));
    contentEl.appendChild(row("日期格式", inputFor("date.format", "string", {
      options: [["YYYY-MM-DD", "年-月-日"], ["YYYY/MM/DD", "年/月/日"], ["MM-DD", "月-日"]]
    }), "任务栏日期按此格式显示。"));
    contentEl.appendChild(row("在任务栏显示时钟", inputFor("panel.showClock", "bool", {}), "同时控制日期与时间是否显示。"));
    function tick() {
      var p = document.getElementById("clock-preview");
      if (!p) return;
      var now = new Date();
      p.textContent = formatClockDate(now) + "  " + formatClockTime(now);
    }
    tick();
    stopClock();
    clockTimer = setInterval(tick, 1000);
  }

  function renderAbout() {
    stopClock();
    contentEl.appendChild(el("h2", "app-title", "关于 ok-de"));
    var card = el("div", "app-card");
    var kv = el("div", "kv");
    function add(k, v) {
      kv.appendChild(el("div", "k", k));
      kv.appendChild(el("div", "", v == null || v === "" ? "—" : String(v)));
    }
    add("桌面环境", "ok-de " + (sysinfo.version || ""));
    add("应用", "设置中心（独立 C 程序）");
    add("Web 引擎", "安装时绑定，运行期不切换");
    add("界面技术", "HTML / CSS / JS + 原生 X11 宿主");
    add("本地服务", sysinfo.socket || "—");
    add("应用目录", sysinfo.uiDir || "—");
    add("扫描到的应用", apps.length + " 个");
    card.appendChild(kv);
    contentEl.appendChild(card);
    contentEl.appendChild(el("div", "app-hint", "所有新增 ok-de 应用都是独立 C 进程，共用界面脚本与 backendd RPC，通过标准 .desktop 条目启动。"));
  }

  function render() {
    stopClock();
    contentEl.innerHTML = "";
    if (section === "appearance") renderAppearance();
    else if (section === "display") renderDisplay();
    else if (section === "panel") renderPanel();
    else if (section === "defaults") renderDefaults();
    else if (section === "datetime") renderDateTime();
    else renderAbout();
  }

  function collectUpdates() {
    var keys = [
      "theme", "wallpaper", "panel.height", "panel.position",
      "panel.showClock", "panel.showTasks", "desktop.iconSize", "desktop.showIcons",
      "clock.format", "date.format"
    ];
    DEFAULT_APPS.forEach(function (p) { keys.push(p[0]); });
    var out = [];
    keys.forEach(function (k) { out.push({ key: k, value: getPath(draft, k) }); });
    return out;
  }

  function save() {
    var updates = collectUpdates();
    saveBtn.disabled = true;
    setStatus("正在保存...");
    var chain = Promise.resolve();
    updates.forEach(function (u) {
      chain = chain.then(function () {
        return OKDE.call("settings.set", { key: u.key, value: u.value });
      });
    });
    chain.then(function () {
      dirty = false;
      saveBtn.disabled = false;
      setStatus("已保存并即时应用");
      return reload(false);
    }).catch(function (err) {
      saveBtn.disabled = false;
      setStatus("保存失败: " + OKDE.errorText(err), true);
    });
  }

  function reload(showStatus) {
    if (showStatus) setStatus("正在重新读取...");
    return Promise.all([
      OKDE.call("settings.get"),
      OKDE.call("apps.list").catch(function () { return []; }),
      OKDE.call("monitors.list").catch(function () { return []; }),
      OKDE.call("system.info").catch(function () { return {}; })
    ]).then(function (res) {
      current = res[0] || {};
      draft = clone(current);
      apps = (res[1] || []).slice().sort(function (a, b) {
        return String(a.name || "").localeCompare(String(b.name || ""));
      });
      monitors = res[2] || [];
      sysinfo = res[3] || {};
      dirty = false;
      render();
      if (showStatus) setStatus("已重新读取");
    }).catch(function (err) {
      contentEl.innerHTML = '<div class="app-empty">读取设置失败：' + OKDE.escape(OKDE.errorText(err)) + "</div>";
      setStatus("读取失败", true);
    });
  }

  document.getElementById("nav").addEventListener("click", function (ev) {
    var btn = ev.target.closest ? ev.target.closest("[data-section]") : null;
    if (!btn) return;
    section = btn.getAttribute("data-section");
    document.querySelectorAll("#nav .app-side-item").forEach(function (b) {
      b.classList.toggle("active", b === btn);
    });
    render();
  });
  document.getElementById("close-win").addEventListener("click", function () {
    OKDE.call("shell.requestClose", {}).catch(function () {});
  });
  document.addEventListener("keydown", function (ev) {
    if (ev.key === "Escape") OKDE.call("shell.requestClose", {}).catch(function () {});
    else if ((ev.ctrlKey || ev.metaKey) && ev.key && ev.key.toLowerCase() === "s") {
      ev.preventDefault();
      save();
    }
  });
  document.getElementById("reload").addEventListener("click", function () { reload(true); });
  saveBtn.addEventListener("click", save);

  OKDE.ready.then(function () { return reload(true); }).catch(function (err) {
    contentEl.innerHTML = '<div class="app-empty">原生桥未就绪：' + OKDE.escape(OKDE.errorText(err)) + "</div>";
  });
})();