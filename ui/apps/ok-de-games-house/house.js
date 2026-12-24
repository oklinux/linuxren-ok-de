(function () {
  "use strict";

  var requestAnimationFrame = window.requestAnimationFrame || function (cb) { return setTimeout(function () { cb(Date.now()); }, 16); };
  var cancelAnimationFrame = window.cancelAnimationFrame || function (id) { clearTimeout(id); };
  var canvas = document.getElementById("game");
  var ctx = canvas.getContext("2d");
  var stage = document.getElementById("stage");
  var overlay = document.getElementById("overlay");
  var ovTitle = document.getElementById("ov-title");
  var ovText = document.getElementById("ov-text");
  var startBtn = document.getElementById("start-btn");
  var levelEl = document.getElementById("level");
  var scoreEl = document.getElementById("score");
  var blocksEl = document.getElementById("blocks");
  var bestEl = document.getElementById("best");

  var W = 800, H = 600, groundY = 540;
  var running = false, paused = false, won = false;
  var level = 1, score = 0, bestLevel = 1;
  var blocks = [];
  var ball = null;
  var particles = [];
  var aiming = false;
  var aimPoint = { x: 600, y: 260 };
  var aimStart = { x: 0, y: 0 };
  var cannon = { x: 82, y: 0 };
  var reloadTimer = 0;
  var animId = 0, lastTime = 0;
  var keys = {};

  function rand(a, b) { return a + Math.random() * (b - a); }
  function clamp(v, a, b) { return v < a ? a : (v > b ? b : v); }

  function resize() {
    W = Math.max(360, stage.clientWidth || 800);
    H = Math.max(260, stage.clientHeight || 600);
    canvas.width = W;
    canvas.height = H;
    groundY = H - 56;
    cannon.y = groundY - 34;
  }

  function makeBlock(x, y, w, h, hp, kind) {
    return {
      x: x, y: y, w: w, h: h, vx: 0, vy: 0,
      hp: hp, maxHp: hp, kind: kind, flash: 0
    };
  }

  function buildHouse() {
    blocks = [];
    canvas && resize();
    var cols = 4;
    var rows = 2 + Math.min(level, 3);
    var bw = 56, bh = 24;
    var totalW = cols * bw;
    var x0 = Math.round(W * 0.62 - totalW / 2);
    x0 = Math.max(cannon.x + 130, Math.min(W - totalW - 20, x0));
    for (var r = 0; r < rows; r++) {
      for (var c = 0; c < cols; c++) {
        var hp = 1;
        if (r === 0 && level >= 2) hp = 2;
        if (level >= 4 && r === rows - 1 && (c === 0 || c === cols - 1)) hp = 2;
        var kind = hp > 1 ? "stone" : "wood";
        blocks.push(makeBlock(x0 + c * bw, groundY - (r + 1) * bh, bw, bh, hp, kind));
      }
    }
    var roof = makeBlock(x0 - 8, groundY - rows * bh - 16, totalW + 16, 16, 2 + Math.min(level, 3), "roof");
    blocks.push(roof);
    ball = null; particles = [];
    reloadTimer = 0;
    updateHud();
  }

  function updateHud() {
    levelEl.textContent = String(level);
    scoreEl.textContent = String(score);
    blocksEl.textContent = String(blocks.length);
    bestEl.textContent = String(bestLevel);
  }

  function startLevel(next) {
    won = false;
    overlay.style.display = "none";
    buildHouse();
    running = true; paused = false; lastTime = 0;
    if (next) { level++; if (level > bestLevel) { bestLevel = level; saveBest(); } updateHud(); }
    if (animId) cancelAnimationFrame(animId);
    animId = requestAnimationFrame(frame);
  }

  function saveBest() {
    OKDE.call("appdata.save", { app: "house", data: { bestLevel: bestLevel } }).catch(function () {});
  }

  function launch() {
    if (!running || paused || ball || won) return;
    var dx = aimPoint.x - cannon.x;
    var dy = aimPoint.y - cannon.y;
    var dist = Math.sqrt(dx * dx + dy * dy) || 1;
    var speed = clamp(420 + dist * 0.85, 480, 900);
    ball = {
      x: cannon.x, y: cannon.y, r: 8,
      vx: dx / dist * speed,
      vy: dy / dist * speed,
      age: 0, rest: 0
    };
    reloadTimer = 0;
  }

  function explode(x, y, color, n) {
    for (var i = 0; i < (n || 10); i++) {
      particles.push({
        x: x, y: y, vx: rand(-160, 160), vy: rand(-180, 60),
        life: rand(0.3, 0.7), color: color, size: rand(2, 5)
      });
    }
  }

  function destroyBlock(idx, px, py) {
    var b = blocks[idx];
    blocks.splice(idx, 1);
    score += b.kind === "roof" ? 80 : (b.kind === "stone" ? 50 : 30);
    explode(px, py, b.kind === "stone" ? "#8d99a6" : (b.kind === "roof" ? "#b03a2e" : "#c98b4a"), 12);
    updateHud();
  }

  function update(dt) {
    /* ball */
    if (ball) {
      ball.age += dt;
      ball.vy += 950 * dt;
      ball.x += ball.vx * dt;
      ball.y += ball.vy * dt;
      if (ball.x - ball.r < 0) { ball.x = ball.r; ball.vx = Math.abs(ball.vx) * 0.65; }
      if (ball.x + ball.r > W) { ball.x = W - ball.r; ball.vx = -Math.abs(ball.vx) * 0.65; }
      if (ball.y - ball.r < 0) { ball.y = ball.r; ball.vy = Math.abs(ball.vy) * 0.55; }
      if (ball.y + ball.r > groundY) {
        ball.y = groundY - ball.r;
        if (Math.abs(ball.vy) > 55) ball.vy = -Math.abs(ball.vy) * 0.45;
        else ball.vy = 0;
        ball.vx *= 0.86;
        if (Math.abs(ball.vx) < 22) ball.vx = 0;
      }
      if (ball.y + ball.r >= groundY - 1 && Math.abs(ball.vy) < 30 && Math.abs(ball.vx) < 22)
        ball.rest += dt;
      else ball.rest = 0;

      for (var i = blocks.length - 1; i >= 0; i--) {
        var b = blocks[i];
        var cx = clamp(ball.x, b.x, b.x + b.w);
        var cy = clamp(ball.y, b.y, b.y + b.h);
        var dx = ball.x - cx, dy = ball.y - cy;
        var d2 = dx * dx + dy * dy;
        if (d2 < ball.r * ball.r) {
          var d = Math.sqrt(d2) || 0.001;
          var nx = dx / d, ny = dy / d;
          if (d2 === 0) { nx = -1; ny = 0; }
          ball.x += nx * (ball.r - d + 0.5);
          ball.y += ny * (ball.r - d + 0.5);
          var dot = ball.vx * nx + ball.vy * ny;
          if (dot < 0) {
            ball.vx -= (1 + 0.55) * dot * nx;
            ball.vy -= (1 + 0.55) * dot * ny;
          }
          ball.vx *= 0.82; ball.vy *= 0.82;
          b.hp -= 1; b.flash = 0.15;
          b.vx += ball.vx * 0.28; b.vy += ball.vy * 0.18 - 60;
          score += 8;
          if (b.hp <= 0) destroyBlock(i, cx, cy);
          else updateHud();
          break;
        }
      }
      if (ball.age > 12 || ball.rest > 0.75) ball = null;
    } else if (running && !won) {
      reloadTimer += dt;
    }

    /* blocks */
    for (var k = 0; k < blocks.length; k++) {
      var bl = blocks[k];
      if (bl.flash > 0) bl.flash -= dt;
      bl.vy += 900 * dt;
      bl.x += bl.vx * dt;
      bl.y += bl.vy * dt;
      bl.vx *= 0.985;
      if (Math.abs(bl.vx) < 3) bl.vx = 0;
      if (bl.y + bl.h > groundY) {
        bl.y = groundY - bl.h;
        if (bl.vy > 0) bl.vy = 0;
        bl.vx *= 0.72;
        if (Math.abs(bl.vx) < 4) bl.vx = 0;
      }
      if (bl.x < 0) { bl.x = 0; bl.vx = Math.abs(bl.vx) * 0.4; }
      if (bl.x + bl.w > W) { bl.x = W - bl.w; bl.vx = -Math.abs(bl.vx) * 0.4; }
    }
    /* simple block-block collision */
    for (var a = 0; a < blocks.length; a++) {
      for (var b2 = a + 1; b2 < blocks.length; b2++) {
        var A = blocks[a], B = blocks[b2];
        if (A.x + A.w <= B.x || B.x + B.w <= A.x || A.y + A.h <= B.y || B.y + B.h <= A.y) continue;
        var overlapX = Math.min(A.x + A.w, B.x + B.w) - Math.max(A.x, B.x);
        var overlapY = Math.min(A.y + A.h, B.y + B.h) - Math.max(A.y, B.y);
        if (overlapY < overlapX) {
          var upper = A.y < B.y ? A : B;
          var lower = A.y < B.y ? B : A;
          upper.y -= overlapY * 0.5;
          lower.y += overlapY * 0.5;
          if (upper.y + upper.h > lower.y) upper.y = lower.y - upper.h;
          if (upper.vy > 0) upper.vy = 0;
          var avg = (A.vx + B.vx) * 0.5;
          A.vx = B.vx = avg;
        } else {
          if (A.x < B.x) { A.x -= overlapX / 2; B.x += overlapX / 2; }
          else { A.x += overlapX / 2; B.x -= overlapX / 2; }
          var tv = A.vx; A.vx = B.vx * 0.6; B.vx = tv * 0.6;
        }
      }
    }
    /* blocks knocked off the world are gone */
    for (var m = blocks.length - 1; m >= 0; m--) {
      if (blocks[m].y > H + 120 || blocks[m].x + blocks[m].w < -80 || blocks[m].x > W + 80) {
        score += 20; blocks.splice(m, 1); updateHud();
      }
    }
    /* particles */
    for (var p = particles.length - 1; p >= 0; p--) {
      var pt = particles[p];
      pt.x += pt.vx * dt; pt.y += pt.vy * dt; pt.vy += 500 * dt; pt.life -= dt;
      if (pt.life <= 0) particles.splice(p, 1);
    }

    if (running && !won && blocks.length === 0) {
      won = true;
      score += 100;
      overlay.style.display = "flex";
      ovTitle.textContent = "拆掉了！";
      ovText.textContent = "第 " + level + " 关完成，当前得分 " + score + "。下一关的房子会更高更结实。";
      startBtn.textContent = "进入下一关";
      updateHud();
    }
  }

  function drawBlock(b) {
    var grad;
    if (b.kind === "stone") grad = ctx.createLinearGradient(0, b.y, 0, b.y + b.h);
    else if (b.kind === "wood") grad = ctx.createLinearGradient(0, b.y, 0, b.y + b.h);
    else grad = ctx.createLinearGradient(0, b.y, 0, b.y + b.h);
    if (b.kind === "stone") { grad.addColorStop(0, "#b9c2ca"); grad.addColorStop(1, "#7d8b98"); }
    else if (b.kind === "wood") { grad.addColorStop(0, "#e2b27a"); grad.addColorStop(1, "#b9783f"); }
    else { grad.addColorStop(0, "#d9534f"); grad.addColorStop(1, "#8e2a20"); }
    ctx.fillStyle = grad;
    ctx.fillRect(b.x, b.y, b.w, b.h);
    ctx.strokeStyle = b.flash > 0 ? "#fff" : "rgba(40,30,20,.55)";
    ctx.lineWidth = b.flash > 0 ? 2 : 1;
    ctx.strokeRect(b.x + 0.5, b.y + 0.5, b.w - 1, b.h - 1);
    if (b.kind === "wood") {
      ctx.strokeStyle = "rgba(90,50,20,.35)";
      ctx.beginPath();
      ctx.moveTo(b.x + 6, b.y + b.h / 2);
      ctx.lineTo(b.x + b.w - 6, b.y + b.h / 2);
      ctx.stroke();
    } else if (b.kind === "roof") {
      ctx.strokeStyle = "rgba(255,255,255,.4)";
      ctx.beginPath();
      ctx.moveTo(b.x + 8, b.y + 5); ctx.lineTo(b.x + b.w - 8, b.y + 5);
      ctx.stroke();
    }
    if (b.maxHp > 1 && b.hp < b.maxHp) {
      ctx.strokeStyle = "rgba(30,20,10,.65)";
      ctx.beginPath();
      ctx.moveTo(b.x + 10, b.y + 4); ctx.lineTo(b.x + 22, b.y + b.h - 4);
      ctx.moveTo(b.x + 28, b.y + 2); ctx.lineTo(b.x + 36, b.y + b.h - 3);
      ctx.stroke();
    }
  }

  function draw() {
    var sky = ctx.createLinearGradient(0, 0, 0, groundY);
    sky.addColorStop(0, "#4aa3d8");
    sky.addColorStop(0.65, "#a6d9f2");
    sky.addColorStop(1, "#e4f4fb");
    ctx.fillStyle = sky;
    ctx.fillRect(0, 0, W, H);
    /* sun and clouds */
    ctx.fillStyle = "rgba(255,244,190,.9)";
    ctx.beginPath(); ctx.arc(W - 86, 72, 32, 0, Math.PI * 2); ctx.fill();
    ctx.fillStyle = "rgba(255,255,255,.75)";
    [[150, 90, 32], [190, 84, 24], [225, 92, 28], [W * 0.55, 115, 26], [W * 0.55 + 38, 110, 22]].forEach(function (c) {
      ctx.beginPath(); ctx.arc(c[0], c[1], c[2], 0, Math.PI * 2); ctx.fill();
    });
    /* ground */
    ctx.fillStyle = "#5c9b4c";
    ctx.fillRect(0, groundY, W, H - groundY);
    ctx.fillStyle = "#8b6a45";
    ctx.fillRect(0, groundY + 14, W, H - groundY - 14);
    ctx.fillStyle = "#6f5233";
    for (var x = 0; x < W; x += 48) ctx.fillRect(x + 8, groundY + 26, 30, 8);

    blocks.forEach(drawBlock);

    /* cannon */
    var dx = aimPoint.x - cannon.x, dy = aimPoint.y - cannon.y;
    var ang = Math.atan2(dy, dx);
    ctx.fillStyle = "#3d4b58";
    ctx.beginPath();
    ctx.arc(cannon.x, cannon.y, 17, 0, Math.PI * 2);
    ctx.fill();
    ctx.strokeStyle = "#26323c"; ctx.lineWidth = 3; ctx.stroke();
    ctx.save();
    ctx.translate(cannon.x, cannon.y);
    ctx.rotate(ang);
    ctx.fillStyle = "#55697a";
    ctx.fillRect(0, -7, 44, 14);
    ctx.strokeStyle = "#26323c"; ctx.lineWidth = 2;
    ctx.strokeRect(0, -7, 44, 14);
    ctx.restore();

    /* aim guide */
    if (running && !ball && !won) {
      var dist = Math.sqrt(dx * dx + dy * dy) || 1;
      var speed = clamp(420 + dist * 0.85, 480, 900);
      var vx = dx / dist * speed, vy = dy / dist * speed;
      var px = cannon.x, py = cannon.y;
      ctx.fillStyle = "rgba(255,255,255,.75)";
      for (var t = 0; t < 24; t++) {
        var step = 0.07;
        px += vx * step; py += vy * step; vy += 950 * step;
        if (py > groundY || px < 0 || px > W) break;
        ctx.beginPath();
        ctx.arc(px, py, 2.4, 0, Math.PI * 2);
        ctx.fill();
      }
    }

    if (ball) {
      ctx.fillStyle = "#2b2b2b";
      ctx.beginPath();
      ctx.arc(ball.x, ball.y, ball.r, 0, Math.PI * 2);
      ctx.fill();
      ctx.fillStyle = "rgba(255,255,255,.55)";
      ctx.beginPath();
      ctx.arc(ball.x - 2.5, ball.y - 2.5, 2.2, 0, Math.PI * 2);
      ctx.fill();
    }

    particles.forEach(function (p) {
      ctx.globalAlpha = Math.max(0, Math.min(1, p.life * 2));
      ctx.fillStyle = p.color;
      ctx.fillRect(p.x, p.y, p.size, p.size);
    });
    ctx.globalAlpha = 1;
  }

  function frame(t) {
    if (!running) return;
    if (!lastTime) lastTime = t;
    var dt = Math.min(0.04, (t - lastTime) / 1000);
    lastTime = t;
    if (!paused) update(dt);
    draw();
    animId = requestAnimationFrame(frame);
  }

  function pointerPos(ev) {
    var rect = canvas.getBoundingClientRect();
    return { x: ev.clientX - rect.left, y: ev.clientY - rect.top };
  }

  canvas.addEventListener("mousedown", function (ev) {
    if (ev.button !== 0) return;
    var p = pointerPos(ev);
    aiming = true;
    aimStart = p;
    aimPoint = { x: p.x, y: p.y };
  });
  canvas.addEventListener("mousemove", function (ev) {
    var p = pointerPos(ev);
    if (aiming) aimPoint = { x: p.x, y: p.y };
  });
  document.addEventListener("mouseup", function (ev) {
    if (!aiming) return;
    aiming = false;
    launch();
  });
  canvas.addEventListener("touchstart", function (ev) {
    if (!ev.touches || !ev.touches[0]) return;
    var rect = canvas.getBoundingClientRect();
    aiming = true;
    aimPoint = { x: ev.touches[0].clientX - rect.left, y: ev.touches[0].clientY - rect.top };
    ev.preventDefault();
  });
  canvas.addEventListener("touchmove", function (ev) {
    if (!aiming || !ev.touches || !ev.touches[0]) return;
    var rect = canvas.getBoundingClientRect();
    aimPoint = { x: ev.touches[0].clientX - rect.left, y: ev.touches[0].clientY - rect.top };
    ev.preventDefault();
  });
  canvas.addEventListener("touchend", function (ev) {
    if (aiming) { aiming = false; launch(); }
    ev.preventDefault();
  });

  startBtn.addEventListener("click", function () {
    if (won) startLevel(true); else startLevel(false);
  });
  document.getElementById("restart").addEventListener("click", function () {
    level = 1; score = 0;
    startLevel(false);
  });
  document.getElementById("close-win").addEventListener("click", function () {
    OKDE.call("shell.requestClose", {}).catch(function () {});
  });
  document.addEventListener("keydown", function (ev) {
    if (ev.key === "Escape") OKDE.call("shell.requestClose", {}).catch(function () {});
    else if (ev.key === " " && running && !ball && !won) { ev.preventDefault(); launch(); }
  });

  resize();
  buildHouse();
  draw();
  OKDE.ready.then(function () {
    return OKDE.call("appdata.load", { app: "house" });
  }).then(function (res) {
    var d = res && res.data && typeof res.data === "object" ? res.data : {};
    bestLevel = Number(d.bestLevel) || 1;
    level = bestLevel;
    buildHouse();
    draw();
  }).catch(function () {});
})();