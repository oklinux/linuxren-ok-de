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
  var scoreEl = document.getElementById("score");
  var sizeEl = document.getElementById("size");
  var livesEl = document.getElementById("lives");
  var bestEl = document.getElementById("best");

  var W = 800, H = 600;
  var running = false, gameOver = false, paused = false;
  var score = 0, best = 0, lives = 3;
  var player = { x: 400, y: 300, r: 16, vx: 0, vy: 0, invuln: 0 };
  var fishes = [];
  var bubbles = [];
  var particles = [];
  var keys = {};
  var pointer = { x: 400, y: 300, active: false };
  var lastTime = 0;
  var spawnTimer = 0;
  var animId = 0;

  function resize() {
    W = Math.max(320, stage.clientWidth || 800);
    H = Math.max(240, stage.clientHeight || 600);
    canvas.width = W;
    canvas.height = H;
  }

  function clamp(v, a, b) { return v < a ? a : (v > b ? b : v); }

  function rand(a, b) { return a + Math.random() * (b - a); }

  var fishColors = ["#ff9f43", "#ffd166", "#7bd389", "#5bc0eb", "#f78fb3", "#c39bd3", "#f5b041", "#45b39d"];

  function spawnFish() {
    if (fishes.length > 18) return;
    var fromLeft = Math.random() < 0.5;
    var base = player.r;
    var roll = Math.random();
    var r;
    if (roll < 0.5) r = rand(Math.max(7, base * 0.35), Math.max(9, base * 0.85));
    else if (roll < 0.82) r = rand(base * 0.95, base * 1.45);
    else r = rand(base * 1.5, Math.min(70, base * 2.2));
    r = clamp(r, 6, 78);
    var speed = rand(35, 85) * (18 / Math.max(12, r));
    var y = rand(40, H - 40);
    fishes.push({
      x: fromLeft ? -r - 10 : W + r + 10,
      y: y,
      r: r,
      vx: fromLeft ? speed : -speed,
      vy: rand(-18, 18),
      color: fishColors[Math.floor(Math.random() * fishColors.length)],
      phase: rand(0, Math.PI * 2),
      fromLeft: fromLeft
    });
  }

  function reset() {
    resize();
    score = 0; lives = 3; gameOver = false; paused = false;
    player = { x: W / 2, y: H / 2, r: 16, vx: 0, vy: 0, invuln: 0 };
    pointer.x = player.x; pointer.y = player.y; pointer.active = false;
    fishes = []; particles = [];
    bubbles = [];
    for (var i = 0; i < 28; i++) {
      bubbles.push({ x: rand(0, W), y: rand(0, H), r: rand(2, 7), speed: rand(12, 34) });
    }
    for (var j = 0; j < 9; j++) spawnFish();
    spawnTimer = 0;
    updateHud();
  }

  function updateHud() {
    scoreEl.textContent = String(score);
    sizeEl.textContent = String(Math.round(player.r));
    livesEl.textContent = lives > 0 ? new Array(lives + 1).join("♥") : "—";
    bestEl.textContent = String(best);
  }

  function loseLife() {
    if (player.invuln > 0) return;
    lives--;
    player.r = Math.max(14, player.r * 0.72);
    player.invuln = 1.6;
    for (var i = 0; i < 14; i++) {
      particles.push({
        x: player.x, y: player.y, vx: rand(-120, 120), vy: rand(-120, 120),
        life: 0.6, color: "#ff6b6b"
      });
    }
    if (lives <= 0) {
      endGame();
    }
    updateHud();
  }

  function eatFish(f) {
    score += Math.round(f.r * 1.5);
    player.r = Math.min(64, player.r + f.r * 0.055);
    for (var i = 0; i < 8; i++) {
      particles.push({
        x: f.x, y: f.y, vx: rand(-90, 90), vy: rand(-90, 90),
        life: 0.45, color: f.color
      });
    }
  }

  function endGame() {
    gameOver = true;
    running = false;
    if (score > best) {
      best = score;
      OKDE.call("appdata.save", { app: "shark", data: { best: best } }).catch(function () {});
    }
    updateHud();
    ovTitle.textContent = "游戏结束";
    ovText.textContent = "本局得分 " + score + "，最高分 " + best + "。吞掉更多小鱼能长得更大。";
    startBtn.textContent = "再来一局";
    overlay.style.display = "flex";
  }

  function update(dt) {
    if (player.invuln > 0) player.invuln -= dt;
    var speed = 230;
    var ax = 0, ay = 0;
    if (keys.ArrowLeft || keys.a || keys.A) ax -= 1;
    if (keys.ArrowRight || keys.d || keys.D) ax += 1;
    if (keys.ArrowUp || keys.w || keys.W) ay -= 1;
    if (keys.ArrowDown || keys.s || keys.S) ay += 1;
    if (ax || ay) {
      var len = Math.sqrt(ax * ax + ay * ay) || 1;
      player.vx = ax / len * speed;
      player.vy = ay / len * speed;
      pointer.active = false;
    } else if (pointer.active) {
      var dx = pointer.x - player.x, dy = pointer.y - player.y;
      var dist = Math.sqrt(dx * dx + dy * dy);
      if (dist > 4) {
        player.vx = dx / dist * Math.min(speed, dist * 5);
        player.vy = dy / dist * Math.min(speed, dist * 5);
      } else { player.vx = 0; player.vy = 0; }
    } else {
      player.vx *= 0.9; player.vy *= 0.9;
    }
    player.x = clamp(player.x + player.vx * dt, player.r, W - player.r);
    player.y = clamp(player.y + player.vy * dt, player.r + 20, H - player.r);

    spawnTimer -= dt;
    if (spawnTimer <= 0) { spawnFish(); spawnTimer = rand(0.5, 1.2); }

    for (var i = fishes.length - 1; i >= 0; i--) {
      var f = fishes[i];
      f.x += f.vx * dt;
      f.y += f.vy * dt + Math.sin((Date.now() / 1000 + f.phase)) * 10 * dt;
      if (f.y < 30 || f.y > H - 20) f.vy = -f.vy;
      if ((f.vx > 0 && f.x > W + f.r + 40) || (f.vx < 0 && f.x < -f.r - 40)) {
        fishes.splice(i, 1);
        continue;
      }
      var ddx = f.x - player.x, ddy = f.y - player.y;
      var d = Math.sqrt(ddx * ddx + ddy * ddy);
      if (d < player.r + f.r * 0.65) {
        if (f.r < player.r * 0.92) {
          eatFish(f);
          fishes.splice(i, 1);
          updateHud();
        } else if (player.invuln <= 0) {
          loseLife();
          fishes.splice(i, 1);
          if (gameOver) return;
        }
      }
    }

    for (var b = 0; b < bubbles.length; b++) {
      bubbles[b].y -= bubbles[b].speed * dt;
      if (bubbles[b].y < -10) {
        bubbles[b].y = H + 10;
        bubbles[b].x = rand(0, W);
      }
    }
    for (var p = particles.length - 1; p >= 0; p--) {
      var pt = particles[p];
      pt.x += pt.vx * dt; pt.y += pt.vy * dt; pt.life -= dt;
      if (pt.life <= 0) particles.splice(p, 1);
    }
  }

  function drawFish(f) {
    ctx.save();
    ctx.translate(f.x, f.y);
    if (f.vx < 0) ctx.scale(-1, 1);
    ctx.fillStyle = f.color;
    ctx.save();
    ctx.scale(1, 0.58);
    ctx.beginPath();
    ctx.arc(0, 0, f.r, 0, Math.PI * 2);
    ctx.fill();
    if (f.r > player.r * 0.92) {
      ctx.strokeStyle = "rgba(160,20,20,.85)";
      ctx.lineWidth = Math.max(1.5, f.r * 0.08) / 0.58;
      ctx.stroke();
    }
    ctx.restore();
    ctx.beginPath();
    ctx.moveTo(-f.r * 0.85, 0);
    ctx.lineTo(-f.r * 1.55, -f.r * 0.48);
    ctx.lineTo(-f.r * 1.55, f.r * 0.48);
    ctx.closePath();
    ctx.fill();
    ctx.fillStyle = "#fff";
    ctx.beginPath();
    ctx.arc(f.r * 0.48, -f.r * 0.14, Math.max(1.5, f.r * 0.16), 0, Math.PI * 2);
    ctx.fill();
    ctx.fillStyle = "#111";
    ctx.beginPath();
    ctx.arc(f.r * 0.53, -f.r * 0.14, Math.max(0.8, f.r * 0.075), 0, Math.PI * 2);
    ctx.fill();
    ctx.restore();
  }

  function drawShark() {
    var blink = player.invuln > 0 && Math.floor(player.invuln * 10) % 2 === 0;
    if (blink) ctx.globalAlpha = 0.45;
    ctx.save();
    ctx.translate(player.x, player.y);
    var r = player.r;
    var dir = player.vx < -5 ? -1 : 1;
    ctx.scale(dir, 1);
    ctx.fillStyle = "#8ea4b8";
    ctx.save();
    ctx.scale(1, 0.5);
    ctx.beginPath();
    ctx.arc(0, 0, r * 1.25, 0, Math.PI * 2);
    ctx.fill();
    ctx.restore();
    ctx.fillStyle = "#d7e2ec";
    ctx.save();
    ctx.translate(r * 0.08, r * 0.22);
    ctx.scale(1, 0.32);
    ctx.beginPath();
    ctx.arc(0, 0, r * 0.95, 0, Math.PI * 2);
    ctx.fill();
    ctx.restore();
    ctx.fillStyle = "#70879c";
    ctx.beginPath();
    ctx.moveTo(-r * 0.1, -r * 0.55);
    ctx.lineTo(r * 0.15, -r * 1.2);
    ctx.lineTo(r * 0.38, -r * 0.5);
    ctx.closePath();
    ctx.fill();
    ctx.beginPath();
    ctx.moveTo(-r * 1.05, 0);
    ctx.lineTo(-r * 1.85, -r * 0.55);
    ctx.lineTo(-r * 1.65, 0);
    ctx.lineTo(-r * 1.85, r * 0.55);
    ctx.closePath();
    ctx.fill();
    ctx.fillStyle = "#fff";
    ctx.beginPath();
    ctx.arc(r * 0.68, -r * 0.14, Math.max(2, r * 0.13), 0, Math.PI * 2);
    ctx.fill();
    ctx.fillStyle = "#111";
    ctx.beginPath();
    ctx.arc(r * 0.72, -r * 0.14, Math.max(1, r * 0.06), 0, Math.PI * 2);
    ctx.fill();
    ctx.strokeStyle = "#fff";
    ctx.lineWidth = Math.max(1, r * 0.07);
    ctx.beginPath();
    ctx.moveTo(r * 0.45, r * 0.35);
    for (var i = 0; i < 4; i++) {
      ctx.lineTo(r * 0.45 + i * r * 0.14, r * 0.23);
      ctx.lineTo(r * 0.52 + i * r * 0.14, r * 0.35);
    }
    ctx.stroke();
    ctx.restore();
    ctx.globalAlpha = 1;
  }

  function draw() {
    var g = ctx.createLinearGradient(0, 0, 0, H);
    g.addColorStop(0, "#1b7fb5");
    g.addColorStop(0.55, "#0d5685");
    g.addColorStop(1, "#062f4d");
    ctx.fillStyle = g;
    ctx.fillRect(0, 0, W, H);
    ctx.fillStyle = "rgba(255,255,255,.16)";
    for (var b = 0; b < bubbles.length; b++) {
      var bb = bubbles[b];
      ctx.beginPath();
      ctx.arc(bb.x, bb.y, bb.r, 0, Math.PI * 2);
      ctx.fill();
    }
    fishes.forEach(drawFish);
    if (!gameOver) drawShark();
    particles.forEach(function (p) {
      ctx.globalAlpha = Math.max(0, p.life / 0.6);
      ctx.fillStyle = p.color;
      ctx.beginPath();
      ctx.arc(p.x, p.y, 3.5, 0, Math.PI * 2);
      ctx.fill();
    });
    ctx.globalAlpha = 1;
    if (paused) {
      ctx.fillStyle = "rgba(0,0,0,.35)";
      ctx.fillRect(0, 0, W, H);
      ctx.fillStyle = "#fff";
      ctx.font = "bold 26px sans-serif";
      ctx.textAlign = "center";
      ctx.fillText("已暂停（按 P 继续）", W / 2, H / 2);
    }
  }

  function frame(t) {
    if (!running) return;
    if (!lastTime) lastTime = t;
    var dt = Math.min(0.05, (t - lastTime) / 1000);
    lastTime = t;
    if (!paused && !gameOver) update(dt);
    draw();
    animId = requestAnimationFrame(frame);
  }

  function start() {
    reset();
    overlay.style.display = "none";
    running = true; paused = false; lastTime = 0;
    if (animId) cancelAnimationFrame(animId);
    animId = requestAnimationFrame(frame);
  }

  startBtn.addEventListener("click", start);
  canvas.addEventListener("mousemove", function (ev) {
    var rect = canvas.getBoundingClientRect();
    pointer.x = ev.clientX - rect.left;
    pointer.y = ev.clientY - rect.top;
    pointer.active = true;
  });
  canvas.addEventListener("touchmove", function (ev) {
    var rect = canvas.getBoundingClientRect();
    if (ev.touches && ev.touches[0]) {
      pointer.x = ev.touches[0].clientX - rect.left;
      pointer.y = ev.touches[0].clientY - rect.top;
      pointer.active = true;
      ev.preventDefault();
    }
  });
  window.addEventListener("keydown", function (ev) {
    keys[ev.key] = true;
    if (ev.key === "p" || ev.key === "P") {
      if (running) { paused = !paused; lastTime = 0; if (paused) draw(); }
      ev.preventDefault();
    } else if (["ArrowLeft", "ArrowRight", "ArrowUp", "ArrowDown", " "].indexOf(ev.key) >= 0) {
      ev.preventDefault();
    }
  });
  window.addEventListener("keyup", function (ev) { keys[ev.key] = false; });
  window.addEventListener("resize", function () { if (!running) resize(); });
  document.getElementById("close-win").addEventListener("click", function () {
    OKDE.call("shell.requestClose", {}).catch(function () {});
  });
  document.addEventListener("keydown", function (ev) {
    if (ev.key === "Escape") OKDE.call("shell.requestClose", {}).catch(function () {});
  });

  resize();
  draw();
  OKDE.ready.then(function () {
    return OKDE.call("appdata.load", { app: "shark" });
  }).then(function (res) {
    var d = res && res.data && typeof res.data === "object" ? res.data : {};
    best = Number(d.best) || 0;
    updateHud();
  }).catch(function () {});
})();