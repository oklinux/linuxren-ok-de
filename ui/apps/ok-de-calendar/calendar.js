(function () {
  "use strict";

  var daysEl = document.getElementById("days");
  var monthTitle = document.getElementById("month-title");
  var sideDate = document.getElementById("side-date");
  var evListEl = document.getElementById("ev-list");
  var titleInput = document.getElementById("ev-title");
  var timeInput = document.getElementById("ev-time");
  var noteInput = document.getElementById("ev-note");
  var saveBtn = document.getElementById("ev-save");
  var delBtn = document.getElementById("ev-del");
  var statusEl = document.getElementById("status");

  var today = new Date();
  var viewYear = today.getFullYear();
  var viewMonth = today.getMonth();
  var selectedDate = dateKey(today);
  var editingId = null;
  var events = [];

  function pad(n) { return n < 10 ? "0" + n : "" + n; }
  function dateKey(d) { return d.getFullYear() + "-" + pad(d.getMonth() + 1) + "-" + pad(d.getDate()); }
  function parseKey(k) {
    var a = String(k || "").split("-");
    return new Date(Number(a[0]), Number(a[1]) - 1, Number(a[2]));
  }
  function setStatus(msg, isError) {
    statusEl.textContent = msg || "";
    statusEl.className = isError ? "app-error" : "app-hint";
  }
  function makeId() { return "ev-" + Date.now() + "-" + Math.floor(Math.random() * 100000); }

  function eventsOn(date) {
    return events.filter(function (e) { return e.date === date; }).sort(function (a, b) {
      return String(a.time || "").localeCompare(String(b.time || ""));
    });
  }

  function saveData() {
    return OKDE.call("appdata.save", { app: "calendar", data: { events: events } }).catch(function (err) {
      setStatus("保存失败: " + OKDE.errorText(err), true);
    });
  }

  function renderMonth() {
    var first = new Date(viewYear, viewMonth, 1);
    var firstWeekday = (first.getDay() + 6) % 7; /* Monday = 0 */
    var start = new Date(viewYear, viewMonth, 1 - firstWeekday);
    var todayKey = dateKey(new Date());
    var weekNames = ["星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"];
    monthTitle.textContent = viewYear + " 年 " + (viewMonth + 1) + " 月";
    daysEl.innerHTML = "";
    for (var i = 0; i < 42; i++) {
      var d = new Date(start.getFullYear(), start.getMonth(), start.getDate() + i);
      var key = dateKey(d);
      var cell = document.createElement("div");
      cell.className = "day" + (d.getMonth() !== viewMonth ? " other" : "") +
        (key === todayKey ? " today" : "") + (key === selectedDate ? " selected" : "");
      var num = document.createElement("div");
      num.className = "num";
      num.textContent = String(d.getDate());
      cell.appendChild(num);
      var evs = eventsOn(key);
      evs.slice(0, 3).forEach(function (e) {
        var line = document.createElement("div");
        line.className = "ev";
        line.textContent = (e.time ? e.time + " " : "") + e.title;
        cell.appendChild(line);
      });
      if (evs.length > 3) {
        var more = document.createElement("div");
        more.className = "ev";
        more.style.background = "#7b8b9a";
        more.textContent = "还有 " + (evs.length - 3) + " 项";
        cell.appendChild(more);
      }
      cell.title = key + (evs.length ? "（" + evs.length + " 个事件）" : "");
      (function (date) {
        cell.addEventListener("click", function () {
          selectedDate = date;
          editingId = null;
          renderMonth();
          renderSide();
        });
      })(key);
      daysEl.appendChild(cell);
    }
    if (monthTitle) monthTitle.textContent = viewYear + " 年 " + (viewMonth + 1) + " 月";
    var weekLabel = weekNames[todayKey === selectedDate ? new Date().getDay() : parseKey(selectedDate).getDay()];
    sideDate.textContent = selectedDate + " " + weekLabel;
  }

  function renderSide() {
    var evs = eventsOn(selectedDate);
    evListEl.innerHTML = "";
    if (!evs.length) {
      evListEl.innerHTML = '<div class="app-empty" style="padding:14px;">这一天还没有事件</div>';
    }
    evs.forEach(function (e) {
      var item = document.createElement("div");
      item.className = "evitem" + (e.id === editingId ? " selected" : "");
      var t = document.createElement("span");
      t.className = "evtime";
      t.textContent = e.time || "全天";
      item.appendChild(t);
      item.appendChild(document.createTextNode(e.title));
      if (e.note) item.title = e.note;
      item.addEventListener("click", function () {
        editingId = e.id;
        titleInput.value = e.title || "";
        timeInput.value = e.time || "";
        noteInput.value = e.note || "";
        saveBtn.textContent = "保存修改";
        delBtn.style.display = "";
        renderSide();
      });
      evListEl.appendChild(item);
    });
    if (!editingId) {
      saveBtn.textContent = "添加事件";
      delBtn.style.display = "none";
    }
  }

  function resetForm() {
    editingId = null;
    titleInput.value = "";
    timeInput.value = "";
    noteInput.value = "";
    saveBtn.textContent = "添加事件";
    delBtn.style.display = "none";
    renderSide();
  }

  function saveEvent() {
    var title = (titleInput.value || "").trim();
    if (!title) { setStatus("请输入事件标题", true); titleInput.focus(); return; }
    if (editingId) {
      var found = null;
      events.forEach(function (e) { if (e.id === editingId) { e.title = title; e.time = timeInput.value.trim(); e.note = noteInput.value.trim(); found = e; } });
      if (found) setStatus("已更新事件");
    } else {
      events.push({
        id: makeId(), date: selectedDate, title: title,
        time: timeInput.value.trim(), note: noteInput.value.trim()
      });
      setStatus("已添加事件");
    }
    saveData();
    resetForm();
    renderMonth();
    renderSide();
  }

  function deleteEvent() {
    if (!editingId) return;
    events = events.filter(function (e) { return e.id !== editingId; });
    saveData();
    setStatus("已删除事件");
    resetForm();
    renderMonth();
    renderSide();
  }

  function shiftMonth(delta) {
    var d = new Date(viewYear, viewMonth + delta, 1);
    viewYear = d.getFullYear();
    viewMonth = d.getMonth();
    renderMonth();
  }

  document.getElementById("prev-month").addEventListener("click", function () { shiftMonth(-1); });
  document.getElementById("next-month").addEventListener("click", function () { shiftMonth(1); });
  document.getElementById("today-btn").addEventListener("click", function () {
    var now = new Date();
    viewYear = now.getFullYear(); viewMonth = now.getMonth(); selectedDate = dateKey(now);
    resetForm(); renderMonth(); renderSide();
  });
  saveBtn.addEventListener("click", saveEvent);
  delBtn.addEventListener("click", deleteEvent);
  document.getElementById("ev-new").addEventListener("click", resetForm);
  titleInput.addEventListener("keydown", function (ev) {
    if (ev.key === "Enter") { ev.preventDefault(); saveEvent(); }
  });
  document.getElementById("close-win").addEventListener("click", function () {
    OKDE.call("shell.requestClose", {}).catch(function () {});
  });
  document.addEventListener("keydown", function (ev) {
    if (ev.key === "Escape") OKDE.call("shell.requestClose", {}).catch(function () {});
  });

  function mergeIcs(text) {
    var out = [];
    var unfolded = String(text || "").replace(/\r\n[ \t]/g, "").replace(/\n[ \t]/g, "");
    var blocks = unfolded.split("BEGIN:VEVENT");
    for (var i = 1; i < blocks.length; i++) {
      var b = blocks[i].split("END:VEVENT")[0];
      var sm = b.match(/SUMMARY[^:]*:([^\r\n]*)/);
      var dt = b.match(/DTSTART[^:]*:([0-9]{8})(T([0-9]{6}))?/);
      if (!sm || !dt) continue;
      var raw = dt[1];
      var date = raw.slice(0, 4) + "-" + raw.slice(4, 6) + "-" + raw.slice(6, 8);
      var time = dt[3] ? dt[3].slice(0, 2) + ":" + dt[3].slice(2, 4) : "";
      out.push({ id: makeId(), date: date, time: time, title: sm[1].trim(), note: "导入自 ICS" });
    }
    return out;
  }

  OKDE.ready.then(function () {
    return Promise.all([OKDE.call("appdata.load", { app: "calendar" }), OKDE.call("app.info").catch(function () { return {}; })]);
  }).then(function (res) {
    var data = res[0] && res[0].data && typeof res[0].data === "object" ? res[0].data : {};
    events = Array.isArray(data.events) ? data.events : [];
    var args = (res[1] && res[1].args) || [];
    var tasks = [];
    if (args.length) {
      var arg = args[0];
      if (/^\d{4}-\d{2}-\d{2}$/.test(arg)) {
        var d = parseKey(arg);
        selectedDate = arg; viewYear = d.getFullYear(); viewMonth = d.getMonth();
      } else if (/\.ics$/i.test(arg)) {
        tasks.push(OKDE.call("files.readText", { path: arg }).then(function (r) {
          var imported = mergeIcs(r.content || "");
          if (imported.length) { events = events.concat(imported); saveData(); }
          setStatus("已从 ICS 导入 " + imported.length + " 个事件");
          if (imported.length) {
            var first = parseKey(imported[0].date);
            selectedDate = imported[0].date; viewYear = first.getFullYear(); viewMonth = first.getMonth();
          }
        }).catch(function (err) { setStatus("读取 ICS 失败: " + OKDE.errorText(err), true); }));
      }
    }
    return Promise.all(tasks);
  }).then(function () {
    renderMonth();
    renderSide();
  }).catch(function (err) {
    setStatus("原生桥未就绪: " + OKDE.errorText(err), true);
    renderMonth();
    renderSide();
  });
})();