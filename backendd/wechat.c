/*
 * ok-de-wechat backend module: minimal Web WeChat client protocol support.
 * Uses the installed curl binary for HTTPS and a private 0600 cookie jar.
 * No account tokens are returned to the UI; only high-level state and messages.
 */

struct wx_buf {
    char *data;
    size_t len;
    size_t cap;
};

struct wx_state {
    pthread_mutex_t mu;
    int session_id;
    int logged_in;
    int have_sync_key;
    char login_state[24];
    char *last_error;
    char *uuid;
    char *base_url;
    char *push_url;
    char *skey;
    char *wxsid;
    char *wxuin;
    char *pass_ticket;
    char *self_user;
    char *self_nick;
    json_object *sync_key;
    json_object *contacts;
    json_object *chats;
    char cookie_path[PATH_MAX];
    char session_path[PATH_MAX];
    char session_dir[PATH_MAX];
    char qr_path[PATH_MAX];
};

static struct wx_state g_wx = {
    .mu = PTHREAD_MUTEX_INITIALIZER,
    .session_id = 0,
    .logged_in = 0,
    .have_sync_key = 0,
    .login_state = "idle",
};

static void wx_set_string(char **dst, const char *src)
{
    if (!dst) return;
    if (*dst) { g_free(*dst); *dst = NULL; }
    if (src) *dst = g_strdup(src);
}

static char *wx_trim_copy(const char *s)
{
    if (!s) return g_strdup("");
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) n--;
    return g_strndup(s, n);
}

static long long wx_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static char *wx_url_encode(const char *s)
{
    if (!s) return g_strdup("");
    size_t n = strlen(s);
    char *out = g_malloc(n * 3 + 1);
    char *p = out;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            *p++ = (char)c;
        } else {
            snprintf(p, 4, "%%%02X", c);
            p += 3;
        }
    }
    *p = '\0';
    return out;
}

static char *wx_base64_encode(const unsigned char *in, size_t len)
{
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t out_len = ((len + 2) / 3) * 4;
    char *out = g_malloc(out_len + 1);
    char *p = out;
    size_t i = 0;
    while (i + 2 < len) {
        unsigned int v = ((unsigned int)in[i] << 16) | ((unsigned int)in[i + 1] << 8) | in[i + 2];
        *p++ = tbl[(v >> 18) & 63];
        *p++ = tbl[(v >> 12) & 63];
        *p++ = tbl[(v >> 6) & 63];
        *p++ = tbl[v & 63];
        i += 3;
    }
    if (i < len) {
        unsigned int v = (unsigned int)in[i] << 16;
        int rem = (int)(len - i);
        if (rem == 2) v |= (unsigned int)in[i + 1] << 8;
        *p++ = tbl[(v >> 18) & 63];
        *p++ = tbl[(v >> 12) & 63];
        *p++ = (rem == 2) ? tbl[(v >> 6) & 63] : '=';
        *p++ = '=';
    }
    *p = '\0';
    return out;
}

static void wx_buf_init(struct wx_buf *b)
{
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static void wx_buf_append(struct wx_buf *b, const char *p, size_t n)
{
    if (!b || !p || n == 0) return;
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 4096;
        while (cap < b->len + n + 1) cap *= 2;
        char *nd = realloc(b->data, cap);
        if (!nd) return;
        b->data = nd;
        b->cap = cap;
    }
    memcpy(b->data + b->len, p, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void wx_buf_free(struct wx_buf *b)
{
    if (!b) return;
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static const char *wx_login_base(void)
{
    const char *e = getenv("OKDE_WECHAT_LOGIN_BASE");
    if (e && *e) return e;
    return "https://login.wx.qq.com";
}

static const char *wx_redirect_uri(void)
{
    const char *e = getenv("OKDE_WECHAT_REDIRECT_URI");
    if (e && *e) return e;
    static char buf[512];
    const char *lb = getenv("OKDE_WECHAT_LOGIN_BASE");
    if (lb && *lb) {
        snprintf(buf, sizeof(buf), "%s/cgi-bin/mmwebwx-bin/webwxnewloginpage", lb);
        return buf;
    }
    return "https://wx.qq.com/cgi-bin/mmwebwx-bin/webwxnewloginpage";
}

static void wx_cookie_ensure(void)
{
    if (!g_wx.cookie_path[0]) return;
    int fd = open(g_wx.cookie_path, O_CREAT | O_RDWR, 0600);
    if (fd >= 0) close(fd);
    chmod(g_wx.cookie_path, 0600);
}

static void wx_cookie_reset(void)
{
    unlink(g_wx.cookie_path);
    int fd = open(g_wx.cookie_path, O_CREAT | O_RDWR | O_TRUNC, 0600);
    if (fd >= 0) close(fd);
    chmod(g_wx.cookie_path, 0600);
}

static int wx_curl(const char *url, const char *post_body, int max_time,
                   struct wx_buf *out, int *curl_rc)
{
    if (curl_rc) *curl_rc = -1;
    if (out) { out->data = NULL; out->len = 0; out->cap = 0; }
    // Not thread safe: callers serialize network operations with wx_net_lock.
    char *curl = burn_find_program("curl");
    if (!curl) return -1;
    int pipefd[2];
    if (pipe(pipefd) != 0) { g_free(curl); return -1; }
    char mt[32], ct[32];
    snprintf(mt, sizeof(mt), "%d", max_time > 0 ? max_time : 35);
    snprintf(ct, sizeof(ct), "%d", 10);
    char *argv[32];
    int n = 0;
    argv[n++] = curl;
    argv[n++] = "-sS";
    argv[n++] = "-L";
    argv[n++] = "--max-time";
    argv[n++] = mt;
    argv[n++] = "--connect-timeout";
    argv[n++] = ct;
    argv[n++] = "-A";
    argv[n++] = "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 Chrome/90.0 Safari/537.36";
    argv[n++] = "-H";
    argv[n++] = "Referer: https://wx.qq.com/";
    argv[n++] = "--compressed";
    argv[n++] = "-b";
    argv[n++] = g_wx.cookie_path;
    argv[n++] = "-c";
    argv[n++] = g_wx.cookie_path;
    if (post_body) {
        argv[n++] = "-X";
        argv[n++] = "POST";
        argv[n++] = "-H";
        argv[n++] = "Content-Type: application/json;charset=UTF-8";
        argv[n++] = "--data-binary";
        argv[n++] = (char *)post_body;
    }
    argv[n++] = (char *)url;
    argv[n] = NULL;

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]); close(pipefd[1]);
        g_free(curl);
        return -1;
    }
    if (pid == 0) {
        setpgid(0, 0);
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        if (pipefd[1] > 2) close(pipefd[1]);
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) {
            dup2(dn, STDIN_FILENO);
            dup2(dn, STDERR_FILENO);
            if (dn > 2) close(dn);
        }
        for (int cfd = 3; cfd < 1024; cfd++) close(cfd);
        signal(SIGPIPE, SIG_DFL);
        execv(curl, argv);
        _exit(127);
    }
    close(pipefd[1]);
    struct wx_buf b;
    wx_buf_init(&b);
    char tmp[8192];
    for (;;) {
        ssize_t r = read(pipefd[0], tmp, sizeof(tmp));
        if (r > 0) {
            if (b.len < 16 * 1024 * 1024) wx_buf_append(&b, tmp, (size_t)r);
            continue;
        }
        if (r < 0 && errno == EINTR) continue;
        break;
    }
    close(pipefd[0]);
    int st = 0;
    pid_t w;
    do { w = waitpid(pid, &st, 0); } while (w < 0 && errno == EINTR);
    int rc = 1;
    if (w == pid && WIFEXITED(st)) rc = WEXITSTATUS(st);
    else if (w == pid && WIFSIGNALED(st)) rc = 128 + WTERMSIG(st);
    chmod(g_wx.cookie_path, 0600);
    g_free(curl);
    if (curl_rc) *curl_rc = rc;
    if (!out) { wx_buf_free(&b); return 0; }
    if (!b.data) wx_buf_append(&b, "", 0);
    if (!b.data) { b.data = g_strdup(""); }
    out->data = b.data; out->len = b.len; out->cap = b.cap;
    return 0;
}

/* Serialize curl calls because the cookie jar is shared. */
static pthread_mutex_t g_wx_net_mu = PTHREAD_MUTEX_INITIALIZER;

static int wx_net_get(const char *url, int max_time, struct wx_buf *out, int *curl_rc)
{
    pthread_mutex_lock(&g_wx_net_mu);
    int r = wx_curl(url, NULL, max_time, out, curl_rc);
    pthread_mutex_unlock(&g_wx_net_mu);
    return r;
}

static int wx_net_post(const char *url, const char *body, int max_time, struct wx_buf *out, int *curl_rc)
{
    pthread_mutex_lock(&g_wx_net_mu);
    int r = wx_curl(url, body, max_time, out, curl_rc);
    pthread_mutex_unlock(&g_wx_net_mu);
    return r;
}

static char *wx_js_string(const char *text, const char *key)
{
    if (!text || !key) return NULL;
    const char *p = strstr(text, key);
    if (!p) return NULL;
    p += strlen(key);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p == '=' || *p == ':') p++;
    else return NULL;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '"' || *p == '\'') {
        char q = *p++;
        const char *e = strchr(p, q);
        if (!e) return NULL;
        return g_strndup(p, (size_t)(e - p));
    }
    const char *e = p;
    while (*e && *e != ';' && *e != ',' && *e != '\r' && *e != '\n' && *e != '}') e++;
    while (e > p && (e[-1] == ' ' || e[-1] == '\t')) e--;
    return g_strndup(p, (size_t)(e - p));
}

static char *wx_xml_tag(const char *xml, const char *tag)
{
    if (!xml || !tag) return NULL;
    char open[64], close[64];
    snprintf(open, sizeof(open), "<%s>", tag);
    snprintf(close, sizeof(close), "</%s>", tag);
    const char *p = strstr(xml, open);
    if (!p) return NULL;
    p += strlen(open);
    const char *e = strstr(p, close);
    if (!e) return NULL;
    return g_strndup(p, (size_t)(e - p));
}

static int wx_json_ret(json_object *obj)
{
    if (!obj) return -1;
    json_object *br = NULL;
    if (!json_object_object_get_ex(obj, "BaseResponse", &br) || !br) return 0;
    json_object *ret = NULL;
    if (json_object_object_get_ex(br, "Ret", &ret) && ret) return json_object_get_int(ret);
    return 0;
}

static json_object *wx_obj_get(json_object *obj, const char *key)
{
    json_object *v = NULL;
    if (!obj || !json_object_object_get_ex(obj, key, &v)) return NULL;
    return v;
}

static const char *wx_obj_str(json_object *obj, const char *key)
{
    json_object *v = wx_obj_get(obj, key);
    if (!v || !json_object_is_type(v, json_type_string)) return "";
    const char *s = json_object_get_string(v);
    return s ? s : "";
}

static int wx_obj_int(json_object *obj, const char *key, int fallback)
{
    json_object *v = wx_obj_get(obj, key);
    if (!v) return fallback;
    return json_object_get_int(v);
}


static void wx_clear_locked(void);

static int wx_write_private_file(const char *path, const char *data, size_t len)
{
    if (!path || !*path || !data) return -1;
    char tmp[PATH_MAX];
    int n = snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    if (n <= 0 || (size_t)n >= sizeof(tmp)) return -1;
    int fd = open(tmp, O_CREAT | O_WRONLY | O_TRUNC, 0600);
    if (fd < 0) return -1;
    fchmod(fd, 0600);
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, data + off, len - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            unlink(tmp);
            return -1;
        }
        off += (size_t)w;
    }
    fsync(fd);
    close(fd);
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    chmod(path, 0600);
    return 0;
}

static char *wx_read_private_file(const char *path, size_t *out_len)
{
    if (out_len) *out_len = 0;
    if (!path || !*path) return NULL;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > 4 * 1024 * 1024) {
        close(fd);
        return NULL;
    }
    if (st.st_uid != getuid()) { close(fd); return NULL; }
    if ((st.st_mode & 077) != 0) chmod(path, 0600);
    size_t cap = (size_t)st.st_size;
    char *buf = g_malloc(cap + 1);
    size_t off = 0;
    while (off < cap) {
        ssize_t r = read(fd, buf + off, cap - off);
        if (r < 0) {
            if (errno == EINTR) continue;
            g_free(buf);
            close(fd);
            return NULL;
        }
        if (r == 0) break;
        off += (size_t)r;
    }
    close(fd);
    buf[off] = '\0';
    if (out_len) *out_len = off;
    return buf;
}

static void wx_persist_clear(void)
{
    if (g_wx.session_path[0]) unlink(g_wx.session_path);
}

static void wx_save_session_locked(void)
{
    if (!g_wx.logged_in || !g_wx.base_url || !g_wx.skey || !g_wx.wxsid ||
        !g_wx.wxuin || !g_wx.pass_ticket || !g_wx.self_user || !g_wx.session_path[0])
        return;
    json_object *o = json_object_new_object();
    json_object_object_add(o, "version", json_object_new_int(1));
    json_object_object_add(o, "base_url", json_object_new_string(g_wx.base_url));
    json_object_object_add(o, "push_url", json_object_new_string(g_wx.push_url ? g_wx.push_url : g_wx.base_url));
    json_object_object_add(o, "skey", json_object_new_string(g_wx.skey));
    json_object_object_add(o, "wxsid", json_object_new_string(g_wx.wxsid));
    json_object_object_add(o, "wxuin", json_object_new_string(g_wx.wxuin));
    json_object_object_add(o, "pass_ticket", json_object_new_string(g_wx.pass_ticket));
    json_object_object_add(o, "self_user", json_object_new_string(g_wx.self_user));
    json_object_object_add(o, "self_nick", json_object_new_string(g_wx.self_nick ? g_wx.self_nick : ""));
    if (g_wx.sync_key) json_object_object_add(o, "sync_key", json_object_get(g_wx.sync_key));
    if (g_wx.contacts) json_object_object_add(o, "contacts", json_object_get(g_wx.contacts));
    else json_object_object_add(o, "contacts", json_object_new_array());
    if (g_wx.chats) json_object_object_add(o, "chats", json_object_get(g_wx.chats));
    else json_object_object_add(o, "chats", json_object_new_array());
    const char *text = json_object_to_json_string_ext(o, JSON_C_TO_STRING_PLAIN);
    wx_write_private_file(g_wx.session_path, text, strlen(text));
    json_object_put(o);
}

static int wx_persist_load(void)
{
    if (!g_wx.session_path[0]) return -1;
    struct stat cst;
    if (stat(g_wx.cookie_path, &cst) != 0 || !S_ISREG(cst.st_mode) || cst.st_size <= 0) {
        unlink(g_wx.session_path);
        return -1;
    }
    size_t len = 0;
    char *text = wx_read_private_file(g_wx.session_path, &len);
    if (!text) return -1;
    json_object *o = json_tokener_parse(text);
    g_free(text);
    if (!o || !json_object_is_type(o, json_type_object)) {
        if (o) json_object_put(o);
        unlink(g_wx.session_path);
        return -1;
    }
    const char *base = wx_obj_str(o, "base_url");
    const char *push = wx_obj_str(o, "push_url");
    const char *skey = wx_obj_str(o, "skey");
    const char *wxsid = wx_obj_str(o, "wxsid");
    const char *wxuin = wx_obj_str(o, "wxuin");
    const char *pt = wx_obj_str(o, "pass_ticket");
    const char *self = wx_obj_str(o, "self_user");
    const char *nick = wx_obj_str(o, "self_nick");
    if (!*base || !*skey || !*wxsid || !*wxuin || !*pt || !*self) {
        json_object_put(o);
        unlink(g_wx.session_path);
        return -1;
    }
    json_object *sk = wx_obj_get(o, "sync_key");
    json_object *contacts = wx_obj_get(o, "contacts");
    json_object *chats = wx_obj_get(o, "chats");
    if (contacts && !json_object_is_type(contacts, json_type_array)) contacts = NULL;
    if (chats && !json_object_is_type(chats, json_type_array)) chats = NULL;
    pthread_mutex_lock(&g_wx.mu);
    wx_clear_locked();
    wx_set_string(&g_wx.base_url, base);
    wx_set_string(&g_wx.push_url, *push ? push : base);
    wx_set_string(&g_wx.skey, skey);
    wx_set_string(&g_wx.wxsid, wxsid);
    wx_set_string(&g_wx.wxuin, wxuin);
    wx_set_string(&g_wx.pass_ticket, pt);
    wx_set_string(&g_wx.self_user, self);
    wx_set_string(&g_wx.self_nick, nick);
    g_wx.sync_key = sk ? json_object_get(sk) : NULL;
    g_wx.have_sync_key = g_wx.sync_key ? 1 : 0;
    g_wx.contacts = contacts ? json_object_get(contacts) : json_object_new_array();
    g_wx.chats = chats ? json_object_get(chats) : json_object_new_array();
    g_wx.logged_in = 1;
    g_strlcpy(g_wx.login_state, "confirmed", sizeof(g_wx.login_state));
    pthread_mutex_unlock(&g_wx.mu);
    json_object_put(o);
    return 0;
}

static int wx_contact_exists(json_object *arr, const char *username)
{
    if (!arr || !username || !*username) return 0;
    size_t n = json_object_array_length(arr);
    for (size_t i = 0; i < n; i++) {
        json_object *o = json_object_array_get_idx(arr, i);
        if (!o) continue;
        const char *u = wx_obj_str(o, "UserName");
        if (u && strcmp(u, username) == 0) return 1;
    }
    return 0;
}

static json_object *wx_find_contact(json_object *arr, const char *username)
{
    if (!arr || !username) return NULL;
    size_t n = json_object_array_length(arr);
    for (size_t i = 0; i < n; i++) {
        json_object *o = json_object_array_get_idx(arr, i);
        if (o && strcmp(wx_obj_str(o, "UserName"), username) == 0) return o;
    }
    return NULL;
}

static json_object *wx_contact_summary(json_object *src)
{
    json_object *o = json_object_new_object();
    const char *user = wx_obj_str(src, "UserName");
    const char *nick = wx_obj_str(src, "NickName");
    const char *remark = wx_obj_str(src, "RemarkName");
    if (!*nick) nick = *remark ? remark : user;
    json_object_object_add(o, "UserName", json_object_new_string(user));
    json_object_object_add(o, "NickName", json_object_new_string(nick));
    json_object_object_add(o, "RemarkName", json_object_new_string(remark));
    json_object_object_add(o, "HeadImgUrl", json_object_new_string(wx_obj_str(src, "HeadImgUrl")));
    json_object_object_add(o, "VerifyFlag", json_object_new_int(wx_obj_int(src, "VerifyFlag", 0)));
    json_object_object_add(o, "MemberCount", json_object_new_int(wx_obj_int(src, "MemberCount", 0)));
    json_object_object_add(o, "EncryChatRoomId", json_object_new_string(wx_obj_str(src, "EncryChatRoomId")));
    return o;
}

static void wx_clear_locked(void)
{
    wx_set_string(&g_wx.last_error, NULL);
    wx_set_string(&g_wx.uuid, NULL);
    wx_set_string(&g_wx.base_url, NULL);
    wx_set_string(&g_wx.push_url, NULL);
    wx_set_string(&g_wx.skey, NULL);
    wx_set_string(&g_wx.wxsid, NULL);
    wx_set_string(&g_wx.wxuin, NULL);
    wx_set_string(&g_wx.pass_ticket, NULL);
    wx_set_string(&g_wx.self_user, NULL);
    wx_set_string(&g_wx.self_nick, NULL);
    if (g_wx.sync_key) { json_object_put(g_wx.sync_key); g_wx.sync_key = NULL; }
    if (g_wx.contacts) { json_object_put(g_wx.contacts); g_wx.contacts = NULL; }
    if (g_wx.chats) { json_object_put(g_wx.chats); g_wx.chats = NULL; }
    g_wx.have_sync_key = 0;
    g_wx.logged_in = 0;
}

static void wx_fail_session(int sid, const char *state, const char *message)
{
    pthread_mutex_lock(&g_wx.mu);
    if (sid == g_wx.session_id) {
        wx_clear_locked();
        g_strlcpy(g_wx.login_state, state ? state : "failed", sizeof(g_wx.login_state));
        wx_set_string(&g_wx.last_error, message);
    }
    pthread_mutex_unlock(&g_wx.mu);
}

static json_object *wx_status_json(void)
{
    pthread_mutex_lock(&g_wx.mu);
    json_object *res = json_object_new_object();
    json_object_object_add(res, "loggedIn", json_object_new_boolean(g_wx.logged_in));
    json_object_object_add(res, "loginState", json_object_new_string(g_wx.login_state));
    json_object_object_add(res, "error", json_object_new_string(g_wx.last_error ? g_wx.last_error : ""));
    if (g_wx.logged_in) {
        json_object *user = json_object_new_object();
        json_object_object_add(user, "UserName", json_object_new_string(g_wx.self_user ? g_wx.self_user : ""));
        json_object_object_add(user, "NickName", json_object_new_string(g_wx.self_nick ? g_wx.self_nick : ""));
        json_object_object_add(res, "user", user);
    }
    pthread_mutex_unlock(&g_wx.mu);
    return res;
}

static json_object *wechat_status(void)
{
    return wx_status_json();
}

static json_object *wechat_qr(char **err_code, char **err_msg)
{
    pthread_mutex_lock(&g_wx.mu);
    g_wx.session_id++;
    int sid = g_wx.session_id;
    wx_clear_locked();
    g_strlcpy(g_wx.login_state, "loading", sizeof(g_wx.login_state));
    pthread_mutex_unlock(&g_wx.mu);
    wx_persist_clear();
    wx_cookie_reset();
    unlink(g_wx.qr_path);

    const char *lb = wx_login_base();
    char *redir = wx_url_encode(wx_redirect_uri());
    char *url = g_strdup_printf("%s/jslogin?appid=wx782c26e4c19acffb&redirect_uri=%s&fun=new&lang=zh_CN&_=%lld",
                                lb, redir, wx_ms());
    g_free(redir);
    struct wx_buf b;
    int rc = 0;
    if (wx_net_get(url, 25, &b, &rc) != 0 || rc != 0) {
        g_free(url);
        wx_fail_session(sid, "failed", rc == 28 ? "获取二维码超时，请重试" : "无法连接微信登录服务器");
        set_error(err_code, err_msg, "NETWORK", "无法连接微信登录服务器");
        return NULL;
    }
    g_free(url);
    char *uuid = wx_js_string(b.data, "window.QRLogin.uuid");
    wx_buf_free(&b);
    if (!uuid || !*uuid) {
        wx_fail_session(sid, "failed", "登录服务器未返回二维码");
        g_free(uuid);
        set_error(err_code, err_msg, "QR_FAILED", "登录服务器未返回二维码");
        return NULL;
    }

    char *qenc = wx_url_encode(uuid);
    char *qurl = g_strdup_printf("%s/qrcode/%s?t=webwx", lb, qenc);
    g_free(qenc);
    struct wx_buf img;
    int irc = 0;
    wx_net_get(qurl, 25, &img, &irc);
    g_free(qurl);
    json_object *res = json_object_new_object();
    json_object_object_add(res, "uuid", json_object_new_string(uuid));
    json_object_object_add(res, "state", json_object_new_string("waiting"));
    if (irc == 0 && img.data && img.len > 0) {
        int fd = open(g_wx.qr_path, O_CREAT | O_WRONLY | O_TRUNC, 0600);
        if (fd >= 0) {
            ssize_t wr = write(fd, img.data, img.len);
            (void)wr;
            close(fd);
        }
        const char *mime = "image/jpeg";
        if (img.len >= 4 && (unsigned char)img.data[0] == 0x89 && img.data[1] == 'P' && img.data[2] == 'N' && img.data[3] == 'G')
            mime = "image/png";
        else if (img.len >= 3 && img.data[0] == 'G' && img.data[1] == 'I' && img.data[2] == 'F')
            mime = "image/gif";
        char *b64 = wx_base64_encode((const unsigned char *)img.data, img.len);
        char *data_url = g_strdup_printf("data:%s;base64,%s", mime, b64);
        json_object_object_add(res, "image", json_object_new_string(data_url));
        g_free(b64);
        g_free(data_url);
    } else {
        json_object_object_add(res, "image", json_object_new_string(""));
        json_object_object_add(res, "imageHint", json_object_new_string("二维码图片获取失败，可点击重试"));
    }
    wx_buf_free(&img);

    pthread_mutex_lock(&g_wx.mu);
    if (sid == g_wx.session_id) {
        wx_set_string(&g_wx.uuid, uuid);
        g_strlcpy(g_wx.login_state, "waiting", sizeof(g_wx.login_state));
    }
    pthread_mutex_unlock(&g_wx.mu);
    g_free(uuid);
    return res;
}

static int wx_auth_init_login(const char *redirect_uri, int sid, char **err_code, char **err_msg);

static json_object *wechat_check(char **err_code, char **err_msg)
{
    pthread_mutex_lock(&g_wx.mu);
    int sid = g_wx.session_id;
    char *uuid = g_wx.uuid ? g_strdup(g_wx.uuid) : NULL;
    int logged = g_wx.logged_in;
    pthread_mutex_unlock(&g_wx.mu);
    if (logged) {
        json_object *r = json_object_new_object();
        json_object_object_add(r, "state", json_object_new_string("confirmed"));
        return r;
    }
    if (!uuid || !*uuid) {
        set_error(err_code, err_msg, "NO_QR", "请先获取登录二维码");
        return NULL;
    }
    char *uenc = wx_url_encode(uuid);
    char *url = g_strdup_printf("%s/cgi-bin/mmwebwx-bin/login?loginicon=true&uuid=%s&tip=0&r=%lld&_=%lld",
                                wx_login_base(), uenc, -wx_ms(), wx_ms());
    g_free(uenc);
    g_free(uuid);
    struct wx_buf b;
    int rc = 0;
    int nrc = wx_net_get(url, 35, &b, &rc);
    g_free(url);
    if (nrc != 0 || rc != 0) {
        wx_buf_free(&b);
        if (rc == 28) {
            json_object *r = json_object_new_object();
            json_object_object_add(r, "state", json_object_new_string("waiting"));
            return r;
        }
        set_error(err_code, err_msg, "NETWORK", "检查扫码状态失败，请检查网络");
        return NULL;
    }
    char *code_s = wx_js_string(b.data, "window.code");
    int code = code_s ? atoi(code_s) : 0;
    g_free(code_s);
    if (code == 408) {
        wx_buf_free(&b);
        json_object *r = json_object_new_object();
        json_object_object_add(r, "state", json_object_new_string("waiting"));
        return r;
    }
    if (code == 400) {
        wx_buf_free(&b);
        pthread_mutex_lock(&g_wx.mu);
        if (sid == g_wx.session_id) g_strlcpy(g_wx.login_state, "expired", sizeof(g_wx.login_state));
        pthread_mutex_unlock(&g_wx.mu);
        json_object *r = json_object_new_object();
        json_object_object_add(r, "state", json_object_new_string("expired"));
        json_object_object_add(r, "message", json_object_new_string("二维码已过期，请刷新"));
        return r;
    }
    if (code == 201) {
        wx_buf_free(&b);
        pthread_mutex_lock(&g_wx.mu);
        if (sid == g_wx.session_id) g_strlcpy(g_wx.login_state, "scanned", sizeof(g_wx.login_state));
        pthread_mutex_unlock(&g_wx.mu);
        json_object *r = json_object_new_object();
        json_object_object_add(r, "state", json_object_new_string("scanned"));
        json_object_object_add(r, "message", json_object_new_string("已扫描，请在手机上确认登录"));
        return r;
    }
    if (code == 200) {
        char *redir = wx_js_string(b.data, "window.redirect_uri");
        wx_buf_free(&b);
        if (!redir || !*redir) {
            g_free(redir);
            set_error(err_code, err_msg, "LOGIN_FAILED", "登录服务器未返回跳转地址");
            return NULL;
        }
        if (wx_auth_init_login(redir, sid, err_code, err_msg) != 0) {
            g_free(redir);
            return NULL;
        }
        g_free(redir);
        json_object *r = json_object_new_object();
        json_object_object_add(r, "state", json_object_new_string("confirmed"));
        return r;
    }
    wx_buf_free(&b);
    json_object *r = json_object_new_object();
    json_object_object_add(r, "state", json_object_new_string("waiting"));
    return r;
}

static char *wx_base_from_url(const char *url)
{
    if (!url) return NULL;
    const char *scheme = strstr(url, "://");
    if (!scheme) return NULL;
    const char *host = scheme + 3;
    const char *slash = strchr(host, '/');
    if (!slash) return g_strdup_printf("%s/", url);
    return g_strndup(url, (size_t)(slash - url + 1));
}

static char *wx_push_from_base(const char *base)
{
    if (!base) return NULL;
    const char *scheme = strstr(base, "://");
    if (!scheme) return g_strdup(base);
    const char *host = scheme + 3;
    const char *slash = strchr(host, '/');
    if (!slash) return g_strdup(base);
    size_t hlen = (size_t)(slash - host);
    if (hlen > 7 && hlen < 48 && strncmp(host, "wx", 2) == 0 && strstr(host, ".qq.com")) {
        return g_strdup_printf("%.*s://webpush.%.*s/", (int)(scheme - base), base, (int)hlen, host);
    }
    return g_strdup(base);
}

static int wx_auth_init_login(const char *redirect_uri_in, int sid, char **err_code, char **err_msg)
{
    char *redirect_uri = g_strdup(redirect_uri_in);
    if (strchr(redirect_uri, '?')) {
        char *tmp = g_strdup_printf("%s&fun=new&version=v2", redirect_uri);
        g_free(redirect_uri);
        redirect_uri = tmp;
    } else {
        char *tmp = g_strdup_printf("%s?fun=new&version=v2", redirect_uri);
        g_free(redirect_uri);
        redirect_uri = tmp;
    }
    struct wx_buf b;
    int rc = 0;
    if (wx_net_get(redirect_uri, 30, &b, &rc) != 0 || rc != 0) {
        g_free(redirect_uri);
        wx_fail_session(sid, "failed", "登录验证请求失败");
        set_error(err_code, err_msg, "LOGIN_FAILED", "登录验证请求失败");
        return -1;
    }
    char *base_url = wx_base_from_url(redirect_uri);
    char *push_url = wx_push_from_base(base_url);
    g_free(redirect_uri);
    char *skey = wx_xml_tag(b.data, "skey");
    char *wxsid = wx_xml_tag(b.data, "wxsid");
    char *wxuin = wx_xml_tag(b.data, "wxuin");
    char *pass_ticket = wx_xml_tag(b.data, "pass_ticket");
    wx_buf_free(&b);
    if (!base_url || !push_url || !skey || !*skey || !wxsid || !wxuin || !pass_ticket) {
        g_free(base_url); g_free(push_url); g_free(skey); g_free(wxsid); g_free(wxuin); g_free(pass_ticket);
        wx_fail_session(sid, "failed", "该账号无法登录网页版微信（可能被限制使用网页版）");
        set_error(err_code, err_msg, "LOGIN_BLOCKED", "该账号无法登录网页版微信（可能被限制使用网页版）");
        return -1;
    }

    json_object *base_req = json_object_new_object();
    json_object_object_add(base_req, "Uin", json_object_new_string(wxuin));
    json_object_object_add(base_req, "Sid", json_object_new_string(wxsid));
    json_object_object_add(base_req, "Skey", json_object_new_string(skey));
    json_object *body_obj = json_object_new_object();
    json_object_object_add(body_obj, "BaseRequest", base_req);
    const char *req_text = json_object_to_json_string_ext(body_obj, JSON_C_TO_STRING_PLAIN);

    char *pt_enc = wx_url_encode(pass_ticket);
    char *url = g_strdup_printf("%scgi-bin/mmwebwx-bin/webwxinit?r=%lld&pass_ticket=%s",
                                base_url, -wx_ms(), pt_enc);
    struct wx_buf initb;
    int irc = 0;
    wx_net_post(url, req_text, 30, &initb, &irc);
    g_free(url);
    json_object_put(body_obj);
    if (irc != 0 || !initb.data || initb.len == 0) {
        wx_buf_free(&initb);
        g_free(pt_enc); g_free(base_url); g_free(push_url); g_free(skey); g_free(wxsid); g_free(wxuin); g_free(pass_ticket);
        wx_fail_session(sid, "failed", "微信初始化失败");
        set_error(err_code, err_msg, "INIT_FAILED", "微信初始化失败");
        return -1;
    }
    json_object *init = json_tokener_parse(initb.data);
    wx_buf_free(&initb);
    if (!init || !json_object_is_type(init, json_type_object) || wx_json_ret(init) != 0) {
        if (init) json_object_put(init);
        g_free(pt_enc); g_free(base_url); g_free(push_url); g_free(skey); g_free(wxsid); g_free(wxuin); g_free(pass_ticket);
        wx_fail_session(sid, "failed", "网页版微信初始化被拒绝，账号可能无法登录网页版");
        set_error(err_code, err_msg, "INIT_FAILED", "网页版微信初始化被拒绝，账号可能无法登录网页版");
        return -1;
    }
    json_object *user = wx_obj_get(init, "User");
    const char *self_user = wx_obj_str(user, "UserName");
    const char *self_nick = wx_obj_str(user, "NickName");
    if (!self_user || !*self_user) {
        json_object_put(init);
        g_free(pt_enc); g_free(base_url); g_free(push_url); g_free(skey); g_free(wxsid); g_free(wxuin); g_free(pass_ticket);
        wx_fail_session(sid, "failed", "微信初始化失败");
        set_error(err_code, err_msg, "INIT_FAILED", "微信初始化失败");
        return -1;
    }
    json_object *sync_key = wx_obj_get(init, "SyncKey");
    if (!sync_key) sync_key = wx_obj_get(init, "SyncCheckKey");

    /* notify mobile that web is online (best effort) */
    {
        json_object *br2 = json_object_new_object();
        json_object_object_add(br2, "Uin", json_object_new_string(wxuin));
        json_object_object_add(br2, "Sid", json_object_new_string(wxsid));
        json_object_object_add(br2, "Skey", json_object_new_string(skey));
        json_object *nb = json_object_new_object();
        json_object_object_add(nb, "BaseRequest", br2);
        json_object_object_add(nb, "ClientMsgId", json_object_new_int64(wx_ms()));
        json_object_object_add(nb, "Code", json_object_new_int(3));
        json_object_object_add(nb, "FromUserName", json_object_new_string(self_user));
        json_object_object_add(nb, "ToUserName", json_object_new_string(self_user));
        char *nurl = g_strdup_printf("%scgi-bin/mmwebwx-bin/webwxstatusnotify?lang=zh_CN&pass_ticket=%s", base_url, pt_enc);
        struct wx_buf tmpb;
        int trc = 0;
        wx_net_post(nurl, json_object_to_json_string_ext(nb, JSON_C_TO_STRING_PLAIN), 20, &tmpb, &trc);
        wx_buf_free(&tmpb);
        g_free(nurl);
        json_object_put(nb);
    }

    json_object *contacts = json_object_new_array();
    json_object *init_contacts = wx_obj_get(init, "ContactList");
    if (init_contacts && json_object_is_type(init_contacts, json_type_array)) {
        size_t n = json_object_array_length(init_contacts);
        for (size_t i = 0; i < n; i++) {
            json_object *o = json_object_array_get_idx(init_contacts, i);
            if (!o) continue;
            const char *u = wx_obj_str(o, "UserName");
            if (u && *u && !wx_contact_exists(contacts, u))
                json_object_array_add(contacts, wx_contact_summary(o));
        }
    }
    {
        char *skey_enc_g = wx_url_encode(skey);
        char *curlurl = g_strdup_printf("%scgi-bin/mmwebwx-bin/webwxgetcontact?pass_ticket=%s&r=%lld&seq=0&skey=%s",
                                        base_url, pt_enc, wx_ms(), skey_enc_g);
        g_free(skey_enc_g);
        struct wx_buf cb;
        int crc = 0;
        wx_net_get(curlurl, 30, &cb, &crc);
        g_free(curlurl);
        if (crc == 0 && cb.data && cb.len > 0) {
            json_object *co = json_tokener_parse(cb.data);
            if (co && json_object_is_type(co, json_type_object)) {
                json_object *members = wx_obj_get(co, "MemberList");
                if (members && json_object_is_type(members, json_type_array)) {
                    size_t n = json_object_array_length(members);
                    for (size_t i = 0; i < n; i++) {
                        json_object *o = json_object_array_get_idx(members, i);
                        if (!o) continue;
                        const char *u = wx_obj_str(o, "UserName");
                        if (u && *u && !wx_contact_exists(contacts, u))
                            json_object_array_add(contacts, wx_contact_summary(o));
                    }
                }
            }
            if (co) json_object_put(co);
        }
        wx_buf_free(&cb);
    }

    json_object *chats = json_object_new_array();
    {
        const char *chat_set = wx_obj_str(init, "ChatSet");
        if (*chat_set) {
            char *copy = g_strdup(chat_set);
            char *save = NULL;
            for (char *tok = strtok_r(copy, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
                char *u = wx_trim_copy(tok);
                if (*u && strcmp(u, self_user) != 0) {
                    json_object *found = wx_find_contact(contacts, u);
                    if (found) {
                        json_object_array_add(chats, json_object_get(found));
                    } else {
                        int is_room = (u[0] == '@' && strchr(u + 1, '@') != NULL) || strstr(u, "@chatroom") != NULL;
                        json_object *ph = json_object_new_object();
                        json_object_object_add(ph, "UserName", json_object_new_string(u));
                        json_object_object_add(ph, "NickName", json_object_new_string(is_room ? "群聊" : u));
                        json_object_object_add(ph, "RemarkName", json_object_new_string(""));
                        json_object_object_add(ph, "HeadImgUrl", json_object_new_string(""));
                        json_object_object_add(ph, "VerifyFlag", json_object_new_int(0));
                        json_object_object_add(ph, "MemberCount", json_object_new_int(0));
                        json_object_object_add(ph, "EncryChatRoomId", json_object_new_string(""));
                        json_object_array_add(chats, ph);
                    }
                }
                g_free(u);
            }
            g_free(copy);
        }
        if (json_object_array_length(chats) == 0) {
            size_t n = json_object_array_length(contacts);
            for (size_t i = 0; i < n && i < 12; i++) {
                json_object *o = json_object_array_get_idx(contacts, i);
                if (o && strcmp(wx_obj_str(o, "UserName"), self_user) != 0)
                    json_object_array_add(chats, json_object_get(o));
            }
        }
    }

    pthread_mutex_lock(&g_wx.mu);
    if (sid == g_wx.session_id) {
        wx_clear_locked();
        wx_set_string(&g_wx.uuid, NULL);
        wx_set_string(&g_wx.base_url, base_url);
        wx_set_string(&g_wx.push_url, push_url);
        wx_set_string(&g_wx.skey, skey);
        wx_set_string(&g_wx.wxsid, wxsid);
        wx_set_string(&g_wx.wxuin, wxuin);
        wx_set_string(&g_wx.pass_ticket, pass_ticket);
        wx_set_string(&g_wx.self_user, self_user);
        wx_set_string(&g_wx.self_nick, self_nick);
        g_wx.sync_key = sync_key ? json_object_get(sync_key) : NULL;
        g_wx.have_sync_key = g_wx.sync_key ? 1 : 0;
        g_wx.contacts = contacts;
        g_wx.chats = chats;
        g_wx.logged_in = 1;
        g_strlcpy(g_wx.login_state, "confirmed", sizeof(g_wx.login_state));
        wx_set_string(&g_wx.last_error, NULL);
        wx_save_session_locked();
    } else {
        json_object_put(contacts);
        json_object_put(chats);
    }
    pthread_mutex_unlock(&g_wx.mu);

    json_object_put(init);
    g_free(pt_enc); g_free(base_url); g_free(push_url);
    g_free(skey); g_free(wxsid); g_free(wxuin); g_free(pass_ticket);
    return 0;
}

static json_object *wechat_bootstrap(char **err_code, char **err_msg)
{
    pthread_mutex_lock(&g_wx.mu);
    if (!g_wx.logged_in) {
        pthread_mutex_unlock(&g_wx.mu);
        set_error(err_code, err_msg, "NOT_LOGGED_IN", "尚未登录网页版微信");
        return NULL;
    }
    json_object *res = json_object_new_object();
    json_object *user = json_object_new_object();
    json_object_object_add(user, "UserName", json_object_new_string(g_wx.self_user ? g_wx.self_user : ""));
    json_object_object_add(user, "NickName", json_object_new_string(g_wx.self_nick ? g_wx.self_nick : ""));
    json_object_object_add(res, "user", user);
    json_object_object_add(res, "contacts", g_wx.contacts ? json_object_get(g_wx.contacts) : json_object_new_array());
    json_object_object_add(res, "chats", g_wx.chats ? json_object_get(g_wx.chats) : json_object_new_array());
    pthread_mutex_unlock(&g_wx.mu);
    return res;
}

static json_object *wechat_sync(char **err_code, char **err_msg)
{
    pthread_mutex_lock(&g_wx.mu);
    if (!g_wx.logged_in) {
        pthread_mutex_unlock(&g_wx.mu);
        set_error(err_code, err_msg, "NOT_LOGGED_IN", "尚未登录网页版微信");
        return NULL;
    }
    int sid = g_wx.session_id;
    char *base = g_wx.base_url ? g_strdup(g_wx.base_url) : NULL;
    char *push = g_wx.push_url ? g_strdup(g_wx.push_url) : NULL;
    char *skey = g_wx.skey ? g_strdup(g_wx.skey) : NULL;
    char *sid_s = g_wx.wxsid ? g_strdup(g_wx.wxsid) : NULL;
    char *uin = g_wx.wxuin ? g_strdup(g_wx.wxuin) : NULL;
    char *pt = g_wx.pass_ticket ? g_strdup(g_wx.pass_ticket) : NULL;
    json_object *sk = g_wx.sync_key ? json_object_get(g_wx.sync_key) : NULL;
    pthread_mutex_unlock(&g_wx.mu);
    if (!base || !push || !skey || !sid_s || !uin || !pt || !sk) {
        g_free(base); g_free(push); g_free(skey); g_free(sid_s); g_free(uin); g_free(pt);
        if (sk) json_object_put(sk);
        set_error(err_code, err_msg, "NOT_LOGGED_IN", "尚未登录网页版微信");
        return NULL;
    }
    /* build synckey=k1_v1|k2_v2 */
    struct wx_buf syncbuf;
    wx_buf_init(&syncbuf);
    wx_buf_append(&syncbuf, "", 0);
    json_object *list = wx_obj_get(sk, "List");
    if (list && json_object_is_type(list, json_type_array)) {
        size_t n = json_object_array_length(list);
        for (size_t i = 0; i < n; i++) {
            json_object *e = json_object_array_get_idx(list, i);
            if (!e) continue;
            int k = wx_obj_int(e, "Key", 0);
            int v = wx_obj_int(e, "Val", 0);
            char item[64];
            snprintf(item, sizeof(item), "%s%d_%d", i ? "|" : "", k, v);
            wx_buf_append(&syncbuf, item, strlen(item));
        }
    }
    char *senc = wx_url_encode(syncbuf.data ? syncbuf.data : "");
    char *skey_enc = wx_url_encode(skey);
    char *sid_enc = wx_url_encode(sid_s);
    char *uin_enc = wx_url_encode(uin);
    char *url = g_strdup_printf("%scgi-bin/mmwebwx-bin/synccheck?r=%lld&sid=%s&uin=%s&skey=%s&synckey=%s",
                                push, wx_ms(), sid_enc, uin_enc, skey_enc, senc);
    g_free(senc); g_free(skey_enc); g_free(sid_enc); g_free(uin_enc);
    wx_buf_free(&syncbuf);

    struct wx_buf b;
    int rc = 0;
    int nrc = wx_net_get(url, 1, &b, &rc);
    g_free(url);
    if (nrc != 0 || (rc != 0 && rc != 28)) {
        wx_buf_free(&b);
        g_free(base); g_free(push); g_free(skey); g_free(sid_s); g_free(uin); g_free(pt); json_object_put(sk);
        set_error(err_code, err_msg, "NETWORK", "同步消息失败，请检查网络");
        return NULL;
    }
    if (rc == 28 || !b.data || !b.len) {
        wx_buf_free(&b);
        g_free(base); g_free(push); g_free(skey); g_free(sid_s); g_free(uin); g_free(pt); json_object_put(sk);
        json_object *r = json_object_new_object();
        json_object_object_add(r, "selector", json_object_new_int(0));
        json_object_object_add(r, "timeout", json_object_new_boolean(TRUE));
        return r;
    }
    char *ret_s = wx_js_string(b.data, "retcode");
    char *sel_s = wx_js_string(b.data, "selector");
    int retcode = ret_s ? atoi(ret_s) : -1;
    int selector = sel_s ? atoi(sel_s) : 0;
    g_free(ret_s); g_free(sel_s);
    wx_buf_free(&b);
    if (retcode != 0) {
        pthread_mutex_lock(&g_wx.mu);
        int cleared = 0;
        if (sid == g_wx.session_id) {
            wx_clear_locked();
            g_strlcpy(g_wx.login_state, "expired", sizeof(g_wx.login_state));
            wx_set_string(&g_wx.last_error, "登录已失效，请重新扫码");
            cleared = 1;
        }
        pthread_mutex_unlock(&g_wx.mu);
        if (cleared) { wx_persist_clear(); wx_cookie_reset(); }
        g_free(base); g_free(push); g_free(skey); g_free(sid_s); g_free(uin); g_free(pt); json_object_put(sk);
        json_object *r = json_object_new_object();
        json_object_object_add(r, "selector", json_object_new_int(0));
        json_object_object_add(r, "expired", json_object_new_boolean(TRUE));
        return r;
    }
    if (selector == 0) {
        g_free(base); g_free(push); g_free(skey); g_free(sid_s); g_free(uin); g_free(pt); json_object_put(sk);
        json_object *r = json_object_new_object();
        json_object_object_add(r, "selector", json_object_new_int(0));
        return r;
    }

    json_object *breq = json_object_new_object();
    json_object_object_add(breq, "Uin", json_object_new_string(uin));
    json_object_object_add(breq, "Sid", json_object_new_string(sid_s));
    json_object_object_add(breq, "Skey", json_object_new_string(skey));
    json_object *wb = json_object_new_object();
    json_object_object_add(wb, "BaseRequest", breq);
    json_object_object_add(wb, "SyncKey", json_object_get(sk));
    json_object_object_add(wb, "rr", json_object_new_int64(-(long long)wx_ms()));
    char *pt_enc = wx_url_encode(pt);
    char *skey_enc2 = wx_url_encode(skey);
    char *sid_enc2 = wx_url_encode(sid_s);
    char *wurl = g_strdup_printf("%scgi-bin/mmwebwx-bin/webwxsync?sid=%s&skey=%s&lang=zh_CN&pass_ticket=%s",
                                 base, sid_enc2, skey_enc2, pt_enc);
    g_free(pt_enc); g_free(skey_enc2); g_free(sid_enc2);
    struct wx_buf wb_buf;
    int wrc = 0;
    wx_net_post(wurl, json_object_to_json_string_ext(wb, JSON_C_TO_STRING_PLAIN), 30, &wb_buf, &wrc);
    g_free(wurl);
    json_object_put(wb);
    if (wrc != 0 || !wb_buf.data || wb_buf.len == 0) {
        wx_buf_free(&wb_buf);
        g_free(base); g_free(push); g_free(skey); g_free(sid_s); g_free(uin); g_free(pt); json_object_put(sk);
        set_error(err_code, err_msg, "NETWORK", "获取消息失败，请检查网络");
        return NULL;
    }
    json_object *resp = json_tokener_parse(wb_buf.data);
    wx_buf_free(&wb_buf);
    if (!resp || !json_object_is_type(resp, json_type_object)) {
        if (resp) json_object_put(resp);
        g_free(base); g_free(push); g_free(skey); g_free(sid_s); g_free(uin); g_free(pt); json_object_put(sk);
        set_error(err_code, err_msg, "SYNC_FAILED", "消息同步返回异常");
        return NULL;
    }
    int ret = wx_json_ret(resp);
    if (ret != 0) {
        json_object_put(resp);
        pthread_mutex_lock(&g_wx.mu);
        int cleared = 0;
        if (sid == g_wx.session_id) {
            wx_clear_locked();
            g_strlcpy(g_wx.login_state, "expired", sizeof(g_wx.login_state));
            wx_set_string(&g_wx.last_error, "登录已失效，请重新扫码");
            cleared = 1;
        }
        pthread_mutex_unlock(&g_wx.mu);
        if (cleared) { wx_persist_clear(); wx_cookie_reset(); }
        g_free(base); g_free(push); g_free(skey); g_free(sid_s); g_free(uin); g_free(pt); json_object_put(sk);
        json_object *r = json_object_new_object();
        json_object_object_add(r, "selector", json_object_new_int(0));
        json_object_object_add(r, "expired", json_object_new_boolean(TRUE));
        return r;
    }
    json_object *newsk = wx_obj_get(resp, "SyncCheckKey");
    if (!newsk) newsk = wx_obj_get(resp, "SyncKey");
    pthread_mutex_lock(&g_wx.mu);
    if (sid == g_wx.session_id && newsk) {
        if (g_wx.sync_key) json_object_put(g_wx.sync_key);
        g_wx.sync_key = json_object_get(newsk);
        g_wx.have_sync_key = 1;
        wx_save_session_locked();
    }
    pthread_mutex_unlock(&g_wx.mu);
    json_object *res = json_object_new_object();
    json_object_object_add(res, "selector", json_object_new_int(selector));
    json_object *msgs = wx_obj_get(resp, "AddMsgList");
    json_object_object_add(res, "messages", msgs ? json_object_get(msgs) : json_object_new_array());
    json_object *modc = wx_obj_get(resp, "ModContactList");
    json_object_object_add(res, "modContacts", modc ? json_object_get(modc) : json_object_new_array());
    json_object *delc = wx_obj_get(resp, "DelContactList");
    json_object_object_add(res, "delContacts", delc ? json_object_get(delc) : json_object_new_array());
    json_object_put(resp);
    g_free(base); g_free(push); g_free(skey); g_free(sid_s); g_free(uin); g_free(pt); json_object_put(sk);
    return res;
}

static json_object *wechat_send(json_object *params, char **err_code, char **err_msg)
{
    const char *target = param_str(params, "userName");
    const char *text = param_str(params, "text");
    if (!target || !*target || !text || !*text) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "联系人和消息内容不能为空");
        return NULL;
    }
    if (strlen(target) > 256 || strlen(text) > 4000) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "消息内容过长（最多 4000 字节）");
        return NULL;
    }
    pthread_mutex_lock(&g_wx.mu);
    if (!g_wx.logged_in) {
        pthread_mutex_unlock(&g_wx.mu);
        set_error(err_code, err_msg, "NOT_LOGGED_IN", "尚未登录网页版微信");
        return NULL;
    }
    int sid = g_wx.session_id;
    char *base = g_wx.base_url ? g_strdup(g_wx.base_url) : NULL;
    char *skey = g_wx.skey ? g_strdup(g_wx.skey) : NULL;
    char *wxsid = g_wx.wxsid ? g_strdup(g_wx.wxsid) : NULL;
    char *uin = g_wx.wxuin ? g_strdup(g_wx.wxuin) : NULL;
    char *pt = g_wx.pass_ticket ? g_strdup(g_wx.pass_ticket) : NULL;
    char *self = g_wx.self_user ? g_strdup(g_wx.self_user) : NULL;
    pthread_mutex_unlock(&g_wx.mu);
    if (!base || !skey || !wxsid || !uin || !pt || !self) {
        g_free(base); g_free(skey); g_free(wxsid); g_free(uin); g_free(pt); g_free(self);
        set_error(err_code, err_msg, "NOT_LOGGED_IN", "尚未登录网页版微信");
        return NULL;
    }
    long long local_id = wx_ms();
    json_object *br = json_object_new_object();
    json_object_object_add(br, "Uin", json_object_new_string(uin));
    json_object_object_add(br, "Sid", json_object_new_string(wxsid));
    json_object_object_add(br, "Skey", json_object_new_string(skey));
    json_object *msg = json_object_new_object();
    json_object_object_add(msg, "Type", json_object_new_int(1));
    json_object_object_add(msg, "Content", json_object_new_string(text));
    json_object_object_add(msg, "FromUserName", json_object_new_string(self));
    json_object_object_add(msg, "ToUserName", json_object_new_string(target));
    json_object_object_add(msg, "LocalID", json_object_new_int64(local_id));
    json_object_object_add(msg, "ClientMsgId", json_object_new_int64(local_id));
    json_object *body = json_object_new_object();
    json_object_object_add(body, "BaseRequest", br);
    json_object_object_add(body, "Msg", msg);
    json_object_object_add(body, "Scene", json_object_new_int(0));
    char *pt_enc = wx_url_encode(pt);
    char *url = g_strdup_printf("%scgi-bin/mmwebwx-bin/webwxsendmsg?lang=zh_CN&pass_ticket=%s", base, pt_enc);
    g_free(pt_enc);
    struct wx_buf rb;
    int rc = 0;
    wx_net_post(url, json_object_to_json_string_ext(body, JSON_C_TO_STRING_PLAIN), 30, &rb, &rc);
    g_free(url);
    json_object_put(body);
    if (rc != 0 || !rb.data || rb.len == 0) {
        wx_buf_free(&rb);
        g_free(base); g_free(skey); g_free(wxsid); g_free(uin); g_free(pt); g_free(self);
        set_error(err_code, err_msg, "NETWORK", "发送消息失败，请检查网络");
        return NULL;
    }
    json_object *resp = json_tokener_parse(rb.data);
    wx_buf_free(&rb);
    int ret = wx_json_ret(resp);
    if (!resp || ret != 0) {
        if (resp) json_object_put(resp);
        g_free(base); g_free(skey); g_free(wxsid); g_free(uin); g_free(pt); g_free(self);
        set_error(err_code, err_msg, "SEND_FAILED", "微信服务器拒绝发送该消息");
        return NULL;
    }
    const char *msgid = wx_obj_str(resp, "MsgID");
    json_object *res = json_object_new_object();
    json_object_object_add(res, "msgId", json_object_new_string(msgid));
    json_object_object_add(res, "localId", json_object_new_int64(local_id));
    json_object_object_add(res, "timestamp", json_object_new_int64((long long)time(NULL)));
    json_object_object_add(res, "userName", json_object_new_string(target));
    json_object_object_add(res, "content", json_object_new_string(text));
    (void)sid;
    json_object_put(resp);
    g_free(base); g_free(skey); g_free(wxsid); g_free(uin); g_free(pt); g_free(self);
    return res;
}

static void wx_reset_session(const char *state, const char *error)
{
    pthread_mutex_lock(&g_wx.mu);
    g_wx.session_id++;
    wx_clear_locked();
    g_strlcpy(g_wx.login_state, state ? state : "idle", sizeof(g_wx.login_state));
    wx_set_string(&g_wx.last_error, error);
    pthread_mutex_unlock(&g_wx.mu);
    wx_persist_clear();
    wx_cookie_reset();
    unlink(g_wx.qr_path);
}

static json_object *wechat_logout(void)
{
    pthread_mutex_lock(&g_wx.mu);
    char *base = g_wx.base_url ? g_strdup(g_wx.base_url) : NULL;
    char *skey = g_wx.skey ? g_strdup(g_wx.skey) : NULL;
    char *sid = g_wx.wxsid ? g_strdup(g_wx.wxsid) : NULL;
    char *uin = g_wx.wxuin ? g_strdup(g_wx.wxuin) : NULL;
    int logged = g_wx.logged_in;
    pthread_mutex_unlock(&g_wx.mu);
    if (logged && base && skey) {
        char *se = wx_url_encode(skey);
        char *url = g_strdup_printf("%scgi-bin/mmwebwx-bin/webwxlogout?skey=%s&redirect=0&type=1", base, se);
        g_free(se);
        json_object *body = json_object_new_object();
        json_object_object_add(body, "sid", json_object_new_string(sid ? sid : ""));
        json_object_object_add(body, "uin", json_object_new_string(uin ? uin : ""));
        struct wx_buf tmp;
        int rc = 0;
        wx_net_post(url, json_object_to_json_string_ext(body, JSON_C_TO_STRING_PLAIN), 3, &tmp, &rc);
        wx_buf_free(&tmp);
        json_object_put(body);
        g_free(url);
    }
    g_free(base); g_free(skey); g_free(sid); g_free(uin);
    wx_reset_session("idle", "");
    json_object *r = json_object_new_object();
    json_object_object_add(r, "ok", json_object_new_boolean(TRUE));
    return r;
}

static json_object *wechat_call(const char *method, json_object *params, char **err_code, char **err_msg)
{
    if (strcmp(method, "wechat.status") == 0) return wechat_status();
    if (strcmp(method, "wechat.qr") == 0) return wechat_qr(err_code, err_msg);
    if (strcmp(method, "wechat.check") == 0) return wechat_check(err_code, err_msg);
    if (strcmp(method, "wechat.bootstrap") == 0) return wechat_bootstrap(err_code, err_msg);
    if (strcmp(method, "wechat.sync") == 0) return wechat_sync(err_code, err_msg);
    if (strcmp(method, "wechat.send") == 0) return wechat_send(params, err_code, err_msg);
    if (strcmp(method, "wechat.logout") == 0) return wechat_logout();
    set_error(err_code, err_msg, "UNKNOWN_METHOD", "unknown wechat method");
    return NULL;
}

static void wechat_init_paths(void)
{
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    int n = -1;
    if (xdg && *xdg) {
        n = snprintf(g_wx.session_dir, sizeof(g_wx.session_dir), "%s/ok-de/wechat", xdg);
    } else if (home && *home) {
        n = snprintf(g_wx.session_dir, sizeof(g_wx.session_dir), "%s/.config/ok-de/wechat", home);
    }
    if (n <= 0 || (size_t)n >= sizeof(g_wx.session_dir)) {
        snprintf(g_wx.session_dir, sizeof(g_wx.session_dir), "/tmp/ok-de-wechat-%lu", (unsigned long)getuid());
    }
    g_mkdir_with_parents(g_wx.session_dir, 0700);
    chmod(g_wx.session_dir, 0700);
    snprintf(g_wx.cookie_path, sizeof(g_wx.cookie_path), "%s/cookies.txt", g_wx.session_dir);
    snprintf(g_wx.session_path, sizeof(g_wx.session_path), "%s/session.json", g_wx.session_dir);
    snprintf(g_wx.qr_path, sizeof(g_wx.qr_path), "/tmp/ok-de-wechat-%d-qr.png", (int)getpid());
    wx_cookie_ensure();
    if (wx_persist_load() != 0) {
        pthread_mutex_lock(&g_wx.mu);
        wx_clear_locked();
        g_strlcpy(g_wx.login_state, "idle", sizeof(g_wx.login_state));
        pthread_mutex_unlock(&g_wx.mu);
    }
}

static void wechat_shutdown(void)
{
    /* Keep the persisted web session for the next backendd start. */
    pthread_mutex_lock(&g_wx.mu);
    wx_clear_locked();
    g_strlcpy(g_wx.login_state, "idle", sizeof(g_wx.login_state));
    pthread_mutex_unlock(&g_wx.mu);
    unlink(g_wx.qr_path);
}
