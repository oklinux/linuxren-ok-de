(function () {
  "use strict";

  var M = window.OKDE_MEDIA;
  var video = document.getElementById("video");
  var placeholder = document.getElementById("placeholder");
  var playBtn = document.getElementById("play-btn");
  var timeEl = document.getElementById("time");
  var seekEl = document.getElementById("seek");
  var speedEl = document.getElementById("speed");
  var volumeEl = document.getElementById("volume");
  var subToggle = document.getElementById("sub-toggle");
  var subInfo = document.getElementById("subtitle-info");
  var statusEl = document.getElementById("status");
  var titleEl = document.getElementById("win-title");
  var overlay = document.getElementById("overlay");
  var dialogTitle = document.getElementById("dialog-title");
  var dialogList = document.getElementById("dialog-list");
  var dialogPath = document.getElementById("dialog-path");
  var dialogHint = document.getElementById("dialog-hint");

  function safePlay(el) {
    try {
      var p = el.play();
      if (p && p.catch) p.catch(function (err) { setStatus("无法播放: " + (err.message || err), true); });
    } catch (e) { setStatus("无法播放: " + (e.message || e), true); }
  }

  var currentPath = "";
  var currentSubUrl = "";
  var currentSubPath = "";
  var subtitleOn = true;
  var dialogMode = "video";
  var dialogDir = "";
  var homePath = "";
  var entries = [];
  var dragging = false;
  var lastVolume = 0.8;
  var speeds = [0.5, 0.75, 1, 1.25, 1.5, 2];

  function setStatus(msg, isErr) {
    statusEl.textContent = msg || "";
    statusEl.className = isErr ? "app-error" : "app-hint";
    statusEl.title = msg || "";
  }

  function setTitle() {
    titleEl.textContent = (currentPath ? M.basename(currentPath) : "未打开视频") + " — 视频播放器";
  }

  function updateTime() {
    var dur = isFinite(video.duration) ? video.duration : 0;
    var cur = isFinite(video.currentTime) ? video.currentTime : 0;
    timeEl.textContent = M.formatTime(cur) + " / " + M.formatTime(dur);
    if (!dragging && dur > 0) seekEl.value = String(Math.round(cur / dur * 1000));
  }

  function updatePlayBtn() {
    playBtn.textContent = video.paused ? "播放" : "暂停";
  }

  function applySubtitleMode() {
    subToggle.textContent = "字幕：" + (subtitleOn && currentSubUrl ? "开" : "关");
    var tracks = video.textTracks;
    if (tracks) {
      for (var i = 0; i < tracks.length; i++) {
        try { tracks[i].mode = (subtitleOn && currentSubUrl) ? "showing" : "hidden"; } catch (e) {}
      }
    }
  }

  function clearSubtitle() {
    currentSubUrl = "";
    currentSubPath = "";
    var old = video.querySelectorAll("track");
    for (var i = 0; i < old.length; i++) old[i].parentNode.removeChild(old[i]);
    subInfo.textContent = "未加载字幕";
    applySubtitleMode();
  }

  function loadSubtitle(path) {
    setStatus("正在加载字幕...");
    return OKDE.call("files.readText", { path: path }).then(function (res) {
      var text = res.content || "";
      var ext = M.extOf(path);
      currentSubUrl = M.subtitleDataUrl(text, ext);
      currentSubPath = path;
      var old = video.querySelectorAll("track");
      for (var i = 0; i < old.length; i++) old[i].parentNode.removeChild(old[i]);
      var track = document.createElement("track");
      track.kind = "subtitles";
      track.label = M.basename(path);
      track.srclang = "zh";
      track.src = currentSubUrl;
      track.default = true;
      video.appendChild(track);
      subtitleOn = true;
      subInfo.textContent = M.basename(path);
      subInfo.title = path;
      applySubtitleMode();
      setTimeout(applySubtitleMode, 150);
      setStatus("字幕已加载");
    }).catch(function (err) {
      setStatus("加载字幕失败: " + OKDE.errorText(err), true);
    });
  }

  function tryAutoSubtitle(videoPath) {
    var base = videoPath.replace(/\.[^./]+$/, "");
    var candidates = [base + ".srt", base + ".vtt"];
    function next(i) {
      if (i >= candidates.length) return Promise.resolve();
      var p = candidates[i];
      return OKDE.call("files.stat", { path: p }).then(function () {
        return loadSubtitle(p);
      }).catch(function () {
        return next(i + 1);
      });
    }
    return next(0);
  }

  function loadVideo(path) {
    if (!path) return;
    currentPath = path;
    clearSubtitle();
    placeholder.style.display = "none";
    setStatus("正在加载视频...");
    video.src = M.pathToFileUrl(path);
    video.playbackRate = Number(speedEl.value) || 1;
    video.volume = Number(volumeEl.value) / 100;
    setTitle();
    saveState();
    try { video.load(); } catch (e) {}
    safePlay(video);
  }

  function saveState() {
    OKDE.call("appdata.save", {
      app: "video",
      data: {
        lastPath: currentPath,
        lastDir: currentPath ? M.dirname(currentPath) : lastDir,
        volume: Number(volumeEl.value) / 100,
        speed: Number(speedEl.value) || 1
      }
    }).catch(function () {});
  }

  var lastDir = "";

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
        else {
          var p = e.path;
          closeDialog();
          if (dialogMode === "video") loadVideo(p);
          else loadSubtitle(p);
        }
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
        if (e.kind === "directory") return true;
        if (e.kind !== "file") return false;
        var ext = M.extOf(e.name);
        if (dialogMode === "video") return M.isVideo(ext) || M.isAudio(ext);
        return M.isSubtitle(ext);
      });
      renderDialogList();
      dialogHint.textContent = dialogMode === "video"
        ? "双击目录进入，双击视频文件播放"
        : "双击目录进入，双击 .srt / .vtt 文件加载字幕";
    }).catch(function (err) {
      dialogHint.textContent = "读取目录失败: " + OKDE.errorText(err);
    });
  }

  function openDialog(mode) {
    dialogMode = mode;
    dialogTitle.textContent = mode === "video" ? "打开视频" : "加载字幕";
    overlay.style.display = "flex";
    dialogHint.textContent = "";
    loadDialogDir(currentPath ? M.dirname(currentPath) : (dialogDir || homePath || ""));
  }

  function closeDialog() { overlay.style.display = "none"; }

  function togglePlay() {
    if (!currentPath) { openDialog("video"); return; }
    if (video.paused) {
      var p = video.play();
      if (p && p.catch) p.catch(function (err) { setStatus("无法播放: " + (err.message || err), true); });
    } else video.pause();
  }

  function setSpeed(v) {
    var best = 1;
    var bestDiff = 999;
    speeds.forEach(function (s) {
      if (Math.abs(s - v) < bestDiff) { bestDiff = Math.abs(s - v); best = s; }
    });
    speedEl.value = String(best);
    video.playbackRate = best;
    saveState();
  }

  function fullscreen() {
    try {
      if (document.fullscreenElement) { document.exitFullscreen(); return; }
      if (video.webkitEnterFullscreen) { video.webkitEnterFullscreen(); return; }
      var box = document.getElementById("screen");
      if (box.requestFullscreen) box.requestFullscreen();
      else if (box.webkitRequestFullScreen) box.webkitRequestFullScreen();
      else if (box.mozRequestFullScreen) box.mozRequestFullScreen();
    } catch (e) {
      setStatus("当前环境不支持全屏", true);
    }
  }

  playBtn.addEventListener("click", togglePlay);
  video.addEventListener("click", togglePlay);
  video.addEventListener("play", updatePlayBtn);
  video.addEventListener("pause", updatePlayBtn);
  video.addEventListener("timeupdate", updateTime);
  video.addEventListener("durationchange", updateTime);
  video.addEventListener("loadedmetadata", function () {
    setStatus("时长 " + M.formatTime(video.duration) + "，分辨率 " + video.videoWidth + "×" + video.videoHeight);
    updateTime();
  });
  video.addEventListener("error", function () {
    var code = video.error ? video.error.code : 0;
    var msg = "视频加载或解码失败";
    if (code === 2) msg = "网络/文件读取错误";
    else if (code === 3) msg = "视频解码失败";
    else if (code === 4) msg = "不支持的视频格式或编码";
    setStatus(msg + "（错误码 " + code + "）", true);
  });
  seekEl.addEventListener("input", function () {
    dragging = true;
    var dur = isFinite(video.duration) ? video.duration : 0;
    var cur = dur * Number(seekEl.value) / 1000;
    timeEl.textContent = M.formatTime(cur) + " / " + M.formatTime(dur);
  });
  seekEl.addEventListener("change", function () {
    dragging = false;
    var dur = isFinite(video.duration) ? video.duration : 0;
    if (dur > 0) video.currentTime = dur * Number(seekEl.value) / 1000;
  });
  speedEl.addEventListener("change", function () { setSpeed(Number(speedEl.value)); });
  document.getElementById("speed-dec").addEventListener("click", function () { setSpeed((Number(speedEl.value) || 1) - 0.25); });
  document.getElementById("speed-inc").addEventListener("click", function () { setSpeed((Number(speedEl.value) || 1) + 0.25); });
  subToggle.addEventListener("click", function () {
    if (!currentSubUrl) { openDialog("subtitle"); return; }
    subtitleOn = !subtitleOn;
    applySubtitleMode();
  });
  volumeEl.addEventListener("input", function () {
    var v = Number(volumeEl.value) / 100;
    video.volume = v;
    if (v > 0) lastVolume = v;
    saveState();
  });
  document.getElementById("vol-dec").addEventListener("click", function () {
    volumeEl.value = String(Math.max(0, Number(volumeEl.value) - 10));
    volumeEl.dispatchEvent(new Event("input"));
  });
  document.getElementById("vol-inc").addEventListener("click", function () {
    volumeEl.value = String(Math.min(100, Number(volumeEl.value) + 10));
    volumeEl.dispatchEvent(new Event("input"));
  });
  document.getElementById("fullscreen-btn").addEventListener("click", fullscreen);
  document.getElementById("btn-open").addEventListener("click", function () { openDialog("video"); });
  document.getElementById("btn-sub").addEventListener("click", function () { openDialog("subtitle"); });
  document.getElementById("dialog-close").addEventListener("click", closeDialog);
  document.getElementById("dialog-up").addEventListener("click", function () { loadDialogDir(M.dirname(dialogDir)); });
  document.getElementById("dialog-home").addEventListener("click", function () { loadDialogDir(homePath || ""); });
  document.getElementById("dialog-go").addEventListener("click", function () {
    if (dialogPath.value.trim()) loadDialogDir(dialogPath.value.trim());
  });
  dialogPath.addEventListener("keydown", function (ev) {
    if (ev.key === "Enter") loadDialogDir(dialogPath.value.trim());
  });
  document.getElementById("close-win").addEventListener("click", function () {
    OKDE.call("shell.requestClose", {}).catch(function () {});
  });
  document.addEventListener("keydown", function (ev) {
    if (ev.key === "Escape") {
      if (overlay.style.display === "flex") closeDialog();
      else OKDE.call("shell.requestClose", {}).catch(function () {});
      return;
    }
    if (ev.target && /INPUT|SELECT|TEXTAREA/.test(ev.target.tagName)) return;
    if (ev.key === " " || ev.code === "Space") { ev.preventDefault(); togglePlay(); }
    else if (ev.key === "ArrowRight") { ev.preventDefault(); video.currentTime = Math.min((video.currentTime || 0) + 5, video.duration || 0); }
    else if (ev.key === "ArrowLeft") { ev.preventDefault(); video.currentTime = Math.max(0, (video.currentTime || 0) - 5); }
    else if (ev.key === "f" || ev.key === "F") fullscreen();
    else if ((ev.ctrlKey || ev.metaKey) && ev.key && ev.key.toLowerCase() === "o") { ev.preventDefault(); openDialog("video"); }
  });

  setTitle();
  updatePlayBtn();
  applySubtitleMode();
  OKDE.ready.then(function () {
    return Promise.all([
      OKDE.call("appdata.load", { app: "video" }),
      OKDE.call("app.info").catch(function () { return {}; })
    ]);
  }).then(function (res) {
    var data = (res[0] && res[0].data && typeof res[0].data === "object") ? res[0].data : {};
    lastDir = data.lastDir || "";
    if (typeof data.volume === "number") {
      volumeEl.value = String(Math.round(Math.max(0, Math.min(1, data.volume)) * 100));
      lastVolume = data.volume;
    }
    if (typeof data.speed === "number") setSpeed(data.speed);
    video.volume = Number(volumeEl.value) / 100;
    var args = (res[1] && res[1].args) || [];
    var videoArg = args.filter(function (a) { return a && a.charAt(0) !== "-"; });
    if (videoArg.length) {
      var first = videoArg[0];
      if (M.isSubtitle(M.extOf(first))) {
        loadSubtitle(first);
      } else {
        loadVideo(first);
        if (videoArg.length > 1 && M.isSubtitle(M.extOf(videoArg[1]))) loadSubtitle(videoArg[1]);
        else tryAutoSubtitle(first);
      }
    } else {
      setStatus("支持 HTML5 可解码的本地视频");
    }
  }).catch(function (err) {
    setStatus("原生桥未就绪: " + OKDE.errorText(err), true);
  });
})();