#define _GNU_SOURCE
#include "okde_glib.h"
#include <fcntl.h>
#include <limits.h>
#include <pwd.h>
#include <sys/wait.h>

void *g_malloc(size_t n) { void *p = malloc(n ? n : 1); if (!p) abort(); return p; }
void *g_malloc0(size_t n) { void *p = calloc(1, n ? n : 1); if (!p) abort(); return p; }
void *g_realloc(void *p, size_t n) { void *q = realloc(p, n ? n : 1); if (!q) abort(); return q; }
void g_free(void *p) { free(p); }
char *g_strdup(const char *s) { if (!s) return NULL; char *r = strdup(s); if (!r) abort(); return r; }
char *g_strndup(const char *s, size_t n) { if (!s) return NULL; size_t l = strnlen(s, n); char *r = malloc(l + 1); if (!r) abort(); memcpy(r, s, l); r[l] = '\0'; return r; }

char *g_strdup_printf(const char *fmt, ...)
{
    va_list ap, ap2;
    va_start(ap, fmt); va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap); va_end(ap);
    if (n < 0) { va_end(ap2); return g_strdup(""); }
    char *buf = malloc((size_t)n + 1);
    if (!buf) abort();
    vsnprintf(buf, (size_t)n + 1, fmt, ap2); va_end(ap2);
    return buf;
}

gsize g_strlcpy(char *dst, const char *src, size_t size)
{
    if (!dst || !src) return 0;
    size_t len = strlen(src);
    if (size > 0) {
        size_t n = len < size - 1 ? len : size - 1;
        memcpy(dst, src, n);
        dst[n] = '\0';
    }
    return len;
}

char *g_strstrip(char *s)
{
    if (!s) return NULL;
    char *start = s;
    while (*start == ' ' || *start == '\t' || *start == '\n' || *start == '\r') start++;
    if (start != s) memmove(s, start, strlen(start) + 1);
    size_t len = strlen(s);
    while (len > 0 && (s[len-1] == ' ' || s[len-1] == '\t' || s[len-1] == '\n' || s[len-1] == '\r')) s[--len] = '\0';
    return s;
}

char **g_strsplit(const char *str, const char *delim, int max_tokens)
{
    if (!str) return NULL;
    char d = (delim && delim[0]) ? delim[0] : '\0';
    size_t cap = 8, n = 0;
    char **out = malloc(cap * sizeof(char *));
    if (!out) abort();
    const char *p = str;
    if (d == '\0') {
        out[n++] = g_strdup(str);
        out[n] = NULL;
        return out;
    }
    while (1) {
        if (n + 2 > cap) { cap *= 2; out = g_realloc(out, cap * sizeof(char *)); }
        const char *q = (max_tokens > 0 && n + 1 >= (size_t)max_tokens) ? NULL : strchr(p, d);
        if (!q) {
            out[n++] = g_strdup(p);
            break;
        }
        out[n++] = g_strndup(p, (size_t)(q - p));
        p = q + 1;
    }
    out[n] = NULL;
    return out;
}

void g_strfreev(char **strv)
{
    if (!strv) return;
    for (size_t i = 0; strv[i]; i++) free(strv[i]);
    free(strv);
}

guint g_strv_length(char **strv)
{
    guint n = 0;
    while (strv && strv[n]) n++;
    return n;
}

int g_ascii_strcasecmp(const char *a, const char *b) { return strcasecmp(a ? a : "", b ? b : ""); }
guint g_str_hash(gconstpointer p) { const unsigned char *s = p; guint h = 5381; while (s && *s) h = h * 33 + *s++; return h; }
gboolean g_str_equal(gconstpointer a, gconstpointer b) { return strcmp((const char *)(a ? a : ""), (const char *)(b ? b : "")) == 0; }
gboolean g_str_has_prefix(const char *s, const char *prefix) { return s && prefix && strncmp(s, prefix, strlen(prefix)) == 0; }
gboolean g_str_has_suffix(const char *s, const char *suffix) { if (!s || !suffix) return FALSE; size_t ls = strlen(s), lf = strlen(suffix); return ls >= lf && strcmp(s + ls - lf, suffix) == 0; }
const char *g_strerror(int errnum) { return strerror(errnum); }
int g_utf8_collate(const char *a, const char *b) { return strcmp(a ? a : "", b ? b : ""); }
void g_usleep(unsigned long usec) { usleep(usec); }

char *g_build_filename(const char *first, ...)
{
    size_t cap = 128, len = 0;
    char *out = malloc(cap);
    if (!out) abort();
    out[0] = '\0';
    va_list ap;
    va_start(ap, first);
    for (const char *part = first; part; part = va_arg(ap, const char *)) {
        if (!*part) continue;
        const char *p = part;
        if (len > 0 && out[len - 1] != '/') {
            if (len + 1 >= cap) { cap *= 2; out = g_realloc(out, cap); }
            out[len++] = '/';
        }
        while (*p == '/' && len > 0 && out[len - 1] == '/') p++;
        size_t l = strlen(p);
        while (len + l + 1 > cap) { cap *= 2; out = g_realloc(out, cap); }
        memcpy(out + len, p, l); len += l; out[len] = '\0';
    }
    va_end(ap);
    if (len == 0) { out[0] = '/'; out[1] = '\0'; }
    return out;
}

char *g_path_get_dirname(const char *path)
{
    if (!path || !*path) return g_strdup(".");
    size_t len = strlen(path);
    while (len > 1 && path[len - 1] == '/') len--;
    const char *slash = NULL;
    for (size_t i = len; i > 0; i--) if (path[i-1] == '/') { slash = path + i - 1; break; }
    if (!slash) return g_strdup(".");
    size_t n = (size_t)(slash - path);
    while (n > 1 && path[n-1] == '/') n--;
    if (n == 0) n = 1;
    return g_strndup(path, n);
}

char *g_path_get_basename(const char *path)
{
    if (!path || !*path) return g_strdup(".");
    size_t len = strlen(path);
    while (len > 1 && path[len - 1] == '/') len--;
    size_t start = 0;
    for (size_t i = len; i > 0; i--) if (path[i-1] == '/') { start = i; break; }
    return g_strndup(path + start, len - start);
}

char *g_canonicalize_filename(const char *path, const char *relative_to)
{
    if (!path || !*path) path = ".";
    char resolved[PATH_MAX];
    if (realpath(path, resolved)) return g_strdup(resolved);
    char cwd[PATH_MAX];
    if (path[0] == '/') {
        /* lexical clean */
        char *copy = g_strdup(path);
        char *parts[512]; int n = 0;
        char *save = NULL;
        for (char *tok = strtok_r(copy, "/", &save); tok; tok = strtok_r(NULL, "/", &save)) {
            if (strcmp(tok, ".") == 0) continue;
            if (strcmp(tok, "..") == 0) { if (n > 0) n--; continue; }
            if (n < 512) parts[n++] = tok;
        }
        size_t cap = 2; for (int i = 0; i < n; i++) cap += strlen(parts[i]) + 1;
        char *out = malloc(cap); if (!out) abort();
        size_t off = 0;
        if (n == 0) { strcpy(out, "/"); }
        else { for (int i = 0; i < n; i++) { out[off++] = '/'; size_t l = strlen(parts[i]); memcpy(out + off, parts[i], l); off += l; } out[off] = '\0'; }
        free(copy);
        return out;
    }
    if (relative_to && *relative_to) snprintf(cwd, sizeof(cwd), "%s", relative_to);
    else if (!getcwd(cwd, sizeof(cwd))) strcpy(cwd, "/");
    char *joined = g_strdup_printf("%s/%s", cwd, path);
    char *res = g_canonicalize_filename(joined, NULL);
    free(joined);
    return res;
}

int g_mkdir_with_parents(const char *path, int mode)
{
    if (!path || !*path) { errno = EINVAL; return -1; }
    char *copy = g_strdup(path);
    size_t len = strlen(copy);
    while (len > 1 && copy[len - 1] == '/') copy[--len] = '\0';
    for (char *p = copy + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(copy, (mode_t)mode) != 0 && errno != EEXIST) { free(copy); return -1; }
            *p = '/';
        }
    }
    int r = mkdir(copy, (mode_t)mode);
    int e = errno;
    free(copy);
    if (r != 0 && e != EEXIST) { errno = e; return -1; }
    return 0;
}

int g_lstat(const char *path, GStatBuf *st) { return lstat(path, st); }
int g_chmod(const char *path, int mode) { return chmod(path, (mode_t)mode); }
int g_unlink(const char *path) { return unlink(path); }
int g_rmdir(const char *path) { return rmdir(path); }

gboolean g_file_test(const char *path, int test)
{
    struct stat st;
    if (!path) return FALSE;
    if (test & G_FILE_TEST_EXISTS) {
        if (lstat(path, &st) != 0) return FALSE;
        return TRUE;
    }
    if (lstat(path, &st) != 0) return FALSE;
    if ((test & G_FILE_TEST_IS_REGULAR) && !S_ISREG(st.st_mode)) return FALSE;
    if ((test & G_FILE_TEST_IS_DIR) && !S_ISDIR(st.st_mode)) return FALSE;
    if ((test & G_FILE_TEST_IS_SYMLINK) && !S_ISLNK(st.st_mode)) return FALSE;
    if ((test & G_FILE_TEST_IS_EXECUTABLE) && !(st.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH))) return FALSE;
    return TRUE;
}

const char *g_getenv(const char *name) { return getenv(name); }
int g_setenv(const char *name, const char *value, int overwrite)
{
    if (!overwrite && getenv(name)) return 0;
    return setenv(name, value, 1);
}

const char *g_get_home_dir(void)
{
    const char *h = getenv("HOME");
    if (h && *h) return h;
    struct passwd *pw = getpwuid(getuid());
    return (pw && pw->pw_dir) ? pw->pw_dir : "/";
}

const char *g_get_user_config_dir(void)
{
    static char *cached = NULL;
    if (cached) return cached;
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) cached = g_strdup(xdg);
    else cached = g_build_filename(g_get_home_dir(), ".config", NULL);
    return cached;
}

const char *g_get_user_data_dir(void)
{
    static char *cached = NULL;
    if (cached) return cached;
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && *xdg) cached = g_strdup(xdg);
    else cached = g_build_filename(g_get_home_dir(), ".local", "share", NULL);
    return cached;
}

const char *const *g_get_system_data_dirs(void)
{
    static char **dirs = NULL;
    if (dirs) return (const char *const *)dirs;
    const char *env = getenv("XDG_DATA_DIRS");
    const char *spec = (env && *env) ? env : "/usr/local/share:/usr/share";
    int count = 1;
    for (const char *p = spec; *p; p++) if (*p == ':') count++;
    dirs = calloc((size_t)count + 1, sizeof(char *));
    if (!dirs) return NULL;
    int n = 0;
    const char *start = spec;
    for (const char *p = spec; ; p++) {
        if (*p == ':' || *p == '\0') {
            if (p > start) {
                size_t len = (size_t)(p - start);
                char *item = malloc(len + 1);
                if (item) {
                    memcpy(item, start, len);
                    item[len] = '\0';
                    dirs[n++] = item;
                }
            }
            if (*p == '\0') break;
            start = p + 1;
        }
    }
    dirs[n] = NULL;
    return (const char *const *)dirs;
}

void g_set_error(GError **err, int domain, int code, const char *format, ...)
{
    if (!err) return;
    GError *e = calloc(1, sizeof(*e));
    if (!e) return;
    e->code = code;
    va_list ap, ap2;
    va_start(ap, format); va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, format, ap); va_end(ap);
    e->message = malloc((size_t)(n > 0 ? n : 0) + 1);
    if (e->message) vsnprintf(e->message, (size_t)(n > 0 ? n : 0) + 1, format, ap2);
    va_end(ap2);
    *err = e;
    (void)domain;
}

void g_error_free(GError *err) { if (err) { free(err->message); free(err); } }
int g_file_error_from_errno(int errnum) { return errnum; }

gboolean g_file_get_contents(const char *path, char **contents, gsize *length, GError **err)
{
    if (contents) *contents = NULL;
    if (length) *length = 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (err) g_set_error(err, G_FILE_ERROR, errno, "%s", strerror(errno));
        return FALSE;
    }
    struct stat st;
    if (fstat(fd, &st) != 0) {
        int e = errno; close(fd);
        if (err) g_set_error(err, G_FILE_ERROR, e, "%s", strerror(e));
        return FALSE;
    }
    size_t cap = st.st_size > 0 ? (size_t)st.st_size : 4096;
    char *buf = malloc(cap + 1);
    if (!buf) { close(fd); if (err) g_set_error(err, G_FILE_ERROR, ENOMEM, "out of memory"); return FALSE; }
    size_t len = 0;
    while (1) {
        if (len == cap) { cap *= 2; char *nb = realloc(buf, cap + 1); if (!nb) { free(buf); close(fd); if (err) g_set_error(err, G_FILE_ERROR, ENOMEM, "out of memory"); return FALSE; } buf = nb; }
        ssize_t r = read(fd, buf + len, cap - len);
        if (r < 0) { if (errno == EINTR) continue; int e = errno; free(buf); close(fd); if (err) g_set_error(err, G_FILE_ERROR, e, "%s", strerror(e)); return FALSE; }
        if (r == 0) break;
        len += (size_t)r;
    }
    close(fd);
    buf[len] = '\0';
    if (contents) *contents = buf; else free(buf);
    if (length) *length = len;
    return TRUE;
}

gboolean g_file_set_contents(const char *path, const char *contents, gssize length, GError **err)
{
    if (length < 0) length = (gssize)strlen(contents);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        if (err) g_set_error(err, G_FILE_ERROR, errno, "%s", strerror(errno));
        return FALSE;
    }
    const char *p = contents;
    size_t left = (size_t)length;
    while (left > 0) {
        ssize_t w = write(fd, p, left);
        if (w < 0) { if (errno == EINTR) continue; int e = errno; close(fd); if (err) g_set_error(err, G_FILE_ERROR, e, "%s", strerror(e)); return FALSE; }
        p += w; left -= (size_t)w;
    }
    if (close(fd) != 0) { if (err) g_set_error(err, G_FILE_ERROR, errno, "%s", strerror(errno)); return FALSE; }
    return TRUE;
}

GFile *g_file_new_for_path(const char *path)
{
    GFile *f = calloc(1, sizeof(*f));
    if (f) f->path = g_strdup(path);
    return f;
}

void g_object_unref(gpointer obj)
{
    GFile *f = obj;
    if (!f) return;
    free(f->path);
    free(f);
}

gboolean g_file_copy(GFile *src, GFile *dst, int flags, void *progress_cb, void *progress_data, void *cancellable, GError **err)
{
    (void)flags; (void)progress_cb; (void)progress_data; (void)cancellable;
    if (!src || !dst) return FALSE;
    int in = open(src->path, O_RDONLY | O_CLOEXEC);
    if (in < 0) { if (err) g_set_error(err, G_FILE_ERROR, errno, "%s", strerror(errno)); return FALSE; }
    struct stat st;
    if (fstat(in, &st) != 0) { int e = errno; close(in); if (err) g_set_error(err, G_FILE_ERROR, e, "%s", strerror(e)); return FALSE; }
    int out = open(dst->path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, st.st_mode & 07777);
    if (out < 0) { int e = errno; close(in); if (err) g_set_error(err, G_FILE_ERROR, e, "%s", strerror(e)); return FALSE; }
    char buf[65536];
    ssize_t r;
    while ((r = read(in, buf, sizeof(buf))) != 0) {
        if (r < 0) { if (errno == EINTR) continue; int e = errno; close(in); close(out); if (err) g_set_error(err, G_FILE_ERROR, e, "%s", strerror(e)); return FALSE; }
        ssize_t off = 0;
        while (off < r) {
            ssize_t w = write(out, buf + off, (size_t)(r - off));
            if (w < 0) { if (errno == EINTR) continue; int e = errno; close(in); close(out); if (err) g_set_error(err, G_FILE_ERROR, e, "%s", strerror(e)); return FALSE; }
            off += w;
        }
    }
    close(in); close(out);
    return TRUE;
}

GDir *g_dir_open(const char *path, guint flags, GError **err)
{
    (void)flags;
    DIR *d = opendir(path);
    if (!d) {
        if (err) g_set_error(err, G_FILE_ERROR, errno, "%s", strerror(errno));
        return NULL;
    }
    GDir *gd = calloc(1, sizeof(*gd));
    if (!gd) { closedir(d); return NULL; }
    gd->dir = d;
    return gd;
}

const char *g_dir_read_name(GDir *dir)
{
    if (!dir || !dir->dir) return NULL;
    struct dirent *de;
    while ((de = readdir(dir->dir)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        return de->d_name;
    }
    return NULL;
}

void g_dir_close(GDir *dir)
{
    if (!dir) return;
    if (dir->dir) closedir(dir->dir);
    free(dir);
}

GString *g_string_new(const char *init)
{
    GString *s = calloc(1, sizeof(*s));
    if (!s) abort();
    s->alloc = 64;
    s->str = malloc(s->alloc);
    if (!s->str) abort();
    s->len = 0;
    s->str[0] = '\0';
    if (init) g_string_append(s, init);
    return s;
}

GString *g_string_append(GString *s, const char *val)
{
    if (!s || !val) return s;
    size_t l = strlen(val);
    if (s->len + l + 1 > s->alloc) {
        size_t na = s->alloc ? s->alloc * 2 : 64;
        while (na < s->len + l + 1) na *= 2;
        s->str = g_realloc(s->str, na);
        s->alloc = na;
    }
    memcpy(s->str + s->len, val, l);
    s->len += l;
    s->str[s->len] = '\0';
    return s;
}

GString *g_string_append_c(GString *s, char c)
{
    char tmp[2] = { c, '\0' };
    return g_string_append(s, tmp);
}

char *g_string_free(GString *s, gboolean free_segment)
{
    if (!s) return NULL;
    char *ret = free_segment ? NULL : s->str;
    if (free_segment) free(s->str);
    free(s);
    return ret;
}

GArray *g_array_new(gboolean zero_terminated, gboolean clear, guint element_size)
{
    GArray *a = calloc(1, sizeof(*a));
    if (!a) abort();
    a->elem_size = element_size;
    a->zero_terminated = zero_terminated;
    (void)clear;
    return a;
}

void g_array_append_vals(GArray *a, gconstpointer data, guint len)
{
    if (!a || !data || !len) return;
    guint needed = a->len + len + (a->zero_terminated ? 1 : 0);
    if (needed > a->cap) {
        guint nc = a->cap ? a->cap * 2 : 8;
        while (nc < needed) nc *= 2;
        a->data = g_realloc(a->data, (size_t)nc * a->elem_size);
        a->cap = nc;
    }
    memcpy(a->data + (size_t)a->len * a->elem_size, data, (size_t)len * a->elem_size);
    a->len += len;
    if (a->zero_terminated) memset(a->data + (size_t)a->len * a->elem_size, 0, a->elem_size);
}

void g_array_unref(GArray *a)
{
    if (!a) return;
    free(a->data);
    free(a);
}

GPtrArray *g_ptr_array_new_with_free_func(GDestroyNotify free_func)
{
    GPtrArray *a = calloc(1, sizeof(*a));
    if (!a) abort();
    a->free_func = free_func;
    return a;
}

void g_ptr_array_add(GPtrArray *a, gpointer data)
{
    if (!a) return;
    if (a->len == a->cap) {
        guint nc = a->cap ? a->cap * 2 : 8;
        a->pdata = g_realloc(a->pdata, (size_t)nc * sizeof(gpointer));
        a->cap = nc;
    }
    a->pdata[a->len++] = data;
}

void g_ptr_array_sort(GPtrArray *a, GCompareFunc cmp)
{
    if (!a || a->len < 2 || !cmp) return;
    qsort(a->pdata, a->len, sizeof(gpointer), cmp);
}

void g_ptr_array_unref(GPtrArray *a)
{
    if (!a) return;
    if (a->free_func) for (guint i = 0; i < a->len; i++) a->free_func(a->pdata[i]);
    free(a->pdata);
    free(a);
}

struct GHashNode {
    gpointer key;
    gpointer value;
    struct GHashNode *next;
};

GHashTable *g_hash_table_new_full(GHashFunc hash, GEqualFunc equal, GDestroyNotify key_destroy, GDestroyNotify value_destroy)
{
    GHashTable *ht = calloc(1, sizeof(*ht));
    if (!ht) abort();
    ht->hash = hash;
    ht->equal = equal;
    ht->key_destroy = key_destroy;
    ht->value_destroy = value_destroy;
    return ht;
}

void g_hash_table_replace(GHashTable *ht, gpointer key, gpointer value)
{
    if (!ht) return;
    for (struct GHashNode *n = ht->head; n; n = n->next) {
        gboolean eq = ht->equal ? ht->equal(n->key, key) : (n->key == key);
        if (eq) {
            if (ht->key_destroy) ht->key_destroy(n->key);
            if (ht->value_destroy) ht->value_destroy(n->value);
            n->key = key;
            n->value = value;
            return;
        }
    }
    struct GHashNode *n = calloc(1, sizeof(*n));
    if (!n) abort();
    n->key = key;
    n->value = value;
    n->next = ht->head;
    ht->head = n;
}

gboolean g_hash_table_add(GHashTable *ht, gpointer key)
{
    if (!ht) return FALSE;
    if (g_hash_table_contains(ht, key)) {
        if (ht->key_destroy) ht->key_destroy(key);
        return FALSE;
    }
    return g_hash_table_replace(ht, key, NULL), TRUE;
}

gpointer g_hash_table_lookup(GHashTable *ht, gconstpointer key)
{
    if (!ht) return NULL;
    for (struct GHashNode *n = ht->head; n; n = n->next) {
        gboolean eq = ht->equal ? ht->equal(n->key, key) : (n->key == key);
        if (eq) return n->value;
    }
    return NULL;
}

gboolean g_hash_table_contains(GHashTable *ht, gconstpointer key)
{
    if (!ht) return FALSE;
    for (struct GHashNode *n = ht->head; n; n = n->next) {
        gboolean eq = ht->equal ? ht->equal(n->key, key) : (n->key == key);
        if (eq) return TRUE;
    }
    return FALSE;
}

void g_hash_table_destroy(GHashTable *ht)
{
    if (!ht) return;
    struct GHashNode *n = ht->head;
    while (n) {
        struct GHashNode *next = n->next;
        if (ht->key_destroy) ht->key_destroy(n->key);
        if (ht->value_destroy) ht->value_destroy(n->value);
        free(n);
        n = next;
    }
    free(ht);
}

GDateTime *g_date_time_new_now_local(void)
{
    GDateTime *dt = calloc(1, sizeof(*dt));
    if (!dt) return NULL;
    dt->t = time(NULL);
    localtime_r(&dt->t, &dt->tm);
    return dt;
}

char *g_date_time_format(GDateTime *dt, const char *format)
{
    if (!dt || !format) return g_strdup("");
    char buf[256];
    size_t n = strftime(buf, sizeof(buf), format, &dt->tm);
    buf[n] = '\0';
    return g_strdup(buf);
}

void g_date_time_unref(GDateTime *dt) { free(dt); }

static int b64val(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

char *g_base64_encode(const guchar *data, gsize len)
{
    static const char tab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t out_len = ((len + 2) / 3) * 4;
    char *out = malloc(out_len + 1);
    if (!out) abort();
    size_t i = 0, o = 0;
    while (i < len) {
        uint32_t v = (uint32_t)data[i++] << 16;
        int have = 1;
        if (i < len) { v |= (uint32_t)data[i++] << 8; have++; }
        if (i < len) { v |= data[i++]; have++; }
        out[o++] = tab[(v >> 18) & 63];
        out[o++] = tab[(v >> 12) & 63];
        out[o++] = have >= 2 ? tab[(v >> 6) & 63] : '=';
        out[o++] = have >= 3 ? tab[v & 63] : '=';
    }
    out[o] = '\0';
    return out;
}

guchar *g_base64_decode(const char *text, gsize *out_len)
{
    if (out_len) *out_len = 0;
    if (!text) return NULL;
    size_t cap = strlen(text) / 4 * 3 + 4;
    guchar *out = malloc(cap + 1);
    if (!out) abort();
    size_t len = 0;
    int vals[4], nv = 0;
    for (const char *p = text; *p; p++) {
        if (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') continue;
        if (*p == '=') { vals[nv++] = -2; }
        else {
            int v = b64val(*p);
            if (v < 0) continue;
            vals[nv++] = v;
        }
        if (nv == 4) {
            if (vals[0] >= 0 && vals[1] >= 0) {
                out[len++] = (guchar)((vals[0] << 2) | (vals[1] >> 4));
                if (vals[2] >= 0) {
                    out[len++] = (guchar)(((vals[1] & 15) << 4) | (vals[2] >> 2));
                    if (vals[3] >= 0) out[len++] = (guchar)(((vals[2] & 3) << 6) | vals[3]);
                }
            }
            nv = 0;
        }
    }
    out[len] = '\0';
    if (out_len) *out_len = len;
    return out;
}

gboolean g_shell_parse_argv(const char *line, gint *argcp, char ***argvp, GError **err)
{
    if (!line) {
        if (err) g_set_error(err, G_FILE_ERROR, EINVAL, "empty command line");
        return FALSE;
    }
    size_t cap = 8, n = 0;
    char **argv = malloc(cap * sizeof(char *));
    if (!argv) abort();
    GString *cur = g_string_new(NULL);
    int in_token = 0;
    const char *p = line;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\n') p++;
        if (!*p) break;
        g_string_free(cur, TRUE);
        cur = g_string_new(NULL);
        in_token = 1;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n') {
            if (*p == '\'') {
                p++;
                while (*p && *p != '\'') g_string_append_c(cur, *p++);
                if (*p != '\'') { g_string_free(cur, TRUE); g_strfreev(argv); if (err) g_set_error(err, G_FILE_ERROR, EINVAL, "unmatched single quote"); return FALSE; }
                p++;
            } else if (*p == '"') {
                p++;
                while (*p && *p != '"') {
                    if (*p == '\\' && p[1]) { p++; g_string_append_c(cur, *p++); }
                    else g_string_append_c(cur, *p++);
                }
                if (*p != '"') { g_string_free(cur, TRUE); g_strfreev(argv); if (err) g_set_error(err, G_FILE_ERROR, EINVAL, "unmatched double quote"); return FALSE; }
                p++;
            } else if (*p == '\\' && p[1]) {
                p++;
                g_string_append_c(cur, *p++);
            } else {
                g_string_append_c(cur, *p++);
            }
        }
        if (in_token) {
            if (n + 2 > cap) { cap *= 2; argv = realloc(argv, cap * sizeof(char *)); if (!argv) abort(); }
            argv[n++] = g_strdup(cur->str);
        }
    }
    g_string_free(cur, TRUE);
    argv[n] = NULL;
    if (n == 0) {
        free(argv);
        if (err) g_set_error(err, G_FILE_ERROR, EINVAL, "empty command line");
        return FALSE;
    }
    if (argcp) *argcp = (gint)n;
    if (argvp) *argvp = argv; else g_strfreev(argv);
    return TRUE;
}

gboolean g_spawn_async(const char *working_dir, char **argv, char **envp, int flags,
                       void *child_setup, void *user_data, GPid *child_pid, GError **err)
{
    (void)child_setup; (void)user_data;
    pid_t pid = fork();
    if (pid < 0) {
        if (err) g_set_error(err, G_FILE_ERROR, errno, "%s", strerror(errno));
        return FALSE;
    }
    if (pid == 0) {
        if (working_dir && chdir(working_dir) != 0) _exit(127);
        if (envp) {
            /* Replace environment when explicitly supplied. */
            extern char **environ;
            char **copy = envp;
            int n = 0; while (copy && copy[n]) n++;
            char **nenv = calloc((size_t)n + 1, sizeof(char *));
            for (int i = 0; i < n; i++) nenv[i] = copy[i];
            environ = nenv;
        }
        if (flags & G_SPAWN_SEARCH_PATH) {
            execvp(argv[0], argv);
        } else {
            execv(argv[0], argv);
        }
        _exit(127);
    }
    if (child_pid) *child_pid = (GPid)pid;
    return TRUE;
}

GThread *g_thread_new(const char *name, GThreadFunc func, gpointer data)
{
    (void)name;
    GThread *t = calloc(1, sizeof(*t));
    if (!t) abort();
    if (pthread_create(&t->thread, NULL, func, data) != 0) {
        free(t);
        return NULL;
    }
    return t;
}

void g_thread_unref(GThread *thread)
{
    if (!thread) return;
    pthread_detach(thread->thread);
    free(thread);
}
