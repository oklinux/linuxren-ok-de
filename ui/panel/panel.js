(function () {
  "use strict";

  var bar = document.getElementById("bar");
  var tasksEl = document.getElementById("tasks");
  var wsEl = document.getElementById("workspaces");
  var errEl = document.getElementById("panel-error");
  var startBtn = document.getElementById("start");
  var clockTime = document.getElementById("clock-time");
  var clockDate = document.getElementById("clock-date");

  var busy = false;
  var lastTasks = [];
  var lastWorkspaces = [];
  var settings = {};
  var clockFormat = "24h";
  var dateFormat = "YYYY-MM-DD";
  var showClock = true;
  var showTasks = true;

  function showError(msg) {
    if (!msg) {
      errEl.style.display = "none";
      errEl.textContent = "";
      return;
    }
    errEl.textContent = msg;
    errEl.style.display = "block";
  }

  document.querySelectorAll(".quick[data-kind]").forEach(function (btn) {
    var kind = btn.getAttribute("data-kind");
    var iconMap = { files: "files", terminal: "terminal", settings: "settings" };
    btn.innerHTML = OKDE.icon(iconMap[kind] || "files", 20);
    btn.title = kind === "settings" ? "设置中心" : (kind === "files" ? "文件管理器" : "终端");
    btn.addEventListener("click", function () {
      if (kind === "settings") {
        OKDE.call("apps.launch", { id: "ok-de-settings" }).catch(function () {
          return OKDE.call("shell.requestOpen", { kind: "settings" });
        }).catch(function (err) {
          showError("打开失败: " + OKDE.errorText(err));
        });
        return;
      }
      OKDE.call("shell.requestOpen", { kind: kind }).catch(function (err) {
        showError("打开失败: " + OKDE.errorText(err));
      });
    });
  });

  function applySettings(s) {
    settings = s || {};
    var panel = settings.panel || {};
    var clock = settings.clock || {};
    var date = settings.date || {};
    clockFormat = clock.format === "12h" ? "12h" : "24h";
    dateFormat = date.format || "YYYY-MM-DD";
    showClock = panel.showClock !== false;
    showTasks = panel.showTasks !== false;
    var clockEl = clockTime.parentNode;
    if (clockEl) clockEl.style.display = showClock ? "" : "none";
    tasksEl.style.display = showTasks ? "flex" : "none";
    updateClock();
  }

  function refreshSettings() {
    OKDE.call("settings.get").then(applySettings).catch(function () {});
  }

  startBtn.addEventListener("click", function () {
    OKDE.call("shell.requestOpen", { kind: "launcher" }).catch(function (err) {
      showError("启动器失败: " + OKDE.errorText(err));
    });
  });

  document.getElementById("show-desktop").addEventListener("click", function () {
    OKDE.call("windows.list").then(function (wins) {
      (wins || []).forEach(function (w) {
        if (!w.skipTaskbar && w.title !== "ok-de Panel" && w.title !== "ok-de Desktop" && !w.minimized) {
          OKDE.call("windows.minimize", { id: w.id }).catch(function () {});
        }
      });
    }).catch(function () {});
  });

  function updateClock() {
    var now = new Date();
    function p(n) { return n < 10 ? "0" + n : "" + n; }
    var weeks = ["日", "一", "二", "三", "四", "五", "六"];
    var h = now.getHours();
    if (clockFormat === "12h") {
      var ap = h >= 12 ? "下午" : "上午";
      h = h % 12; if (h === 0) h = 12;
      clockTime.textContent = ap + " " + h + ":" + p(now.getMinutes());
    } else {
      clockTime.textContent = p(h) + ":" + p(now.getMinutes());
    }
    var y = now.getFullYear(), mo = p(now.getMonth() + 1), da = p(now.getDate());
    var ds;
    if (dateFormat === "YYYY/MM/DD") ds = y + "/" + mo + "/" + da;
    else if (dateFormat === "MM-DD") ds = mo + "-" + da;
    else ds = y + "-" + mo + "-" + da;
    clockDate.textContent = ds + " 周" + weeks[now.getDay()];
  }
  updateClock();
  setInterval(updateClock, 1000);

  function taskbarWindows(wins) {
    var out = [];
    (wins || []).forEach(function (w) {
      if (w.skipTaskbar) return;
      if (w.type === "desktop" || w.type === "dock") return;
      if (w.title === "ok-de Panel" || w.title === "ok-de Desktop" || w.title === "ok-de Launcher") return;
      out.push(w);
    });
    return out;
  }

  function renderTasks(wins) {
    lastTasks = taskbarWindows(wins);
    tasksEl.innerHTML = "";
    tasksEl.style.display = showTasks ? "flex" : "none";
    lastTasks.forEach(function (w) {
      var btn = document.createElement("div");
      btn.className = "task" + (w.focused ? " active" : "");
      btn.title = w.title || "(无标题)";
      var ico = document.createElement("span");
      ico.className = "icon-cell";
      ico.innerHTML = OKDE.icon("computer", 14);
      ico.style.width = "16px";
      ico.style.height = "16px";
      ico.style.flex = "0 0 16px";
      btn.appendChild(ico);
      var ttl = document.createElement("span");
      ttl.className = "ttl";
      ttl.textContent = w.title || "(无标题)";
      btn.appendChild(ttl);
      var x = document.createElement("span");
      x.className = "x";
      x.textContent = "×";
      x.title = "关闭";
      x.addEventListener("click", function (ev) {
        ev.stopPropagation();
        OKDE.call("windows.close", { id: w.id }).catch(function () {});
      });
      btn.appendChild(x);
      btn.addEventListener("click", function () {
        if (w.minimized) {
          OKDE.call("windows.restore", { id: w.id }).catch(function () {});
        } else if (w.focused) {
          OKDE.call("windows.minimize", { id: w.id }).catch(function () {});
        } else {
          OKDE.call("windows.activate", { id: w.id }).catch(function () {});
        }
      });
      tasksEl.appendChild(btn);
    });
  }

  function renderWorkspaces(list) {
    lastWorkspaces = list || [];
    var html = "";
    lastWorkspaces.forEach(function (ws) {
      html += '<button class="ws' + (ws.active ? " active" : "") + '" data-ws="' +
        Number(ws.id) + '" title="' + OKDE.escape(ws.name || ("工作区 " + (Number(ws.id) + 1))) + '">' +
        (Number(ws.id) + 1) + "</button>";
    });
    wsEl.innerHTML = html;
    wsEl.querySelectorAll("button.ws").forEach(function (btn) {
      btn.addEventListener("click", function () {
        var id = Number(btn.getAttribute("data-ws"));
        OKDE.call("workspaces.activate", { id: id }).catch(function (err) {
          showError("切换工作区失败: " + OKDE.errorText(err));
        });
      });
    });
  }

  function refresh() {
    if (busy) return;
    busy = true;
    Promise.all([
      OKDE.call("windows.list").catch(function () { return null; }),
      OKDE.call("workspaces.list").catch(function () { return null; })
    ]).then(function (res) {
      busy = false;
      if (res[0]) renderTasks(res[0]);
      if (res[1]) renderWorkspaces(res[1]);
      var apiErr = res[0] === null && res[1] === null;
      if (apiErr) showError("后端接口暂不可用");
      else showError("");
    }).catch(function () {
      busy = false;
    });
  }

  OKDE.ready.then(function () {
    refreshSettings();
    refresh();
    setInterval(refresh, 1000);
    OKDE.on("shell.open", function () { refresh(); });
    OKDE.on("shell.close", function () { refresh(); });
    OKDE.on("settings.changed", refreshSettings);
  }).catch(function (err) {
    showError("原生桥未就绪: " + OKDE.errorText(err));
  });
})();