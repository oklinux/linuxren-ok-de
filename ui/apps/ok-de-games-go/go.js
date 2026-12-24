(function () {
  "use strict";
  var N = 9, SIZE = 540, MARGIN = 38, GAP = (SIZE - MARGIN * 2) / (N - 1), KOMI = 6.5;
  var canvas = document.getElementById("board"), ctx = canvas.getContext("2d");
  var statusEl = document.getElementById("status"), infoEl = document.getElementById("info"), modeEl = document.getElementById("mode");
  var board = [], turn = 1, captures = { 1: 0, 2: 0 }, passCount = 0;
  var koPrevHash = "", gameOver = false, history = [], lastMove = null, aiTimer = 0, thinking = false;
  var resultText = "";

  function emptyBoard() {
    var b = [];
    for (var r = 0; r < N; r++) { var row = []; for (var c = 0; c < N; c++) row.push(0); b.push(row); }
    return b;
  }
  function copyBoard(b) { return b.map(function (row) { return row.slice(); }); }
  function hashBoard(b) { var s = ""; for (var r = 0; r < N; r++) for (var c = 0; c < N; c++) s += b[r][c]; return s; }
  function neighbors(r, c) {
    var out = [];
    if (r > 0) out.push([r - 1, c]);
    if (r < N - 1) out.push([r + 1, c]);
    if (c > 0) out.push([r, c - 1]);
    if (c < N - 1) out.push([r, c + 1]);
    return out;
  }
  function groupInfo(b, r, c) {
    var color = b[r][c], stack = [[r, c]], seen = {}, stones = [], liberties = {};
    seen[r + "," + c] = true;
    while (stack.length) {
      var cur = stack.pop(); stones.push(cur);
      var nb = neighbors(cur[0], cur[1]);
      for (var i = 0; i < nb.length; i++) {
        var rr = nb[i][0], cc = nb[i][1], v = b[rr][cc];
        if (v === 0) liberties[rr + "," + cc] = true;
        else if (v === color && !seen[rr + "," + cc]) { seen[rr + "," + cc] = true; stack.push([rr, cc]); }
      }
    }
    return { stones: stones, liberties: Object.keys(liberties) };
  }
  function tryMove(b, r, c, color) {
    if (r < 0 || r >= N || c < 0 || c >= N || b[r][c] !== 0) return null;
    var nb = copyBoard(b);
    nb[r][c] = color;
    var opp = 3 - color, captured = 0, checked = {};
    var adj = neighbors(r, c);
    for (var i = 0; i < adj.length; i++) {
      var ar = adj[i][0], ac = adj[i][1];
      if (nb[ar][ac] !== opp || checked[ar + "," + ac]) continue;
      var gi = groupInfo(nb, ar, ac);
      if (gi.liberties.length === 0) {
        gi.stones.forEach(function (st) { nb[st[0]][st[1]] = 0; checked[st[0] + "," + st[1]] = true; });
        captured += gi.stones.length;
      }
    }
    var own = groupInfo(nb, r, c);
    if (own.liberties.length === 0) return null;
    var h = hashBoard(nb);
    if (h === koPrevHash) return null;
    return { board: nb, captured: captured, hash: h };
  }
  function draw() {
    var w = canvas.width, h = canvas.height;
    var g = ctx.createLinearGradient(0, 0, w, h);
    g.addColorStop(0, "#e5c27e"); g.addColorStop(1, "#cb9f52");
    ctx.fillStyle = g; ctx.fillRect(0, 0, w, h);
    ctx.strokeStyle = "#5a3d16"; ctx.lineWidth = 1;
    for (var i = 0; i < N; i++) {
      var a = pos(i, 0), b = pos(i, N - 1);
      ctx.beginPath(); ctx.moveTo(a[0], a[1]); ctx.lineTo(b[0], b[1]); ctx.stroke();
      var a2 = pos(0, i), b2 = pos(N - 1, i);
      ctx.beginPath(); ctx.moveTo(a2[0], a2[1]); ctx.lineTo(b2[0], b2[1]); ctx.stroke();
    }
    ctx.fillStyle = "#3f2c10";
    [[2,2],[2,6],[6,2],[6,6],[4,4]].forEach(function (pt) {
      var xy = pos(pt[0], pt[1]);
      ctx.beginPath(); ctx.arc(xy[0], xy[1], 3.2, 0, Math.PI * 2); ctx.fill();
    });
    for (var r = 0; r < N; r++) for (var c = 0; c < N; c++) if (board[r][c]) drawStone(r, c, board[r][c]);
    if (lastMove) {
      var lm = pos(lastMove[0], lastMove[1]);
      ctx.strokeStyle = lastMove[2] === 1 ? "#ffe36e" : "#c0392b";
      ctx.lineWidth = 2;
      ctx.beginPath(); ctx.arc(lm[0], lm[1], 4, 0, Math.PI * 2); ctx.stroke();
    }
    if (gameOver && resultText) {
      ctx.fillStyle = "rgba(0,0,0,.55)"; ctx.fillRect(0, 0, w, h);
      ctx.fillStyle = "#fff"; ctx.font = "bold 26px sans-serif"; ctx.textAlign = "center"; ctx.textBaseline = "middle";
      ctx.fillText("对局结束", w / 2, h / 2 - 34);
      ctx.font = "bold 22px sans-serif";
      ctx.fillText(resultText, w / 2, h / 2 + 8);
      ctx.font = "14px sans-serif";
      ctx.fillText("点击「重新开始」再来一局", w / 2, h / 2 + 48);
    }
  }
  function pos(r, c) { return [MARGIN + c * GAP, MARGIN + r * GAP]; }
  function drawStone(r, c, color) {
    var xy = pos(r, c), x = xy[0], y = xy[1], rad = GAP * 0.44;
    ctx.save();
    ctx.shadowColor = "rgba(0,0,0,.38)"; ctx.shadowBlur = 4; ctx.shadowOffsetX = 1.5; ctx.shadowOffsetY = 1.5;
    var g = ctx.createRadialGradient(x - rad * 0.35, y - rad * 0.35, rad * 0.1, x, y, rad);
    if (color === 1) { g.addColorStop(0, "#666"); g.addColorStop(0.5, "#222"); g.addColorStop(1, "#050505"); }
    else { g.addColorStop(0, "#fff"); g.addColorStop(0.65, "#ecebe6"); g.addColorStop(1, "#b9b6ae"); }
    ctx.fillStyle = g;
    ctx.beginPath(); ctx.arc(x, y, rad, 0, Math.PI * 2); ctx.fill();
    ctx.restore();
  }
  function updateInfo() {
    infoEl.textContent = "提子 " + captures[1] + ":" + captures[2] + " · 贴目" + KOMI;
  }
  function updateStatus() {
    if (gameOver) return;
    if (thinking) statusEl.textContent = "白棋（电脑）思考中…";
    else statusEl.textContent = turn === 1 ? "黑棋走" : (modeEl.value === "ai" ? "白棋（电脑）" : "白棋走");
    updateInfo();
  }
  function areaScore(b) {
    var seen = {}, black = 0, white = 0, terrB = 0, terrW = 0;
    for (var r = 0; r < N; r++) for (var c = 0; c < N; c++) {
      if (b[r][c] === 1) black++;
      else if (b[r][c] === 2) white++;
      else if (!seen[r + "," + c]) {
        var stack = [[r, c]], region = [], border = {};
        seen[r + "," + c] = true;
        while (stack.length) {
          var cur = stack.pop(); region.push(cur);
          var nb = neighbors(cur[0], cur[1]);
          for (var i = 0; i < nb.length; i++) {
            var rr = nb[i][0], cc = nb[i][1], v = b[rr][cc], key = rr + "," + cc;
            if (v === 0 && !seen[key]) { seen[key] = true; stack.push([rr, cc]); }
            else if (v !== 0) border[v] = true;
          }
        }
        if (border[1] && !border[2]) terrB += region.length;
        else if (border[2] && !border[1]) terrW += region.length;
      }
    }
    return { black: black + terrB, white: white + terrW + KOMI, terrB: terrB, terrW: terrW, stonesB: black, stonesW: white };
  }
  function endGameByPass() {
    gameOver = true; resultText = "";
    var s = areaScore(board);
    var diff = s.black - s.white;
    if (Math.abs(diff) < 0.01) resultText = "和棋（黑 " + s.black + " : 白 " + s.white.toFixed(1) + "）";
    else if (diff > 0) resultText = "黑胜 " + diff.toFixed(1) + " 目";
    else resultText = "白胜 " + (-diff).toFixed(1) + " 目";
    statusEl.textContent = "对局结束 · " + resultText;
    draw();
  }
  function passMove() {
    if (gameOver) return;
    lastMove = null;
    passCount++;
    if (passCount >= 2) { endGameByPass(); return; }
    turn = 3 - turn;
    draw(); updateStatus();
    if (!gameOver && modeEl.value === "ai" && turn === 2) scheduleAI();
  }
  function scheduleAI() {
    if (aiTimer) clearTimeout(aiTimer);
    thinking = true; updateStatus();
    aiTimer = setTimeout(function () { aiTimer = 0; aiMove(); }, 240);
  }
  function eyeLike(b, r, c, color) {
    var nbs = neighbors(r, c), ownAdj = 0;
    for (var i = 0; i < nbs.length; i++) {
      var v = b[nbs[i][0]][nbs[i][1]];
      if (v === color) ownAdj++; else if (v !== 0) return false;
    }
    if (ownAdj < nbs.length) return false;
    var diagBad = 0, diagOwn = 0;
    [[-1,-1],[-1,1],[1,-1],[1,1]].forEach(function (d) {
      var rr = r + d[0], cc = c + d[1];
      if (rr >= 0 && rr < N && cc >= 0 && cc < N) {
        if (b[rr][cc] === 3 - color) diagBad++;
        else if (b[rr][cc] === color) diagOwn++;
      }
    });
    return diagBad === 0 && ownAdj >= 2;
  }
  function aiMove() {
    if (gameOver || turn !== 2) return;
    var candidates = [], boardScore = areaScore(board);
    var rawWhite = boardScore.white - KOMI;
    var whiteAhead = rawWhite - boardScore.black > 3;
    if (passCount === 1 && whiteAhead) { thinking = false; passMove(); return; }
    for (var r = 0; r < N; r++) for (var c = 0; c < N; c++) {
      if (board[r][c] !== 0) continue;
      var res = tryMove(board, r, c, 2);
      if (!res) continue;
      if (eyeLike(board, r, c, 2)) continue;
      var score = res.captured * 22;
      var own = groupInfo(res.board, r, c);
      score += Math.min(own.liberties.length, 6) * 2.2;
      if (own.liberties.length === 1) score -= 14;
      if (own.liberties.length === 2) score -= 3;
      var oppAtari = 0, adj = neighbors(r, c);
      for (var i = 0; i < adj.length; i++) {
        var ar = adj[i][0], ac = adj[i][1];
        if (res.board[ar][ac] === 1) {
          var og = groupInfo(res.board, ar, ac);
          if (og.liberties.length === 1) oppAtari++;
          if (og.liberties.length === 2) score += 3;
        }
      }
      score += oppAtari * 10;
      score += (4 - Math.abs(r - 4) - Math.abs(c - 4)) * 0.7;
      if ((r === 4 && c === 4) || ((r === 2 || r === 6) && (c === 2 || c === 6))) score += 5;
      score += Math.random() * 2.2;
      candidates.push({ r: r, c: c, score: score });
    }
    if (!candidates.length) { thinking = false; passMove(); return; }
    candidates.sort(function (a, b) { return b.score - a.score; });
    var best = candidates[0];
    if (best.score < 2 && passCount === 1) { thinking = false; passMove(); return; }
    thinking = false;
    var res2 = tryMove(board, best.r, best.c, 2);
    if (!res2) { passMove(); return; }
    koPrevHash = hashBoard(board);
    history.push({ board: copyBoard(board), turn: turn, captures: { 1: captures[1], 2: captures[2] }, passCount: passCount, koPrevHash: koPrevHash, lastMove: lastMove });
    board = res2.board; captures[2] += res2.captured; passCount = 0;
    lastMove = [best.r, best.c, 2]; turn = 1;
    draw(); updateStatus();
  }
  function placeHuman(r, c) {
    if (gameOver || thinking) return;
    if (modeEl.value === "ai" && turn !== 1) return;
    var res = tryMove(board, r, c, turn);
    if (!res) return;
    koPrevHash = hashBoard(board);
    history.push({ board: copyBoard(board), turn: turn, captures: { 1: captures[1], 2: captures[2] }, passCount: passCount, koPrevHash: koPrevHash, lastMove: lastMove });
    board = res.board; captures[turn] += res.captured; passCount = 0;
    lastMove = [r, c, turn]; turn = 3 - turn;
    draw(); updateStatus();
    if (!gameOver && modeEl.value === "ai" && turn === 2) scheduleAI();
  }
  function clickAt(ev) {
    if (gameOver || thinking) return;
    if (modeEl.value === "ai" && turn !== 1) return;
    var rect = canvas.getBoundingClientRect();
    var x = (ev.clientX - rect.left) * (canvas.width / rect.width);
    var y = (ev.clientY - rect.top) * (canvas.height / rect.height);
    var c = Math.round((x - MARGIN) / GAP), r = Math.round((y - MARGIN) / GAP);
    if (r < 0 || r >= N || c < 0 || c >= N) return;
    var xy = pos(r, c);
    if (Math.hypot(x - xy[0], y - xy[1]) > GAP * 0.48) return;
    placeHuman(r, c);
  }
  function undo() {
    if (thinking) return;
    if (aiTimer) { clearTimeout(aiTimer); aiTimer = 0; }
    if (!history.length) return;
    var h = history.pop();
    board = h.board; turn = h.turn; captures = h.captures; passCount = h.passCount; koPrevHash = h.koPrevHash; lastMove = h.lastMove;
    if (modeEl.value === "ai" && turn === 2 && history.length) {
      var h2 = history.pop();
      board = h2.board; turn = h2.turn; captures = h2.captures; passCount = h2.passCount; koPrevHash = h2.koPrevHash; lastMove = h2.lastMove;
    }
    gameOver = false; resultText = "";
    draw(); updateStatus();
  }
  function newGame() {
    if (aiTimer) { clearTimeout(aiTimer); aiTimer = 0; }
    board = emptyBoard(); turn = 1; captures = { 1: 0, 2: 0 }; passCount = 0; koPrevHash = "";
    gameOver = false; resultText = ""; history = []; lastMove = null; thinking = false;
    draw(); updateStatus();
  }
  canvas.addEventListener("click", clickAt);
  document.getElementById("btn-new").addEventListener("click", newGame);
  document.getElementById("btn-pass").addEventListener("click", passMove);
  document.getElementById("btn-undo").addEventListener("click", undo);
  modeEl.addEventListener("change", newGame);
  document.getElementById("close-win").addEventListener("click", function () { OKDE.call("shell.requestClose", {}).catch(function () {}); });
  newGame();
})();
