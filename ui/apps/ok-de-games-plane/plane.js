(function () {
  "use strict";
  var W = 480, H = 620;
  var canvas = document.getElementById("board"), ctx = canvas.getContext("2d");
  var statusEl = document.getElementById("status"), btnStart = document.getElementById("btn-start"), btnReset = document.getElementById("btn-reset");
  var state = "ready";
  var keys = {}, pointer = { x: W / 2, y: H - 110, target: null };
  var player, bullets, enemyBullets, enemies, particles, pickups;
  var score, time, spawnTimer, killCount, stars, lastTime, raf = 0, shake = 0;
  var STAR_COUNT = 70;
  function rand(a, b) { return a + Math.random() * (b - a); }
  function clamp(v, a, b) { return v < a ? a : (v > b ? b : v); }

  function makeStars() {
    var arr = [];
    for (var i = 0; i < STAR_COUNT; i++) {
      arr.push({ x: Math.random() * W, y: Math.random() * H, z: rand(0.3, 1.2), r: rand(0.6, 2.1) });
    }
    return arr;
  }
  function resetAll() {
    state = "ready";
    player = { x: W / 2, y: H - 100, r: 14, lives: 3, inv: 0, weapon: 1, fireCd: 0 };
    bullets = []; enemyBullets = []; enemies = []; particles = []; pickups = [];
    score = 0; time = 0; spawnTimer = 0.7; killCount = 0; shake = 0;
    pointer = { x: player.x, y: player.y, target: null };
    keys = {};
    if (!stars) stars = makeStars();
    updateHud();
  }
  function startGame() {
    resetAll();
    state = "playing";
    lastTime = 0;
    updateHud();
  }
  function togglePause() {
    if (state === "playing") { state = "paused"; updateHud(); }
    else if (state === "paused") { state = "playing"; lastTime = 0; updateHud(); }
  }
  function updateHud() {
    if (state === "ready") { btnStart.textContent = "开始游戏"; statusEl.textContent = "点击开始游戏"; }
    else if (state === "playing") { btnStart.textContent = "暂停"; statusEl.textContent = "得分 " + score + " · 生命 " + player.lives; }
    else if (state === "paused") { btnStart.textContent = "继续"; statusEl.textContent = "已暂停 · 得分 " + score; }
    else { btnStart.textContent = "重新开始"; statusEl.textContent = "游戏结束 · 得分 " + score; }
  }
  function spawnEnemy() {
    var r = Math.random(), type, hp, radius, vy, sc, shootCd, amp, drift;
    if (time < 12) { type = r < 0.86 ? 0 : 1; }
    else if (time < 30) { type = r < 0.62 ? 0 : (r < 0.93 ? 1 : 2); }
    else { type = r < 0.48 ? 0 : (r < 0.84 ? 1 : 2); }
    if (type === 0) { hp = 1; radius = 15; vy = rand(105, 155) + Math.min(55, time * 1.2); sc = 10; shootCd = 999; amp = rand(0, 26); drift = rand(1.2, 2.4); }
    else if (type === 1) { hp = 3; radius = 20; vy = rand(70, 100) + Math.min(30, time * 0.7); sc = 25; shootCd = rand(1.1, 2.0); amp = rand(18, 48); drift = rand(0.8, 1.6); }
    else { hp = 7; radius = 27; vy = rand(46, 66) + Math.min(20, time * 0.4); sc = 65; shootCd = rand(1.6, 2.5); amp = rand(10, 34); drift = rand(0.5, 1.0); }
    enemies.push({
      x: rand(radius + 16, W - radius - 16), baseX: 0, y: -radius - 8, vy: vy, hp: hp, maxHp: hp,
      r: radius, type: type, score: sc, shootCd: shootCd, phase: Math.random() * Math.PI * 2,
      amp: amp, drift: drift, hit: 0
    });
    enemies[enemies.length - 1].baseX = enemies[enemies.length - 1].x;
  }
  function firePlayer() {
    var y = player.y - player.r - 8, sp = 500;
    if (player.weapon === 1) bullets.push({ x: player.x, y: y, vx: 0, vy: -sp, r: 3.5, dmg: 1 });
    else if (player.weapon === 2) {
      bullets.push({ x: player.x - 11, y: y + 4, vx: 0, vy: -sp, r: 3.5, dmg: 1 });
      bullets.push({ x: player.x + 11, y: y + 4, vx: 0, vy: -sp, r: 3.5, dmg: 1 });
    } else {
      bullets.push({ x: player.x, y: y, vx: 0, vy: -sp - 40, r: 4, dmg: 2 });
      bullets.push({ x: player.x - 12, y: y + 8, vx: -95, vy: -sp, r: 3.5, dmg: 1 });
      bullets.push({ x: player.x + 12, y: y + 8, vx: 95, vy: -sp, r: 3.5, dmg: 1 });
    }
  }
  function explode(x, y, color, count, power) {
    for (var i = 0; i < count; i++) {
      var a = Math.random() * Math.PI * 2, sp = rand(40, 230) * power;
      particles.push({ x: x, y: y, vx: Math.cos(a) * sp, vy: Math.sin(a) * sp, life: rand(0.25, 0.65), max: 0.65, color: color, size: rand(2, 5) });
    }
  }
  function hitPlayer() {
    if (player.inv > 0 || state !== "playing") return;
    player.lives--;
    player.inv = 1.8;
    player.weapon = Math.max(1, player.weapon - 1);
    explode(player.x, player.y, "#ffd166", 26, 1.2);
    shake = 0.35;
    if (player.lives <= 0) {
      state = "over";
      explode(player.x, player.y, "#7fd8ff", 38, 1.6);
    }
    updateHud();
  }
  function damageEnemy(e, dmg, bx, by) {
    e.hp -= dmg; e.hit = 0.08;
    if (e.hp <= 0) {
      var color = e.type === 0 ? "#ff8f5a" : (e.type === 1 ? "#ffb14d" : "#ff5d73");
      explode(e.x, e.y, color, e.type === 0 ? 12 : (e.type === 1 ? 20 : 32), e.type === 2 ? 1.4 : 1);
      score += e.score; killCount++;
      if (killCount % 6 === 0 && player.weapon < 3) {
        pickups.push({ x: e.x, y: e.y, vy: 72, r: 11, spin: 0 });
      } else if (killCount % 11 === 0) {
        score += 20;
      }
      updateHud();
      return true;
    }
    return false;
  }
  function update(dt) {
    time += dt; shake = Math.max(0, shake - dt);
    if (player.inv > 0) player.inv -= dt;
    var dx = 0, dy = 0;
    if (keys.ArrowLeft || keys.a || keys.A) dx -= 1;
    if (keys.ArrowRight || keys.d || keys.D) dx += 1;
    if (keys.ArrowUp || keys.w || keys.W) dy -= 1;
    if (keys.ArrowDown || keys.s || keys.S) dy += 1;
    if (dx || dy) {
      var len = Math.hypot(dx, dy) || 1;
      player.x += dx / len * 330 * dt; player.y += dy / len * 330 * dt;
      pointer.target = null;
    } else if (pointer.target) {
      var tx = pointer.target.x, ty = pointer.target.y;
      var ddx = tx - player.x, ddy = ty - player.y, dist = Math.hypot(ddx, ddy);
      if (dist > 0.5) {
        var step = Math.min(dist, 430 * dt);
        player.x += ddx / dist * step; player.y += ddy / dist * step;
      }
    }
    player.x = clamp(player.x, 20, W - 20);
    player.y = clamp(player.y, 70, H - 28);

    player.fireCd -= dt;
    if (player.fireCd <= 0) { firePlayer(); player.fireCd = player.weapon === 3 ? 0.115 : 0.14; }

    spawnTimer -= dt;
    if (spawnTimer <= 0) {
      spawnEnemy();
      spawnTimer = Math.max(0.3, rand(0.55, 1.0) - Math.min(0.35, time * 0.008));
      if (time > 24 && Math.random() < 0.22) spawnEnemy();
    }

    for (var i = enemies.length - 1; i >= 0; i--) {
      var e = enemies[i];
      e.y += e.vy * dt;
      e.x = clamp(e.baseX + Math.sin(time * e.drift + e.phase) * e.amp, e.r + 8, W - e.r - 8);
      if (e.hit > 0) e.hit -= dt;
      if (e.type > 0 && e.y > 30 && e.y < H * 0.72) {
        e.shootCd -= dt;
        if (e.shootCd <= 0) {
          e.shootCd = e.type === 1 ? rand(1.35, 2.2) : rand(1.7, 2.6);
          var ang = Math.atan2(player.y - e.y, player.x - e.x);
          if (e.type === 1) {
            enemyBullets.push({ x: e.x, y: e.y + e.r, vx: Math.cos(ang) * 175, vy: Math.sin(ang) * 175, r: 5 });
          } else {
            for (var k = -1; k <= 1; k++) {
              var a2 = ang + k * 0.22;
              enemyBullets.push({ x: e.x, y: e.y + e.r, vx: Math.cos(a2) * 160, vy: Math.sin(a2) * 160, r: 5.5 });
            }
          }
        }
      }
      if (e.y > H + 50) { enemies.splice(i, 1); continue; }
      if (player.inv <= 0 && Math.hypot(e.x - player.x, e.y - player.y) < e.r + player.r - 3) {
        enemies.splice(i, 1);
        explode(e.x, e.y, "#ff8f5a", 16, 1);
        hitPlayer();
      }
    }

    for (var b = bullets.length - 1; b >= 0; b--) {
      var pb = bullets[b];
      pb.x += pb.vx * dt; pb.y += pb.vy * dt;
      if (pb.y < -20 || pb.x < -20 || pb.x > W + 20) { bullets.splice(b, 1); continue; }
      for (var j = enemies.length - 1; j >= 0; j--) {
        var en = enemies[j];
        if (Math.hypot(pb.x - en.x, pb.y - en.y) < en.r + pb.r + 2) {
          if (damageEnemy(en, pb.dmg, pb.x, pb.y)) enemies.splice(j, 1);
          bullets.splice(b, 1);
          break;
        }
      }
    }

    for (var eb = enemyBullets.length - 1; eb >= 0; eb--) {
      var q = enemyBullets[eb];
      q.x += q.vx * dt; q.y += q.vy * dt;
      if (q.y > H + 20 || q.y < -20 || q.x < -20 || q.x > W + 20) { enemyBullets.splice(eb, 1); continue; }
      if (player.inv <= 0 && Math.hypot(q.x - player.x, q.y - player.y) < q.r + player.r - 3) {
        enemyBullets.splice(eb, 1);
        hitPlayer();
      }
    }

    for (var p = pickups.length - 1; p >= 0; p--) {
      var pk = pickups[p];
      pk.y += pk.vy * dt; pk.spin += dt * 4;
      if (pk.y > H + 25) { pickups.splice(p, 1); continue; }
      if (Math.hypot(pk.x - player.x, pk.y - player.y) < pk.r + player.r + 4) {
        pickups.splice(p, 1);
        if (player.weapon < 3) player.weapon++;
        else score += 60;
        explode(pk.x, pk.y, "#64ff9a", 12, 0.8);
        updateHud();
      }
    }

    for (var pt = particles.length - 1; pt >= 0; pt--) {
      var pa = particles[pt];
      pa.life -= dt;
      if (pa.life <= 0) { particles.splice(pt, 1); continue; }
      pa.x += pa.vx * dt; pa.y += pa.vy * dt;
      pa.vx *= 0.96; pa.vy *= 0.96;
    }
  }
  function draw() {
    ctx.save();
    if (shake > 0) ctx.translate(rand(-4, 4) * shake / 0.35, rand(-4, 4) * shake / 0.35);
    var g = ctx.createLinearGradient(0, 0, 0, H);
    g.addColorStop(0, "#061224"); g.addColorStop(0.55, "#0c2c4d"); g.addColorStop(1, "#124a6b");
    ctx.fillStyle = g; ctx.fillRect(-10, -10, W + 20, H + 20);
    var t = performance.now() / 1000;
    for (var s = 0; s < stars.length; s++) {
      var st = stars[s];
      var sy = (st.y + t * (18 + st.z * 46)) % H;
      ctx.globalAlpha = 0.25 + st.z * 0.55;
      ctx.fillStyle = st.z > 0.95 ? "#bfe9ff" : "#e9f6ff";
      ctx.beginPath(); ctx.arc(st.x, sy, st.r * st.z, 0, Math.PI * 2); ctx.fill();
    }
    ctx.globalAlpha = 1;
    ctx.strokeStyle = "rgba(111,208,255,.08)"; ctx.lineWidth = 1;
    for (var hline = 100; hline < H; hline += 92) {
      ctx.beginPath(); ctx.moveTo(0, hline); ctx.lineTo(W, hline); ctx.stroke();
    }

    pickups.forEach(function (pk) {
      ctx.save(); ctx.translate(pk.x, pk.y); ctx.rotate(pk.spin);
      ctx.shadowColor = "#64ff9a"; ctx.shadowBlur = 12;
      ctx.fillStyle = "#1f9d58"; ctx.beginPath(); ctx.arc(0, 0, pk.r, 0, Math.PI * 2); ctx.fill();
      ctx.strokeStyle = "#b8ffcf"; ctx.lineWidth = 2; ctx.stroke();
      ctx.rotate(-pk.spin);
      ctx.fillStyle = "#fff"; ctx.font = "bold 13px sans-serif"; ctx.textAlign = "center"; ctx.textBaseline = "middle";
      ctx.fillText("P", 0, 1);
      ctx.restore();
    });
    enemies.forEach(function (e) { drawEnemy(e); });
    enemyBullets.forEach(function (q) {
      ctx.save(); ctx.shadowColor = "#ff5d43"; ctx.shadowBlur = 10;
      ctx.fillStyle = "#ff7043"; ctx.beginPath(); ctx.arc(q.x, q.y, q.r, 0, Math.PI * 2); ctx.fill();
      ctx.fillStyle = "#ffe0b2"; ctx.beginPath(); ctx.arc(q.x, q.y, q.r * 0.45, 0, Math.PI * 2); ctx.fill();
      ctx.restore();
    });
    bullets.forEach(function (pb) {
      ctx.save(); ctx.shadowColor = "#4fe6ff"; ctx.shadowBlur = 9;
      ctx.fillStyle = "#8ff3ff"; ctx.beginPath(); ctx.ellipse(pb.x, pb.y, pb.r, pb.r * 2.1, 0, 0, Math.PI * 2); ctx.fill();
      ctx.restore();
    });
    if (state === "playing" || state === "paused") drawPlayer();
    particles.forEach(function (pa) {
      ctx.globalAlpha = Math.max(0, pa.life / pa.max);
      ctx.fillStyle = pa.color;
      ctx.beginPath(); ctx.arc(pa.x, pa.y, pa.size * (0.4 + pa.life / pa.max), 0, Math.PI * 2); ctx.fill();
    });
    ctx.globalAlpha = 1;
    drawHud();
    if (state !== "playing") drawOverlay();
    ctx.restore();
  }
  function drawPlayer() {
    if (player.inv > 0 && Math.floor(player.inv * 20) % 2 === 0) return;
    var x = player.x, y = player.y;
    ctx.save(); ctx.translate(x, y);
    var flame = 9 + Math.random() * 8;
    var fg = ctx.createLinearGradient(0, 14, 0, 22 + flame);
    fg.addColorStop(0, "#fff3b0"); fg.addColorStop(0.45, "#ff9f43"); fg.addColorStop(1, "rgba(255,80,40,0)");
    ctx.fillStyle = fg;
    ctx.beginPath(); ctx.moveTo(-5, 15); ctx.lineTo(0, 20 + flame); ctx.lineTo(5, 15); ctx.closePath(); ctx.fill();
    ctx.shadowColor = "#3ac7ff"; ctx.shadowBlur = 10;
    var pg = ctx.createLinearGradient(-16, 0, 16, 0);
    pg.addColorStop(0, "#6cc7ff"); pg.addColorStop(0.5, "#f2fbff"); pg.addColorStop(1, "#3b8fdd");
    ctx.fillStyle = pg;
    ctx.beginPath();
    ctx.moveTo(0, -23); ctx.lineTo(5, -8); ctx.lineTo(17, 7); ctx.lineTo(17, 14); ctx.lineTo(6, 11);
    ctx.lineTo(4, 18); ctx.lineTo(-4, 18); ctx.lineTo(-6, 11); ctx.lineTo(-17, 14); ctx.lineTo(-17, 7); ctx.lineTo(-5, -8);
    ctx.closePath(); ctx.fill();
    ctx.strokeStyle = "#e8f9ff"; ctx.lineWidth = 1.2; ctx.stroke();
    ctx.shadowBlur = 0;
    ctx.fillStyle = "#0e5b9e";
    ctx.beginPath(); ctx.moveTo(0, -17); ctx.lineTo(3, -6); ctx.lineTo(0, -2); ctx.lineTo(-3, -6); ctx.closePath(); ctx.fill();
    ctx.fillStyle = "#7ff3ff"; ctx.beginPath(); ctx.ellipse(0, -7, 2.6, 5, 0, 0, Math.PI * 2); ctx.fill();
    ctx.restore();
  }
  function drawEnemy(e) {
    ctx.save(); ctx.translate(e.x, e.y);
    var c1, c2, c3;
    if (e.type === 0) { c1 = "#ff9966"; c2 = "#b33a2b"; c3 = "#ffd0a6"; }
    else if (e.type === 1) { c1 = "#ffbf47"; c2 = "#8c4a17"; c3 = "#fff1b8"; }
    else { c1 = "#ff6b8a"; c2 = "#741b47"; c3 = "#ffd0dc"; }
    if (e.hit > 0) { c1 = "#ffffff"; c2 = "#ffffff"; }
    ctx.shadowColor = c1; ctx.shadowBlur = 8;
    var eg = ctx.createLinearGradient(-e.r, 0, e.r, 0);
    eg.addColorStop(0, c2); eg.addColorStop(0.5, c1); eg.addColorStop(1, c2);
    ctx.fillStyle = eg;
    var s = e.r / 16;
    ctx.beginPath();
    ctx.moveTo(0, 22 * s); ctx.lineTo(6 * s, 7 * s); ctx.lineTo(18 * s, -8 * s); ctx.lineTo(17 * s, -14 * s);
    ctx.lineTo(6 * s, -10 * s); ctx.lineTo(4 * s, -18 * s); ctx.lineTo(-4 * s, -18 * s); ctx.lineTo(-6 * s, -10 * s);
    ctx.lineTo(-17 * s, -14 * s); ctx.lineTo(-18 * s, -8 * s); ctx.lineTo(-6 * s, 7 * s);
    ctx.closePath(); ctx.fill();
    ctx.strokeStyle = "rgba(255,255,255,.65)"; ctx.lineWidth = 1; ctx.stroke();
    ctx.shadowBlur = 0;
    ctx.fillStyle = c3; ctx.beginPath(); ctx.ellipse(0, 2 * s, 3 * s, 5 * s, 0, 0, Math.PI * 2); ctx.fill();
    if (e.maxHp > 3 && e.hp < e.maxHp) {
      ctx.fillStyle = "rgba(0,0,0,.55)"; ctx.fillRect(-e.r, -e.r - 9, e.r * 2, 3);
      ctx.fillStyle = "#7dff9b"; ctx.fillRect(-e.r, -e.r - 9, e.r * 2 * (e.hp / e.maxHp), 3);
    }
    ctx.restore();
  }
  function drawHud() {
    ctx.save();
    ctx.fillStyle = "rgba(3,12,24,.55)"; ctx.fillRect(0, 0, W, 34);
    ctx.fillStyle = "#dff6ff"; ctx.font = "bold 15px sans-serif"; ctx.textAlign = "left"; ctx.textBaseline = "middle";
    ctx.fillText("得分 " + score, 14, 18);
    ctx.textAlign = "center";
    ctx.fillStyle = "#ffd166";
    ctx.fillText(player && player.weapon > 1 ? "火力 x" + player.weapon : "火力 x1", W / 2, 18);
    ctx.textAlign = "right";
    ctx.fillStyle = "#ff9aa2"; ctx.fillText("生命 " + (player ? player.lives : 0), W - 14, 18);
    ctx.restore();
  }
  function drawOverlay() {
    ctx.save();
    ctx.fillStyle = "rgba(2,10,22,.68)"; ctx.fillRect(0, 0, W, H);
    ctx.textAlign = "center"; ctx.textBaseline = "middle";
    if (state === "ready") {
      ctx.fillStyle = "#7fe3ff"; ctx.font = "bold 34px sans-serif"; ctx.fillText("打飞机", W / 2, H / 2 - 80);
      ctx.fillStyle = "#e9f6ff"; ctx.font = "15px sans-serif";
      ctx.fillText("拖动鼠标或按住方向键 / WASD 移动战机", W / 2, H / 2 - 20);
      ctx.fillText("自动开火，击落敌机得分；拾取 P 提升火力", W / 2, H / 2 + 12);
      ctx.fillText("生命耗尽游戏结束", W / 2, H / 2 + 44);
      ctx.fillStyle = "#ffd166"; ctx.font = "bold 17px sans-serif";
      ctx.fillText("点击上方「开始游戏」或画布起飞", W / 2, H / 2 + 110);
    } else if (state === "paused") {
      ctx.fillStyle = "#ffd166"; ctx.font = "bold 30px sans-serif"; ctx.fillText("已暂停", W / 2, H / 2 - 18);
      ctx.fillStyle = "#e9f6ff"; ctx.font = "15px sans-serif"; ctx.fillText("按 P 或点击「继续」恢复", W / 2, H / 2 + 24);
    } else {
      ctx.fillStyle = "#ff7b7b"; ctx.font = "bold 32px sans-serif"; ctx.fillText("游戏结束", W / 2, H / 2 - 54);
      ctx.fillStyle = "#e9f6ff"; ctx.font = "bold 20px sans-serif"; ctx.fillText("本局得分 " + score, W / 2, H / 2 - 6);
      ctx.fillStyle = "#b9d9ee"; ctx.font = "14px sans-serif"; ctx.fillText("击落敌机 " + killCount + " 架", W / 2, H / 2 + 28);
      ctx.fillStyle = "#ffd166"; ctx.font = "bold 16px sans-serif"; ctx.fillText("点击「重新开始」再战一局", W / 2, H / 2 + 92);
    }
    ctx.restore();
  }
  function loop(ts) {
    raf = requestAnimationFrame(loop);
    if (!lastTime) lastTime = ts;
    var dt = Math.min(0.033, (ts - lastTime) / 1000);
    lastTime = ts;
    if (state === "playing") update(dt);
    else if (state === "over") {
      time += dt;
      stars.forEach(function (st) { st.y = (st.y + dt * (18 + st.z * 46)) % H; });
      for (var i = particles.length - 1; i >= 0; i--) {
        var pa = particles[i]; pa.life -= dt;
        if (pa.life <= 0) { particles.splice(i, 1); continue; }
        pa.x += pa.vx * dt; pa.y += pa.vy * dt;
      }
    }
    draw();
  }
  function canvasPos(ev) {
    var rect = canvas.getBoundingClientRect();
    return { x: (ev.clientX - rect.left) * (W / rect.width), y: (ev.clientY - rect.top) * (H / rect.height) };
  }
  canvas.addEventListener("pointermove", function (ev) {
    var p = canvasPos(ev);
    pointer.x = p.x; pointer.y = p.y;
    if (state === "playing") pointer.target = { x: p.x, y: p.y };
  });
  canvas.addEventListener("pointerdown", function (ev) {
    ev.preventDefault();
    var p = canvasPos(ev);
    pointer.x = p.x; pointer.y = p.y;
    if (state === "ready" || state === "over") { startGame(); state = "playing"; updateHud(); pointer.target = { x: p.x, y: p.y }; }
    else if (state === "paused") { togglePause(); }
    else pointer.target = { x: p.x, y: p.y };
  });
  btnStart.addEventListener("click", function () {
    if (state === "ready" || state === "over") startGame();
    else togglePause();
  });
  btnReset.addEventListener("click", function () { resetAll(); });
  window.addEventListener("keydown", function (ev) {
    var k = ev.key;
    if (["ArrowLeft", "ArrowRight", "ArrowUp", "ArrowDown", " ", "Spacebar"].indexOf(k) >= 0) ev.preventDefault();
    keys[k] = true;
    if (k === "p" || k === "P") togglePause();
    if ((k === " " || k === "Enter") && (state === "ready" || state === "over")) startGame();
    if (k === "r" || k === "R") startGame();
  });
  window.addEventListener("keyup", function (ev) { keys[ev.key] = false; });
  window.addEventListener("blur", function () { keys = {}; });
  document.getElementById("close-win").addEventListener("click", function () {
    if (raf) cancelAnimationFrame(raf);
    OKDE.call("shell.requestClose", {}).catch(function () {});
  });
  resetAll();
  raf = requestAnimationFrame(loop);
})();
