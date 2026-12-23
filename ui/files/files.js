(function () {
  "use strict";

  var rowsEl = document.getElementById("rows");
  var pathInput = document.getElementById("path-input");
  var statusEl = document.getElementById("status");
  var hiddenEl = document.getElementById("show-hidden");
  var newFolderRow = document.getElementById("new-folder-row");
  var newFolderName = document.getElementById("new-folder-name");

  var currentPath = "";
  var homePath = "";
  var entries = [];
  var selected = null;
  var history = [];

  function setStatus(text) { statusEl.textContent = text; }

  function joinPath(dir, name) {
    if (!dir) return name;
    return dir === "/" ? "/" + name : dir.replace(/\/+$/, "") + "/" + name;
  }

  function parentPath(p) {
    if (!p || p === "/") return "/";
    var s = p.replace(/\/+$/, "");
    var idx = s.lastIndexOf("/");
    if (idx <= 0) return "/";
    return s.slice(0, idx);
  }

  function selectEntry(e, tr) {
    selected = e;
    rowsEl.querySelectorAll("tr.selected").forEach(function (x) { x.classList.remove("selected"); });
    if (tr) tr.classList.add("selected");
  }

  function renderRows() {
    rowsEl.innerHTML = "";
    if (!entries.length) {
      var tr = document.createElement("tr");
      var td = document.createElement("td");
      td.colSpan = 3;
      td.className = "empty-tip";
      td.textContent = "这个文件夹是空的";
      tr.appendChild(td);
      rowsEl.appendChild(tr);
      return;
    }
    entries.forEach(function (e) {
      var tr = document.createElement("tr");
      var tdName = document.createElement("td");
      var iconName = e.kind === "directory" ? "folder" : (e.kind === "symlink" ? "symlink" : "file");
      tdName.innerHTML = '<span class="icon-cell">' + OKDE.icon(iconName) + "<span></span></span>";
      tdName.querySelector("span span").textContent = e.name;
      tr.appendChild(tdName);
      var tdSize = document.createElement("td");
      tdSize.textContent = e.kind === "directory" ? "" : OKDE.formatSize(e.size);
      tr.appendChild(tdSize);
      var tdTime = document.createElement("td");
      tdTime.textContent = OKDE.formatTime(e.mtime);
      tr.appendChild(tdTime);
      tr.addEventListener("click", function () { selectEntry(e, tr); });
      tr.addEventListener("dblclick", function () {
        if (e.kind === "directory") {
          history.push(currentPath);
          load(e.path);
        } else {
          OKDE.call("files.open", { path: e.path }).then(function () {
            setStatus("已请求打开 " + e.name);
          }).catch(function (err) {
            setStatus("打开失败: " + OKDE.errorText(err));
          });
        }
      });
      rowsEl.appendChild(tr);
    });
  }

  function load(path) {
    var params = { showHidden: !!hiddenEl.checked };
    if (path) params.path = path;
    setStatus("正在读取...");
    return OKDE.call("files.list", params).then(function (res) {
      currentPath = res.path || path || "";
      if (!homePath) homePath = currentPath;
      pathInput.value = currentPath;
      entries = res.entries || [];
      selected = null;
      renderRows();
      setStatus(currentPath + " — " + entries.length + " 项");
    }).catch(function (err) {
      setStatus("读取失败: " + OKDE.errorText(err));
    });
  }

  function openSelected() {
    if (!selected) {
      setStatus("请先选择一个项目");
      return;
    }
    if (selected.kind === "directory") {
      history.push(currentPath);
      load(selected.path);
    } else {
      OKDE.call("files.open", { path: selected.path }).then(function () {
        setStatus("已请求打开 " + selected.name);
      }).catch(function (err) {
        setStatus("打开失败: " + OKDE.errorText(err));
      });
    }
  }

  document.getElementById("close-win").addEventListener("click", function () {
    OKDE.call("shell.requestClose", { kind: "files" }).catch(function () {});
  });

  document.getElementById("back").addEventListener("click", function () {
    if (!history.length) return;
    var p = history.pop();
    load(p);
  });
  document.getElementById("up").addEventListener("click", function () {
    if (currentPath) load(parentPath(currentPath));
  });
  document.getElementById("home").addEventListener("click", function () {
    if (homePath) load(homePath);
  });
  document.getElementById("refresh").addEventListener("click", function () { load(currentPath); });
  document.getElementById("go").addEventListener("click", function () {
    var p = pathInput.value.trim();
    if (p) load(p);
  });
  pathInput.addEventListener("keydown", function (ev) {
    if (ev.key === "Enter") {
      var p = pathInput.value.trim();
      if (p) load(p);
    }
  });
  hiddenEl.addEventListener("change", function () { load(currentPath); });
  document.getElementById("open-btn").addEventListener("click", openSelected);

  document.getElementById("trash-btn").addEventListener("click", function () {
    if (!selected) { setStatus("请先选择要移到回收站的项目"); return; }
    var target = selected;
    OKDE.call("files.trash", { path: target.path }).then(function (res) {
      setStatus("已移到回收站: " + (res.trashedPath || target.name));
      selected = null;
      load(currentPath);
    }).catch(function (err) {
      setStatus("移到回收站失败: " + OKDE.errorText(err));
    });
  });

  document.getElementById("new-folder").addEventListener("click", function () {
    newFolderRow.style.display = "flex";
    newFolderName.value = "";
    newFolderName.focus();
  });
  document.getElementById("new-folder-cancel").addEventListener("click", function () {
    newFolderRow.style.display = "none";
  });
  function createFolder() {
    var name = newFolderName.value.trim();
    if (!name) { setStatus("请输入文件夹名称"); return; }
    if (name.indexOf("/") >= 0) { setStatus("名称不能包含斜杠"); return; }
    var full = joinPath(currentPath, name);
    OKDE.call("files.mkdir", { path: full }).then(function () {
      newFolderRow.style.display = "none";
      setStatus("已创建文件夹: " + name);
      load(currentPath);
    }).catch(function (err) {
      setStatus("创建失败: " + OKDE.errorText(err));
    });
  }
  document.getElementById("new-folder-ok").addEventListener("click", createFolder);
  newFolderName.addEventListener("keydown", function (ev) {
    if (ev.key === "Enter") createFolder();
    else if (ev.key === "Escape") newFolderRow.style.display = "none";
  });

  document.addEventListener("keydown", function (ev) {
    if (ev.key === "Escape") {
      OKDE.call("shell.requestClose", { kind: "files" }).catch(function () {});
    }
  });

  OKDE.ready.then(function () { return load(""); }).catch(function (err) {
    setStatus("原生桥未就绪: " + OKDE.errorText(err));
  });
})();