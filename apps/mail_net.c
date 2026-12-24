/*
 * ok-de-mail native layer: IMAP4rev1 / POP3 / SMTP client with OpenSSL,
 * Maildir-style local cache (.eml + JSON index), MIME parsing and RPC.
 * Only this executable links OpenSSL; other ok-de apps stay dependency-free.
 */
#define _GNU_SOURCE
#include "mail_net.h"
#include "../common/okde_glib.h"
#include "../common/okde_json.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#ifdef HAVE_OPENSSL
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/x509v3.h>
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

/* ------------------------------------------------------------------ */
/* dynamic buffer                                                     */
/* ------------------------------------------------------------------ */

struct buf { char *p; size_t len, cap; };

static void buf_reserve(struct buf *b, size_t add)
{
    if (b->len + add + 1 <= b->cap) return;
    size_t ncap = b->cap ? b->cap : 256;
    while (ncap < b->len + add + 1) ncap *= 2;
    char *np = realloc(b->p, ncap);
    if (!np) return;
    b->p = np; b->cap = ncap;
}

static void buf_add(struct buf *b, const void *d, size_t n)
{
    if (!n) return;
    buf_reserve(b, n);
    if (!b->p || b->cap < b->len + n + 1) return;
    memcpy(b->p + b->len, d, n);
    b->len += n;
    b->p[b->len] = '\0';
}

static void buf_adds(struct buf *b, const char *s) { if (s) buf_add(b, s, strlen(s)); }
static void buf_addc(struct buf *b, char c) { buf_add(b, &c, 1); }

static void buf_addf(struct buf *b, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n > 0) {
        buf_reserve(b, (size_t)n);
        vsnprintf(b->p + b->len, b->cap - b->len, fmt, ap2);
        b->len += (size_t)n;
    }
    va_end(ap2);
}

static void buf_free(struct buf *b) { free(b->p); b->p = NULL; b->len = b->cap = 0; }

static char *buf_detach(struct buf *b)
{
    if (!b->p) { b->p = strdup(""); b->len = 0; }
    char *out = b->p;
    b->p = NULL; b->len = b->cap = 0;
    return out;
}

static const char *mem_find(const char *h, size_t hlen, const char *needle, size_t nlen)
{
    if (!nlen || hlen < nlen) return NULL;
    for (size_t i = 0; i + nlen <= hlen; i++) {
        if (memcmp(h + i, needle, nlen) == 0) return h + i;
    }
    return NULL;
}

static const char *mem_find_ci(const char *h, size_t hlen, const char *needle)
{
    size_t nlen = strlen(needle);
    if (!nlen || hlen < nlen) return NULL;
    for (size_t i = 0; i + nlen <= hlen; i++) {
        if (strncasecmp(h + i, needle, nlen) == 0) return h + i;
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* RPC envelope helpers                                               */
/* ------------------------------------------------------------------ */

static char *rpc_ok(json_object *result)
{
    json_object *o = json_object_new_object();
    json_object_object_add(o, "ok", json_object_new_boolean(TRUE));
    json_object_object_add(o, "result", result ? result : json_object_new_object());
    char *out = strdup(json_object_to_json_string_ext(o, JSON_C_TO_STRING_PLAIN));
    json_object_put(o);
    return out;
}

static char *rpc_err(const char *code, const char *msg)
{
    json_object *o = json_object_new_object();
    json_object_object_add(o, "ok", json_object_new_boolean(FALSE));
    json_object *e = json_object_new_object();
    json_object_object_add(e, "code", json_object_new_string(code ? code : "ERROR"));
    json_object_object_add(e, "message", json_object_new_string(msg ? msg : "error"));
    json_object_object_add(o, "error", e);
    char *out = strdup(json_object_to_json_string_ext(o, JSON_C_TO_STRING_PLAIN));
    json_object_put(o);
    return out;
}

static const char *jstr(json_object *o, const char *key, const char *fallback)
{
    json_object *v = NULL;
    if (!o || !json_object_object_get_ex(o, key, &v) || !v) return fallback;
    if (!json_object_is_type(v, json_type_string)) return fallback;
    return json_object_get_string(v);
}

static int jint(json_object *o, const char *key, int fallback)
{
    json_object *v = NULL;
    if (!o || !json_object_object_get_ex(o, key, &v) || !v) return fallback;
    return json_object_get_int(v);
}

static int jbool(json_object *o, const char *key, int fallback)
{
    json_object *v = NULL;
    if (!o || !json_object_object_get_ex(o, key, &v) || !v) return fallback;
    return json_object_get_boolean(v);
}

/* ------------------------------------------------------------------ */
/* Account storage                                                    */
/* ------------------------------------------------------------------ */

static char *mail_config_dir(void)
{
    return g_build_filename(g_get_user_config_dir(), "ok-de", "mail", NULL);
}

static char *accounts_file_path(void)
{
    return g_build_filename(g_get_user_config_dir(), "ok-de", "mail", "accounts.json", NULL);
}

static json_object *load_accounts_array(void)
{
    char *path = accounts_file_path();
    char *text = NULL;
    json_object *arr = json_object_new_array();
    if (g_file_get_contents(path, &text, NULL, NULL)) {
        json_object *root = json_tokener_parse(text);
        if (root) {
            if (json_object_is_type(root, json_type_array)) {
                json_object_put(arr);
                arr = root;
                root = NULL;
            } else if (json_object_is_type(root, json_type_object)) {
                json_object *a = NULL;
                if (json_object_object_get_ex(root, "accounts", &a) && a &&
                    json_object_is_type(a, json_type_array)) {
                    json_object_put(arr);
                    arr = json_object_get(a);
                }
            }
            if (root) json_object_put(root);
        }
        g_free(text);
    }
    g_free(path);
    return arr;
}

static int save_accounts_array(json_object *arr)
{
    char *dir = mail_config_dir();
    if (g_mkdir_with_parents(dir, 0700) != 0) { g_free(dir); return -1; }
    g_free(dir);
    char *path = accounts_file_path();
    json_object *root = json_object_new_object();
    json_object_object_add(root, "accounts", json_object_get(arr));
    const char *text = json_object_to_json_string_ext(root, JSON_C_TO_STRING_PRETTY | JSON_C_TO_STRING_SPACED);
    int ok = (g_file_set_contents(path, text, -1, NULL) != FALSE) ? 0 : -1;
    if (ok == 0) g_chmod(path, 0600);
    json_object_put(root);
    g_free(path);
    return ok;
}

static json_object *find_account(const char *id)
{
    if (!id || !*id) return NULL;
    json_object *arr = load_accounts_array();
    json_object *found = NULL;
    size_t n = json_object_array_length(arr);
    for (size_t i = 0; i < n; i++) {
        json_object *a = json_object_array_get_idx(arr, i);
        if (strcmp(jstr(a, "id", ""), id) == 0) {
            found = json_object_get(a);
            break;
        }
    }
    json_object_put(arr);
    return found;
}

/* ------------------------------------------------------------------ */
/* Network + TLS                                                      */
/* ------------------------------------------------------------------ */

struct netconn {
    int fd;
    void *ssl;
    void *ctx;
    int tls;
    unsigned char rbuf[8192];
    size_t rpos, rlen;
};

static void net_close(struct netconn *nc)
{
#ifdef HAVE_OPENSSL
    if (nc->ssl) { SSL_shutdown((SSL *)nc->ssl); SSL_free((SSL *)nc->ssl); }
    if (nc->ctx) SSL_CTX_free((SSL_CTX *)nc->ctx);
#endif
    nc->ssl = NULL; nc->ctx = NULL;
    if (nc->fd >= 0) close(nc->fd);
    nc->fd = -1;
    nc->rpos = nc->rlen = 0;
}

static int tcp_connect(const char *host, int port, char *err, size_t errlen)
{
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    char ps[16];
    snprintf(ps, sizeof(ps), "%d", port);
    int gai = getaddrinfo(host, ps, &hints, &res);
    if (gai != 0) {
        snprintf(err, errlen, "无法解析主机 %s: %s", host, gai_strerror(gai));
        return -1;
    }
    int fd = -1;
    int lasterr = 0;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
        if (fd < 0) { lasterr = errno; continue; }
        int flags = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int rc = connect(fd, ai->ai_addr, ai->ai_addrlen);
        if (rc != 0 && errno != EINPROGRESS) {
            lasterr = errno; close(fd); fd = -1; continue;
        }
        if (rc != 0) {
            struct pollfd pfd;
            pfd.fd = fd; pfd.events = POLLOUT;
            int pr = poll(&pfd, 1, 12000);
            if (pr <= 0) {
                lasterr = pr == 0 ? ETIMEDOUT : errno;
                close(fd); fd = -1; continue;
            }
            int soerr = 0; socklen_t sl = sizeof(soerr);
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl);
            if (soerr != 0) {
                lasterr = soerr; close(fd); fd = -1; continue;
            }
        }
        fcntl(fd, F_SETFL, flags);
        struct timeval tv;
        tv.tv_sec = 20; tv.tv_usec = 0;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        break;
    }
    freeaddrinfo(res);
    if (fd < 0) {
        snprintf(err, errlen, "连接 %s:%d 失败: %s", host, port, strerror(lasterr ? lasterr : ECONNREFUSED));
        return -1;
    }
    return fd;
}

static int tls_wrap(struct netconn *nc, const char *host, int verify, char *err, size_t errlen)
{
#ifdef HAVE_OPENSSL
    SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) {
        snprintf(err, errlen, "无法创建 TLS 上下文");
        return -1;
    }
    SSL_CTX_set_default_verify_paths(ctx);
    SSL_CTX_set_verify(ctx, verify ? SSL_VERIFY_PEER : SSL_VERIFY_NONE, NULL);
    SSL *ssl = SSL_new(ctx);
    if (!ssl) {
        SSL_CTX_free(ctx);
        snprintf(err, errlen, "无法创建 TLS 连接");
        return -1;
    }
    SSL_set_fd(ssl, nc->fd);
    SSL_set_tlsext_host_name(ssl, host);
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
    if (verify) SSL_set1_host(ssl, host);
#endif
    if (SSL_connect(ssl) != 1) {
        unsigned long e = ERR_get_error();
        char ebuf[160] = "TLS 握手失败";
        if (e) ERR_error_string_n(e, ebuf, sizeof(ebuf));
        snprintf(err, errlen, "%s（%s）", ebuf, host);
        SSL_free(ssl);
        SSL_CTX_free(ctx);
        return -1;
    }
    nc->ssl = ssl;
    nc->ctx = ctx;
    nc->tls = 1;
    return 0;
#else
    (void)nc; (void)host; (void)verify;
    snprintf(err, errlen, "此构建未链接 OpenSSL，无法使用 TLS");
    return -1;
#endif
}

static int net_connect(struct netconn *nc, const char *host, int port,
                       const char *security, int verify, char *err, size_t errlen)
{
    memset(nc, 0, sizeof(*nc));
    nc->fd = -1;
    int fd = tcp_connect(host, port, err, errlen);
    if (fd < 0) return -1;
    nc->fd = fd;
    if (security && strcmp(security, "tls") == 0) {
        if (tls_wrap(nc, host, verify, err, errlen) != 0) {
            close(fd); nc->fd = -1;
            return -1;
        }
    }
    return 0;
}

static ssize_t net_raw_read(struct netconn *nc, void *dst, size_t n)
{
#ifdef HAVE_OPENSSL
    if (nc->tls && nc->ssl) {
        for (;;) {
            int r = SSL_read((SSL *)nc->ssl, dst, (int)n);
            if (r > 0) return r;
            int se = SSL_get_error((SSL *)nc->ssl, r);
            if (se == SSL_ERROR_WANT_READ || se == SSL_ERROR_WANT_WRITE) continue;
            return r == 0 ? 0 : -1;
        }
    }
#endif
    for (;;) {
        ssize_t r = recv(nc->fd, dst, n, 0);
        if (r < 0 && errno == EINTR) continue;
        return r;
    }
}

static int net_fill(struct netconn *nc)
{
    if (nc->rpos < nc->rlen) return 0;
    ssize_t r = net_raw_read(nc, nc->rbuf, sizeof(nc->rbuf));
    if (r <= 0) return -1;
    nc->rpos = 0; nc->rlen = (size_t)r;
    return 0;
}

static int net_getc(struct netconn *nc)
{
    if (net_fill(nc) != 0) return -1;
    return (unsigned char)nc->rbuf[nc->rpos++];
}

static int net_readline(struct netconn *nc, struct buf *line)
{
    line->len = 0;
    if (line->p) line->p[0] = '\0';
    for (;;) {
        int c = net_getc(nc);
        if (c < 0) return -1;
        buf_addc(line, (char)c);
        if (c == '\n') return 0;
        if (line->len > 1024 * 1024) return -1;
    }
}

static int net_read_exact(struct netconn *nc, void *dst, size_t n)
{
    size_t got = 0;
    char *out = dst;
    while (got < n) {
        if (nc->rpos < nc->rlen) {
            size_t avail = nc->rlen - nc->rpos;
            size_t take = avail < n - got ? avail : n - got;
            memcpy(out + got, nc->rbuf + nc->rpos, take);
            nc->rpos += take; got += take;
            continue;
        }
        ssize_t r = net_raw_read(nc, out + got, n - got);
        if (r <= 0) return -1;
        got += (size_t)r;
    }
    return 0;
}

static int net_write_all(struct netconn *nc, const void *data, size_t n)
{
    const char *p = data;
    size_t sent = 0;
    while (sent < n) {
#ifdef HAVE_OPENSSL
        if (nc->tls && nc->ssl) {
            int r = SSL_write((SSL *)nc->ssl, p + sent, (int)(n - sent));
            if (r <= 0) {
                int se = SSL_get_error((SSL *)nc->ssl, r);
                if (se == SSL_ERROR_WANT_READ || se == SSL_ERROR_WANT_WRITE) continue;
                return -1;
            }
            sent += (size_t)r;
            continue;
        }
#endif
        ssize_t r = send(nc->fd, p + sent, n - sent, MSG_NOSIGNAL);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        sent += (size_t)r;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Header / RFC2047 / MIME helpers                                    */
/* ------------------------------------------------------------------ */


static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static char *qp_decode(const char *src, size_t len, size_t *out_len)
{
    struct buf out = {0};
    for (size_t i = 0; i < len; i++) {
        char c = src[i];
        if (c == '=' && i + 1 < len) {
            if (src[i + 1] == '\n') { i += 1; continue; }
            if (src[i + 1] == '\r' && i + 2 < len && src[i + 2] == '\n') { i += 2; continue; }
            if (i + 2 < len) {
                int h = hexval((unsigned char)src[i + 1]);
                int l = hexval((unsigned char)src[i + 2]);
                if (h >= 0 && l >= 0) {
                    buf_addc(&out, (char)((h << 4) | l));
                    i += 2;
                    continue;
                }
            }
        }
        buf_addc(&out, c);
    }
    if (out_len) *out_len = out.len;
    if (!out.p) return strdup("");
    return buf_detach(&out);
}

static char *rfc2047_decode(const char *input)
{
    if (!input) return strdup("");
    struct buf out = {0};
    const char *p = input;
    while (*p) {
        if (p[0] == '=' && p[1] == '?') {
            const char *q1 = strchr(p + 2, '?');
            const char *q2 = q1 ? strchr(q1 + 1, '?') : NULL;
            const char *end = q2 ? strstr(q2 + 1, "?=") : NULL;
            if (q1 && q2 && end && (end - q2 - 1) > 0) {
                char enc = (char)toupper((unsigned char)q2[-1]);
                const char *data = q2 + 1;
                size_t dlen = (size_t)(end - data);
                if (enc == 'B') {
                    char *tmp = g_strndup(data, dlen);
                    gsize olen = 0;
                    guchar *dec = g_base64_decode(tmp, &olen);
                    if (dec) { buf_add(&out, dec, olen); free(dec); }
                    g_free(tmp);
                } else if (enc == 'Q') {
                    struct buf tmp = {0};
                    for (size_t i = 0; i < dlen; i++) {
                        char c = data[i];
                        if (c == '_') c = ' ';
                        if (c == '=' && i + 2 < dlen) {
                            int h = hexval((unsigned char)data[i + 1]);
                            int l = hexval((unsigned char)data[i + 2]);
                            if (h >= 0 && l >= 0) {
                                buf_addc(&tmp, (char)((h << 4) | l));
                                i += 2;
                                continue;
                            }
                        }
                        buf_addc(&tmp, c);
                    }
                    buf_add(&out, tmp.p ? tmp.p : "", tmp.len);
                    buf_free(&tmp);
                } else {
                    buf_add(&out, p, (size_t)(end + 2 - p));
                }
                p = end + 2;
                while (*p == ' ' || *p == '\t') p++;
                continue;
            }
        }
        buf_addc(&out, *p++);
    }
    return out.p ? buf_detach(&out) : strdup("");
}

/* Parse one header (unfolded) from raw message; returns malloc'd value or NULL. */
static char *header_flush(struct buf *cur, const char *want)
{
    if (cur->len == 0) return NULL;
    char *line = buf_detach(cur);
    char *colon = strchr(line, ':');
    char *res = NULL;
    if (colon) {
        *colon = '\0';
        char *name = g_strstrip(line);
        if (strcasecmp(name, want) == 0) {
            char *val = g_strdup(colon + 1);
            char *st = g_strstrip(val);
            res = g_strdup(st);
            free(val);
        }
    }
    free(line);
    return res;
}

static char *header_get(const char *raw, size_t len, const char *want)
{
    size_t hend = len;
    const char *sep = mem_find(raw, len, "\r\n\r\n", 4);
    if (sep) hend = (size_t)(sep - raw);
    else {
        sep = mem_find(raw, len, "\n\n", 2);
        if (sep) hend = (size_t)(sep - raw);
    }
    struct buf cur = {0};
    size_t i = 0;
    while (i < hend) {
        size_t ls = i;
        while (i < hend && raw[i] != '\n') i++;
        size_t le = i;
        if (i < hend && raw[i] == '\n') i++;
        if (le > ls && raw[le - 1] == '\r') le--;
        if (le > ls && (raw[ls] == ' ' || raw[ls] == '\t') && cur.len > 0) {
            buf_addc(&cur, ' ');
            while (ls < le && (raw[ls] == ' ' || raw[ls] == '\t')) ls++;
            buf_add(&cur, raw + ls, le - ls);
            continue;
        }
        char *hit = header_flush(&cur, want);
        if (hit) { buf_free(&cur); return hit; }
        buf_add(&cur, raw + ls, le - ls);
    }
    char *hit = header_flush(&cur, want);
    buf_free(&cur);
    return hit;
}

/* Extract parameter like boundary=... or filename=... from a header value. */
static char *mime_param(const char *value, const char *name)
{
    if (!value) return NULL;
    const char *p = value;
    size_t nl = strlen(name);
    while ((p = strchr(p, ';')) != NULL) {
        p++;
        while (*p == ' ' || *p == '\t') p++;
        if (strncasecmp(p, name, nl) == 0 && p[nl] == '=') {
            p += nl + 1;
            if (*p == '"') {
                p++;
                struct buf out = {0};
                while (*p && *p != '"') {
                    if (*p == '\\' && p[1]) p++;
                    buf_addc(&out, *p++);
                }
                return out.p ? buf_detach(&out) : strdup("");
            }
            const char *e = p;
            while (*e && *e != ';' && *e != ' ' && *e != '\r' && *e != '\n') e++;
            return g_strndup(p, (size_t)(e - p));
        }
    }
    return NULL;
}

static char *lower_dup(const char *s)
{
    char *r = g_strdup(s ? s : "");
    for (char *p = r; *p; p++) *p = (char)tolower((unsigned char)*p);
    return r;
}

static char *sanitize_html(const char *html, size_t len)
{
    if (!html) return strdup("");
    struct buf out = {0};
    size_t i = 0;
    while (i < len) {
        if (html[i] != '<') { buf_addc(&out, html[i++]); continue; }
        if (i + 3 < len && html[i + 1] == '!' && html[i + 2] == '-' && html[i + 3] == '-') {
            const char *e = mem_find(html + i + 4, len - i - 4, "-->", 3);
            if (!e) break;
            i = (size_t)(e - html) + 3;
            continue;
        }
        const char *gt = memchr(html + i, '>', len - i);
        if (!gt) break;
        size_t tag_end = (size_t)(gt - html);
        size_t j = i + 1;
        int closing = 0;
        if (j < tag_end && html[j] == '/') { closing = 1; j++; }
        size_t ns = j;
        while (j < tag_end && (isalnum((unsigned char)html[j]) || html[j] == '-')) j++;
        char *tag = lower_dup(g_strndup(html + ns, j - ns));
        int drop_tag = strcmp(tag, "script") == 0 || strcmp(tag, "style") == 0 ||
                       strcmp(tag, "iframe") == 0 || strcmp(tag, "object") == 0 ||
                       strcmp(tag, "embed") == 0 || strcmp(tag, "form") == 0 ||
                       strcmp(tag, "meta") == 0 || strcmp(tag, "link") == 0 ||
                       strcmp(tag, "base") == 0;
        int skip_block = (strcmp(tag, "script") == 0 || strcmp(tag, "style") == 0 ||
                          strcmp(tag, "iframe") == 0 || strcmp(tag, "object") == 0);
        free(tag);
        if (skip_block && !closing) {
            /* find matching closing tag, case-insensitively */
            const char *nm_start = html + ns;
            size_t nlen = j - ns;
            char *needle = malloc(nlen + 4);
            needle[0] = '<'; needle[1] = '/';
            memcpy(needle + 2, nm_start, nlen);
            needle[nlen + 2] = '>'; needle[nlen + 3] = 0;
            const char *close = mem_find_ci(html + tag_end, len - tag_end, needle);
            free(needle);
            if (close) {
                const char *cgt = memchr(close, '>', len - (size_t)(close - html));
                i = cgt ? (size_t)(cgt - html) + 1 : len;
            } else {
                i = len;
            }
            continue;
        }
        if (drop_tag) { i = tag_end + 1; continue; }
        /* copy tag while stripping on* and javascript:/vbscript: attributes */
        buf_addc(&out, '<');
        if (closing) buf_addc(&out, '/');
        buf_add(&out, html + ns, j - ns);
        size_t k = j;
        while (k < tag_end) {
            /* skip whitespace */
            size_t ws = k;
            while (k < tag_end && isspace((unsigned char)html[k])) k++;
            if (k >= tag_end) break;
            if (html[k] == '/' || html[k] == '>') { k++; continue; }
            size_t as = k;
            while (k < tag_end && html[k] != '=' && !isspace((unsigned char)html[k])) k++;
            size_t ae = k;
            while (k < tag_end && isspace((unsigned char)html[k])) k++;
            int has_val = (k < tag_end && html[k] == '=');
            size_t vs = k, ve = k;
            if (has_val) {
                k++;
                while (k < tag_end && isspace((unsigned char)html[k])) k++;
                if (k < tag_end && (html[k] == '"' || html[k] == '\'')) {
                    char q = html[k++];
                    vs = k;
                    while (k < tag_end && html[k] != q) k++;
                    ve = k;
                    if (k < tag_end) k++;
                } else {
                    vs = k;
                    while (k < tag_end && !isspace((unsigned char)html[k])) k++;
                    ve = k;
                }
            }
            int bad = 0;
            size_t alen = ae - as;
            if (alen >= 2 && (html[as] == 'o' || html[as] == 'O') &&
                (html[as + 1] == 'n' || html[as + 1] == 'N')) bad = 1;
            if (has_val && ve >= vs + 11 && strncasecmp(html + vs, "javascript:", 11) == 0) bad = 1;
            if (has_val && ve >= vs + 10 && strncasecmp(html + vs, "vbscript:", 9) == 0) bad = 1;
            if (bad) { (void)ws; continue; }
            buf_addc(&out, ' ');
            buf_add(&out, html + as, ae - as);
            if (has_val) {
                buf_addc(&out, '=');
                buf_addc(&out, '"');
                buf_add(&out, html + vs, ve - vs);
                buf_addc(&out, '"');
            }
        }
        buf_addc(&out, '>');
        i = tag_end + 1;
    }
    return out.p ? buf_detach(&out) : strdup("");
}

static char *decode_transfer(const char *body, size_t len, const char *cte, size_t *out_len)
{
    if (cte && strcasecmp(cte, "base64") == 0) {
        char *tmp = g_strndup(body, len);
        gsize olen = 0;
        guchar *dec = g_base64_decode(tmp, &olen);
        g_free(tmp);
        if (!dec) { if (out_len) *out_len = 0; return strdup(""); }
        char *res = (char *)dec;
        if (out_len) *out_len = olen;
        return res;
    }
    if (cte && strcasecmp(cte, "quoted-printable") == 0)
        return qp_decode(body, len, out_len);
    char *res = malloc(len + 1);
    memcpy(res, body, len);
    res[len] = '\0';
    if (out_len) *out_len = len;
    return res;
}

/* ------------------------------------------------------------------ */
/* MIME message summary                                               */
/* ------------------------------------------------------------------ */

struct attachment_meta { char *name; char *mime; size_t size; };

struct mail_parsed {
    char *text;
    size_t text_len;
    char *html;
    size_t html_len;
    struct attachment_meta *att;
    int att_count;
};

static void parsed_init(struct mail_parsed *p) { memset(p, 0, sizeof(*p)); }
static void parsed_free(struct mail_parsed *p)
{
    free(p->text); free(p->html);
    for (int i = 0; i < p->att_count; i++) { free(p->att[i].name); free(p->att[i].mime); }
    free(p->att);
    memset(p, 0, sizeof(*p));
}

static void parsed_add_att(struct mail_parsed *p, const char *name, const char *mime, size_t size)
{
    p->att = realloc(p->att, sizeof(*p->att) * (size_t)(p->att_count + 1));
    p->att[p->att_count].name = strdup(name && *name ? name : "attachment.bin");
    p->att[p->att_count].mime = strdup(mime && *mime ? mime : "application/octet-stream");
    p->att[p->att_count].size = size;
    p->att_count++;
}

static int parse_headers_into(const char *raw, size_t len, char **ct_mime, char **ct_boundary,
                              char **cte, char **disp, char **filename, size_t *body_off)
{
    *ct_mime = NULL; *ct_boundary = NULL; *cte = NULL; *disp = NULL; *filename = NULL;
    const char *sep = mem_find(raw, len, "\r\n\r\n", 4);
    size_t body = 0;
    if (sep) body = (size_t)(sep - raw) + 4;
    else {
        sep = mem_find(raw, len, "\n\n", 2);
        if (sep) body = (size_t)(sep - raw) + 2;
        else body = len;
    }
    if (body_off) *body_off = body;
    char *ct = header_get(raw, len, "Content-Type");
    if (ct) {
        const char *semi = strchr(ct, ';');
        char *m = lower_dup(semi ? g_strndup(ct, (size_t)(semi - ct)) : ct);
        char *mm = g_strstrip(m);
        *ct_mime = strdup(mm);
        free(m);
        *ct_boundary = mime_param(ct, "boundary");
        free(ct);
    }
    char *t = header_get(raw, len, "Content-Transfer-Encoding");
    if (t) { *cte = g_strstrip(g_strdup(t)); free(t); }
    char *d = header_get(raw, len, "Content-Disposition");
    if (d) {
        char *dl = lower_dup(d);
        *disp = dl;
        char *fn = mime_param(d, "filename");
        if (fn) *filename = fn;
        free(d);
    }
    char *ct2 = header_get(raw, len, "Content-Type");
    if (ct2) {
        char *nm = mime_param(ct2, "name");
        if (nm) {
            if (!*filename) *filename = nm;
            else free(nm);
        }
        free(ct2);
    }
    return 0;
}

static void parse_mime_part(const char *raw, size_t len, struct mail_parsed *out, int depth)
{
    if (depth > 8) return;
    char *mime = NULL, *boundary = NULL, *cte = NULL, *disp = NULL, *filename = NULL;
    size_t body_off = 0;
    parse_headers_into(raw, len, &mime, &boundary, &cte, &disp, &filename, &body_off);
    const char *body = raw + body_off;
    size_t blen = len - body_off;

    if (mime && strncmp(mime, "multipart/", 10) == 0 && boundary && *boundary) {
        struct buf delim = {0};
        buf_adds(&delim, "--");
        buf_adds(&delim, boundary);
        const char *d = delim.p;
        size_t dl = delim.len;
        const char *p = body;
        const char *end = body + blen;
        while (p < end) {
            const char *hit = mem_find(p, (size_t)(end - p), d, dl);
            if (!hit) break;
            const char *line_end = memchr(hit, '\n', (size_t)(end - hit));
            if (!line_end) break;
            /* ensure boundary at line start */
            if (hit != body && hit[-1] != '\n') { p = hit + dl; continue; }
            if (line_end + 1 >= end) break;
            if (line_end > hit + (ptrdiff_t)dl && line_end[-(ptrdiff_t)1] == '-') break; /* closing */
            const char *ps = line_end + 1;
            const char *nxt = mem_find(ps, (size_t)(end - ps), d, dl);
            if (!nxt) break;
            size_t plen = (size_t)(nxt - ps);
            while (plen > 0 && (ps[plen - 1] == '\n' || ps[plen - 1] == '\r')) plen--;
            parse_mime_part(ps, plen, out, depth + 1);
            p = nxt;
        }
        buf_free(&delim);
        goto done;
    }

    int is_attachment = (filename && *filename) || (disp && strstr(disp, "attachment") != NULL);
    if (is_attachment) {
        size_t dlen = 0;
        char *decoded = decode_transfer(body, blen, cte, &dlen);
        parsed_add_att(out, filename ? filename : "attachment.bin", mime ? mime : "application/octet-stream", dlen);
        free(decoded);
    } else if (mime && strcmp(mime, "text/plain") == 0) {
        if (!out->text) {
            size_t dlen = 0;
            out->text = decode_transfer(body, blen, cte, &dlen);
            out->text_len = dlen;
        }
    } else if (mime && strcmp(mime, "text/html") == 0) {
        if (!out->html) {
            size_t dlen = 0;
            char *dec = decode_transfer(body, blen, cte, &dlen);
            out->html = sanitize_html(dec, dlen);
            out->html_len = strlen(out->html);
            free(dec);
        }
    } else if (!mime || strcmp(mime, "text/plain") != 0) {
        if (filename && *filename) {
            size_t dlen = 0;
            char *decoded = decode_transfer(body, blen, cte, &dlen);
            parsed_add_att(out, filename, mime ? mime : "application/octet-stream", dlen);
            free(decoded);
        }
    }

done:
    free(mime); free(boundary); free(cte); free(disp); free(filename);
}

/* Extract the nth attachment; returns 0 on success. */
static int extract_attachment_walk(const char *raw, size_t len, int target, int *counter,
                                   char **out_data, size_t *out_len, char **out_name, char **out_mime)
{
    char *mime = NULL, *boundary = NULL, *cte = NULL, *disp = NULL, *filename = NULL;
    size_t body_off = 0;
    parse_headers_into(raw, len, &mime, &boundary, &cte, &disp, &filename, &body_off);
    const char *body = raw + body_off;
    size_t blen = len - body_off;
    int rc = -1;

    if (mime && strncmp(mime, "multipart/", 10) == 0 && boundary && *boundary) {
        struct buf delim = {0};
        buf_adds(&delim, "--");
        buf_adds(&delim, boundary);
        const char *d = delim.p;
        size_t dl = delim.len;
        const char *p = body, *end = body + blen;
        while (p < end) {
            const char *hit = mem_find(p, (size_t)(end - p), d, dl);
            if (!hit) break;
            const char *line_end = memchr(hit, '\n', (size_t)(end - hit));
            if (!line_end) break;
            if (hit != body && hit[-1] != '\n') { p = hit + dl; continue; }
            if (line_end + 1 >= end) break;
            if (line_end > hit + (ptrdiff_t)dl && line_end[-(ptrdiff_t)1] == '-') break;
            const char *ps = line_end + 1;
            const char *nxt = mem_find(ps, (size_t)(end - ps), d, dl);
            if (!nxt) break;
            size_t plen = (size_t)(nxt - ps);
            while (plen > 0 && (ps[plen - 1] == '\n' || ps[plen - 1] == '\r')) plen--;
            rc = extract_attachment_walk(ps, plen, target, counter, out_data, out_len, out_name, out_mime);
            if (rc == 0) break;
            p = nxt;
        }
        buf_free(&delim);
        goto done;
    }

    if ((filename && *filename) || (disp && strstr(disp, "attachment") != NULL)) {
        if (*counter == target) {
            size_t dlen = 0;
            char *dec = decode_transfer(body, blen, cte, &dlen);
            *out_data = dec;
            *out_len = dlen;
            *out_name = strdup(filename ? filename : "attachment.bin");
            *out_mime = strdup(mime ? mime : "application/octet-stream");
            rc = 0;
        } else {
            (*counter)++;
        }
    }
done:
    free(mime); free(boundary); free(cte); free(disp); free(filename);
    return rc;
}

/* ------------------------------------------------------------------ */
/* Maildir cache (.eml + JSON index)                                  */
/* ------------------------------------------------------------------ */

static void safe_component(const char *in, char *out, size_t outsz)
{
    size_t j = 0;
    for (const char *p = in ? in : ""; *p && j + 1 < outsz; p++) {
        char c = *p;
        if (isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.') out[j++] = c;
        else out[j++] = '_';
    }
    if (j == 0 && outsz > 1) out[j++] = '_';
    out[j] = '\0';
}

static char *maildir_folder_dir(const char *acct_id, const char *folder)
{
    char sa[80], sf[120];
    safe_component(acct_id, sa, sizeof(sa));
    safe_component(folder, sf, sizeof(sf));
    return g_build_filename(g_get_user_data_dir(), "ok-de", "mail", sa, sf, NULL);
}

static void maildir_index_path(const char *acct_id, const char *folder, char **index_out, char **cur_out)
{
    char *dir = maildir_folder_dir(acct_id, folder);
    *index_out = g_build_filename(dir, "index.json", NULL);
    *cur_out = g_build_filename(dir, "cur", NULL);
    g_free(dir);
}

static void maildir_store(const char *acct_id, const char *folder, long uid,
                          const char *raw, size_t len)
{
    char *index_path = NULL, *cur_dir = NULL;
    maildir_index_path(acct_id, folder, &index_path, &cur_dir);
    if (g_mkdir_with_parents(cur_dir, 0700) != 0) { g_free(index_path); g_free(cur_dir); return; }
    char *fname = g_strdup_printf("%ld.%ld.eml", uid, (long)time(NULL));
    char *fpath = g_build_filename(cur_dir, fname, NULL);
    if (g_file_set_contents(fpath, raw, (gssize)len, NULL)) g_chmod(fpath, 0600);
    g_free(fpath);

    json_object *idx = NULL;
    char *itext = NULL;
    if (g_file_get_contents(index_path, &itext, NULL, NULL)) {
        idx = json_tokener_parse(itext);
        g_free(itext);
    }
    if (!idx || !json_object_is_type(idx, json_type_object)) {
        if (idx) json_object_put(idx);
        idx = json_object_new_object();
    }
    char ukey[32];
    snprintf(ukey, sizeof(ukey), "%ld", uid);
    json_object_object_add(idx, ukey, json_object_new_string(fname));
    const char *txt = json_object_to_json_string_ext(idx, JSON_C_TO_STRING_PRETTY | JSON_C_TO_STRING_SPACED);
    if (g_file_set_contents(index_path, txt, -1, NULL)) g_chmod(index_path, 0600);
    json_object_put(idx);
    g_free(fname);
    g_free(index_path);
    g_free(cur_dir);
}

static char *maildir_load(const char *acct_id, const char *folder, long uid, size_t *out_len)
{
    char *index_path = NULL, *cur_dir = NULL;
    maildir_index_path(acct_id, folder, &index_path, &cur_dir);
    char *text = NULL;
    char *fname = NULL;
    if (g_file_get_contents(index_path, &text, NULL, NULL)) {
        json_object *idx = json_tokener_parse(text);
        g_free(text);
        if (idx) {
            char ukey[32];
            snprintf(ukey, sizeof(ukey), "%ld", uid);
            json_object *v = NULL;
            if (json_object_object_get_ex(idx, ukey, &v) && v && json_object_is_type(v, json_type_string))
                fname = g_strdup(json_object_get_string(v));
            json_object_put(idx);
        }
    }
    g_free(index_path);
    char *raw = NULL;
    if (fname) {
        char *fpath = g_build_filename(cur_dir, fname, NULL);
        if (!g_file_get_contents(fpath, &raw, (gsize *)out_len, NULL)) { g_free(raw); raw = NULL; }
        g_free(fpath);
        g_free(fname);
    }
    g_free(cur_dir);
    return raw;
}

/* ------------------------------------------------------------------ */
/* IMAP                                                               */
/* ------------------------------------------------------------------ */

struct imap {
    struct netconn nc;
    int tag;
    char err[320];
};

static char *imap_quote(const char *s)
{
    struct buf out = {0};
    buf_addc(&out, '"');
    for (const char *p = s ? s : ""; *p; p++) {
        if (*p == '"' || *p == '\\') buf_addc(&out, '\\');
        if (*p == '\r' || *p == '\n') continue;
        buf_addc(&out, *p);
    }
    buf_addc(&out, '"');
    return buf_detach(&out);
}

static int imap_read_response(struct imap *im, const char *tag, struct buf *out)
{
    if (out) out->len = 0;
    for (;;) {
        struct buf line = {0};
        if (net_readline(&im->nc, &line) != 0) {
            snprintf(im->err, sizeof(im->err), "IMAP 连接中断");
            buf_free(&line);
            return -1;
        }
        if (out) buf_add(out, line.p ? line.p : "", line.len);
        /* literal? line ends with {N}\r\n */
        size_t l = line.len;
        while (l > 0 && (line.p[l - 1] == '\n' || line.p[l - 1] == '\r')) l--;
        long lit = -1;
        if (l > 0 && line.p[l - 1] == '}') {
            size_t ob = l - 1;
            while (ob > 0 && isdigit((unsigned char)line.p[ob - 1])) ob--;
            if (ob < l - 1 && ob > 0 && line.p[ob - 1] == '{') {
                lit = strtol(line.p + ob, NULL, 10);
            }
        }
        int tagged = 0;
        size_t tlen = strlen(tag);
        if (line.len >= tlen && strncmp(line.p, tag, tlen) == 0 && line.p[tlen] == ' ') {
            const char *st = line.p + tlen + 1;
            if (strncasecmp(st, "OK", 2) == 0) tagged = 1;
            else if (strncasecmp(st, "NO", 2) == 0 || strncasecmp(st, "BAD", 3) == 0) {
                char *rest = g_strdup(st);
                char *nl = strpbrk(rest, "\r\n");
                if (nl) *nl = '\0';
                snprintf(im->err, sizeof(im->err), "IMAP: %s", rest);
                free(rest);
                buf_free(&line);
                return -1;
            }
        }
        buf_free(&line);
        if (tagged) return 0;
        if (lit > 0) {
            if (lit > 64 * 1024 * 1024) {
                snprintf(im->err, sizeof(im->err), "IMAP 响应过大");
                return -1;
            }
            char *tmp = malloc((size_t)lit);
            if (!tmp || net_read_exact(&im->nc, tmp, (size_t)lit) != 0) {
                free(tmp);
                snprintf(im->err, sizeof(im->err), "读取 IMAP 字面量失败");
                return -1;
            }
            if (out) buf_add(out, tmp, (size_t)lit);
            free(tmp);
        }
    }
}

static int imap_cmd(struct imap *im, const char *cmd, struct buf *out)
{
    im->tag++;
    char tag[16];
    snprintf(tag, sizeof(tag), "A%03d", im->tag);
    struct buf req = {0};
    buf_addf(&req, "%s %s\r\n", tag, cmd);
    int w = net_write_all(&im->nc, req.p, req.len);
    buf_free(&req);
    if (w != 0) {
        snprintf(im->err, sizeof(im->err), "写入 IMAP 命令失败");
        return -1;
    }
    return imap_read_response(im, tag, out);
}

static void imap_close(struct imap *im)
{
    if (im->nc.fd >= 0) {
        struct buf tmp = {0};
        im->tag++;
        char tag[16];
        snprintf(tag, sizeof(tag), "A%03d", im->tag);
        struct buf req = {0};
        buf_addf(&req, "%s LOGOUT\r\n", tag);
        net_write_all(&im->nc, req.p, req.len);
        buf_free(&req);
        buf_free(&tmp);
    }
    net_close(&im->nc);
}

static int imap_login(struct imap *im, json_object *acct)
{
    memset(im, 0, sizeof(*im));
    im->nc.fd = -1;
    const char *host = jstr(acct, "imapHost", "");
    int port = jint(acct, "imapPort", 993);
    const char *sec = jstr(acct, "imapSecurity", "tls");
    int verify = jbool(acct, "verifyTls", TRUE);
    if (!*host) { snprintf(im->err, sizeof(im->err), "未配置 IMAP 服务器"); return -1; }
    if (net_connect(&im->nc, host, port, sec, verify, im->err, sizeof(im->err)) != 0) return -1;

    struct buf greet = {0};
    if (net_readline(&im->nc, &greet) != 0 || !strstr(greet.p ? greet.p : "", "OK")) {
        snprintf(im->err, sizeof(im->err), "IMAP 服务器未正常问候");
        buf_free(&greet);
        net_close(&im->nc);
        return -1;
    }
    buf_free(&greet);

    if (sec && strcmp(sec, "starttls") == 0) {
        struct buf resp = {0};
        int rc = imap_cmd(im, "STARTTLS", &resp);
        buf_free(&resp);
        if (rc != 0) { net_close(&im->nc); return -1; }
        if (tls_wrap(&im->nc, host, verify, im->err, sizeof(im->err)) != 0) {
            net_close(&im->nc);
            return -1;
        }
    }

    char *quser = imap_quote(jstr(acct, "username", ""));
    char *qpass = imap_quote(jstr(acct, "password", ""));
    struct buf cmd = {0};
    buf_addf(&cmd, "LOGIN %s %s", quser, qpass);
    struct buf resp = {0};
    int rc = imap_cmd(im, cmd.p, &resp);
    buf_free(&cmd);
    buf_free(&resp);
    free(quser); free(qpass);
    if (rc != 0) { net_close(&im->nc); return -1; }
    return 0;
}

static int imap_select(struct imap *im, const char *folder)
{
    char *qf = imap_quote(folder && *folder ? folder : "INBOX");
    struct buf cmd = {0}, resp = {0};
    buf_addf(&cmd, "SELECT %s", qf);
    int rc = imap_cmd(im, cmd.p, &resp);
    buf_free(&cmd); buf_free(&resp); free(qf);
    return rc;
}

static void imap_parse_list(const char *data, size_t len, json_object *arr)
{
    size_t pos = 0;
    while (pos < len) {
        const char *nl = memchr(data + pos, '\n', len - pos);
        size_t end = nl ? (size_t)(nl - data) : len;
        const char *line = data + pos;
        size_t llen = end - pos;
        pos = nl ? end + 1 : len;
        if (llen > 5 && strncasecmp(line, "* LIST ", 7) == 0) {
            size_t q = 7;
            /* flags */
            char flags[256] = "";
            if (q < llen && line[q] == '(') {
                size_t fe = q + 1;
                while (fe < llen && line[fe] != ')') fe++;
                size_t fl = fe - q - 1;
                if (fl >= sizeof(flags)) fl = sizeof(flags) - 1;
                memcpy(flags, line + q + 1, fl);
                flags[fl] = '\0';
                q = fe + 1;
            }
            while (q < llen && line[q] == ' ') q++;
            /* delimiter */
            if (q < llen && line[q] == '"') {
                q++;
                while (q < llen && line[q] != '"') q++;
                if (q < llen) q++;
            } else {
                while (q < llen && line[q] != ' ') q++;
            }
            while (q < llen && line[q] == ' ') q++;
            char *name = NULL;
            if (q < llen && line[q] == '"') {
                q++;
                struct buf nm = {0};
                while (q < llen && line[q] != '"') {
                    if (line[q] == '\\' && q + 1 < llen) q++;
                    buf_addc(&nm, line[q++]);
                }
                name = nm.p ? buf_detach(&nm) : strdup("");
            } else {
                size_t ms = q;
                while (q < llen && line[q] != ' ' && line[q] != '\r' && line[q] != '\n') q++;
                name = g_strndup(line + ms, q - ms);
            }
            if (name && *name) {
                json_object *o = json_object_new_object();
                json_object_object_add(o, "name", json_object_new_string(name));
                json_object_object_add(o, "flags", json_object_new_string(flags));
                if (strncasecmp(flags, "\\Noselect", 9) == 0)
                    json_object_object_add(o, "selectable", json_object_new_boolean(FALSE));
                else
                    json_object_object_add(o, "selectable", json_object_new_boolean(TRUE));
                json_object_array_add(arr, o);
            }
            free(name);
        }
    }
}

struct fetch_msg {
    long uid;
    int seen;
    long size;
    const char *headers;
    size_t headers_len;
    const char *raw;
    size_t raw_len;
};

static void skip_spaces(const char *d, size_t len, size_t *q)
{
    while (*q < len && (d[*q] == ' ' || d[*q] == '\t')) (*q)++;
}

/* parse one FETCH (...) response body starting after '('; returns 1 if parsed */
static int parse_fetch_items(const char *d, size_t len, size_t *qp, struct fetch_msg *fm)
{
    size_t q = *qp;
    int got = 0;
    while (q < len) {
        skip_spaces(d, len, &q);
        if (q >= len) break;
        if (d[q] == ')') { q++; *qp = q; return got; }
        size_t item_start = q;
        if (strncasecmp(d + q, "BODY[", 5) == 0 || strncasecmp(d + q, "BODY.PEEK[", 10) == 0) {
            while (q < len && d[q] != ']') q++;
            if (q < len) q++;
        } else {
            while (q < len && d[q] != ' ' && d[q] != ')' && d[q] != '\r' && d[q] != '\n') q++;
        }
        size_t ke = q;
        char *key = g_strndup(d + item_start, ke - item_start);
        skip_spaces(d, len, &q);
        if (q < len && d[q] == '<') {
            while (q < len && d[q] != '>') q++;
            if (q < len) q++;
            skip_spaces(d, len, &q);
        }
        const char *val = NULL; size_t vlen = 0;
        char *alloc_val = NULL;
        if (q < len && d[q] == '{') {
            size_t ob = q + 1;
            while (ob < len && isdigit((unsigned char)d[ob])) ob++;
            if (ob < len && d[ob] == '}') {
                long n = strtol(d + q + 1, NULL, 10);
                size_t vstart = ob + 1;
                if (vstart + 1 < len && d[vstart] == '\r' && d[vstart + 1] == '\n') vstart += 2;
                else if (vstart < len && d[vstart] == '\n') vstart += 1;
                if (n >= 0 && vstart + (size_t)n <= len) {
                    val = d + vstart;
                    vlen = (size_t)n;
                    q = vstart + (size_t)n;
                } else q = len;
            }
        } else if (q < len && d[q] == '"') {
            q++;
            struct buf sv = {0};
            while (q < len && d[q] != '"') {
                if (d[q] == '\\' && q + 1 < len) q++;
                buf_addc(&sv, d[q++]);
            }
            if (q < len) q++;
            alloc_val = sv.p ? buf_detach(&sv) : strdup("");
            val = alloc_val; vlen = strlen(alloc_val);
        } else if (q < len && d[q] == '(') {
            size_t vs = q + 1;
            int depth = 0;
            while (q < len) {
                if (d[q] == '(') depth++;
                else if (d[q] == ')') { depth--; if (depth == 0) { q++; break; } }
                q++;
            }
            val = d + vs;
            vlen = q > vs + 1 ? (size_t)(q - vs - 1) : 0;
            alloc_val = g_strndup(val, vlen);
            val = alloc_val;
        } else {
            size_t vs = q;
            while (q < len && d[q] != ' ' && d[q] != ')' && d[q] != '\r' && d[q] != '\n') q++;
            alloc_val = g_strndup(d + vs, q - vs);
            val = alloc_val; vlen = strlen(alloc_val);
        }
        if (key && val) {
            if (strcasecmp(key, "UID") == 0) { fm->uid = atol(val); got = 1; }
            else if (strcasecmp(key, "RFC822.SIZE") == 0) { fm->size = atol(val); got = 1; }
            else if (strcasecmp(key, "FLAGS") == 0 && fm->seen == 0) {
                if (mem_find_ci(val, vlen, "\\Seen")) fm->seen = 1;
            } else if (strncasecmp(key, "BODY[", 5) == 0 && mem_find_ci(key, strlen(key), "HEADER.FIELDS")) {
                fm->headers = val; fm->headers_len = vlen; got = 1;
            } else if (strcasecmp(key, "BODY[]") == 0 || strcasecmp(key, "BODY.PEEK[]") == 0 ||
                       (strncasecmp(key, "BODY[", 5) == 0 && !mem_find_ci(key, strlen(key), "HEADER.FIELDS") &&
                        !mem_find_ci(key, strlen(key), "TEXT"))) {
                fm->raw = val; fm->raw_len = vlen; got = 1;
            }
        }
        free(key);
        if (alloc_val) {
            /* keep literal pointers into d, not allocated: only for atom/quoted; literals point into d */
            if (fm->headers == alloc_val || fm->raw == alloc_val) {
                /* should not happen: literals point into d, so safe to free other temps */
            }
            if (fm->headers != alloc_val && fm->raw != alloc_val) free(alloc_val);
        }
    }
    *qp = q;
    return got;
}

static int parse_fetch_blocks(const char *data, size_t len, struct fetch_msg *out, int max, int *count)
{
    int n = 0;
    size_t pos = 0;
    while (pos < len && n < max) {
        const char *hit = mem_find(data + pos, len - pos, " FETCH (", 8);
        if (!hit) break;
        /* check line starts with "* <digits>" */
        size_t at = (size_t)(hit - data);
        size_t ls = at;
        while (ls > 0 && data[ls - 1] != '\n') ls--;
        if (ls >= len || data[ls] != '*') { pos = at + 8; continue; }
        size_t q = at + 8;
        struct fetch_msg fm;
        memset(&fm, 0, sizeof(fm));
        parse_fetch_items(data, len, &q, &fm);
        if (fm.uid || fm.headers || fm.raw) {
            if (n < max) out[n++] = fm;
        }
        pos = q > at ? q : at + 8;
    }
    *count = n;
    return 0;
}

static json_object *headers_to_json(const char *raw, size_t len)
{
    json_object *o = json_object_new_object();
    const char *fields[] = {"From", "To", "Subject", "Date"};
    const char *keys[] = {"from", "to", "subject", "date"};
    char *all = malloc(len + 1);
    if (!all) return o;
    memcpy(all, raw, len); all[len] = '\0';
    for (size_t i = 0; i < G_N_ELEMENTS(fields); i++) {
        char *v = header_get(all, len, fields[i]);
        if (!v) { json_object_object_add(o, keys[i], json_object_new_string("")); continue; }
        char *dec = rfc2047_decode(v);
        char *trim = g_strstrip(dec);
        json_object_object_add(o, keys[i], json_object_new_string(trim));
        free(v); free(dec);
    }
    free(all);
    return o;
}

/* ------------------------------------------------------------------ */
/* POP3                                                               */
/* ------------------------------------------------------------------ */

struct pop3 {
    struct netconn nc;
    char err[320];
    int top_ok; /* 0: unknown/ok, -1: server rejected TOP */
};

struct pop3_entry {
    long num;
    long size;
    char *uidl;
    long uid;
};

static void pop3_entries_free(struct pop3_entry *e, int n)
{
    if (!e) return;
    for (int i = 0; i < n; i++) free(e[i].uidl);
    free(e);
}

static long pop3_hash_uidl(const char *s)
{
    uint64_t h = 1469598103934665603ULL;
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
        h ^= *p;
        h *= 1099511628211ULL;
    }
    h &= 0x7FFFFFFFULL; /* fit RPC 32-bit uid field */
    return (long)(h ? h : 1);
}

static int pop3_response(struct pop3 *po, struct buf *line_out)
{
    struct buf line = {0};
    if (net_readline(&po->nc, &line) != 0) {
        snprintf(po->err, sizeof(po->err), "POP3 连接中断");
        buf_free(&line);
        return -1;
    }
    if (line.len < 3 || strncasecmp(line.p ? line.p : "", "+OK", 3) != 0) {
        char *s = g_strdup(line.p ? line.p : "");
        char *nl = strpbrk(s, "\r\n");
        if (nl) *nl = '\0';
        snprintf(po->err, sizeof(po->err), "POP3: %s", s[0] ? s : "服务器返回错误");
        free(s);
        buf_free(&line);
        return -1;
    }
    if (line_out) *line_out = line;
    else buf_free(&line);
    return 0;
}

static int pop3_cmd_get(struct pop3 *po, const char *cmd, struct buf *resp)
{
    struct buf req = {0};
    buf_adds(&req, cmd);
    buf_adds(&req, "\r\n");
    int w = net_write_all(&po->nc, req.p ? req.p : "", req.len);
    buf_free(&req);
    if (w != 0) {
        snprintf(po->err, sizeof(po->err), "写入 POP3 命令失败");
        return -1;
    }
    return pop3_response(po, resp);
}

static int pop3_cmd_fmt(struct pop3 *po, const char *fmt, ...)
{
    struct buf b = {0};
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n > 0) {
        buf_reserve(&b, (size_t)n);
        vsnprintf(b.p, b.cap, fmt, ap2);
        b.len = (size_t)n;
    }
    va_end(ap2);
    int rc = pop3_cmd_get(po, b.p ? b.p : "", NULL);
    buf_free(&b);
    return rc;
}

static int pop3_read_multiline(struct pop3 *po, struct buf *out, size_t max_bytes)
{
    if (out) out->len = 0;
    for (;;) {
        struct buf line = {0};
        if (net_readline(&po->nc, &line) != 0) {
            snprintf(po->err, sizeof(po->err), "POP3 连接中断");
            buf_free(&line);
            return -1;
        }
        if (line.len >= 2 && line.p[0] == '.' &&
            (line.p[1] == '\r' || line.p[1] == '\n')) {
            buf_free(&line);
            break;
        }
        const char *d = line.p ? line.p : "";
        size_t n = line.len;
        if (n > 0 && d[0] == '.') { d++; n--; } /* dot-unstuffing */
        if (out) {
            if (out->len + n > max_bytes) {
                snprintf(po->err, sizeof(po->err), "POP3 响应过大");
                buf_free(&line);
                return -1;
            }
            buf_add(out, d, n);
        }
        buf_free(&line);
    }
    return 0;
}

static int pop3_cmd_multi(struct pop3 *po, const char *cmd, struct buf *out)
{
    struct buf req = {0};
    buf_adds(&req, cmd);
    buf_adds(&req, "\r\n");
    int w = net_write_all(&po->nc, req.p ? req.p : "", req.len);
    buf_free(&req);
    if (w != 0) {
        snprintf(po->err, sizeof(po->err), "写入 POP3 命令失败");
        return -1;
    }
    if (pop3_response(po, NULL) != 0) return -1;
    return pop3_read_multiline(po, out, 64 * 1024 * 1024);
}

static int pop3_login(struct pop3 *po, json_object *acct)
{
    memset(po, 0, sizeof(*po));
    po->nc.fd = -1;
    const char *host = jstr(acct, "pop3Host", "");
    int port = jint(acct, "pop3Port", 995);
    const char *sec = jstr(acct, "pop3Security", "tls");
    int verify = jbool(acct, "verifyTls", TRUE);
    if (!host || !*host) {
        snprintf(po->err, sizeof(po->err), "未配置 POP3 服务器");
        return -1;
    }
    if (net_connect(&po->nc, host, port, sec, verify, po->err, sizeof(po->err)) != 0)
        return -1;
    if (pop3_response(po, NULL) != 0) {
        net_close(&po->nc);
        return -1;
    }
    if (sec && strcmp(sec, "starttls") == 0) {
        if (pop3_cmd_fmt(po, "STLS") != 0) {
            net_close(&po->nc);
            return -1;
        }
        if (tls_wrap(&po->nc, host, verify, po->err, sizeof(po->err)) != 0) {
            net_close(&po->nc);
            return -1;
        }
    }
    const char *user = jstr(acct, "username", "");
    const char *pass = jstr(acct, "password", "");
    if (strchr(user, '\r') || strchr(user, '\n')) {
        snprintf(po->err, sizeof(po->err), "POP3 用户名包含非法字符");
        net_close(&po->nc);
        return -1;
    }
    if (strchr(pass, '\r') || strchr(pass, '\n')) {
        snprintf(po->err, sizeof(po->err), "POP3 密码包含非法字符");
        net_close(&po->nc);
        return -1;
    }
    if (*user) {
        if (pop3_cmd_fmt(po, "USER %s", user) != 0 ||
            pop3_cmd_fmt(po, "PASS %s", pass) != 0) {
            net_close(&po->nc);
            return -1;
        }
    }
    return 0;
}

static int pop3_quit(struct pop3 *po)
{
    int rc = -1;
    if (po->nc.fd >= 0) {
        struct buf req = {0};
        buf_adds(&req, "QUIT\r\n");
        if (net_write_all(&po->nc, req.p ? req.p : "", req.len) == 0)
            rc = pop3_response(po, NULL);
        buf_free(&req);
    }
    net_close(&po->nc);
    return rc;
}

static void pop3_close_quiet(struct pop3 *po)
{
    if (po->nc.fd >= 0) {
        struct buf req = {0};
        buf_adds(&req, "QUIT\r\n");
        net_write_all(&po->nc, req.p ? req.p : "", req.len);
        buf_free(&req);
    }
    net_close(&po->nc);
}

static void pop3_parse_pairs(const char *data, size_t len, struct pop3_entry *es, int n, int sizes)
{
    size_t pos = 0;
    while (pos < len) {
        const char *nl = memchr(data + pos, '\n', len - pos);
        size_t end = nl ? (size_t)(nl - data) : len;
        const char *line = data + pos;
        size_t llen = end - pos;
        pos = nl ? end + 1 : len;
        size_t i = 0;
        while (i < llen && (line[i] == ' ' || line[i] == '\t')) i++;
        if (i >= llen) continue;
        char *ep = NULL;
        long num = strtol(line + i, &ep, 10);
        if (ep == line + i) continue;
        while ((size_t)(ep - line) < llen && (*ep == ' ' || *ep == '\t')) ep++;
        if ((size_t)(ep - line) >= llen) continue;
        size_t ts = (size_t)(ep - line), te = llen;
        while (te > ts && (line[te - 1] == '\r' || line[te - 1] == ' ' || line[te - 1] == '\t')) te--;
        if (te <= ts) continue;
        for (int k = 0; k < n; k++) {
            if (es[k].num != num) continue;
            if (sizes) {
                es[k].size = strtol(line + ts, NULL, 10);
            } else {
                free(es[k].uidl);
                es[k].uidl = g_strndup(line + ts, te - ts);
                es[k].uid = pop3_hash_uidl(es[k].uidl);
            }
            break;
        }
    }
}

static int pop3_fetch_entries(struct pop3 *po, struct pop3_entry **out, int *out_n)
{
    *out = NULL;
    *out_n = 0;
    struct buf stat = {0};
    if (pop3_cmd_get(po, "STAT", &stat) != 0) {
        buf_free(&stat);
        return -1;
    }
    const char *p = stat.p ? stat.p + 3 : "";
    long cnt = 0, total = 0;
    if (sscanf(p, "%ld %ld", &cnt, &total) < 1 || cnt < 0 || cnt > 500000) {
        snprintf(po->err, sizeof(po->err), "POP3 STAT 响应格式错误");
        buf_free(&stat);
        return -1;
    }
    buf_free(&stat);
    struct pop3_entry *es = calloc(cnt > 0 ? (size_t)cnt : 1, sizeof(*es));
    if (!es) {
        snprintf(po->err, sizeof(po->err), "内存不足");
        return -1;
    }
    for (long i = 0; i < cnt; i++) {
        es[i].num = i + 1;
        es[i].uid = i + 1;
        es[i].size = 0;
    }
    if (cnt > 0) {
        struct buf u = {0};
        if (pop3_cmd_multi(po, "UIDL", &u) == 0) {
            pop3_parse_pairs(u.p ? u.p : "", u.len, es, (int)cnt, 0);
        }
        buf_free(&u);
        po->err[0] = '\0';
        struct buf l = {0};
        if (pop3_cmd_multi(po, "LIST", &l) == 0) {
            pop3_parse_pairs(l.p ? l.p : "", l.len, es, (int)cnt, 1);
        }
        buf_free(&l);
        po->err[0] = '\0';
    }
    *out = es;
    *out_n = (int)cnt;
    return 0;
}

static int pop3_resolve_num(struct pop3 *po, long uid, long *num_out, int *has_uidl_out)
{
    struct pop3_entry *es = NULL;
    int n = 0;
    if (pop3_fetch_entries(po, &es, &n) != 0) return -1;
    int has_uidl = 0;
    for (int i = 0; i < n; i++) if (es[i].uidl) { has_uidl = 1; break; }
    if (has_uidl_out) *has_uidl_out = has_uidl;
    int found = 0;
    for (int i = 0; i < n; i++) {
        if (es[i].uid == uid) {
            *num_out = es[i].num;
            found = 1;
            break;
        }
    }
    if (!found && !has_uidl && uid >= 1 && uid <= n) {
        *num_out = uid;
        found = 1;
    }
    pop3_entries_free(es, n);
    if (!found) snprintf(po->err, sizeof(po->err), "邮件不存在或已被删除");
    return found ? 0 : -1;
}

static int maildir_seen_get(const char *acct_id, const char *folder, long uid)
{
    char *dir = maildir_folder_dir(acct_id, folder);
    char *path = g_build_filename(dir, "flags.json", NULL);
    g_free(dir);
    char *text = NULL;
    int val = 0;
    if (g_file_get_contents(path, &text, NULL, NULL)) {
        json_object *o = json_tokener_parse(text);
        g_free(text);
        if (o) {
            char k[32];
            snprintf(k, sizeof(k), "%ld", uid);
            json_object *v = NULL;
            if (json_object_object_get_ex(o, k, &v) && v)
                val = json_object_get_boolean(v) ? 1 : 0;
            json_object_put(o);
        }
    }
    g_free(path);
    return val;
}

static void maildir_seen_set(const char *acct_id, const char *folder, long uid, int seen)
{
    char *dir = maildir_folder_dir(acct_id, folder);
    if (g_mkdir_with_parents(dir, 0700) != 0) { g_free(dir); return; }
    char *path = g_build_filename(dir, "flags.json", NULL);
    g_free(dir);
    json_object *o = NULL;
    char *text = NULL;
    if (g_file_get_contents(path, &text, NULL, NULL)) {
        o = json_tokener_parse(text);
        g_free(text);
    }
    if (!o || !json_object_is_type(o, json_type_object)) {
        if (o) json_object_put(o);
        o = json_object_new_object();
    }
    char k[32];
    snprintf(k, sizeof(k), "%ld", uid);
    json_object_object_add(o, k, json_object_new_boolean(seen ? TRUE : FALSE));
    const char *txt = json_object_to_json_string_ext(o, JSON_C_TO_STRING_PRETTY | JSON_C_TO_STRING_SPACED);
    if (g_file_set_contents(path, txt, -1, NULL)) g_chmod(path, 0600);
    json_object_put(o);
    g_free(path);
}

static json_object *pop3_header_json(struct pop3 *po, const char *acct_id, struct pop3_entry *e,
                                     char *err, size_t errlen)
{
    size_t rawlen = 0;
    char *raw = maildir_load(acct_id, "INBOX", e->uid, &rawlen);
    if (raw) {
        json_object *o = headers_to_json(raw, rawlen);
        free(raw);
        return o;
    }
    if (po->top_ok != -1) {
        char cmd[64];
        snprintf(cmd, sizeof(cmd), "TOP %ld 0", e->num);
        struct buf hdr = {0};
        if (pop3_cmd_multi(po, cmd, &hdr) == 0) {
            json_object *o = headers_to_json(hdr.p ? hdr.p : "", hdr.len);
            buf_free(&hdr);
            return o;
        }
        buf_free(&hdr);
        po->top_ok = -1; /* fall back to RETR */
        po->err[0] = '\0';
    }
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "RETR %ld", e->num);
    struct buf full = {0};
    if (pop3_cmd_multi(po, cmd, &full) != 0) {
        snprintf(err, errlen, "%s", po->err);
        buf_free(&full);
        return NULL;
    }
    maildir_store(acct_id, "INBOX", e->uid, full.p ? full.p : "", full.len);
    json_object *o = headers_to_json(full.p ? full.p : "", full.len);
    buf_free(&full);
    return o;
}

/* ------------------------------------------------------------------ */
/* SMTP                                                               */
/* ------------------------------------------------------------------ */

static int smtp_read_response(struct netconn *nc, int *code_out, char *err, size_t errlen)
{
    int code = 0;
    for (;;) {
        struct buf line = {0};
        if (net_readline(nc, &line) != 0) {
            snprintf(err, errlen, "SMTP 连接中断");
            buf_free(&line);
            return -1;
        }
        if (line.len < 3 || !isdigit((unsigned char)line.p[0])) {
            snprintf(err, errlen, "SMTP 响应格式错误");
            buf_free(&line);
            return -1;
        }
        code = atoi(line.p);
        int more = (line.len > 3 && line.p[3] == '-');
        if (!more) {
            char *s = g_strdup(line.p);
            char *nl = strpbrk(s, "\r\n");
            if (nl) *nl = '\0';
            if (code >= 400) snprintf(err, errlen, "SMTP: %s", s);
            free(s);
            buf_free(&line);
            break;
        }
        buf_free(&line);
    }
    if (code_out) *code_out = code;
    return 0;
}

static int smtp_cmd(struct netconn *nc, const char *cmd, int expect, char *err, size_t errlen)
{
    if (net_write_all(nc, cmd, strlen(cmd)) != 0) {
        snprintf(err, errlen, "发送 SMTP 命令失败");
        return -1;
    }
    int code = 0;
    if (smtp_read_response(nc, &code, err, errlen) != 0) return -1;
    if (code != expect) {
        if (!err[0]) snprintf(err, errlen, "SMTP 返回 %d（期望 %d）", code, expect);
        return -1;
    }
    return 0;
}

static int smtp_cmd_fmt(struct netconn *nc, int expect, char *err, size_t errlen, const char *fmt, ...)
{
    struct buf b = {0};
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n > 0) {
        buf_reserve(&b, (size_t)n);
        vsnprintf(b.p, b.cap, fmt, ap2);
        b.len = (size_t)n;
    }
    va_end(ap2);
    int rc = smtp_cmd(nc, b.p ? b.p : "", expect, err, errlen);
    buf_free(&b);
    return rc;
}

static void base64_wrap(struct buf *out, const unsigned char *data, size_t len)
{
    char *b64 = g_base64_encode(data, len);
    size_t bl = strlen(b64);
    for (size_t i = 0; i < bl; i += 76) {
        size_t n = bl - i < 76 ? bl - i : 76;
        buf_add(out, b64 + i, n);
        buf_adds(out, "\r\n");
    }
    free(b64);
}

static const char *mime_by_filename(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot) return "application/octet-stream";
    if (!strcasecmp(dot, ".png")) return "image/png";
    if (!strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg")) return "image/jpeg";
    if (!strcasecmp(dot, ".gif")) return "image/gif";
    if (!strcasecmp(dot, ".pdf")) return "application/pdf";
    if (!strcasecmp(dot, ".txt")) return "text/plain";
    if (!strcasecmp(dot, ".html") || !strcasecmp(dot, ".htm")) return "text/html";
    if (!strcasecmp(dot, ".zip")) return "application/zip";
    if (!strcasecmp(dot, ".json")) return "application/json";
    return "application/octet-stream";
}

static char *header_encode(const char *s)
{
    if (!s) return strdup("");
    int need = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++)
        if (*p >= 0x80) { need = 1; break; }
    if (!need) return strdup(s);
    char *b64 = g_base64_encode((const guchar *)s, strlen(s));
    char *out = g_strdup_printf("=?UTF-8?B?%s?=", b64);
    free(b64);
    return out;
}

struct addr_list { char **items; int count; };

static void addrs_add(struct addr_list *l, const char *s, size_t n)
{
    while (n > 0 && isspace((unsigned char)*s)) { s++; n--; }
    while (n > 0 && isspace((unsigned char)s[n - 1])) n--;
    if (!n) return;
    const char *lt = memchr(s, '<', n);
    if (lt) {
        const char *gt = memchr(lt + 1, '>', n - (size_t)(lt - s) - 1);
        if (gt) { s = lt + 1; n = (size_t)(gt - s); }
    }
    if (!n) return;
    char *a = g_strndup(s, n);
    char *st = g_strstrip(a);
    if (*st && strchr(st, '\n') == NULL && strchr(st, '\r') == NULL) {
        l->items = realloc(l->items, sizeof(char *) * (size_t)(l->count + 1));
        l->items[l->count++] = strdup(st);
    }
    free(a);
}

static struct addr_list parse_addresses(const char *input)
{
    struct addr_list l = {0};
    if (!input) return l;
    const char *p = input;
    while (*p) {
        const char *e = p;
        int in_quote = 0, in_angle = 0;
        while (*e) {
            if (*e == '"') in_quote = !in_quote;
            else if (!in_quote && *e == '<') in_angle = 1;
            else if (!in_quote && *e == '>') in_angle = 0;
            if (!in_quote && !in_angle && (*e == ',' || *e == ';')) break;
            e++;
        }
        addrs_add(&l, p, (size_t)(e - p));
        p = *e ? e + 1 : e;
    }
    return l;
}

static void addr_list_free(struct addr_list *l)
{
    for (int i = 0; i < l->count; i++) free(l->items[i]);
    free(l->items);
    l->items = NULL; l->count = 0;
}

static char *build_mail_message(json_object *acct, json_object *params, char *err, size_t errlen)
{
    const char *email = jstr(acct, "email", "");
    const char *name = jstr(acct, "name", "");
    const char *to = jstr(params, "to", "");
    const char *cc = jstr(params, "cc", "");
    const char *subject = jstr(params, "subject", "");
    const char *body = jstr(params, "body", "");
    if (!*to) { snprintf(err, errlen, "收件人不能为空"); return NULL; }

    char hostname[128] = "localhost";
    gethostname(hostname, sizeof(hostname) - 1);
    char datebuf[64];
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    strftime(datebuf, sizeof(datebuf), "%a, %d %b %Y %H:%M:%S %z", &tmv);
    char msgid[160];
    snprintf(msgid, sizeof(msgid), "<%ld.%d.%ld@%s>", (long)now, (int)getpid(), (long)rand(), hostname);

    char *subj_enc = header_encode(subject);
    struct buf msg = {0};
    if (*name) buf_addf(&msg, "From: %s <%s>\r\n", name, email);
    else buf_addf(&msg, "From: %s\r\n", email);
    buf_addf(&msg, "To: %s\r\n", to);
    if (*cc) buf_addf(&msg, "Cc: %s\r\n", cc);
    buf_addf(&msg, "Subject: %s\r\n", subj_enc);
    free(subj_enc);
    buf_addf(&msg, "Date: %s\r\n", datebuf);
    buf_addf(&msg, "Message-ID: %s\r\n", msgid);
    buf_adds(&msg, "MIME-Version: 1.0\r\n");

    json_object *atts = NULL;
    int att_n = 0;
    if (json_object_object_get_ex(params, "attachments", &atts) && atts &&
        json_object_is_type(atts, json_type_array))
        att_n = (int)json_object_array_length(atts);

    if (att_n == 0) {
        buf_adds(&msg, "Content-Type: text/plain; charset=UTF-8\r\n");
        buf_adds(&msg, "Content-Transfer-Encoding: base64\r\n\r\n");
        base64_wrap(&msg, (const unsigned char *)body, strlen(body));
    } else {
        char boundary[96];
        snprintf(boundary, sizeof(boundary), "----=_okde_%ld_%d_%ld", (long)now, (int)getpid(), (long)rand());
        buf_addf(&msg, "Content-Type: multipart/mixed; boundary=\"%s\"\r\n\r\n", boundary);
        buf_addf(&msg, "--%s\r\n", boundary);
        buf_adds(&msg, "Content-Type: text/plain; charset=UTF-8\r\n");
        buf_adds(&msg, "Content-Transfer-Encoding: base64\r\n\r\n");
        base64_wrap(&msg, (const unsigned char *)body, strlen(body));
        for (int i = 0; i < att_n; i++) {
            json_object *v = json_object_array_get_idx(atts, i);
            if (!v || !json_object_is_type(v, json_type_string)) continue;
            const char *path = json_object_get_string(v);
            char *contents = NULL; gsize clen = 0;
            if (!g_file_get_contents(path, &contents, &clen, NULL)) {
                snprintf(err, errlen, "无法读取附件: %s", path);
                buf_free(&msg);
                return NULL;
            }
            if (clen > 25 * 1024 * 1024) {
                snprintf(err, errlen, "附件过大（上限 25MB）");
                g_free(contents); buf_free(&msg);
                return NULL;
            }
            const char *base = strrchr(path, '/');
            base = base ? base + 1 : path;
            char *safe = g_strdup(base);
            for (char *p = safe; *p; p++) if (*p == '"' || *p == '\r' || *p == '\n') *p = '_';
            buf_addf(&msg, "\r\n--%s\r\n", boundary);
            buf_addf(&msg, "Content-Type: %s; name=\"%s\"\r\n", mime_by_filename(safe), safe);
            buf_adds(&msg, "Content-Transfer-Encoding: base64\r\n");
            buf_addf(&msg, "Content-Disposition: attachment; filename=\"%s\"\r\n\r\n", safe);
            base64_wrap(&msg, (const unsigned char *)contents, (size_t)clen);
            g_free(contents); g_free(safe);
        }
        buf_addf(&msg, "\r\n--%s--\r\n", boundary);
    }
    return buf_detach(&msg);
}

static char *smtp_send_message(json_object *acct, json_object *params, char *err, size_t errlen)
{
    const char *host = jstr(acct, "smtpHost", "");
    int port = jint(acct, "smtpPort", 465);
    const char *sec = jstr(acct, "smtpSecurity", "tls");
    int verify = jbool(acct, "verifyTls", TRUE);
    if (!*host) { snprintf(err, errlen, "未配置 SMTP 服务器"); return NULL; }
    char *msg = build_mail_message(acct, params, err, errlen);
    if (!msg) return NULL;

    struct netconn nc;
    memset(&nc, 0, sizeof(nc)); nc.fd = -1;
    if (net_connect(&nc, host, port, sec, verify, err, errlen) != 0) { free(msg); return NULL; }
    int code = 0;
    if (smtp_read_response(&nc, &code, err, errlen) != 0 || code != 220) {
        if (!err[0]) snprintf(err, errlen, "SMTP 未正常问候 (%d)", code);
        net_close(&nc); free(msg); return NULL;
    }
    char hostname[128] = "localhost";
    gethostname(hostname, sizeof(hostname) - 1);
    if (smtp_cmd_fmt(&nc, 250, err, errlen, "EHLO %s\r\n", hostname) != 0) {
        /* try HELO fallback */
        if (smtp_cmd_fmt(&nc, 250, err, errlen, "HELO %s\r\n", hostname) != 0) {
            net_close(&nc); free(msg); return NULL;
        }
    }
    if (sec && strcmp(sec, "starttls") == 0) {
        if (smtp_cmd(&nc, "STARTTLS\r\n", 220, err, errlen) != 0) {
            net_close(&nc); free(msg); return NULL;
        }
        if (tls_wrap(&nc, host, verify, err, errlen) != 0) {
            net_close(&nc); free(msg); return NULL;
        }
        if (smtp_cmd_fmt(&nc, 250, err, errlen, "EHLO %s\r\n", hostname) != 0) {
            net_close(&nc); free(msg); return NULL;
        }
    }
    const char *user = jstr(acct, "username", "");
    const char *pass = jstr(acct, "password", "");
    if (*user) {
        if (smtp_cmd(&nc, "AUTH LOGIN\r\n", 334, err, errlen) != 0) {
            net_close(&nc); free(msg); return NULL;
        }
        char *bu = g_base64_encode((const guchar *)user, strlen(user));
        char *bp = g_base64_encode((const guchar *)pass, strlen(pass));
        char *lu = g_strdup_printf("%s\r\n", bu);
        char *lp = g_strdup_printf("%s\r\n", bp);
        int r1 = smtp_cmd(&nc, lu, 334, err, errlen);
        int r2 = r1 == 0 ? smtp_cmd(&nc, lp, 235, err, errlen) : -1;
        free(bu); free(bp); free(lu); free(lp);
        if (r2 != 0) { net_close(&nc); free(msg); return NULL; }
    }

    const char *email = jstr(acct, "email", "");
    if (smtp_cmd_fmt(&nc, 250, err, errlen, "MAIL FROM:<%s>\r\n", email) != 0) {
        net_close(&nc); free(msg); return NULL;
    }
    struct addr_list tos = parse_addresses(jstr(params, "to", ""));
    struct addr_list ccs = parse_addresses(jstr(params, "cc", ""));
    struct addr_list bccs = parse_addresses(jstr(params, "bcc", ""));
    int recip = 0;
    struct addr_list all[] = {tos, ccs, bccs};
    for (int g = 0; g < 3; g++) {
        for (int i = 0; i < all[g].count; i++) {
            if (smtp_cmd_fmt(&nc, 250, err, errlen, "RCPT TO:<%s>\r\n", all[g].items[i]) != 0) {
                addr_list_free(&tos); addr_list_free(&ccs); addr_list_free(&bccs);
                net_close(&nc); free(msg); return NULL;
            }
            recip++;
        }
    }
    addr_list_free(&tos); addr_list_free(&ccs); addr_list_free(&bccs);
    if (!recip) {
        snprintf(err, errlen, "没有有效的收件人地址");
        net_close(&nc); free(msg); return NULL;
    }
    if (smtp_cmd(&nc, "DATA\r\n", 354, err, errlen) != 0) {
        net_close(&nc); free(msg); return NULL;
    }
    struct buf stuffed = {0};
    int at_line_start = 1;
    for (size_t i = 0; msg[i]; i++) {
        if (at_line_start && msg[i] == '.') buf_addc(&stuffed, '.');
        buf_addc(&stuffed, msg[i]);
        at_line_start = (msg[i] == '\n');
    }
    buf_adds(&stuffed, ".\r\n");
    int w = net_write_all(&nc, stuffed.p, stuffed.len);
    buf_free(&stuffed);
    if (w != 0 || smtp_read_response(&nc, &code, err, errlen) != 0 || code != 250) {
        if (!err[0]) snprintf(err, errlen, "邮件发送未确认 (%d)", code);
        net_close(&nc); free(msg); return NULL;
    }
    smtp_cmd(&nc, "QUIT\r\n", 221, err, errlen);
    net_close(&nc);
    free(msg);
    return strdup("sent");
}

/* ------------------------------------------------------------------ */
/* RPC handlers                                                       */
/* ------------------------------------------------------------------ */

static const char *account_protocol(json_object *a)
{
    const char *p = jstr(a, "recvProtocol", "");
    return (p && strcasecmp(p, "pop3") == 0) ? "pop3" : "imap";
}

static json_object *account_public_json(json_object *a)
{
    json_object *o = json_object_new_object();
    const char *keys[] = {"id", "name", "email", "username", "imapHost",
                          "smtpHost", "imapSecurity", "smtpSecurity",
                          "pop3Host", "pop3Security"};
    for (size_t i = 0; i < G_N_ELEMENTS(keys); i++)
        json_object_object_add(o, keys[i], json_object_new_string(jstr(a, keys[i], "")));
    json_object_object_add(o, "recvProtocol", json_object_new_string(account_protocol(a)));
    json_object_object_add(o, "imapPort", json_object_new_int(jint(a, "imapPort", 993)));
    json_object_object_add(o, "pop3Port", json_object_new_int(jint(a, "pop3Port", 995)));
    json_object_object_add(o, "smtpPort", json_object_new_int(jint(a, "smtpPort", 465)));
    json_object_object_add(o, "verifyTls", json_object_new_boolean(jbool(a, "verifyTls", TRUE)));
    json_object_object_add(o, "hasPassword", json_object_new_boolean(jstr(a, "password", "")[0] != '\0'));
    return o;
}

static char *handle_accounts(json_object *params, const char *method)
{
    if (strcmp(method, "mail.accounts.list") == 0) {
        json_object *arr = load_accounts_array();
        json_object *out = json_object_new_array();
        size_t n = json_object_array_length(arr);
        for (size_t i = 0; i < n; i++)
            json_object_array_add(out, account_public_json(json_object_array_get_idx(arr, i)));
        json_object_put(arr);
        return rpc_ok(out);
    }
    if (strcmp(method, "mail.accounts.save") == 0) {
        json_object *in = NULL;
        if (!json_object_object_get_ex(params, "account", &in) || !in ||
            !json_object_is_type(in, json_type_object))
            return rpc_err("INVALID_PARAMS", "account object is required");
        const char *email = jstr(in, "email", "");
        const char *username = jstr(in, "username", "");
        const char *imapHost = jstr(in, "imapHost", "");
        const char *pop3Host = jstr(in, "pop3Host", "");
        const char *smtpHost = jstr(in, "smtpHost", "");
        const char *proto_in = jstr(in, "recvProtocol", "imap");
        const char *proto = "imap";
        if (strcasecmp(proto_in, "pop3") == 0) proto = "pop3";
        else if (strcasecmp(proto_in, "imap") != 0)
            return rpc_err("INVALID_PARAMS", "收信协议只能是 imap 或 pop3");
        if (!*email || !strchr(email, '@')) return rpc_err("INVALID_PARAMS", "请输入有效的邮箱地址");
        if (strcmp(proto, "pop3") == 0) {
            if (!*pop3Host || !*smtpHost) return rpc_err("INVALID_PARAMS", "请填写 POP3 和 SMTP 服务器");
        } else {
            if (!*imapHost || !*smtpHost) return rpc_err("INVALID_PARAMS", "请填写 IMAP 和 SMTP 服务器");
        }
        if (!*username) return rpc_err("INVALID_PARAMS", "请填写登录用户名");
        json_object *arr = load_accounts_array();
        size_t n = json_object_array_length(arr);
        char idbuf[128];
        const char *id = jstr(in, "id", "");
        json_object *existing = NULL;
        for (size_t i = 0; i < n; i++) {
            json_object *a = json_object_array_get_idx(arr, i);
            if (*id && strcmp(jstr(a, "id", ""), id) == 0) { existing = a; break; }
        }
        if (!*id) {
            snprintf(idbuf, sizeof(idbuf), "acct-%ld-%d", (long)time(NULL), (int)getpid());
            id = idbuf;
            /* make sure not colliding */
            for (size_t i = 0; i < n; i++) {
                json_object *a = json_object_array_get_idx(arr, i);
                if (strcmp(jstr(a, "id", ""), id) == 0) { snprintf(idbuf, sizeof(idbuf), "%s-1", id); id = idbuf; break; }
            }
        }
        const char *newpass = jstr(in, "password", "");
        const char *kept_pass = existing ? jstr(existing, "password", "") : "";
        const char *final_pass = *newpass ? newpass : kept_pass;
        if (!*final_pass) return rpc_err("INVALID_PARAMS", "请填写邮箱密码或授权码");
        json_object *acct = json_object_new_object();
        json_object_object_add(acct, "id", json_object_new_string(id));
        const char *nm = jstr(in, "name", "");
        json_object_object_add(acct, "name", json_object_new_string(*nm ? nm : email));
        json_object_object_add(acct, "email", json_object_new_string(email));
        json_object_object_add(acct, "username", json_object_new_string(username));
        json_object_object_add(acct, "password", json_object_new_string(final_pass));
        json_object_object_add(acct, "recvProtocol", json_object_new_string(proto));
        json_object_object_add(acct, "imapHost", json_object_new_string(imapHost));
        json_object_object_add(acct, "pop3Host", json_object_new_string(pop3Host));
        json_object_object_add(acct, "smtpHost", json_object_new_string(smtpHost));
        int ip = jint(in, "imapPort", 993);
        int pp = jint(in, "pop3Port", 995);
        int sp = jint(in, "smtpPort", 465);
        if (ip < 1 || ip > 65535 || pp < 1 || pp > 65535 || sp < 1 || sp > 65535) {
            json_object_put(acct);
            return rpc_err("INVALID_PARAMS", "端口必须在 1–65535 之间");
        }
        json_object_object_add(acct, "imapPort", json_object_new_int(ip));
        json_object_object_add(acct, "pop3Port", json_object_new_int(pp));
        json_object_object_add(acct, "smtpPort", json_object_new_int(sp));
        const char *isec = jstr(in, "imapSecurity", "tls");
        const char *psec = jstr(in, "pop3Security", "tls");
        const char *ssec = jstr(in, "smtpSecurity", "tls");
        json_object_object_add(acct, "imapSecurity", json_object_new_string(isec));
        json_object_object_add(acct, "pop3Security", json_object_new_string(psec));
        json_object_object_add(acct, "smtpSecurity", json_object_new_string(ssec));
        json_object_object_add(acct, "verifyTls", json_object_new_boolean(jbool(in, "verifyTls", TRUE)));
        if (existing) {
            /* replace in array: easiest build new array */
            json_object *narr = json_object_new_array();
            for (size_t i = 0; i < n; i++) {
                json_object *a = json_object_array_get_idx(arr, i);
                if (a == existing) json_object_array_add(narr, acct);
                else json_object_array_add(narr, json_object_get(a));
            }
            json_object_put(arr);
            arr = narr;
        } else {
            json_object_array_add(arr, acct);
        }
        json_object *res = account_public_json(acct);
        int rc = save_accounts_array(arr);
        json_object_put(arr);
        if (rc != 0) { json_object_put(res); return rpc_err("IO_ERROR", "无法保存账号配置"); }
        return rpc_ok(res);
    }
    if (strcmp(method, "mail.accounts.delete") == 0) {
        const char *id = jstr(params, "id", "");
        if (!*id) return rpc_err("INVALID_PARAMS", "id is required");
        json_object *arr = load_accounts_array();
        json_object *narr = json_object_new_array();
        size_t n = json_object_array_length(arr);
        int removed = 0;
        for (size_t i = 0; i < n; i++) {
            json_object *a = json_object_array_get_idx(arr, i);
            if (strcmp(jstr(a, "id", ""), id) == 0) removed = 1;
            else json_object_array_add(narr, json_object_get(a));
        }
        json_object_put(arr);
        if (!removed) { json_object_put(narr); return rpc_err("NOT_FOUND", "账号不存在"); }
        int rc = save_accounts_array(narr);
        json_object_put(narr);
        if (rc != 0) return rpc_err("IO_ERROR", "无法保存账号配置");
        return rpc_ok(json_object_new_object());
    }
    return rpc_err("UNKNOWN_METHOD", "unknown mail method");
}

static char *handle_folders(json_object *params)
{
    const char *id = jstr(params, "accountId", "");
    json_object *acct = find_account(id);
    if (!acct) return rpc_err("ACCOUNT_NOT_FOUND", "账号不存在");
    if (strcmp(account_protocol(acct), "pop3") == 0) {
        json_object *arr = json_object_new_array();
        json_object *o = json_object_new_object();
        json_object_object_add(o, "name", json_object_new_string("INBOX"));
        json_object_object_add(o, "flags", json_object_new_string(""));
        json_object_object_add(o, "selectable", json_object_new_boolean(TRUE));
        json_object_array_add(arr, o);
        json_object_put(acct);
        return rpc_ok(arr);
    }
    struct imap im;
    if (imap_login(&im, acct) != 0) {
        char e[400]; snprintf(e, sizeof(e), "%s", im.err);
        json_object_put(acct);
        return rpc_err("IMAP_ERROR", e);
    }
    struct buf resp = {0};
    int rc = imap_cmd(&im, "LIST \"\" \"*\"", &resp);
    json_object *arr = json_object_new_array();
    if (rc == 0) imap_parse_list(resp.p ? resp.p : "", resp.len, arr);
    char e[400]; snprintf(e, sizeof(e), "%s", im.err);
    buf_free(&resp);
    imap_close(&im);
    json_object_put(acct);
    if (rc != 0) return rpc_err("IMAP_ERROR", e);
    return rpc_ok(arr);
}

static char *handle_pop3_messages_list(json_object *acct, const char *id, int limit)
{
    char errbuf[400] = "";
    struct pop3 po;
    if (pop3_login(&po, acct) != 0) {
        snprintf(errbuf, sizeof(errbuf), "%s", po.err);
        return rpc_err("POP3_ERROR", errbuf);
    }
    struct pop3_entry *es = NULL;
    int n = 0;
    if (pop3_fetch_entries(&po, &es, &n) != 0) {
        snprintf(errbuf, sizeof(errbuf), "%s", po.err);
        pop3_close_quiet(&po);
        return rpc_err("POP3_ERROR", errbuf);
    }
    json_object *arr = json_object_new_array();
    int start = n > limit ? n - limit : 0;
    int fail = 0;
    for (int i = n - 1; i >= start; i--) {
        json_object *o = pop3_header_json(&po, id, &es[i], errbuf, sizeof(errbuf));
        if (!o) { fail = 1; break; }
        json_object_object_add(o, "uid", json_object_new_int64(es[i].uid));
        json_object_object_add(o, "size", json_object_new_int64(es[i].size));
        json_object_object_add(o, "seen", json_object_new_boolean(maildir_seen_get(id, "INBOX", es[i].uid)));
        json_object_object_add(o, "folder", json_object_new_string("INBOX"));
        json_object_array_add(arr, o);
    }
    pop3_entries_free(es, n);
    pop3_close_quiet(&po);
    if (fail) {
        json_object_put(arr);
        return rpc_err("POP3_ERROR", errbuf[0] ? errbuf : "读取邮件列表失败");
    }
    return rpc_ok(arr);
}

static char *handle_messages_list(json_object *params)
{
    const char *id = jstr(params, "accountId", "");
    const char *folder = jstr(params, "folder", "INBOX");
    int limit = jint(params, "limit", 40);
    if (limit < 1) limit = 1;
    if (limit > 100) limit = 100;
    json_object *acct = find_account(id);
    if (!acct) return rpc_err("ACCOUNT_NOT_FOUND", "账号不存在");
    if (strcmp(account_protocol(acct), "pop3") == 0) {
        char *res = handle_pop3_messages_list(acct, id, limit);
        json_object_put(acct);
        return res;
    }
    struct imap im;
    if (imap_login(&im, acct) != 0) {
        char e[400]; snprintf(e, sizeof(e), "%s", im.err);
        json_object_put(acct);
        return rpc_err("IMAP_ERROR", e);
    }
    int rc = imap_select(&im, folder);
    json_object *arr = json_object_new_array();
    if (rc == 0) {
        struct buf resp = {0};
        rc = imap_cmd(&im, "UID SEARCH ALL", &resp);
        long uids[512];
        int nu = 0;
        if (rc == 0) {
            size_t pos = 0, len = resp.len;
            while (pos < len) {
                const char *nl = memchr(resp.p + pos, '\n', len - pos);
                size_t end = nl ? (size_t)(nl - resp.p) : len;
                const char *line = resp.p + pos;
                size_t llen = end - pos;
                pos = nl ? end + 1 : len;
                if (llen > 8 && strncasecmp(line, "* SEARCH", 8) == 0) {
                    const char *p = line + 8;
                    while (p < line + llen) {
                        while (p < line + llen && !isdigit((unsigned char)*p)) p++;
                        if (p >= line + llen) break;
                        long u = strtol(p, (char **)&p, 10);
                        if (nu < (int)G_N_ELEMENTS(uids)) uids[nu++] = u;
                        if (nu >= (int)G_N_ELEMENTS(uids)) break;
                    }
                }
            }
        }
        buf_free(&resp);
        if (rc == 0 && nu > 0) {
            int start = nu > limit ? nu - limit : 0;
            struct buf set = {0};
            for (int i = start; i < nu; i++) {
                if (i > start) buf_addc(&set, ',');
                buf_addf(&set, "%ld", uids[i]);
            }
            struct buf cmd = {0};
            buf_addf(&cmd, "UID FETCH %s (UID FLAGS RFC822.SIZE BODY.PEEK[HEADER.FIELDS (FROM TO SUBJECT DATE)])", set.p);
            struct buf fresp = {0};
            rc = imap_cmd(&im, cmd.p, &fresp);
            buf_free(&cmd);
            if (rc == 0) {
                struct fetch_msg msgs[128];
                int count = 0;
                parse_fetch_blocks(fresp.p ? fresp.p : "", fresp.len, msgs, 128, &count);
                for (int i = 0; i < count; i++) {
                    if (!msgs[i].uid || !msgs[i].headers) continue;
                    json_object *o = headers_to_json(msgs[i].headers, msgs[i].headers_len);
                    json_object_object_add(o, "uid", json_object_new_int64(msgs[i].uid));
                    json_object_object_add(o, "size", json_object_new_int64(msgs[i].size));
                    json_object_object_add(o, "seen", json_object_new_boolean(msgs[i].seen));
                    json_object_object_add(o, "folder", json_object_new_string(folder));
                    json_object_array_add(arr, o);
                }
            }
            buf_free(&fresp);
            buf_free(&set);
        }
    }
    char e[400]; snprintf(e, sizeof(e), "%s", im.err);
    imap_close(&im);
    json_object_put(acct);
    if (rc != 0) { json_object_put(arr); return rpc_err("IMAP_ERROR", e); }
    /* reverse order so latest message is first */
    json_object *rev = json_object_new_array();
    size_t n = json_object_array_length(arr);
    for (size_t i = n; i > 0; i--)
        json_object_array_add(rev, json_object_get(json_object_array_get_idx(arr, i - 1)));
    json_object_put(arr);
    return rpc_ok(rev);
}

static json_object *parsed_to_json(struct mail_parsed *p, long uid, const char *folder, int cached)
{
    json_object *o = json_object_new_object();
    json_object_object_add(o, "uid", json_object_new_int64(uid));
    json_object_object_add(o, "folder", json_object_new_string(folder));
    json_object_object_add(o, "text", json_object_new_string(p->text ? p->text : ""));
    json_object_object_add(o, "html", json_object_new_string(p->html ? p->html : ""));
    json_object_object_add(o, "cached", json_object_new_boolean(cached));
    json_object *atts = json_object_new_array();
    for (int i = 0; i < p->att_count; i++) {
        json_object *a = json_object_new_object();
        json_object_object_add(a, "index", json_object_new_int(i));
        json_object_object_add(a, "name", json_object_new_string(p->att[i].name));
        json_object_object_add(a, "mime", json_object_new_string(p->att[i].mime));
        json_object_object_add(a, "size", json_object_new_int64((int64_t)p->att[i].size));
        json_object_array_add(atts, a);
    }
    json_object_object_add(o, "attachments", atts);
    return o;
}

static char *message_get_parse_response(char *raw, size_t rawlen, long uid,
                                         const char *folder, int cached)
{
    struct mail_parsed parsed;
    parsed_init(&parsed);
    parse_mime_part(raw, rawlen, &parsed, 0);
    if (!parsed.text && parsed.html) {
        parsed.text = sanitize_html(parsed.html, strlen(parsed.html));
        parsed.text_len = strlen(parsed.text);
    }
    json_object *o = parsed_to_json(&parsed, uid, folder, cached);
    parsed_free(&parsed);
    free(raw);
    return rpc_ok(o);
}

static char *handle_message_get(json_object *params)
{
    const char *id = jstr(params, "accountId", "");
    const char *folder = jstr(params, "folder", "INBOX");
    long uid = jint(params, "uid", 0);
    if (uid <= 0) return rpc_err("INVALID_PARAMS", "uid is required");
    json_object *acct = find_account(id);
    if (!acct) return rpc_err("ACCOUNT_NOT_FOUND", "账号不存在");

    char *raw = NULL;
    size_t rawlen = 0;
    int cached = 0;
    char errbuf[400] = "";

    if (strcmp(account_protocol(acct), "pop3") == 0) {
        struct pop3 po;
        int login_ok = (pop3_login(&po, acct) == 0);
        json_object_put(acct);
        if (login_ok) {
            long num = 0;
            if (pop3_resolve_num(&po, uid, &num, NULL) == 0) {
                char cmd[64];
                snprintf(cmd, sizeof(cmd), "RETR %ld", num);
                struct buf full = {0};
                if (pop3_cmd_multi(&po, cmd, &full) == 0) {
                    rawlen = full.len;
                    raw = buf_detach(&full);
                    if (raw) maildir_store(id, "INBOX", uid, raw, rawlen);
                } else {
                    snprintf(errbuf, sizeof(errbuf), "%s", po.err);
                }
                buf_free(&full);
            } else {
                snprintf(errbuf, sizeof(errbuf), "%s", po.err);
            }
            pop3_close_quiet(&po);
        } else {
            snprintf(errbuf, sizeof(errbuf), "%s", po.err);
        }
        if (!raw) {
            raw = maildir_load(id, "INBOX", uid, &rawlen);
            if (!raw) {
                const char *msg = *errbuf ? errbuf : "未找到邮件内容";
                return rpc_err("POP3_ERROR", msg);
            }
            cached = 1;
        }
        return message_get_parse_response(raw, rawlen, uid, "INBOX", cached);
    }

    struct imap im;
    if (imap_login(&im, acct) == 0) {
        if (imap_select(&im, folder) == 0) {
            struct buf cmd = {0}, resp = {0};
            buf_addf(&cmd, "UID FETCH %ld (BODY.PEEK[])", uid);
            if (imap_cmd(&im, cmd.p, &resp) == 0) {
                struct fetch_msg msgs[8];
                int count = 0;
                parse_fetch_blocks(resp.p ? resp.p : "", resp.len, msgs, 8, &count);
                for (int i = 0; i < count; i++) {
                    if (msgs[i].raw && msgs[i].raw_len) {
                        raw = malloc(msgs[i].raw_len + 1);
                        if (raw) {
                            memcpy(raw, msgs[i].raw, msgs[i].raw_len);
                            raw[msgs[i].raw_len] = '\0';
                            rawlen = msgs[i].raw_len;
                        }
                        break;
                    }
                }
            }
            buf_free(&cmd); buf_free(&resp);
        }
        snprintf(errbuf, sizeof(errbuf), "%s", im.err);
        imap_close(&im);
    } else {
        snprintf(errbuf, sizeof(errbuf), "%s", im.err);
    }
    json_object_put(acct);

    if (!raw) {
        raw = maildir_load(id, folder, uid, &rawlen);
        if (!raw) {
            const char *msg = *errbuf ? errbuf : "未找到邮件内容";
            return rpc_err("IMAP_ERROR", msg);
        }
        cached = 1;
    } else {
        maildir_store(id, folder, uid, raw, rawlen);
    }
    return message_get_parse_response(raw, rawlen, uid, folder, cached);
}

static char *handle_set_flags(json_object *params)
{
    const char *id = jstr(params, "accountId", "");
    const char *folder = jstr(params, "folder", "INBOX");
    long uid = jint(params, "uid", 0);
    const char *flag = jstr(params, "flag", "\\Seen");
    int add = jbool(params, "add", TRUE);
    if (uid <= 0) return rpc_err("INVALID_PARAMS", "uid is required");
    if (strchr(flag, '\r') || strchr(flag, '\n') || strchr(flag, '(') || strchr(flag, ')'))
        return rpc_err("INVALID_PARAMS", "invalid flag");
    json_object *acct = find_account(id);
    if (!acct) return rpc_err("ACCOUNT_NOT_FOUND", "账号不存在");
    if (strcmp(account_protocol(acct), "pop3") == 0) {
        json_object_put(acct);
        if (strcmp(flag, "\\Seen") != 0)
            return rpc_err("INVALID_PARAMS", "POP3 仅支持本地已读标记");
        maildir_seen_set(id, "INBOX", uid, add ? 1 : 0);
        return rpc_ok(json_object_new_object());
    }
    struct imap im;
    if (imap_login(&im, acct) != 0) {
        char e[400]; snprintf(e, sizeof(e), "%s", im.err);
        json_object_put(acct);
        return rpc_err("IMAP_ERROR", e);
    }
    int rc = imap_select(&im, folder);
    if (rc == 0) {
        struct buf cmd = {0}, resp = {0};
        buf_addf(&cmd, "UID STORE %ld %sFLAGS.SILENT (%s)", uid, add ? "+" : "-", flag);
        rc = imap_cmd(&im, cmd.p, &resp);
        buf_free(&cmd); buf_free(&resp);
    }
    char e[400]; snprintf(e, sizeof(e), "%s", im.err);
    imap_close(&im);
    json_object_put(acct);
    if (rc != 0) return rpc_err("IMAP_ERROR", e);
    return rpc_ok(json_object_new_object());
}

static char *handle_delete_message(json_object *params)
{
    const char *id = jstr(params, "accountId", "");
    const char *folder = jstr(params, "folder", "INBOX");
    long uid = jint(params, "uid", 0);
    if (uid <= 0) return rpc_err("INVALID_PARAMS", "uid is required");
    json_object *acct = find_account(id);
    if (!acct) return rpc_err("ACCOUNT_NOT_FOUND", "账号不存在");
    if (strcmp(account_protocol(acct), "pop3") == 0) {
        struct pop3 po;
        char errbuf[400] = "";
        int login_ok = (pop3_login(&po, acct) == 0);
        json_object_put(acct);
        if (!login_ok) {
            snprintf(errbuf, sizeof(errbuf), "%s", po.err);
            return rpc_err("POP3_ERROR", errbuf);
        }
        long num = 0;
        int has_uidl = 0;
        int ok = pop3_resolve_num(&po, uid, &num, &has_uidl) == 0 &&
                 pop3_cmd_fmt(&po, "DELE %ld", num) == 0;
        if (!ok) snprintf(errbuf, sizeof(errbuf), "%s", po.err);
        if (ok && pop3_quit(&po) != 0) {
            snprintf(errbuf, sizeof(errbuf), "%s", po.err);
            ok = 0;
        } else if (!ok) {
            pop3_close_quiet(&po);
        }
        if (!ok) return rpc_err("POP3_ERROR", errbuf[0] ? errbuf : "删除邮件失败");
        if (!has_uidl) {
            /* Without UIDL, message numbers shift after deletion: drop numeric cache keys. */
            char *dir = maildir_folder_dir(id, "INBOX");
            char *idx = g_build_filename(dir, "index.json", NULL);
            char *flg = g_build_filename(dir, "flags.json", NULL);
            remove(idx);
            remove(flg);
            g_free(idx); g_free(flg); g_free(dir);
        }
        return rpc_ok(json_object_new_object());
    }
    struct imap im;
    if (imap_login(&im, acct) != 0) {
        char e[400]; snprintf(e, sizeof(e), "%s", im.err);
        json_object_put(acct);
        return rpc_err("IMAP_ERROR", e);
    }
    int rc = imap_select(&im, folder);
    if (rc == 0) {
        struct buf cmd = {0}, resp = {0};
        buf_addf(&cmd, "UID STORE %ld +FLAGS.SILENT (\\Deleted)", uid);
        rc = imap_cmd(&im, cmd.p, &resp);
        buf_free(&resp);
        if (rc == 0) rc = imap_cmd(&im, "EXPUNGE", &resp);
        buf_free(&cmd); buf_free(&resp);
    }
    char e[400]; snprintf(e, sizeof(e), "%s", im.err);
    imap_close(&im);
    json_object_put(acct);
    if (rc != 0) return rpc_err("IMAP_ERROR", e);
    return rpc_ok(json_object_new_object());
}

static char *handle_attachment_save(json_object *params)
{
    const char *id = jstr(params, "accountId", "");
    const char *folder = jstr(params, "folder", "INBOX");
    long uid = jint(params, "uid", 0);
    int index = jint(params, "index", -1);
    if (uid <= 0 || index < 0) return rpc_err("INVALID_PARAMS", "uid and index are required");
    char *raw = maildir_load(id, folder, uid, NULL);
    if (!raw) {
        /* fetch and cache */
        json_object *getp = json_object_new_object();
        json_object_object_add(getp, "accountId", json_object_new_string(id));
        json_object_object_add(getp, "folder", json_object_new_string(folder));
        json_object_object_add(getp, "uid", json_object_new_int64(uid));
        char *res = handle_message_get(getp);
        json_object_put(getp);
        int ok = res && strstr(res, "\"ok\":true") != NULL;
        free(res);
        if (!ok) return rpc_err("IMAP_ERROR", "无法读取邮件以保存附件");
        raw = maildir_load(id, folder, uid, NULL);
    }
    if (!raw) return rpc_err("NOT_FOUND", "本地没有该邮件的缓存");
    char *data = NULL, *name = NULL, *mime = NULL;
    size_t dlen = 0;
    int counter = 0;
    int rc = extract_attachment_walk(raw, strlen(raw), index, &counter, &data, &dlen, &name, &mime);
    free(raw);
    if (rc != 0 || !data) {
        free(name); free(mime);
        return rpc_err("NOT_FOUND", "附件不存在");
    }
    char *safe = g_strdup(name && *name ? name : "attachment.bin");
    char *slash = strrchr(safe, '/');
    if (slash) memmove(safe, slash + 1, strlen(slash + 1) + 1);
    for (char *p = safe; *p; p++) if (*p == '\r' || *p == '\n' || *p == '\\') *p = '_';
    char *dir = g_strdup_printf("%s/Downloads", g_get_home_dir());
    g_mkdir_with_parents(dir, 0755);
    char *path = g_build_filename(dir, safe, NULL);
    struct stat st;
    if (stat(path, &st) == 0) {
        for (int i = 1; i < 1000; i++) {
            g_free(path);
            char *fn = g_strdup_printf("%s.%d", safe, i);
            path = g_build_filename(dir, fn, NULL);
            g_free(fn);
            if (stat(path, &st) != 0) break;
        }
    }
    if (!g_file_set_contents(path, data, (gssize)dlen, NULL)) {
        g_free(path); g_free(dir); g_free(safe); free(data); free(name); free(mime);
        return rpc_err("IO_ERROR", "保存附件失败");
    }
    g_chmod(path, 0644);
    json_object *res = json_object_new_object();
    json_object_object_add(res, "path", json_object_new_string(path));
    json_object_object_add(res, "name", json_object_new_string(name ? name : ""));
    json_object_object_add(res, "mime", json_object_new_string(mime ? mime : ""));
    json_object_object_add(res, "size", json_object_new_int64((int64_t)dlen));
    g_free(path); g_free(dir); g_free(safe); free(data); free(name); free(mime);
    return rpc_ok(res);
}

static char *handle_send(json_object *params)
{
    const char *id = jstr(params, "accountId", "");
    json_object *acct = find_account(id);
    if (!acct) return rpc_err("ACCOUNT_NOT_FOUND", "账号不存在");
    char err[400] = "";
    char *result = smtp_send_message(acct, params, err, sizeof(err));
    json_object_put(acct);
    if (!result) return rpc_err("SMTP_ERROR", *err ? err : "发送失败");
    free(result);
    json_object *res = json_object_new_object();
    json_object_object_add(res, "sent", json_object_new_boolean(TRUE));
    return rpc_ok(res);
}

char *okde_mail_rpc(void *userdata, uint32_t surface_id, const char *method, const char *params_json)
{
    (void)userdata; (void)surface_id;
    if (!method || strncmp(method, "mail.", 5) != 0) return NULL;
    json_object *params = NULL;
    if (params_json && *params_json) {
        params = json_tokener_parse(params_json);
        if (params && !json_object_is_type(params, json_type_object)) {
            json_object_put(params); params = NULL;
        }
    }
    if (!params) params = json_object_new_object();
    char *res = NULL;
    if (strcmp(method, "mail.accounts.list") == 0 ||
        strcmp(method, "mail.accounts.save") == 0 ||
        strcmp(method, "mail.accounts.delete") == 0)
        res = handle_accounts(params, method);
    else if (strcmp(method, "mail.folders.list") == 0)
        res = handle_folders(params);
    else if (strcmp(method, "mail.messages.list") == 0)
        res = handle_messages_list(params);
    else if (strcmp(method, "mail.message.get") == 0)
        res = handle_message_get(params);
    else if (strcmp(method, "mail.message.setFlags") == 0)
        res = handle_set_flags(params);
    else if (strcmp(method, "mail.message.delete") == 0)
        res = handle_delete_message(params);
    else if (strcmp(method, "mail.attachment.save") == 0)
        res = handle_attachment_save(params);
    else if (strcmp(method, "mail.send") == 0)
        res = handle_send(params);
    else
        res = rpc_err("UNKNOWN_METHOD", "unknown mail method");
    json_object_put(params);
    return res;
}