(function () {
  "use strict";
  var hostHint = document.getElementById("host-hint");
  var pollHint = document.getElementById("poll-hint");
  var acState = document.getElementById("ac-state");
  var battList = document.getElementById("battery-list");
  var blName = document.getElementById("backlight-name");
  var blRange = document.getElementById("brightness-range");
  var blPct = document.getElementById("brightness-pct");
  var btnBright = document.getElementById("btn-apply-bright");
  var blHint = document.getElementById("brightness-hint");
  var govCurrent = document.getElementById("gov-current");
  var govSelect = document.getElementById("gov-select");
  var btnGov = document.getElementById("btn-apply-gov");
  var govHint = document.getElementById("gov-hint");
  var actionMsg = document.getElementById("action-msg");
  var modalMask = document.getElementById("modal-mask");
  var modalTitle = document.getElementById("modal-title");
  var modalText = document.getElementById("modal-text");
  var modalOk = document.getElementById("modal-ok");
  var modalCancel = document.getElementById("modal-cancel");
  var modalYes = null;
  var info = null;
  var busy = false;
  var brightnessDirty = false;
  var pollTimer = 0;

  function esc(s) { return OKDE.escape(String(s == null ? "" : s)); }
  function setMsg(el, text, cls) {
    el.textContent = text || "";
    el.className = "pm-msg" + (cls ? " " + cls : "");
  }
  function confirmBox(title, text, onYes) {
    modalTitle.textContent = title || "确认";
    modalText.textContent = text || "";
    modalYes = onYes || null;
    modalMask.className = "modal-mask show";
  }
  function closeConfirm() {
    modalMask.className = "modal-mask";
    modalYes = null;
  }
  function fmtUptime(sec) {
    sec = Math.max(0, Math.floor(Number(sec) || 0));
    var d = Math.floor(sec / 86400);
    var h = Math.floor((sec % 86400) / 3600);
    var m = Math.floor((sec % 3600) / 60);
    if (d > 0) return d + " 天 " + h + " 小时 " + m + " 分";
    if (h > 0) return h + " 小时 " + m + " 分";
    return m + " 分钟";
  }
  function batteryStatusText(s) {
    var map = { "Charging": "充电中", "Discharging": "放电中", "Full": "已充满",
                "Not charging": "未充电", "Unknown": "未知" };
    return map[s] || s || "未知";
  }
  function renderBatteries(list) {
    if (!list || !list.length) {
      battList.innerHTML = '<div class="app-empty">未检测到电池（可能为台式机或虚拟机）。</div>';
      return;
    }
    var html = "";
    for (var i = 0; i < list.length; i++) {
      var b = list[i] || {};
      var pct = Math.max(0, Math.min(100, Number(b.capacity) || 0));
      var cls = "pm-bar";
      if (/charging/i.test(b.status || "")) cls += " charge";
      else if (pct <= 15) cls += " low";
      html += '<div class="pm-bat">' +
        '<div class="pm-line"><span class="pm-value">' + esc(b.name || "BAT") + '</span>' +
        '<span class="pm-tag">' + esc(batteryStatusText(b.status)) + '</span>' +
        '<span class="spacer" style="flex:1"></span><span class="pm-value">' + pct + '%</span></div>' +
        '<div class="' + cls + '"><i style="width:' + pct + '%"></i></div></div>';
    }
    battList.innerHTML = html;
  }
  function renderBrightness(br) {
    if (!br || !br.max) {
      blName.textContent = "未检测到背光设备";
      blRange.disabled = true;
      btnBright.disabled = true;
      blPct.textContent = "--";
      return;
    }
    blName.textContent = (br.device || "backlight") + "（" + br.value + " / " + br.max + "）";
    blRange.min = 0;
    blRange.max = 100;
    blRange.disabled = false;
    btnBright.disabled = false;
    if (!brightnessDirty) {
      blRange.value = Number(br.percent) || 0;
      blPct.textContent = (Number(br.percent) || 0) + "%";
    }
  }
  function renderGovernors(gov, list) {
    govCurrent.textContent = gov || "系统未提供 CPU 调频接口";
    govSelect.innerHTML = "";
    if (!list || !list.length) {
      govSelect.disabled = true;
      btnGov.disabled = true;
      return;
    }
    var hasCurrent = false;
    for (var i = 0; i < list.length; i++) {
      var opt = document.createElement("option");
      opt.value = list[i];
      opt.textContent = list[i];
      if (list[i] === gov) { opt.selected = true; hasCurrent = true; }
      govSelect.appendChild(opt);
    }
    if (!hasCurrent && gov) {
      var cur = document.createElement("option");
      cur.value = gov; cur.textContent = gov; cur.selected = true;
      govSelect.insertBefore(cur, govSelect.firstChild);
    }
    govSelect.disabled = false;
    btnGov.disabled = false;
  }
  function render(data) {
    info = data || {};
    hostHint.textContent = (info.hostname ? info.hostname + " · " : "") +
      "已运行 " + fmtUptime(info.uptime) + " · 负载 " + String(info.loadavg || "").split(" ").slice(0, 3).join(" ");
    if (info.acKnown) {
      acState.textContent = info.acOnline ? "已接通" : "未接通（使用电池）";
      acState.style.color = info.acOnline ? "#286b32" : "#a6261b";
    } else {
      acState.textContent = "未检测到交流电源接口";
      acState.style.color = "";
    }
    renderBatteries(info.batteries || []);
    renderBrightness(info.brightness || null);
    renderGovernors(info.governor || "", info.governors || []);
  }
  function refresh() {
    if (busy) return Promise.resolve();
    return OKDE.call("power.status", {}).then(render).catch(function (err) {
      hostHint.textContent = "读取失败：" + OKDE.errorText(err);
    });
  }
  function applyBrightness() {
    var pct = Number(blRange.value);
    busy = true;
    btnBright.disabled = true;
    OKDE.call("power.setBrightness", { percent: pct }).then(function (br) {
      brightnessDirty = false;
      renderBrightness(br);
      blHint.textContent = "亮度已设置为 " + (br && br.percent != null ? br.percent : pct) + "%。";
      blHint.style.color = "#286b32";
    }).catch(function (err) {
      blHint.textContent = "调整亮度失败：" + OKDE.errorText(err);
      blHint.style.color = "#a6261b";
    }).then(function () {
      busy = false;
      btnBright.disabled = !(info && info.brightness && info.brightness.max);
    });
  }
  function applyGovernor() {
    var gov = govSelect.value;
    if (!gov) return;
    busy = true;
    btnGov.disabled = true;
    OKDE.call("power.setGovernor", { governor: gov }).then(function () {
      govHint.textContent = "CPU 调频策略已切换为 " + gov + "。";
      govHint.style.color = "#286b32";
    }).catch(function (err) {
      govHint.textContent = "切换失败：" + OKDE.errorText(err);
      govHint.style.color = "#a6261b";
    }).then(function () {
      busy = false;
      return refresh();
    });
  }
  function doAction(action, label) {
    setMsg(actionMsg, "正在执行：" + label + "...", "");
    OKDE.call("power." + action, {}).then(function () {
      if (action === "lock") setMsg(actionMsg, "已发送锁定屏幕请求。", "ok");
      else if (action === "suspend") setMsg(actionMsg, "已发送挂起请求，系统即将挂起。", "ok");
      else setMsg(actionMsg, "已发送" + label + "请求，系统即将" + label + "。", "ok");
    }).catch(function (err) {
      setMsg(actionMsg, label + "失败：" + OKDE.errorText(err), "err");
    });
  }
  function bind() {
    document.getElementById("btn-refresh").addEventListener("click", function () { refresh(); });
    blRange.addEventListener("input", function () {
      brightnessDirty = true;
      blPct.textContent = blRange.value + "%";
    });
    btnBright.addEventListener("click", applyBrightness);
    btnGov.addEventListener("click", applyGovernor);
    document.getElementById("btn-lock").addEventListener("click", function () {
      doAction("lock", "锁定屏幕", "");
    });
    document.getElementById("btn-suspend").addEventListener("click", function () {
      confirmBox("挂起系统", "确定要让系统进入挂起（睡眠）状态吗？", function () {
        doAction("suspend", "挂起", "");
      });
    });
    document.getElementById("btn-reboot").addEventListener("click", function () {
      confirmBox("重启系统", "确定要重启系统吗？未保存的工作会丢失。", function () {
        doAction("reboot", "重启", "");
      });
    });
    document.getElementById("btn-shutdown").addEventListener("click", function () {
      confirmBox("关闭系统", "确定要关闭系统吗？未保存的工作会丢失。", function () {
        doAction("shutdown", "关机", "");
      });
    });
    modalOk.addEventListener("click", function () {
      var fn = modalYes;
      closeConfirm();
      if (fn) fn();
    });
    modalCancel.addEventListener("click", closeConfirm);
    modalMask.addEventListener("click", function (ev) { if (ev.target === modalMask) closeConfirm(); });
    document.getElementById("close-win").addEventListener("click", function () {
      OKDE.call("shell.requestClose", {}).catch(function () {});
    });
  }
  function init() {
    bind();
    refresh();
    pollTimer = setInterval(function () {
      if (!busy) {
        refresh();
        pollHint.textContent = "上次刷新 " + new Date().toLocaleTimeString();
      }
    }, 8000);
  }
  init();
})();
