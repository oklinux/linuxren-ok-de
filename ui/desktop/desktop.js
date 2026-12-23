(function () {
  "use strict";

  var iconsEl = document.getElementById("icons");
  var desktop = document.getElementById("desktop");
  var iconMap = {
    files: "files",
    settings: "settings",
    terminal: "terminal",
    launcher: "launcher"
  };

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
    var panel = s.panel || {};
    var desk = s.desktop || {};
    var panelH = (panel.height >= 20 && panel.height <= 120) ? panel.height : 34;
    var panelTop = panel.position === "top";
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