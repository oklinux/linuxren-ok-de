(function () {
  "use strict";

  var M = window.OKDE_MEDIA;
  var audio = document.getElementById("audio");
  var playlistEl = document.getElementById("playlist");
  var trackCountEl = document.getElementById("track-count");
  var nowTitle = document.getElementById("now-title");
  var nowPath = document.getElementById("now-path");
  var curTimeEl = document.getElementById("cur-time");
  var durTimeEl = document.getElementById("dur-time");
  var seekEl = document.getElementById("seek");
  var playBtn = document.getElementById("play-btn");
  var disc = document.getElementById("disc");
  var volumeEl = document.getElementById("volume");
  var repeatEl = document.getElementById("repeat-one");
  var shuffleEl = document.getElementById("shuffle");
  var statusEl = document.getElementById("status");
  var titleEl = document.getElementById("win-title");
  var overlay = document.getElementById("overlay");
  var dialogTitle = document.getElementById("dialog-title");
  var dialogList = document.getElementById("dialog-list");
  var dialogPath = document.getElementById("dialog-path");
  var dialogHint = document.getElementById("dialog-hint");
  var addDirBtn = document.getElementById("dialog-add-dir");

  function safePlay(el) {
    try {
      var p = el.play();
      if (p && p.catch) p.catch(function (err) { setStatus("无法播放: " + (err.message || err), true); });
    } catch (e) { setStatus("无法播放: " + (e.message || e), true); }
  }

  var tracks = [];
  var currentIndex = -1;
  var dialogMode = "files";
  var dialogDir = "";
  var homePath = "";
  var entries = [];
  var draggingSeek = false;
  var history = [];

  function setStatus(msg, isError) {
    statusEl.textContent = msg || "";
    statusEl.className = isError ? "app-error" : "app-hint";
    statusEl.title = msg || "";
  }

  function saveState() {
    OKDE.call("appdata.save", {
      app: "music",
      data: {
        tracks: tracks,
        currentIndex: currentIndex,
        volume: Number(volumeEl.value) / 100,
        repeatOne: !!repeatEl.checked,
        shuffle: !!shuffleEl.checked
      }
    }).catch(function () {});
  }

  function renderPlaylist() {
    playlistEl.innerHTML = "";
    trackCountEl.textContent = tracks.length + " 首";
    if (!tracks.length) {
      playlistEl.innerHTML = '<div class="app-empty" style="padding:18px;">播放列表为空<br>添加本地音乐文件或打开 M3U</div>';
      return;
    }
    tracks.forEach(function (t, i) {
      var row = document.createElement("div");
      row.className = "track" + (i === currentIndex ? " active" : "");
      var idx = document.createElement("span");
      idx.className = "idx";
      idx.textContent = i === currentIndex ? "▶" : String(i + 1);
      row.appendChild(idx);
      var name = document.createElement("span");
      name.className = "tname";
      name.textContent = t.name || M.basename(t.path);
      name.title = t.path;
      row.appendChild(name);
      var x = document.createElement("span");
      x.className = "tx";
      x.textContent = "×";
      x.title = "从播放列表移除";
      x.addEventListener("click", function (ev) {
        ev.stopPropagation();
        removeTrack(i);
      });
      row.appendChild(x);
      row.addEventListener("click", function () { selectIndex(i, false); });
      row.addEventListener("dblclick", function () { selectIndex(i, true); });
      playlistEl.appendChild(row);
    });
  }

  function setNowPlaying() {
    var t = tracks[currentIndex];
    if (!t) {
      nowTitle.textContent = "还没有选择音乐";
      nowPath.textContent = "";
      titleEl.textContent = "音乐播放器";
      disc.classList.remove("playing");
      playBtn.textContent = "播放";
      return;
    }
    nowTitle.textContent = t.name || M.basename(t.path);
    nowPath.textContent = t.path;
    titleEl.textContent = (t.name || M.basename(t.path)) + " — 音乐播放器";
    playBtn.textContent = audio.paused ? "播放" : "暂停";
  }

  function updateTime() {
    var dur = isFinite(audio.duration) ? audio.duration : 0;
    var cur = isFinite(audio.currentTime) ? audio.currentTime : 0;
    curTimeEl.textContent = M.formatTime(cur);
    durTimeEl.textContent = M.formatTime(dur);
    if (!draggingSeek && dur > 0) seekEl.value = String(Math.round(cur / dur * 1000));
  }

  function selectIndex(i, autoplay) {
    if (i < 0 || i >= tracks.length) return;
    currentIndex = i;
    var t = tracks[i];
    audio.src = M.pathToFileUrl(t.path);
    audio.load();
    renderPlaylist();
    setNowPlaying();
    saveState();
    if (autoplay) {
      var p = audio.play();
      if (p && p.catch) p.catch(function (err) { setStatus("无法播放: " + (err.message || err), true); });
    }
  }

  function addTracks(list, playFirst) {
    var added = 0;
    list.forEach(function (item) {
      var path = typeof item === "string" ? item : item.path;
      if (!path) return;
      var exists = tracks.some(function (t) { return t.path === path; });
      if (exists) return;
      tracks.push({ path: path, name: M.basename(path) });
      added++;
    });
    renderPlaylist();
    saveState();
    if (added) setStatus("已添加 " + added + " 首音乐");
    else setStatus("列表里已经有这些音乐了");
    if (playFirst && tracks.length) {
      var idx = currentIndex >= 0 ? currentIndex : 0;
      if (currentIndex < 0) selectIndex(0, true);
    }
  }

  function removeTrack(i) {
    if (i < 0 || i >= tracks.length) return;
    var wasCurrent = i === currentIndex;
    tracks.splice(i, 1);
    if (wasCurrent) {
      audio.pause();
      audio.removeAttribute("src");
      currentIndex = -1;
      if (tracks.length) {
        var nextIdx = Math.min(i, tracks.length - 1);
        currentIndex = nextIdx;
        audio.src = M.pathToFileUrl(tracks[nextIdx].path);
      }
    } else if (i < currentIndex) currentIndex--;
    renderPlaylist();
    setNowPlaying();
    saveState();
  }

  function togglePlay() {
    if (!tracks.length) { openDialog("files"); return; }
    if (currentIndex < 0) { selectIndex(0, true); return; }
    if (audio.paused) {
      var p = audio.play();
      if (p && p.catch) p.catch(function (err) { setStatus("无法播放: " + (err.message || err), true); });
    } else audio.pause();
  }

  function nextTrack(manual) {
    if (!tracks.length) return;
    if (!manual && repeatEl.checked) {
      audio.currentTime = 0;
      safePlay(audio);
      return;
    }
    var next;
    if (shuffleEl.checked && tracks.length > 1) {
      do { next = Math.floor(Math.random() * tracks.length); } while (next === currentIndex);
    } else {
      next = (currentIndex + 1 + tracks.length) % tracks.length;
    }
    selectIndex(next, true);
  }

  function prevTrack() {
    if (!tracks.length) return;
    if (audio.currentTime > 3) { audio.currentTime = 0; return; }
    if (history.length) {
      var h = history.pop();
      if (h >= 0 && h < tracks.length) { selectIndex(h, true); return; }
    }
    selectIndex((currentIndex - 1 + tracks.length) % tracks.length, true);
  }

  function renderDialogList() {
    dialogList.innerHTML = "";
    var shown = entries.filter(function (e) {
      if (e.kind === "directory") return true;
      if (e.kind !== "file") return false;
      var ext = M.extOf(e.name);
      if (dialogMode === "m3u") return ext === "m3u" || ext === "m3u8";
      if (dialogMode === "folder") return false;
      return M.isAudio(ext);
    });
    if (!shown.length) {
      dialogList.innerHTML = '<div class="app-empty">这个文件夹里没有匹配的项目</div>';
      return;
    }
    shown.forEach(function (e) {
      var d = document.createElement("div");
      d.className = "ditem";
      d.textContent = (e.kind === "directory" ? "[目录] " : "      ") + e.name +
        (e.kind === "directory" ? "" : "  (" + OKDE.formatSize(e.size) + ")");
      d.addEventListener("dblclick", function () {
        if (e.kind === "directory") loadDialogDir(e.path);
        else if (dialogMode === "m3u") { closeDialog(); openM3U(e.path); }
        else { closeDialog(); addTracks([{ path: e.path, name: e.name }], true); }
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
      entries = res.entries || [];
      renderDialogList();
      if (dialogMode === "m3u") dialogHint.textContent = "双击 .m3u 文件导入播放列表";
      else if (dialogMode === "folder") dialogHint.textContent = "进入目标文件夹后点击“添加当前文件夹全部音乐”";
      else dialogHint.textContent = "双击音乐文件添加，双击目录进入";
    }).catch(function (err) {
      dialogHint.textContent = "读取目录失败: " + OKDE.errorText(err);
    });
  }

  function openDialog(mode) {
    dialogMode = mode;
    dialogTitle.textContent = mode === "m3u" ? "打开 M3U 播放列表" : (mode === "folder" ? "添加文件夹" : "添加音乐文件");
    addDirBtn.style.display = mode === "folder" ? "" : "none";
    overlay.style.display = "flex";
    dialogHint.textContent = "";
    loadDialogDir(dialogDir || homePath || "");
  }

  function closeDialog() { overlay.style.display = "none"; }

  function addCurrentFolder() {
    var list = entries.filter(function (e) {
      return e.kind === "file" && M.isAudio(M.extOf(e.name));
    }).map(function (e) { return { path: e.path, name: e.name }; });
    if (!list.length) { dialogHint.textContent = "当前文件夹没有音频文件"; return; }
    closeDialog();
    addTracks(list, true);
  }

  function openM3U(path) {
    setStatus("正在读取 M3U...");
    return OKDE.call("files.readText", { path: path }).then(function (res) {
      var parsed = M.parseM3U(res.content || "", M.dirname(path));
      if (!parsed.length) { setStatus("M3U 中没有可用的音频条目", true); return; }
      tracks = [];
      currentIndex = -1;
      parsed.forEach(function (t) {
        if (!tracks.some(function (x) { return x.path === t.path; })) tracks.push(t);
      });
      renderPlaylist();
      saveState();
      setStatus("已导入播放列表：" + tracks.length + " 首");
      if (tracks.length) selectIndex(0, false);
    }).catch(function (err) {
      setStatus("读取 M3U 失败: " + OKDE.errorText(err), true);
    });
  }

  function saveM3U() {
    if (!tracks.length) { setStatus("播放列表为空，无法保存", true); return; }
    var dir = homePath || "";
    if (!dir) { setStatus("尚未确定主目录，请先打开一次文件选择器", true); return; }
    var path = M.joinPath(dir, "ok-de-playlist.m3u");
    OKDE.call("files.writeText", { path: path, content: M.buildM3U(tracks) }).then(function (res) {
      setStatus("已保存播放列表: " + (res.path || path));
    }).catch(function (err) {
      setStatus("保存 M3U 失败: " + OKDE.errorText(err), true);
    });
  }

  audio.addEventListener("play", function () {
    playBtn.textContent = "暂停";
    disc.classList.add("playing");
  });
  audio.addEventListener("pause", function () {
    playBtn.textContent = "播放";
    disc.classList.remove("playing");
  });
  audio.addEventListener("timeupdate", updateTime);
  audio.addEventListener("durationchange", updateTime);
  audio.addEventListener("ended", function () {
    if (repeatEl.checked) {
      audio.currentTime = 0;
      safePlay(audio);
    } else nextTrack(false);
  });
  audio.addEventListener("error", function () {
    var code = audio.error ? audio.error.code : 0;
    setStatus("音频解码失败（错误码 " + code + "）", true);
  });
  seekEl.addEventListener("input", function () {
    draggingSeek = true;
    var dur = isFinite(audio.duration) ? audio.duration : 0;
    curTimeEl.textContent = M.formatTime(dur * Number(seekEl.value) / 1000);
  });
  seekEl.addEventListener("change", function () {
    draggingSeek = false;
    if (isFinite(audio.duration) && audio.duration > 0)
      audio.currentTime = audio.duration * Number(seekEl.value) / 1000;
  });
  playBtn.addEventListener("click", togglePlay);
  document.getElementById("prev-btn").addEventListener("click", prevTrack);
  document.getElementById("next-btn").addEventListener("click", function () { nextTrack(true); });
  volumeEl.addEventListener("input", function () {
    audio.volume = Number(volumeEl.value) / 100;
    saveState();
  });
  repeatEl.addEventListener("change", saveState);
  shuffleEl.addEventListener("change", saveState);
  document.getElementById("btn-add-files").addEventListener("click", function () { openDialog("files"); });
  document.getElementById("btn-add-folder").addEventListener("click", function () { openDialog("folder"); });
  document.getElementById("btn-open-m3u").addEventListener("click", function () { openDialog("m3u"); });
  document.getElementById("btn-save-m3u").addEventListener("click", saveM3U);
  document.getElementById("dialog-close").addEventListener("click", closeDialog);
  document.getElementById("dialog-up").addEventListener("click", function () { loadDialogDir(M.dirname(dialogDir)); });
  document.getElementById("dialog-home").addEventListener("click", function () { loadDialogDir(homePath || ""); });
  document.getElementById("dialog-go").addEventListener("click", function () {
    if (dialogPath.value.trim()) loadDialogDir(dialogPath.value.trim());
  });
  dialogPath.addEventListener("keydown", function (ev) {
    if (ev.key === "Enter") loadDialogDir(dialogPath.value.trim());
  });
  addDirBtn.addEventListener("click", addCurrentFolder);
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
    else if (ev.key === "ArrowRight") { ev.preventDefault(); audio.currentTime = Math.min((audio.currentTime || 0) + 5, audio.duration || 0); }
    else if (ev.key === "ArrowLeft") { ev.preventDefault(); audio.currentTime = Math.max(0, (audio.currentTime || 0) - 5); }
    else if (ev.key === "n" || ev.key === "N") nextTrack(true);
    else if (ev.key === "p" || ev.key === "P") prevTrack();
  });

  renderPlaylist();
  setNowPlaying();

  OKDE.ready.then(function () {
    return Promise.all([
      OKDE.call("appdata.load", { app: "music" }),
      OKDE.call("app.info").catch(function () { return {}; }),
      OKDE.call("files.list", { showHidden: false }).catch(function () { return {}; })
    ]);
  }).then(function (res) {
    var data = (res[0] && res[0].data && typeof res[0].data === "object") ? res[0].data : {};
    homePath = (res[2] && res[2].path) || "";
    dialogDir = homePath;
    if (Array.isArray(data.tracks)) {
      tracks = data.tracks.filter(function (t) { return t && t.path; }).map(function (t) {
        return { path: t.path, name: t.name || M.basename(t.path) };
      });
    }
    if (typeof data.volume === "number") volumeEl.value = String(Math.round(Math.max(0, Math.min(1, data.volume)) * 100));
    repeatEl.checked = !!data.repeatOne;
    shuffleEl.checked = !!data.shuffle;
    audio.volume = Number(volumeEl.value) / 100;
    if (typeof data.currentIndex === "number" && data.currentIndex >= 0 && data.currentIndex < tracks.length) {
      currentIndex = data.currentIndex;
      audio.src = M.pathToFileUrl(tracks[currentIndex].path);
    }
    renderPlaylist();
    setNowPlaying();

    var args = ((res[1] && res[1].args) || []).filter(function (a) { return a && a.charAt(0) !== "-"; });
    if (args.length) {
      if (M.extOf(args[0]) === "m3u" || M.extOf(args[0]) === "m3u8") return openM3U(args[0]);
      var list = args.filter(function (a) { return M.extOf(a) !== "m3u" && M.extOf(a) !== "m3u8"; });
      addTracks(list, true);
      if (list.length) selectIndex(tracks.length - 1, true);
    }
  }).catch(function (err) {
    setStatus("原生桥未就绪: " + OKDE.errorText(err), true);
  });
})();