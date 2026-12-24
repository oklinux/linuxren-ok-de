(function () {
  "use strict";

  var canvas = document.getElementById("board");
  var ctx = canvas.getContext("2d");
  var statusEl = document.getElementById("status");
  var widthRange = document.getElementById("width-range");
  var widthLabel = document.getElementById("width-label");
  var colorInput = document.getElementById("color-hex");
  var fillBox = document.getElementById("fill-shape");
  var undoBtn = document.getElementById("btn-undo");
  var redoBtn = document.getElementById("btn-redo");
  var clearBtn = document.getElementById("btn-clear");
  var exportBtn = document.getElementById("btn-export");

  var W = canvas.width;
  var H = canvas.height;
  var strokes = [];
  var redoStack = [];
  var tool = "pen";
  var color = "#1a1a2e";
  var lineWidth = 4;
  var fillShape = false;
  var current = null;
  var drawing = false;
  var saveTimer = 0;
  var clearArmed = false;
  var clearTimer = 0;

  function setStatus(msg, isError) {
    statusEl.textContent = msg || "";
    statusEl.className = isError ? "err" : "";
  }

  function normalizeColor(s) {
    s = String(s || "").trim();
    if (/^#[0-9a-fA-F]{6}$/.test(s)) return s.toLowerCase();
    if (/^#[0-9a-fA-F]{3}$/.test(s)) {
      return ("#" + s[1] + s[1] + s[2] + s[2] + s[3] + s[3]).toLowerCase();
    }
    return null;
  }

  function updateColorUi() {
    colorInput.value = color;
    var sws = document.querySelectorAll(".swatch");
    for (var i = 0; i < sws.length; i++) {
      if (String(sws[i].getAttribute("data-color")).toLowerCase() === color.toLowerCase())
        sws[i].classList.add("active");
      else sws[i].classList.remove("active");
    }
  }

  function setColor(c) {
    var n = normalizeColor(c);
    if (!n) return false;
    color = n;
    updateColorUi();
    return true;
  }

  function updateButtons() {
    undoBtn.disabled = strokes.length === 0 && !current;
    redoBtn.disabled = redoStack.length === 0;
  }

  function drawStroke(c, s) {
    if (!s) return;
    c.save();
    c.lineCap = "round";
    c.lineJoin = "round";
    c.lineWidth = Math.max(1, Number(s.width) || 1);
    c.strokeStyle = s.type === "eraser" ? "#ffffff" : s.color;
    c.fillStyle = s.type === "eraser" ? "#ffffff" : s.color;
    if (s.type === "pen" || s.type === "eraser") {
      var pts = s.points || [];
      if (pts.length === 1) {
        c.beginPath();
        c.arc(pts[0][0], pts[0][1], Math.max(0.5, c.lineWidth / 2), 0, Math.PI * 2);
        c.fill();
      } else if (pts.length > 1) {
        c.beginPath();
        c.moveTo(pts[0][0], pts[0][1]);
        for (var i = 1; i < pts.length; i++) c.lineTo(pts[i][0], pts[i][1]);
        c.stroke();
      }
    } else if (s.type === "line") {
      c.beginPath();
      c.moveTo(s.x1, s.y1);
      c.lineTo(s.x2, s.y2);
      c.stroke();
    } else if (s.type === "rect") {
      var rx = Math.min(s.x1, s.x2), ry = Math.min(s.y1, s.y2);
      var rw = Math.abs(s.x2 - s.x1), rh = Math.abs(s.y2 - s.y1);
      if (s.fill) c.fillRect(rx, ry, rw, rh);
      else c.strokeRect(rx, ry, rw, rh);
    } else if (s.type === "ellipse") {
      var ex = (s.x1 + s.x2) / 2, ey = (s.y1 + s.y2) / 2;
      var erx = Math.abs(s.x2 - s.x1) / 2, ery = Math.abs(s.y2 - s.y1) / 2;
      if (erx < 0.5 || ery < 0.5) {
        c.beginPath();
        c.arc(ex, ey, Math.max(0.5, Math.min(erx, ery)), 0, Math.PI * 2);
        if (s.fill) c.fill(); else c.stroke();
      } else if (typeof c.ellipse === "function") {
        c.beginPath();
        c.ellipse(ex, ey, erx, ery, 0, 0, Math.PI * 2);
        if (s.fill) c.fill(); else c.stroke();
      } else {
        c.save();
        c.translate(ex, ey);
        c.scale(erx, ery);
        c.beginPath();
        c.arc(0, 0, 1, 0, Math.PI * 2);
        c.restore();
        if (s.fill) c.fill(); else c.stroke();
      }
    }
    c.restore();
  }

  function render() {
    ctx.save();
    ctx.fillStyle = "#ffffff";
    ctx.fillRect(0, 0, W, H);
    ctx.restore();
    for (var i = 0; i < strokes.length; i++) drawStroke(ctx, strokes[i]);
    if (current) drawStroke(ctx, current);
    updateButtons();
  }

  function scheduleSave() {
    if (saveTimer) clearTimeout(saveTimer);
    saveTimer = setTimeout(function () {
      saveTimer = 0;
      OKDE.call("appdata.save", {
        app: "ok-de-paint",
        data: { version: 1, width: W, height: H, strokes: strokes }
      }).then(function () {
        if (!drawing) setStatus("已自动保存工程");
      }).catch(function (err) {
        setStatus("自动保存失败：" + OKDE.errorText(err), true);
      });
    }, 350);
  }

  function loadProject() {
    OKDE.call("appdata.load", { app: "ok-de-paint" }).then(function (res) {
      var data = res && res.data ? res.data : null;
      if (!data || !data.strokes || !data.strokes.length) return;
      strokes = data.strokes;
      redoStack = [];
      current = null;
      render();
      setStatus("已恢复上次的画图内容");
    }).catch(function () {});
  }

  function pointerPos(ev) {
    var r = canvas.getBoundingClientRect();
    if (!r.width || !r.height) return [0, 0];
    var x = (ev.clientX - r.left) * (W / r.width);
    var y = (ev.clientY - r.top) * (H / r.height);
    if (x < 0) x = 0; else if (x > W) x = W;
    if (y < 0) y = 0; else if (y > H) y = H;
    return [Math.round(x * 10) / 10, Math.round(y * 10) / 10];
  }

  function startStroke(ev) {
    if (ev.button !== undefined && ev.button !== 0) return;
    if (ev.preventDefault) ev.preventDefault();
    var p = pointerPos(ev);
    if (tool === "pen" || tool === "eraser") {
      current = { type: tool, color: tool === "eraser" ? "#ffffff" : color,
        width: tool === "eraser" ? Math.max(lineWidth * 2, 10) : lineWidth,
        points: [p] };
    } else {
      current = { type: tool, color: color, width: lineWidth,
        fill: tool === "rect" || tool === "ellipse" ? fillShape : false,
        x1: p[0], y1: p[1], x2: p[0], y2: p[1] };
    }
    drawing = true;
    render();
  }

  function moveStroke(ev) {
    if (!drawing || !current) return;
    if (ev.preventDefault) ev.preventDefault();
    var p = pointerPos(ev);
    if (current.type === "pen" || current.type === "eraser") {
      var pts = current.points;
      var last = pts[pts.length - 1];
      var dx = p[0] - last[0], dy = p[1] - last[1];
      if (dx * dx + dy * dy < 1.2) return;
      pts.push(p);
    } else {
      current.x2 = p[0];
      current.y2 = p[1];
    }
    render();
  }

  function endStroke(ev) {
    if (!drawing) return;
    drawing = false;
    if (ev && ev.preventDefault) ev.preventDefault();
    if (current) {
      var keep = true;
      if (current.type === "pen" || current.type === "eraser" || current.type === "line") {
        keep = !(current.x1 !== undefined && Math.abs(current.x2 - current.x1) < 0.5 &&
                 Math.abs(current.y2 - current.y1) < 0.5 && current.type === "line");
      }
      if (keep) {
        strokes.push(current);
        redoStack = [];
      }
      current = null;
      render();
      scheduleSave();
    }
  }

  function undo() {
    if (!strokes.length) return;
    current = null; drawing = false;
    redoStack.push(strokes.pop());
    render();
    scheduleSave();
    setStatus("已撤销");
  }

  function redo() {
    if (!redoStack.length) return;
    current = null; drawing = false;
    strokes.push(redoStack.pop());
    render();
    scheduleSave();
    setStatus("已重做");
  }

  function disarmClear() {
    clearArmed = false;
    clearBtn.textContent = "清空";
    if (clearTimer) { clearTimeout(clearTimer); clearTimer = 0; }
  }

  function clearCanvas() {
    if (!clearArmed) {
      if (!strokes.length) return;
      clearArmed = true;
      clearBtn.textContent = "确认清空？";
      clearTimer = setTimeout(disarmClear, 3000);
      return;
    }
    disarmClear();
    strokes = [];
    redoStack = [];
    current = null;
    drawing = false;
    render();
    scheduleSave();
    setStatus("画布已清空");
  }

  function stamp() {
    var d = new Date();
    function p(n) { return n < 10 ? "0" + n : "" + n; }
    return d.getFullYear() + p(d.getMonth() + 1) + p(d.getDate()) + "-" +
      p(d.getHours()) + p(d.getMinutes()) + p(d.getSeconds());
  }

  function findExportDir() {
    return OKDE.call("files.list", {}).then(function (res) {
      var home = (res && res.path) || "";
      if (!home) throw { code: "NO_HOME", message: "无法获取主目录" };
      var candidates = [home + "/Pictures", home + "/Downloads", home];
      function tryAt(i) {
        if (i >= candidates.length) throw { code: "NO_DIR", message: "没有可写目录" };
        var dir = candidates[i];
        return OKDE.call("files.list", { path: dir }).then(function () {
          return dir;
        }).catch(function () { return tryAt(i + 1); });
      }
      return tryAt(0);
    });
  }

  function exportPng() {
    if (drawing) endStroke(null);
    exportBtn.disabled = true;
    setStatus("正在导出 PNG…");
    var dataUrl;
    try { dataUrl = canvas.toDataURL("image/png"); }
    catch (e) {
      exportBtn.disabled = false;
      setStatus("导出失败：" + (e && e.message ? e.message : e), true);
      return;
    }
    var comma = dataUrl.indexOf(",");
    if (comma < 0) {
      exportBtn.disabled = false;
      setStatus("导出失败：无法生成 PNG 数据", true);
      return;
    }
    var b64 = dataUrl.slice(comma + 1);
    findExportDir().then(function (dir) {
      var path = dir.replace(/\/+$/, "") + "/ok-de-paint-" + stamp() + ".png";
      return OKDE.call("files.writeBase64", { path: path, data: b64 });
    }).then(function (res) {
      exportBtn.disabled = false;
      setStatus("已导出：" + (res && res.path ? res.path : "PNG"));
    }).catch(function (err) {
      exportBtn.disabled = false;
      setStatus("导出失败：" + OKDE.errorText(err), true);
    });
  }

  function bindEvents() {
    document.getElementById("close-win").addEventListener("click", function () {
      OKDE.call("shell.requestClose", {}).catch(function () {});
    });

    var toolBtns = document.querySelectorAll(".toolbtn");
    for (var i = 0; i < toolBtns.length; i++) {
      (function (btn) {
        btn.addEventListener("click", function () {
          tool = btn.getAttribute("data-tool") || "pen";
          for (var j = 0; j < toolBtns.length; j++)
            toolBtns[j].classList.toggle("active", toolBtns[j] === btn);
          disarmClear();
        });
      })(toolBtns[i]);
    }

    var sws = document.querySelectorAll(".swatch");
    for (var k = 0; k < sws.length; k++) {
      (function (sw) {
        sw.addEventListener("click", function () {
          setColor(sw.getAttribute("data-color"));
        });
      })(sws[k]);
    }

    colorInput.addEventListener("change", function () {
      if (!setColor(this.value)) {
        setStatus("颜色格式应为 #RRGGBB", true);
        this.value = color;
      } else {
        setStatus("颜色：" + color);
      }
    });

    widthRange.addEventListener("input", function () {
      lineWidth = Math.max(1, parseInt(this.value, 10) || 1);
      widthLabel.textContent = String(lineWidth);
    });
    widthRange.addEventListener("change", function () {
      lineWidth = Math.max(1, parseInt(this.value, 10) || 1);
      widthLabel.textContent = String(lineWidth);
    });

    fillBox.addEventListener("change", function () { fillShape = !!this.checked; });
    undoBtn.addEventListener("click", undo);
    redoBtn.addEventListener("click", redo);
    clearBtn.addEventListener("click", clearCanvas);
    exportBtn.addEventListener("click", exportPng);

    var hasPointer = typeof window.PointerEvent !== "undefined";
    var evDown = hasPointer ? "pointerdown" : "mousedown";
    var evMove = hasPointer ? "pointermove" : "mousemove";
    var evUp = hasPointer ? "pointerup" : "mouseup";
    var evCancel = hasPointer ? "pointercancel" : "mouseup";

    canvas.addEventListener(evDown, function (ev) {
      if (hasPointer) { try { canvas.setPointerCapture(ev.pointerId); } catch (e) {} }
      startStroke(ev);
    });
    canvas.addEventListener(evMove, function (ev) {
      if (!drawing) return;
      moveStroke(ev);
    });
    canvas.addEventListener(evUp, endStroke);
    canvas.addEventListener(evCancel, endStroke);

    if (!hasPointer) {
      canvas.addEventListener("touchstart", function (ev) {
        if (ev.touches && ev.touches.length) {
          var t = ev.touches[0];
          startStroke({ clientX: t.clientX, clientY: t.clientY, button: 0, preventDefault: function () { ev.preventDefault(); } });
        }
      }, { passive: false });
      canvas.addEventListener("touchmove", function (ev) {
        if (ev.touches && ev.touches.length) {
          var t = ev.touches[0];
          moveStroke({ clientX: t.clientX, clientY: t.clientY, preventDefault: function () { ev.preventDefault(); } });
        }
      }, { passive: false });
      canvas.addEventListener("touchend", function (ev) { endStroke(ev); });
    }

    document.addEventListener("keydown", function (ev) {
      if (ev.target && (ev.target.tagName === "INPUT" || ev.target.tagName === "TEXTAREA")) return;
      var ctrl = ev.ctrlKey || ev.metaKey;
      if (!ctrl) return;
      var key = (ev.key || "").toLowerCase();
      if (key === "z" && !ev.shiftKey) { ev.preventDefault(); undo(); }
      else if ((key === "z" && ev.shiftKey) || key === "y") { ev.preventDefault(); redo(); }
      else if (key === "s") { ev.preventDefault(); exportPng(); }
    });
  }

  function start() {
    bindEvents();
    updateColorUi();
    widthLabel.textContent = String(lineWidth);
    render();
    loadProject();
    setStatus("准备就绪");
  }

  start();
})();
