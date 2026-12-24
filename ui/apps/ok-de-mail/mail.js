(function () {
  "use strict";

  function $(id) { return document.getElementById(id); }

  var state = {
    accounts: [],
    accountId: null,
    folders: [],
    folder: "INBOX",
    messages: [],
    message: null,
    currentSeen: false,
    composeAtts: [],
    pendingCompose: null,
    deleteMsgArmed: false,
    deleteMsgTimer: 0,
    deleteAcctArmed: false,
    deleteAcctTimer: 0
  };

  var toastTimer = 0;
  function toast(msg, isErr) {
    var el = $("toast");
    el.textContent = msg;
    el.className = "toast" + (isErr ? " err" : "");
    if (toastTimer) clearTimeout(toastTimer);
    toastTimer = setTimeout(function () { el.className = "toast hidden"; }, 3500);
  }
  function setStatus(s) { $("status").textContent = s || ""; }
  function errText(err) { return OKDE.errorText(err); }

  /* ------------------------------------------------------------ */
  /* modal                                                         */
  /* ------------------------------------------------------------ */

  var modalKind = null;
  function openModal(title, bodyHtml, footHtml, kind) {
    $("modal-title").textContent = title;
    $("modal-body").innerHTML = bodyHtml;
    $("modal-foot").innerHTML = footHtml;
    $("overlay").className = "overlay";
    modalKind = kind || "generic";
  }
  function closeModal() {
    $("overlay").className = "overlay hidden";
    $("modal-body").innerHTML = "";
    $("modal-foot").innerHTML = "";
    modalKind = null;
    state.deleteAcctArmed = false;
    if (state.deleteAcctTimer) { clearTimeout(state.deleteAcctTimer); state.deleteAcctTimer = 0; }
  }

  /* ------------------------------------------------------------ */
  /* accounts                                                      */
  /* ------------------------------------------------------------ */

  function accountById(id) {
    for (var i = 0; i < state.accounts.length; i++)
      if (state.accounts[i].id === id) return state.accounts[i];
    return null;
  }

  function renderAccountSelect() {
    var sel = $("acct-select");
    sel.innerHTML = "";
    if (!state.accounts.length) {
      var o = document.createElement("option");
      o.value = ""; o.textContent = "（未配置账号）";
      sel.appendChild(o);
      return;
    }
    state.accounts.forEach(function (a) {
      var opt = document.createElement("option");
      opt.value = a.id;
      opt.textContent = (a.name || a.email) + " <" + a.email + ">";
      sel.appendChild(opt);
    });
    sel.value = state.accountId || state.accounts[0].id;
  }

  function chooseAccount(id) {
    state.accountId = id || null;
    state.folder = "INBOX";
    state.messages = [];
    state.message = null;
    renderMessages();
    clearReader();
    renderAccountSelect();
    if (state.accountId) loadFolders();
    else setStatus("请先配置邮箱账户");
  }

  function refreshAccounts(preferId) {
    return OKDE.call("mail.accounts.list", {}).then(function (res) {
      state.accounts = res || [];
      if (preferId) state.accountId = preferId;
      if (!state.accountId || !accountById(state.accountId)) {
        state.accountId = state.accounts.length ? state.accounts[0].id : null;
      }
      renderAccountSelect();
      if (state.accountId) {
        loadFolders();
      } else {
        state.folders = [];
        renderFolders();
        renderMessages();
        clearReader();
        setStatus("请先在「账户管理」中添加邮箱账户");
        openAccountModal(null);
      }
      if (state.pendingCompose && state.accountId) {
        var pending = state.pendingCompose;
        state.pendingCompose = null;
        openCompose(pending);
      }
    }).catch(function (err) {
      toast("读取账号失败：" + errText(err), true);
    });
  }

  function protocolOf(acct) {
    return acct && acct.recvProtocol === "pop3" ? "pop3" : "imap";
  }

  function updateRecvLabels() {
    var protoEl = $("acc-protocol");
    var pop = protocolOf({ recvProtocol: protoEl ? protoEl.value : "imap" }) === "pop3";
    if ($("acc-recv-label")) $("acc-recv-label").textContent = pop ? "POP3" : "IMAP";
    if ($("acc-imaphost")) $("acc-imaphost").placeholder = pop ? "pop3.example.com" : "imap.example.com";
  }

  function defaultRecvPort(proto, sec) {
    if (proto === "pop3") return sec === "tls" ? 995 : 110;
    return sec === "tls" ? 993 : 143;
  }

  function fillAccountForm(acct) {
    function v(id, val) { var el = $(id); if (el) el.value = val == null ? "" : val; }
    var proto = protocolOf(acct);
    v("acc-name", acct ? acct.name : "");
    v("acc-email", acct ? acct.email : "");
    v("acc-username", acct ? acct.username : "");
    var pw = $("acc-password");
    if (pw) {
      pw.value = "";
      pw.placeholder = acct && acct.hasPassword ? "留空保持不变" : "密码或授权码";
    }
    v("acc-protocol", proto);
    updateRecvLabels();
    v("acc-imaphost", acct ? (proto === "pop3" ? acct.pop3Host : acct.imapHost) : "");
    v("acc-imapsecurity", acct ? ((proto === "pop3" ? acct.pop3Security : acct.imapSecurity) || "tls") : "tls");
    v("acc-imapport", acct ? (proto === "pop3" ? acct.pop3Port : acct.imapPort) : defaultRecvPort(proto, $("acc-imapsecurity").value || "tls"));
    v("acc-smtphost", acct ? acct.smtpHost : "");
    v("acc-smtpport", acct ? acct.smtpPort : 465);
    v("acc-smtpsecurity", acct ? acct.smtpSecurity : "tls");
    var vt = $("acc-verifytls");
    if (vt) vt.checked = acct ? !!acct.verifyTls : true;
  }

  function accountModalHtml(selectedId) {
    var opts = '<option value="">＋ 新建账号</option>';
    state.accounts.forEach(function (a) {
      opts += '<option value="' + OKDE.escape(a.id) + '">' + OKDE.escape((a.name || a.email) + " <" + a.email + ">") + "</option>";
    });
    function secSelect(id, val) {
      var list = [["tls", "TLS / SSL（直接加密）"], ["starttls", "STARTTLS（端口协商加密）"], ["none", "不加密"]];
      var h = '<select id="' + id + '" class="app-select">';
      list.forEach(function (it) {
        h += '<option value="' + it[0] + '"' + (val === it[0] ? " selected" : "") + ">" + it[1] + "</option>";
      });
      return h + "</select>";
    }
    var h = "";
    h += '<div class="acct-bar"><label class="app-hint">编辑</label><select id="acc-pick" class="app-select">' + opts + "</select></div>";
    h += '<div class="mail-form-row"><label>名称</label><input id="acc-name" class="app-input" placeholder="显示名称（可选）"></div>';
    h += '<div class="mail-form-row"><label>邮箱</label><input id="acc-email" class="app-input" placeholder="name@example.com"></div>';
    h += '<div class="mail-form-row"><label>用户名</label><input id="acc-username" class="app-input" placeholder="通常为完整邮箱地址"></div>';
    h += '<div class="mail-form-row"><label>密码</label><input id="acc-password" type="password" class="app-input" autocomplete="off"></div>';
    h += '<div class="app-divider"></div>';
    h += '<div class="mail-form-row"><label>收信协议</label><select id="acc-protocol" class="app-select"><option value="imap">IMAP4rev1</option><option value="pop3">POP3</option></select></div>';
    h += '<div class="mail-form-row"><label id="acc-recv-label">IMAP</label><input id="acc-imaphost" class="app-input" placeholder="imap.example.com"><input id="acc-imapport" class="app-input" type="number" style="flex:0 0 76px;" title="收信端口"></div>';
    h += '<div class="mail-form-row"><label>安全</label>' + secSelect("acc-imapsecurity", "tls") + "</div>";
    h += '<div class="mail-form-row"><label>SMTP</label><input id="acc-smtphost" class="app-input" placeholder="smtp.example.com"><input id="acc-smtpport" class="app-input" type="number" style="flex:0 0 76px;" title="SMTP 端口"></div>';
    h += '<div class="mail-form-row"><label>安全</label>' + secSelect("acc-smtpsecurity", "tls") + "</div>";
    h += '<div class="mail-form-row"><label></label><label class="inline-check"><input type="checkbox" id="acc-verifytls" checked> 校验服务器 TLS 证书（自签证书测试时才关闭）</label></div>';
    h += '<div class="app-hint" style="margin-top:6px;">账号与密码保存在本地 ~/.config/ok-de/mail/accounts.json（权限 0600）。POP3 仅支持 INBOX 收件，邮件按需下载到本地缓存，已读标记保存在本地；发信仍使用 SMTP。</div>';

    var foot = '<button class="app-btn primary" id="btn-acc-save">保存账号</button>' +
      '<button class="app-btn danger" id="btn-acc-delete">删除</button>' +
      '<span class="spacer"></span>' +
      '<button class="app-btn" id="btn-acc-close">关闭</button>';
    return { body: h, foot: foot, selected: selectedId || "" };
  }

  function openAccountModal(selectedId) {
    var m = accountModalHtml(selectedId);
    openModal("邮箱账户管理", m.body, m.foot, "account");
    var pick = $("acc-pick");
    pick.value = m.selected && accountById(m.selected) ? m.selected : "";
    pick.addEventListener("change", function () {
      state.deleteAcctArmed = false;
      $("btn-acc-delete").textContent = "删除";
      fillAccountForm(pick.value ? accountById(pick.value) : null);
    });
    fillAccountForm(m.selected ? accountById(m.selected) : null);
    if (selectedId && !accountById(selectedId)) fillAccountForm(null);

    $("acc-protocol").addEventListener("change", function () {
      updateRecvLabels();
      $("acc-imapport").value = defaultRecvPort(this.value, $("acc-imapsecurity").value || "tls");
    });
    $("acc-imapsecurity").addEventListener("change", function () {
      $("acc-imapport").value = defaultRecvPort($("acc-protocol").value, this.value);
    });
    $("acc-smtpsecurity").addEventListener("change", function () {
      var p = $("acc-smtpport");
      if (this.value === "tls") p.value = 465;
      else if (this.value === "starttls") p.value = 587;
    });

    $("btn-acc-close").addEventListener("click", closeModal);
    $("btn-acc-save").addEventListener("click", saveAccountFromForm);
    $("btn-acc-delete").addEventListener("click", function () {
      var id = $("acc-pick").value;
      if (!id) { toast("请选择要删除的账号", true); return; }
      var btn = $("btn-acc-delete");
      if (!state.deleteAcctArmed) {
        state.deleteAcctArmed = true;
        btn.textContent = "确认删除？";
        state.deleteAcctTimer = setTimeout(function () {
          state.deleteAcctArmed = false;
          if (btn) btn.textContent = "删除";
        }, 3500);
        return;
      }
      if (state.deleteAcctTimer) { clearTimeout(state.deleteAcctTimer); state.deleteAcctTimer = 0; }
      state.deleteAcctArmed = false;
      btn.disabled = true;
      OKDE.call("mail.accounts.delete", { id: id }).then(function () {
        toast("账号已删除");
        closeModal();
        if (state.accountId === id) state.accountId = null;
        refreshAccounts();
      }).catch(function (err) {
        btn.disabled = false;
        btn.textContent = "删除";
        toast("删除失败：" + errText(err), true);
      });
    });
  }

  function saveAccountFromForm() {
    var id = $("acc-pick").value;
    var proto = $("acc-protocol").value === "pop3" ? "pop3" : "imap";
    var recvHost = $("acc-imaphost").value.trim();
    var recvSec = $("acc-imapsecurity").value;
    var recvPort = parseInt($("acc-imapport").value, 10) || defaultRecvPort(proto, recvSec);
    var acct = {
      id: id,
      name: $("acc-name").value,
      email: $("acc-email").value,
      username: $("acc-username").value,
      password: $("acc-password").value,
      recvProtocol: proto,
      imapHost: proto === "imap" ? recvHost : "",
      imapPort: proto === "imap" ? recvPort : 993,
      imapSecurity: proto === "imap" ? recvSec : "tls",
      pop3Host: proto === "pop3" ? recvHost : "",
      pop3Port: proto === "pop3" ? recvPort : 995,
      pop3Security: proto === "pop3" ? recvSec : "tls",
      smtpHost: $("acc-smtphost").value,
      smtpPort: parseInt($("acc-smtpport").value, 10) || 465,
      smtpSecurity: $("acc-smtpsecurity").value,
      verifyTls: $("acc-verifytls").checked
    };
    if (!acct.email || acct.email.indexOf("@") < 0) { toast("请输入有效的邮箱地址", true); return; }
    if (!acct.username) { toast("请填写登录用户名", true); return; }
    if (!recvHost || !acct.smtpHost) { toast("请填写收信服务器和 SMTP 服务器", true); return; }
    var existing = id ? accountById(id) : null;
    if (!acct.password && !(existing && existing.hasPassword)) { toast("请填写邮箱密码或授权码", true); return; }
    var btn = $("btn-acc-save");
    btn.disabled = true;
    OKDE.call("mail.accounts.save", { account: acct }).then(function (saved) {
      toast("账号已保存");
      closeModal();
      state.accountId = saved && saved.id ? saved.id : state.accountId;
      refreshAccounts(state.accountId);
    }).catch(function (err) {
      btn.disabled = false;
      toast("保存失败：" + errText(err), true);
    });
  }

  /* ------------------------------------------------------------ */
  /* folders / message list                                       */
  /* ------------------------------------------------------------ */

  var folderLabels = {
    "INBOX": "收件箱", "Sent": "已发送", "Sent Messages": "已发送", "Sent Items": "已发送",
    "Drafts": "草稿箱", "Trash": "废纸篓", "Deleted Messages": "废纸篓", "Deleted Items": "废纸篓",
    "Junk": "垃圾邮件", "Junk E-mail": "垃圾邮件", "Spam": "垃圾邮件", "Archive": "归档"
  };
  function folderLabel(name) {
    if (folderLabels[name]) return folderLabels[name];
    if (/^INBOX\./i.test(name) || /^INBOX\//i.test(name)) return name.replace(/^INBOX[.\/]/i, "");
    return name;
  }

  function renderFolders() {
    var box = $("folder-list");
    box.innerHTML = "";
    if (!state.folders.length) {
      box.innerHTML = '<div class="app-empty" style="padding:10px 2px;font-size:12px;">暂无文件夹</div>';
      return;
    }
    state.folders.forEach(function (f) {
      if (f.selectable === false) return;
      var b = document.createElement("button");
      b.className = "folder-item" + (f.name === state.folder ? " active" : "");
      b.textContent = folderLabel(f.name);
      b.title = f.name;
      b.addEventListener("click", function () {
        if (state.folder === f.name) return;
        state.folder = f.name;
        state.message = null;
        clearReader();
        renderFolders();
        loadMessages();
      });
      box.appendChild(b);
    });
  }

  function loadFolders() {
    if (!state.accountId) return;
    setStatus("正在连接邮箱…");
    OKDE.call("mail.folders.list", { accountId: state.accountId }).then(function (res) {
      state.folders = res || [];
      var names = state.folders.map(function (f) { return f.name; });
      if (names.indexOf(state.folder) < 0) {
        if (names.indexOf("INBOX") >= 0) state.folder = "INBOX";
        else {
          var first = null;
          for (var i = 0; i < state.folders.length; i++) {
            if (state.folders[i].selectable !== false) { first = state.folders[i].name; break; }
          }
          state.folder = first || "INBOX";
        }
      }
      renderFolders();
      loadMessages();
    }).catch(function (err) {
      setStatus("");
      state.folders = [];
      renderFolders();
      renderMessages();
      toast("连接邮箱失败：" + errText(err), true);
    });
  }

  function renderMessages() {
    var box = $("message-list");
    $("folder-title").textContent = folderLabel(state.folder || "INBOX");
    box.innerHTML = "";
    if (!state.messages.length) {
      box.innerHTML = '<div class="app-empty" style="padding:16px 8px;font-size:12px;">暂无邮件</div>';
      return;
    }
    state.messages.forEach(function (m) {
      var d = document.createElement("div");
      d.className = "msg-item" + (m.seen ? "" : " unread") + (state.message && state.message.uid === m.uid ? " active" : "");
      d.setAttribute("data-uid", String(m.uid));
      var from = document.createElement("div");
      from.className = "msg-from";
      from.textContent = m.from || "(未知发件人)";
      from.title = m.from || "";
      var subj = document.createElement("div");
      subj.className = "msg-subject";
      subj.textContent = m.subject || "(无主题)";
      subj.title = m.subject || "";
      var meta = document.createElement("div");
      meta.className = "msg-meta";
      var date = document.createElement("span");
      date.textContent = shortDate(m.date);
      var sp = document.createElement("span"); sp.className = "spacer";
      var size = document.createElement("span");
      size.textContent = OKDE.formatSize(m.size || 0);
      meta.appendChild(date); meta.appendChild(sp); meta.appendChild(size);
      d.appendChild(from); d.appendChild(subj); d.appendChild(meta);
      d.addEventListener("click", function () { openMessage(m.uid); });
      box.appendChild(d);
    });
  }

  function shortDate(s) {
    if (!s) return "";
    var d = new Date(s);
    if (!isNaN(d.getTime())) {
      function p(n) { return n < 10 ? "0" + n : "" + n; }
      return (d.getMonth() + 1) + "-" + p(d.getDate()) + " " + p(d.getHours()) + ":" + p(d.getMinutes());
    }
    return s.length > 22 ? s.slice(0, 22) : s;
  }

  function loadMessages() {
    if (!state.accountId) return;
    var box = $("message-list");
    box.innerHTML = '<div class="app-empty" style="padding:16px 8px;font-size:12px;">正在加载…</div>';
    setStatus("正在加载 " + folderLabel(state.folder) + "…");
    OKDE.call("mail.messages.list", {
      accountId: state.accountId, folder: state.folder, limit: 50
    }).then(function (res) {
      state.messages = res || [];
      renderMessages();
      setStatus(state.messages.length ? "共 " + state.messages.length + " 封（最近 50 封）" : "没有邮件");
    }).catch(function (err) {
      state.messages = [];
      renderMessages();
      setStatus("");
      toast("加载邮件列表失败：" + errText(err), true);
    });
  }

  /* ------------------------------------------------------------ */
  /* reader                                                        */
  /* ------------------------------------------------------------ */

  function clearReader() {
    $("reader-head").style.display = "none";
    $("reader-head").innerHTML = "";
    $("reader-body").innerHTML = '<div class="app-empty">选择一封邮件查看</div>';
    $("reader-status").textContent = "";
    $("btn-reply").disabled = true;
    $("btn-flag").disabled = true;
    $("btn-delete").disabled = true;
    $("btn-flag").textContent = "标记未读";
    state.currentSeen = false;
    state.deleteMsgArmed = false;
    $("btn-delete").textContent = "删除";
  }

  function findMessage(uid) {
    for (var i = 0; i < state.messages.length; i++)
      if (Number(state.messages[i].uid) === Number(uid)) return state.messages[i];
    return null;
  }

  function openMessage(uid) {
    var msg = findMessage(uid);
    if (!msg) return;
    state.message = { uid: msg.uid, folder: state.folder };
    state.currentSeen = !!msg.seen;
    renderMessages();
    $("reader-head").style.display = "none";
    $("reader-head").innerHTML = "";
    $("reader-body").innerHTML = '<div class="app-empty">正在加载邮件…</div>';
    $("reader-status").textContent = "";
    $("btn-reply").disabled = true;
    $("btn-flag").disabled = true;
    $("btn-delete").disabled = true;

    OKDE.call("mail.message.get", {
      accountId: state.accountId, folder: state.folder, uid: msg.uid
    }).then(function (res) {
      if (!state.message || Number(state.message.uid) !== Number(msg.uid)) return;
      state.message = res;
      renderReader(msg, res);
      if (!msg.seen) {
        msg.seen = true;
        state.currentSeen = true;
        renderMessages();
        updateFlagButton();
        OKDE.call("mail.message.setFlags", {
          accountId: state.accountId, folder: state.folder, uid: msg.uid, flag: "\\Seen", add: true
        }).catch(function () {});
      }
    }).catch(function (err) {
      $("reader-body").innerHTML = '<div class="app-empty">读取失败：' + OKDE.escape(errText(err)) + "</div>";
    });
  }

  function updateFlagButton() {
    $("btn-flag").textContent = state.currentSeen ? "标记未读" : "标记已读";
  }

  function renderReader(listMsg, msg) {
    var head = $("reader-head");
    head.innerHTML = "";
    var subj = document.createElement("div");
    subj.className = "r-subject";
    subj.textContent = listMsg.subject || "(无主题)";
    head.appendChild(subj);
    var lines = [
      ["发件人", listMsg.from || ""],
      ["收件人", listMsg.to || ""],
      ["时间", listMsg.date || ""]
    ];
    lines.forEach(function (it) {
      if (!it[1]) return;
      var d = document.createElement("div");
      d.className = "r-line";
      var b = document.createElement("b");
      b.textContent = it[0] + "：";
      d.appendChild(b);
      d.appendChild(document.createTextNode(it[1]));
      head.appendChild(d);
    });
    var atts = msg.attachments || [];
    if (atts.length) {
      var wrap = document.createElement("div");
      wrap.className = "r-att";
      atts.forEach(function (a) {
        var btn = document.createElement("button");
        btn.className = "app-btn att-btn";
        btn.textContent = "附件：" + (a.name || "attachment") + "（" + OKDE.formatSize(a.size || 0) + "）";
        btn.title = "点击保存到 ~/Downloads";
        btn.addEventListener("click", function () { saveAttachment(a.index); });
        wrap.appendChild(btn);
      });
      head.appendChild(wrap);
    }
    head.style.display = "block";

    var body = $("reader-body");
    body.innerHTML = "";
    var html = msg.html || "";
    var text = msg.text || "";
    if (html) {
      var div = document.createElement("div");
      div.className = "mail-html";
      div.innerHTML = html;
      body.appendChild(div);
    } else if (text) {
      var pre = document.createElement("pre");
      pre.className = "mail-text";
      pre.textContent = text;
      body.appendChild(pre);
    } else {
      body.innerHTML = '<div class="app-empty">（无正文内容）</div>';
    }
    var activeAcct = accountById(state.accountId);
    $("reader-status").textContent = msg.cached ? "本地缓存" : (protocolOf(activeAcct) === "pop3" ? "POP3" : "IMAP");
    $("btn-reply").disabled = false;
    $("btn-flag").disabled = false;
    $("btn-delete").disabled = false;
    $("btn-flag").textContent = state.currentSeen ? "标记未读" : "标记已读";
  }

  function saveAttachment(index) {
    if (!state.message) return;
    toast("正在保存附件…");
    OKDE.call("mail.attachment.save", {
      accountId: state.accountId, folder: state.folder, uid: state.message.uid, index: index
    }).then(function (res) {
      toast("附件已保存到 " + (res && res.path ? res.path : "~/Downloads"));
    }).catch(function (err) {
      toast("保存附件失败：" + errText(err), true);
    });
  }

  function toggleFlag() {
    if (!state.message || !state.message.uid) return;
    var add = !state.currentSeen;
    $("btn-flag").disabled = true;
    OKDE.call("mail.message.setFlags", {
      accountId: state.accountId, folder: state.folder, uid: state.message.uid,
      flag: "\\Seen", add: add
    }).then(function () {
      state.currentSeen = add;
      var lm = findMessage(state.message.uid);
      if (lm) lm.seen = add;
      renderMessages();
      updateFlagButton();
      $("btn-flag").disabled = false;
      toast(add ? "已标记为已读" : "已标记为未读");
    }).catch(function (err) {
      $("btn-flag").disabled = false;
      toast("操作失败：" + errText(err), true);
    });
  }

  function deleteCurrentMessage() {
    if (!state.message || !state.message.uid) return;
    var btn = $("btn-delete");
    if (!state.deleteMsgArmed) {
      state.deleteMsgArmed = true;
      btn.textContent = "确认删除？";
      state.deleteMsgTimer = setTimeout(function () {
        state.deleteMsgArmed = false;
        if (btn) btn.textContent = "删除";
      }, 3500);
      return;
    }
    if (state.deleteMsgTimer) { clearTimeout(state.deleteMsgTimer); state.deleteMsgTimer = 0; }
    state.deleteMsgArmed = false;
    btn.disabled = true;
    var uid = state.message.uid;
    OKDE.call("mail.message.delete", {
      accountId: state.accountId, folder: state.folder, uid: uid
    }).then(function () {
      var arr = [];
      state.messages.forEach(function (m) { if (Number(m.uid) !== Number(uid)) arr.push(m); });
      state.messages = arr;
      state.message = null;
      clearReader();
      renderMessages();
      toast("邮件已删除");
      setStatus(state.messages.length ? "共 " + state.messages.length + " 封" : "没有邮件");
    }).catch(function (err) {
      btn.disabled = false;
      btn.textContent = "删除";
      toast("删除失败：" + errText(err), true);
    });
  }

  /* ------------------------------------------------------------ */
  /* compose                                                       */
  /* ------------------------------------------------------------ */

  function extractEmail(s) {
    if (!s) return "";
    var m = /<([^>]+)>/.exec(s);
    if (m) return m[1].trim();
    return s.trim();
  }

  function renderComposeAtts() {
    var box = $("compose-atts");
    if (!box) return;
    box.innerHTML = "";
    if (!state.composeAtts.length) {
      box.innerHTML = '<div class="app-hint" style="font-size:11px;">无附件</div>';
      return;
    }
    state.composeAtts.forEach(function (p, i) {
      var row = document.createElement("div");
      row.className = "att-item";
      var nm = document.createElement("span");
      nm.className = "name";
      nm.textContent = p;
      nm.title = p;
      var rm = document.createElement("button");
      rm.className = "app-btn";
      rm.textContent = "移除";
      rm.addEventListener("click", function () {
        state.composeAtts.splice(i, 1);
        renderComposeAtts();
      });
      row.appendChild(nm); row.appendChild(rm);
      box.appendChild(row);
    });
  }

  function openCompose(prefill) {
    var p = prefill || {};
    state.composeAtts = (p.attachments || []).slice();
    var h = "";
    h += '<div class="mail-form-row"><label>收件人</label><input id="cmp-to" class="app-input" placeholder="a@example.com, b@example.com"></div>';
    h += '<div class="mail-form-row"><label>抄送</label><input id="cmp-cc" class="app-input" placeholder="可选"></div>';
    h += '<div class="mail-form-row"><label>密送</label><input id="cmp-bcc" class="app-input" placeholder="可选"></div>';
    h += '<div class="mail-form-row"><label>主题</label><input id="cmp-subject" class="app-input"></div>';
    h += '<div class="app-row" style="align-items:stretch;"><textarea id="cmp-body" class="app-textarea mail-textarea" placeholder="邮件正文"></textarea></div>';
    h += '<div class="app-divider"></div>';
    h += '<div class="mail-form-row"><label>附件</label><input id="cmp-att-path" class="app-input" placeholder="输入本地文件绝对路径，例如 /home/user/文档/report.pdf"><button class="app-btn" id="btn-cmp-add-att">添加</button></div>';
    h += '<div class="att-list" id="compose-atts"></div>';
    h += '<div class="app-hint" id="cmp-status" style="margin-top:6px;"></div>';
    var foot = '<button class="app-btn primary" id="btn-cmp-send">发送</button>' +
      '<button class="app-btn" id="btn-cmp-cancel">取消</button>' +
      '<span class="spacer"></span>' +
      '<span class="app-hint" id="cmp-from"></span>';
    openModal("写邮件", h, foot, "compose");
    $("cmp-to").value = p.to || "";
    $("cmp-cc").value = p.cc || "";
    $("cmp-bcc").value = p.bcc || "";
    $("cmp-subject").value = p.subject || "";
    $("cmp-body").value = p.body || "";
    var acct = accountById(state.accountId);
    $("cmp-from").textContent = acct ? "发件账号：" + acct.email : "";
    renderComposeAtts();

    $("btn-cmp-add-att").addEventListener("click", function () {
      var input = $("cmp-att-path");
      var path = input.value.trim();
      if (!path) return;
      state.composeAtts.push(path);
      input.value = "";
      renderComposeAtts();
    });
    $("btn-cmp-cancel").addEventListener("click", closeModal);
    $("btn-cmp-send").addEventListener("click", sendCompose);
    setTimeout(function () { if ($("cmp-to")) $("cmp-to").focus(); }, 40);
  }

  function sendCompose() {
    if (!state.accountId) { toast("请先选择发件账号", true); return; }
    var to = $("cmp-to").value.trim();
    if (!to) { toast("请填写收件人", true); return; }
    var btn = $("btn-cmp-send");
    btn.disabled = true;
    $("cmp-status").textContent = "正在发送，请稍候…";
    OKDE.call("mail.send", {
      accountId: state.accountId,
      to: to,
      cc: $("cmp-cc").value.trim(),
      bcc: $("cmp-bcc").value.trim(),
      subject: $("cmp-subject").value,
      body: $("cmp-body").value,
      attachments: state.composeAtts.slice()
    }).then(function () {
      toast("邮件已发送");
      closeModal();
    }).catch(function (err) {
      btn.disabled = false;
      $("cmp-status").textContent = "发送失败：" + errText(err);
      toast("发送失败：" + errText(err), true);
    });
  }

  /* ------------------------------------------------------------ */
  /* startup                                                       */
  /* ------------------------------------------------------------ */

  function parseMailto(arg) {
    if (!arg || arg.slice(0, 7).toLowerCase() !== "mailto:") return null;
    var rest = arg.slice(7);
    var qi = rest.indexOf("?");
    var addr = qi >= 0 ? rest.slice(0, qi) : rest;
    var query = qi >= 0 ? rest.slice(qi + 1) : "";
    function dec(s) {
      try { return decodeURIComponent(String(s || "").replace(/\+/g, " ")); }
      catch (e) { return String(s || ""); }
    }
    var out = { to: dec(addr), cc: "", bcc: "", subject: "", body: "" };
    if (query) {
      query.split("&").forEach(function (kv) {
        if (!kv) return;
        var eq = kv.indexOf("=");
        var k = dec(eq >= 0 ? kv.slice(0, eq) : kv).toLowerCase();
        var v = dec(eq >= 0 ? kv.slice(eq + 1) : "");
        if (k === "subject") out.subject = v;
        else if (k === "body") out.body = v;
        else if (k === "cc") out.cc = v;
        else if (k === "bcc") out.bcc = v;
        else if (k === "to") out.to = out.to ? out.to + ", " + v : v;
      });
    }
    return out;
  }

  function bindEvents() {
    $("close-win").addEventListener("click", function () {
      OKDE.call("shell.requestClose", {}).catch(function () {});
    });
    $("modal-close").addEventListener("click", closeModal);
    $("overlay").addEventListener("click", function (ev) {
      if (ev.target === $("overlay")) closeModal();
    });
    document.addEventListener("keydown", function (ev) {
      if (ev.keyCode === 27 && modalKind) closeModal();
    });

    $("acct-select").addEventListener("change", function () {
      chooseAccount(this.value);
    });
    $("btn-accounts").addEventListener("click", function () {
      openAccountModal(state.accountId);
    });
    $("btn-compose").addEventListener("click", function () {
      if (!state.accountId) { toast("请先配置邮箱账户", true); openAccountModal(null); return; }
      openCompose({});
    });
    $("btn-refresh").addEventListener("click", function () {
      if (!state.accountId) { refreshAccounts(); return; }
      loadFolders();
    });
    $("btn-reply").addEventListener("click", function () {
      if (!state.message) return;
      var lm = findMessage(state.message.uid);
      if (!lm) return;
      var subj = lm.subject || "";
      if (!/^\s*re:/i.test(subj)) subj = "Re: " + subj;
      var quoted = state.message.text || "";
      openCompose({
        to: extractEmail(lm.from),
        subject: subj,
        body: quoted ? "\n\n----- 原始邮件 -----\n" + quoted : ""
      });
    });
    $("btn-flag").addEventListener("click", toggleFlag);
    $("btn-delete").addEventListener("click", deleteCurrentMessage);
    $("reader-body").addEventListener("click", function (ev) {
      var t = ev.target;
      while (t && t !== $("reader-body")) {
        if (t.tagName && t.tagName.toLowerCase() === "a") {
          ev.preventDefault();
          toast("出于安全考虑，邮件中的链接未直接打开");
          return;
        }
        t = t.parentNode;
      }
    });
  }

  function start() {
    bindEvents();
    OKDE.call("app.info", {}).then(function (info) {
      var args = (info && info.args) || [];
      for (var i = 0; i < args.length; i++) {
        var c = parseMailto(args[i]);
        if (c) { state.pendingCompose = c; break; }
      }
      if (state.pendingCompose && state.accountId && !modalKind) {
        var pc = state.pendingCompose;
        state.pendingCompose = null;
        openCompose(pc);
      }
    }).catch(function () {});
    refreshAccounts();
  }

  start();
})();