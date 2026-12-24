(function () {
  "use strict";
  var N = 15, SIZE = 540, MARGIN = 38, GAP = (SIZE - MARGIN * 2) / (N - 1);
  var canvas = document.getElementById("board");
  var ctx = canvas.getContext("2d");
  var statusEl = document.getElementById("status");
  var scoreEl = document.getElementById("score");
  var modeEl = document.getElementById("mode");
  var board = [], history = [], turn = 1, gameOver = false, winLine = [], lastMove = null;
  var wins = { 1: 0, 2: 0 }, aiTimer = 0, thinking = false;

  function newGame() {
    board = [];
    for (var r = 0; r < N; r++) {
      var row = [];
      for (var c = 0; c < N; c++) row.push(0);
      board.push(row);
    }
    history = []; turn = 1; gameOver = false; winLine = []; lastMove = null; thinking = false;
    if (aiTimer) { clearTimeout(aiTimer); aiTimer = 0; }
    updateStatus(); draw();
  }
  function updateStatus() {
    if (gameOver) return;
    if (turn === 1) statusEl.textContent = "黑棋走";
    else statusEl.textContent = (modeEl.value === "ai" ? "白棋（电脑）思考中…" : "白棋走");
    scoreEl.textContent = "黑 " + wins[1] + " : " + wins[2] + " 白";
  }
  function pos(r, c) { return [MARGIN + c * GAP, MARGIN + r * GAP]; }
  function draw() {
    var w = canvas.width, h = canvas.height;
    var g = ctx.createLinearGradient(0, 0, w, h);
    g.addColorStop(0, "#e2c17c"); g.addColorStop(1, "#c99f52");
    ctx.fillStyle = g; ctx.fillRect(0, 0, w, h);
    ctx.strokeStyle = "#5f431c"; ctx.lineWidth = 1;
    for (var i = 0; i < N; i++) {
      var p = pos(i, 0), q = pos(i, N - 1);
      ctx.beginPath(); ctx.moveTo(p[0], p[1]); ctx.lineTo(q[0], q[1]); ctx.stroke();
      var p2 = pos(0, i), q2 = pos(N - 1, i);
      ctx.beginPath(); ctx.moveTo(p2[0], p2[1]); ctx.lineTo(q2[0], q2[1]); ctx.stroke();
    }
    ctx.fillStyle = "#4a3314";
    [[3,3],[3,11],[11,3],[11,11],[7,7]].forEach(function (pt) {
      var xy = pos(pt[0], pt[1]);
      ctx.beginPath(); ctx.arc(xy[0], xy[1], 3, 0, Math.PI * 2); ctx.fill();
    });
    for (var r = 0; r < N; r++) for (var c = 0; c < N; c++) if (board[r][c]) drawStone(r, c, board[r][c]);
    if (lastMove) {
      var lm = pos(lastMove[0], lastMove[1]);
      ctx.strokeStyle = lastMove[2] === 1 ? "#ffe36e" : "#c0392b";
      ctx.lineWidth = 2;
      ctx.beginPath(); ctx.arc(lm[0], lm[1], 4, 0, Math.PI * 2); ctx.stroke();
    }
    if (winLine.length) {
      var a = pos(winLine[0][0], winLine[0][1]), b = pos(winLine[4][0], winLine[4][1]);
      ctx.strokeStyle = "#e53935"; ctx.lineWidth = 4; ctx.lineCap = "round";
      ctx.beginPath(); ctx.moveTo(a[0], a[1]); ctx.lineTo(b[0], b[1]); ctx.stroke();
    }
  }
  function drawStone(r, c, color) {
    var xy = pos(r, c), x = xy[0], y = xy[1], rad = GAP * 0.43;
    ctx.save();
    ctx.shadowColor = "rgba(0,0,0,.35)"; ctx.shadowBlur = 4; ctx.shadowOffsetX = 1.5; ctx.shadowOffsetY = 1.5;
    var g = ctx.createRadialGradient(x - rad * 0.35, y - rad * 0.35, rad * 0.1, x, y, rad);
    if (color === 1) { g.addColorStop(0, "#6a6a6a"); g.addColorStop(0.5, "#232323"); g.addColorStop(1, "#050505"); }
    else { g.addColorStop(0, "#ffffff"); g.addColorStop(0.65, "#ecebe6"); g.addColorStop(1, "#b9b6ae"); }
    ctx.fillStyle = g;
    ctx.beginPath(); ctx.arc(x, y, rad, 0, Math.PI * 2); ctx.fill();
    ctx.restore();
  }
  function checkWin(r, c, color) {
    var dirs = [[1,0],[0,1],[1,1],[1,-1]];
    for (var d = 0; d < 4; d++) {
      var dr = dirs[d][0], dc = dirs[d][1], cells = [[r, c]];
      for (var s = -1; s <= 1; s += 2) {
        var rr = r + dr * s, cc = c + dc * s;
        while (rr >= 0 && rr < N && cc >= 0 && cc < N && board[rr][cc] === color) {
          cells.push([rr, cc]); rr += dr * s; cc += dc * s;
        }
      }
      if (cells.length >= 5) {
        cells.sort(function (a, b) { return (a[0] - b[0]) || (a[1] - b[1]); });
        var line = [];
        for (var i = 0; i < cells.length; i++) {
          if (!line.length) line.push(cells[i]);
          else {
            var prev = line[line.length - 1];
            if (Math.abs(cells[i][0] - prev[0]) <= 1 && Math.abs(cells[i][1] - prev[1]) <= 1) line.push(cells[i]);
            else { if (line.length >= 5) break; line = [cells[i]]; }
          }
        }
        if (line.length >= 5) { winLine = line.slice(0, 5); return true; }
      }
    }
    return false;
  }
  function place(r, c) {
    if (gameOver || r < 0 || r >= N || c < 0 || c >= N || board[r][c]) return false;
    board[r][c] = turn;
    history.push([r, c, turn]);
    lastMove = [r, c, turn];
    if (checkWin(r, c, turn)) {
      gameOver = true; wins[turn]++;
      statusEl.textContent = (turn === 1 ? "黑棋" : "白棋") + "获胜！";
      scoreEl.textContent = "黑 " + wins[1] + " : " + wins[2] + " 白";
      draw(); return true;
    }
    turn = 3 - turn;
    draw(); updateStatus();
    return true;
  }
  function scorePoint(r, c, color) {
    var dirs = [[1,0],[0,1],[1,1],[1,-1]], total = 0;
    for (var d = 0; d < 4; d++) {
      var dr = dirs[d][0], dc = dirs[d][1], cnt = 1, open = 0;
      var rr = r + dr, cc = c + dc;
      while (rr >= 0 && rr < N && cc >= 0 && cc < N && board[rr][cc] === color) { cnt++; rr += dr; cc += dc; }
      if (rr >= 0 && rr < N && cc >= 0 && cc < N && board[rr][cc] === 0) { open++; }
      rr = r - dr; cc = c - dc;
      while (rr >= 0 && rr < N && cc >= 0 && cc < N && board[rr][cc] === color) { cnt++; rr -= dr; cc -= dc; }
      if (rr >= 0 && rr < N && cc >= 0 && cc < N && board[rr][cc] === 0) { open++; }
      var s = 0;
      if (cnt >= 5) s = 10000000;
      else if (cnt === 4) s = open === 2 ? 1000000 : (open === 1 ? 120000 : 0);
      else if (cnt === 3) s = open === 2 ? 20000 : (open === 1 ? 2500 : 0);
      else if (cnt === 2) s = open === 2 ? 900 : (open === 1 ? 150 : 0);
      else if (cnt === 1) s = open === 2 ? 40 : 8;
      total += s;
    }
    return total;
  }
  function aiMove() {
    if (gameOver || modeEl.value !== "ai" || turn !== 2) return;
    var best = [], bestScore = -1;
    for (var r = 0; r < N; r++) for (var c = 0; c < N; c++) {
      if (board[r][c]) continue;
      var near = false;
      for (var dr = -2; dr <= 2 && !near; dr++) for (var dc = -2; dc <= 2; dc++) {
        var rr = r + dr, cc = c + dc;
        if (rr >= 0 && rr < N && cc >= 0 && cc < N && board[rr][cc]) { near = true; break; }
      }
      if (!near && history.length) continue;
      var sc = scorePoint(r, c, 2) * 1.06 + scorePoint(r, c, 1) + (7 - Math.abs(r - 7) - Math.abs(c - 7)) * 2;
      if (sc > bestScore) { bestScore = sc; best = [[r, c]]; }
      else if (sc === bestScore) best.push([r, c]);
    }
    if (!best.length) return;
    var pick = best[Math.floor(Math.random() * best.length)];
    place(pick[0], pick[1]);
  }
  function clickAt(ev) {
    if (gameOver || thinking) return;
    if (modeEl.value === "ai" && turn === 2) return;
    var rect = canvas.getBoundingClientRect();
    var x = (ev.clientX - rect.left) * (canvas.width / rect.width);
    var y = (ev.clientY - rect.top) * (canvas.height / rect.height);
    var c = Math.round((x - MARGIN) / GAP), r = Math.round((y - MARGIN) / GAP);
    if (r < 0 || r >= N || c < 0 || c >= N) return;
    var xy = pos(r, c);
    if (Math.hypot(x - xy[0], y - xy[1]) > GAP * 0.48) return;
    if (!place(r, c)) return;
    if (!gameOver && modeEl.value === "ai" && turn === 2) {
      thinking = true; updateStatus();
      aiTimer = setTimeout(function () { aiTimer = 0; thinking = false; aiMove(); }, 220);
    }
  }
  function undo() {
    if (thinking || !history.length) return;
    var steps = (modeEl.value === "ai" && history.length >= 2) ? 2 : 1;
    for (var i = 0; i < steps && history.length; i++) {
      var h = history.pop();
      board[h[0]][h[1]] = 0;
      turn = h[2];
    }
    gameOver = false; winLine = []; lastMove = history.length ? (function (h) { return [h[0], h[1], h[2]]; })(history[history.length - 1]) : null;
    draw(); updateStatus();
  }
  canvas.addEventListener("click", clickAt);
  document.getElementById("btn-new").addEventListener("click", newGame);
  document.getElementById("btn-undo").addEventListener("click", undo);
  modeEl.addEventListener("change", newGame);
  document.getElementById("close-win").addEventListener("click", function () { OKDE.call("shell.requestClose", {}).catch(function () {}); });
  newGame();
})();
