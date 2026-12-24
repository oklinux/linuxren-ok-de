(function () {
  "use strict";

  var iconsEl = document.getElementById("icons");
  var desktop = document.getElementById("desktop");
  var menuEl = null;
  var currentSettings = null;
  var topPanelHeight = 34;
  var topPanelPosition = "bottom";
  var iconMap = {
    files: "files",
    settings: "settings",
    terminal: "terminal",
    launcher: "launcher"
  };

  function closestClass(el, cls) {
    while (el && el !== document) {
      if (el.classList && el.classList.contains(cls)) return el;
      el = el.parentNode;
    }
    return null;
  }

  function closeMenu() {
    if (menuEl && menuEl.parentNode) menuEl.parentNode.removeChild(menuEl);
    menuEl = null;
  }

  function openShell(kind) {
    closeMenu();
    OKDE.call("shell.requestOpen", { kind: kind }).catch(function () {});
  }

  function addMenuEntry(menu, label, opts, handler) {
    var item = document.createElement("div");
    item.className = "desktop-menu-item" + (opts && opts.check ? " checked" : "");
    var mark = document.createElement("span");
    mark.className = "desktop-menu-mark";
    mark.textContent = opts && opts.check ? "✓" : "";
    item.appendChild(mark);
    var text = document.createElement("span");
    text.className = "desktop-menu-label";
    text.textContent = label;
    item.appendChild(text);
    item.addEventListener("mouseup", function (ev) {
      ev.stopPropagation();
      if (opts && opts.disabled) return;
      closeMenu();
      if (handler) handler();
    });
    menu.appendChild(item);
    return item;
  }

  function addMenuSeparator(menu) {
    var sep = document.createElement("div");
    sep.className = "desktop-menu-sep";
    menu.appendChild(sep);
  }

  function showMenu(x, y, iconEl) {
    closeMenu();
    var menu = document.createElement("div");
    menu.className = "desktop-menu";
    menu.setAttribute("role", "menu");
    menu.addEventListener("contextmenu", function (ev) { ev.preventDefault(); ev.stopPropagation(); });
    if (iconEl) {
      var kind = iconEl.getAttribute("data-kind");
      var title = iconEl.getAttribute("data-title") || "打开";
      addMenuEntry(menu, "打开「" + title + "」", null, function () { openShell(kind); });
      addMenuSeparator(menu);
    }
    addMenuEntry(menu, "打开终端", null, function () { openShell("terminal"); });
    addMenuEntry(menu, "打开文件管理器", null, function () { openShell("files"); });
    addMenuEntry(menu, "打开启动器", null, function () { openShell("launcher"); });
    addMenuEntry(menu, "截图", null, function () {
      OKDE.call("apps.launch", { id: "ok-de-screenshot" }).catch(function () {});
    });
    addMenuEntry(menu, "录屏", null, function () {
      OKDE.call("apps.launch", { id: "ok-de-screenrecord" }).catch(function () {});
    });
    addMenuEntry(menu, "直播助手", null, function () {
      OKDE.call("apps.launch", { id: "ok-de-livecast" }).catch(function () {});
    });
    addMenuEntry(menu, "网页版微信", null, function () {
      OKDE.call("apps.launch", { id: "ok-de-wechat" }).catch(function () {});
    });
    addMenuEntry(menu, "桌面设置", null, function () {
      OKDE.call("apps.launch", { id: "ok-de-settings" }).catch(function () { openShell("settings"); });
    });
    addMenuSeparator(menu);
    var showIcons = !currentSettings || !currentSettings.desktop || currentSettings.desktop.showIcons !== false;
    addMenuEntry(menu, "显示桌面图标", { check: showIcons }, function () {
      OKDE.call("settings.set", { key: "desktop.showIcons", value: !showIcons }).catch(function () {});
    });
    document.body.appendChild(menu);
    var mw = menu.offsetWidth || 170;
    var mh = menu.offsetHeight || 180;
    var minY = topPanelPosition === "top" ? topPanelHeight + 4 : 4;
    var maxY = topPanelPosition === "top" ? window.innerHeight - mh - 4 : window.innerHeight - topPanelHeight - mh - 4;
    var left = Math.max(4, Math.min(x, window.innerWidth - mw - 4));
    var top = Math.max(minY, Math.min(y, Math.max(minY, maxY)));
    menu.style.left = left + "px";
    menu.style.top = top + "px";
    menuEl = menu;
  }

  document.querySelectorAll(".desk-icon").forEach(function (el) {
    var kind = el.getAttribute("data-kind");
    var title = el.getAttribute("data-title") || kind;
    el.innerHTML = OKDE.icon(iconMap[kind] || "computer") + "<span>" + OKDE.escape(title) + "</span>";
    el.addEventListener("click", function (ev) {
      ev.stopPropagation();
      document.querySelectorAll(".desk-icon.selected").forEach(function (x) { x.classList.remove("selected"); });
      el.classList.add("selected");
    });
    el.addEventListener("dblclick", function (ev) {
      ev.stopPropagation();
      OKDE.call("shell.requestOpen", { kind: kind }).catch(function () {});
    });
  });

  desktop.addEventListener("click", function () {
    document.querySelectorAll(".desk-icon.selected").forEach(function (x) { x.classList.remove("selected"); });
  });

  var hintEl = document.getElementById("desktop-hint");
  function applySettings(s) {
    if (!s) return;
    currentSettings = s;
    var panel = s.panel || {};
    var desk = s.desktop || {};
    var panelH = (panel.height >= 20 && panel.height <= 120) ? panel.height : 34;
    var panelTop = panel.position === "top";
    topPanelHeight = panelH;
    topPanelPosition = panelTop ? "top" : "bottom";
    iconsEl.style.top = (panelTop ? panelH + 12 : 22) + "px";
    if (hintEl) hintEl.style.top = (panelTop ? panelH + 12 : 14) + "px";
    var size = desk.iconSize;
    if (typeof size === "number" && size >= 24 && size <= 128)
      document.documentElement.style.setProperty("--desk-icon-size", size + "px");
    iconsEl.style.display = desk.showIcons === false ? "none" : "flex";
    if (hintEl) {
      hintEl.textContent = (s.theme === "classic-blue" ? "经典蓝" : "红旗 4.1 经典蓝") + " · HTML/CSS/JS";
    }
    applyWallpaper(typeof s.wallpaper === "string" ? s.wallpaper : "");
  }

  function applyWallpaper(path) {
    var wave = document.querySelector(".wave");
    if (!path) {
      desktop.style.backgroundImage = "";
      desktop.style.backgroundSize = "";
      desktop.style.backgroundPosition = "";
      desktop.style.backgroundRepeat = "";
      if (wave) wave.style.display = "";
      return;
    }
    var url = path.indexOf("file://") === 0 ? path : "file://" + path.split("/").map(function (part) {
      return encodeURIComponent(part);
    }).join("/");
    desktop.style.backgroundImage = 'url("' + url.replace(/"/g, "%22") + '")';
    desktop.style.backgroundSize = "cover";
    desktop.style.backgroundPosition = "center";
    desktop.style.backgroundRepeat = "no-repeat";
    if (wave) wave.style.display = "none";
  }
  document.addEventListener("contextmenu", function (ev) {
    ev.preventDefault();
    ev.stopPropagation();
    if (menuEl && menuEl.contains(ev.target)) return;
    showMenu(ev.clientX, ev.clientY, closestClass(ev.target, "desk-icon"));
  });
  document.addEventListener("mousedown", function (ev) {
    if (menuEl && !menuEl.contains(ev.target)) closeMenu();
  });
  document.addEventListener("keydown", function (ev) {
    if (ev.key === "Escape" || ev.keyCode === 27) closeMenu();
  });
  window.addEventListener("blur", closeMenu);

  var refreshTimer = null;
  function refreshSettings() {
    if (refreshTimer) return;
    refreshTimer = setTimeout(function () {
      refreshTimer = null;
      OKDE.call("settings.get", {}).then(function (s) {
        applySettings(s);
      }).catch(function () {});
    }, 30);
  }
  OKDE.on("settings.changed", refreshSettings);
  OKDE.ready.then(refreshSettings).catch(function () {});
})();