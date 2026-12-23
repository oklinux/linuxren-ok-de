(function () {
  "use strict";

  var formEl = document.getElementById("form");
  var statusEl = document.getElementById("status");
  var schema = [];
  var current = {};

  document.getElementById("close-win").addEventListener("click", function () {
    OKDE.call("shell.requestClose", { kind: "settings" }).catch(function () {});
  });

  document.addEventListener("keydown", function (ev) {
    if (ev.key === "Escape") {
      OKDE.call("shell.requestClose", { kind: "settings" }).catch(function () {});
    } else if ((ev.ctrlKey || ev.metaKey) && ev.key.toLowerCase() === "s") {
      ev.preventDefault();
      save();
    }
  });

  function getByPath(obj, path) {
    var parts = String(path || "").split(".");
    var cur = obj;
    for (var i = 0; i < parts.length; i++) {
      if (cur == null || typeof cur !== "object") return undefined;
      cur = cur[parts[i]];
    }
    return cur;
  }

  function valueFor(item) {
    var v = getByPath(current, item.key);
    if (v === undefined) v = item.default;
    return v;
  }

  function groupOf(key) {
    if (String(key).indexOf("panel.") === 0) return "任务栏";
    if (String(key).indexOf("desktop.") === 0) return "桌面";
    return "外观";
  }

  function render() {
    formEl.innerHTML = "";
    var lastGroup = null;
    schema.forEach(function (item) {
      var group = groupOf(item.key);
      if (group !== lastGroup) {
        var h = document.createElement("div");
        h.className = "settings-section";
        h.textContent = group;
        formEl.appendChild(h);
        lastGroup = group;
      }
      var row = document.createElement("div");
      row.className = "settings-row";
      var label = document.createElement("label");
      label.textContent = item.label || item.key;
      row.appendChild(label);
      var val = valueFor(item);
      var input;
      if (item.key === "theme") {
        input = document.createElement("select");
        ["redflag-classic", "classic-blue"].forEach(function (opt) {
          var o = document.createElement("option");
          o.value = opt;
          o.textContent = opt === "redflag-classic" ? "红旗 4.1 经典蓝" : "经典蓝（简）";
          input.appendChild(o);
        });
        input.value = String(val || "redflag-classic");
      } else if (item.key === "panel.position") {
        input = document.createElement("select");
        [["bottom", "底部"], ["top", "顶部"]].forEach(function (p) {
          var o = document.createElement("option");
          o.value = p[0];
          o.textContent = p[1];
          input.appendChild(o);
        });
        input.value = String(val || "bottom");
      } else if (item.type === "bool") {
        input = document.createElement("input");
        input.type = "checkbox";
        input.checked = !!val;
      } else if (item.type === "int") {
        input = document.createElement("input");
        input.type = "range";
        if (item.key === "panel.height") {
          input.min = "24"; input.max = "64"; input.step = "1";
        } else if (item.key === "desktop.iconSize") {
          input.min = "32"; input.max = "96"; input.step = "4";
        } else {
          input.min = "0"; input.max = "1000"; input.step = "1";
        }
        input.value = Number(val) || 0;
        var shown = document.createElement("span");
        shown.textContent = " " + input.value;
        shown.style.marginLeft = "6px";
        input.addEventListener("input", function () { shown.textContent = " " + input.value; });
        var wrap = document.createElement("div");
        wrap.appendChild(input);
        wrap.appendChild(shown);
        input.dataset.display = "1";
        input._shown = shown;
        input = wrap;
        wrap._valueInput = input;
      } else {
        input = document.createElement("input");
        input.type = "text";
        input.value = val == null ? "" : String(val);
        input.style.width = "100%";
        input.style.border = "1px solid #8d8a82";
        input.style.padding = "4px 6px";
        input.style.background = "#fff";
        input.style.userSelect = "text";
        input.style.webkitUserSelect = "text";
      }
      input.dataset.key = item.key;
      input.dataset.type = item.type;
      row.appendChild(input);
      var hint = document.createElement("div");
      hint.className = "hint";
      if (item.key === "wallpaper") {
        hint.textContent = "已有图片的绝对路径，留空恢复默认蓝色壁纸；保存后立即生效";
      } else {
        hint.textContent = "保存后立即生效";
      }
      row.appendChild(hint);
      formEl.appendChild(row);
    });
    formEl.dataset.schemaCount = String(schema.length);
  }

  function collect() {
    var updates = [];
    formEl.querySelectorAll("[data-key][data-type]").forEach(function (input) {
      var key = input.dataset.key;
      var type = input.dataset.type;
      var value;
      if (type === "bool") value = !!input.checked;
      else if (type === "int") {
        var range = input.querySelector('input[type="range"]');
        value = range ? Number(range.value) : Number(input.value);
      } else value = input.value;
      updates.push({ key: key, value: value });
    });
    return updates;
  }

  function save() {
    var updates = collect();
    statusEl.textContent = "正在保存...";
    var chain = Promise.resolve();
    updates.forEach(function (u) {
      chain = chain.then(function () {
        return OKDE.call("settings.set", { key: u.key, value: u.value });
      });
    });
    chain.then(function () {
      statusEl.textContent = "已保存（" + updates.length + " 项），已即时应用";
      return reload(false);
    }).catch(function (err) {
      statusEl.textContent = "保存失败: " + OKDE.errorText(err);
    });
  }

  function reload(showStatus) {
    if (showStatus) statusEl.textContent = "正在重新读取...";
    return Promise.all([OKDE.call("settings.schema"), OKDE.call("settings.get")]).then(function (res) {
      schema = res[0] || [];
      current = res[1] || {};
      render();
      if (showStatus) statusEl.textContent = "已重新读取";
    }).catch(function (err) {
      if (showStatus) statusEl.textContent = "读取失败: " + OKDE.errorText(err);
      else statusEl.textContent = "已保存，但重新读取失败: " + OKDE.errorText(err);
    });
  }

  document.getElementById("save").addEventListener("click", save);
  document.getElementById("reload").addEventListener("click", function () { reload(true); });

  OKDE.ready.then(function () { return reload(true); }).catch(function (err) {
    formEl.innerHTML = '<div class="form-error">原生桥未就绪: ' + OKDE.escape(OKDE.errorText(err)) + "</div>";
  });
})();