(function () {
  "use strict";

  var ffmpegHintEl = document.getElementById("ffmpeg-hint");
  var screenHintEl = document.getElementById("screen-hint");
  var envWarningEl = document.getElementById("env-warning");
  var regionSummaryEl = document.getElementById("region-summary");
  var pickRegionBtn = document.getElementById("btn-pick-region");
  var fpsEl = document.getElementById("rec-fps");
  var mouseEl = document.getElementById("rec-mouse");
  var audioEl = document.getElementById("rec-audio");
  var audioHintEl = document.getElementById("audio-hint");
  var pathEl = document.getElementById("rec-path");
  var startBtn = document.getElementById("btn-start");
  var stopBtn = document.getElementById("btn-stop");
  var actionHintEl = document.getElementById("action-hint");
  var dotEl = document.getElementById("rec-dot");
  var stateTextEl = document.getElementById("state-text");
  var timerEl = document.getElementById("record-timer");
  var outPathEl = document.getElementById("out-path");
  var detailEl = document.getElementById("state-detail");
  var defaultDirHintEl = document.getElementById("default-dir-hint");
  var closeBtn = document.getElementById("close-win");

  var info = null;
  var mode = "full";
  var region = null;
  var running = false;
  var stopping = false;
  var starting = false;
  var pendingRegion = false;
  var currentJobId = "";
  var lastFinishedJobId = "";
  var startedAt = 0;
  var outputPath = "";
  var finalSize = 0;
  var timerHandle = 0;
  var pollHandle = 0;

  var stateLabels = {
    idle: "就绪",
    starting: "正在启动录制...",
    recording: "正在录制",
    stopping: "正在停止并保存...",
    done: "录制完成",
    failed: "录制失败"
  };

  function pad2(n) {
    return n < 10 ? "0" + n : "" + n;
  }

  function fmtElapsed(sec) {
    sec = Math.max(0, Math.floor(Number(sec) || 0));
    var h = Math.floor(sec / 3600);
    var m = Math.floor((sec % 3600) / 60);
    var s = sec % 60;
    return (h > 0 ? pad2(h) + ":" : "") + pad2(m) + ":" + pad2(s);
  }

  function setElapsed(sec) {
    timerEl.textContent = fmtElapsed(sec);
  }

  function setState(state, message) {
    var label = stateLabels[state] || state || "就绪";
    stateTextEl.textContent = label;
    var defaultDetail = "";
    var audioOn = audioEl && audioEl.value && audioEl.value !== "none";
    if (state === "recording") defaultDetail = audioOn
      ? "正在捕获屏幕和音频并编码为 H.264 / AAC / MP4。点击“停止录制”结束并保存。"
      : "正在捕获屏幕并编码为 H.264 / MP4。点击“停止录制”结束并保存。";
    else if (state === "stopping") defaultDetail = "正在让 ffmpeg 写完文件尾并保存视频，请稍候...";
    else if (state === "starting") defaultDetail = "正在准备录制进程...";
    else if (state === "done") defaultDetail = message || "视频已保存。";
    else if (state === "failed") defaultDetail = message || "录制失败。";
    else defaultDetail = "选择录制范围和帧率后点击“开始录制”。";
    detailEl.textContent = message || defaultDetail;
    var on = running || stopping;
    dotEl.className = "rec-dot" + (on ? " on" : "");
  }

  function showOutputSummary() {
    if (!outputPath) { outPathEl.textContent = ""; return; }
    var text = "输出文件：" + outputPath;
    if (finalSize > 0) text += " · " + OKDE.formatSize(finalSize);
    outPathEl.textContent = text;
  }

  function envReady() {
    return !!(info && info.hasFfmpeg && info.screenOk);
  }

  function audioOptionAvailable(value) {
    if (value === "none") return true;
    if (!info) return false;
    if (value === "system") return !!info.audioSystem;
    if (value === "mic") return !!info.audioMic;
    if (value === "both") return !!info.audioMic && !!info.audioSystem;
    return false;
  }

  function updateAudioHint() {
    if (!audioEl || !audioHintEl) return;
    var value = audioEl.value || "none";
    if (value === "system") {
      audioHintEl.textContent = "音频：录制系统声音（" + (info && info.systemSource ? info.systemSource : "默认监视源") + "），AAC 128 kbps。";
    } else if (value === "mic") {
      audioHintEl.textContent = "音频：录制麦克风（" + (info && info.micSource ? info.micSource : "默认输入源") + "），AAC 128 kbps。";
    } else if (value === "both") {
      audioHintEl.textContent = "音频：录制麦克风 + 系统声音并混音，AAC 128 kbps。";
    } else if (info && info.audioAvailable) {
      audioHintEl.textContent = "当前不录音频；可选择系统声音或麦克风。";
    } else {
      audioHintEl.textContent = "当前环境未检测到音频采集源（需要 PulseAudio/PipeWire），仅录制画面。";
    }
  }

  function setupAudioOptions() {
    if (!audioEl) return;
    var hasMic = !!(info && info.audioMic);
    var hasSys = !!(info && info.audioSystem);
    var opts = audioEl.options;
    for (var i = 0; i < opts.length; i++) {
      var v = opts[i].value;
      opts[i].disabled = (v === "mic" || v === "both") && !hasMic ||
        (v === "system" || v === "both") && !hasSys;
    }
    var def = (info && info.audioDefault) || "none";
    if (!audioOptionAvailable(def)) def = "none";
    audioEl.value = def;
    updateAudioHint();
  }

  function updateModeUI() {
    var radios = document.querySelectorAll('input[name="rec-mode"]');
    for (var i = 0; i < radios.length; i++) {
      radios[i].checked = radios[i].value === mode;
      radios[i].disabled = running || stopping || starting;
    }
    var sw = info && info.screenWidth ? info.screenWidth : 0;
    var sh = info && info.screenHeight ? info.screenHeight : 0;
    if (mode === "full") {
      regionSummaryEl.textContent = sw > 0 ? "整个屏幕（" + sw + " × " + sh + "）" : "整个屏幕";
    } else if (region) {
      regionSummaryEl.textContent = "区域（" + region.width + " × " + region.height + "）起点 (" +
        region.x + ", " + region.y + ")";
    } else {
      regionSummaryEl.textContent = "尚未选择区域，请点击“选择区域...”";
    }
    pickRegionBtn.textContent = region ? "重新选择区域..." : "选择区域...";
    pickRegionBtn.disabled = running || stopping || starting || pendingRegion;
  }

  function updateButtons() {
    var ready = envReady();
    var canStart = !running && !stopping && !starting && !pendingRegion && ready &&
      (mode === "full" || !!region);
    startBtn.disabled = !canStart;
    stopBtn.disabled = !((running || stopping) && !stopping);
    stopBtn.textContent = stopping ? "正在保存..." : "停止录制";
    fpsEl.disabled = running || stopping || starting;
    mouseEl.disabled = running || stopping || starting;
    audioEl.disabled = running || stopping || starting;
    pathEl.disabled = running || stopping || starting;
    var radios = document.querySelectorAll('input[name="rec-mode"]');
    for (var i = 0; i < radios.length; i++)
      radios[i].disabled = running || stopping || starting;
    pickRegionBtn.disabled = running || stopping || starting || pendingRegion;
  }

  function clearTimers() {
    if (timerHandle) { clearInterval(timerHandle); timerHandle = 0; }
    if (pollHandle) { clearInterval(pollHandle); pollHandle = 0; }
  }

  function stopPoll() {
    if (pollHandle) { clearInterval(pollHandle); pollHandle = 0; }
  }

  function tickTimer() {
    if (!startedAt) return;
    var sec = Math.floor(Date.now() / 1000) - startedAt;
    if (sec < 0) sec = 0;
    setElapsed(sec);
  }

  function startTimer() {
    if (timerHandle) clearInterval(timerHandle);
    tickTimer();
    timerHandle = setInterval(tickTimer, 250);
  }

  function startPoll() {
    stopPoll();
    pollHandle = setInterval(function () {
      if (!running && !stopping && !starting) return;
      OKDE.call("record.status", {}).then(applyStatus).catch(function () {});
    }, 1000);
  }

  function finishJob(state, message, fileSize) {
    running = false;
    stopping = false;
    starting = false;
    if (typeof fileSize === "number" && isFinite(fileSize)) finalSize = fileSize;
    if (!startedAt) {
      // 保持已有计时值
    } else {
      var sec = Math.floor(Date.now() / 1000) - startedAt;
      if (sec > 0) setElapsed(sec);
    }
    clearTimers();
    setState(state, message);
    showOutputSummary();
    updateButtons();
    updateModeUI();
  }

  function applyStatus(st) {
    if (!st) return;
    if (st.active) {
      running = true;
      stopping = !!st.stopping;
      starting = false;
      currentJobId = st.jobId || "";
      startedAt = st.startedAt || Math.floor(Date.now() / 1000);
      outputPath = st.outputPath || outputPath;
      if (st.mode === "region" || st.mode === "full") mode = st.mode;
      if (mode === "region") region = { x: st.x, y: st.y, width: st.width, height: st.height };
      if (st.fps) fpsEl.value = String(st.fps);
      mouseEl.checked = !!st.drawMouse;
      if (st.audio && audioOptionAvailable(st.audio)) audioEl.value = st.audio;
      updateAudioHint();
      if (!timerHandle) startTimer();
      setElapsed(st.elapsed || 0);
      setState(st.state || (stopping ? "stopping" : "recording"), st.message);
      showOutputSummary();
      updateModeUI();
      updateButtons();
      if (!pollHandle) startPoll();
    } else if (st.state === "done" || st.state === "failed") {
      var jid = st.jobId || "";
      if (jid && jid === lastFinishedJobId) return;
      lastFinishedJobId = jid || lastFinishedJobId;
      if (!outputPath) outputPath = st.outputPath || "";
      finishJob(st.state, st.message, st.fileSize);
    } else if (st.state === "idle" || !st.jobId) {
      setState("idle", "");
      updateButtons();
    }
  }

  function loadInfo() {
    return OKDE.call("record.info", {}).then(function (res) {
      info = res || {};
      if (info.hasFfmpeg) {
        ffmpegHintEl.textContent = "FFmpeg 可用";
        ffmpegHintEl.className = "app-hint";
      } else {
        ffmpegHintEl.textContent = "未找到 ffmpeg";
        ffmpegHintEl.className = "app-error";
      }
      if (info.screenOk) {
        screenHintEl.textContent = "屏幕：" + info.screenWidth + " × " + info.screenHeight;
      } else {
        screenHintEl.textContent = "无法连接 X 显示器";
      }
      var warns = [];
      if (!info.hasFfmpeg) warns.push("未找到 ffmpeg，无法启动录制。请安装 ffmpeg（需要 libx264 编码支持）。");
      if (!info.screenOk) warns.push("无法连接 X 显示器，无法获取屏幕尺寸。");
      envWarningEl.style.display = warns.length ? "block" : "none";
      envWarningEl.textContent = warns.join(" ");
      if (info.videosDir) defaultDirHintEl.textContent = info.videosDir;
      setupAudioOptions();
      updateModeUI();
      updateButtons();
      return OKDE.call("record.status", {}).then(applyStatus);
    }).catch(function (err) {
      info = { hasFfmpeg: false, screenOk: false };
      ffmpegHintEl.textContent = "检查录制环境失败";
      ffmpegHintEl.className = "app-error";
      envWarningEl.style.display = "block";
      envWarningEl.textContent = "检查录制环境失败：" + OKDE.errorText(err);
      updateAudioHint();
      updateModeUI();
      updateButtons();
    });
  }

  function pickRegion() {
    if (running || stopping || starting || pendingRegion) return;
    pendingRegion = true;
    actionHintEl.textContent = "请在全屏遮罩上拖动鼠标选择区域，按 Esc 取消";
    updateButtons();
    updateModeUI();
    OKDE.call("record.pickRegion", {}).then(function (res) {
      pendingRegion = false;
      if (res && res.canceled) {
        actionHintEl.textContent = "已取消选择区域";
      } else if (res && res.width > 1 && res.height > 1) {
        region = { x: res.x, y: res.y, width: res.width, height: res.height };
        mode = "region";
        actionHintEl.textContent = "已选择区域 (" + res.x + ", " + res.y + ")，" + res.width + " × " + res.height;
      }
      updateModeUI();
      updateButtons();
    }).catch(function (err) {
      pendingRegion = false;
      actionHintEl.textContent = "区域选择失败：" + OKDE.errorText(err);
      updateModeUI();
      updateButtons();
    });
  }

  function startRecording() {
    if (running || stopping || starting) return;
    var params = {
      mode: mode,
      fps: parseInt(fpsEl.value, 10) || 24,
      drawMouse: !!mouseEl.checked,
      audio: audioEl.value || "none",
      path: (pathEl.value || "").trim()
    };
    if (mode === "region") {
      if (!region) {
        actionHintEl.textContent = "请先选择录制区域";
        return;
      }
      params.x = region.x;
      params.y = region.y;
      params.width = region.width;
      params.height = region.height;
    }
    starting = true;
    actionHintEl.textContent = "";
    setState("starting", "正在启动录制...");
    updateButtons();
    updateModeUI();
    OKDE.call("record.start", params).then(function (res) {
      starting = false;
      if (!res || !res.jobId) {
        running = false;
        setState("failed", "无法开始录制");
        updateButtons();
        return;
      }
      if (lastFinishedJobId && lastFinishedJobId === res.jobId) {
        updateButtons();
        return;
      }
      running = true;
      stopping = false;
      currentJobId = res.jobId;
      startedAt = res.startedAt || Math.floor(Date.now() / 1000);
      outputPath = res.outputPath || "";
      finalSize = 0;
      setElapsed(0);
      setState("recording", "正在录制...");
      showOutputSummary();
      startTimer();
      startPoll();
      updateButtons();
      updateModeUI();
    }).catch(function (err) {
      starting = false;
      running = false;
      stopping = false;
      actionHintEl.textContent = "启动失败：" + OKDE.errorText(err);
      setState("failed", "启动失败：" + OKDE.errorText(err));
      updateButtons();
      updateModeUI();
    });
  }

  function stopRecording() {
    if (!(running || stopping) || stopping) return;
    stopping = true;
    setState("stopping", "正在停止并保存视频...");
    updateButtons();
    OKDE.call("record.stop", {}).then(function (res) {
      if (!res || !res.stopping) {
        OKDE.call("record.status", {}).then(applyStatus).catch(function () {});
      }
    }).catch(function (err) {
      stopping = false;
      actionHintEl.textContent = "停止失败：" + OKDE.errorText(err);
      setState("failed", "停止失败：" + OKDE.errorText(err));
      updateButtons();
    });
  }

  function onRecordEvent(p) {
    if (!p || !p.state) return;
    if (p.jobId && currentJobId && p.jobId !== currentJobId) return;
    if (p.state === "recording") {
      if (!running && !starting) OKDE.call("record.status", {}).then(applyStatus).catch(function () {});
      return;
    }
    if (p.state === "stopping") {
      stopping = true;
      setState("stopping", p.message || "正在停止并保存视频...");
      updateButtons();
      return;
    }
    if (p.state === "done" || p.state === "failed") {
      lastFinishedJobId = p.jobId || currentJobId;
      if (!outputPath && currentJobId) outputPath = outputPath || "";
      finishJob(p.state, p.message, p.fileSize);
    }
  }

  function bindEvents() {
    pickRegionBtn.addEventListener("click", pickRegion);
    startBtn.addEventListener("click", startRecording);
    stopBtn.addEventListener("click", stopRecording);
    fpsEl.addEventListener("change", updateButtons);
    mouseEl.addEventListener("change", updateButtons);
    audioEl.addEventListener("change", function () { updateAudioHint(); updateButtons(); });
    pathEl.addEventListener("input", updateButtons);

    var radios = document.querySelectorAll('input[name="rec-mode"]');
    for (var i = 0; i < radios.length; i++) {
      (function (r) {
        r.addEventListener("change", function () {
          if (!r.checked) return;
          mode = r.value === "region" ? "region" : "full";
          if (mode === "region" && !region)
            actionHintEl.textContent = "请点击“选择区域...”框选要录制的区域";
          else
            actionHintEl.textContent = "";
          updateModeUI();
          updateButtons();
        });
      })(radios[i]);
    }

    closeBtn.addEventListener("click", function () {
      if (running || stopping || starting) {
        OKDE.call("record.stop", {}).catch(function () {});
        setTimeout(function () {
          OKDE.call("shell.requestClose", {}).catch(function () {});
        }, 800);
      } else {
        OKDE.call("shell.requestClose", {}).catch(function () {});
      }
    });
  }

  function init() {
    bindEvents();
    updateModeUI();
    updateButtons();
    OKDE.on("record.event", onRecordEvent);
    loadInfo();
  }

  init();
})();
