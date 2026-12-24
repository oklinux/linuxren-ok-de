(function () {
  "use strict";
  var ROWS = 10, COLS = 9, CELL = 56, MX = 42, MY = 42;
  var canvas = document.getElementById("board"), ctx = canvas.getContext("2d");
  var statusEl = document.getElementById("status"), modeEl = document.getElementById("mode");
  var NAMES = {
    r: { K: "帅", A: "仕", B: "相", N: "马", R: "车", C: "炮", P: "兵" },
    b: { K: "将", A: "士", B: "象", N: "马", R: "车", C: "炮", P: "卒" }
  };
  var VALUES = { K: 100000, R: 900, C: 450, N: 400, B: 200, A: 200, P: 100 };
  var board = [], turn = "r", selected = null, legalTargets = [], lastMove = null;
  var history = [], gameOver = false, aiTimer = 0, thinking = false;

  function emptyBoard() {
    var b = [];
    for (var r = 0; r < ROWS; r++) { var row = []; for (var c = 0; c < COLS; c++) row.push(null); b.push(row); }
    return b;
  }
  function copyBoard(b) { return b.map(function (row) { return row.slice(); }); }
  function initBoard() {
    var b = emptyBoard();
    var back = ["R","N","B","A","K","A","B","N","R"];
    for (var c = 0; c < COLS; c++) { b[0][c] = "b" + back[c]; b[9][c] = "r" + back[c]; }
    b[2][1] = "bC"; b[2][7] = "bC"; b[7][1] = "rC"; b[7][7] = "rC";
    for (var c2 = 0; c2 < COLS; c2 += 2) { b[3][c2] = "bP"; b[6][c2] = "rP"; }
    return b;
  }
  function inBoard(r, c) { return r >= 0 && r < ROWS && c >= 0 && c < COLS; }
  function inPalace(r, c, color) {
    if (c < 3 || c > 5) return false;
    return color === "b" ? (r >= 0 && r <= 2) : (r >= 7 && r <= 9);
  }
  function colorOf(p) { return p ? p[0] : ""; }
  function typeOf(p) { return p ? p[1] : ""; }
  function addIf(b, r, c, color, out) {
    if (!inBoard(r, c)) return false;
    var p = b[r][c];
    if (!p) { out.push([r, c]); return false; }
    if (p[0] !== color) out.push([r, c]);
    return true;
  }
  function genMoves(b, r, c) {
    var p = b[r][c];
    if (!p) return [];
    var color = p[0], type = p[1], out = [], i, rr, cc, q;
    if (type === "R") {
      var dirs = [[1,0],[-1,0],[0,1],[0,-1]];
      for (i = 0; i < 4; i++) {
        rr = r + dirs[i][0]; cc = c + dirs[i][1];
        while (inBoard(rr, cc)) {
          q = b[rr][cc];
          if (!q) out.push([rr, cc]);
          else { if (q[0] !== color) out.push([rr, cc]); break; }
          rr += dirs[i][0]; cc += dirs[i][1];
        }
      }
    } else if (type === "C") {
      var cdirs = [[1,0],[-1,0],[0,1],[0,-1]];
      for (i = 0; i < 4; i++) {
        rr = r + cdirs[i][0]; cc = c + cdirs[i][1];
        var jumped = false;
        while (inBoard(rr, cc)) {
          q = b[rr][cc];
          if (!jumped) {
            if (!q) out.push([rr, cc]);
            else jumped = true;
          } else if (q) {
            if (q[0] !== color) out.push([rr, cc]);
            break;
          }
          rr += cdirs[i][0]; cc += cdirs[i][1];
        }
      }
    } else if (type === "N") {
      var no = [[-2,-1],[-2,1],[-1,-2],[-1,2],[1,-2],[1,2],[2,-1],[2,1]];
      for (i = 0; i < 8; i++) {
        var dr = no[i][0], dc = no[i][1];
        var lr = r + (Math.abs(dr) === 2 ? dr / 2 : 0);
        var lc = c + (Math.abs(dc) === 2 ? dc / 2 : 0);
        if (inBoard(lr, lc) && !b[lr][lc]) addIf(b, r + dr, c + dc, color, out);
      }
    } else if (type === "B") {
      var bo = [[-2,-2],[-2,2],[2,-2],[2,2]];
      for (i = 0; i < 4; i++) {
        var br = r + bo[i][0], bc = c + bo[i][1];
        if (!inBoard(br, bc)) continue;
        if (color === "r" && br < 5) continue;
        if (color === "b" && br > 4) continue;
        if (b[r + bo[i][0] / 2][c + bo[i][1] / 2]) continue;
        addIf(b, br, bc, color, out);
      }
    } else if (type === "A") {
      var ao = [[-1,-1],[-1,1],[1,-1],[1,1]];
      for (i = 0; i < 4; i++) {
        var ar = r + ao[i][0], ac = c + ao[i][1];
        if (inPalace(ar, ac, color)) addIf(b, ar, ac, color, out);
      }
    } else if (type === "K") {
      var ko = [[-1,0],[1,0],[0,-1],[0,1]];
      for (i = 0; i < 4; i++) {
        var kr = r + ko[i][0], kc = c + ko[i][1];
        if (inPalace(kr, kc, color)) addIf(b, kr, kc, color, out);
      }
    } else if (type === "P") {
      var forward = color === "r" ? -1 : 1;
      addIf(b, r + forward, c, color, out);
      var crossed = color === "r" ? r <= 4 : r >= 5;
      if (crossed) { addIf(b, r, c - 1, color, out); addIf(b, r, c + 1, color, out); }
    }
    return out;
  }
  function findGeneral(b, color) {
    for (var r = 0; r < ROWS; r++) for (var c = 0; c < COLS; c++) {
      if (b[r][c] === color + "K") return [r, c];
    }
    return null;
  }
  function isInCheck(b, color) {
    var g = findGeneral(b, color);
    if (!g) return true;
    var opp = color === "r" ? "b" : "r";
    var og = findGeneral(b, opp);
    if (og && og[1] === g[1]) {
      var lo = Math.min(og[0], g[0]), hi = Math.max(og[0], g[0]), blocked = false;
      for (var rr = lo + 1; rr < hi; rr++) if (b[rr][g[1]]) { blocked = true; break; }
      if (!blocked) return true;
    }
    for (var r = 0; r < ROWS; r++) for (var c = 0; c < COLS; c++) {
      var p = b[r][c];
      if (!p || p[0] !== opp) continue;
      var ms = genMoves(b, r, c);
      for (var i = 0; i < ms.length; i++) {
        if (ms[i][0] === g[0] && ms[i][1] === g[1]) return true;
      }
    }
    return false;
  }
  function applyMove(b, fr, fc, tr, tc) {
    var nb = copyBoard(b);
    nb[tr][tc] = nb[fr][fc];
    nb[fr][fc] = null;
    return nb;
  }
  function legalMovesFrom(b, r, c) {
    var p = b[r][c];
    if (!p) return [];
    var raw = genMoves(b, r, c), out = [];
    for (var i = 0; i < raw.length; i++) {
      var nb = applyMove(b, r, c, raw[i][0], raw[i][1]);
      if (!isInCheck(nb, p[0])) out.push(raw[i]);
    }
    return out;
  }
  function allLegalMoves(b, color) {
    var out = [];
    for (var r = 0; r < ROWS; r++) for (var c = 0; c < COLS; c++) {
      var p = b[r][c];
      if (!p || p[0] !== color) continue;
      var ms = legalMovesFrom(b, r, c);
      for (var i = 0; i < ms.length; i++) out.push({ fr: r, fc: c, tr: ms[i][0], tc: ms[i][1], piece: p });
    }
    return out;
  }
  function evaluate(b) {
    var score = 0;
    for (var r = 0; r < ROWS; r++) for (var c = 0; c < COLS; c++) {
      var p = b[r][c];
      if (!p) continue;
      var color = p[0], type = p[1], v = VALUES[type] || 0;
      if (type === "P") {
        if (color === "r" && r <= 4) v += 70;
        if (color === "b" && r >= 5) v += 70;
        v += color === "r" ? (6 - r) * 4 : (r - 3) * 4;
      } else if (type === "N" || type === "C") {
        v += (4 - Math.abs(c - 4)) * 4;
        v += color === "r" ? (9 - r) * 2 : r * 2;
      } else if (type === "R") {
        v += (4 - Math.abs(c - 4)) * 2;
      }
      score += color === "r" ? v : -v;
    }
    return score;
  }
  function search(b, depth, alpha, beta, color) {
    if (depth <= 0) return evaluate(b);
    var moves = allLegalMoves(b, color);
    if (!moves.length) return color === "b" ? 500000 + depth * 1000 : -500000 - depth * 1000;
    moves.sort(function (a, c) {
      var av = b[a.tr][a.tc] ? VALUES[b[a.tr][a.tc][1]] || 0 : 0;
      var cv = b[c.tr][c.tc] ? VALUES[b[c.tr][c.tc][1]] || 0 : 0;
      return cv - av;
    });
    if (color === "r") {
      var best = -Infinity;
      for (var i = 0; i < moves.length; i++) {
        var m = moves[i], nb = applyMove(b, m.fr, m.fc, m.tr, m.tc);
        var val = search(nb, depth - 1, alpha, beta, "b");
        if (val > best) best = val;
        if (best > alpha) alpha = best;
        if (alpha >= beta) break;
      }
      return best;
    } else {
      var worst = Infinity;
      for (var j = 0; j < moves.length; j++) {
        var m2 = moves[j], nb2 = applyMove(b, m2.fr, m2.fc, m2.tr, m2.tc);
        var val2 = search(nb2, depth - 1, alpha, beta, "r");
        if (val2 < worst) worst = val2;
        if (worst < beta) beta = worst;
        if (alpha >= beta) break;
      }
      return worst;
    }
  }
  function aiChoose() {
    var moves = allLegalMoves(board, "b");
    if (!moves.length) return null;
    var bestVal = Infinity, best = [];
    moves.sort(function (a, c) {
      var av = board[a.tr][a.tc] ? VALUES[board[a.tr][a.tc][1]] || 0 : 0;
      var cv = board[c.tr][c.tc] ? VALUES[board[c.tr][c.tc][1]] || 0 : 0;
      return cv - av;
    });
    for (var i = 0; i < moves.length; i++) {
      var m = moves[i], nb = applyMove(board, m.fr, m.fc, m.tr, m.tc);
      var val = search(nb, 2, -Infinity, Infinity, "r");
      if (val < bestVal) { bestVal = val; best = [m]; }
      else if (val === bestVal) best.push(m);
    }
    return best[Math.floor(Math.random() * best.length)];
  }
  function pos(r, c) { return [MX + c * CELL, MY + r * CELL]; }
  function draw() {
    var w = canvas.width, h = canvas.height;
    var g = ctx.createLinearGradient(0, 0, w, h);
    g.addColorStop(0, "#edd09a"); g.addColorStop(1, "#d9b169");
    ctx.fillStyle = g; ctx.fillRect(0, 0, w, h);
    ctx.strokeStyle = "#5a3b15"; ctx.lineWidth = 1.2;
    for (var r = 0; r < ROWS; r++) {
      var a = pos(r, 0), b = pos(r, COLS - 1);
      ctx.beginPath(); ctx.moveTo(a[0], a[1]); ctx.lineTo(b[0], b[1]); ctx.stroke();
    }
    for (var c = 0; c < COLS; c++) {
      if (c === 0 || c === COLS - 1) {
        var p1 = pos(0, c), p2 = pos(ROWS - 1, c);
        ctx.beginPath(); ctx.moveTo(p1[0], p1[1]); ctx.lineTo(p2[0], p2[1]); ctx.stroke();
      } else {
        var t1 = pos(0, c), t2 = pos(4, c), b1 = pos(5, c), b2 = pos(9, c);
        ctx.beginPath(); ctx.moveTo(t1[0], t1[1]); ctx.lineTo(t2[0], t2[1]); ctx.stroke();
        ctx.beginPath(); ctx.moveTo(b1[0], b1[1]); ctx.lineTo(b2[0], b2[1]); ctx.stroke();
      }
    }
    ctx.beginPath();
    var pa = pos(0,3), pb = pos(2,5); ctx.moveTo(pa[0], pa[1]); ctx.lineTo(pb[0], pb[1]);
    var pc = pos(0,5), pd = pos(2,3); ctx.moveTo(pc[0], pc[1]); ctx.lineTo(pd[0], pd[1]);
    var pe = pos(7,3), pf = pos(9,5); ctx.moveTo(pe[0], pe[1]); ctx.lineTo(pf[0], pf[1]);
    var pg = pos(7,5), ph = pos(9,3); ctx.moveTo(pg[0], pg[1]); ctx.lineTo(ph[0], ph[1]);
    ctx.stroke();
    ctx.fillStyle = "rgba(90,59,21,.55)"; ctx.font = "18px serif"; ctx.textAlign = "center"; ctx.textBaseline = "middle";
    var riverY = (pos(4, 0)[1] + pos(5, 0)[1]) / 2;
    ctx.fillText("楚  河", MX + 2 * CELL, riverY);
    ctx.fillText("汉  界", MX + 6 * CELL, riverY);
    if (lastMove) {
      [ [lastMove.fr, lastMove.fc], [lastMove.tr, lastMove.tc] ].forEach(function (q) {
        var xy = pos(q[0], q[1]);
        ctx.strokeStyle = "#2f6fb3"; ctx.lineWidth = 2;
        ctx.strokeRect(xy[0] - CELL * 0.42, xy[1] - CELL * 0.42, CELL * 0.84, CELL * 0.84);
      });
    }
    for (var r2 = 0; r2 < ROWS; r2++) for (var c2 = 0; c2 < COLS; c2++) {
      var p = board[r2][c2];
      if (p) drawPiece(r2, c2, p);
    }
    if (selected) {
      var sp = pos(selected[0], selected[1]);
      ctx.strokeStyle = "#f7b500"; ctx.lineWidth = 3;
      ctx.beginPath(); ctx.arc(sp[0], sp[1], CELL * 0.40, 0, Math.PI * 2); ctx.stroke();
      legalTargets.forEach(function (t) {
        var tp = pos(t[0], t[1]);
        ctx.fillStyle = board[t[0]][t[1]] ? "rgba(192,57,43,.55)" : "rgba(47,111,179,.55)";
        ctx.beginPath(); ctx.arc(tp[0], tp[1], board[t[0]][t[1]] ? CELL * 0.32 : 7, 0, Math.PI * 2); ctx.fill();
      });
    }
  }
  function drawPiece(r, c, p) {
    var xy = pos(r, c), x = xy[0], y = xy[1], rad = CELL * 0.40;
    var color = p[0], type = p[1];
    ctx.save();
    ctx.shadowColor = "rgba(0,0,0,.35)"; ctx.shadowBlur = 4; ctx.shadowOffsetX = 1.5; ctx.shadowOffsetY = 1.5;
    var g = ctx.createRadialGradient(x - rad * 0.35, y - rad * 0.35, rad * 0.15, x, y, rad);
    g.addColorStop(0, "#fff8e8"); g.addColorStop(0.72, "#efddba"); g.addColorStop(1, "#c8a46e");
    ctx.fillStyle = g;
    ctx.beginPath(); ctx.arc(x, y, rad, 0, Math.PI * 2); ctx.fill();
    ctx.restore();
    ctx.strokeStyle = color === "r" ? "#a53222" : "#2c2c2c"; ctx.lineWidth = 2;
    ctx.beginPath(); ctx.arc(x, y, rad - 1, 0, Math.PI * 2); ctx.stroke();
    ctx.fillStyle = color === "r" ? "#b3261e" : "#1f1f1f";
    ctx.font = "bold 26px serif"; ctx.textAlign = "center"; ctx.textBaseline = "middle";
    ctx.fillText(NAMES[color][type] || "?", x, y + 1);
  }
  function updateStatus(text) {
    if (text) { statusEl.textContent = text; return; }
    if (gameOver) return;
    if (thinking) statusEl.textContent = "黑方（电脑）思考中…";
    else statusEl.textContent = turn === "r" ? "红方走棋" : "黑方走棋";
  }
  function checkEnd() {
    var opp = turn === "r" ? "b" : "r";
    var any = allLegalMoves(board, opp).length > 0;
    if (!any) {
      gameOver = true;
      statusEl.textContent = (turn === "r" ? "红方" : "黑方") + "获胜！";
      return true;
    }
    if (isInCheck(board, opp)) {
      statusEl.textContent = (opp === "r" ? "红方" : "黑方") + "被将军！";
    }
    return false;
  }
  function doMove(fr, fc, tr, tc) {
    history.push({ board: copyBoard(board), turn: turn });
    board = applyMove(board, fr, fc, tr, tc);
    lastMove = { fr: fr, fc: fc, tr: tr, tc: tc };
    selected = null; legalTargets = [];
    turn = turn === "r" ? "b" : "r";
    draw();
    if (checkEnd()) return;
    var checkMsg = statusEl.textContent;
    updateStatus();
    if (checkMsg && checkMsg.indexOf("被将军") >= 0) statusEl.textContent = checkMsg;
    if (!gameOver && modeEl.value === "ai" && turn === "b") {
      thinking = true; updateStatus();
      aiTimer = setTimeout(function () { aiTimer = 0; aiTurn(); }, 260);
    }
  }
  function aiTurn() {
    if (gameOver || turn !== "b") return;
    var m = aiChoose();
    thinking = false;
    if (!m) { checkEnd(); return; }
    doMove(m.fr, m.fc, m.tr, m.tc);
  }
  function clickAt(ev) {
    if (gameOver || thinking) return;
    if (modeEl.value === "ai" && turn === "b") return;
    var rect = canvas.getBoundingClientRect();
    var x = (ev.clientX - rect.left) * (canvas.width / rect.width);
    var y = (ev.clientY - rect.top) * (canvas.height / rect.height);
    var c = Math.round((x - MX) / CELL), r = Math.round((y - MY) / CELL);
    if (!inBoard(r, c)) return;
    var xy = pos(r, c);
    if (Math.hypot(x - xy[0], y - xy[1]) > CELL * 0.45) return;
    var p = board[r][c];
    if (selected) {
      for (var i = 0; i < legalTargets.length; i++) {
        if (legalTargets[i][0] === r && legalTargets[i][1] === c) {
          doMove(selected[0], selected[1], r, c);
          return;
        }
      }
    }
    if (p && p[0] === turn) {
      selected = [r, c];
      legalTargets = legalMovesFrom(board, r, c);
      draw();
    } else {
      selected = null; legalTargets = []; draw();
    }
  }
  function undo() {
    if (thinking) return;
    if (aiTimer) { clearTimeout(aiTimer); aiTimer = 0; }
    if (!history.length) return;
    var h = history.pop();
    board = h.board; turn = h.turn;
    if (modeEl.value === "ai" && turn === "b" && history.length) {
      var h2 = history.pop();
      board = h2.board; turn = h2.turn;
    }
    gameOver = false; selected = null; legalTargets = []; lastMove = null;
    draw(); updateStatus();
  }
  function newGame() {
    if (aiTimer) { clearTimeout(aiTimer); aiTimer = 0; }
    board = initBoard(); turn = "r"; selected = null; legalTargets = []; lastMove = null;
    history = []; gameOver = false; thinking = false;
    draw(); updateStatus();
  }
  canvas.addEventListener("click", clickAt);
  document.getElementById("btn-new").addEventListener("click", newGame);
  document.getElementById("btn-undo").addEventListener("click", undo);
  modeEl.addEventListener("change", newGame);
  document.getElementById("close-win").addEventListener("click", function () { OKDE.call("shell.requestClose", {}).catch(function () {}); });
  newGame();
})();
