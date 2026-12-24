(function () {
  "use strict";

  var ffmpegHintEl = document.getElementById("ffmpeg-hint");
  var screenHintEl = document.getElementById("screen-hint");
  var cameraHintEl = document.getElementById("camera-hint");
  var envWarningEl = document.getElementById("env-warning");
  var regionSummaryEl = document.getElementById("region-summary");
  var pickRegionBtn = document.getElementById("btn-pick-region");
  var cameraLineEl = document.getElementById("camera-line");
  var cameraSelectEl = document.getElementById("live-camera");
  var cameraRadioLabel = document.getElementById("camera-radio-label");
  var resolutionEl = document.getElementById("live-resolution");
  var fpsEl = document.getElementById("live-fps");
  var bitrateEl = document.getElementById("live-bitrate");
  var audioEl = document.getElementById("live-audio");
  var audioHintEl = document.getElementById("audio-hint");
  var mouseEl = document.getElementById("live-mouse");
  var urlEl = document.getElementById("live-url");
  var keyEl = document.getElementById("live-key");
  var startBtn = document.getElementById("btn-start");
  var stopBtn = document.getElementById("btn-stop");
  var actionHintEl = document.getElementById("action-hint");
  var dotEl = document.getElementById("live-dot");
  var stateTextEl = document.getElementById("state-text");
  var timerEl = document.getElementById("live-timer");
  var targetPathEl = document.getElementById("target-path");
  var detailEl = document.getElementById("state-detail");
  var closeBtn = document.getElementById("close-win");

  var info = null;
  var source = "full";
  var region = null;
  var camera = "";
  var running = false;
  var stopping = false;
  var starting = false;
  var pendingRegion = false;
  var currentJobId = "";
  var lastFinishedJobId = "";
  var startedAt = 0;
  var targetMask = "";
  var timerHandle = 0;
  var pollHandle = 0;

  var stateLabels = {
    idle: "就绪",
    starting: "正在连接推流服务器...",
    live: "正在直播",
    stopping: "正在结束直播...",
    done: "直播已结束",
    failed: "推流失败"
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

  function busy() {
    return running || stopping || starting;
  }

  function cameras() {
    return (info && info.cameras) ? info.cameras : [];
  }

  function audioSelected() {
    return audioEl && audioEl.value && audioEl.value !== "none";
  }

  function sourceAvailable(src) {
    if (src === "camera") return cameras().length > 0;
    return !!(info && info.screenOk);
  }

  function envReady() {
    if (!info) return false;
    return !!info.hasFfmpeg && !!info.hasRtmp && !!info.hasX264 && !!info.hasAac;
  }

  function setState(state, message) {
    var label = stateLabels[state] || state || "就绪";
    stateTextEl.textContent = label;
    var defaultDetail = "";
    if (state === "live") {
      defaultDetail = audioSelected()
        ? "正在采集画面和音频并推流（H.264 / AAC / FLV）。点击“停止直播”结束。"
        : "正在采集画面并推流（H.264 / FLV）。点击“停止直播”结束。";
    } else if (state === "starting") {
      defaultDetail = "正在连接推流服务器并启动编码...";
    } else if (state === "stopping") {
      defaultDetail = "正在结束推流并断开连接，请稍候...";
    } else if (state === "done") {
      defaultDetail = message || "直播已结束。";
    } else if (state === "failed") {
      defaultDetail = message || "推流失败。";
    } else {
      defaultDetail = "选择直播画面并填写推流地址后点击“开始直播”。";
    }
    detailEl.textContent = message || defaultDetail;
    dotEl.className = "live-dot" + ((running || stopping) ? " on" : "");
  }

  function showTargetSummary() {
    targetPathEl.textContent = targetMask ? ("推流目标：" + targetMask) : "";
  }

  function audioOptionAvailable(value) {
    if (value === "none") return true;
    if (!info || !info.hasAac) return false;
    if (value === "system") return !!info.audioSystem;
    if (value === "mic") return !!info.audioMic;
    if (value === "both") return !!info.audioMic && !!info.audioSystem;
    return false;
  }

  function updateAudioHint() {
    if (!audioEl || !audioHintEl) return;
    var value = audioEl.value || "none";
    if (!info || !info.hasAac) {
      audioHintEl.textContent = "当前 ffmpeg 未检测到 AAC 编码器，仅推流视频。";
    } else if (value === "system") {
      audioHintEl.textContent = "音频：采集系统声音（" + (info && info.systemSource ? info.systemSource : "默认监视源") + "），AAC 128 kbps。";
    } else if (value === "mic") {
      audioHintEl.textContent = "音频：采集麦克风（" + (info && info.micSource ? info.micSource : "默认输入源") + "），AAC 128 kbps。";
    } else if (value === "both") {
      audioHintEl.textContent = "音频：采集麦克风 + 系统声音并混音，AAC 128 kbps。";
    } else if (info && info.audioAvailable) {
      audioHintEl.textContent = "当前不推音频；可选择系统声音或麦克风。";
    } else {
      audioHintEl.textContent = "当前环境未检测到音频采集源（需要 PulseAudio/PipeWire），仅推流画面。";
    }
  }

  function setupAudioOptions() {
    if (!audioEl) return;
    var hasMic = !!(info && info.audioMic);
    var hasSys = !!(info && info.audioSystem);
    var hasAac = !!(info && info.hasAac);
    var opts = audioEl.options;
    for (var i = 0; i < opts.length; i++) {
      var v = opts[i].value;
      opts[i].disabled = !hasAac || ((v === "mic" || v === "both") && !hasMic) ||
        ((v === "system" || v === "both") && !hasSys);
    }
    var def = (info && info.audioDefault) || "none";
    if (!audioOptionAvailable(def)) def = "none";
    audioEl.value = def;
    updateAudioHint();
  }

  function populateCameras() {
    if (!cameraSelectEl) return;
    var list = cameras();
    cameraSelectEl.innerHTML = "";
    for (var i = 0; i < list.length; i++) {
      var opt = document.createElement("option");
      opt.value = list[i];
      opt.textContent = list[i];
      cameraSelectEl.appendChild(opt);
    }
    if (list.length > 0) {
      var keep = camera && list.indexOf(camera) >= 0 ? camera : list[0];
      cameraSelectEl.value = keep;
      camera = keep;
    } else {
      camera = "";
    }
  }

  function updateModeUI() {
    var radios = document.querySelectorAll('input[name="live-source"]');
    var noCamera = cameras().length === 0;
    for (var i = 0; i < radios.length; i++) {
      radios[i].checked = radios[i].value === source;
      radios[i].disabled = busy() || pendingRegion || (radios[i].value === "camera" && noCamera);
    }
    if (cameraRadioLabel) {
      cameraRadioLabel.title = noCamera ? "未检测到摄像头设备（/dev/video*）" : "";
    }
    cameraLineEl.style.display = source === "camera" ? "flex" : "none";
    cameraSelectEl.disabled = busy() || noCamera;

    var sw = info && info.screenWidth ? info.screenWidth : 0;
    var sh = info && info.screenHeight ? info.screenHeight : 0;
    if (source === "full") {
      regionSummaryEl.textContent = sw > 0
        ? "整个屏幕（" + sw + " × " + sh + "）"
        : (info && !info.screenOk ? "无法连接 X 显示器，屏幕画面不可用" : "整个屏幕");
    } else if (source === "region") {
      if (region) {
        regionSummaryEl.textContent = "区域（" + region.width + " × " + region.height + "）起点 (" +
          region.x + ", " + region.y + ")";
      } else {
        regionSummaryEl.textContent = "尚未选择区域，请点击“选择区域...”";
      }
    } else {
      regionSummaryEl.textContent = camera
        ? "摄像头画面（" + camera + "）"
        : "未检测到摄像头设备（/dev/video*）";
    }
    pickRegionBtn.textContent = region ? "重新选择区域..." : "选择区域...";
    pickRegionBtn.disabled = busy() || pendingRegion;
  }

  function setSelectValue(el, val) {
    if (!el || val === undefined || val === null) return;
    var s = String(val);
    for (var i = 0; i < el.options.length; i++) {
      if (el.options[i].value === s) { el.value = s; return; }
    }
  }

  function updateButtons() {
    var ready = envReady() && sourceAvailable(source) &&
      (source !== "region" || !!region) &&
      (source !== "camera" || !!camera || cameras().length > 0);
    var canStart = !busy() && !pendingRegion && ready;
    startBtn.disabled = !canStart;
    stopBtn.disabled = !((running || stopping) && !stopping);
    stopBtn.textContent = stopping ? "正在结束..." : "停止直播";
    resolutionEl.disabled = busy();
    fpsEl.disabled = busy();
    bitrateEl.disabled = busy();
    audioEl.disabled = busy();
    mouseEl.disabled = busy() || source === "camera";
    urlEl.disabled = busy();
    keyEl.disabled = busy();
    var radios = document.querySelectorAll('input[name="live-source"]');
    var noCamera = cameras().length === 0;
    for (var i = 0; i < radios.length; i++) {
      radios[i].disabled = busy() || pendingRegion || (radios[i].value === "camera" && noCamera);
    }
    pickRegionBtn.disabled = busy() || pendingRegion;
    cameraSelectEl.disabled = busy() || source !== "camera" || noCamera;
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
      OKDE.call("live.status", {}).then(applyStatus).catch(function () {});
    }, 1000);
  }

  function finishJob(state, message) {
    running = false;
    stopping = false;
    starting = false;
    if (startedAt) {
      var sec = Math.floor(Date.now() / 1000) - startedAt;
      if (sec > 0) setElapsed(sec);
    }
    clearTimers();
    setState(state, message);
    showTargetSummary();
    updateButtons();
    updateModeUI();
  }

  function applyStatus(st) {
    if (!st) return;
    if (st.active) {
      running = true;
      stopping = !!st.stopping;
      starting = false;
      currentJobId = st.jobId || currentJobId;
      startedAt = st.startedAt || Math.floor(Date.now() / 1000);
      if (st.target) targetMask = st.target;
      if (st.source === "full" || st.source === "region" || st.source === "camera") source = st.source;
      if (source === "region" && st.width > 1 && st.height > 1)
        region = { x: st.x, y: st.y, width: st.width, height: st.height };
      if (st.camera) {
        camera = st.camera;
        if (cameraSelectEl) setSelectValue(cameraSelectEl, camera);
      }
      if (st.fps) setSelectValue(fpsEl, st.fps);
      if (st.bitrate) setSelectValue(bitrateEl, st.bitrate);
      if (st.resolution) setSelectValue(resolutionEl, st.resolution);
      if (st.audio && audioOptionAvailable(st.audio)) audioEl.value = st.audio;
      mouseEl.checked = !!st.drawMouse;
      updateAudioHint();
      if (!timerHandle) startTimer();
      setElapsed(st.elapsed || 0);
      setState(st.state || (stopping ? "stopping" : "live"), st.message);
      showTargetSummary();
      updateModeUI();
      updateButtons();
      if (!pollHandle) startPoll();
    } else if (st.state === "done" || st.state === "failed") {
      var jid = st.jobId || "";
      if (jid && jid === lastFinishedJobId) return;
      lastFinishedJobId = jid || lastFinishedJobId;
      if (st.target) targetMask = st.target;
      finishJob(st.state, st.message);
    } else if (st.state === "idle" || !st.jobId) {
      setState("idle", "");
      updateButtons();
      updateModeUI();
    }
  }

  function loadInfo() {
    return OKDE.call("live.info", {}).then(function (res) {
      info = res || {};
      if (info.hasFfmpeg) {
        if (info.hasRtmp && info.hasX264) {
          ffmpegHintEl.textContent = "FFmpeg 推流就绪";
          ffmpegHintEl.className = "app-hint";
        } else {
          ffmpegHintEl.textContent = "FFmpeg 缺少推流能力";
          ffmpegHintEl.className = "app-error";
        }
      } else {
        ffmpegHintEl.textContent = "未找到 ffmpeg";
        ffmpegHintEl.className = "app-error";
      }
      if (info.screenOk) {
        screenHintEl.textContent = "屏幕：" + info.screenWidth + " × " + info.screenHeight;
      } else {
        screenHintEl.textContent = "无法连接 X 显示器";
      }
      var cams = cameras();
      cameraHintEl.textContent = cams.length ? "摄像头：" + cams[0] + (cams.length > 1 ? " 等 " + cams.length + " 个" : "") : "未检测到摄像头";

      var warns = [];
      if (!info.hasFfmpeg) warns.push("未找到 ffmpeg，无法启动直播。请安装带 libx264 与 RTMP 支持的 ffmpeg。");
      else {
        if (!info.hasRtmp) warns.push("当前 ffmpeg 未启用 RTMP 协议支持。");
        if (!info.hasX264) warns.push("当前 ffmpeg 缺少 libx264 编码器。");
        if (!info.hasAac) warns.push("当前 ffmpeg 缺少 AAC 编码器，无法推流音频。");
      }
      if (!info.screenOk && cams.length === 0)
        warns.push("无法连接 X 显示器，且未检测到摄像头，无法采集画面。");
      else if (!info.screenOk)
        warns.push("无法连接 X 显示器，屏幕画面不可用，可使用摄像头。");
      envWarningEl.style.display = warns.length ? "block" : "none";
      envWarningEl.textContent = warns.join(" ");
      populateCameras();
      setupAudioOptions();
      updateModeUI();
      updateButtons();
      return OKDE.call("live.status", {}).then(applyStatus);
    }).catch(function (err) {
      info = { hasFfmpeg: false, hasRtmp: false, hasX264: false, hasAac: false, screenOk: false, cameras: [] };
      ffmpegHintEl.textContent = "检查推流环境失败";
      ffmpegHintEl.className = "app-error";
      envWarningEl.style.display = "block";
      envWarningEl.textContent = "检查推流环境失败：" + OKDE.errorText(err);
      populateCameras();
      updateAudioHint();
      updateModeUI();
      updateButtons();
    });
  }

  function pickRegion() {
    if (busy() || pendingRegion) return;
    pendingRegion = true;
    actionHintEl.textContent = "请在全屏遮罩上拖动鼠标选择区域，按 Esc 取消";
    updateButtons();
    updateModeUI();
    OKDE.call("live.pickRegion", {}).then(function (res) {
      pendingRegion = false;
      if (res && res.canceled) {
        actionHintEl.textContent = "已取消选择区域";
      } else if (res && res.width > 1 && res.height > 1) {
        region = { x: res.x, y: res.y, width: res.width, height: res.height };
        source = "region";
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

  function startLive() {
    if (busy()) return;
    var url = (urlEl.value || "").trim();
    if (!url) {
      actionHintEl.textContent = "请填写推流地址";
      setState("idle", "请填写推流地址（例如 rtmp://live.example.com/live/）。");
      urlEl.focus();
      return;
    }
    if (source === "region" && !region) {
      actionHintEl.textContent = "请先选择直播区域";
      return;
    }
    if (source === "camera" && !camera && cameras().length === 0) {
      actionHintEl.textContent = "未检测到摄像头设备";
      return;
    }
    var params = {
      source: source,
      fps: parseInt(fpsEl.value, 10) || 30,
      drawMouse: !!mouseEl.checked,
      audio: audioEl.value || "none",
      resolution: resolutionEl.value || "1280x720",
      bitrate: parseInt(bitrateEl.value, 10) || 2500,
      url: url,
      key: keyEl.value || ""
    };
    if (source === "region") {
      params.x = region.x;
      params.y = region.y;
      params.width = region.width;
      params.height = region.height;
    } else if (source === "camera") {
      params.camera = camera || (cameraSelectEl && cameraSelectEl.value) || "";
    }
    starting = true;
    actionHintEl.textContent = "";
    setState("starting", "正在连接推流服务器...");
    updateButtons();
    updateModeUI();
    OKDE.call("live.start", params).then(function (res) {
      starting = false;
      if (!res || !res.jobId) {
        running = false;
        setState("failed", "无法开始直播");
        updateButtons();
        updateModeUI();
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
      targetMask = res.target || "";
      if (res.source === "full" || res.source === "region" || res.source === "camera") source = res.source;
      if (source === "camera" && res.camera) camera = res.camera;
      setElapsed(0);
      setState("live", "正在推流...");
      showTargetSummary();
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

  function stopLive() {
    if (!(running || stopping) || stopping) return;
    stopping = true;
    setState("stopping", "正在结束直播...");
    updateButtons();
    OKDE.call("live.stop", {}).then(function (res) {
      if (!res || !res.stopping) {
        OKDE.call("live.status", {}).then(applyStatus).catch(function () {});
      }
    }).catch(function (err) {
      stopping = false;
      actionHintEl.textContent = "停止失败：" + OKDE.errorText(err);
      setState("failed", "停止失败：" + OKDE.errorText(err));
      updateButtons();
    });
  }

  function onLiveEvent(p) {
    if (!p || !p.state) return;
    if (p.jobId && currentJobId && p.jobId !== currentJobId) return;
    if (p.target) targetMask = p.target;
    if (p.state === "live" || p.state === "starting") {
      if (!running && !starting) OKDE.call("live.status", {}).then(applyStatus).catch(function () {});
      return;
    }
    if (p.state === "stopping") {
      stopping = true;
      setState("stopping", p.message || "正在结束直播...");
      updateButtons();
      return;
    }
    if (p.state === "done" || p.state === "failed") {
      lastFinishedJobId = p.jobId || currentJobId;
      finishJob(p.state, p.message);
    }
  }

  function bindEvents() {
    pickRegionBtn.addEventListener("click", pickRegion);
    startBtn.addEventListener("click", startLive);
    stopBtn.addEventListener("click", stopLive);
    audioEl.addEventListener("change", function () { updateAudioHint(); updateButtons(); });
    mouseEl.addEventListener("change", updateButtons);
    urlEl.addEventListener("input", function () { actionHintEl.textContent = ""; });
    keyEl.addEventListener("input", function () { actionHintEl.textContent = ""; });
    cameraSelectEl.addEventListener("change", function () {
      camera = cameraSelectEl.value || "";
      updateModeUI();
      updateButtons();
    });
    var radios = document.querySelectorAll('input[name="live-source"]');
    for (var i = 0; i < radios.length; i++) {
      (function (r) {
        r.addEventListener("change", function () {
          if (!r.checked) return;
          source = r.value;
          if (source === "camera" && !camera) {
            camera = (cameraSelectEl && cameraSelectEl.value) || "";
          }
          if (source === "region" && !region)
            actionHintEl.textContent = "请点击“选择区域...”框选要直播的画面";
          else
            actionHintEl.textContent = "";
          updateModeUI();
          updateButtons();
        });
      })(radios[i]);
    }
    closeBtn.addEventListener("click", function () {
      if (busy()) {
        OKDE.call("live.stop", {}).catch(function () {});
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
    OKDE.on("live.event", onLiveEvent);
    loadInfo();
  }

  init();
})();