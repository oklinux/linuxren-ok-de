(function () {
  "use strict";

  var textEl = document.getElementById("text");
  var gutterEl = document.getElementById("gutter");
  var statusEl = document.getElementById("status");
  var statusBar = document.getElementById("statusbar");
  var titleEl = document.getElementById("win-title");
  var findbar = document.getElementById("findbar");
  var overlay = document.getElementById("overlay");
  var dialogTitle = document.getElementById("dialog-title");
  var dialogList = document.getElementById("dialog-list");
  var dialogPath = document.getElementById("dialog-path");
  var dialogName = document.getElementById("dialog-name");
  var saveAsRow = document.getElementById("save-as-row");
  var dialogHint = document.getElementById("dialog-hint");
  var currentPath = "";
  var currentMtime = 0;
  var dirty = false;
  var homePath = "";
  var dialogDir = "";
  var dialogMode = "open";
  var entries = [];

  function setStatus(msg, isError) {
    statusEl.textContent = msg || "";
    statusEl.className = isError ? "app-error" : "app-hint";
  }

  function basename(p) {
    if (!p) return "未命名";
    var s = p.replace(/\/+$/, "");
    var i = s.lastIndexOf("/");
    return i >= 0 ? s.slice(i + 1) : s;
  }

  function dirname(p) {
    if (!p || p === "/") return "/";
    var s = p.replace(/\/+$/, "");
    var i = s.lastIndexOf("/");
    return i <= 0 ? "/" : s.slice(0, i);
  }

  function joinPath(dir, name) {
    if (!dir) return name;
    return dir === "/" ? "/" + name : dir.replace(/\/+$/, "") + "/" + name;
  }

  function updateTitle() {
    var name = currentPath ? basename(currentPath) : "未命名";
    titleEl.textContent = (dirty ? "● " : "") + name + " — 文本编辑器";
    statusBar.textContent = (currentPath || "新建文档") + (dirty ? "  [已修改]" : "");
  }

  function updateGutter() {
    var lines = textEl.value.split("\n").length;
    var out = [];
    for (var i = 1; i <= lines; i++) out.push(String(i));
    gutterEl.textContent = out.join("\n");
    gutterEl.scrollTop = textEl.scrollTop;
  }

  function updateCursor() {
    var pos = textEl.selectionStart || 0;
    var before = textEl.value.slice(0, pos);
    var lines = before.split("\n");
    var line = lines.length;
    var col = lines[lines.length - 1].length + 1;
    var bytes = 0;
    try { bytes = unescape(encodeURIComponent(textEl.value)).length; }
    catch (e) { bytes = textEl.value.length; }
    statusBar.textContent = (currentPath || "新建文档") + (dirty ? "  [已修改]" : "") +
      "  ·  第 " + line + " 行，第 " + col + " 列  ·  " + bytes + " 字节";
  }

  function onInput() {
    dirty = true;
    updateTitle();
    updateGutter();
    updateCursor();
    setStatus("");
  }

  function loadText(path) {
    setStatus("正在打开...");
    return OKDE.call("files.readText", { path: path }).then(function (res) {
      textEl.value = res.content || "";
      currentPath = res.path || path;
      currentMtime = res.mtime || 0;
      dirty = false;
      setStatus("已打开");
      updateTitle();
      updateGutter();
      updateCursor();
      textEl.scrollTop = 0;
      textEl.focus();
    }).catch(function (err) {
      setStatus("打开失败: " + OKDE.errorText(err), true);
    });
  }

  function saveTo(path) {
    if (!path) { openSaveAs(); return; }
    setStatus("正在保存...");
    return OKDE.call("files.writeText", { path: path, content: textEl.value }).then(function (res) {
      currentPath = res.path || path;
      currentMtime = res.mtime || 0;
      dirty = false;
      updateTitle();
      updateCursor();
      setStatus("已保存");
    }).catch(function (err) {
      setStatus("保存失败: " + OKDE.errorText(err), true);
    });
  }

  function confirmDiscard() {
    if (!dirty) return true;
    try { return window.confirm("当前文档尚未保存，确定放弃修改吗？"); }
    catch (e) { return true; }
  }

  function newDocument() {
    if (!confirmDiscard()) return;
    textEl.value = "";
    currentPath = "";
    currentMtime = 0;
    dirty = false;
    updateTitle();
    updateGutter();
    updateCursor();
    setStatus("");
    textEl.focus();
  }

  function renderDialogList() {
    dialogList.innerHTML = "";
    if (!entries.length) {
      dialogList.innerHTML = '<div class="app-empty">这个文件夹是空的</div>';
      return;
    }
    entries.forEach(function (e) {
      var d = document.createElement("div");
      d.className = "ditem";
      d.textContent = (e.kind === "directory" ? "[目录] " : "      ") + e.name +
        (e.kind === "directory" ? "" : "  (" + OKDE.formatSize(e.size) + ")");
      d.addEventListener("dblclick", function () {
        if (e.kind === "directory") loadDialogDir(e.path);
        else if (dialogMode === "open") {
          closeDialog();
          loadText(e.path);
        } else {
          dialogName.value = e.name;
        }
      });
      d.addEventListener("click", function () {
        if (dialogMode === "saveas" && e.kind !== "directory") dialogName.value = e.name;
      });
      dialogList.appendChild(d);
    });
  }

  function loadDialogDir(path) {
    var params = { showHidden: false };
    if (path) params.path = path;
    return OKDE.call("files.list", params).then(function (res) {
      dialogDir = res.path || path || "";
      if (!homePath) homePath = dialogDir;
      dialogPath.value = dialogDir;
      entries = (res.entries || []).filter(function (e) {
        return e.kind === "directory" || (dialogMode === "open" && e.kind === "file");
      });
      renderDialogList();
      dialogHint.textContent = dialogMode === "open"
        ? "双击目录进入，双击文件打开"
        : "选择目录并输入文件名，点击保存";
    }).catch(function (err) {
      dialogHint.textContent = "读取目录失败: " + OKDE.errorText(err);
    });
  }

  function openDialog(mode) {
    dialogMode = mode;
    dialogTitle.textContent = mode === "open" ? "打开文件" : "另存为";
    saveAsRow.style.display = mode === "saveas" ? "flex" : "none";
    dialogName.value = mode === "saveas" ? (currentPath ? basename(currentPath) : "未命名.txt") : "";
    overlay.style.display = "flex";
    if (mode === "saveas" && currentPath) {
      loadDialogDir(dirname(currentPath));
    } else {
      loadDialogDir(dialogDir || homePath || "");
    }
    dialogHint.textContent = "";
  }

  function closeDialog() {
    overlay.style.display = "none";
  }

  function openSaveAs() {
    openDialog("saveas");
  }

  function dialogSave() {
    var name = (dialogName.value || "").trim();
    if (!name) { dialogHint.textContent = "请输入文件名"; return; }
    if (name.indexOf("/") >= 0) { dialogHint.textContent = "文件名不能包含斜杠"; return; }
    var full = joinPath(dialogDir, name);
    closeDialog();
    saveTo(full);
  }

  function findNext() {
    var needle = document.getElementById("find-text").value;
    if (!needle) return;
    var hay = textEl.value;
    var start = (textEl.selectionEnd || 0);
    var idx = hay.indexOf(needle, start);
    if (idx < 0) idx = hay.indexOf(needle);
    if (idx < 0) {
      statusBar.textContent = "未找到：" + needle;
      return;
    }
    textEl.focus();
    textEl.setSelectionRange(idx, idx + needle.length);
    updateCursor();
  }

  function replaceOne() {
    var needle = document.getElementById("find-text").value;
    var repl = document.getElementById("replace-text").value;
    if (!needle) return;
    var sel = textEl.value.slice(textEl.selectionStart, textEl.selectionEnd);
    if (sel === needle) {
      var start = textEl.selectionStart;
      textEl.value = textEl.value.slice(0, start) + repl + textEl.value.slice(textEl.selectionEnd);
      textEl.setSelectionRange(start + repl.length, start + repl.length);
      onInput();
    }
    findNext();
  }

  function replaceAll() {
    var needle = document.getElementById("find-text").value;
    var repl = document.getElementById("replace-text").value;
    if (!needle) return;
    var count = 0;
    var out = textEl.value.replace(new RegExp(needle.replace(/[.*+?^${}()|[\]\\]/g, "\\$&"), "g"), function () {
      count++;
      return repl;
    });
    if (count) {
      textEl.value = out;
      onInput();
    }
    statusBar.textContent = "已替换 " + count + " 处";
  }

  textEl.addEventListener("input", onInput);
  textEl.addEventListener("scroll", function () { gutterEl.scrollTop = textEl.scrollTop; });
  textEl.addEventListener("keyup", updateCursor);
  textEl.addEventListener("click", updateCursor);
  document.getElementById("btn-new").addEventListener("click", newDocument);
  document.getElementById("btn-open").addEventListener("click", function () {
    if (confirmDiscard()) openDialog("open");
  });
  document.getElementById("btn-save").addEventListener("click", function () {
    if (currentPath) saveTo(currentPath); else openSaveAs();
  });
  document.getElementById("btn-saveas").addEventListener("click", openSaveAs);
  document.getElementById("btn-find").addEventListener("click", function () {
    findbar.style.display = "flex";
    document.getElementById("find-text").focus();
  });
  document.getElementById("find-close").addEventListener("click", function () {
    findbar.style.display = "none";
    textEl.focus();
  });
  document.getElementById("find-next").addEventListener("click", findNext);
  document.getElementById("replace-one").addEventListener("click", replaceOne);
  document.getElementById("replace-all").addEventListener("click", replaceAll);
  document.getElementById("dialog-close").addEventListener("click", closeDialog);
  document.getElementById("dialog-up").addEventListener("click", function () {
    loadDialogDir(dirname(dialogDir));
  });
  document.getElementById("dialog-home").addEventListener("click", function () {
    loadDialogDir(homePath || "");
  });
  document.getElementById("dialog-go").addEventListener("click", function () {
    if (dialogPath.value.trim()) loadDialogDir(dialogPath.value.trim());
  });
  dialogPath.addEventListener("keydown", function (ev) {
    if (ev.key === "Enter") loadDialogDir(dialogPath.value.trim());
  });
  document.getElementById("dialog-save").addEventListener("click", dialogSave);
  dialogName.addEventListener("keydown", function (ev) {
    if (ev.key === "Enter") dialogSave();
  });
  document.getElementById("close-win").addEventListener("click", function () {
    if (confirmDiscard()) OKDE.call("shell.requestClose", {}).catch(function () {});
  });
  document.addEventListener("keydown", function (ev) {
    var ctrl = ev.ctrlKey || ev.metaKey;
    if (ctrl && ev.key && ev.key.toLowerCase() === "s") {
      ev.preventDefault();
      if (currentPath) saveTo(currentPath); else openSaveAs();
    } else if (ctrl && ev.key && ev.key.toLowerCase() === "f") {
      ev.preventDefault();
      findbar.style.display = "flex";
      document.getElementById("find-text").focus();
    } else if (ctrl && ev.key && ev.key.toLowerCase() === "o") {
      ev.preventDefault();
      if (confirmDiscard()) openDialog("open");
    } else if (ctrl && ev.key && ev.key.toLowerCase() === "n") {
      ev.preventDefault();
      newDocument();
    } else if (ev.key === "Escape") {
      if (overlay.style.display === "flex") closeDialog();
      else if (findbar.style.display === "flex") { findbar.style.display = "none"; textEl.focus(); }
      else if (confirmDiscard()) OKDE.call("shell.requestClose", {}).catch(function () {});
    }
  });

  updateGutter();
  updateCursor();
  OKDE.ready.then(function () {
    return OKDE.call("app.info");
  }).then(function (info) {
    var args = (info && info.args) || [];
    if (args.length && args[0].charAt(0) !== "-") return loadText(args[0]);
    return OKDE.call("files.list", { showHidden: false }).then(function (res) {
      homePath = res.path || "";
      dialogDir = homePath;
    }).catch(function () {});
  }).catch(function (err) {
    setStatus("原生桥未就绪: " + OKDE.errorText(err), true);
  });
})();