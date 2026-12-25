(function () {
  "use strict";
  var cupsHint = document.getElementById("cups-hint");
  var pollHint = document.getElementById("poll-hint");
  var printerList = document.getElementById("printer-list");
  var printerCount = document.getElementById("printer-count");
  var jobList = document.getElementById("job-list");
  var jobCount = document.getElementById("job-count");
  var prMsg = document.getElementById("pr-msg");
  var addMsg = document.getElementById("add-msg");
  var nameEl = document.getElementById("new-name");
  var uriEl = document.getElementById("new-uri");
  var modelEl = document.getElementById("new-model");
  var locEl = document.getElementById("new-location");
  var infoEl = document.getElementById("new-info");
  var defaultEl = document.getElementById("new-default");
  var deviceSelect = document.getElementById("device-select");
  var modalMask = document.getElementById("modal-mask");
  var modalTitle = document.getElementById("modal-title");
  var modalText = document.getElementById("modal-text");
  var modalOk = document.getElementById("modal-ok");
  var modalCancel = document.getElementById("modal-cancel");
  var modalYes = null;
  var busy = false;

  function esc(s) { return OKDE.escape(String(s == null ? "" : s)); }
  function setMsg(el, text, cls) {
    el.textContent = text || "";
    el.className = "pr-msg" + (cls ? " " + cls : "");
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
  function stateText(st) {
    if (st === "idle") return "空闲";
    if (st === "printing") return "打印中";
    if (st === "disabled") return "已暂停";
    return "未知";
  }
  function renderPrinters(data) {
    data = data || {};
    if (data.available === false) {
      cupsHint.textContent = "未检测到 CUPS 服务";
      printerCount.textContent = "";
      printerList.innerHTML = '<div class="app-empty">' + esc(data.message || "未安装 CUPS（找不到 lpstat）。安装 cups 后可使用打印机管理。") + '</div>';
      return;
    }
    cupsHint.textContent = "CUPS 服务可用";
    var list = data.printers || [];
    printerCount.textContent = list.length + " 台打印机" + (data.default ? " · 默认：" + data.default : "");
    if (!list.length) {
      printerList.innerHTML = '<div class="app-empty">还没有配置打印机。可在下方添加打印机。</div>';
      return;
    }
    var html = "";
    for (var i = 0; i < list.length; i++) {
      var p = list[i] || {};
      var disabled = p.state === "disabled";
      html += '<div class="pr-row"><div style="flex:1 1 300px;min-width:0">' +
        '<div><span class="pr-name">' + esc(p.name) + '</span>' +
        '<span class="pr-tag ' + (disabled ? "disabled" : "") + '">' + esc(stateText(p.state)) + '</span>' +
        (p.default ? '<span class="pr-tag default">默认</span>' : '') +
        '</div>' +
        (p.uri ? '<div class="pr-meta">' + esc(p.uri) + '</div>' : '') +
        '</div><div class="pr-actions">' +
        (p.default ? '' : '<button class="app-btn" data-pr-default="' + esc(p.name) + '">设为默认</button>') +
        (disabled
          ? '<button class="app-btn" data-pr-resume="' + esc(p.name) + '">恢复</button>'
          : '<button class="app-btn" data-pr-pause="' + esc(p.name) + '">暂停</button>') +
        '<button class="app-btn" data-pr-test="' + esc(p.name) + '">测试打印</button>' +
        '<button class="app-btn danger" data-pr-remove="' + esc(p.name) + '">删除</button>' +
        '</div></div>';
    }
    printerList.innerHTML = html;
    bindPrinterButtons();
  }
  function bindPrinterButtons() {
    var i;
    var els = printerList.querySelectorAll("[data-pr-default]");
    for (i = 0; i < els.length; i++) (function (b) {
      b.addEventListener("click", function () {
        var n = b.getAttribute("data-pr-default");
        doPrinterCall("printer.setDefault", { name: n }, "已将 " + n + " 设为默认打印机");
      });
    })(els[i]);
    els = printerList.querySelectorAll("[data-pr-pause]");
    for (i = 0; i < els.length; i++) (function (b) {
      b.addEventListener("click", function () {
        var n = b.getAttribute("data-pr-pause");
        doPrinterCall("printer.pause", { name: n }, "已暂停打印机 " + n);
      });
    })(els[i]);
    els = printerList.querySelectorAll("[data-pr-resume]");
    for (i = 0; i < els.length; i++) (function (b) {
      b.addEventListener("click", function () {
        var n = b.getAttribute("data-pr-resume");
        doPrinterCall("printer.resume", { name: n }, "已恢复打印机 " + n);
      });
    })(els[i]);
    els = printerList.querySelectorAll("[data-pr-test]");
    for (i = 0; i < els.length; i++) (function (b) {
      b.addEventListener("click", function () {
        var n = b.getAttribute("data-pr-test");
        setMsg(prMsg, "正在发送测试页到 " + n + "...", "");
        OKDE.call("printer.testPrint", { name: n }).then(function (r) {
          setMsg(prMsg, "测试页已发送：" + (r && r.output ? r.output : n), "ok");
          loadJobs();
        }).catch(function (err) {
          setMsg(prMsg, "测试打印失败：" + OKDE.errorText(err), "err");
        });
      });
    })(els[i]);
    els = printerList.querySelectorAll("[data-pr-remove]");
    for (i = 0; i < els.length; i++) (function (b) {
      b.addEventListener("click", function () {
        var n = b.getAttribute("data-pr-remove");
        confirmBox("删除打印机", "确定要删除打印机队列 " + n + " 吗？未完成的打印任务也会被移除。", function () {
          doPrinterCall("printer.remove", { name: n }, "已删除打印机 " + n);
        });
      });
    })(els[i]);
  }
  function renderJobs(data) {
    data = data || {};
    if (data.available === false) {
      jobList.innerHTML = '<div class="app-empty">CUPS 不可用，无法读取打印任务。</div>';
      jobCount.textContent = "";
      return;
    }
    var jobs = data.jobs || [];
    jobCount.textContent = jobs.length + " 个任务";
    if (!jobs.length) {
      jobList.innerHTML = '<div class="app-empty">当前没有未完成的打印任务。</div>';
      return;
    }
    var html = "";
    for (var i = 0; i < jobs.length; i++) {
      var j = jobs[i] || {};
      html += '<div class="pr-row"><div style="flex:1 1 300px;min-width:0">' +
        '<div><span class="pr-name">' + esc(j.id) + '</span>' +
        '<span class="pr-tag">' + esc(j.printer || "未知打印机") + '</span>' +
        '<span class="pr-meta"> 用户 ' + esc(j.user || "-") + ' · 大小 ' + esc(j.size || "-") + '</span></div>' +
        '</div><div class="pr-actions">' +
        '<button class="app-btn danger" data-job-cancel="' + esc(j.id) + '">取消任务</button>' +
        '</div></div>';
    }
    jobList.innerHTML = html;
    var btns = jobList.querySelectorAll("[data-job-cancel]");
    for (var k = 0; k < btns.length; k++) (function (b) {
      b.addEventListener("click", function () {
        var id = b.getAttribute("data-job-cancel");
        confirmBox("取消打印任务", "确定要取消打印任务 " + id + " 吗？", function () {
          setMsg(prMsg, "正在取消任务 " + id + "...", "");
          OKDE.call("printer.cancelJob", { id: id }).then(function () {
            setMsg(prMsg, "已取消任务 " + id, "ok");
            loadJobs();
          }).catch(function (err) {
            setMsg(prMsg, "取消任务失败：" + OKDE.errorText(err), "err");
          });
        });
      });
    })(btns[k]);
  }
  function loadPrinters() {
    return OKDE.call("printer.list", {}).then(renderPrinters).catch(function (err) {
      cupsHint.textContent = "读取打印机失败";
      printerList.innerHTML = '<div class="app-empty">' + esc(OKDE.errorText(err)) + '</div>';
    });
  }
  function loadJobs() {
    return OKDE.call("printer.jobs", {}).then(renderJobs).catch(function (err) {
      jobList.innerHTML = '<div class="app-empty">读取打印任务失败：' + esc(OKDE.errorText(err)) + '</div>';
    });
  }
  function refresh() {
    if (busy) return Promise.resolve();
    return loadPrinters().then(loadJobs);
  }
  function doPrinterCall(method, params, okText) {
    if (busy) return;
    busy = true;
    setMsg(prMsg, "正在执行...", "");
    OKDE.call(method, params).then(function () {
      setMsg(prMsg, okText || "操作成功", "ok");
      busy = false;
      return refresh();
    }).catch(function (err) {
      busy = false;
      setMsg(prMsg, "操作失败：" + OKDE.errorText(err), "err");
    });
  }
  function addPrinter() {
    var name = nameEl.value.trim();
    var uri = uriEl.value.trim();
    if (!name) { setMsg(addMsg, "请填写队列名称", "err"); nameEl.focus(); return; }
    if (!uri) { setMsg(addMsg, "请填写设备地址，或点击“发现设备”选择", "err"); uriEl.focus(); return; }
    var params = {
      name: name, uri: uri,
      model: modelEl.value.trim(),
      location: locEl.value.trim(),
      info: infoEl.value.trim(),
      makeDefault: !!defaultEl.checked
    };
    setMsg(addMsg, "正在添加打印机 " + name + "...", "");
    OKDE.call("printer.add", params).then(function () {
      setMsg(addMsg, "已添加打印机 " + name + (defaultEl.checked ? "（默认）" : ""), "ok");
      nameEl.value = ""; uriEl.value = ""; locEl.value = ""; infoEl.value = "";
      refresh();
    }).catch(function (err) {
      setMsg(addMsg, "添加失败：" + OKDE.errorText(err), "err");
    });
  }
  function discoverDevices() {
    setMsg(addMsg, "正在通过 lpinfo 发现设备（可能需要几秒）...", "");
    deviceSelect.disabled = true;
    OKDE.call("printer.devices", {}).then(function (data) {
      var devs = (data && data.devices) || [];
      deviceSelect.innerHTML = "";
      if (!devs.length) {
        var o0 = document.createElement("option");
        o0.value = ""; o0.textContent = data && data.available === false ? "CUPS 不可用" : "未发现设备，请手动填写地址";
        deviceSelect.appendChild(o0);
        deviceSelect.disabled = true;
        setMsg(addMsg, "没有发现可用打印设备。", "");
        return;
      }
      var o = document.createElement("option");
      o.value = ""; o.textContent = "选择发现的设备（" + devs.length + " 个）";
      deviceSelect.appendChild(o);
      for (var i = 0; i < devs.length; i++) {
        var opt = document.createElement("option");
        opt.value = devs[i].uri;
        opt.textContent = "[" + devs[i].kind + "] " + devs[i].uri;
        deviceSelect.appendChild(opt);
      }
      deviceSelect.disabled = false;
      setMsg(addMsg, "发现 " + devs.length + " 个设备，可在下拉框选择后自动填入地址。", "ok");
    }).catch(function (err) {
      deviceSelect.disabled = true;
      setMsg(addMsg, "发现设备失败：" + OKDE.errorText(err), "err");
    });
  }
  function bind() {
    document.getElementById("btn-refresh").addEventListener("click", function () { refresh(); });
    document.getElementById("btn-add").addEventListener("click", addPrinter);
    document.getElementById("btn-discover").addEventListener("click", discoverDevices);
    deviceSelect.addEventListener("change", function () {
      if (deviceSelect.value) uriEl.value = deviceSelect.value;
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
    setInterval(function () {
      if (!busy) { loadPrinters(); loadJobs(); pollHint.textContent = "上次刷新 " + new Date().toLocaleTimeString(); }
    }, 8000);
  }
  init();
})();
