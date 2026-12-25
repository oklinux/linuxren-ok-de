(function () {
  "use strict";
  var managerHint = document.getElementById("manager-hint");
  var ifaceList = document.getElementById("iface-list");
  var ifaceCount = document.getElementById("iface-count");
  var wifiHint = document.getElementById("wifi-hint");
  var wifiDevice = document.getElementById("wifi-device");
  var wifiList = document.getElementById("wifi-list");
  var wifiPanel = document.getElementById("wifi-connect-panel");
  var wifiTargetSsid = document.getElementById("wifi-target-ssid");
  var wifiTargetSec = document.getElementById("wifi-target-sec");
  var wifiPasswordLine = document.getElementById("wifi-password-line");
  var wifiPassword = document.getElementById("wifi-password");
  var wifiHidden = document.getElementById("wifi-hidden");
  var btnWifiConnect = document.getElementById("btn-wifi-connect");
  var btnWifiCancel = document.getElementById("btn-wifi-cancel");
  var manualSsid = document.getElementById("manual-ssid");
  var connList = document.getElementById("conn-list");
  var connCount = document.getElementById("conn-count");
  var netMsg = document.getElementById("net-msg");
  var modalMask = document.getElementById("modal-mask");
  var modalTitle = document.getElementById("modal-title");
  var modalText = document.getElementById("modal-text");
  var modalOk = document.getElementById("modal-ok");
  var modalCancel = document.getElementById("modal-cancel");
  var modalYes = null;
  var statusData = null;
  var scanData = null;
  var selectedWifi = null;
  var wirelessDevices = [];
  var busy = false;

  function esc(s) { return OKDE.escape(String(s == null ? "" : s)); }
  function msg(text, cls) {
    netMsg.textContent = text || "";
    netMsg.style.color = cls === "ok" ? "#286b32" : (cls === "err" ? "#a6261b" : "#666");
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
  function stateLabel(st) {
    var s = String(st || "").toLowerCase();
    if (s === "up" || s === "connected" || s === "connected (externally)") return "已连接";
    if (s === "down" || s === "unavailable" || s === "disconnected") return "未连接";
    if (s === "unmanaged") return "未管理";
    return st || "未知";
  }
  function renderInterfaces(data) {
    statusData = data || {};
    var list = statusData.interfaces || [];
    managerHint.textContent = statusData.manager === "NetworkManager"
      ? "网络管理服务：NetworkManager"
      : "网络管理服务：未检测到 NetworkManager（仅显示内核接口状态）";
    var shown = [];
    for (var i = 0; i < list.length; i++) if (!list[i].loopback) shown.push(list[i]);
    for (var j = 0; j < list.length; j++) if (list[j].loopback) shown.push(list[j]);
    ifaceCount.textContent = shown.length + " 个接口";
    if (!shown.length) {
      ifaceList.innerHTML = '<div class="app-empty">未检测到网络接口。</div>';
      return;
    }
    var html = "";
    for (var k = 0; k < shown.length; k++) {
      var it = shown[k] || {};
      var isUp = it.up && String(it.operstate || "").toLowerCase() === "up";
      if (it.loopback && it.up) isUp = true;
      var cls = isUp ? "up" : "down";
      var type = it.wireless ? "无线" : (it.loopback ? "回环" : (it.type || "有线"));
      var nmState = it.nmState || "";
      var label = stateLabel(nmState || it.operstate);
      var tagCls = (isUp || label === "已连接") ? "up" : (nmState ? "down" : "");
      html += '<div class="nm-row">' +
        '<div style="flex:1 1 280px;min-width:0">' +
        '<div><span class="nm-name">' + esc(it.name) + '</span>' +
        '<span class="nm-tag ' + tagCls + '">' + esc(label) + '</span>' +
        '<span class="nm-tag">' + esc(type) + '</span>' +
        (it.connection ? '<span class="nm-tag">' + esc(it.connection) + '</span>' : '') +
        '</div>' +
        '<div class="nm-meta">' +
        (it.ipv4 ? "IPv4: " + esc(it.ipv4) + ' ' : '') +
        (it.ipv6 ? "IPv6: " + esc(it.ipv6) + ' ' : '') +
        (it.mac ? "MAC: " + esc(it.mac) : '') +
        '</div></div>';
      if (!it.loopback && it.connection) {
        html += '<div class="nm-actions"><button class="app-btn" data-ifdown="' + esc(it.name) + '">断开</button></div>';
      }
      html += '</div>';
    }
    ifaceList.innerHTML = html;
    var btns = ifaceList.querySelectorAll("[data-ifdown]");
    for (var b = 0; b < btns.length; b++) {
      (function (btn) {
        btn.addEventListener("click", function () {
          var dev = btn.getAttribute("data-ifdown");
          confirmBox("断开接口", "确定要断开接口 " + dev + " 的网络连接吗？", function () {
            doNetCall("network.disconnect", { device: dev }, "已断开 " + dev);
          });
        });
      })(btns[b]);
    }
    updateWifiDevices(shown);
  }
  function updateWifiDevices(ifaces) {
    var prev = wifiDevice.value;
    wirelessDevices = [];
    for (var i = 0; i < ifaces.length; i++) {
      var it = ifaces[i];
      if (it.wireless && !it.loopback) wirelessDevices.push(it.name);
    }
    wifiDevice.innerHTML = "";
    if (!wirelessDevices.length) {
      var opt = document.createElement("option");
      opt.value = ""; opt.textContent = "未检测到无线网卡";
      wifiDevice.appendChild(opt);
      wifiDevice.disabled = true;
      document.getElementById("btn-scan").disabled = true;
      wifiHint.textContent = "没有可用的无线网卡";
      return;
    }
    for (var j = 0; j < wirelessDevices.length; j++) {
      var o = document.createElement("option");
      o.value = wirelessDevices[j]; o.textContent = wirelessDevices[j];
      if (wirelessDevices[j] === prev) o.selected = true;
      wifiDevice.appendChild(o);
    }
    wifiDevice.disabled = false;
    document.getElementById("btn-scan").disabled = false;
  }
  function renderConnections(data) {
    var list = (data && data.connections) || [];
    connCount.textContent = list.length + " 个连接";
    if (!list.length) {
      connList.innerHTML = '<div class="app-empty">' +
        (statusData && statusData.manager === "NetworkManager" ? "没有已保存的连接配置。" : "未检测到 NetworkManager，无法列出连接配置。") +
        '</div>';
      return;
    }
    var html = "";
    for (var i = 0; i < list.length; i++) {
      var c = list[i] || {};
      html += '<div class="nm-row"><div style="flex:1 1 280px;min-width:0">' +
        '<div><span class="nm-name">' + esc(c.name) + '</span>' +
        (c.active ? '<span class="nm-tag up">已连接</span>' : '<span class="nm-tag down">未连接</span>') +
        '<span class="nm-tag">' + esc(c.type || "unknown") + '</span>' +
        (c.device ? '<span class="nm-meta">设备 ' + esc(c.device) + '</span>' : '') +
        '</div></div>' +
        '<div class="nm-actions">' +
        (c.active
          ? '<button class="app-btn" data-condown="' + esc(c.name) + '">断开</button>'
          : '<button class="app-btn primary" data-conup="' + esc(c.name) + '">连接</button>') +
        '</div></div>';
    }
    connList.innerHTML = html;
    var ups = connList.querySelectorAll("[data-conup]");
    for (var a = 0; a < ups.length; a++) (function (btn) {
      btn.addEventListener("click", function () {
        var name = btn.getAttribute("data-conup");
        doNetCall("network.connect", { connection: name }, "已激活连接 " + name, true);
      });
    })(ups[a]);
    var downs = connList.querySelectorAll("[data-condown]");
    for (var b = 0; b < downs.length; b++) (function (btn) {
      btn.addEventListener("click", function () {
        var name = btn.getAttribute("data-condown");
        doNetCall("network.disconnect", { connection: name }, "已断开连接 " + name);
      });
    })(downs[b]);
  }
  function renderWifiScan(data) {
    scanData = data || {};
    var nets = scanData.networks || [];
    if (!nets.length) {
      wifiList.innerHTML = '<div class="app-empty">没有扫描到无线网络。</div>';
      return;
    }
    var html = "";
    for (var i = 0; i < nets.length; i++) {
      var n = nets[i] || {};
      var sig = Math.max(0, Math.min(100, Number(n.signal) || 0));
      html += '<div class="nm-row"><div style="flex:1 1 260px;min-width:0">' +
        '<div><span class="nm-name">' + esc(n.ssid) + '</span>' +
        '<span class="nm-tag ' + (n.security ? 'warn' : 'up') + '">' + (n.security ? esc(n.security) : '开放网络') + '</span>' +
        '<span class="nm-signal" title="信号 ' + sig + '%"><i style="width:' + sig + '%"></i></span>' +
        '<span class="nm-meta"> ' + sig + '%</span></div></div>' +
        '<div class="nm-actions"><button class="app-btn" data-wifi-connect="' + esc(n.ssid) + '" data-sec="' + esc(n.security || "") + '">连接</button></div>' +
        '</div>';
    }
    wifiList.innerHTML = html;
    var btns = wifiList.querySelectorAll("[data-wifi-connect]");
    for (var b = 0; b < btns.length; b++) (function (btn) {
      btn.addEventListener("click", function () {
        selectedWifi = { ssid: btn.getAttribute("data-wifi-connect"), security: btn.getAttribute("data-sec") || "" };
        openWifiPanel(selectedWifi.ssid, selectedWifi.security, false);
      });
    })(btns[b]);
  }
  function openWifiPanel(ssid, security, hidden) {
    wifiTargetSsid.textContent = ssid || "";
    wifiTargetSec.textContent = security ? security : "开放网络";
    wifiPasswordLine.style.display = security ? "" : "none";
    wifiPassword.value = "";
    wifiHidden.checked = !!hidden;
    wifiPanel.className = "nm-inline-panel";
    if (security) setTimeout(function () { wifiPassword.focus(); }, 30);
    else wifiPassword.blur();
  }
  function closeWifiPanel() {
    wifiPanel.className = "nm-inline-panel hidden";
    selectedWifi = null;
  }
  function doNetCall(method, params, okText, refreshConns) {
    if (busy) return;
    busy = true;
    msg("正在执行...", "");
    OKDE.call(method, params).then(function () {
      msg(okText || "操作成功", "ok");
      return refresh(refreshConns);
    }).catch(function (err) {
      msg("操作失败：" + OKDE.errorText(err), "err");
    }).then(function () { busy = false; });
  }
  function refresh(withConnections) {
    return OKDE.call("network.status", {}).then(renderInterfaces).catch(function (err) {
      managerHint.textContent = "读取网络状态失败：" + OKDE.errorText(err);
    }).then(function () {
      if (withConnections === false) return null;
      return OKDE.call("network.connections", {}).then(renderConnections).catch(function (err) {
        connList.innerHTML = '<div class="app-empty">读取连接配置失败：' + esc(OKDE.errorText(err)) + '</div>';
      });
    });
  }
  function scanWifi() {
    var dev = wifiDevice.value;
    if (!dev) { msg("未检测到无线网卡", "err"); return; }
    wifiHint.textContent = "扫描中...";
    wifiList.innerHTML = '<div class="app-hint">正在扫描周围的无线网络...</div>';
    OKDE.call("network.wifiScan", { device: dev }).then(function (data) {
      renderWifiScan(data);
      wifiHint.textContent = "扫描完成：" + ((data && data.networks) ? data.networks.length : 0) + " 个网络";
      msg("", "");
    }).catch(function (err) {
      wifiList.innerHTML = '<div class="app-empty">扫描失败</div>';
      wifiHint.textContent = "";
      msg("扫描失败：" + OKDE.errorText(err), "err");
    });
  }
  function connectWifiFromPanel() {
    if (!selectedWifi) return;
    var dev = wifiDevice.value;
    var pwd = wifiPassword.value;
    var secured = !!selectedWifi.security;
    if (secured && !pwd) { msg("请输入 Wi-Fi 密码", "err"); wifiPassword.focus(); return; }
    var params = { ssid: selectedWifi.ssid, device: dev };
    if (pwd) params.password = pwd;
    if (wifiHidden.checked) params.hidden = true;
    msg("正在连接 " + selectedWifi.ssid + "...", "");
    OKDE.call("network.connect", params).then(function () {
      msg("已连接到 " + selectedWifi.ssid, "ok");
      closeWifiPanel();
      refresh(true);
    }).catch(function (err) {
      msg("连接失败：" + OKDE.errorText(err), "err");
    });
  }
  function connectManual() {
    var ssid = manualSsid.value.trim();
    if (!ssid) { msg("请输入隐藏网络 SSID", "err"); return; }
    var dev = wifiDevice.value;
    if (!dev) { msg("未检测到无线网卡", "err"); return; }
    selectedWifi = { ssid: ssid, security: "手动（隐藏网络）" };
    openWifiPanel(ssid, "手动（隐藏网络）", true);
    msg("请在下方输入该隐藏网络的密码后点击连接。", "");
  }
  function bind() {
    document.getElementById("btn-refresh").addEventListener("click", function () { refresh(true); });
    document.getElementById("btn-scan").addEventListener("click", scanWifi);
    btnWifiCancel.addEventListener("click", closeWifiPanel);
    btnWifiConnect.addEventListener("click", connectWifiFromPanel);
    document.getElementById("btn-manual-wifi").addEventListener("click", connectManual);
    document.getElementById("btn-net-on").addEventListener("click", function () {
      doNetCall("network.setNetworking", { enabled: true }, "网络已开启", true);
    });
    document.getElementById("btn-net-off").addEventListener("click", function () {
      confirmBox("关闭网络", "确定要关闭 NetworkManager 管理的全部网络连接吗？", function () {
        doNetCall("network.setNetworking", { enabled: false }, "网络已关闭", true);
      });
    });
    modalOk.addEventListener("click", function () {
      var fn = modalYes;
      closeConfirm();
      if (fn) fn();
    });
    modalCancel.addEventListener("click", closeConfirm);
    modalMask.addEventListener("click", function (ev) {
      if (ev.target === modalMask) closeConfirm();
    });
    document.getElementById("close-win").addEventListener("click", function () {
      OKDE.call("shell.requestClose", {}).catch(function () {});
    });
  }
  function init() {
    bind();
    refresh(true);
    setInterval(function () { if (!busy) refresh(false); }, 10000);
  }
  init();
})();
