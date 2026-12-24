(function () {
  "use strict";
  var BPM = 120, BEAT = 60 / BPM, LOOP_BEATS = 8, LOOP_DUR = BEAT * LOOP_BEATS;
  var TARGET = 100;
  var statusEl = document.getElementById("status"), scoreEl = document.getElementById("score");
  var comboEl = document.getElementById("combo"), mixStatus = document.getElementById("mixStatus");
  var meterFill = document.getElementById("meterFill"), vuL = document.getElementById("vuL"), vuR = document.getElementById("vuR");
  var xfaderEl = document.getElementById("xfader"), masterEl = document.getElementById("master");
  var winLayer = document.getElementById("winLayer"), winText = document.getElementById("winText");
  var btnStart = document.getElementById("btn-start"), btnSync = document.getElementById("btn-sync"), btnReset = document.getElementById("btn-reset");
  var deckA = { id: "A", el: document.getElementById("deckA"), btn: document.getElementById("playA"), source: null, gain: null, buffer: null, playing: false, startTime: 0 },
      deckB = { id: "B", el: document.getElementById("deckB"), btn: document.getElementById("playB"), source: null, gain: null, buffer: null, playing: false, startTime: 0 };
  var ctx = null, masterGain = null, audioOk = true, samples = {};
  var score = 0, combo = 0, gameOver = false, lastBeatScored = -1, tickRaf = 0, scratchNoiseUntil = 0;
  var keyMap = { a: "A0", s: "A1", d: "A2", f: "A3", g: "B0", h: "B1", j: "B2", k: "B3" };
  var SAMPLE_KINDS = ["kick", "snare", "hihat", "clap"];

  function nowSec() { return ctx ? ctx.currentTime : performance.now() / 1000; }
  function xfVal() { return parseInt(xfaderEl.value, 10) / 100; }
  function strHashNoop() {}

  function addTone(data, sr, t0, dur, f0, f1, amp, kind, decay) {
    var start = Math.floor(t0 * sr), len = Math.floor(dur * sr), phase = 0;
    for (var i = 0; i < len; i++) {
      var idx = start + i;
      if (idx >= data.length) break;
      var t = i / sr, f = f0 + (f1 - f0) * (i / len);
      phase += 2 * Math.PI * f / sr;
      var env = Math.exp(-t * decay) * Math.min(1, t / 0.004);
      var w;
      if (kind === "square") w = Math.sin(phase) >= 0 ? 1 : -1;
      else if (kind === "saw") w = 2 * ((phase / (2 * Math.PI)) % 1) - 1;
      else if (kind === "rich") w = 0.62 * Math.sin(phase) + 0.26 * Math.sin(2 * phase + 0.3) + 0.12 * Math.sin(3 * phase);
      else w = Math.sin(phase);
      if (idx >= 0) data[idx] += w * env * amp;
    }
  }
  function addNoise(data, sr, t0, dur, amp, decay) {
    var start = Math.floor(t0 * sr), len = Math.floor(dur * sr);
    for (var i = 0; i < len; i++) {
      var idx = start + i;
      if (idx >= data.length) break;
      var t = i / sr;
      if (idx >= 0) data[idx] += (Math.random() * 2 - 1) * Math.exp(-t * decay) * amp;
    }
  }
  function addKick(data, sr, t0, amp) {
    addTone(data, sr, t0, 0.28, 155, 42, amp, "sine", 15);
  }
  function addSnare(data, sr, t0, amp) {
    addNoise(data, sr, t0, 0.16, amp, 24);
    addTone(data, sr, t0, 0.12, 190, 140, amp * 0.45, "sine", 26);
  }
  function addHat(data, sr, t0, amp) {
    addNoise(data, sr, t0, 0.055, amp, 70);
  }
  function addClap(data, sr, t0, amp) {
    addNoise(data, sr, t0, 0.16, amp * 0.7, 26);
    addNoise(data, sr, t0 + 0.018, 0.14, amp * 0.6, 30);
    addNoise(data, sr, t0 + 0.04, 0.12, amp * 0.45, 36);
  }
  function makeOneShots(sr) {
    var out = {};
    SAMPLE_KINDS.forEach(function (kind) {
      var dur = kind === "hihat" ? 0.08 : 0.32;
      var buf = ctx.createBuffer(1, Math.floor(sr * dur), sr);
      var d = buf.getChannelData(0);
      if (kind === "kick") addKick(d, sr, 0, 0.95);
      else if (kind === "snare") addSnare(d, sr, 0, 0.85);
      else if (kind === "hihat") addHat(d, sr, 0, 0.55);
      else addClap(d, sr, 0, 0.8);
      out[kind] = buf;
    });
    return out;
  }
  function makeDeckBuffer(which, sr) {
    var dur = LOOP_DUR;
    var buf = ctx.createBuffer(1, Math.floor(sr * dur), sr);
    var d = buf.getChannelData(0);
    var b, gb, t;
    if (which === "A") {
      for (b = 0; b < 2; b++) {
        for (var q = 0; q < 4; q++) {
          gb = b * 4 + q; t = gb * BEAT;
          addKick(d, sr, t, 0.82);
          addHat(d, sr, t + BEAT * 0.5, 0.17);
          if (q === 1 || q === 3) addClap(d, sr, t, 0.36);
        }
        addTone(d, sr, b * 4 * BEAT, 1.85, 220, 220, 0.09, "sine", 0.7);
        addTone(d, sr, b * 4 * BEAT, 1.85, 261.63, 261.63, 0.075, "sine", 0.7);
        addTone(d, sr, b * 4 * BEAT, 1.85, 329.63, 329.63, 0.065, "sine", 0.7);
      }
      var bassA = [55, 55, 65.41, 73.42, 55, 55, 82.41, 73.42];
      for (var i = 0; i < 8; i++) {
        addTone(d, sr, i * BEAT, BEAT * 0.46, bassA[i], bassA[i], 0.32, "rich", 4.2);
        addTone(d, sr, i * BEAT + 0.002, BEAT * 0.4, bassA[i] * 2, bassA[i] * 2, 0.07, "square", 5);
      }
    } else {
      var kickSteps = [0, 1.5, 2.5, 3.5, 4, 5.5, 6.5, 7.5];
      kickSteps.forEach(function (st) { addKick(d, sr, st * BEAT, 0.72); });
      [1, 3, 5, 7].forEach(function (st) { addSnare(d, sr, st * BEAT, 0.34); });
      for (var h = 0; h < 16; h++) {
        addHat(d, sr, h * BEAT * 0.5, h % 2 ? 0.2 : 0.1);
      }
      var bassB = [82.41, 82.41, 98, 123.47, 73.42, 73.42, 110, 98];
      for (var j = 0; j < 8; j++) {
        addTone(d, sr, j * BEAT, BEAT * 0.36, bassB[j], bassB[j], 0.28, "saw", 5);
        addTone(d, sr, j * BEAT + 0.004, BEAT * 0.3, bassB[j] * 1.5, bassB[j] * 1.5, 0.06, "sine", 5);
      }
      [0.5, 2.5, 4.5, 6.5].forEach(function (st) {
        addTone(d, sr, st * BEAT, BEAT * 0.8, 164.81, 164.81, 0.08, "rich", 2.2);
        addTone(d, sr, st * BEAT, BEAT * 0.8, 246.94, 246.94, 0.065, "rich", 2.2);
        addTone(d, sr, st * BEAT, BEAT * 0.8, 329.63, 329.63, 0.055, "rich", 2.2);
      });
    }
    var peak = 0;
    for (var k = 0; k < d.length; k++) if (Math.abs(d[k]) > peak) peak = Math.abs(d[k]);
    if (peak > 0.92) { var norm = 0.92 / peak; for (var z = 0; z < d.length; z++) d[z] *= norm; }
    return buf;
  }
  function ensureAudio() {
    if (ctx) { if (ctx.state === "suspended") { try { ctx.resume(); } catch (e) {} } return audioOk; }
    if (audioOk === false) return false;
    try {
      var AC = window.AudioContext || window.webkitAudioContext;
      if (!AC) throw new Error("no AudioContext");
      ctx = new AC();
      masterGain = ctx.createGain();
      masterGain.gain.value = (parseInt(masterEl.value, 10) / 100) * 0.85;
      masterGain.connect(ctx.destination);
      samples = makeOneShots(ctx.sampleRate);
      deckA.buffer = makeDeckBuffer("A", ctx.sampleRate);
      deckB.buffer = makeDeckBuffer("B", ctx.sampleRate);
      if (ctx.state === "suspended") ctx.resume();
      return true;
    } catch (err) {
      audioOk = false; ctx = null; masterGain = null;
      statusEl.textContent = "音频不可用，已启用无声音符模式";
      return false;
    }
  }
  function gainFor(which) {
    var x = xfVal();
    return which === "A" ? Math.cos(x * Math.PI / 2) : Math.sin(x * Math.PI / 2);
  }
  function stopDeck(deck) {
    deck.playing = false;
    deck.el.classList.remove("playing", "scratching");
    deck.btn.classList.remove("on");
    deck.btn.textContent = "▶ 播放";
    if (deck.source) {
      try { deck.source.stop(); } catch (e) {}
      try { deck.source.disconnect(); } catch (e2) {}
      deck.source = null;
    }
    if (deck.gain) { try { deck.gain.disconnect(); } catch (e3) {} deck.gain = null; }
  }
  function startDeck(deck, syncTo) {
    ensureAudio();
    var delay = 0.06;
    if (syncTo && syncTo.playing && syncTo.startTime > 0) {
      var base = Math.max(syncTo.startTime, nowSec() + 0.05);
      var k = Math.ceil((nowSec() + 0.05 - base) / LOOP_DUR);
      if (k < 0) k = 0;
      var aligned = syncTo.startTime + k * LOOP_DUR;
      if (aligned < nowSec() + 0.03) aligned += LOOP_DUR;
      delay = Math.max(0.03, aligned - nowSec());
    }
    if (ctx && audioOk) {
      if (deck.source) { try { deck.source.stop(); } catch (e) {} try { deck.source.disconnect(); } catch (e2) {} }
      if (deck.gain) { try { deck.gain.disconnect(); } catch (e3) {} }
      var src = ctx.createBufferSource();
      src.buffer = deck.buffer; src.loop = true;
      var g = ctx.createGain();
      g.gain.value = gainFor(deck.id);
      src.connect(g); g.connect(masterGain);
      deck.source = src; deck.gain = g;
      deck.startTime = ctx.currentTime + delay;
      try { src.start(deck.startTime); } catch (e4) {}
    } else {
      deck.startTime = nowSec() + delay;
    }
    deck.playing = true;
    deck.el.classList.add("playing");
    deck.btn.classList.add("on");
    deck.btn.textContent = "■ 停止";
  }
  function updateGains() {
    if (!ctx || !audioOk) return;
    var x = xfVal();
    if (deckA.gain) deckA.gain.gain.setTargetAtTime(Math.cos(x * Math.PI / 2), ctx.currentTime, 0.02);
    if (deckB.gain) deckB.gain.gain.setTargetAtTime(Math.sin(x * Math.PI / 2), ctx.currentTime, 0.02);
    if (masterGain) masterGain.gain.setTargetAtTime((parseInt(masterEl.value, 10) / 100) * 0.85, ctx.currentTime, 0.02);
  }
  function updateHud() {
    scoreEl.textContent = "得分 " + score + " / " + TARGET;
    comboEl.textContent = "连击 " + combo;
    meterFill.style.width = Math.min(100, score / TARGET * 100) + "%";
  }
  function setStatus(txt) { statusEl.textContent = txt; }
  function addScore(points) {
    if (gameOver) return;
    score += points;
    if (score >= TARGET) {
      score = TARGET; updateHud();
      gameOver = true;
      winText.textContent = "混音得分 " + score + "，最高连击 " + combo;
      winLayer.classList.remove("hidden");
      mixStatus.textContent = "演出完成";
      setStatus("演出成功！点击「再来一次」重新开始");
      return;
    }
    updateHud();
  }
  function phaseOf(deck) {
    if (!deck.playing) return null;
    var t = nowSec() - deck.startTime;
    if (t < 0) return null;
    var beats = (t / BEAT) % LOOP_BEATS;
    return beats;
  }
  function beatQuality(phase) {
    if (phase == null) return -1;
    var frac = phase - Math.floor(phase);
    var dist = Math.min(frac, 1 - frac);
    return dist; // 0 on beat, .5 off beat
  }
  function onBeat() {
    if (gameOver) return false;
    var pa = phaseOf(deckA), pb = phaseOf(deckB);
    var best = 1;
    if (pa != null) best = Math.min(best, beatQuality(pa));
    if (pb != null) best = Math.min(best, beatQuality(pb));
    if (best > 0.16) return false;
    var active = 0;
    if (pa != null) active++;
    if (pb != null) active++;
    return active > 0;
  }
  function triggerPad(which, idx) {
    if (gameOver) return;
    ensureAudio();
    var kind = SAMPLE_KINDS[idx];
    var deck = which === "A" ? deckA : deckB;
    var btn = document.querySelector('[data-pad="' + which + idx + '"]');
    if (btn) { btn.classList.add("hit"); setTimeout(function () { btn.classList.remove("hit"); }, 120); }
    if (ctx && audioOk && samples[kind]) {
      try {
        var src = ctx.createBufferSource();
        src.buffer = samples[kind];
        var g = ctx.createGain();
        g.gain.value = which === "A" ? Math.max(0.35, gainFor("A")) : Math.max(0.35, gainFor("B"));
        src.connect(g); g.connect(masterGain);
        src.start(ctx.currentTime);
      } catch (e) {}
    } else if (!ctx) {
      /* 无音频环境仍可游玩 */
    }
    if (onBeat()) {
      combo++;
      addScore(5 + Math.min(combo, 10));
      mixStatus.textContent = "踩拍命中！+" + (5 + Math.min(combo, 10));
    } else {
      if (combo > 0) { combo = 0; updateHud(); }
      mixStatus.textContent = "采样触发（未踩准节拍）";
    }
  }
  function doScratch(which, down) {
    if (gameOver) return;
    var deck = which === "A" ? deckA : deckB;
    if (down) {
      ensureAudio();
      deck.el.classList.add("scratching");
      if (ctx && audioOk && samples.hihat) {
        try {
          var src = ctx.createBufferSource(); src.buffer = samples.kick;
          var g = ctx.createGain(); g.gain.value = 0.5;
          src.connect(g); g.connect(masterGain);
          src.playbackRate.value = 1.6;
          src.start(ctx.currentTime);
        } catch (e) {}
      }
      if (onBeat()) {
        combo++;
        addScore(3 + Math.min(combo, 8));
        mixStatus.textContent = "搓碟踩拍！";
      } else {
        if (combo > 0) { combo = 0; updateHud(); }
        mixStatus.textContent = "搓碟！";
      }
    } else {
      deck.el.classList.remove("scratching");
    }
  }
  function bothPlaying() { return deckA.playing && deckB.playing; }
  function updateStartButton() {
    var both = bothPlaying() && !gameOver;
    btnStart.textContent = both ? "停止演出" : "开始演出";
  }
  function startBoth() {
    if (gameOver) { resetAll(); }
    ensureAudio();
    var delay = 0.08;
    if (ctx && audioOk) {
      stopDeck(deckA); stopDeck(deckB);
      var startAt = ctx.currentTime + delay;
      [deckA, deckB].forEach(function (deck) {
        var src = ctx.createBufferSource(); src.buffer = deck.buffer; src.loop = true;
        var g = ctx.createGain(); g.gain.value = gainFor(deck.id);
        src.connect(g); g.connect(masterGain);
        deck.source = src; deck.gain = g; deck.startTime = startAt; deck.playing = true;
        try { src.start(startAt); } catch (e) {}
        deck.el.classList.add("playing"); deck.btn.classList.add("on"); deck.btn.textContent = "■ 停止";
      });
    } else {
      var now = nowSec() + delay;
      [deckA, deckB].forEach(function (deck) {
        deck.startTime = now; deck.playing = true;
        deck.el.classList.add("playing"); deck.btn.classList.add("on"); deck.btn.textContent = "■ 停止";
      });
    }
    lastBeatScored = -1;
    setStatus("双盘同步演出中…");
    mixStatus.textContent = "双盘播放中";
    updateStartButton();
  }
  function stopBoth() {
    stopDeck(deckA); stopDeck(deckB);
    lastBeatScored = -1;
    setStatus("已停止，点击「开始演出」重新开始");
    mixStatus.textContent = "已停止";
    updateStartButton();
  }
  function syncDecks() {
    if (gameOver) return;
    ensureAudio();
    if (deckA.playing) {
      stopDeck(deckB);
      startDeck(deckB, deckA);
      setStatus("DECK B 已对齐 DECK A 节拍");
    } else if (deckB.playing) {
      stopDeck(deckA);
      startDeck(deckA, deckB);
      setStatus("DECK A 已对齐 DECK B 节拍");
    } else {
      startBoth();
      return;
    }
    lastBeatScored = -1;
    updateStartButton();
  }
  function resetAll() {
    stopDeck(deckA); stopDeck(deckB);
    score = 0; combo = 0; gameOver = false; lastBeatScored = -1;
    winLayer.classList.add("hidden");
    updateHud(); updateStartButton();
    setStatus("点击「开始演出」启动双盘混音");
    mixStatus.textContent = "未开始";
  }
  function onTick() {
    tickRaf = requestAnimationFrame(onTick);
    if (!gameOver) {
      var pa = phaseOf(deckA), pb = phaseOf(deckB);
      var bothAudible = pa != null && pb != null;
      var diff = 99;
      if (bothAudible) {
        var raw = Math.abs(pa - pb);
        diff = Math.min(raw, LOOP_BEATS - raw);
      }
      var x = xfVal();
      var mixingCenter = x > 0.16 && x < 0.84;
      if (bothAudible && diff < 0.22 && mixingCenter) {
        var beatIdx = Math.floor(pa);
        if (beatIdx !== lastBeatScored) {
          lastBeatScored = beatIdx;
          addScore(2);
          mixStatus.textContent = "双盘同步混音中，保持节奏";
        }
        if (deckA.el) deckA.el.classList.add("playing");
        if (deckB.el) deckB.el.classList.add("playing");
      } else if (bothAudible && diff >= 0.22) {
        mixStatus.textContent = "双盘相位未对齐，点击「对齐节拍」";
      } else if (bothAudible && !mixingCenter) {
        mixStatus.textContent = "交叉推子偏离中间，混音中断";
      }
      vuL.style.height = (deckA.playing ? 16 + Math.random() * 76 : 5) + "%";
      vuR.style.height = (deckB.playing ? 16 + Math.random() * 76 : 5) + "%";
    }
  }
  document.querySelectorAll("[data-pad]").forEach(function (btn) {
    btn.addEventListener("click", function () {
      var v = btn.getAttribute("data-pad");
      triggerPad(v[0], parseInt(v[1], 10));
    });
  });
  document.querySelectorAll("[data-deck]").forEach(function (btn) {
    btn.addEventListener("click", function () {
      var which = btn.getAttribute("data-deck");
      var deck = which === "A" ? deckA : deckB;
      var other = which === "A" ? deckB : deckA;
      if (gameOver) return;
      if (deck.playing) {
        stopDeck(deck);
        setStatus("DECK " + which + " 已停止");
      } else {
        ensureAudio();
        startDeck(deck, other.playing ? other : null);
        setStatus("DECK " + which + " 播放中" + (other.playing ? "（已对齐节拍）" : ""));
      }
      updateStartButton();
    });
  });
  ["A", "B"].forEach(function (which) {
    var btn = document.getElementById("scratch" + which);
    btn.addEventListener("pointerdown", function (ev) { ev.preventDefault(); doScratch(which, true); });
    ["pointerup", "pointerleave", "pointercancel"].forEach(function (evt) {
      btn.addEventListener(evt, function () { doScratch(which, false); });
    });
  });
  btnStart.addEventListener("click", function () {
    if (bothPlaying() && !gameOver) stopBoth();
    else { if (gameOver) resetAll(); startBoth(); }
  });
  btnSync.addEventListener("click", syncDecks);
  btnReset.addEventListener("click", resetAll);
  document.getElementById("btn-again").addEventListener("click", function () { resetAll(); startBoth(); });
  xfaderEl.addEventListener("input", updateGains);
  masterEl.addEventListener("input", updateGains);
  window.addEventListener("keydown", function (ev) {
    var key = (ev.key || "").toLowerCase();
    if (keyMap[key]) {
      ev.preventDefault();
      var v = keyMap[key];
      triggerPad(v[0], parseInt(v[1], 10));
    }
  });
  document.getElementById("close-win").addEventListener("click", function () {
    stopDeck(deckA); stopDeck(deckB);
    if (tickRaf) cancelAnimationFrame(tickRaf);
    OKDE.call("shell.requestClose", {}).catch(function () {});
  });
  updateHud();
  updateStartButton();
  tickRaf = requestAnimationFrame(onTick);
})();
