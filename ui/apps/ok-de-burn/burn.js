(function () {
  "use strict";

  var deviceListEl = document.getElementById("device-list");
  var deviceDetailEl = document.getElementById("device-detail");
  var toolHintEl = document.getElementById("tool-hint");
  var sourcePathEl = document.getElementById("source-path");
  var sourceInfoEl = document.getElementById("source-info");
  var pathLabelEl = document.getElementById("path-label");
  var labelRowEl = document.getElementById("label-row");
  var volumeLabelEl = document.getElementById("volume-label");
  var speedEl = document.getElementById("speed");
  var writeModeEl = document.getElementById("write-mode");
  var dummyEl = document.getElementById("opt-dummy");
  var ejectEl = document.getElementById("opt-eject");
  var burnBtn = document.getElementById("btn-burn");
  var cancelBtn = document.getElementById("btn-cancel");
  var eraseBtn = document.getElementById("btn-erase");
  var refreshBtn = document.getElementById("btn-refresh");
  var browseBtn = document.getElementById("btn-browse");
  var stateTextEl = document.getElementById("state-text");
  var progressPctEl = document.getElementById("progress-pct");
  var progressFillEl = document.getElementById("progress-fill");
  var logEl = document.getElementById("burn-log");
  var overlay = document.getElementById("overlay");
  var dialogTitle = document.getElementById("dialog-title");
  var dialogList = document.getElementById("dialog-list");
  var dialogPath = document.getElementById("dialog-path");
  var dialogHint = document.getElementById("dialog-hint");
  var dialogPick = document.getElementById("dialog-pick");
  var closeBtn = document.getElementById("close-win");

  var devices = [];
  var selectedDevice = null;
  var tools = { hasWodim: true, hasGenisoimage: true };
  var running = false;
  var canceling = false;
  var currentJobId = "";
  var sourceMode = "iso";
  var dialogDir = "";
  var homePath = "";
  var logCount = 0;
  var eraseArmed = false;
  var eraseTimer = 0;

  var statusLabels = {
    ready: "光盘就绪",
    no_disc: "未检测到光盘",
    tray_open: "托盘打开",
    not_ready: "光驱未就绪",
    unknown: "状态未知"
  };

  function basename(p) {
    if (!p) return "";
    var s = String(p).replace(/\/+$/, "");
    var i = s.lastIndexOf("/");
    return i >= 0 ? s.slice(i + 1) : s;
  }

  function dirname(p) {
    if (!p || p === "/") return "/";
    var s = String(p).replace(/\/+$/, "");
    var i = s.lastIndexOf("/");
    return i <= 0 ? "/" : s.slice(0, i);
  }

  function joinPath(dir, name) {
    if (!dir) return name;
    return dir === "/" ? "/" + name : dir.replace(/\/+$/, "") + "/" + name;
  }

  function appendLog(line) {
    if (line == null) return;
    var text = String(line);
    if (!text) return;
    if (logCount === 0) logEl.textContent = "";
    if (logCount > 600) {
      var old = logEl.textContent;
      var pos = old.indexOf("\n");
      if (pos >= 0) logEl.textContent = old.slice(pos + 1);
      logCount = 400;
    }
    logEl.textContent += (logEl.textContent ? "\n" : "") + text;
    logCount++;
    logEl.scrollTop = logEl.scrollHeight;
  }

  function clearLog() {
    logEl.textContent = "";
    logCount = 0;
  }

  function setProgress(pct) {
    pct = Math.max(0, Math.min(100, Number(pct) || 0));
    progressFillEl.style.width = pct + "%";
    progressPctEl.textContent = Math.round(pct) + "%";
    progressFillEl.className = "progress-fill" + (running && pct < 100 ? " active" : "");
  }

  function setState(state, message) {
    var labels = {
      starting: "准备中...",
      generating: "正在生成临时 ISO...",
      burning: "正在写入光盘...",
      erasing: "正在擦除光盘...",
      done: "完成",
      failed: "操作失败",
      canceled: "已取消"
    };
    var fallback = labels[state] || state || "就绪";
    if (!message && state === "burning" && dummyEl.checked) fallback = "正在模拟刻录...";
    stateTextEl.textContent = message || fallback;
  }

  function statusBadge(dev) {
    if (dev.mounted) return '<span class="device-status mounted">已挂载，请先卸载</span>';
    var cls = dev.status || "unknown";
    return '<span class="device-status ' + OKDE.escape(cls) + '">' +
      OKDE.escape(statusLabels[cls] || cls) + "</span>";
  }

  function renderDevices() {
    deviceListEl.innerHTML = "";
    if (!devices.length) {
      deviceListEl.innerHTML = '<div class="app-empty">未发现光驱设备（/dev/sr*）</div>';
      deviceDetailEl.textContent = "未选择光驱";
      return;
    }
    devices.forEach(function (dev) {
      var item = document.createElement("div");
      item.className = "device-item" + (selectedDevice && selectedDevice.path === dev.path ? " selected" : "");
      item.innerHTML = '<div class="device-name">/dev/' + OKDE.escape(dev.name) + '</div>' +
        '<div class="device-model">' + OKDE.escape(dev.displayName || dev.model || "") + '</div>' +
        statusBadge(dev);
      item.addEventListener("click", function () {
        selectedDevice = dev;
        renderDevices();
        renderDeviceDetail();
        updateButtons();
      });
      deviceListEl.appendChild(item);
    });
  }

  function renderDeviceDetail() {
    if (!selectedDevice) {
      deviceDetailEl.textContent = "未选择光驱";
      return;
    }
    var d = selectedDevice;
    var lines = [];
    lines.push("<b>设备：</b>" + OKDE.escape(d.path));
    lines.push("<b>型号：</b>" + OKDE.escape(d.displayName || d.model || "未知"));
    lines.push("<b>状态：</b>" + OKDE.escape(statusLabels[d.status] || d.status || "未知"));
    if (d.status === "ready" && d.capacity > 0)
      lines.push("<b>容量：</b>" + OKDE.escape(OKDE.formatSize(d.capacity)));
    if (d.mounted)
      lines.push('<span class="app-error">该光驱已挂载，刻录前请先卸载。</span>');
    else if (d.status === "no_disc")
      lines.push('<span class="hint-warn">光驱中未检测到光盘，请放入空白光盘后刷新。</span>');
    deviceDetailEl.innerHTML = lines.join("<br>");
  }

  function updateToolHint() {
    var msgs = [];
    if (!tools.hasWodim) msgs.push("未找到 wodim（需要安装 cdrkit）");
    if (!tools.hasGenisoimage) msgs.push("未找到 genisoimage/mkisofs（文件夹模式不可用）");
    toolHintEl.textContent = msgs.join("；");
    toolHintEl.className = msgs.length ? "app-error" : "app-hint";
    var folderRadio = document.querySelector('input[name="source-mode"][value="folder"]');
    if (folderRadio) {
      folderRadio.disabled = !tools.hasGenisoimage;
      if (!tools.hasGenisoimage && sourceMode === "folder") setSourceMode("iso");
    }
  }

  function disarmErase() {
    eraseArmed = false;
    if (eraseTimer) { clearTimeout(eraseTimer); eraseTimer = 0; }
    eraseBtn.textContent = "擦除可重写光盘...";
    eraseBtn.className = "app-btn";
  }

  function updateButtons() {
    var hasPath = !!(sourcePathEl.value || "").trim();
    var canBurn = !running && !!selectedDevice && hasPath && tools.hasWodim &&
      (sourceMode === "iso" || tools.hasGenisoimage);
    burnBtn.disabled = !canBurn;
    cancelBtn.disabled = !running || canceling;
    eraseBtn.disabled = running || !selectedDevice || !tools.hasWodim;
    refreshBtn.disabled = running;
    browseBtn.disabled = running;
    sourcePathEl.disabled = running;
    speedEl.disabled = running;
    writeModeEl.disabled = running;
    dummyEl.disabled = running;
    ejectEl.disabled = running;
    volumeLabelEl.disabled = running;
    var radios = document.querySelectorAll('input[name="source-mode"]');
    for (var i = 0; i < radios.length; i++) radios[i].disabled = running || (radios[i].value === "folder" && !tools.hasGenisoimage);
  }

  function refreshDevices() {
    deviceListEl.innerHTML = '<div class="app-empty">正在检测...</div>';
    return OKDE.call("burn.devices", {}).then(function (res) {
      devices = (res && res.devices) || [];
      tools.hasWodim = !!(res && res.hasWodim);
      tools.hasGenisoimage = !!(res && res.hasGenisoimage);
      var keep = selectedDevice ? selectedDevice.path : "";
      selectedDevice = null;
      for (var i = 0; i < devices.length; i++) {
        if (devices[i].path === keep) { selectedDevice = devices[i]; break; }
      }
      if (!selectedDevice && devices.length) selectedDevice = devices[0];
      renderDevices();
      renderDeviceDetail();
      updateToolHint();
      updateButtons();
    }).catch(function (err) {
      deviceListEl.innerHTML = '<div class="app-empty app-error">检测失败：' + OKDE.escape(OKDE.errorText(err)) + "</div>";
      updateButtons();
    });
  }

  function inspectSource() {
    var path = (sourcePathEl.value || "").trim();
    if (!path) {
      sourceInfoEl.className = "app-hint";
      sourceInfoEl.textContent = sourceMode === "iso" ?
        "支持 ISO / IMG 镜像；也可直接输入完整路径。" :
        "选择文件夹后会先用 genisoimage 生成临时 ISO，刻录结束后自动删除。";
      updateButtons();
      return;
    }
    sourceInfoEl.className = "app-hint";
    sourceInfoEl.textContent = "正在检查路径...";
    OKDE.call("files.stat", { path: path }).then(function (st) {
      if (sourceMode === "iso") {
        if (st.kind !== "file") {
          sourceInfoEl.className = "app-error";
          sourceInfoEl.textContent = "这不是普通文件，请选择 ISO 镜像文件。";
        } else {
          sourceInfoEl.textContent = "镜像文件 · " + OKDE.formatSize(st.size) + " · " + basename(path);
        }
      } else {
        if (st.kind !== "directory") {
          sourceInfoEl.className = "app-error";
          sourceInfoEl.textContent = "这不是文件夹，请选择目录。";
        } else {
          sourceInfoEl.textContent = "文件夹 · 将临时生成 ISO（完成后自动删除）";
          if (!volumeLabelEl.value.trim()) volumeLabelEl.value = basename(path).slice(0, 32);
        }
      }
      updateButtons();
    }).catch(function (err) {
      sourceInfoEl.className = "app-error";
      sourceInfoEl.textContent = "路径无效：" + OKDE.errorText(err);
      updateButtons();
    });
  }

  function setSourceMode(mode) {
    sourceMode = mode === "folder" ? "folder" : "iso";
    var radios = document.querySelectorAll('input[name="source-mode"]');
    for (var i = 0; i < radios.length; i++) radios[i].checked = radios[i].value === sourceMode;
    pathLabelEl.textContent = sourceMode === "iso" ? "镜像文件" : "文件夹";
    sourcePathEl.placeholder = sourceMode === "iso" ? "选择或输入 .iso 文件路径" : "选择或输入文件夹路径";
    labelRowEl.style.display = sourceMode === "folder" ? "flex" : "none";
    sourcePathEl.value = "";
    volumeLabelEl.value = "";
    inspectSource();
    updateButtons();
  }

  function renderDialogEntries(res) {
    dialogList.innerHTML = "";
    var entries = (res && res.entries) || [];
    var shown = 0;
    entries.forEach(function (e) {
      var isDir = e.kind === "directory";
      var isIso = e.kind === "file" && /\.(iso|img)$/i.test(e.name || "");
      if (!isDir && !(sourceMode === "iso" && isIso)) return;
      shown++;
      var d = document.createElement("div");
      d.className = "ditem";
      d.innerHTML = (isDir ? OKDE.icon("folder") : OKDE.icon("file")) +
        '<span class="dname">' + OKDE.escape(e.name) + (isDir ? "/" : "") + "</span>" +
        (isDir ? "" : '<span class="dsize">' + OKDE.escape(OKDE.formatSize(e.size)) + "</span>");
      d.addEventListener("click", function () {
        if (isDir) {
          loadDialogDir(joinPath(dialogDir, e.name));
        } else {
          sourcePathEl.value = joinPath(dialogDir, e.name);
          closeDialog();
          inspectSource();
          updateButtons();
        }
      });
      dialogList.appendChild(d);
    });
    if (!shown) {
      dialogList.innerHTML = '<div class="app-empty">' +
        (sourceMode === "iso" ? "此文件夹中没有 .iso / .img 文件" : "此文件夹中没有子文件夹") + "</div>";
    }
  }

  function loadDialogDir(path) {
    dialogHint.textContent = "正在读取...";
    dialogList.innerHTML = "";
    OKDE.call("files.list", { path: path || "" }).then(function (res) {
      dialogDir = res.path || path || "";
      if (!homePath) homePath = dialogDir;
      dialogPath.value = dialogDir;
      renderDialogEntries(res);
      dialogHint.textContent = sourceMode === "iso" ?
        "单击 .iso / .img 文件选择；单击文件夹进入" :
        "进入目标文件夹后点击“选择当前文件夹”";
      updateDialogPick();
    }).catch(function (err) {
      dialogHint.textContent = "读取目录失败：" + OKDE.errorText(err);
    });
  }

  function updateDialogPick() {
    dialogPick.style.display = sourceMode === "folder" ? "" : "none";
    dialogPick.disabled = !dialogDir;
  }

  function openDialog() {
    dialogTitle.textContent = sourceMode === "iso" ? "选择 ISO 镜像" : "选择文件夹";
    overlay.style.display = "flex";
    var sp = (sourcePathEl.value || "").trim();
    var start = dialogDir || (sp ? dirname(sp) : "");
    loadDialogDir(start);
  }

  function closeDialog() {
    overlay.style.display = "none";
  }

  function startJob(kind) {
    if (running) return;
    if (!selectedDevice) {
      appendLog("错误: 请先选择光驱");
      return;
    }
    var path = (sourcePathEl.value || "").trim();
    if (!path) {
      appendLog("错误: 请先选择" + (sourceMode === "iso" ? " ISO 镜像" : "文件夹"));
      return;
    }
    var callName, params;
    if (kind === "erase") {
      callName = "burn.erase";
      params = { device: selectedDevice.path, mode: "fast" };
    } else {
      callName = "burn.start";
      params = {
        mode: sourceMode,
        path: path,
        device: selectedDevice.path,
        speed: parseInt(speedEl.value, 10) || 0,
        writeMode: writeModeEl.value || "auto",
        dummy: !!dummyEl.checked,
        eject: !!ejectEl.checked,
        label: sourceMode === "folder" ? (volumeLabelEl.value || "").trim() : ""
      };
    }
    disarmErase();
    running = true;
    canceling = false;
    currentJobId = "";
    clearLog();
    setProgress(0);
    setState(kind === "erase" ? "erasing" : "starting", kind === "erase" ? "正在准备擦除..." : "正在准备刻录...");
    updateButtons();
    OKDE.call(callName, params).then(function (res) {
      currentJobId = (res && res.jobId) || "";
    }).catch(function (err) {
      running = false;
      canceling = false;
      currentJobId = "";
      setState("failed", "无法开始任务");
      appendLog("错误: " + OKDE.errorText(err));
      updateButtons();
    });
  }

  function onBurnEvent(p) {
    if (!p) return;
    if (p.jobId && currentJobId && p.jobId !== currentJobId) return;
    if (p.line) appendLog(p.line);
    if (p.state) {
      setState(p.state, p.message);
    }
    if (typeof p.percent === "number" && isFinite(p.percent)) {
      setProgress(p.percent);
    }
    if (p.state === "done" || p.state === "failed" || p.state === "canceled") {
      running = false;
      canceling = false;
      currentJobId = "";
      if (p.state === "done") setProgress(100);
      if (p.message) appendLog("[" + (p.state === "done" ? "完成" : p.state === "canceled" ? "已取消" : "错误") + "] " + p.message);
      updateButtons();
      refreshDevices();
    }
  }

  function requestCancel() {
    if (!running || canceling) return;
    canceling = true;
    cancelBtn.disabled = true;
    appendLog("正在取消任务...");
    OKDE.call("burn.cancel", {}).then(function (res) {
      if (!res || !res.canceled) appendLog("当前没有正在运行的任务");
    }).catch(function (err) {
      appendLog("取消失败: " + OKDE.errorText(err));
      canceling = false;
      updateButtons();
    });
  }

  function bindEvents() {
    closeBtn.addEventListener("click", function () {
      if (running) {
        appendLog("窗口关闭，正在取消任务...");
        OKDE.call("burn.cancel", {}).catch(function () {});
      }
      OKDE.call("shell.requestClose", {}).catch(function () {});
    });

    refreshBtn.addEventListener("click", refreshDevices);
    browseBtn.addEventListener("click", openDialog);
    burnBtn.addEventListener("click", function () { startJob("burn"); });
    cancelBtn.addEventListener("click", requestCancel);
    eraseBtn.addEventListener("click", function () {
      if (running || !selectedDevice) return;
      if (!eraseArmed) {
        eraseArmed = true;
        eraseBtn.textContent = "再次点击确认擦除";
        eraseBtn.className = "app-btn danger";
        appendLog("将快速擦除 " + selectedDevice.path + " 上的可重写光盘，请再次点击确认");
        if (eraseTimer) clearTimeout(eraseTimer);
        eraseTimer = setTimeout(disarmErase, 4000);
        return;
      }
      disarmErase();
      startJob("erase");
    });
    sourcePathEl.addEventListener("change", inspectSource);
    sourcePathEl.addEventListener("blur", inspectSource);
    sourcePathEl.addEventListener("input", updateButtons);

    var radios = document.querySelectorAll('input[name="source-mode"]');
    for (var i = 0; i < radios.length; i++) {
      (function (r) {
        r.addEventListener("change", function () {
          if (r.checked) setSourceMode(r.value);
        });
      })(radios[i]);
    }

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
    dialogPick.addEventListener("click", function () {
      if (!dialogDir) return;
      sourcePathEl.value = dialogDir;
      closeDialog();
      inspectSource();
      updateButtons();
    });
    overlay.addEventListener("click", function (ev) {
      if (ev.target === overlay) closeDialog();
    });
    document.addEventListener("keydown", function (ev) {
      if (ev.key === "Escape" && overlay.style.display === "flex") closeDialog();
    });
  }

  function init() {
    bindEvents();
    updateToolHint();
    updateButtons();
    OKDE.on("burn.event", onBurnEvent);
    OKDE.call("burn.status", {}).then(function (st) {
      if (st && st.active) {
        running = true;
        currentJobId = st.jobId || "";
        setProgress(st.percent || 0);
        setState(st.state, st.message);
        appendLog("发现正在运行的任务：" + (st.message || st.state || st.jobId || ""));
        updateButtons();
      } else if (st && st.state) {
        setProgress(st.percent || 0);
        setState(st.state, st.message);
      }
    }).catch(function () {});
    refreshDevices();
  }

  init();
})();
