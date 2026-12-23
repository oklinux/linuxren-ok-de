(function () {
  "use strict";

  var screenEl = document.getElementById("screen");
  var statusEl = document.getElementById("status");
  var termId = null;
  var output = "";
  var decoder = (typeof TextDecoder !== "undefined") ? new TextDecoder("utf-8") : null;
  var encoder = (typeof TextEncoder !== "undefined") ? new TextEncoder() : null;
  var utf8Pending = [];

  function encodeUtf8(str) {
    if (encoder) return encoder.encode(str);
    var out = [];
    for (var i = 0; i < str.length; i++) {
      var c = str.charCodeAt(i);
      if (c < 0x80) out.push(c);
      else if (c < 0x800) out.push(0xC0 | (c >> 6), 0x80 | (c & 0x3F));
      else if (c >= 0xD800 && c <= 0xDBFF && i + 1 < str.length) {
        var c2 = str.charCodeAt(++i);
        var cp = 0x10000 + ((c - 0xD800) << 10) + (c2 - 0xDC00);
        out.push(0xF0 | (cp >> 18), 0x80 | ((cp >> 12) & 0x3F),
                 0x80 | ((cp >> 6) & 0x3F), 0x80 | (cp & 0x3F));
      } else {
        out.push(0xE0 | (c >> 12), 0x80 | ((c >> 6) & 0x3F), 0x80 | (c & 0x3F));
      }
    }
    return new Uint8Array(out);
  }

  function decodeUtf8Stream(bytes) {
    if (decoder) return decoder.decode(bytes, { stream: true });
    var buf = utf8Pending.slice();
    for (var k = 0; k < bytes.length; k++) buf.push(bytes[k]);
    var out = "";
    var i = 0;
    while (i < buf.length) {
      var b = buf[i];
      if (b < 0x80) { out += String.fromCharCode(b); i++; continue; }
      var need = 0, cp = 0;
      if ((b & 0xE0) === 0xC0) { need = 1; cp = b & 0x1F; }
      else if ((b & 0xF0) === 0xE0) { need = 2; cp = b & 0x0F; }
      else if ((b & 0xF8) === 0xF0) { need = 3; cp = b & 0x07; }
      else { out += "\uFFFD"; i++; continue; }
      if (buf.length - i - 1 < need) break;
      var ok = true;
      for (var j = 1; j <= need; j++) {
        var c = buf[i + j];
        if ((c & 0xC0) !== 0x80) { ok = false; break; }
        cp = (cp << 6) | (c & 0x3F);
      }
      if (!ok) { out += "\uFFFD"; i++; continue; }
      i += need + 1;
      if (cp > 0xFFFF) {
        cp -= 0x10000;
        out += String.fromCharCode(0xD800 + (cp >> 10), 0xDC00 + (cp & 0x3FF));
      } else {
        out += String.fromCharCode(cp);
      }
    }
    utf8Pending = buf.slice(i);
    return out;
  }

  function setStatus(s) { statusEl.textContent = s; }

  function stripAnsi(s) {
    return s
      .replace(/\u001b\][^\u0007]*(?:\u0007|\u001b\\)/g, "")
      .replace(/\u001b\[[0-9;?]*[ -\/]*[@-~]/g, "")
      .replace(/\u001b[()][0-9A-Za-z]/g, "")
      .replace(/\u001b[=>]/g, "");
  }

  function appendOutput(text) {
    text = stripAnsi(text);
    if (!text) return;
    output += text;
    if (output.length > 240000) output = output.slice(-200000);
    screenEl.textContent = output;
    screenEl.scrollTop = screenEl.scrollHeight;
  }

  function base64ToBytes(b64) {
    var bin = atob(b64 || "");
    var bytes = new Uint8Array(bin.length);
    for (var i = 0; i < bin.length; i++) bytes[i] = bin.charCodeAt(i);
    return bytes;
  }

  function bytesToBase64(bytes) {
    var bin = "";
    for (var i = 0; i < bytes.length; i++) bin += String.fromCharCode(bytes[i]);
    return btoa(bin);
  }

  function sendInput(text) {
    if (!termId) return;
    var b64 = bytesToBase64(encodeUtf8(text));
    OKDE.call("terminal.input", { id: termId, data: b64 }).catch(function (err) {
      setStatus("输入失败: " + OKDE.errorText(err));
    });
  }

  function sendControl(ch) {
    sendInput(String.fromCharCode(ch.toUpperCase().charCodeAt(0) - 64));
  }

  function keyName(ev) {
    if (ev.key) return ev.key;
    var kc = ev.keyCode || ev.which || 0;
    var names = { 8: "Backspace", 9: "Tab", 13: "Enter", 27: "Escape", 33: "PageUp", 34: "PageDown",
                  35: "End", 36: "Home", 37: "ArrowLeft", 38: "ArrowUp", 39: "ArrowRight",
                  40: "ArrowDown", 45: "Insert", 46: "Delete" };
    if (names[kc]) return names[kc];
    if (kc >= 65 && kc <= 90) return ev.shiftKey ? String.fromCharCode(kc) : String.fromCharCode(kc).toLowerCase();
    if (kc >= 48 && kc <= 57) return ev.shiftKey ? "!@#$%^&*()"[kc - 48] : String.fromCharCode(kc);
    var punct = { 32: " ", 186: ";", 187: "=", 188: ",", 189: "-", 190: ".", 191: "/",
                  192: "`", 219: "[", 220: "\\", 221: "]", 222: "'" };
    var shifted = { ";": ":", "=": "+", ",": "<", "-": "_", ".": ">", "/": "?", "`": "~",
                    "[": "{", "\\": "|", "]": "}", "'": "\"" };
    if (punct[kc]) {
      var ch = punct[kc];
      return ev.shiftKey && shifted[ch] ? shifted[ch] : ch;
    }
    if (ev.charCode) return String.fromCharCode(ev.charCode);
    return "";
  }

  document.addEventListener("keydown", function (ev) {
    if (!termId) return;
    var tag = (ev.target && ev.target.tagName) || "";
    if (tag === "INPUT" || tag === "TEXTAREA" || tag === "SELECT") return;

    var key = keyName(ev);
    if (ev.ctrlKey && !ev.altKey && key && key.length === 1) {
      if (/^[a-zA-Z]$/.test(key)) {
        ev.preventDefault();
        sendControl(key);
        return;
      }
    }

    if (key === "Enter") { ev.preventDefault(); sendInput("\r"); return; }
    if (key === "Backspace") { ev.preventDefault(); sendInput("\u007f"); return; }
    if (key === "Tab") { ev.preventDefault(); sendInput("\t"); return; }
    if (key === "Escape") { ev.preventDefault(); sendInput("\u001b"); return; }
    if (key === "ArrowUp") { ev.preventDefault(); sendInput("\u001b[A"); return; }
    if (key === "ArrowDown") { ev.preventDefault(); sendInput("\u001b[B"); return; }
    if (key === "ArrowRight") { ev.preventDefault(); sendInput("\u001b[C"); return; }
    if (key === "ArrowLeft") { ev.preventDefault(); sendInput("\u001b[D"); return; }
    if (key === "Home") { ev.preventDefault(); sendInput("\u001b[H"); return; }
    if (key === "End") { ev.preventDefault(); sendInput("\u001b[F"); return; }
    if (key === "Delete") { ev.preventDefault(); sendInput("\u001b[3~"); return; }

    if (!ev.ctrlKey && !ev.metaKey && key && key.length === 1) {
      ev.preventDefault();
      sendInput(key);
    }
  });

  screenEl.addEventListener("click", function () { screenEl.focus(); });
  screenEl.focus();

  function closeWindow() {
    var current = termId;
    termId = null;
    if (current) {
      OKDE.call("terminal.close", { id: current }).catch(function () {}).then(function () {
        OKDE.call("shell.requestClose", { kind: "terminal" }).catch(function () {});
      });
    } else {
      OKDE.call("shell.requestClose", { kind: "terminal" }).catch(function () {});
    }
  }
  document.getElementById("close-win").addEventListener("click", closeWindow);

  OKDE.ready.then(function () {
    OKDE.on("terminal.output", function (params) {
      if (!params || params.id !== termId) return;
      var bytes = base64ToBytes(params.data);
      appendOutput(decodeUtf8Stream(bytes));
    });
    OKDE.on("terminal.exit", function (params) {
      if (!params || params.id !== termId) return;
      appendOutput("\n[进程已退出，退出码 " + params.exitCode + "]\n");
      setStatus("进程已退出（退出码 " + params.exitCode + "）");
      termId = null;
    });
    return OKDE.call("terminal.open", { rows: 24, cols: 80 });
  }).then(function (res) {
    termId = res.id;
    setStatus(termId + " · 直接输入命令；Ctrl+C 中断；Ctrl+D 结束输入");
    screenEl.focus();
    return OKDE.call("terminal.resize", { id: termId, rows: 24, cols: 80 }).catch(function () {});
  }).catch(function (err) {
    setStatus("终端打开失败: " + OKDE.errorText(err));
    appendOutput("\n[终端打开失败] " + OKDE.errorText(err) + "\n");
  });
})();