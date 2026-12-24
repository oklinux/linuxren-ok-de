(function () {
  "use strict";

  var handRow = document.getElementById("hand-row");
  var controls = document.getElementById("controls");
  var lastPlayEl = document.getElementById("last-play");
  var centerTip = document.getElementById("center-tip");
  var roundStatus = document.getElementById("round-status");
  var bottomCardsEl = document.getElementById("bottom-cards");
  var scoreEl = document.getElementById("score");
  var overlay = document.getElementById("overlay-win");
  var winText = document.getElementById("win-text");
  var winAgain = document.getElementById("win-again");

  var hands = [[], [], []];
  var bottom = [];
  var landlord = -1;
  var turn = 0;
  var lastPlay = null;
  var passCount = 0;
  var phase = "bid";
  var finished = false;
  var selected = {};
  var said = ["", "", ""];
  var wins = 0, losses = 0;
  var aiTimer = null;
  var names = ["你", "电脑 A", "电脑 B"];

  function rankLabel(r) {
    if (r <= 10) return String(r);
    return { 11: "J", 12: "Q", 13: "K", 14: "A", 15: "2", 16: "小王", 17: "大王" }[r];
  }

  function makeDeck() {
    var deck = [];
    var suits = ["♠", "♥", "♣", "♦"];
    var id = 0;
    for (var r = 3; r <= 15; r++) {
      for (var s = 0; s < 4; s++) {
        deck.push({ id: "c" + (id++), rank: r, suit: suits[s], red: s === 1 || s === 3 });
      }
    }
    deck.push({ id: "c" + (id++), rank: 16, suit: "", red: false, joker: "小王" });
    deck.push({ id: "c" + (id++), rank: 17, suit: "", red: true, joker: "大王" });
    return deck;
  }

  function shuffle(a) {
    for (var i = a.length - 1; i > 0; i--) {
      var j = Math.floor(Math.random() * (i + 1));
      var t = a[i]; a[i] = a[j]; a[j] = t;
    }
    return a;
  }

  function sortHand(h) {
    h.sort(function (a, b) { return a.rank - b.rank || (a.suit < b.suit ? -1 : 1); });
    return h;
  }

  function cardMini(c) {
    if (c.rank >= 16) return c.joker;
    return rankLabel(c.rank) + c.suit;
  }

  function analyze(cards) {
    if (!cards || !cards.length) return null;
    var ranks = cards.map(function (c) { return c.rank; }).sort(function (a, b) { return a - b; });
    var n = ranks.length;
    var cnt = {};
    ranks.forEach(function (r) { cnt[r] = (cnt[r] || 0) + 1; });
    var uniq = Object.keys(cnt).map(Number).sort(function (a, b) { return a - b; });
    if (n === 2 && uniq.length === 2 && uniq[0] === 16 && uniq[1] === 17)
      return { type: "rocket", power: 17, len: 2, label: "王炸" };
    if (n === 4 && uniq.length === 1 && cnt[uniq[0]] === 4)
      return { type: "bomb", power: uniq[0], len: 4, label: "炸弹" };
    if (n === 1) return { type: "single", power: ranks[0], len: 1, label: "单张" };
    if (n === 2 && uniq.length === 1) return { type: "pair", power: ranks[0], len: 2, label: "对子" };
    if (n === 3 && uniq.length === 1) return { type: "triple", power: ranks[0], len: 3, label: "三张" };
    if (n === 4 && uniq.length === 2) {
      for (var i = 0; i < uniq.length; i++) if (cnt[uniq[i]] === 3) return { type: "triple_single", power: uniq[i], len: 4, label: "三带一" };
    }
    if (n === 5 && uniq.length === 2) {
      var has3 = -1, has2 = false;
      for (var j = 0; j < uniq.length; j++) {
        if (cnt[uniq[j]] === 3) has3 = uniq[j];
        else if (cnt[uniq[j]] === 2) has2 = true;
      }
      if (has3 > 0 && has2) return { type: "triple_pair", power: has3, len: 5, label: "三带二" };
    }
    var allOne = uniq.every(function (r) { return cnt[r] === 1; });
    if (n >= 5 && allOne && uniq[uniq.length - 1] <= 14) {
      var ok = true;
      for (var k = 1; k < uniq.length; k++) if (uniq[k] !== uniq[k - 1] + 1) ok = false;
      if (ok) return { type: "straight", power: uniq[uniq.length - 1], len: n, label: "顺子" };
    }
    var allTwo = uniq.every(function (r) { return cnt[r] === 2; });
    if (n >= 6 && n % 2 === 0 && allTwo && uniq[uniq.length - 1] <= 14) {
      var ok2 = true;
      for (var m = 1; m < uniq.length; m++) if (uniq[m] !== uniq[m - 1] + 1) ok2 = false;
      if (ok2) return { type: "pair_straight", power: uniq[uniq.length - 1], len: uniq.length, label: "连对" };
    }
    return null;
  }

  function canBeat(cand, last) {
    if (!cand) return false;
    if (!last) return true;
    if (cand.type === "rocket") return last.type !== "rocket";
    if (last.type === "rocket") return false;
    if (cand.type === "bomb") {
      if (last.type === "bomb") return cand.power > last.power;
      return true;
    }
    if (last.type === "bomb") return false;
    return cand.type === last.type && cand.len === last.len && cand.power > last.power;
  }

  function generateMoves(hand) {
    var moves = [];
    var byRank = {};
    hand.forEach(function (c) {
      if (!byRank[c.rank]) byRank[c.rank] = [];
      byRank[c.rank].push(c);
    });
    var ranks = Object.keys(byRank).map(Number).sort(function (a, b) { return a - b; });
    ranks.forEach(function (r) {
      var arr = byRank[r];
      if (arr.length >= 1) moves.push(arr.slice(0, 1));
      if (arr.length >= 2) moves.push(arr.slice(0, 2));
      if (arr.length >= 3) moves.push(arr.slice(0, 3));
      if (arr.length >= 4) moves.push(arr.slice(0, 4));
    });
    if (byRank[16] && byRank[17]) moves.push([byRank[16][0], byRank[17][0]]);
    /* triple + single / pair */
    ranks.forEach(function (r) {
      if ((byRank[r] || []).length < 3) return;
      var triple = byRank[r].slice(0, 3);
      var foundSingle = null, foundPair = null;
      ranks.forEach(function (r2) {
        if (r2 === r) return;
        var a2 = byRank[r2];
        if (!foundSingle && a2.length >= 1) foundSingle = [a2[0]];
        if (!foundPair && a2.length >= 2) foundPair = a2.slice(0, 2);
      });
      if (foundSingle) moves.push(triple.concat(foundSingle));
      if (foundPair) moves.push(triple.concat(foundPair));
    });
    /* straights */
    for (var start = 3; start <= 10; start++) {
      for (var len = 5; start + len - 1 <= 14; len++) {
        var s = [], ok = true;
        for (var k = 0; k < len; k++) {
          var rr = start + k;
          if (!byRank[rr] || !byRank[rr].length) { ok = false; break; }
          s.push(byRank[rr][0]);
        }
        if (ok) moves.push(s);
      }
    }
    /* pair straights */
    for (var st = 3; st <= 12; st++) {
      for (var pl = 3; st + pl - 1 <= 14; pl++) {
        var ps = [], okp = true;
        for (var q = 0; q < pl; q++) {
          var pr = st + q;
          if (!byRank[pr] || byRank[pr].length < 2) { okp = false; break; }
          ps.push(byRank[pr][0]); ps.push(byRank[pr][1]);
        }
        if (okp) moves.push(ps);
      }
    }
    var seen = {};
    return moves.filter(function (cards) {
      var key = cards.map(function (c) { return c.id; }).sort().join(",");
      if (seen[key]) return false;
      seen[key] = true;
      return !!analyze(cards);
    });
  }

  function chooseAiMove(ai, last) {
    var hand = hands[ai];
    if (last && last.player !== undefined) {
      var lastIsFarmer = last.player !== landlord;
      var aiIsFarmer = ai !== landlord;
      if (lastIsFarmer && aiIsFarmer) return null; /* 不压队友 */
    }
    var moves = generateMoves(hand);
    var options = [];
    moves.forEach(function (cards) {
      var combo = analyze(cards);
      if (!combo) return;
      if (last && !canBeat(combo, last.combo)) return;
      var cost = combo.power * 100 + cards.length;
      if (combo.type === "bomb") cost += 5000;
      if (combo.type === "rocket") cost += 9000;
      if (!last) cost -= cards.length * 25; /* 主动出牌偏好长组合 */
      options.push({ cards: cards, combo: combo, cost: cost });
    });
    if (!options.length) return null;
    options.sort(function (a, b) { return a.cost - b.cost; });
    return options[0];
  }

  function removeCards(hand, cards) {
    var ids = {};
    cards.forEach(function (c) { ids[c.id] = true; });
    return hand.filter(function (c) { return !ids[c.id]; });
  }

  function showMsg(msg) {
    roundStatus.textContent = msg || "";
  }

  function renderCard(c, selectable, inPlay) {
    var d = document.createElement("div");
    d.className = "card " + (c.red ? "red" : "black") + (inPlay ? " in-play" : "") + (selected[c.id] ? " selected" : "");
    if (c.rank >= 16) {
      var rj = document.createElement("div");
      rj.className = "r";
      rj.style.fontSize = "12px";
      rj.textContent = c.joker;
      d.appendChild(rj);
      var sj = document.createElement("div");
      sj.className = "s";
      sj.style.fontSize = "11px";
      sj.textContent = "★";
      d.appendChild(sj);
    } else {
      var rr = document.createElement("div");
      rr.className = "r";
      rr.textContent = rankLabel(c.rank);
      d.appendChild(rr);
      var ss = document.createElement("div");
      ss.className = "s";
      ss.textContent = c.suit;
      d.appendChild(ss);
    }
    if (selectable) {
      d.addEventListener("click", function () {
        if (phase !== "play" || turn !== 0 || finished) return;
        var selCount = Object.keys(selected).length;
        if (selected[c.id]) delete selected[c.id];
        else selected[c.id] = true;
        render();
      });
    }
    return d;
  }

  function renderBottom() {
    bottomCardsEl.innerHTML = "";
    if (!bottom.length) return;
    var caption = document.createElement("span");
    caption.style.color = "#d9f2e4";
    caption.style.fontSize = "12px";
    caption.style.marginRight = "4px";
    caption.textContent = "底牌";
    bottomCardsEl.appendChild(caption);
    bottom.forEach(function (c) {
      var d = document.createElement("div");
      d.className = "mini";
      if (c.rank >= 16) d.textContent = c.joker;
      else {
        d.textContent = rankLabel(c.rank) + c.suit;
        if (c.red) d.style.color = "#c0392b";
      }
      bottomCardsEl.appendChild(d);
    });
  }

  function render() {
    renderBottom();
    document.getElementById("ai1-role").textContent = landlord === 1 ? "地主" : "农民";
    document.getElementById("ai2-role").textContent = landlord === 2 ? "地主" : "农民";
    document.getElementById("ai1-count").textContent = hands[1].length + " 张";
    document.getElementById("ai2-count").textContent = hands[2].length + " 张";
    document.getElementById("ai1-said").textContent = said[1];
    document.getElementById("ai2-said").textContent = said[2];
    document.getElementById("ai1-box").classList.toggle("active", phase === "play" && turn === 1);
    document.getElementById("ai2-box").classList.toggle("active", phase === "play" && turn === 2);
    scoreEl.textContent = "胜 " + wins + " / 负 " + losses;

    handRow.innerHTML = "";
    sortHand(hands[0]).forEach(function (c) {
      handRow.appendChild(renderCard(c, true, false));
    });

    lastPlayEl.innerHTML = "";
    if (lastPlay) {
      var lp = document.createElement("div");
      lp.style.display = "flex";
      lp.style.gap = "2px";
      lastPlay.cards.forEach(function (c) {
        var clone = { id: c.id, rank: c.rank, suit: c.suit, red: c.red, joker: c.joker };
        lp.appendChild(renderCard(clone, false, true));
      });
      lastPlayEl.appendChild(lp);
    }
    if (phase === "bid") {
      centerTip.textContent = "看看手牌，决定是否叫地主";
      controls.innerHTML = "";
      var callBtn = document.createElement("button");
      callBtn.className = "app-btn primary";
      callBtn.textContent = "叫地主";
      callBtn.addEventListener("click", function () { bid(true); });
      var passBtn = document.createElement("button");
      passBtn.className = "app-btn";
      passBtn.textContent = "不叫";
      passBtn.addEventListener("click", function () { bid(false); });
      var ti0 = document.createElement("span");
      ti0.id = "turn-info";
      ti0.textContent = "你是" + names[0];
      controls.appendChild(ti0);
      controls.appendChild(callBtn);
      controls.appendChild(passBtn);
      return;
    }
    if (finished) {
      centerTip.textContent = "本局结束";
      controls.innerHTML = "";
      return;
    }
    if (turn === 0) {
      centerTip.textContent = lastPlay ? "请出比上家更大的牌，或不要" : "你获得出牌权";
      controls.innerHTML = "";
      var ti = document.createElement("span");
      ti.id = "turn-info";
      ti.textContent = "你的回合";
      controls.appendChild(ti);
      var playBtn = document.createElement("button");
      playBtn.className = "app-btn primary";
      playBtn.textContent = "出牌";
      playBtn.addEventListener("click", playerPlay);
      var hintBtn = document.createElement("button");
      hintBtn.className = "app-btn";
      hintBtn.textContent = "提示";
      hintBtn.addEventListener("click", playerHint);
      var pBtn = document.createElement("button");
      pBtn.className = "app-btn";
      pBtn.textContent = "不要";
      pBtn.disabled = !lastPlay;
      pBtn.addEventListener("click", playerPass);
      controls.appendChild(playBtn);
      controls.appendChild(hintBtn);
      controls.appendChild(pBtn);
    } else {
      centerTip.textContent = names[turn] + " 正在思考...";
      controls.innerHTML = "";
      var ti2 = document.createElement("span");
      ti2.id = "turn-info";
      ti2.textContent = names[turn] + " 的回合";
      controls.appendChild(ti2);
    }
  }

  function bid(yes) {
    if (phase !== "bid") return;
    phase = "play";
    if (yes) landlord = 0;
    else landlord = 1;
    hands[landlord] = hands[landlord].concat(bottom);
    sortHand(hands[landlord]);
    bottom = bottom.slice();
    said = ["", "", ""];
    showMsg(landlord === 0 ? "你叫了地主，先出牌" : "电脑 A 成为地主，先出牌");
    lastPlay = null;
    passCount = 0;
    turn = landlord;
    selected = {};
    render();
    if (turn !== 0) scheduleAi();
  }

  function playerPlay() {
    if (phase !== "play" || turn !== 0 || finished) return;
    var cards = hands[0].filter(function (c) { return selected[c.id]; });
    if (!cards.length) { showMsg("请先选择要出的牌"); return; }
    var combo = analyze(cards);
    if (!combo) { showMsg("牌型不合法"); return; }
    if (lastPlay && !canBeat(combo, lastPlay.combo)) { showMsg("打不过上家，请换牌或不要"); return; }
    doPlay(0, cards, combo);
  }

  function playerHint() {
    var options = generateMoves(hands[0]).filter(function (cards) {
      var combo = analyze(cards);
      return combo && (!lastPlay || canBeat(combo, lastPlay.combo));
    });
    if (!options.length) { showMsg(lastPlay ? "没有能大过上家的牌，请点不要" : "没有可出的牌"); return; }
    options.sort(function (a, b) {
      var ca = analyze(a), cb = analyze(b);
      return (ca.power * 100 + a.length) - (cb.power * 100 + b.length);
    });
    selected = {};
    options[0].forEach(function (c) { selected[c.id] = true; });
    showMsg("提示：" + analyze(options[0]).label);
    render();
  }

  function playerPass() {
    if (phase !== "play" || turn !== 0 || finished) return;
    if (!lastPlay) { showMsg("你是本轮首位，必须出牌"); return; }
    doPass(0);
  }

  function doPlay(player, cards, combo) {
    hands[player] = removeCards(hands[player], cards);
    lastPlay = { player: player, cards: cards, combo: combo };
    passCount = 0;
    said[player] = "出牌：" + combo.label + " " + cards.map(cardMini).join(" ");
    if (player === 0) selected = {};
    showMsg(names[player] + " 出了" + combo.label);
    if (hands[player].length === 0) {
      finishGame(player);
      return;
    }
    advanceTurn();
  }

  function doPass(player) {
    said[player] = "不要";
    passCount++;
    showMsg(names[player] + " 不要");
    if (passCount >= 2) {
      lastPlay = null;
      passCount = 0;
      showMsg("双方都不要，重新领出");
    }
    advanceTurn();
  }

  function advanceTurn() {
    turn = (turn + 1) % 3;
    render();
    if (phase === "play" && !finished && turn !== 0) scheduleAi();
  }

  function scheduleAi() {
    if (aiTimer) clearTimeout(aiTimer);
    aiTimer = setTimeout(function () {
      aiTimer = null;
      if (finished || phase !== "play" || turn === 0) return;
      var ai = turn;
      var move = chooseAiMove(ai, lastPlay);
      if (!move) {
        if (!lastPlay) {
          /* 理论上不会发生：手里总有单张 */
          var one = hands[ai].slice(0, 1);
          doPlay(ai, one, analyze(one));
        } else {
          doPass(ai);
        }
      } else {
        doPlay(ai, move.cards, move.combo);
      }
    }, 750);
  }

  function finishGame(winner) {
    finished = true;
    if (aiTimer) { clearTimeout(aiTimer); aiTimer = null; }
    var playerWon = (winner === 0) || (landlord !== 0 && winner !== landlord);
    if (playerWon) wins++; else losses++;
    winText.textContent = playerWon ? "你赢了！" : "你输了，再来一局吧";
    overlay.style.display = "flex";
    saveScore();
    render();
  }

  function saveScore() {
    OKDE.call("appdata.save", {
      app: "doudizhu",
      data: { wins: wins, losses: losses }
    }).catch(function () {});
  }

  function newGame() {
    if (aiTimer) { clearTimeout(aiTimer); aiTimer = null; }
    var deck = shuffle(makeDeck());
    hands = [sortHand(deck.slice(0, 17)), sortHand(deck.slice(17, 34)), sortHand(deck.slice(34, 51))];
    bottom = sortHand(deck.slice(51, 54));
    landlord = -1;
    turn = 0;
    lastPlay = null;
    passCount = 0;
    phase = "bid";
    finished = false;
    selected = {};
    said = ["", "", ""];
    overlay.style.display = "none";
    showMsg("点击开始，叫地主");
    render();
  }

  document.getElementById("new-game").addEventListener("click", newGame);
  winAgain.addEventListener("click", newGame);
  document.getElementById("close-win").addEventListener("click", function () {
    OKDE.call("shell.requestClose", {}).catch(function () {});
  });
  document.addEventListener("keydown", function (ev) {
    if (ev.key === "Escape") OKDE.call("shell.requestClose", {}).catch(function () {});
  });

  newGame();
  OKDE.ready.then(function () {
    return OKDE.call("appdata.load", { app: "doudizhu" });
  }).then(function (res) {
    var d = res && res.data && typeof res.data === "object" ? res.data : {};
    wins = Number(d.wins) || 0;
    losses = Number(d.losses) || 0;
    render();
  }).catch(function () {});
})();