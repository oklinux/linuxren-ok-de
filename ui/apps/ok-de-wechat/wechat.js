(function () {
  "use strict";

  function $(id) { return document.getElementById(id); }
  var state = {
    loggedIn: false,
    user: null,
    contacts: [],
    chats: [],
    contactMap: {},
    current: null,
    messages: {},
    unread: {},
    seen: {},
    tab: "chats",
    qrToken: 0,
    qrState: "idle",
    checkTimer: 0,
    syncTimer: 0,
    syncActive: false,
    sending: false,
    destroyed: false,
    lastSyncError: false
  };

  var els = {
    login: $("login-view"),
    main: $("main-view"),
    qrImg: $("qr-img"),
    qrPlaceholder: $("qr-placeholder"),
    loginState: $("login-state"),
    refreshQr: $("btn-refresh-qr"),
    conn: $("conn-status"),
    userLabel: $("user-label"),
    logout: $("btn-logout"),
    myAvatar: $("my-avatar"),
    myName: $("my-name"),
    mySub: $("my-sub"),
    tabChats: $("tab-chats"),
    tabContacts: $("tab-contacts"),
    search: $("search-input"),
    chatList: $("chat-list"),
    chatAvatar: $("chat-avatar"),
    chatName: $("chat-name"),
    chatSub: $("chat-sub"),
    messages: $("messages"),
    input: $("msg-input"),
    send: $("btn-send"),
    toast: $("toast")
  };

  var toastTimer = 0;
  function toast(text, isErr) {
    if (!text) return;
    els.toast.textContent = text;
    els.toast.className = "toast" + (isErr ? " err" : "");
    if (toastTimer) clearTimeout(toastTimer);
    toastTimer = setTimeout(function () {
      els.toast.className = "toast hidden";
    }, 3200);
  }

  function errText(err) {
    if (!err) return "未知错误";
    if (typeof err === "string") return err;
    var msg = err.message || "";
    if (!msg && err.code) msg = err.code;
    return msg || "操作失败";
  }

  function setLoginState(text, isErr) {
    els.loginState.textContent = text || "";
    els.loginState.className = "login-state" + (isErr ? " err" : "");
  }

  function showLogin() {
    els.main.style.display = "none";
    els.login.style.display = "flex";
    els.logout.style.display = "none";
    els.userLabel.textContent = "";
    els.conn.textContent = "未登录";
    els.conn.style.color = "";
  }

  function showMain() {
    els.login.style.display = "none";
    els.main.style.display = "flex";
    els.logout.style.display = "";
  }

  function setConn(text, warn) {
    els.conn.textContent = text;
    els.conn.style.color = warn ? "#a6261b" : "#286b32";
  }

  function displayName(c) {
    if (!c) return "";
    return (c.NickName && c.NickName.trim()) || (c.RemarkName && c.RemarkName.trim()) || c.UserName || "";
  }

  function initialOf(name) {
    var s = String(name || "?").replace(/^\s+|\s+$/g, "");
    if (!s) return "?";
    // keep the first code point / character
    return s.charAt(0).toUpperCase();
  }

  function shortTime(sec) {
    var n = Number(sec) || 0;
    if (!n) return "";
    var d = new Date(n * 1000);
    if (isNaN(d.getTime())) return "";
    var now = new Date();
    function p(x) { return x < 10 ? "0" + x : "" + x; }
    if (d.getFullYear() === now.getFullYear() && d.getMonth() === now.getMonth() && d.getDate() === now.getDate()) {
      return p(d.getHours()) + ":" + p(d.getMinutes());
    }
    return p(d.getMonth() + 1) + "-" + p(d.getDate());
  }

  function isGroupUserName(u) {
    return typeof u === "string" && (u.indexOf("@chatroom") >= 0 || (u.indexOf("@") === 0 && u.indexOf("@", 1) > 0));
  }

  function contactSummary(src) {
    if (!src) return null;
    var user = src.UserName || "";
    if (!user) return null;
    var nick = src.NickName || "";
    var remark = src.RemarkName || "";
    return {
      UserName: user,
      NickName: nick || remark || user,
      RemarkName: remark,
      HeadImgUrl: src.HeadImgUrl || "",
      VerifyFlag: Number(src.VerifyFlag) || 0,
      MemberCount: Number(src.MemberCount) || 0,
      EncryChatRoomId: src.EncryChatRoomId || ""
    };
  }

  function indexContacts() {
    state.contactMap = {};
    state.contacts.forEach(function (c) {
      if (c && c.UserName) state.contactMap[c.UserName] = c;
    });
  }

  function findContact(u) {
    if (!u) return null;
    if (state.contactMap[u]) return state.contactMap[u];
    for (var i = 0; i < state.contacts.length; i++) {
      if (state.contacts[i].UserName === u) return state.contacts[i];
    }
    return null;
  }

  function findChat(u) {
    for (var i = 0; i < state.chats.length; i++) {
      if (state.chats[i].UserName === u) return state.chats[i];
    }
    return null;
  }

  function ensureChat(u, fallbackName) {
    var c = findChat(u);
    if (c) return c;
    var src = findContact(u);
    c = src ? contactSummary(src) : {
      UserName: u,
      NickName: fallbackName || (isGroupUserName(u) ? "群聊" : u),
      RemarkName: "",
      HeadImgUrl: "",
      VerifyFlag: 0,
      MemberCount: 0,
      EncryChatRoomId: ""
    };
    c.preview = "";
    c.time = 0;
    c.unread = 0;
    state.chats.unshift(c);
    return c;
  }

  function moveChatToTop(u) {
    var i, found = null;
    for (i = 0; i < state.chats.length; i++) {
      if (state.chats[i].UserName === u) { found = state.chats[i]; break; }
    }
    if (!found) return;
    state.chats.splice(i, 1);
    state.chats.unshift(found);
  }

  /* ---------------- QR login ---------------- */

  function clearCheckTimer() {
    if (state.checkTimer) { clearTimeout(state.checkTimer); state.checkTimer = 0; }
  }

  function scheduleCheck(token, ms) {
    clearCheckTimer();
    state.checkTimer = setTimeout(function () {
      state.checkTimer = 0;
      checkOnce(token);
    }, ms);
  }

  function startQr() {
    clearCheckTimer();
    state.qrToken++;
    var token = state.qrToken;
    state.qrState = "loading";
    state.loggedIn = false;
    showLogin();
    els.qrImg.style.display = "none";
    els.qrImg.removeAttribute("src");
    els.qrPlaceholder.style.display = "block";
    els.qrPlaceholder.textContent = "正在获取二维码…";
    els.refreshQr.disabled = true;
    setLoginState("正在连接微信登录服务器…", false);
    els.conn.textContent = "获取登录二维码";
    els.conn.style.color = "";

    OKDE.call("wechat.qr", {}).then(function (res) {
      if (token !== state.qrToken) return;
      els.refreshQr.disabled = false;
      state.qrState = res.state || "waiting";
      if (res.image) {
        els.qrImg.src = res.image;
        els.qrImg.style.display = "block";
        els.qrPlaceholder.style.display = "none";
      } else {
        els.qrImg.style.display = "none";
        els.qrPlaceholder.style.display = "block";
        els.qrPlaceholder.textContent = res.imageHint || "二维码图片获取失败，请点击刷新";
      }
      setLoginState("请使用手机微信扫描二维码登录", false);
      if (state.qrState !== "expired") scheduleCheck(token, 900);
    }).catch(function (err) {
      if (token !== state.qrToken) return;
      els.refreshQr.disabled = false;
      state.qrState = "error";
      els.qrPlaceholder.style.display = "block";
      els.qrPlaceholder.textContent = "二维码获取失败";
      setLoginState(errText(err), true);
    });
  }

  function checkOnce(token) {
    if (token !== state.qrToken || state.loggedIn || state.destroyed) return;
    OKDE.call("wechat.check", {}).then(function (res) {
      if (token !== state.qrToken || state.loggedIn) return;
      var st = res.state || "waiting";
      state.qrState = st;
      if (st === "confirmed") {
        setLoginState("登录成功，正在初始化…", false);
        enterMain();
        return;
      }
      if (st === "scanned") {
        setLoginState(res.message || "已扫描，请在手机上确认登录", false);
        els.conn.textContent = "等待手机确认";
        els.conn.style.color = "#1f4f86";
        scheduleCheck(token, 1100);
        return;
      }
      if (st === "expired") {
        setLoginState(res.message || "二维码已过期，请刷新", true);
        els.qrPlaceholder.style.display = "block";
        els.qrImg.style.display = "none";
        els.qrPlaceholder.textContent = "二维码已过期";
        els.refreshQr.disabled = false;
        return;
      }
      setLoginState("请使用手机微信扫描二维码登录", false);
      scheduleCheck(token, 1200);
    }).catch(function (err) {
      if (token !== state.qrToken || state.loggedIn) return;
      if (err && err.code === "NETWORK") {
        setLoginState("网络异常，正在重试…", true);
        scheduleCheck(token, 2500);
      } else {
        state.qrState = "error";
        setLoginState(errText(err), true);
        els.refreshQr.disabled = false;
      }
    });
  }

  /* ---------------- Main view ---------------- */

  function stopSync() {
    if (state.syncTimer) { clearTimeout(state.syncTimer); state.syncTimer = 0; }
    state.syncActive = false;
  }

  function enterMain() {
    clearCheckTimer();
    stopSync();
    state.loggedIn = false;
    OKDE.call("wechat.bootstrap", {}).then(function (res) {
      state.loggedIn = true;
      state.user = res.user || { UserName: "", NickName: "" };
      state.contacts = (res.contacts || []).map(contactSummary).filter(function (c) { return !!c; });
      indexContacts();
      state.chats = [];
      (res.chats || []).forEach(function (src) {
        var c = contactSummary(src);
        if (!c) return;
        var fromContact = findContact(c.UserName);
        if (fromContact) c = contactSummary(fromContact);
        c.preview = "";
        c.time = 0;
        c.unread = 0;
        state.chats.push(c);
      });
      state.messages = {};
      state.unread = {};
      state.seen = {};
      state.current = null;
      state.tab = "chats";
      els.search.value = "";
      els.tabChats.className = "side-tab active";
      els.tabContacts.className = "side-tab";

      var nick = state.user.NickName || state.user.UserName || "我";
      els.myName.textContent = nick;
      els.mySub.textContent = state.user.UserName || "已登录";
      els.myAvatar.textContent = initialOf(nick);
      els.userLabel.textContent = nick;
      els.conn.textContent = "已连接，正在同步消息…";
      els.conn.style.color = "#1f4f86";
      showMain();
      renderChatList();
      renderChatHeader();
      renderMessages();
      updateComposerState();
      startSync();
    }).catch(function (err) {
      state.loggedIn = false;
      showLogin();
      setLoginState("初始化失败：" + errText(err), true);
      els.refreshQr.disabled = false;
      if (err && err.code === "NOT_LOGGED_IN") startQr();
    });
  }

  function startSync() {
    stopSync();
    if (!state.loggedIn || state.destroyed) return;
    syncOnce();
  }

  function scheduleSync(ms) {
    if (!state.loggedIn || state.destroyed) return;
    if (state.syncTimer) clearTimeout(state.syncTimer);
    state.syncTimer = setTimeout(function () {
      state.syncTimer = 0;
      syncOnce();
    }, ms);
  }

  function syncOnce() {
    if (!state.loggedIn || state.destroyed || state.syncActive) return;
    state.syncActive = true;
    OKDE.call("wechat.sync", {}).then(function (res) {
      state.syncActive = false;
      if (!state.loggedIn) return;
      if (res && res.expired) {
        handleExpired("登录已失效，请重新扫码");
        return;
      }
      if (state.lastSyncError) {
        state.lastSyncError = false;
        setConn("已连接", false);
      }
      if (res) {
        handleModContacts(res.modContacts || []);
        handleDelContacts(res.delContacts || []);
        var msgs = res.messages || [];
        for (var i = 0; i < msgs.length; i++) handleIncoming(msgs[i]);
      }
      scheduleSync(res && res.timeout ? 700 : 260);
    }).catch(function (err) {
      state.syncActive = false;
      if (!state.loggedIn) return;
      if (err && err.code === "NOT_LOGGED_IN") {
        handleExpired("登录已失效，请重新扫码");
        return;
      }
      state.lastSyncError = true;
      setConn("同步异常，正在重试…", true);
      scheduleSync(2200);
    });
  }

  function handleExpired(msg) {
    stopSync();
    state.loggedIn = false;
    state.user = null;
    state.current = null;
    showLogin();
    setLoginState(msg || "登录已失效，请重新扫码", true);
    els.qrPlaceholder.style.display = "block";
    els.qrPlaceholder.textContent = "登录已失效";
    els.qrImg.style.display = "none";
    els.refreshQr.disabled = false;
    toast(msg || "登录已失效", true);
  }

  function handleModContacts(list) {
    var changed = false;
    for (var i = 0; i < list.length; i++) {
      var c = contactSummary(list[i]);
      if (!c) continue;
      if (state.contactMap[c.UserName]) {
        var dst = state.contactMap[c.UserName];
        dst.NickName = c.NickName;
        dst.RemarkName = c.RemarkName;
        dst.HeadImgUrl = c.HeadImgUrl;
        dst.MemberCount = c.MemberCount;
        dst.EncryChatRoomId = c.EncryChatRoomId;
      } else {
        state.contacts.push(c);
        state.contactMap[c.UserName] = c;
      }
      var chat = findChat(c.UserName);
      if (chat) {
        chat.NickName = c.NickName;
        chat.RemarkName = c.RemarkName;
        chat.MemberCount = c.MemberCount;
      }
      changed = true;
    }
    if (changed) {
      renderChatList();
      if (state.current) renderChatHeader();
    }
  }

  function handleDelContacts(list) {
    if (!list || !list.length) return;
    var removed = {};
    for (var i = 0; i < list.length; i++) {
      if (list[i] && list[i].UserName) removed[list[i].UserName] = true;
    }
    state.contacts = state.contacts.filter(function (c) { return !removed[c.UserName]; });
    indexContacts();
    renderChatList();
  }

  function messageType(m) {
    var t = m.MsgType;
    if (t === undefined || t === null) t = m.Type;
    return Number(t) || 0;
  }

  function contentType(type) {
    if (type === 3) return "[图片]";
    if (type === 34) return "[语音]";
    if (type === 43) return "[视频]";
    if (type === 47) return "[表情]";
    if (type === 48) return "[位置]";
    if (type === 42) return "[名片]";
    if (type === 49) return "[链接/文件消息]";
    return "[消息类型 " + type + "]";
  }

  function cleanContent(type, content, chatId) {
    if (type !== 1) return type === 10000 ? content : contentType(type);
    if (isGroupUserName(chatId)) {
      var idx = content.indexOf(":\n");
      if (idx > 0 && idx < 90) return content.slice(idx + 2);
    }
    return content;
  }

  function handleIncoming(m) {
    if (!m) return;
    var type = messageType(m);
    if (type === 51) return; // read sync
    var self = state.user ? state.user.UserName : "";
    var from = m.FromUserName || "";
    var to = m.ToUserName || "";
    var chatId = (from === self) ? to : from;
    if (!chatId) return;
    var chat = ensureChat(chatId);
    var content = cleanContent(type, m.Content || "", chatId);

    var key = String(m.MsgId || m.ClientMsgId || m.LocalID || "") + "|" + from + "|" + type + "|" + content.slice(0, 80);
    if (state.seen[key]) return;
    state.seen[key] = 1;
    if (Object.keys(state.seen).length > 3000) {
      var keys = Object.keys(state.seen);
      for (var k = 0; k < 1000; k++) delete state.seen[keys[k]];
    }

    var isSelf = (from === self);
    var time = Number(m.CreateTime) || Math.floor(Date.now() / 1000);
    if (!state.messages[chatId]) state.messages[chatId] = [];
    state.messages[chatId].push({
      from: from,
      self: isSelf,
      type: type,
      system: type === 10000,
      content: content,
      time: time,
      msgId: m.MsgId || ""
    });
    if (state.messages[chatId].length > 500) state.messages[chatId].shift();

    chat.preview = isSelf && !content ? content : content;
    if (!content && type === 10000) chat.preview = "系统消息";
    chat.time = time;
    moveChatToTop(chatId);
    if (state.current !== chatId && !isSelf) {
      chat.unread = (chat.unread || 0) + 1;
    }

    if (state.current === chatId) {
      appendMessageRow(state.messages[chatId][state.messages[chatId].length - 1]);
      scrollMessagesBottom();
      chat.unread = 0;
    }
    renderChatList();
  }

  function renderChatList() {
    var q = (els.search.value || "").replace(/^\s+|\s+$/g, "").toLowerCase();
    var list = [];
    if (state.tab === "chats") {
      list = state.chats.slice();
    } else {
      list = state.contacts.filter(function (c) {
        return !state.user || c.UserName !== state.user.UserName;
      });
    }
    els.chatList.innerHTML = "";
    var filtered = list.filter(function (c) {
      if (!q) return true;
      var name = displayName(c).toLowerCase();
      return name.indexOf(q) >= 0 || (c.UserName || "").toLowerCase().indexOf(q) >= 0;
    });
    if (!filtered.length) {
      var empty = document.createElement("div");
      empty.className = "app-empty";
      empty.style.padding = "18px 8px";
      empty.style.fontSize = "12px";
      empty.textContent = state.tab === "chats" ? (q ? "没有匹配的会话" : "暂无会话") : (q ? "没有匹配的联系人" : "暂无联系人");
      els.chatList.appendChild(empty);
      return;
    }
    filtered.forEach(function (c) {
      var item = document.createElement("div");
      item.className = "chat-item" + (state.current === c.UserName ? " active" : "");
      item.setAttribute("data-user", c.UserName);
      var name = displayName(c);
      var av = document.createElement("div");
      av.className = "avatar";
      av.textContent = initialOf(name);
      var body = document.createElement("div");
      body.className = "chat-item-body";
      var top = document.createElement("div");
      top.className = "chat-item-top";
      var nm = document.createElement("div");
      nm.className = "chat-item-name";
      nm.textContent = name;
      var tm = document.createElement("div");
      tm.className = "chat-item-time";
      tm.textContent = shortTime(c.time);
      top.appendChild(nm);
      top.appendChild(tm);
      var preview = document.createElement("div");
      preview.className = "chat-item-preview";
      preview.textContent = state.tab === "chats" ? (c.preview || (c.UserName ? "点击开始聊天" : "")) : (isGroupUserName(c.UserName) ? "群聊" : "微信联系人");
      body.appendChild(top);
      body.appendChild(preview);
      item.appendChild(av);
      item.appendChild(body);
      var unread = Number(c.unread) || 0;
      if (state.tab === "chats" && unread > 0) {
        var badge = document.createElement("div");
        badge.className = "unread-badge";
        badge.textContent = unread > 99 ? "99+" : String(unread);
        item.appendChild(badge);
      }
      item.addEventListener("click", function () {
        selectChat(c.UserName);
      });
      els.chatList.appendChild(item);
    });
  }

  function selectChat(u) {
    if (!u) return;
    var c = ensureChat(u);
    state.current = u;
    c.unread = 0;
    renderChatList();
    renderChatHeader();
    renderMessages();
    updateComposerState();
    scrollMessagesBottom();
  }

  function renderChatHeader() {
    if (!state.current) {
      els.chatAvatar.textContent = "微";
      els.chatName.textContent = "选择一个会话开始聊天";
      els.chatSub.textContent = "消息同步由网页版微信协议提供";
      return;
    }
    var c = findChat(state.current) || findContact(state.current) || { UserName: state.current, NickName: state.current };
    var name = displayName(c);
    els.chatAvatar.textContent = initialOf(name);
    els.chatName.textContent = name;
    els.chatSub.textContent = isGroupUserName(state.current) ? "群聊 · " + state.current : "联系人 · " + state.current;
  }

  function renderMessages() {
    els.messages.innerHTML = "";
    if (!state.current) {
      var empty = document.createElement("div");
      empty.className = "app-empty";
      empty.textContent = "请选择左侧会话或联系人";
      els.messages.appendChild(empty);
      return;
    }
    var list = state.messages[state.current] || [];
    if (!list.length) {
      var hint = document.createElement("div");
      hint.className = "app-empty";
      hint.textContent = "暂无消息";
      els.messages.appendChild(hint);
      return;
    }
    for (var i = 0; i < list.length; i++) appendMessageRow(list[i]);
  }

  function appendMessageRow(msg) {
    if (!state.current && msg) return;
    if (!msg) return;
    // remove empty hint if present
    var hint = els.messages.querySelector(".app-empty");
    if (hint && hint.parentNode === els.messages) els.messages.removeChild(hint);
    if (msg.system) {
      var sys = document.createElement("div");
      sys.className = "msg-system";
      sys.textContent = msg.content || "系统消息";
      els.messages.appendChild(sys);
      return;
    }
    var row = document.createElement("div");
    row.className = "msg-row" + (msg.self ? " me" : "");
    var bubble = document.createElement("div");
    bubble.className = "msg-bubble";
    bubble.textContent = msg.content || "";
    if (msg.time) bubble.title = OKDE.formatTime(msg.time);
    row.appendChild(bubble);
    els.messages.appendChild(row);
  }

  function scrollMessagesBottom() {
    els.messages.scrollTop = els.messages.scrollHeight;
  }

  function updateComposerState() {
    var hasTarget = !!state.current;
    var text = els.input.value || "";
    els.input.disabled = !hasTarget;
    els.send.disabled = !hasTarget || state.sending || text.replace(/^\s+|\s+$/g, "").length === 0;
    if (state.sending) {
      els.send.textContent = "发送中…";
    } else {
      els.send.textContent = "发送";
    }
  }

  function sendMessage() {
    if (state.sending || !state.current) return;
    var text = els.input.value || "";
    if (!text.replace(/^\s+|\s+$/g, "").length) return;
    if (text.length > 4000) {
      toast("消息内容过长（最多 4000 字符/字节）", true);
      return;
    }
    var target = state.current;
    var self = state.user ? state.user.UserName : "";
    state.sending = true;
    updateComposerState();
    OKDE.call("wechat.send", { userName: target, text: text }).then(function (res) {
      state.sending = false;
      if (state.current === target) {
        var chat = ensureChat(target);
        var time = Number(res.timestamp) || Math.floor(Date.now() / 1000);
        var entry = {
          from: self,
          self: true,
          type: 1,
          system: false,
          content: text,
          time: time,
          msgId: res.msgId || ""
        };
        if (!state.messages[target]) state.messages[target] = [];
        state.messages[target].push(entry);
        if (state.messages[target].length > 500) state.messages[target].shift();
        chat.preview = text;
        chat.time = time;
        moveChatToTop(target);
        appendMessageRow(entry);
        scrollMessagesBottom();
        renderChatList();
        els.input.value = "";
      }
      updateComposerState();
    }).catch(function (err) {
      state.sending = false;
      toast("发送失败：" + errText(err), true);
      updateComposerState();
    });
  }

  function logout() {
    stopSync();
    state.loggedIn = false;
    state.qrToken++;
    clearCheckTimer();
    state.user = null;
    state.current = null;
    state.chats = [];
    state.contacts = [];
    state.contactMap = {};
    state.messages = {};
    state.unread = {};
    state.seen = {};
    state.sending = false;
    showLogin();
    els.refreshQr.disabled = true;
    els.qrImg.style.display = "none";
    els.qrPlaceholder.style.display = "block";
    els.qrPlaceholder.textContent = "正在退出登录…";
    setLoginState("正在退出登录…", false);
    OKDE.call("wechat.logout", {}).catch(function () {}).then(function () {
      if (state.destroyed) return;
      startQr();
    });
  }

  function bindEvents() {
    $("close-win").addEventListener("click", function () {
      state.destroyed = true;
      stopSync();
      clearCheckTimer();
      OKDE.call("shell.requestClose", {}).catch(function () {});
    });
    window.addEventListener("beforeunload", function () {
      state.destroyed = true;
      stopSync();
      clearCheckTimer();
    });
    els.refreshQr.addEventListener("click", startQr);
    els.logout.addEventListener("click", logout);
    els.tabChats.addEventListener("click", function () {
      state.tab = "chats";
      els.tabChats.className = "side-tab active";
      els.tabContacts.className = "side-tab";
      renderChatList();
    });
    els.tabContacts.addEventListener("click", function () {
      state.tab = "contacts";
      els.tabChats.className = "side-tab";
      els.tabContacts.className = "side-tab active";
      renderChatList();
    });
    els.search.addEventListener("input", renderChatList);
    els.input.addEventListener("input", updateComposerState);
    els.input.addEventListener("keydown", function (ev) {
      if (ev.isComposing || ev.keyCode === 229) return;
      if (ev.key === "Enter" && !ev.shiftKey) {
        ev.preventDefault();
        sendMessage();
      }
    });
    els.send.addEventListener("click", sendMessage);
  }

  function init() {
    bindEvents();
    updateComposerState();
    OKDE.call("wechat.status", {}).then(function (res) {
      if (res && res.loggedIn) {
        enterMain();
      } else {
        if (res && res.error) setLoginState(res.error, true);
        startQr();
      }
    }).catch(function (err) {
      showLogin();
      setLoginState("无法连接 ok-de 后端：" + errText(err), true);
      els.refreshQr.disabled = false;
    });
  }

  OKDE.ready.then(init).catch(function (err) {
    showLogin();
    setLoginState(errText(err), true);
    els.refreshQr.disabled = true;
  });
})();
