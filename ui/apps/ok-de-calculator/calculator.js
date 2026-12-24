(function () {
  "use strict";

  var displayEl = document.getElementById("display");
  var exprEl = document.getElementById("expr");
  var historyEl = document.getElementById("history");
  var expression = "";
  var history = [];
  var lastResult = null;

  function showError(msg) {
    exprEl.textContent = expression || "";
    displayEl.textContent = msg || "错误";
  }

  function pretty(expr) {
    return String(expr || "").replace(/\*/g, "×").replace(/\//g, "÷");
  }

  /* Recursive descent parser; never uses eval/new Function. */
  function parseExpression(src) {
    var s = String(src || "").replace(/×/g, "*").replace(/÷/g, "/").replace(/−/g, "-");
    var i = 0;
    function peek() { return s.charAt(i); }
    function skip() { while (i < s.length && /\s/.test(s.charAt(i))) i++; }
    function number() {
      skip();
      var start = i;
      var dots = 0;
      while (i < s.length && ((s.charAt(i) >= "0" && s.charAt(i) <= "9") || s.charAt(i) === ".")) {
        if (s.charAt(i) === ".") dots++;
        i++;
      }
      if (start === i || dots > 1) throw new Error("数字格式错误");
      var v = Number(s.slice(start, i));
      if (!isFinite(v)) throw new Error("数字超出范围");
      return v;
    }
    function primary() {
      skip();
      if (peek() === "(") {
        i++;
        var v = expr();
        skip();
        if (peek() !== ")") throw new Error("括号不匹配");
        i++;
        return v;
      }
      if (peek() === "-") { i++; return -primary(); }
      if (peek() === "+") { i++; return primary(); }
      return number();
    }
    function term() {
      var v = primary();
      for (;;) {
        skip();
        var c = peek();
        if (c === "*") { i++; v *= primary(); }
        else if (c === "/") {
          i++;
          var d = primary();
          if (d === 0) throw new Error("不能除以 0");
          v /= d;
        } else break;
      }
      return v;
    }
    function expr() {
      var v = term();
      for (;;) {
        skip();
        var c = peek();
        if (c === "+") { i++; v += term(); }
        else if (c === "-") { i++; v -= term(); }
        else break;
      }
      return v;
    }
    if (!s.trim()) throw new Error("请输入算式");
    var result = expr();
    skip();
    if (i < s.length) throw new Error("算式不完整");
    return result;
  }

  function formatNumber(n) {
    if (!isFinite(n)) return "错误";
    if (Math.abs(n) < 1e-12) n = 0;
    var rounded = Math.round(n * 1e10) / 1e10;
    var text = String(rounded);
    if (text.indexOf("e") >= 0) text = rounded.toExponential(8);
    return text;
  }

  function renderHistory() {
    historyEl.innerHTML = "";
    if (!history.length) {
      var e = document.createElement("div");
      e.className = "app-empty";
      e.style.padding = "8px";
      e.textContent = "暂无记录";
      historyEl.appendChild(e);
      return;
    }
    history.forEach(function (h) {
      var d = document.createElement("div");
      d.className = "hitem";
      d.textContent = pretty(h.expr) + " = " + h.result;
      d.addEventListener("click", function () {
        expression = String(h.result);
        lastResult = h.result;
        exprEl.textContent = "";
        displayEl.textContent = expression;
      });
      historyEl.appendChild(d);
    });
  }

  function saveHistory() {
    OKDE.call("appdata.save", {
      app: "calculator",
      data: { history: history.slice(0, 20) }
    }).catch(function () {});
  }

  function append(tok) {
    if (tok === ".") {
      var tail = expression.match(/[0-9.]*$/)[0];
      if (tail.indexOf(".") >= 0) return;
      if (!tail) expression += "0";
      expression += ".";
    } else if ("+-*/×÷".indexOf(tok) >= 0) {
      if (!expression && tok !== "-") return;
      if (/[+\-*/×÷]$/.test(expression)) {
        if (tok === "-" && /[*/×÷]$/.test(expression)) {
          expression += tok;
          displayEl.textContent = pretty(expression);
          return;
        }
        expression = expression.replace(/[+\-*/×÷]+$/, "") + tok;
      } else {
        expression += tok;
      }
    } else if (tok === "(" || tok === ")") {
      expression += tok;
    } else {
      expression += tok;
    }
    exprEl.textContent = "";
    displayEl.textContent = pretty(expression);
  }

  function calculate() {
    if (!expression) return;
    try {
      var value = parseExpression(expression);
      var result = formatNumber(value);
      exprEl.textContent = pretty(expression) + " =";
      displayEl.textContent = result;
      history.unshift({ expr: expression, result: result });
      history = history.slice(0, 20);
      renderHistory();
      saveHistory();
      lastResult = result;
      expression = result;
      if (expression.startsWith("-")) {
        // keep negative result editable as a fresh expression
      }
    } catch (err) {
      showError(err.message || "错误");
    }
  }

  function clearAll() {
    expression = "";
    lastResult = null;
    exprEl.textContent = "";
    displayEl.textContent = "0";
  }

  function handleKey(k) {
    if (k === "C") clearAll();
    else if (k === "back") {
      expression = expression.slice(0, -1);
      exprEl.textContent = "";
      displayEl.textContent = expression ? pretty(expression) : "0";
    } else if (k === "=") calculate();
    else append(k);
  }

  document.getElementById("keys").addEventListener("click", function (ev) {
    var btn = ev.target.closest ? ev.target.closest("[data-k]") : null;
    if (!btn) return;
    handleKey(btn.getAttribute("data-k"));
  });
  document.getElementById("close-win").addEventListener("click", function () {
    OKDE.call("shell.requestClose", {}).catch(function () {});
  });
  document.addEventListener("keydown", function (ev) {
    var k = ev.key;
    if (k === "Escape") { OKDE.call("shell.requestClose", {}).catch(function () {}); return; }
    if (k === "Enter" || k === "=") { ev.preventDefault(); handleKey("="); return; }
    if (k === "Backspace") { ev.preventDefault(); handleKey("back"); return; }
    if (k === "Delete" || (k && k.toLowerCase() === "c" && !ev.ctrlKey)) { handleKey("C"); return; }
    if (/^[0-9.()+\-*/]$/.test(k)) {
      var mapped = k === "*" ? "×" : (k === "/" ? "÷" : k);
      handleKey(mapped);
    }
  });

  OKDE.ready.then(function () {
    return OKDE.call("appdata.load", { app: "calculator" });
  }).then(function (res) {
    var data = res && res.data && typeof res.data === "object" ? res.data : {};
    history = Array.isArray(data.history) ? data.history.slice(0, 20) : [];
    renderHistory();
  }).catch(function () { renderHistory(); });

  renderHistory();
})();