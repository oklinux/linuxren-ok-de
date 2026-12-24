(function () {
  "use strict";

  var appsEl = document.getElementById("apps");
  var statusEl = document.getElementById("status");
  var searchEl = document.getElementById("search");
  var allApps = [];

  function closeLauncher() {
    OKDE.call("shell.requestClose", { kind: "launcher" }).catch(function () {});
  }

  document.getElementById("close-win").addEventListener("click", closeLauncher);
  document.addEventListener("keydown", function (ev) {
    if (ev.key === "Escape") closeLauncher();
  });

  document.querySelectorAll("[data-kind]").forEach(function (btn) {
    if (!btn.classList.contains("bevel-btn")) return;
    btn.addEventListener("click", function () {
      var kind = btn.getAttribute("data-kind");
      var req = kind === "settings"
        ? OKDE.call("apps.launch", { id: "ok-de-settings" }).catch(function () {
            return OKDE.call("shell.requestOpen", { kind: "settings" });
          })
        : OKDE.call("shell.requestOpen", { kind: kind });
      req.then(function () {
        closeLauncher();
      }).catch(function (err) {
        statusEl.textContent = "打开失败: " + OKDE.errorText(err);
      });
    });
  });

  function render() {
    var q = (searchEl.value || "").trim().toLowerCase();
    var list = allApps.filter(function (a) {
      if (!q) return true;
      return (a.name || "").toLowerCase().indexOf(q) >= 0 ||
        (a.comment || "").toLowerCase().indexOf(q) >= 0 ||
        (a.id || "").toLowerCase().indexOf(q) >= 0;
    });
    appsEl.innerHTML = "";
    if (!allApps.length) {
      appsEl.innerHTML = '<div style="padding:18px;color:#666;line-height:1.7;">没有扫描到 .desktop 应用条目。<br>可以使用下方按钮打开内置文件、终端和设置窗口。</div>';
      return;
    }
    if (!list.length) {
      appsEl.innerHTML = '<div style="padding:18px;color:#666;">没有匹配的应用</div>';
      return;
    }
    list.forEach(function (app) {
      var item = document.createElement("div");
      item.className = "app-item";
      item.title = app.comment || app.name;
      var pic = document.createElement("span");
      pic.className = "app-pic";
      pic.innerHTML = OKDE.icon("launcher", 30);
      var txt = document.createElement("div");
      txt.className = "app-txt";
      var name = document.createElement("div");
      name.className = "app-name";
      name.textContent = app.name || app.id;
      var comment = document.createElement("div");
      comment.className = "app-comment";
      comment.textContent = app.comment || app.id;
      txt.appendChild(name);
      txt.appendChild(comment);
      item.appendChild(pic);
      item.appendChild(txt);
      item.addEventListener("click", function () {
        statusEl.textContent = "正在启动 " + (app.name || app.id) + "...";
        OKDE.call("apps.launch", { id: app.id }).then(function () {
          closeLauncher();
        }).catch(function (err) {
          statusEl.textContent = "启动失败: " + OKDE.errorText(err);
        });
      });
      appsEl.appendChild(item);
    });
  }

  searchEl.addEventListener("input", render);

  OKDE.ready.then(function () {
    return OKDE.call("apps.list");
  }).then(function (apps) {
    allApps = apps || [];
    statusEl.textContent = "共 " + allApps.length + " 个应用";
    render();
  }).catch(function (err) {
    statusEl.textContent = "读取应用失败: " + OKDE.errorText(err);
  });
})();