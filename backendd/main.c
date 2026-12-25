/*
 * ok-de-backendd: common C backend exposing Unix-socket JSON-RPC + events.
 * No HTTP, no Python runtime, no GTK.
 */
#define _GNU_SOURCE
#include "../common/okde_glib.h"
#include "../common/okde_json.h"
#include <pty.h>
#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <pty.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <linux/cdrom.h>
#include <X11/Xlib.h>

#include "../common/okde_rpc.h"

static volatile sig_atomic_t g_running = 1;

static void on_signal(int sig)
{
    (void)sig;
    g_running = 0;
}

static char *g_socket_path = NULL;
static char *g_wm_socket_path = NULL;
static char *g_ui_dir = NULL;

/* ------------------------------------------------------------------ */
/* Connected clients and event broadcast                              */
/* ------------------------------------------------------------------ */

struct client {
    int fd;
    pthread_mutex_t wlock;
    struct client *next;
};

static struct client *g_clients = NULL;
static pthread_mutex_t g_clients_mu = PTHREAD_MUTEX_INITIALIZER;

static void broadcast_event(const char *event, json_object *params)
{
    json_object *ev = json_object_new_object();
    json_object_object_add(ev, "event", json_object_new_string(event));
    json_object_object_add(ev, "params", params ? params : json_object_new_object());
    const char *text = json_object_to_json_string_ext(ev, JSON_C_TO_STRING_PLAIN);
    size_t len = strlen(text);

    pthread_mutex_lock(&g_clients_mu);
    for (struct client *c = g_clients; c; c = c->next) {
        pthread_mutex_lock(&c->wlock);
        okde_write_frame(c->fd, text, len);
        pthread_mutex_unlock(&c->wlock);
    }
    pthread_mutex_unlock(&g_clients_mu);
    json_object_put(ev);
}

/* ------------------------------------------------------------------ */
/* Small helpers                                                      */
/* ------------------------------------------------------------------ */

static const char *param_str(json_object *p, const char *key)
{
    json_object *v = NULL;
    if (!p || !json_object_object_get_ex(p, key, &v) || !v) return NULL;
    if (!json_object_is_type(v, json_type_string)) return NULL;
    return json_object_get_string(v);
}

static int param_int(json_object *p, const char *key, int fallback)
{
    json_object *v = NULL;
    if (!p || !json_object_object_get_ex(p, key, &v) || !v) return fallback;
    return json_object_get_int(v);
}

static gboolean param_bool(json_object *p, const char *key, gboolean fallback)
{
    json_object *v = NULL;
    if (!p || !json_object_object_get_ex(p, key, &v) || !v) return fallback;
    return json_object_get_boolean(v);
}

static void set_error(char **code, char **msg, const char *c, const char *m)
{
    if (code) *code = g_strdup(c);
    if (msg) *msg = g_strdup(m);
}

/* ------------------------------------------------------------------ */
/* wmhelper RPC client                                                */
/* ------------------------------------------------------------------ */

static json_object *wm_call(const char *method, json_object *params,
                            char **err_code, char **err_msg)
{
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        set_error(err_code, err_msg, "WM_UNAVAILABLE", strerror(errno));
        return NULL;
    }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, g_wm_socket_path, sizeof(addr.sun_path) - 1);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        set_error(err_code, err_msg, "WM_UNAVAILABLE", strerror(errno));
        close(fd);
        return NULL;
    }

    json_object *req = json_object_new_object();
    json_object_object_add(req, "id", json_object_new_int(1));
    json_object_object_add(req, "method", json_object_new_string(method));
    json_object_object_add(req, "params", params ? json_object_get(params) : json_object_new_object());
    const char *text = json_object_to_json_string_ext(req, JSON_C_TO_STRING_PLAIN);
    int w = okde_write_frame(fd, text, strlen(text));
    json_object_put(req);
    if (w != 0) {
        set_error(err_code, err_msg, "WM_IO", "failed to write wmhelper request");
        close(fd);
        return NULL;
    }

    char *frame = NULL;
    size_t len = 0;
    if (okde_read_frame(fd, &frame, &len) != 0) {
        set_error(err_code, err_msg, "WM_IO", "failed to read wmhelper response");
        close(fd);
        return NULL;
    }
    close(fd);
    json_object *resp = json_tokener_parse(frame);
    free(frame);
    if (!resp || !json_object_is_type(resp, json_type_object)) {
        if (resp) json_object_put(resp);
        set_error(err_code, err_msg, "WM_PROTOCOL", "invalid wmhelper response");
        return NULL;
    }
    json_object *errobj = NULL;
    if (json_object_object_get_ex(resp, "error", &errobj) && errobj) {
        json_object *c = NULL, *m = NULL;
        json_object_object_get_ex(errobj, "code", &c);
        json_object_object_get_ex(errobj, "message", &m);
        set_error(err_code, err_msg,
                  c ? json_object_get_string(c) : "WM_ERROR",
                  m ? json_object_get_string(m) : "wmhelper error");
        json_object_put(resp);
        return NULL;
    }
    json_object *result = NULL;
    if (json_object_object_get_ex(resp, "result", &result) && result)
        result = json_object_get(result);
    else
        result = json_object_new_object();
    json_object_put(resp);
    return result;
}

/* ------------------------------------------------------------------ */
/* Settings                                                           */
/* ------------------------------------------------------------------ */

static char *settings_path(void)
{
    return g_build_filename(g_get_user_config_dir(), "ok-de", "settings.json", NULL);
}

static json_object *settings_defaults(void)
{
    json_object *o = json_object_new_object();
    json_object_object_add(o, "theme", json_object_new_string("redflag-classic"));
    json_object_object_add(o, "wallpaper", json_object_new_string(""));
    json_object *clock = json_object_new_object();
    json_object_object_add(clock, "format", json_object_new_string("24h"));
    json_object_object_add(o, "clock", clock);
    json_object *date = json_object_new_object();
    json_object_object_add(date, "format", json_object_new_string("YYYY-MM-DD"));
    json_object_object_add(o, "date", date);
    json_object *panel = json_object_new_object();
    json_object_object_add(panel, "height", json_object_new_int(34));
    json_object_object_add(panel, "position", json_object_new_string("bottom"));
    json_object_object_add(panel, "showClock", json_object_new_boolean(TRUE));
    json_object_object_add(panel, "showTasks", json_object_new_boolean(TRUE));
    json_object_object_add(o, "panel", panel);
    json_object *desktop = json_object_new_object();
    json_object_object_add(desktop, "iconSize", json_object_new_int(56));
    json_object_object_add(desktop, "showIcons", json_object_new_boolean(TRUE));
    json_object_object_add(desktop, "iconPositions", json_object_new_object());
    json_object_object_add(o, "desktop", desktop);
    json_object *defaults = json_object_new_object();
    json_object_object_add(defaults, "editor", json_object_new_string("ok-de-editor"));
    json_object_object_add(defaults, "browser", json_object_new_string("ok-de-browser"));
    json_object_object_add(defaults, "calendar", json_object_new_string("ok-de-calendar"));
    json_object_object_add(defaults, "video", json_object_new_string("ok-de-video"));
    json_object_object_add(defaults, "music", json_object_new_string("ok-de-music"));
    json_object_object_add(defaults, "mail", json_object_new_string("ok-de-mail"));
    json_object_object_add(o, "defaults", defaults);
    return o;
}

static void merge_json(json_object *dst, json_object *src)
{
    if (!dst || !src || !json_object_is_type(src, json_type_object)) return;
    size_t n = json_object_object_length(src);
    for (size_t i = 0; i < n; i++) {
        json_object *val = NULL;
        const char *key = json_object_object_get_at(src, i, &val);
        if (!key) continue;
        json_object *old = NULL;
        if (json_object_is_type(val, json_type_object) &&
            json_object_object_get_ex(dst, key, &old) && old &&
            json_object_is_type(old, json_type_object)) {
            merge_json(old, val);
        } else {
            json_object_object_add(dst, key, json_object_get(val));
        }
    }
}

static json_object *load_settings(void)
{
    json_object *o = settings_defaults();
    char *path = settings_path();
    char *contents = NULL;
    if (g_file_get_contents(path, &contents, NULL, NULL)) {
        json_object *disk = json_tokener_parse(contents);
        if (disk && json_object_is_type(disk, json_type_object))
            merge_json(o, disk);
        if (disk) json_object_put(disk);
        g_free(contents);
    }
    g_free(path);
    return o;
}

static gboolean save_settings(json_object *o)
{
    char *path = settings_path();
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    const char *text = json_object_to_json_string_ext(o, JSON_C_TO_STRING_PRETTY | JSON_C_TO_STRING_SPACED);
    gboolean ok = (g_file_set_contents(path, text, -1, NULL) != FALSE);
    if (ok) g_chmod(path, 0600);
    g_free(path);
    return ok;
}

static gboolean setting_value_valid(const char *key, json_object *value,
                                    char **err_code, char **err_msg)
{
    if (!key || !value) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "key and value are required");
        return FALSE;
    }
    if (strcmp(key, "theme") == 0) {
        if (!json_object_is_type(value, json_type_string)) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "theme must be a string");
            return FALSE;
        }
        const char *v = json_object_get_string(value);
        if (strcmp(v, "redflag-classic") != 0 && strcmp(v, "classic-blue") != 0) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "unknown theme");
            return FALSE;
        }
        return TRUE;
    }
    if (strcmp(key, "wallpaper") == 0) {
        if (!json_object_is_type(value, json_type_string)) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "wallpaper must be a string");
            return FALSE;
        }
        const char *v = json_object_get_string(value);
        if (strlen(v) > 4000) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "wallpaper path is too long");
            return FALSE;
        }
        for (const unsigned char *p = (const unsigned char *)v; *p; p++) {
            if (*p < 0x20 || *p == 0x7f) {
                set_error(err_code, err_msg, "INVALID_PARAMS", "wallpaper path contains control characters");
                return FALSE;
            }
        }
        if (*v) {
            if (v[0] != '/' || !g_file_test(v, G_FILE_TEST_IS_REGULAR)) {
                set_error(err_code, err_msg, "INVALID_PARAMS", "wallpaper must be an existing absolute file path");
                return FALSE;
            }
        }
        return TRUE;
    }
    if (strcmp(key, "panel.height") == 0) {
        if (!json_object_is_type(value, json_type_int)) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "panel.height must be an integer");
            return FALSE;
        }
        int v = json_object_get_int(value);
        if (v < 20 || v > 120) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "panel.height must be between 20 and 120");
            return FALSE;
        }
        return TRUE;
    }
    if (strcmp(key, "panel.position") == 0) {
        if (!json_object_is_type(value, json_type_string)) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "panel.position must be a string");
            return FALSE;
        }
        const char *v = json_object_get_string(value);
        if (strcmp(v, "top") != 0 && strcmp(v, "bottom") != 0) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "panel.position must be top or bottom");
            return FALSE;
        }
        return TRUE;
    }
    if (strcmp(key, "desktop.iconSize") == 0) {
        if (!json_object_is_type(value, json_type_int)) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "desktop.iconSize must be an integer");
            return FALSE;
        }
        int v = json_object_get_int(value);
        if (v < 24 || v > 128) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "desktop.iconSize must be between 24 and 128");
            return FALSE;
        }
        return TRUE;
    }
    if (strcmp(key, "desktop.showIcons") == 0) {
        if (!json_object_is_type(value, json_type_boolean)) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "desktop.showIcons must be a boolean");
            return FALSE;
        }
        return TRUE;
    }
    if (strcmp(key, "clock.format") == 0) {
        if (!json_object_is_type(value, json_type_string)) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "clock.format must be a string");
            return FALSE;
        }
        const char *v = json_object_get_string(value);
        if (strcmp(v, "24h") != 0 && strcmp(v, "12h") != 0) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "clock.format must be 24h or 12h");
            return FALSE;
        }
        return TRUE;
    }
    if (strcmp(key, "date.format") == 0) {
        if (!json_object_is_type(value, json_type_string)) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "date.format must be a string");
            return FALSE;
        }
        const char *v = json_object_get_string(value);
        if (strcmp(v, "YYYY-MM-DD") != 0 && strcmp(v, "YYYY/MM/DD") != 0 &&
            strcmp(v, "MM-DD") != 0) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "unknown date.format");
            return FALSE;
        }
        return TRUE;
    }
    if (strcmp(key, "panel.showClock") == 0 || strcmp(key, "panel.showTasks") == 0) {
        if (!json_object_is_type(value, json_type_boolean)) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "panel switches must be booleans");
            return FALSE;
        }
        return TRUE;
    }
    if (g_str_has_prefix(key, "defaults.")) {
        if (!json_object_is_type(value, json_type_string)) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "default application id must be a string");
            return FALSE;
        }
        const char *v = json_object_get_string(value);
        if (strlen(v) > 200 || strchr(v, '/') != NULL) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "invalid default application id");
            return FALSE;
        }
        return TRUE;
    }
    set_error(err_code, err_msg, "INVALID_PARAMS", "unknown settings key");
    return FALSE;
}

static json_object *settings_schema(void)
{
    json_object *arr = json_object_new_array();
    struct {
        const char *key, *type, *label;
    } defs[] = {
        {"theme", "string", "界面主题"},
        {"wallpaper", "string", "壁纸路径"},
        {"panel.height", "int", "任务栏高度"},
        {"panel.position", "string", "任务栏位置"},
        {"desktop.iconSize", "int", "桌面图标尺寸"},
        {"desktop.showIcons", "bool", "显示桌面图标"},
        {"panel.showClock", "bool", "显示时钟"},
        {"panel.showTasks", "bool", "显示任务栏窗口"},
        {"clock.format", "string", "时间格式"},
        {"date.format", "string", "日期格式"},
        {"defaults.editor", "string", "默认文本编辑器"},
        {"defaults.browser", "string", "默认浏览器"},
        {"defaults.calendar", "string", "默认日历"},
        {"defaults.video", "string", "默认视频播放器"},
        {"defaults.music", "string", "默认音乐播放器"},
        {"defaults.mail", "string", "默认邮件客户端"}
    };
    json_object *defaults = settings_defaults();
    for (size_t i = 0; i < G_N_ELEMENTS(defs); i++) {
        json_object *item = json_object_new_object();
        json_object_object_add(item, "key", json_object_new_string(defs[i].key));
        json_object_object_add(item, "type", json_object_new_string(defs[i].type));
        json_object_object_add(item, "label", json_object_new_string(defs[i].label));
        char **parts = g_strsplit(defs[i].key, ".", -1);
        json_object *cur = defaults;
        for (int j = 0; parts[j]; j++) {
            json_object *next = NULL;
            if (json_object_object_get_ex(cur, parts[j], &next) && next) cur = next;
            else { cur = NULL; break; }
        }
        if (cur) json_object_object_add(item, "default", json_object_get(cur));
        g_strfreev(parts);
        json_object_array_add(arr, item);
    }
    json_object_put(defaults);
    return arr;
}

/* ------------------------------------------------------------------ */
/* Desktop entries / apps                                             */
/* ------------------------------------------------------------------ */

struct desktop_entry {
    char *id;
    char *name;
    char *exec;
    char *icon;
    char *comment;
    char *categories;
    char *path;
    gboolean terminal;
};

static void desktop_entry_free(struct desktop_entry *e)
{
    if (!e) return;
    g_free(e->id);
    g_free(e->name);
    g_free(e->exec);
    g_free(e->icon);
    g_free(e->comment);
    g_free(e->categories);
    g_free(e->path);
    g_free(e);
}

static char *trim_dup(const char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) len--;
    return g_strndup(s, len);
}

static struct desktop_entry *load_desktop_entry(const char *path, const char *id)
{
    char *contents = NULL;
    if (!g_file_get_contents(path, &contents, NULL, NULL)) return NULL;
    GHashTable *kv = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    gboolean in_section = FALSE;
    char **lines = g_strsplit(contents, "\n", -1);
    for (int i = 0; lines[i]; i++) {
        char *line = lines[i];
        char *t = trim_dup(line);
        if (*t == '#' || *t == '\0') { g_free(t); continue; }
        if (*t == '[') {
            in_section = (strcmp(t, "[Desktop Entry]") == 0);
            g_free(t);
            continue;
        }
        if (!in_section) { g_free(t); continue; }
        char *eq = strchr(t, '=');
        if (eq) {
            *eq = '\0';
            char *key = trim_dup(t);
            char *val = trim_dup(eq + 1);
            g_hash_table_replace(kv, key, val);
        }
        g_free(t);
    }
    g_strfreev(lines);
    g_free(contents);

    const char *hidden = g_hash_table_lookup(kv, "Hidden");
    const char *nodisplay = g_hash_table_lookup(kv, "NoDisplay");
    const char *type = g_hash_table_lookup(kv, "Type");
    if ((hidden && g_ascii_strcasecmp(hidden, "true") == 0) ||
        (nodisplay && g_ascii_strcasecmp(nodisplay, "true") == 0) ||
        (type && strcmp(type, "Application") != 0)) {
        g_hash_table_destroy(kv);
        return NULL;
    }
    const char *name = g_hash_table_lookup(kv, "Name");
    const char *exec = g_hash_table_lookup(kv, "Exec");
    if (!name || !exec) {
        g_hash_table_destroy(kv);
        return NULL;
    }
    struct desktop_entry *e = g_new0(struct desktop_entry, 1);
    e->id = g_strdup(id);
    e->name = g_strdup(name);
    e->exec = g_strdup(exec);
    e->icon = g_strdup(g_hash_table_lookup(kv, "Icon") ? (const char *)g_hash_table_lookup(kv, "Icon") : "");
    e->comment = g_strdup(g_hash_table_lookup(kv, "Comment") ? (const char *)g_hash_table_lookup(kv, "Comment") : "");
    e->categories = g_strdup(g_hash_table_lookup(kv, "Categories") ? (const char *)g_hash_table_lookup(kv, "Categories") : "");
    e->path = g_strdup(path);
    e->terminal = (g_hash_table_lookup(kv, "Terminal") &&
                   g_ascii_strcasecmp(g_hash_table_lookup(kv, "Terminal"), "true") == 0);
    g_hash_table_destroy(kv);
    return e;
}

static GPtrArray *scan_desktop_entries(void)
{
    GPtrArray *entries = g_ptr_array_new_with_free_func((GDestroyNotify)desktop_entry_free);
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);

    GPtrArray *dirs = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(dirs, g_build_filename(g_get_user_data_dir(), "applications", NULL));
    const char *const *sys = g_get_system_data_dirs();
    for (int i = 0; sys && sys[i]; i++)
        g_ptr_array_add(dirs, g_build_filename(sys[i], "applications", NULL));
    g_ptr_array_add(dirs, g_strdup("/usr/share/applications"));

    for (guint i = 0; i < dirs->len; i++) {
        const char *dirpath = g_ptr_array_index(dirs, i);
        GDir *d = g_dir_open(dirpath, 0, NULL);
        if (!d) continue;
        const char *name;
        while ((name = g_dir_read_name(d)) != NULL) {
            if (!g_str_has_suffix(name, ".desktop")) continue;
            char *id = g_strndup(name, strlen(name) - strlen(".desktop"));
            if (g_hash_table_contains(seen, id)) {
                g_free(id);
                continue;
            }
            char *path = g_build_filename(dirpath, name, NULL);
            struct desktop_entry *e = load_desktop_entry(path, id);
            if (e) {
                g_hash_table_add(seen, g_strdup(id));
                g_ptr_array_add(entries, e);
            }
            g_free(id);
            g_free(path);
        }
        g_dir_close(d);
    }
    g_ptr_array_unref(dirs);
    g_hash_table_destroy(seen);
    return entries;
}

static gint desktop_entry_cmp(gconstpointer a, gconstpointer b)
{
    const struct desktop_entry *ea = *(const struct desktop_entry *const *)a;
    const struct desktop_entry *eb = *(const struct desktop_entry *const *)b;
    return g_utf8_collate(ea->name, eb->name);
}

static json_object *apps_list(void)
{
    GPtrArray *entries = scan_desktop_entries();
    g_ptr_array_sort(entries, desktop_entry_cmp);
    json_object *arr = json_object_new_array();
    for (guint i = 0; i < entries->len; i++) {
        struct desktop_entry *e = g_ptr_array_index(entries, i);
        json_object *o = json_object_new_object();
        json_object_object_add(o, "id", json_object_new_string(e->id));
        json_object_object_add(o, "name", json_object_new_string(e->name));
        json_object_object_add(o, "icon", json_object_new_string(e->icon));
        json_object_object_add(o, "comment", json_object_new_string(e->comment));
        json_object_object_add(o, "categories", json_object_new_string(e->categories));
        json_object_object_add(o, "terminal", json_object_new_boolean(e->terminal));
        json_object_object_add(o, "path", json_object_new_string(e->path));
        json_object_array_add(arr, o);
    }
    g_ptr_array_unref(entries);
    return arr;
}

static char *expand_exec_arg(const char *arg, const char *name, const char *desktop_path)
{
    GString *out = g_string_new(NULL);
    for (const char *p = arg; *p; p++) {
        if (*p != '%') {
            g_string_append_c(out, *p);
            continue;
        }
        p++;
        if (!*p) break;
        switch (*p) {
        case '%': g_string_append_c(out, '%'); break;
        case 'c': g_string_append(out, name ? name : ""); break;
        case 'k': g_string_append(out, desktop_path ? desktop_path : ""); break;
        case 'i': break;
        default: break;
        }
    }
    return g_string_free(out, FALSE);
}

static json_object *apps_launch(json_object *params, char **err_code, char **err_msg)
{
    const char *id = param_str(params, "id");
    if (!id || !*id) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "app id is required");
        return NULL;
    }
    GPtrArray *entries = scan_desktop_entries();
    struct desktop_entry *target = NULL;
    for (guint i = 0; i < entries->len; i++) {
        struct desktop_entry *e = g_ptr_array_index(entries, i);
        if (strcmp(e->id, id) == 0) {
            target = g_new(struct desktop_entry, 1);
            target->id = g_strdup(e->id);
            target->name = g_strdup(e->name);
            target->exec = g_strdup(e->exec);
            target->icon = g_strdup(e->icon);
            target->comment = g_strdup(e->comment);
            target->categories = g_strdup(e->categories);
            target->path = g_strdup(e->path);
            target->terminal = e->terminal;
            break;
        }
    }
    g_ptr_array_unref(entries);
    if (!target) {
        set_error(err_code, err_msg, "NOT_FOUND", "app not found");
        return NULL;
    }
    if (target->terminal) {
        set_error(err_code, err_msg, "TERMINAL_APP", "Terminal=true entries are not supported yet");
        desktop_entry_free(target);
        return NULL;
    }

    int argc = 0;
    char **argv = NULL;
    GError *err = NULL;
    if (!g_shell_parse_argv(target->exec, &argc, &argv, &err)) {
        set_error(err_code, err_msg, "EXEC_PARSE", err ? err->message : "invalid Exec");
        if (err) g_error_free(err);
        desktop_entry_free(target);
        return NULL;
    }
    char **final_argv = g_new0(char *, (gsize)argc + 2);
    int out_n = 0;
    for (int i = 0; i < argc; i++) {
        char *expanded = expand_exec_arg(argv[i], target->name, target->path);
        if (!*expanded) {
            g_free(expanded);
            continue;
        }
        final_argv[out_n++] = expanded;
    }
    g_strfreev(argv);
    if (out_n == 0) {
        g_free(final_argv);
        set_error(err_code, err_msg, "EXEC_EMPTY", "exec produced no command");
        desktop_entry_free(target);
        return NULL;
    }

    GPid pid = 0;
    if (!g_spawn_async(NULL, final_argv, NULL, G_SPAWN_SEARCH_PATH,
                       NULL, NULL, &pid, &err)) {
        set_error(err_code, err_msg, "SPAWN_FAILED", err ? err->message : "failed to launch app");
        if (err) g_error_free(err);
        g_strfreev(final_argv);
        desktop_entry_free(target);
        return NULL;
    }
    json_object *res = json_object_new_object();
    json_object_object_add(res, "id", json_object_new_string(target->id));
    json_object_object_add(res, "pid", json_object_new_int64((int64_t)pid));
    g_strfreev(final_argv);
    desktop_entry_free(target);
    return res;
}

/* ------------------------------------------------------------------ */
/* Files                                                              */
/* ------------------------------------------------------------------ */

static GPtrArray *allowed_files_roots(void)
{
    GPtrArray *roots = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(roots, g_strdup(g_get_home_dir()));
    g_ptr_array_add(roots, g_strdup("/media"));
    g_ptr_array_add(roots, g_strdup("/mnt"));
    g_ptr_array_add(roots, g_strdup("/run/media"));
    const char *extra = g_getenv("OKDE_FILES_ROOTS");
    if (extra && *extra) {
        char **parts = g_strsplit(extra, ":", -1);
        for (int i = 0; parts[i]; i++) {
            if (*parts[i]) g_ptr_array_add(roots, g_canonicalize_filename(parts[i], NULL));
        }
        g_strfreev(parts);
    }
    return roots;
}

static gboolean path_allowed(const char *path)
{
    if (!path || !*path || path[0] != '/') return FALSE;
    char *canon = g_canonicalize_filename(path, NULL);
    GPtrArray *roots = allowed_files_roots();
    gboolean ok = FALSE;
    for (guint i = 0; i < roots->len && !ok; i++) {
        const char *root = g_ptr_array_index(roots, i);
        size_t rl = strlen(root);
        while (rl > 1 && root[rl - 1] == '/') rl--;
        if (strncmp(canon, root, rl) == 0 &&
            (canon[rl] == '\0' || canon[rl] == '/')) ok = TRUE;
    }
    g_ptr_array_unref(roots);
    g_free(canon);
    return ok;
}

static json_object *file_info(const char *path, const char *name)
{
    struct stat st;
    if (lstat(path, &st) != 0) return NULL;
    json_object *o = json_object_new_object();
    json_object_object_add(o, "path", json_object_new_string(path));
    json_object_object_add(o, "name", json_object_new_string(name));
    const char *kind = "other";
    if (S_ISLNK(st.st_mode)) kind = "symlink";
    else if (S_ISDIR(st.st_mode)) kind = "directory";
    else if (S_ISREG(st.st_mode)) kind = "file";
    json_object_object_add(o, "kind", json_object_new_string(kind));
    json_object_object_add(o, "size", json_object_new_int64((int64_t)st.st_size));
    json_object_object_add(o, "mtime", json_object_new_int64((int64_t)st.st_mtime));
    json_object_object_add(o, "hidden", json_object_new_boolean(name[0] == '.'));
    char mode[16];
    snprintf(mode, sizeof(mode), "%04o", (unsigned)(st.st_mode & 07777));
    json_object_object_add(o, "mode", json_object_new_string(mode));
    return o;
}

static gint file_info_cmp(gconstpointer a, gconstpointer b)
{
    json_object *oa = *(json_object *const *)a;
    json_object *ob = *(json_object *const *)b;
    json_object *va = NULL, *vb = NULL;
    const char *ka = "", *kb = "";
    const char *na = "", *nb = "";
    json_object_object_get_ex(oa, "kind", &va);
    json_object_object_get_ex(ob, "kind", &vb);
    json_object_object_get_ex(oa, "name", &va);
    json_object_object_get_ex(ob, "name", &vb);
    (void)ka; (void)kb;
    json_object_object_get_ex(oa, "kind", &va);
    json_object_object_get_ex(ob, "kind", &vb);
    const char *kinda = va ? json_object_get_string(va) : "";
    const char *kindb = vb ? json_object_get_string(vb) : "";
    gboolean da = strcmp(kinda, "directory") == 0;
    gboolean db = strcmp(kindb, "directory") == 0;
    if (da != db) return da ? -1 : 1;
    json_object_object_get_ex(oa, "name", &va);
    json_object_object_get_ex(ob, "name", &vb);
    na = va ? json_object_get_string(va) : "";
    nb = vb ? json_object_get_string(vb) : "";
    return g_utf8_collate(na, nb);
}

static gboolean copy_recursive(const char *src, const char *dst, GError **err)
{
    GStatBuf st;
    if (g_lstat(src, &st) != 0) {
        g_set_error(err, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", strerror(errno));
        return FALSE;
    }
    if (S_ISDIR(st.st_mode)) {
        if (g_mkdir_with_parents(dst, 0755) != 0) {
            g_set_error(err, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", strerror(errno));
            return FALSE;
        }
        GDir *d = g_dir_open(src, 0, err);
        if (!d) return FALSE;
        const char *name;
        gboolean ok = TRUE;
        while ((name = g_dir_read_name(d)) != NULL) {
            char *s = g_build_filename(src, name, NULL);
            char *t = g_build_filename(dst, name, NULL);
            ok = copy_recursive(s, t, err);
            g_free(s);
            g_free(t);
            if (!ok) break;
        }
        g_dir_close(d);
        return ok;
    }
    GFile *sf = g_file_new_for_path(src);
    GFile *df = g_file_new_for_path(dst);
    gboolean ok = g_file_copy(sf, df, G_FILE_COPY_OVERWRITE, NULL, NULL, NULL, err);
    g_object_unref(sf);
    g_object_unref(df);
    return ok;
}

static void json_ptr_unref(gpointer p)
{
    json_object_put((json_object *)p);
}

static json_object *files_list(json_object *params, char **err_code, char **err_msg)
{
    const char *path = param_str(params, "path");
    if (!path || !*path) path = g_get_home_dir();
    if (!path_allowed(path)) {
        set_error(err_code, err_msg, "AUTH_DENIED", "path is outside allowed roots");
        return NULL;
    }
    gboolean show_hidden = param_bool(params, "showHidden", FALSE);
    GDir *d = g_dir_open(path, 0, NULL);
    if (!d) {
        set_error(err_code, err_msg, "NOT_FOUND", g_strerror(errno));
        return NULL;
    }
    GPtrArray *items = g_ptr_array_new_with_free_func(json_ptr_unref);
    const char *name;
    while ((name = g_dir_read_name(d)) != NULL) {
        if (!show_hidden && name[0] == '.') continue;
        char *full = g_build_filename(path, name, NULL);
        json_object *o = file_info(full, name);
        if (o) g_ptr_array_add(items, o);
        g_free(full);
    }
    g_dir_close(d);
    g_ptr_array_sort(items, file_info_cmp);
    json_object *arr = json_object_new_array();
    for (guint i = 0; i < items->len; i++) {
        json_object *o = g_ptr_array_index(items, i);
        json_object_array_add(arr, json_object_get(o));
    }
    g_ptr_array_unref(items);
    json_object *res = json_object_new_object();
    json_object_object_add(res, "path", json_object_new_string(path));
    json_object_object_add(res, "entries", arr);
    return res;
}

static json_object *files_stat(json_object *params, char **err_code, char **err_msg)
{
    const char *path = param_str(params, "path");
    if (!path || !path_allowed(path)) {
        set_error(err_code, err_msg, "AUTH_DENIED", "invalid path");
        return NULL;
    }
    char *base = g_path_get_basename(path);
    json_object *o = file_info(path, base);
    g_free(base);
    if (!o) {
        set_error(err_code, err_msg, "NOT_FOUND", g_strerror(errno));
        return NULL;
    }
    return o;
}

static json_object *files_mkdir(json_object *params, char **err_code, char **err_msg)
{
    const char *path = param_str(params, "path");
    if (!path || !path_allowed(path)) {
        set_error(err_code, err_msg, "AUTH_DENIED", "invalid path");
        return NULL;
    }
    if (mkdir(path, 0755) != 0) {
        set_error(err_code, err_msg, "IO_ERROR", g_strerror(errno));
        return NULL;
    }
    return files_stat(params, err_code, err_msg);
}

static json_object *files_rename(json_object *params, char **err_code, char **err_msg)
{
    const char *path = param_str(params, "path");
    const char *to = param_str(params, "to");
    const char *name = param_str(params, "name");
    if (!path || !*path) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "path is required");
        return NULL;
    }
    char *dest = NULL;
    if (to && *to) dest = g_strdup(to);
    else if (name && *name) {
        if (strchr(name, '/')) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "name must not contain slash");
            return NULL;
        }
        char *dir = g_path_get_dirname(path);
        dest = g_build_filename(dir, name, NULL);
        g_free(dir);
    } else {
        set_error(err_code, err_msg, "INVALID_PARAMS", "to or name is required");
        return NULL;
    }
    if (!path_allowed(path) || !path_allowed(dest)) {
        set_error(err_code, err_msg, "AUTH_DENIED", "path is outside allowed roots");
        g_free(dest);
        return NULL;
    }
    if (rename(path, dest) != 0) {
        set_error(err_code, err_msg, "IO_ERROR", g_strerror(errno));
        g_free(dest);
        return NULL;
    }
    json_object *res = json_object_new_object();
    json_object_object_add(res, "path", json_object_new_string(dest));
    g_free(dest);
    return res;
}

static json_object *files_copy(json_object *params, char **err_code, char **err_msg)
{
    const char *path = param_str(params, "path");
    const char *to = param_str(params, "to");
    if (!path || !to || !path_allowed(path) || !path_allowed(to)) {
        set_error(err_code, err_msg, "AUTH_DENIED", "invalid path");
        return NULL;
    }
    GError *err = NULL;
    if (!copy_recursive(path, to, &err)) {
        set_error(err_code, err_msg, "IO_ERROR", err ? err->message : "copy failed");
        if (err) g_error_free(err);
        return NULL;
    }
    json_object *res = json_object_new_object();
    json_object_object_add(res, "to", json_object_new_string(to));
    return res;
}

static gboolean remove_tree(const char *path, GError **err)
{
    GStatBuf st;
    if (g_lstat(path, &st) != 0) {
        g_set_error(err, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", strerror(errno));
        return FALSE;
    }
    if (!S_ISDIR(st.st_mode)) {
        if (g_unlink(path) != 0) {
            g_set_error(err, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", strerror(errno));
            return FALSE;
        }
        return TRUE;
    }
    GDir *d = g_dir_open(path, 0, err);
    if (!d) return FALSE;
    const char *name;
    gboolean ok = TRUE;
    while ((name = g_dir_read_name(d)) != NULL) {
        char *child = g_build_filename(path, name, NULL);
        ok = remove_tree(child, err);
        g_free(child);
        if (!ok) break;
    }
    g_dir_close(d);
    if (ok && g_rmdir(path) != 0) {
        g_set_error(err, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", strerror(errno));
        return FALSE;
    }
    return ok;
}

static json_object *files_delete(json_object *params, char **err_code, char **err_msg)
{
    const char *path = param_str(params, "path");
    if (!path || !path_allowed(path) || strcmp(path, "/") == 0) {
        set_error(err_code, err_msg, "AUTH_DENIED", "invalid path");
        return NULL;
    }
    gboolean recursive = param_bool(params, "recursive", FALSE);
    if (recursive) {
        GError *err = NULL;
        if (!remove_tree(path, &err)) {
            set_error(err_code, err_msg, "IO_ERROR", err ? err->message : "delete failed");
            if (err) g_error_free(err);
            return NULL;
        }
    } else {
        GStatBuf st;
        if (g_lstat(path, &st) != 0) {
            set_error(err_code, err_msg, "NOT_FOUND", g_strerror(errno));
            return NULL;
        }
        if (S_ISDIR(st.st_mode)) {
            if (g_rmdir(path) != 0) {
                set_error(err_code, err_msg, "IO_ERROR", g_strerror(errno));
                return NULL;
            }
        } else if (g_unlink(path) != 0) {
            set_error(err_code, err_msg, "IO_ERROR", g_strerror(errno));
            return NULL;
        }
    }
    return json_object_new_object();
}

static json_object *files_trash(json_object *params, char **err_code, char **err_msg)
{
    const char *path = param_str(params, "path");
    if (!path || !path_allowed(path) || strcmp(path, "/") == 0) {
        set_error(err_code, err_msg, "AUTH_DENIED", "invalid path");
        return NULL;
    }
    char *trash_dir = g_build_filename(g_get_user_data_dir(), "Trash", "files", NULL);
    g_mkdir_with_parents(trash_dir, 0700);
    char *base = g_path_get_basename(path);
    char *dest = g_build_filename(trash_dir, base, NULL);
    int suffix = 1;
    while (g_file_test(dest, G_FILE_TEST_EXISTS)) {
        g_free(dest);
        char *n = g_strdup_printf("%s.%d", base, suffix++);
        dest = g_build_filename(trash_dir, n, NULL);
        g_free(n);
    }
    if (rename(path, dest) != 0) {
        GError *err = NULL;
        if (!copy_recursive(path, dest, &err) || !remove_tree(path, &err)) {
            set_error(err_code, err_msg, "IO_ERROR", err ? err->message : "trash failed");
            if (err) g_error_free(err);
            g_free(base);
            g_free(dest);
            g_free(trash_dir);
            return NULL;
        }
    }
    char *info_dir = g_build_filename(g_get_user_data_dir(), "Trash", "info", NULL);
    g_mkdir_with_parents(info_dir, 0700);
    char *destbase = g_path_get_basename(dest);
    char *info_name = g_strdup_printf("%s.trashinfo", destbase);
    char *info_path = g_build_filename(info_dir, info_name, NULL);
    GDateTime *now = g_date_time_new_now_local();
    char *when = g_date_time_format(now, "%Y-%m-%dT%H:%M:%S");
    char *info = g_strdup_printf("[Trash Info]\nPath=%s\nDeletionDate=%s\n", path, when);
    g_file_set_contents(info_path, info, -1, NULL);
    json_object *res = json_object_new_object();
    json_object_object_add(res, "trashedPath", json_object_new_string(dest));
    g_free(base); g_free(dest); g_free(trash_dir);
    g_free(info_dir); g_free(destbase); g_free(info_name); g_free(info_path);
    g_free(when); g_free(info); g_date_time_unref(now);
    return res;
}

static json_object *files_open(json_object *params, char **err_code, char **err_msg)
{
    const char *path = param_str(params, "path");
    if (!path || !path_allowed(path)) {
        set_error(err_code, err_msg, "AUTH_DENIED", "invalid path");
        return NULL;
    }
    char *argv[] = {(char *)"xdg-open", (char *)path, NULL};
    GError *err = NULL;
    if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &err)) {
        set_error(err_code, err_msg, "SPAWN_FAILED", err ? err->message : "xdg-open failed");
        if (err) g_error_free(err);
        return NULL;
    }
    return json_object_new_object();
}

#define OKDE_TEXT_LIMIT (2 * 1024 * 1024)
#define OKDE_BINARY_LIMIT (32 * 1024 * 1024)
#define OKDE_APPDATA_LIMIT (1024 * 1024)

static json_object *files_read_text(json_object *params, char **err_code, char **err_msg)
{
    const char *raw = param_str(params, "path");
    if (!raw || !*raw) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "path is required");
        return NULL;
    }
    char *path = g_canonicalize_filename(raw, NULL);
    if (!path_allowed(path)) {
        set_error(err_code, err_msg, "AUTH_DENIED", "invalid path");
        g_free(path);
        return NULL;
    }
    struct stat st;
    if (stat(path, &st) != 0) {
        set_error(err_code, err_msg, "NOT_FOUND", g_strerror(errno));
        g_free(path);
        return NULL;
    }
    if (!S_ISREG(st.st_mode)) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "not a regular file");
        g_free(path);
        return NULL;
    }
    if (st.st_size > OKDE_TEXT_LIMIT) {
        set_error(err_code, err_msg, "TOO_LARGE", "text file exceeds 2 MB limit");
        g_free(path);
        return NULL;
    }
    char *contents = NULL;
    gsize len = 0;
    if (!g_file_get_contents(path, &contents, &len, NULL)) {
        set_error(err_code, err_msg, "IO_ERROR", "failed to read file");
        g_free(path);
        return NULL;
    }
    if (len > 0 && memchr(contents, 0, len) != NULL) {
        set_error(err_code, err_msg, "NOT_TEXT", "binary file is not supported");
        g_free(contents);
        g_free(path);
        return NULL;
    }
    json_object *res = json_object_new_object();
    json_object_object_add(res, "path", json_object_new_string(path));
    json_object_object_add(res, "content", json_object_new_string_len(contents, (int)len));
    json_object_object_add(res, "size", json_object_new_int64((int64_t)len));
    json_object_object_add(res, "mtime", json_object_new_int64((int64_t)st.st_mtime));
    g_free(contents);
    g_free(path);
    return res;
}

static json_object *files_write_text(json_object *params, char **err_code, char **err_msg)
{
    const char *raw = param_str(params, "path");
    json_object *content_obj = NULL;
    if (!raw || !*raw || !json_object_object_get_ex(params, "content", &content_obj) ||
        !content_obj || !json_object_is_type(content_obj, json_type_string)) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "path and content are required");
        return NULL;
    }
    const char *content = json_object_get_string(content_obj);
    size_t len = json_object_get_string_len(content_obj);
    if (len > OKDE_TEXT_LIMIT) {
        set_error(err_code, err_msg, "TOO_LARGE", "text content exceeds 2 MB limit");
        return NULL;
    }
    if (memchr(content, 0, len) != NULL) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "text content contains NUL bytes");
        return NULL;
    }
    char *path = g_canonicalize_filename(raw, NULL);
    if (!path_allowed(path)) {
        set_error(err_code, err_msg, "AUTH_DENIED", "invalid path");
        g_free(path);
        return NULL;
    }
    struct stat st;
    if (lstat(path, &st) == 0 && !S_ISREG(st.st_mode)) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "target is not a regular file");
        g_free(path);
        return NULL;
    }
    char *dir = g_path_get_dirname(path);
    if (access(dir, W_OK) != 0) {
        set_error(err_code, err_msg, "IO_ERROR", g_strerror(errno));
        g_free(dir);
        g_free(path);
        return NULL;
    }
    g_free(dir);
    if (!g_file_set_contents(path, content, (gssize)len, NULL)) {
        set_error(err_code, err_msg, "IO_ERROR", "failed to save file");
        g_free(path);
        return NULL;
    }
    g_chmod(path, 0644);
    json_object *res = json_object_new_object();
    json_object_object_add(res, "path", json_object_new_string(path));
    json_object_object_add(res, "size", json_object_new_int64((int64_t)len));
    stat(path, &st);
    json_object_object_add(res, "mtime", json_object_new_int64((int64_t)st.st_mtime));
    g_free(path);
    return res;
}

static json_object *files_write_base64(json_object *params, char **err_code, char **err_msg)
{
    const char *raw = param_str(params, "path");
    const char *b64 = param_str(params, "data");
    if (!raw || !*raw || !b64 || !*b64) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "path and data are required");
        return NULL;
    }
    if (strncmp(b64, "base64,", 7) == 0) b64 += 7;
    size_t b64len = strlen(b64);
    if (b64len > (OKDE_BINARY_LIMIT / 3 + 1) * 4 + 16) {
        set_error(err_code, err_msg, "TOO_LARGE", "binary content exceeds 32 MB limit");
        return NULL;
    }
    gsize len = 0;
    guchar *decoded = g_base64_decode(b64, &len);
    if (!decoded) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "invalid base64 data");
        return NULL;
    }
    if (len > OKDE_BINARY_LIMIT) {
        g_free(decoded);
        set_error(err_code, err_msg, "TOO_LARGE", "binary content exceeds 32 MB limit");
        return NULL;
    }
    char *path = g_canonicalize_filename(raw, NULL);
    if (!path_allowed(path)) {
        g_free(decoded);
        set_error(err_code, err_msg, "AUTH_DENIED", "invalid path");
        g_free(path);
        return NULL;
    }
    struct stat st;
    if (lstat(path, &st) == 0 && !S_ISREG(st.st_mode)) {
        g_free(decoded);
        set_error(err_code, err_msg, "INVALID_PARAMS", "target is not a regular file");
        g_free(path);
        return NULL;
    }
    char *dir = g_path_get_dirname(path);
    if (access(dir, W_OK) != 0) {
        set_error(err_code, err_msg, "IO_ERROR", g_strerror(errno));
        g_free(dir);
        g_free(decoded);
        g_free(path);
        return NULL;
    }
    g_free(dir);
    if (!g_file_set_contents(path, (const char *)decoded, (gssize)len, NULL)) {
        g_free(decoded);
        set_error(err_code, err_msg, "IO_ERROR", "failed to save file");
        g_free(path);
        return NULL;
    }
    g_free(decoded);
    g_chmod(path, 0644);
    stat(path, &st);
    json_object *res = json_object_new_object();
    json_object_object_add(res, "path", json_object_new_string(path));
    json_object_object_add(res, "size", json_object_new_int64((int64_t)len));
    json_object_object_add(res, "mtime", json_object_new_int64((int64_t)st.st_mtime));
    g_free(path);
    return res;
}

static gboolean app_id_valid(const char *id)
{
    if (!id || !*id || strlen(id) > 64) return FALSE;
    for (const char *p = id; *p; p++) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_'))
            return FALSE;
    }
    return TRUE;
}

static char *appdata_path(const char *app)
{
    return g_build_filename(g_get_user_data_dir(), "ok-de", "appdata",
                            app, NULL);
}

static json_object *appdata_load(json_object *params, char **err_code, char **err_msg)
{
    const char *app = param_str(params, "app");
    if (!app_id_valid(app)) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "invalid app id");
        return NULL;
    }
    char *file = g_strdup_printf("%s.json", app);
    char *dir = appdata_path("");
    char *path = g_build_filename(g_get_user_data_dir(), "ok-de", "appdata", file, NULL);
    char *contents = NULL;
    json_object *res = json_object_new_object();
    json_object_object_add(res, "app", json_object_new_string(app));
    if (g_file_get_contents(path, &contents, NULL, NULL)) {
        json_object *data = json_tokener_parse(contents);
        if (data && json_object_is_type(data, json_type_object))
            json_object_object_add(res, "data", json_object_get(data));
        else
            json_object_object_add(res, "data", json_object_new_null());
        if (data) json_object_put(data);
        g_free(contents);
    } else {
        json_object_object_add(res, "data", json_object_new_null());
    }
    g_free(file);
    g_free(dir);
    g_free(path);
    return res;
}

static json_object *appdata_save(json_object *params, char **err_code, char **err_msg)
{
    const char *app = param_str(params, "app");
    json_object *data = NULL;
    if (!app_id_valid(app) || !json_object_object_get_ex(params, "data", &data) ||
        !data || !json_object_is_type(data, json_type_object)) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "valid app id and object data are required");
        return NULL;
    }
    const char *text = json_object_to_json_string_ext(data, JSON_C_TO_STRING_PRETTY | JSON_C_TO_STRING_SPACED);
    size_t len = strlen(text);
    if (len > OKDE_APPDATA_LIMIT) {
        set_error(err_code, err_msg, "TOO_LARGE", "application data exceeds 1 MB limit");
        return NULL;
    }
    char *dir = g_build_filename(g_get_user_data_dir(), "ok-de", "appdata", NULL);
    if (g_mkdir_with_parents(dir, 0700) != 0) {
        set_error(err_code, err_msg, "IO_ERROR", "failed to create appdata directory");
        g_free(dir);
        return NULL;
    }
    g_free(dir);
    char *file = g_strdup_printf("%s.json", app);
    char *path = g_build_filename(g_get_user_data_dir(), "ok-de", "appdata", file, NULL);
    gboolean ok = g_file_set_contents(path, text, (gssize)len, NULL);
    if (ok) g_chmod(path, 0600);
    g_free(file);
    g_free(path);
    if (!ok) {
        set_error(err_code, err_msg, "IO_ERROR", "failed to save application data");
        return NULL;
    }
    json_object *res = json_object_new_object();
    json_object_object_add(res, "app", json_object_new_string(app));
    json_object_object_add(res, "size", json_object_new_int64((int64_t)len));
    return res;
}

/* ------------------------------------------------------------------ */
/* Terminal / PTY                                                     */
/* ------------------------------------------------------------------ */

struct terminal {
    char id[32];
    int fd;
    pid_t pid;
    gboolean closed;
    struct terminal *next;
};

static struct terminal *g_terminals = NULL;
static pthread_mutex_t g_term_mu = PTHREAD_MUTEX_INITIALIZER;
static unsigned long g_term_seq = 0;

static gpointer terminal_reader(gpointer data)
{
    struct terminal *t = data;
    char buf[8192];
    for (;;) {
        ssize_t r = read(t->fd, buf, sizeof(buf));
        if (r <= 0) break;
        char *b64 = g_base64_encode((const guchar *)buf, (gsize)r);
        json_object *params = json_object_new_object();
        json_object_object_add(params, "id", json_object_new_string(t->id));
        json_object_object_add(params, "data", json_object_new_string(b64));
        broadcast_event("terminal.output", params);
        g_free(b64);
    }
    int status = 0;
    waitpid(t->pid, &status, 0);
    pthread_mutex_lock(&g_term_mu);
    t->closed = TRUE;
    pthread_mutex_unlock(&g_term_mu);
    close(t->fd);
    t->fd = -1;
    json_object *params = json_object_new_object();
    json_object_object_add(params, "id", json_object_new_string(t->id));
    if (WIFEXITED(status))
        json_object_object_add(params, "exitCode", json_object_new_int(WEXITSTATUS(status)));
    else if (WIFSIGNALED(status))
        json_object_object_add(params, "exitCode", json_object_new_int(128 + WTERMSIG(status)));
    else
        json_object_object_add(params, "exitCode", json_object_new_int(-1));
    broadcast_event("terminal.exit", params);
    /* keep the struct in g_terminals as a closed tombstone; avoid dangling pointers */
    return NULL;
}

static struct terminal *find_terminal_locked(const char *id)
{
    for (struct terminal *t = g_terminals; t; t = t->next) {
        if (strcmp(t->id, id) == 0) return t;
    }
    return NULL;
}

static json_object *terminal_open(json_object *params, char **err_code, char **err_msg)
{
    int rows = param_int(params, "rows", 24);
    int cols = param_int(params, "cols", 80);
    if (rows < 2) rows = 2;
    if (cols < 2) cols = 2;
    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    ws.ws_row = (unsigned short)rows;
    ws.ws_col = (unsigned short)cols;

    const char *shell = g_getenv("SHELL");
    if (!shell || !*shell) shell = "/bin/bash";
    if (access(shell, X_OK) != 0) shell = "/bin/sh";
    char *base = g_path_get_basename(shell);

    int master = -1;
    pid_t pid = forkpty(&master, NULL, NULL, &ws);
    if (pid < 0) {
        set_error(err_code, err_msg, "PTY_FAILED", strerror(errno));
        g_free(base);
        return NULL;
    }
    if (pid == 0) {
        g_setenv("TERM", "xterm-256color", TRUE);
        g_setenv("COLORTERM", "truecolor", TRUE);
        execl(shell, base, (char *)NULL);
        _exit(127);
    }
    g_free(base);

    struct terminal *t = g_new0(struct terminal, 1);
    pthread_mutex_lock(&g_term_mu);
    g_term_seq++;
    snprintf(t->id, sizeof(t->id), "term-%lu", g_term_seq);
    t->fd = master;
    t->pid = pid;
    t->closed = FALSE;
    t->next = g_terminals;
    g_terminals = t;
    pthread_mutex_unlock(&g_term_mu);

    GThread *th = g_thread_new("okde-term", terminal_reader, t);
    g_thread_unref(th);

    json_object *res = json_object_new_object();
    json_object_object_add(res, "id", json_object_new_string(t->id));
    return res;
}

static json_object *terminal_input(json_object *params, char **err_code, char **err_msg)
{
    const char *id = param_str(params, "id");
    const char *b64 = param_str(params, "data");
    if (!id || !b64) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "id and data are required");
        return NULL;
    }
    gsize len = 0;
    guchar *raw = g_base64_decode(b64, &len);
    pthread_mutex_lock(&g_term_mu);
    struct terminal *t = find_terminal_locked(id);
    gboolean ok = t && !t->closed && t->fd >= 0;
    int fd = ok ? t->fd : -1;
    pthread_mutex_unlock(&g_term_mu);
    if (!ok) {
        g_free(raw);
        set_error(err_code, err_msg, "NOT_FOUND", "terminal not found");
        return NULL;
    }
    int w = okde_write_all(fd, raw, len);
    g_free(raw);
    if (w != 0) {
        set_error(err_code, err_msg, "IO_ERROR", "write to pty failed");
        return NULL;
    }
    return json_object_new_object();
}

static json_object *terminal_resize(json_object *params, char **err_code, char **err_msg)
{
    const char *id = param_str(params, "id");
    int rows = param_int(params, "rows", 24);
    int cols = param_int(params, "cols", 80);
    if (!id || rows < 1 || cols < 1) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "id, rows, cols are required");
        return NULL;
    }
    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    ws.ws_row = (unsigned short)rows;
    ws.ws_col = (unsigned short)cols;
    pthread_mutex_lock(&g_term_mu);
    struct terminal *t = find_terminal_locked(id);
    int fd = (t && !t->closed) ? t->fd : -1;
    pthread_mutex_unlock(&g_term_mu);
    if (fd < 0) {
        set_error(err_code, err_msg, "NOT_FOUND", "terminal not found");
        return NULL;
    }
    if (ioctl(fd, TIOCSWINSZ, &ws) != 0) {
        set_error(err_code, err_msg, "IO_ERROR", strerror(errno));
        return NULL;
    }
    return json_object_new_object();
}

static json_object *terminal_close(json_object *params, char **err_code, char **err_msg)
{
    const char *id = param_str(params, "id");
    if (!id) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "id is required");
        return NULL;
    }
    pthread_mutex_lock(&g_term_mu);
    struct terminal *t = find_terminal_locked(id);
    pid_t pid = (t && !t->closed) ? t->pid : -1;
    pthread_mutex_unlock(&g_term_mu);
    if (pid <= 0) {
        set_error(err_code, err_msg, "NOT_FOUND", "terminal not found");
        return NULL;
    }
    kill(pid, SIGHUP);
    return json_object_new_object();
}

/* ------------------------------------------------------------------ */
/* Session                                                            */
/* ------------------------------------------------------------------ */

static json_object *session_call(const char *method, json_object *params,
                                 char **err_code, char **err_msg)
{
    (void)params;
    if (strcmp(method, "session.lock") == 0) {
        char *argv[] = {(char *)"loginctl", (char *)"lock-session", NULL};
        GError *err = NULL;
        if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &err)) {
            set_error(err_code, err_msg, "SESSION_FAILED", err ? err->message : "loginctl failed");
            if (err) g_error_free(err);
            return NULL;
        }
        return json_object_new_object();
    }
    set_error(err_code, err_msg, "UNSUPPORTED",
              "session.logout/reboot/shutdown are disabled in this stage for host safety");
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Optical disc burning                                               */
/* ------------------------------------------------------------------ */

struct burn_job {
    int active;
    int canceled;
    pid_t pid;
    unsigned long seq;
    char job_id[48];
    char mode[16];
    char *path;
    char *device;
    char *label;
    int speed;
    char write_mode[16];
    char target_type[16];
    long long total_bytes;
    int dummy;
    int eject;
    char erase_mode[16];
    char *temp_iso;
    int percent;
    char state[24];
    char last_message[512];
};

static struct burn_job g_burn = {0};
static pthread_mutex_t g_burn_mu = PTHREAD_MUTEX_INITIALIZER;

static char *burn_find_program(const char *name)
{
    const char *path = getenv("PATH");
    if (!path || !*path) path = "/usr/local/bin:/usr/bin:/bin";
    char *copy = g_strdup(path);
    char *save = NULL;
    char *found = NULL;
    for (char *dir = strtok_r(copy, ":", &save); dir; dir = strtok_r(NULL, ":", &save)) {
        char *cand = g_strdup_printf("%s/%s", *dir ? dir : ".", name);
        if (access(cand, X_OK) == 0) { found = cand; break; }
        g_free(cand);
    }
    g_free(copy);
    return found;
}

static int burn_device_name_ok(const char *dev)
{
    if (!dev || strncmp(dev, "/dev/sr", 7) != 0) return 0;
    const char *p = dev + 7;
    if (!*p) return 0;
    while (*p) {
        if (!isdigit((unsigned char)*p)) return 0;
        p++;
    }
    return 1;
}

static int burn_device_mounted(const char *dev)
{
    FILE *f = fopen("/proc/self/mounts", "r");
    if (!f) return 0;
    char line[2048];
    int mounted = 0;
    while (fgets(line, sizeof(line), f)) {
        char *sp = strchr(line, ' ');
        if (!sp) continue;
        *sp = '\0';
        if (strcmp(line, dev) == 0) { mounted = 1; break; }
    }
    fclose(f);
    return mounted;
}

static char *burn_read_text_file(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    char buf[512];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ' || buf[n - 1] == '\t'))
        n--;
    buf[n] = '\0';
    return n ? g_strdup(buf) : NULL;
}

static int burn_device_name_sd_ok(const char *dev)
{
    if (!dev || strncmp(dev, "/dev/sd", 7) != 0) return 0;
    const char *p = dev + 7;
    if (!*p) return 0;
    while (*p) {
        if (*p < 'a' || *p > 'z') return 0;
        p++;
    }
    return 1;
}

static int burn_device_mounted_tree(const char *dev)
{
    FILE *f = fopen("/proc/self/mounts", "r");
    if (!f) return 0;
    char line[2048];
    size_t dlen = strlen(dev);
    int mounted = 0;
    while (fgets(line, sizeof(line), f)) {
        char *sp = strchr(line, ' ');
        if (!sp) continue;
        *sp = '\0';
        if (strncmp(line, dev, dlen) != 0) continue;
        char c = line[dlen];
        if (c == '\0' || isdigit((unsigned char)c) || c == 'p') { mounted = 1; break; }
    }
    fclose(f);
    return mounted;
}

static int burn_usb_block(const char *name)
{
    char base[256], rp[PATH_MAX];
    snprintf(base, sizeof(base), "/sys/block/%s", name);
    if (realpath(base, rp) && strstr(rp, "/usb")) return 1;
    if (strncmp(name, "sd", 2) == 0) {
        char p[300];
        snprintf(p, sizeof(p), "%s/removable", base);
        char *rem = burn_read_text_file(p);
        int yes = rem && strcmp(rem, "1") == 0;
        g_free(rem);
        if (yes) return 1;
    }
    return 0;
}

static int burn_block_readonly(const char *name)
{
    char p[300];
    snprintf(p, sizeof(p), "/sys/block/%s/ro", name);
    char *v = burn_read_text_file(p);
    int ro = v && strcmp(v, "1") == 0;
    g_free(v);
    return ro;
}

static void burn_usb_partitions_json(json_object *o, const char *name)
{
    json_object *parts = json_object_new_array();
    char base[256];
    snprintf(base, sizeof(base), "/sys/block/%s", name);
    DIR *d = opendir(base);
    if (d) {
        struct dirent *ent;
        size_t nl = strlen(name);
        while ((ent = readdir(d)) != NULL) {
            const char *pn = ent->d_name;
            if (strncmp(pn, name, nl) != 0 || pn[nl] == '\0') continue;
            char pp[640];
            snprintf(pp, sizeof(pp), "%s/%s/partition", base, pn);
            if (access(pp, F_OK) == 0)
                json_object_array_add(parts, json_object_new_string(pn));
        }
        closedir(d);
    }
    json_object_object_add(o, "partitions", parts);
}

static const char *burn_test_usb_image(void)
{
    const char *p = getenv("OKDE_BURN_TEST_USB_IMAGE");
    return (p && *p) ? p : NULL;
}

static const char *burn_media_status(const char *dev)
{
    int fd = open(dev, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return "unknown";
    int st = ioctl(fd, CDROM_DRIVE_STATUS, CDSL_CURRENT);
    close(fd);
    switch (st) {
    case CDS_DISC_OK: return "ready";
    case CDS_NO_DISC: return "no_disc";
    case CDS_TRAY_OPEN: return "tray_open";
    case CDS_DRIVE_NOT_READY: return "not_ready";
    default: return "unknown";
    }
}

static int burn_dev_name_cmp(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static json_object *burn_devices(void)
{
    json_object *res = json_object_new_object();
    json_object *arr = json_object_new_array();
    char *names[64];
    int nnames = 0;
    DIR *d = opendir("/dev");
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL && nnames < 64) {
            const char *name = ent->d_name;
            if (strncmp(name, "sr", 2) != 0) continue;
            int valid = name[2] != '\0';
            for (const char *p = name + 2; *p; p++)
                if (!isdigit((unsigned char)*p)) { valid = 0; break; }
            char devpath[160];
            snprintf(devpath, sizeof(devpath), "/dev/%.64s", name);
            struct stat st;
            if (valid && stat(devpath, &st) == 0 && S_ISBLK(st.st_mode))
                names[nnames++] = g_strdup(name);
        }
        closedir(d);
    }
    qsort(names, (size_t)nnames, sizeof(names[0]), burn_dev_name_cmp);
    for (int i = 0; i < nnames; i++) {
        char devpath[128], base[256];
        snprintf(devpath, sizeof(devpath), "/dev/%s", names[i]);
        snprintf(base, sizeof(base), "/sys/block/%s", names[i]);
        char *vp = g_strdup_printf("%s/device/vendor", base);
        char *mp = g_strdup_printf("%s/device/model", base);
        char *sp = g_strdup_printf("%s/size", base);
        char *vendor = burn_read_text_file(vp);
        char *model = burn_read_text_file(mp);
        char *size_s = burn_read_text_file(sp);
        g_free(vp); g_free(mp); g_free(sp);
        unsigned long long sectors = size_s ? strtoull(size_s, NULL, 10) : 0;
        json_object *o = json_object_new_object();
        json_object_object_add(o, "path", json_object_new_string(devpath));
        json_object_object_add(o, "name", json_object_new_string(names[i]));
        json_object_object_add(o, "vendor", json_object_new_string(vendor ? vendor : ""));
        json_object_object_add(o, "model", json_object_new_string(model ? model : ""));
        char display[256];
        if (vendor && model) snprintf(display, sizeof(display), "%s %s", vendor, model);
        else if (model) snprintf(display, sizeof(display), "%s", model);
        else snprintf(display, sizeof(display), "%s", names[i]);
        json_object_object_add(o, "displayName", json_object_new_string(display));
        json_object_object_add(o, "capacity", json_object_new_int64((int64_t)(sectors * 512ULL)));
        json_object_object_add(o, "status", json_object_new_string(burn_media_status(devpath)));
        json_object_object_add(o, "mounted", json_object_new_boolean(burn_device_mounted(devpath)));
        json_object_array_add(arr, o);
        g_free(vendor);
        g_free(model);
        g_free(size_s);
        g_free(names[i]);
    }
    json_object_object_add(res, "devices", arr);

    json_object *usbarr = json_object_new_array();
    char *unames[64];
    int nun = 0;
    DIR *bd = opendir("/sys/block");
    if (bd) {
        struct dirent *ent;
        while ((ent = readdir(bd)) != NULL && nun < 64) {
            const char *n = ent->d_name;
            if (strncmp(n, "sd", 2) != 0 && strncmp(n, "mmcblk", 6) != 0) continue;
            if (!burn_usb_block(n)) continue;
            char dp[128];
            snprintf(dp, sizeof(dp), "/dev/%.64s", n);
            struct stat st;
            if (stat(dp, &st) == 0 && S_ISBLK(st.st_mode))
                unames[nun++] = g_strdup(n);
        }
        closedir(bd);
    }
    qsort(unames, (size_t)nun, sizeof(unames[0]), burn_dev_name_cmp);
    for (int i = 0; i < nun; i++) {
        char devpath[128], base[256];
        snprintf(devpath, sizeof(devpath), "/dev/%s", unames[i]);
        snprintf(base, sizeof(base), "/sys/block/%s", unames[i]);
        char *vp = g_strdup_printf("%s/device/vendor", base);
        char *mp = g_strdup_printf("%s/device/model", base);
        char *sp = g_strdup_printf("%s/size", base);
        char *vendor = burn_read_text_file(vp);
        char *model = burn_read_text_file(mp);
        char *size_s = burn_read_text_file(sp);
        g_free(vp); g_free(mp); g_free(sp);
        unsigned long long sectors = size_s ? strtoull(size_s, NULL, 10) : 0;
        json_object *o = json_object_new_object();
        json_object_object_add(o, "path", json_object_new_string(devpath));
        json_object_object_add(o, "name", json_object_new_string(unames[i]));
        json_object_object_add(o, "vendor", json_object_new_string(vendor ? vendor : ""));
        json_object_object_add(o, "model", json_object_new_string(model ? model : ""));
        char display[256];
        if (vendor && model) snprintf(display, sizeof(display), "%s %s", vendor, model);
        else if (model) snprintf(display, sizeof(display), "%s", model);
        else snprintf(display, sizeof(display), "USB 存储设备 %s", unames[i]);
        json_object_object_add(o, "displayName", json_object_new_string(display));
        json_object_object_add(o, "capacity", json_object_new_int64((int64_t)(sectors * 512ULL)));
        int ro = burn_block_readonly(unames[i]);
        int mounted = burn_device_mounted_tree(devpath);
        json_object_object_add(o, "status", json_object_new_string(mounted ? "mounted" : (ro ? "readonly" : "ready")));
        json_object_object_add(o, "mounted", json_object_new_boolean(mounted));
        json_object_object_add(o, "readonly", json_object_new_boolean(ro));
        burn_usb_partitions_json(o, unames[i]);
        json_object_array_add(usbarr, o);
        g_free(vendor); g_free(model); g_free(size_s); g_free(unames[i]);
    }
    const char *testimg = burn_test_usb_image();
    if (testimg) {
        struct stat tst;
        if (stat(testimg, &tst) == 0 && S_ISREG(tst.st_mode)) {
            json_object *to = json_object_new_object();
            json_object_object_add(to, "path", json_object_new_string(testimg));
            json_object_object_add(to, "name", json_object_new_string("test-usb"));
            json_object_object_add(to, "vendor", json_object_new_string("Test"));
            json_object_object_add(to, "model", json_object_new_string("USB image"));
            json_object_object_add(to, "displayName", json_object_new_string("测试 U 盘镜像"));
            json_object_object_add(to, "capacity", json_object_new_int64((int64_t)tst.st_size));
            json_object_object_add(to, "status", json_object_new_string("ready"));
            json_object_object_add(to, "mounted", json_object_new_boolean(0));
            json_object_object_add(to, "readonly", json_object_new_boolean(0));
            json_object_object_add(to, "partitions", json_object_new_array());
            json_object_object_add(to, "test", json_object_new_boolean(1));
            json_object_array_add(usbarr, to);
        }
    }
    json_object_object_add(res, "usbDevices", usbarr);
    char *wodim = burn_find_program("wodim");
    char *geniso = burn_find_program("genisoimage");
    char *mkiso = burn_find_program("mkisofs");
    char *dd = burn_find_program("dd");
    json_object_object_add(res, "hasWodim", json_object_new_boolean(wodim != NULL));
    json_object_object_add(res, "hasGenisoimage", json_object_new_boolean(geniso != NULL || mkiso != NULL));
    json_object_object_add(res, "hasDd", json_object_new_boolean(dd != NULL));
    json_object_object_add(res, "wodimPath", json_object_new_string(wodim ? wodim : ""));
    g_free(wodim); g_free(geniso); g_free(mkiso); g_free(dd);
    return res;
}

static void burn_emit(const char *job_id, const char *state, int percent,
                      const char *line, const char *message, int exit_code)
{
    json_object *p = json_object_new_object();
    json_object_object_add(p, "jobId", json_object_new_string(job_id ? job_id : ""));
    json_object_object_add(p, "state", json_object_new_string(state ? state : ""));
    json_object_object_add(p, "percent", json_object_new_int(percent));
    if (line) json_object_object_add(p, "line", json_object_new_string(line));
    if (message) json_object_object_add(p, "message", json_object_new_string(message));
    if (exit_code != INT_MIN) json_object_object_add(p, "exitCode", json_object_new_int(exit_code));
    broadcast_event("burn.event", p);
}

static void burn_emit_state(const char *state, int percent, const char *message)
{
    char id[48];
    pthread_mutex_lock(&g_burn_mu);
    if (state) g_strlcpy(g_burn.state, state, sizeof(g_burn.state));
    if (percent >= 0) g_burn.percent = percent;
    if (message) g_strlcpy(g_burn.last_message, message, sizeof(g_burn.last_message));
    g_strlcpy(id, g_burn.job_id, sizeof(id));
    int pct = g_burn.percent;
    pthread_mutex_unlock(&g_burn_mu);
    burn_emit(id, state, pct, NULL, message, INT_MIN);
}

static int burn_line_percent(const char *line, long long total_bytes)
{
    const char *mb = strstr(line, " MB written");
    if (mb) {
        const char *of = NULL;
        for (const char *q = line; q + 4 <= mb; q++) {
            if (strncmp(q, " of ", 4) == 0) { of = q; break; }
        }
        if (!of) return -1;
        const char *start = of;
        while (start > line && (isdigit((unsigned char)start[-1]) || start[-1] == ' ')) start--;
        long a = strtol(start, NULL, 10);
        long b = strtol(of + 4, NULL, 10);
        if (b <= 0 || a < 0) return -1;
        int pct = (int)((a * 100 + b / 2) / b);
        if (pct < 0) pct = 0;
        if (pct > 99) pct = 99;
        return pct;
    }
    if (total_bytes > 0 && strstr(line, "copied")) {
        const char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (!isdigit((unsigned char)*p)) return -1;
        errno = 0;
        char *end = NULL;
        unsigned long long bytes = strtoull(p, &end, 10);
        if (end == p || errno) return -1;
        long long pct = (long long)((bytes * 100ULL) / (unsigned long long)total_bytes);
        if (pct < 0) pct = 0;
        if (pct > 99) pct = 99;
        return (int)pct;
    }
    return -1;
}

static void burn_log_line(const char *job_id, const char *state, int parse_progress,
                          long long total_bytes, const char *raw)
{
    char line[1024];
    g_strlcpy(line, raw ? raw : "", sizeof(line));
    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == ' ' || line[len - 1] == '\t'))
        line[--len] = '\0';
    if (!len) return;
    int pct = parse_progress ? burn_line_percent(line, total_bytes) : -1;
    int out_pct;
    char id[48];
    pthread_mutex_lock(&g_burn_mu);
    if (pct >= 0) g_burn.percent = pct;
    if (state && *state) g_strlcpy(g_burn.state, state, sizeof(g_burn.state));
    g_strlcpy(g_burn.last_message, line, sizeof(g_burn.last_message));
    out_pct = g_burn.percent;
    g_strlcpy(id, job_id, sizeof(id));
    pthread_mutex_unlock(&g_burn_mu);
    burn_emit(id, state, out_pct, line, NULL, INT_MIN);
}

static int burn_is_canceled(void)
{
    pthread_mutex_lock(&g_burn_mu);
    int c = g_burn.canceled;
    pthread_mutex_unlock(&g_burn_mu);
    return c;
}

extern char **environ;

static char **burn_child_env(void)
{
    size_t n = 0;
    while (environ && environ[n]) n++;
    char **env = calloc(n + 3, sizeof(char *));
    if (!env) return NULL;
    size_t j = 0;
    for (size_t i = 0; i < n; i++) {
        if (strncmp(environ[i], "LC_ALL=", 7) == 0 || strncmp(environ[i], "LANG=", 5) == 0)
            continue;
        env[j++] = environ[i];
    }
    env[j++] = (char *)"LC_ALL=C";
    env[j++] = (char *)"LANG=C";
    env[j] = NULL;
    return env;
}

/* Returns child exit status, 127 on spawn failure, -2 if canceled. */
static int burn_run_cmd(char *const argv[], const char *state, int parse_progress, long long total_bytes)
{
    char id[48];
    pthread_mutex_lock(&g_burn_mu);
    g_strlcpy(id, g_burn.job_id, sizeof(id));
    pthread_mutex_unlock(&g_burn_mu);
    if (burn_is_canceled()) return -2;

    int pipefd[2];
    if (pipe(pipefd) != 0) return 127;
    char **envp = burn_child_env();
    pid_t pid = fork();
    if (pid < 0) {
        free(envp);
        close(pipefd[0]); close(pipefd[1]);
        return 127;
    }
    if (pid == 0) {
        close(pipefd[0]);
        setpgid(0, 0);
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[1]);
        execve(argv[0], argv, envp ? envp : environ);
        fprintf(stderr, "无法执行 %s: %s\n", argv[0], strerror(errno));
        _exit(127);
    }
    free(envp);
    close(pipefd[1]);
    setpgid(pid, pid);
    pthread_mutex_lock(&g_burn_mu);
    g_burn.pid = pid;
    int already_canceled = g_burn.canceled;
    pthread_mutex_unlock(&g_burn_mu);
    if (already_canceled) kill(-pid, SIGTERM);

    char chunk[4096];
    char line[2048];
    size_t llen = 0;
    for (;;) {
        ssize_t n = read(pipefd[0], chunk, sizeof(chunk));
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        for (ssize_t i = 0; i < n; i++) {
            char ch = chunk[i];
            if (ch == '\r') {
                if (llen > 0) {
                    line[llen] = '\0';
                    burn_log_line(id, state, parse_progress, total_bytes, line);
                    llen = 0;
                }
                continue;
            }
            if (ch == '\n') {
                line[llen] = '\0';
                burn_log_line(id, state, parse_progress, total_bytes, line);
                llen = 0;
            } else if (llen + 1 < sizeof(line)) {
                line[llen++] = ch;
            } else {
                line[llen] = '\0';
                burn_log_line(id, state, parse_progress, total_bytes, line);
                llen = 0;
            }
        }
    }
    if (llen > 0) {
        line[llen] = '\0';
        burn_log_line(id, state, parse_progress, total_bytes, line);
    }
    close(pipefd[0]);
    int status = 0;
    pid_t w;
    do { w = waitpid(pid, &status, 0); } while (w < 0 && errno == EINTR);
    pthread_mutex_lock(&g_burn_mu);
    g_burn.pid = 0;
    pthread_mutex_unlock(&g_burn_mu);
    if (burn_is_canceled()) return -2;
    if (w < 0) return 127;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1;
}

static gpointer burn_job_thread(gpointer data)
{
    (void)data;
    char mode[16], device[128], write_mode[16], erase_mode[16], target_type[16];
    char pathbuf[PATH_MAX], label[64];
    int speed, dummy, eject;
    char id[48];
    pthread_mutex_lock(&g_burn_mu);
    g_strlcpy(id, g_burn.job_id, sizeof(id));
    unsigned long seq = g_burn.seq;
    g_strlcpy(mode, g_burn.mode, sizeof(mode));
    g_strlcpy(device, g_burn.device ? g_burn.device : "", sizeof(device));
    g_strlcpy(write_mode, g_burn.write_mode, sizeof(write_mode));
    g_strlcpy(erase_mode, g_burn.erase_mode, sizeof(erase_mode));
    g_strlcpy(target_type, g_burn.target_type, sizeof(target_type));
    g_strlcpy(pathbuf, g_burn.path ? g_burn.path : "", sizeof(pathbuf));
    g_strlcpy(label, g_burn.label ? g_burn.label : "OK_DE_DATA", sizeof(label));
    speed = g_burn.speed;
    dummy = g_burn.dummy;
    eject = g_burn.eject;
    pthread_mutex_unlock(&g_burn_mu);

    char *temp_iso = NULL;
    int rc = 0;
    int canceled = 0;
    char failmsg[640];
    failmsg[0] = '\0';

    if (burn_is_canceled()) canceled = 1;

    if (!canceled && strcmp(mode, "folder") == 0) {
        temp_iso = g_strdup_printf("/tmp/ok-de-burn-%d-%lu.iso", (int)getpid(), seq);
        char *gen = burn_find_program("genisoimage");
        if (!gen) gen = burn_find_program("mkisofs");
        if (!gen) {
            snprintf(failmsg, sizeof(failmsg), "未找到 genisoimage 或 mkisofs");
            rc = 127;
        } else {
            burn_emit_state("generating", 0, "正在生成临时 ISO 镜像...");
            char *argv[] = {
                gen, (char *)"-quiet", (char *)"-J", (char *)"-R",
                (char *)"-V", label, (char *)"-o", temp_iso, pathbuf, NULL
            };
            rc = burn_run_cmd(argv, "generating", 0, 0);
            g_free(gen);
            if (rc == -2) canceled = 1;
            else if (rc != 0) {
                int has_msg = 0;
                char last[512];
                pthread_mutex_lock(&g_burn_mu);
                g_strlcpy(last, g_burn.last_message, sizeof(last));
                pthread_mutex_unlock(&g_burn_mu);
                has_msg = last[0] != '\0';
                snprintf(failmsg, sizeof(failmsg), "生成临时 ISO 镜像失败%s%s",
                         has_msg ? "：" : "", has_msg ? last : "");
            } else {
                struct stat st;
                if (stat(temp_iso, &st) != 0 || st.st_size <= 0) {
                    snprintf(failmsg, sizeof(failmsg), "生成的临时 ISO 镜像为空");
                    rc = 1;
                }
            }
        }
    }

    if (!canceled && rc == 0 && strcmp(mode, "erase") == 0) {
        if (burn_is_canceled()) canceled = 1;
        char *wodim = burn_find_program("wodim");
        if (!wodim) {
            snprintf(failmsg, sizeof(failmsg), "未找到 wodim，请安装 cdrkit");
            rc = 127;
        } else {
            char devarg[160], blankarg[64];
            snprintf(devarg, sizeof(devarg), "dev=%s", device);
            snprintf(blankarg, sizeof(blankarg), "blank=%s", erase_mode[0] ? erase_mode : "fast");
            burn_emit_state("erasing", 0, "正在擦除可重写光盘...");
            char *argv[] = { wodim, devarg, (char *)"-v", blankarg, NULL };
            rc = burn_run_cmd(argv, "erasing", 0, 0);
            g_free(wodim);
            if (rc == -2) canceled = 1;
            else if (rc != 0) {
                char last[512];
                pthread_mutex_lock(&g_burn_mu);
                g_strlcpy(last, g_burn.last_message, sizeof(last));
                pthread_mutex_unlock(&g_burn_mu);
                snprintf(failmsg, sizeof(failmsg), "擦除失败%s%s", last[0] ? "：" : "", last);
            }
        }
    } else if (!canceled && rc == 0) {
        if (burn_is_canceled()) canceled = 1;
        const char *iso = (strcmp(mode, "folder") == 0) ? temp_iso : pathbuf;
        if (strcmp(target_type, "usb") == 0) {
            char *dd = burn_find_program("dd");
            if (!dd) {
                snprintf(failmsg, sizeof(failmsg), "未找到 dd，请安装 coreutils");
                rc = 127;
            } else {
                long long total = 0;
                struct stat ist;
                if (iso && stat(iso, &ist) == 0) total = (long long)ist.st_size;
                char ifarg[PATH_MAX + 8], ofarg[PATH_MAX + 8];
                snprintf(ifarg, sizeof(ifarg), "if=%s", iso ? iso : "");
                snprintf(ofarg, sizeof(ofarg), "of=%s", device);
                char *argv[] = {
                    dd, ifarg, ofarg, (char *)"bs=4M",
                    (char *)"status=progress", (char *)"conv=fsync", NULL
                };
                burn_emit_state("burning", 0, "正在写入 U 盘...");
                rc = burn_run_cmd(argv, "burning", 1, total);
                g_free(dd);
                if (rc == -2) canceled = 1;
                else if (rc != 0) {
                    char last[512];
                    pthread_mutex_lock(&g_burn_mu);
                    g_strlcpy(last, g_burn.last_message, sizeof(last));
                    pthread_mutex_unlock(&g_burn_mu);
                    snprintf(failmsg, sizeof(failmsg), "写入 U 盘失败%s%s", last[0] ? "：" : "", last);
                }
            }
        } else {
            char *wodim = burn_find_program("wodim");
            if (!wodim) {
                snprintf(failmsg, sizeof(failmsg), "未找到 wodim，请安装 cdrkit");
                rc = 127;
            } else {
                char *argv[16];
                int ac = 0;
                char devarg[160], speedarg[32];
                snprintf(devarg, sizeof(devarg), "dev=%s", device);
                argv[ac++] = wodim;
                argv[ac++] = devarg;
                argv[ac++] = (char *)"-v";
                if (speed > 0) {
                    snprintf(speedarg, sizeof(speedarg), "speed=%d", speed);
                    argv[ac++] = speedarg;
                }
                if (strcmp(write_mode, "dao") == 0) argv[ac++] = (char *)"-dao";
                else if (strcmp(write_mode, "tao") == 0) argv[ac++] = (char *)"-tao";
                if (dummy) argv[ac++] = (char *)"-dummy";
                if (eject) argv[ac++] = (char *)"-eject";
                argv[ac++] = (char *)iso;
                argv[ac] = NULL;
                burn_emit_state("burning", 0, dummy ? "正在模拟刻录..." : "正在写入光盘...");
                rc = burn_run_cmd(argv, "burning", 1, 0);
                g_free(wodim);
                if (rc == -2) canceled = 1;
                else if (rc != 0) {
                    char last[512];
                    pthread_mutex_lock(&g_burn_mu);
                    g_strlcpy(last, g_burn.last_message, sizeof(last));
                    pthread_mutex_unlock(&g_burn_mu);
                    snprintf(failmsg, sizeof(failmsg), "刻录失败%s%s", last[0] ? "：" : "", last);
                }
            }
        }
    }

    if (canceled) rc = -2;
    if (temp_iso) {
        unlink(temp_iso);
        g_free(temp_iso);
    }
    const char *final_state = canceled ? "canceled" : (rc == 0 ? "done" : "failed");
    const char *final_msg;
    if (canceled) final_msg = "已取消";
    else if (rc == 0) {
        if (strcmp(mode, "erase") == 0) final_msg = dummy ? "模拟擦除完成" : "光盘擦除完成";
        else if (strcmp(target_type, "usb") == 0) final_msg = "U 盘写入完成";
        else final_msg = dummy ? "模拟刻录完成（未写入激光）" : "刻录完成";
    } else final_msg = failmsg[0] ? failmsg : "操作失败";

    pthread_mutex_lock(&g_burn_mu);
    g_burn.active = 0;
    g_burn.pid = 0;
    g_burn.canceled = 0;
    g_burn.temp_iso = NULL;
    g_burn.percent = rc == 0 ? 100 : g_burn.percent;
    g_strlcpy(g_burn.state, final_state, sizeof(g_burn.state));
    g_strlcpy(g_burn.last_message, final_msg, sizeof(g_burn.last_message));
    int final_pct = g_burn.percent;
    g_free(g_burn.path); g_burn.path = NULL;
    g_free(g_burn.device); g_burn.device = NULL;
    g_free(g_burn.label); g_burn.label = NULL;
    pthread_mutex_unlock(&g_burn_mu);

    burn_emit(id, final_state, final_pct, NULL, final_msg, rc);
    return NULL;
}

static int burn_validate_device(json_object *params, char **err_code, char **err_msg)
{
    const char *device = param_str(params, "device");
    if (!device || !burn_device_name_ok(device)) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "无效的光驱设备");
        return 0;
    }
    struct stat st;
    if (stat(device, &st) != 0 || !S_ISBLK(st.st_mode)) {
        set_error(err_code, err_msg, "NO_DEVICE", "光驱设备不存在");
        return 0;
    }
    if (burn_device_mounted(device)) {
        set_error(err_code, err_msg, "BUSY", "光驱已挂载，请先卸载光盘");
        return 0;
    }
    return 1;
}

static int burn_validate_usb(json_object *params, char **err_code, char **err_msg)
{
    const char *device = param_str(params, "device");
    if (!device || !*device) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "无效的 USB 设备");
        return 0;
    }
    const char *testimg = burn_test_usb_image();
    if (testimg && strcmp(device, testimg) == 0) {
        struct stat st;
        if (stat(device, &st) != 0 || !S_ISREG(st.st_mode)) {
            set_error(err_code, err_msg, "NO_DEVICE", "测试 U 盘镜像不存在");
            return 0;
        }
        return 1;
    }
    if (!burn_device_name_sd_ok(device)) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "无效的 USB 设备");
        return 0;
    }
    struct stat st;
    if (stat(device, &st) != 0 || !S_ISBLK(st.st_mode)) {
        set_error(err_code, err_msg, "NO_DEVICE", "USB 设备不存在");
        return 0;
    }
    const char *name = device + 5;
    if (!burn_usb_block(name)) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "不是 USB 可移动设备");
        return 0;
    }
    if (burn_block_readonly(name)) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "U 盘为只读，无法写入");
        return 0;
    }
    if (burn_device_mounted_tree(device)) {
        set_error(err_code, err_msg, "BUSY", "U 盘已挂载，请先卸载所有分区");
        return 0;
    }
    return 1;
}

static void burn_sanitize_label(const char *src, const char *fallback, char *dst, size_t dstsz)
{
    if (!src || !*src) src = fallback ? fallback : "";
    size_t j = 0;
    for (const char *p = src; *p && j + 1 < dstsz && j < 32; p++) {
        unsigned char c = (unsigned char)*p;
        if (c >= 32 && c < 127) dst[j++] = (char)c;
        else if (c >= 0x80) dst[j++] = (char)c;
    }
    while (j > 0 && dst[j - 1] == ' ') j--;
    dst[j] = '\0';
    if (j == 0) g_strlcpy(dst, "OK_DE_DATA", dstsz);
}

static json_object *burn_start(json_object *params, char **err_code, char **err_msg)
{
    const char *tt = param_str(params, "targetType");
    if (!tt || !*tt) tt = "optical";
    int is_usb = strcmp(tt, "usb") == 0;
    if (is_usb) {
        if (!burn_validate_usb(params, err_code, err_msg)) return NULL;
    } else if (strcmp(tt, "optical") == 0) {
        if (!burn_validate_device(params, err_code, err_msg)) return NULL;
    } else {
        set_error(err_code, err_msg, "INVALID_PARAMS", "无效的目标类型");
        return NULL;
    }
    const char *mode = param_str(params, "mode");
    if (!mode || !*mode) mode = "iso";
    if (strcmp(mode, "iso") != 0 && strcmp(mode, "folder") != 0) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "mode 只能是 iso 或 folder");
        return NULL;
    }
    const char *path = param_str(params, "path");
    if (!path || !*path) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "请选择要刻录的镜像或文件夹");
        return NULL;
    }
    if (!path_allowed(path)) {
        set_error(err_code, err_msg, "AUTH_DENIED", "路径不在允许范围内");
        return NULL;
    }
    struct stat st;
    if (stat(path, &st) != 0) {
        set_error(err_code, err_msg, "NOT_FOUND", g_strerror(errno));
        return NULL;
    }
    if (strcmp(mode, "iso") == 0) {
        if (!S_ISREG(st.st_mode)) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "镜像不是普通文件");
            return NULL;
        }
        if (st.st_size <= 0) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "镜像文件为空");
            return NULL;
        }
    } else if (!S_ISDIR(st.st_mode)) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "请选择文件夹");
        return NULL;
    }
    int speed = param_int(params, "speed", 0);
    if (speed < 0 || speed > 64) speed = 0;
    if (is_usb) speed = 0;
    const char *wm = param_str(params, "writeMode");
    if (is_usb || !wm || (strcmp(wm, "dao") != 0 && strcmp(wm, "tao") != 0)) wm = "auto";
    const char *label_param = param_str(params, "label");
    char *base = g_path_get_basename(path);
    char label[64];
    burn_sanitize_label(label_param, base, label, sizeof(label));
    g_free(base);

    const char *device = param_str(params, "device");
    pthread_mutex_lock(&g_burn_mu);
    if (g_burn.active) {
        pthread_mutex_unlock(&g_burn_mu);
        set_error(err_code, err_msg, "BUSY", "已有刻录任务正在进行");
        return NULL;
    }
    g_burn.active = 1;
    g_burn.canceled = 0;
    g_burn.pid = 0;
    g_burn.seq++;
    snprintf(g_burn.job_id, sizeof(g_burn.job_id), "burn-%lu-%ld", g_burn.seq, (long)time(NULL));
    g_strlcpy(g_burn.mode, mode, sizeof(g_burn.mode));
    g_free(g_burn.path); g_burn.path = g_strdup(path);
    g_free(g_burn.device); g_burn.device = g_strdup(device);
    g_free(g_burn.label); g_burn.label = g_strdup(label);
    g_burn.speed = speed;
    g_strlcpy(g_burn.write_mode, wm, sizeof(g_burn.write_mode));
    g_strlcpy(g_burn.target_type, tt, sizeof(g_burn.target_type));
    g_burn.dummy = is_usb ? 0 : param_bool(params, "dummy", FALSE);
    g_burn.eject = is_usb ? 0 : param_bool(params, "eject", FALSE);
    g_burn.total_bytes = 0;
    g_burn.erase_mode[0] = '\0';
    g_burn.percent = 0;
    g_strlcpy(g_burn.state, "starting", sizeof(g_burn.state));
    g_burn.last_message[0] = '\0';
    char jobid[48];
    g_strlcpy(jobid, g_burn.job_id, sizeof(jobid));
    pthread_mutex_unlock(&g_burn_mu);

    GThread *th = g_thread_new("okde-burn", burn_job_thread, NULL);
    g_thread_unref(th);
    json_object *res = json_object_new_object();
    json_object_object_add(res, "jobId", json_object_new_string(jobid));
    return res;
}

static json_object *burn_erase(json_object *params, char **err_code, char **err_msg)
{
    if (!burn_validate_device(params, err_code, err_msg)) return NULL;
    const char *em = param_str(params, "mode");
    if (!em || strcmp(em, "all") != 0) em = "fast";
    const char *device = param_str(params, "device");
    pthread_mutex_lock(&g_burn_mu);
    if (g_burn.active) {
        pthread_mutex_unlock(&g_burn_mu);
        set_error(err_code, err_msg, "BUSY", "已有刻录任务正在进行");
        return NULL;
    }
    g_burn.active = 1;
    g_burn.canceled = 0;
    g_burn.pid = 0;
    g_burn.seq++;
    snprintf(g_burn.job_id, sizeof(g_burn.job_id), "burn-%lu-%ld", g_burn.seq, (long)time(NULL));
    g_strlcpy(g_burn.mode, "erase", sizeof(g_burn.mode));
    g_strlcpy(g_burn.target_type, "optical", sizeof(g_burn.target_type));
    g_free(g_burn.path); g_burn.path = NULL;
    g_free(g_burn.device); g_burn.device = g_strdup(device);
    g_free(g_burn.label); g_burn.label = NULL;
    g_burn.speed = 0;
    g_burn.write_mode[0] = '\0';
    g_burn.dummy = 0;
    g_burn.eject = 0;
    g_strlcpy(g_burn.erase_mode, em, sizeof(g_burn.erase_mode));
    g_burn.percent = 0;
    g_strlcpy(g_burn.state, "starting", sizeof(g_burn.state));
    g_burn.last_message[0] = '\0';
    char jobid[48];
    g_strlcpy(jobid, g_burn.job_id, sizeof(jobid));
    pthread_mutex_unlock(&g_burn_mu);

    GThread *th = g_thread_new("okde-burn", burn_job_thread, NULL);
    g_thread_unref(th);
    json_object *res = json_object_new_object();
    json_object_object_add(res, "jobId", json_object_new_string(jobid));
    return res;
}

static json_object *burn_cancel(void)
{
    pthread_mutex_lock(&g_burn_mu);
    int active = g_burn.active;
    pid_t pid = active ? g_burn.pid : 0;
    if (active) g_burn.canceled = 1;
    pthread_mutex_unlock(&g_burn_mu);
    if (pid > 0) kill(-pid, SIGTERM);
    json_object *res = json_object_new_object();
    json_object_object_add(res, "canceled", json_object_new_boolean(active));
    return res;
}

static json_object *burn_status(void)
{
    pthread_mutex_lock(&g_burn_mu);
    json_object *res = json_object_new_object();
    json_object_object_add(res, "active", json_object_new_boolean(g_burn.active));
    json_object_object_add(res, "jobId", json_object_new_string(g_burn.job_id));
    json_object_object_add(res, "state", json_object_new_string(g_burn.state));
    json_object_object_add(res, "percent", json_object_new_int(g_burn.percent));
    json_object_object_add(res, "message", json_object_new_string(g_burn.last_message));
    json_object_object_add(res, "targetType", json_object_new_string(g_burn.target_type));
    pthread_mutex_unlock(&g_burn_mu);
    return res;
}


/* ------------------------------------------------------------------ */
/* Screen recording                                                   */
/* ------------------------------------------------------------------ */

struct record_job {
    int active;
    int stopping;
    pid_t pid;
    unsigned long seq;
    char job_id[48];
    char mode[16];
    char audio[16];
    char display[128];
    int x, y, w, h, fps, draw_mouse;
    char *output;
    char *log_path;
    time_t started_at;
    time_t stopped_at;
    char state[24];
    char last_message[512];
    long long final_size;
};

static struct record_job g_record = {0};
static pthread_mutex_t g_record_mu = PTHREAD_MUTEX_INITIALIZER;

static int record_screen_size(int *w, int *h)
{
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) return -1;
    int s = DefaultScreen(dpy);
    *w = DisplayWidth(dpy, s);
    *h = DisplayHeight(dpy, s);
    XCloseDisplay(dpy);
    return 0;
}

static void record_grab_input(const char *display, int x, int y, char *out, size_t outsz)
{
    char disp[120];
    g_strlcpy(disp, (display && *display) ? display : ":0", sizeof(disp));
    const char *colon = strrchr(disp, ':');
    if (colon && !strchr(colon, '.')) {
        size_t len = strlen(disp);
        if (len + 2 < sizeof(disp)) {
            disp[len] = '.';
            disp[len + 1] = '0';
            disp[len + 2] = '\0';
        }
    }
    snprintf(out, outsz, "%s+%d,%d", disp, x, y);
}

static char *record_timestamp(void)
{
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    return g_strdup_printf("%04d%02d%02d-%02d%02d%02d",
                           tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
                           tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
}

static char *record_default_dir(void)
{
    const char *home = g_getenv("HOME");
    if (!home || !*home) home = "/tmp";
    char *videos = g_strdup_printf("%s/Videos", home);
    if (access(videos, F_OK) != 0) mkdir(videos, 0755);
    if (access(videos, W_OK) == 0) return videos;
    g_free(videos);
    return g_strdup(home);
}

static char *record_unique_path(const char *path)
{
    if (!path || access(path, F_OK) != 0) return g_strdup(path ? path : "");
    size_t len = strlen(path);
    size_t base_len = len;
    if (len >= 4 && g_ascii_strcasecmp(path + len - 4, ".mp4") == 0) base_len = len - 4;
    for (int i = 1; i < 1000; i++) {
        char *cand = g_strdup_printf("%.*s-%d.mp4", (int)base_len, path, i);
        if (access(cand, F_OK) != 0) return cand;
        g_free(cand);
    }
    char *ts = record_timestamp();
    char *cand = g_strdup_printf("%.*s-%s.mp4", (int)base_len, path, ts);
    g_free(ts);
    return cand;
}

static char *record_resolve_output(const char *raw, char **err_code, char **err_msg)
{
    char *dir = record_default_dir();
    char *ts = record_timestamp();
    char *defname = g_strdup_printf("ok-de-record-%s.mp4", ts);
    char *path = NULL;

    if (!raw || !*raw) {
        path = g_strdup_printf("%s/%s", dir, defname);
    } else {
        if (!path_allowed(raw)) {
            set_error(err_code, err_msg, "AUTH_DENIED", "保存路径不在允许范围内");
            g_free(dir); g_free(ts); g_free(defname);
            return NULL;
        }
        struct stat st;
        if (stat(raw, &st) == 0 && S_ISDIR(st.st_mode)) {
            path = g_strdup_printf("%s/%s", raw, defname);
        } else {
            size_t len = strlen(raw);
            if (len > 0 && raw[len - 1] == '/') {
                path = g_strdup_printf("%s%s", raw, defname);
            } else {
                path = g_strdup(raw);
                size_t plen = strlen(path);
                if (plen < 4 || g_ascii_strcasecmp(path + plen - 4, ".mp4") != 0) {
                    char *tmp = g_strdup_printf("%s.mp4", path);
                    g_free(path);
                    path = tmp;
                }
            }
        }
        if (!path_allowed(path)) {
            set_error(err_code, err_msg, "AUTH_DENIED", "保存路径不在允许范围内");
            g_free(path); g_free(dir); g_free(ts); g_free(defname);
            return NULL;
        }
        char *parent = g_path_get_dirname(path);
        struct stat pst;
        if (stat(parent, &pst) != 0 || !S_ISDIR(pst.st_mode)) {
            set_error(err_code, err_msg, "NOT_FOUND", "保存目录不存在");
            g_free(parent); g_free(path); g_free(dir); g_free(ts); g_free(defname);
            return NULL;
        }
        if (access(parent, W_OK) != 0) {
            set_error(err_code, err_msg, "AUTH_DENIED", "保存目录不可写");
            g_free(parent); g_free(path); g_free(dir); g_free(ts); g_free(defname);
            return NULL;
        }
        g_free(parent);
    }
    char *unique = record_unique_path(path);
    g_free(path);
    g_free(dir);
    g_free(ts);
    g_free(defname);
    return unique;
}

static void record_log_tail(const char *path, char *out, size_t outsz)
{
    if (!out || outsz == 0) return;
    out[0] = '\0';
    if (!path || !*path) return;
    FILE *f = fopen(path, "r");
    if (!f) return;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return; }
    long sz = ftell(f);
    if (sz <= 0) { fclose(f); return; }
    long start = sz > 4096 ? sz - 4096 : 0;
    fseek(f, start, SEEK_SET);
    char buf[4097];
    size_t n = fread(buf, 1, 4096, f);
    fclose(f);
    buf[n] = '\0';
    char *end = buf + n;
    while (end > buf && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' ' || end[-1] == '\t'))
        *--end = '\0';
    if (end == buf) return;
    char *line = end;
    while (line > buf && line[-1] != '\n') line--;
    size_t ll = strlen(line);
    while (ll > 0 && (line[ll - 1] == '\r' || line[ll - 1] == ' ' || line[ll - 1] == '\t'))
        line[--ll] = '\0';
    g_strlcpy(out, line, outsz);
}

static void record_emit(const char *job_id, const char *state, const char *message, long long size)
{
    json_object *p = json_object_new_object();
    json_object_object_add(p, "jobId", json_object_new_string(job_id ? job_id : ""));
    json_object_object_add(p, "state", json_object_new_string(state ? state : ""));
    if (message) json_object_object_add(p, "message", json_object_new_string(message));
    if (size >= 0) json_object_object_add(p, "fileSize", json_object_new_int64((int64_t)size));
    broadcast_event("record.event", p);
}

static gpointer record_monitor_thread(gpointer data)
{
    (void)data;
    char id[48];
    char *log_path = NULL, *output = NULL;
    pid_t pid;
    pthread_mutex_lock(&g_record_mu);
    g_strlcpy(id, g_record.job_id, sizeof(id));
    pid = g_record.pid;
    log_path = g_record.log_path ? g_strdup(g_record.log_path) : NULL;
    output = g_record.output ? g_strdup(g_record.output) : NULL;
    pthread_mutex_unlock(&g_record_mu);

    int status = 0;
    pid_t w;
    do { w = waitpid(pid, &status, 0); } while (w < 0 && errno == EINTR);

    int stopping;
    pthread_mutex_lock(&g_record_mu);
    stopping = g_record.stopping;
    g_record.active = 0;
    g_record.pid = 0;
    g_record.stopping = 0;
    g_record.stopped_at = time(NULL);
    pthread_mutex_unlock(&g_record_mu);

    char tail[400];
    record_log_tail(log_path, tail, sizeof(tail));
    long long fsize = 0;
    struct stat st;
    if (output && stat(output, &st) == 0) fsize = (long long)st.st_size;

    const char *state;
    char msg[700];
    int exited_ok = (w == pid && WIFEXITED(status));
    if (stopping) {
        if (exited_ok && fsize > 0) {
            state = "done";
            snprintf(msg, sizeof(msg), "录制完成：%s", output ? output : "");
        } else {
            state = "failed";
            snprintf(msg, sizeof(msg), "录制结束但未生成有效文件%s%s",
                     tail[0] ? "：" : "", tail);
        }
    } else if (exited_ok && WEXITSTATUS(status) == 0 && fsize > 0) {
        state = "done";
        snprintf(msg, sizeof(msg), "录制完成：%s", output ? output : "");
    } else {
        state = "failed";
        snprintf(msg, sizeof(msg), "录制异常结束%s%s", tail[0] ? "：" : "", tail);
    }

    pthread_mutex_lock(&g_record_mu);
    g_strlcpy(g_record.state, state, sizeof(g_record.state));
    g_strlcpy(g_record.last_message, msg, sizeof(g_record.last_message));
    g_record.final_size = fsize;
    pthread_mutex_unlock(&g_record_mu);

    if (log_path) unlink(log_path);
    record_emit(id, state, msg, fsize);
    g_free(log_path);
    g_free(output);
    return NULL;
}

struct record_audio_probe {
    int available;
    int has_mic;
    int has_sys;
    char mic[256];
    char sys[256];
};

static char *record_run_text(char *const argv[], int *status_out)
{
    int pfd[2];
    if (pipe(pfd) != 0) return NULL;
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return NULL;
    }
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], STDOUT_FILENO);
        close(pfd[1]);
        int dn = open("/dev/null", O_RDONLY);
        if (dn >= 0) {
            dup2(dn, STDIN_FILENO);
            if (dn > 2) close(dn);
        }
        int en = open("/dev/null", O_WRONLY);
        if (en >= 0) {
            dup2(en, STDERR_FILENO);
            if (en > 2) close(en);
        }
        char **envp = burn_child_env();
        execve(argv[0], argv, envp ? envp : environ);
        _exit(127);
    }
    close(pfd[1]);
    const size_t cap = 256 * 1024;
    char *out = g_malloc(cap);
    size_t len = 0;
    out[0] = '\0';
    char buf[1024];
    for (;;) {
        ssize_t r = read(pfd[0], buf, sizeof(buf));
        if (r > 0) {
            if (len + (size_t)r + 1 < cap) {
                memcpy(out + len, buf, (size_t)r);
                len += (size_t)r;
                out[len] = '\0';
            }
            continue;
        }
        if (r < 0 && errno == EINTR) continue;
        break;
    }
    close(pfd[0]);
    int status = 0;
    pid_t w;
    do { w = waitpid(pid, &status, 0); } while (w < 0 && errno == EINTR);
    if (status_out) {
        if (w == pid && WIFEXITED(status)) *status_out = WEXITSTATUS(status);
        else *status_out = -1;
    }
    return out;
}

static void record_probe_audio(const char *ff, struct record_audio_probe *p)
{
    memset(p, 0, sizeof(*p));
    if (!ff || !*ff) return;

    char *ff_argv[] = { (char *)ff, (char *)"-hide_banner", (char *)"-devices", NULL };
    int st = -1;
    char *devout = record_run_text(ff_argv, &st);
    int has_pulse_dev = devout && strstr(devout, "pulse") != NULL;
    g_free(devout);
    if (!has_pulse_dev) return;

    char *pactl = burn_find_program("pactl");
    if (!pactl) return;

    char *info_argv[] = { pactl, (char *)"info", NULL };
    char *info = record_run_text(info_argv, &st);
    if (!info || st != 0) {
        g_free(info);
        g_free(pactl);
        return;
    }

    char default_sink[256] = "";
    char default_source[256] = "";
    char *save = NULL;
    for (char *line = strtok_r(info, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        if (strncmp(line, "Default Sink:", 13) == 0) {
            g_strlcpy(default_sink, g_strstrip(line + 13), sizeof(default_sink));
        } else if (strncmp(line, "Default Source:", 15) == 0) {
            g_strlcpy(default_source, g_strstrip(line + 15), sizeof(default_source));
        }
    }
    g_free(info);

    char *src_argv[] = { pactl, (char *)"list", (char *)"short", (char *)"sources", NULL };
    char *srcs = record_run_text(src_argv, &st);
    g_free(pactl);
    if (!srcs || st != 0) {
        g_free(srcs);
        return;
    }

    char first_mic[256] = "";
    char first_mon[256] = "";
    char sink_mon[300] = "";
    if (default_sink[0]) {
        snprintf(sink_mon, sizeof(sink_mon), "%s.monitor", default_sink);
    }
    save = NULL;
    for (char *line = strtok_r(srcs, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char idx[32] = "";
        char name[256] = "";
        if (sscanf(line, "%31s %255s", idx, name) != 2) continue;
        size_t len = strlen(name);
        int is_mon = len > 8 && strcmp(name + len - 8, ".monitor") == 0;
        if (is_mon) {
            if (!first_mon[0]) g_strlcpy(first_mon, name, sizeof(first_mon));
            if (sink_mon[0] && strcmp(name, sink_mon) == 0) {
                g_strlcpy(p->sys, name, sizeof(p->sys));
            }
        } else if (!first_mic[0]) {
            g_strlcpy(first_mic, name, sizeof(first_mic));
        }
    }
    g_free(srcs);

    size_t dlen = strlen(default_source);
    int default_src_is_mon = dlen > 8 && strcmp(default_source + dlen - 8, ".monitor") == 0;
    if (default_source[0] && !default_src_is_mon) {
        g_strlcpy(p->mic, default_source, sizeof(p->mic));
    } else if (first_mic[0]) {
        g_strlcpy(p->mic, first_mic, sizeof(p->mic));
    }
    if (!p->sys[0] && first_mon[0]) {
        g_strlcpy(p->sys, first_mon, sizeof(p->sys));
    }
    p->has_mic = p->mic[0] != '\0';
    p->has_sys = p->sys[0] != '\0';
    p->available = p->has_mic || p->has_sys;
}

static json_object *record_info(void)
{
    json_object *res = json_object_new_object();
    char *ff = burn_find_program("ffmpeg");
    json_object_object_add(res, "hasFfmpeg", json_object_new_boolean(ff != NULL));
    json_object_object_add(res, "ffmpegPath", json_object_new_string(ff ? ff : ""));
    struct record_audio_probe ap;
    memset(&ap, 0, sizeof(ap));
    if (ff) record_probe_audio(ff, &ap);
    g_free(ff);
    json_object_object_add(res, "audioAvailable", json_object_new_boolean(ap.available));
    json_object_object_add(res, "audioMic", json_object_new_boolean(ap.has_mic));
    json_object_object_add(res, "audioSystem", json_object_new_boolean(ap.has_sys));
    json_object_object_add(res, "micSource", json_object_new_string(ap.mic));
    json_object_object_add(res, "systemSource", json_object_new_string(ap.sys));
    const char *audio_default = ap.has_sys ? "system" : (ap.has_mic ? "mic" : "none");
    json_object_object_add(res, "audioDefault", json_object_new_string(audio_default));
    const char *disp = g_getenv("DISPLAY");
    json_object_object_add(res, "display", json_object_new_string(disp ? disp : ""));
    int sw = 0, sh = 0;
    int ok = record_screen_size(&sw, &sh) == 0;
    json_object_object_add(res, "screenOk", json_object_new_boolean(ok));
    json_object_object_add(res, "screenWidth", json_object_new_int(sw));
    json_object_object_add(res, "screenHeight", json_object_new_int(sh));
    const char *home = g_getenv("HOME");
    if (!home || !*home) home = "/tmp";
    char *dir = g_strdup_printf("%s/Videos", home);
    json_object_object_add(res, "videosDir", json_object_new_string(dir));
    g_free(dir);
    return res;
}

static json_object *record_status(void)
{
    json_object *res = json_object_new_object();
    pthread_mutex_lock(&g_record_mu);
    json_object_object_add(res, "active", json_object_new_boolean(g_record.active));
    json_object_object_add(res, "stopping", json_object_new_boolean(g_record.stopping));
    json_object_object_add(res, "jobId", json_object_new_string(g_record.job_id));
    json_object_object_add(res, "state", json_object_new_string(g_record.state));
    json_object_object_add(res, "message", json_object_new_string(g_record.last_message));
    json_object_object_add(res, "mode", json_object_new_string(g_record.mode));
    json_object_object_add(res, "audio", json_object_new_string(g_record.audio));
    json_object_object_add(res, "x", json_object_new_int(g_record.x));
    json_object_object_add(res, "y", json_object_new_int(g_record.y));
    json_object_object_add(res, "width", json_object_new_int(g_record.w));
    json_object_object_add(res, "height", json_object_new_int(g_record.h));
    json_object_object_add(res, "fps", json_object_new_int(g_record.fps));
    json_object_object_add(res, "drawMouse", json_object_new_boolean(g_record.draw_mouse));
    json_object_object_add(res, "outputPath", json_object_new_string(g_record.output ? g_record.output : ""));
    json_object_object_add(res, "startedAt", json_object_new_int64((int64_t)g_record.started_at));
    json_object_object_add(res, "fileSize", json_object_new_int64(g_record.final_size));
    int elapsed = 0;
    if (g_record.started_at > 0) {
        time_t end = g_record.active ? time(NULL) : (g_record.stopped_at ? g_record.stopped_at : time(NULL));
        elapsed = (int)(end - g_record.started_at);
        if (elapsed < 0) elapsed = 0;
    }
    json_object_object_add(res, "elapsed", json_object_new_int(elapsed));
    pthread_mutex_unlock(&g_record_mu);
    return res;
}

static json_object *record_start(json_object *params, char **err_code, char **err_msg)
{
    pthread_mutex_lock(&g_record_mu);
    int already = g_record.active;
    pthread_mutex_unlock(&g_record_mu);
    if (already) {
        set_error(err_code, err_msg, "BUSY", "已有录制任务正在进行");
        return NULL;
    }

    const char *mode = param_str(params, "mode");
    if (!mode || !*mode) mode = "full";
    if (strcmp(mode, "full") != 0 && strcmp(mode, "region") != 0) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "mode 只能是 full 或 region");
        return NULL;
    }
    int sw = 0, sh = 0;
    if (record_screen_size(&sw, &sh) != 0) {
        set_error(err_code, err_msg, "NO_DISPLAY", "无法连接 X 显示器");
        return NULL;
    }
    int x = 0, y = 0, w = sw, h = sh;
    if (strcmp(mode, "region") == 0) {
        x = param_int(params, "x", -1);
        y = param_int(params, "y", -1);
        w = param_int(params, "width", 0);
        h = param_int(params, "height", 0);
        if (x < 0 || y < 0 || w < 2 || h < 2 || x + w > sw || y + h > sh) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "无效的录制区域");
            return NULL;
        }
        w &= ~1;
        h &= ~1;
        if (w < 2 || h < 2) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "无效的录制区域");
            return NULL;
        }
    }
    int fps = param_int(params, "fps", 24);
    if (fps < 5) fps = 5;
    if (fps > 60) fps = 60;
    int draw_mouse = param_bool(params, "drawMouse", TRUE) ? 1 : 0;
    const char *rawpath = param_str(params, "path");
    char *output = record_resolve_output(rawpath, err_code, err_msg);
    if (!output) return NULL;
    char *ff = burn_find_program("ffmpeg");
    if (!ff) {
        set_error(err_code, err_msg, "NO_FFMPEG", "未找到 ffmpeg，请安装 ffmpeg");
        g_free(output);
        return NULL;
    }
    const char *audio = param_str(params, "audio");
    if (!audio || !*audio) audio = "none";
    if (strcmp(audio, "mic+system") == 0) audio = "both";
    int want_mic = 0, want_sys = 0;
    if (strcmp(audio, "none") == 0) {
        want_mic = want_sys = 0;
    } else if (strcmp(audio, "mic") == 0) {
        want_mic = 1;
    } else if (strcmp(audio, "system") == 0) {
        want_sys = 1;
    } else if (strcmp(audio, "both") == 0) {
        want_mic = want_sys = 1;
    } else {
        set_error(err_code, err_msg, "INVALID_PARAMS", "audio 只能是 none、mic、system 或 both");
        g_free(output); g_free(ff);
        return NULL;
    }
    struct record_audio_probe ap;
    memset(&ap, 0, sizeof(ap));
    if (want_mic || want_sys) {
        record_probe_audio(ff, &ap);
        if ((want_mic && !ap.has_mic) || (want_sys && !ap.has_sys)) {
            if (want_sys && !ap.has_sys)
                set_error(err_code, err_msg, "NO_AUDIO", "未检测到系统声音采集源（需要 PulseAudio/PipeWire）");
            else
                set_error(err_code, err_msg, "NO_AUDIO", "未检测到麦克风采集源（需要 PulseAudio/PipeWire）");
            g_free(output); g_free(ff);
            return NULL;
        }
    }
    const char *disp = g_getenv("DISPLAY");
    if (!disp || !*disp) disp = ":0";
    char input[256], fpsarg[16], sizearg[32];
    record_grab_input(disp, x, y, input, sizeof(input));
    snprintf(fpsarg, sizeof(fpsarg), "%d", fps);
    snprintf(sizearg, sizeof(sizearg), "%dx%d", w, h);
    char *argv[64];
    int ac = 0;
    argv[ac++] = ff;
    argv[ac++] = (char *)"-hide_banner";
    argv[ac++] = (char *)"-loglevel";
    argv[ac++] = (char *)"info";
    argv[ac++] = (char *)"-nostdin";
    argv[ac++] = (char *)"-y";
    argv[ac++] = (char *)"-thread_queue_size";
    argv[ac++] = (char *)"512";
    argv[ac++] = (char *)"-f";
    argv[ac++] = (char *)"x11grab";
    argv[ac++] = (char *)"-draw_mouse";
    argv[ac++] = (char *)(draw_mouse ? "1" : "0");
    argv[ac++] = (char *)"-framerate";
    argv[ac++] = fpsarg;
    argv[ac++] = (char *)"-video_size";
    argv[ac++] = sizearg;
    argv[ac++] = (char *)"-i";
    argv[ac++] = input;
    if (want_mic) {
        argv[ac++] = (char *)"-thread_queue_size";
        argv[ac++] = (char *)"512";
        argv[ac++] = (char *)"-f";
        argv[ac++] = (char *)"pulse";
        argv[ac++] = (char *)"-i";
        argv[ac++] = ap.mic;
    }
    if (want_sys) {
        argv[ac++] = (char *)"-thread_queue_size";
        argv[ac++] = (char *)"512";
        argv[ac++] = (char *)"-f";
        argv[ac++] = (char *)"pulse";
        argv[ac++] = (char *)"-i";
        argv[ac++] = ap.sys;
    }
    argv[ac++] = (char *)"-vf";
    argv[ac++] = (char *)"pad=ceil(iw/2)*2:ceil(ih/2)*2";
    if (want_mic || want_sys) {
        if (want_mic && want_sys) {
            argv[ac++] = (char *)"-filter_complex";
            argv[ac++] = (char *)"[1:a][2:a]amix=inputs=2:duration=longest:dropout_transition=0[aout]";
            argv[ac++] = (char *)"-map";
            argv[ac++] = (char *)"0:v:0";
            argv[ac++] = (char *)"-map";
            argv[ac++] = (char *)"[aout]";
        } else {
            argv[ac++] = (char *)"-map";
            argv[ac++] = (char *)"0:v:0";
            argv[ac++] = (char *)"-map";
            argv[ac++] = (char *)"1:a:0";
        }
        argv[ac++] = (char *)"-c:a";
        argv[ac++] = (char *)"aac";
        argv[ac++] = (char *)"-b:a";
        argv[ac++] = (char *)"128k";
    } else {
        argv[ac++] = (char *)"-an";
    }
    argv[ac++] = (char *)"-c:v";
    argv[ac++] = (char *)"libx264";
    argv[ac++] = (char *)"-preset";
    argv[ac++] = (char *)"veryfast";
    argv[ac++] = (char *)"-crf";
    argv[ac++] = (char *)"23";
    argv[ac++] = (char *)"-pix_fmt";
    argv[ac++] = (char *)"yuv420p";
    argv[ac++] = (char *)"-movflags";
    argv[ac++] = (char *)"+faststart";
    argv[ac++] = output;
    argv[ac] = NULL;

    char jobid[48];
    char *logpath = NULL;
    pthread_mutex_lock(&g_record_mu);
    if (g_record.active) {
        pthread_mutex_unlock(&g_record_mu);
        set_error(err_code, err_msg, "BUSY", "已有录制任务正在进行");
        g_free(output); g_free(ff);
        return NULL;
    }
    g_record.seq++;
    snprintf(g_record.job_id, sizeof(g_record.job_id), "record-%lu-%ld", g_record.seq, (long)time(NULL));
    g_strlcpy(jobid, g_record.job_id, sizeof(jobid));
    g_strlcpy(g_record.mode, mode, sizeof(g_record.mode));
    g_strlcpy(g_record.audio, audio, sizeof(g_record.audio));
    g_strlcpy(g_record.display, disp, sizeof(g_record.display));
    g_record.x = x; g_record.y = y; g_record.w = w; g_record.h = h;
    g_record.fps = fps;
    g_record.draw_mouse = draw_mouse;
    g_free(g_record.output); g_record.output = g_strdup(output);
    g_free(g_record.log_path);
    g_record.log_path = g_strdup_printf("/tmp/ok-de-record-%d-%lu.log", (int)getpid(), g_record.seq);
    logpath = g_strdup(g_record.log_path);
    g_record.started_at = time(NULL);
    g_record.stopped_at = 0;
    g_record.final_size = 0;
    g_record.active = 1;
    g_record.stopping = 0;
    g_record.pid = 0;
    g_strlcpy(g_record.state, "starting", sizeof(g_record.state));
    g_strlcpy(g_record.last_message, "正在启动录制...", sizeof(g_record.last_message));

    pid_t pid = fork();
    if (pid < 0) {
        g_record.active = 0;
        g_strlcpy(g_record.state, "failed", sizeof(g_record.state));
        g_strlcpy(g_record.last_message, "无法启动 ffmpeg 进程", sizeof(g_record.last_message));
        pthread_mutex_unlock(&g_record_mu);
        set_error(err_code, err_msg, "FORK_FAILED", "无法启动 ffmpeg 进程");
        g_free(logpath); g_free(output); g_free(ff);
        return NULL;
    }
    if (pid == 0) {
        setpgid(0, 0);
        int fd = open(logpath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            dup2(fd, STDOUT_FILENO);
            dup2(fd, STDERR_FILENO);
            if (fd > 2) close(fd);
        }
        int dn = open("/dev/null", O_RDONLY);
        if (dn >= 0) {
            dup2(dn, STDIN_FILENO);
            if (dn > 2) close(dn);
        }
        for (int cfd = 3; cfd < 1024; cfd++) close(cfd);
        signal(SIGPIPE, SIG_DFL);
        char **envp = burn_child_env();
        execve(ff, argv, envp ? envp : environ);
        _exit(127);
    }
    g_record.pid = pid;
    g_strlcpy(g_record.state, "recording", sizeof(g_record.state));
    g_strlcpy(g_record.last_message, "正在录制...", sizeof(g_record.last_message));
    time_t started_at = g_record.started_at;
    pthread_mutex_unlock(&g_record_mu);

    GThread *th = g_thread_new("okde-record", record_monitor_thread, NULL);
    g_thread_unref(th);
    g_free(logpath);
    g_free(ff);

    record_emit(jobid, "recording", "正在录制...", -1);
    json_object *res = json_object_new_object();
    json_object_object_add(res, "jobId", json_object_new_string(jobid));
    json_object_object_add(res, "outputPath", json_object_new_string(output));
    json_object_object_add(res, "mode", json_object_new_string(mode));
    json_object_object_add(res, "audio", json_object_new_string(audio));
    json_object_object_add(res, "x", json_object_new_int(x));
    json_object_object_add(res, "y", json_object_new_int(y));
    json_object_object_add(res, "width", json_object_new_int(w));
    json_object_object_add(res, "height", json_object_new_int(h));
    json_object_object_add(res, "fps", json_object_new_int(fps));
    json_object_object_add(res, "drawMouse", json_object_new_boolean(draw_mouse));
    json_object_object_add(res, "startedAt", json_object_new_int64((int64_t)started_at));
    json_object_object_add(res, "state", json_object_new_string("recording"));
    g_free(output);
    return res;
}

static json_object *record_stop(void)
{
    pthread_mutex_lock(&g_record_mu);
    int active = g_record.active;
    int stopping = g_record.stopping;
    pid_t pid = active ? g_record.pid : 0;
    char id[48];
    g_strlcpy(id, g_record.job_id, sizeof(id));
    char *out = g_strdup(g_record.output ? g_record.output : "");
    if (active && !stopping) {
        g_record.stopping = 1;
        g_strlcpy(g_record.state, "stopping", sizeof(g_record.state));
        g_strlcpy(g_record.last_message, "正在停止并保存视频...", sizeof(g_record.last_message));
    }
    pthread_mutex_unlock(&g_record_mu);

    json_object *res = json_object_new_object();
    if (!active) {
        json_object_object_add(res, "stopping", json_object_new_boolean(0));
        g_free(out);
        return res;
    }
    if (!stopping) {
        if (pid > 0) kill(pid, SIGINT);
        record_emit(id, "stopping", "正在停止并保存视频...", -1);
    }
    json_object_object_add(res, "stopping", json_object_new_boolean(1));
    json_object_object_add(res, "jobId", json_object_new_string(id));
    json_object_object_add(res, "outputPath", json_object_new_string(out));
    g_free(out);
    return res;
}

static char *record_screenshot_bin(void)
{
    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n > 0) {
        exe[n] = '\0';
        char *slash = strrchr(exe, '/');
        if (slash) {
            *slash = '\0';
            char *cand = g_strdup_printf("%s/ok-de-screenshot", exe);
            if (access(cand, X_OK) == 0) return cand;
            g_free(cand);
        }
    }
    return burn_find_program("ok-de-screenshot");
}

static json_object *pick_region_impl(char **err_code, char **err_msg)
{
    char *bin = record_screenshot_bin();
    if (!bin) {
        set_error(err_code, err_msg, "NOT_FOUND", "未找到区域选择组件 ok-de-screenshot");
        return NULL;
    }
    int pfd[2];
    if (pipe(pfd) != 0) {
        set_error(err_code, err_msg, "PIPE_FAILED", strerror(errno));
        g_free(bin);
        return NULL;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]); close(pfd[1]);
        set_error(err_code, err_msg, "FORK_FAILED", "无法启动区域选择");
        g_free(bin);
        return NULL;
    }
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], STDOUT_FILENO);
        close(pfd[1]);
        int dn = open("/dev/null", O_RDONLY);
        if (dn >= 0) {
            dup2(dn, STDIN_FILENO);
            if (dn > 2) close(dn);
        }
        char *argv[] = { bin, (char *)"--geometry", NULL };
        char **envp = burn_child_env();
        execve(bin, argv, envp ? envp : environ);
        _exit(127);
    }
    close(pfd[1]);
    char buf[256];
    size_t total = 0;
    while (total + 1 < sizeof(buf)) {
        ssize_t r = read(pfd[0], buf + total, sizeof(buf) - 1 - total);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;
        total += (size_t)r;
    }
    close(pfd[0]);
    buf[total] = '\0';
    int status = 0;
    pid_t w;
    do { w = waitpid(pid, &status, 0); } while (w < 0 && errno == EINTR);
    g_free(bin);

    json_object *res = json_object_new_object();
    if (w == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        int x = 0, y = 0, rw = 0, rh = 0;
        if (sscanf(buf, "%d %d %d %d", &x, &y, &rw, &rh) == 4) {
            rw &= ~1;
            rh &= ~1;
        }
        if (rw > 1 && rh > 1) {
            json_object_object_add(res, "canceled", json_object_new_boolean(0));
            json_object_object_add(res, "x", json_object_new_int(x));
            json_object_object_add(res, "y", json_object_new_int(y));
            json_object_object_add(res, "width", json_object_new_int(rw));
            json_object_object_add(res, "height", json_object_new_int(rh));
            return res;
        }
        json_object_put(res);
        set_error(err_code, err_msg, "REGION_FAILED", "区域选择结果无效");
        return NULL;
    }
    if (w == pid && WIFEXITED(status) && WEXITSTATUS(status) == 2) {
        json_object_object_add(res, "canceled", json_object_new_boolean(1));
        return res;
    }
    json_object_put(res);
    set_error(err_code, err_msg, "REGION_FAILED", "区域选择失败");
    return NULL;
}

static json_object *record_pick_region(char **err_code, char **err_msg)
{
    pthread_mutex_lock(&g_record_mu);
    int active = g_record.active;
    pthread_mutex_unlock(&g_record_mu);
    if (active) {
        set_error(err_code, err_msg, "BUSY", "录制中不能更改区域");
        return NULL;
    }
    return pick_region_impl(err_code, err_msg);
}

static void record_shutdown(void)
{
    pthread_mutex_lock(&g_record_mu);
    pid_t pid = g_record.active ? g_record.pid : 0;
    pthread_mutex_unlock(&g_record_mu);
    if (pid > 0) kill(pid, SIGINT);
}

/* ------------------------------------------------------------------ */
/* Live streaming                                                     */
/* ------------------------------------------------------------------ */

struct live_job {
    int active;
    int stopping;
    pid_t pid;
    unsigned long seq;
    char job_id[48];
    char source[16];
    char audio[16];
    char display[128];
    int x, y, w, h, fps, draw_mouse, bitrate;
    char resolution[24];
    char camera[128];
    char *target;
    char *target_mask;
    char *key;
    time_t started_at;
    time_t stopped_at;
    char state[24];
    char last_message[512];
};

static struct live_job g_live = {0};
static pthread_mutex_t g_live_mu = PTHREAD_MUTEX_INITIALIZER;

static int live_camera_valid(const char *path)
{
    if (!path || strncmp(path, "/dev/video", 10) != 0) return 0;
    const char *p = path + 10;
    if (!*p) return 0;
    for (; *p; p++) {
        if (*p < '0' || *p > '9') return 0;
    }
    return access(path, R_OK) == 0;
}

static int live_first_camera(char *out, size_t outsz)
{
    for (int i = 0; i < 32; i++) {
        char cand[32];
        snprintf(cand, sizeof(cand), "/dev/video%d", i);
        if (live_camera_valid(cand)) {
            g_strlcpy(out, cand, outsz);
            return 0;
        }
    }
    return -1;
}

static void live_add_cameras(json_object *res)
{
    json_object *arr = json_object_new_array();
    for (int i = 0; i < 32; i++) {
        char cand[32];
        snprintf(cand, sizeof(cand), "/dev/video%d", i);
        if (live_camera_valid(cand))
            json_object_array_add(arr, json_object_new_string(cand));
    }
    json_object_object_add(res, "cameras", arr);
}

static char *live_replace_all(const char *src, const char *needle, const char *repl)
{
    if (!src) return g_strdup("");
    if (!needle || !*needle) return g_strdup(src);
    if (!repl) repl = "";
    size_t nlen = strlen(needle);
    GString *out = g_string_new(NULL);
    const char *p = src;
    while (*p) {
        const char *hit = strstr(p, needle);
        if (!hit) {
            g_string_append(out, p);
            break;
        }
        for (const char *q = p; q < hit; q++) g_string_append_c(out, *q);
        g_string_append(out, repl);
        p = hit + nlen;
    }
    return g_string_free(out, FALSE);
}

static char *live_mask_target(const char *target)
{
    if (!target) return g_strdup("");
    const char *scheme = strstr(target, "://");
    if (!scheme) return g_strdup("***");
    const char *host = scheme + 3;
    const char *slash = strchr(host, '/');
    if (!slash) return g_strdup_printf("%s/***", target);
    return g_strdup_printf("%.*s/***", (int)(slash - target), target);
}

static char *live_scrub_secret(const char *text, const char *secret, const char *mask, const char *key)
{
    char *out = live_replace_all(text ? text : "", secret, mask ? mask : "***");
    if (key && strlen(key) >= 3) {
        char *next = live_replace_all(out, key, "***");
        g_free(out);
        out = next;
    }
    return out;
}

static int live_url_scheme_ok(const char *url)
{
    const char *sep = strstr(url, "://");
    if (!sep) return 0;
    size_t slen = (size_t)(sep - url);
    if (!((slen == 4 && strncmp(url, "rtmp", 4) == 0) ||
          (slen == 5 && strncmp(url, "rtmps", 5) == 0) ||
          (slen == 6 && strncmp(url, "rtmpt", 6) == 0) ||
          (slen == 7 && strncmp(url, "rtmpts", 7) == 0)))
        return 0;
    const char *host = sep + 3;
    if (!*host || *host == '/' || *host == '?' || *host == '#') return 0;
    return 1;
}

static int live_url_has_bad_char(const char *s)
{
    if (!s) return 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p <= 0x20 || *p == 0x7f) return 1;
    }
    return 0;
}

static char *live_build_target(const char *raw_url, const char *raw_key,
                               char **err_code, char **err_msg)
{
    char *url = g_strdup(raw_url ? raw_url : "");
    g_strstrip(url);
    if (!*url) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "请填写推流地址");
        g_free(url);
        return NULL;
    }
    if (strlen(url) > 1024) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "推流地址过长");
        g_free(url);
        return NULL;
    }
    if (!live_url_scheme_ok(url)) {
        set_error(err_code, err_msg, "INVALID_PARAMS",
                  "推流地址必须以 rtmp://、rtmps://、rtmpt:// 或 rtmpts:// 开头");
        g_free(url);
        return NULL;
    }
    if (live_url_has_bad_char(url)) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "推流地址不能包含空白或控制字符");
        g_free(url);
        return NULL;
    }

    char *key = g_strdup(raw_key ? raw_key : "");
    g_strstrip(key);
    if (strlen(key) > 256) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "串流密钥过长");
        g_free(key); g_free(url);
        return NULL;
    }
    if (*key && (live_url_has_bad_char(key) || strchr(key, '/'))) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "串流密钥不能包含空白、斜杠或控制字符");
        g_free(key); g_free(url);
        return NULL;
    }

    char *target = NULL;
    if (strstr(url, "{key}")) {
        if (!*key) {
            set_error(err_code, err_msg, "INVALID_PARAMS",
                      "推流地址中包含 {key} 占位符，请填写串流密钥");
            g_free(key); g_free(url);
            return NULL;
        }
        target = live_replace_all(url, "{key}", key);
    } else if (*key) {
        size_t ulen = strlen(url);
        if (ulen > 0 && url[ulen - 1] == '/')
            target = g_strdup_printf("%s%s", url, key);
        else
            target = g_strdup_printf("%s/%s", url, key);
    } else {
        target = g_strdup(url);
    }
    g_free(key);
    g_free(url);
    if (!target || strlen(target) > 1600) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "推流地址过长");
        g_free(target);
        return NULL;
    }
    return target;
}

static void live_probe_tools(const char *ff, int *has_rtmp, int *has_x264, int *has_aac)
{
    *has_rtmp = 0; *has_x264 = 0; *has_aac = 0;
    if (!ff || !*ff) return;
    int st = -1;
    char *prot_argv[] = { (char *)ff, (char *)"-hide_banner", (char *)"-protocols", NULL };
    char *prot = record_run_text(prot_argv, &st);
    if (prot) {
        *has_rtmp = strstr(prot, "rtmp") != NULL;
        g_free(prot);
    }
    char *enc_argv[] = { (char *)ff, (char *)"-hide_banner", (char *)"-encoders", NULL };
    char *enc = record_run_text(enc_argv, &st);
    if (enc) {
        *has_x264 = strstr(enc, "libx264") != NULL;
        *has_aac = strstr(enc, " aac ") != NULL || strstr(enc, "\naac ") != NULL ||
                   strstr(enc, " aac\n") != NULL || strstr(enc, "aac\n") != NULL;
        g_free(enc);
    }
}

static void live_emit(const char *job_id, const char *state, const char *message, const char *target_mask)
{
    json_object *p = json_object_new_object();
    json_object_object_add(p, "jobId", json_object_new_string(job_id ? job_id : ""));
    json_object_object_add(p, "state", json_object_new_string(state ? state : ""));
    if (message) json_object_object_add(p, "message", json_object_new_string(message));
    if (target_mask) json_object_object_add(p, "target", json_object_new_string(target_mask));
    broadcast_event("live.event", p);
}

static gpointer live_monitor_thread(gpointer data)
{
    int err_fd = (int)(intptr_t)data;
    char raw[4097];
    size_t rlen = 0;
    raw[0] = '\0';
    for (;;) {
        char buf[1024];
        ssize_t r = read(err_fd, buf, sizeof(buf));
        if (r > 0) {
            size_t rr = (size_t)r;
            if (rlen + rr > sizeof(raw) - 1) {
                size_t drop = rlen + rr - (sizeof(raw) - 1);
                memmove(raw, raw + drop, rlen - drop);
                rlen -= drop;
            }
            memcpy(raw + rlen, buf, rr);
            rlen += rr;
            raw[rlen] = '\0';
            continue;
        }
        if (r < 0 && errno == EINTR) continue;
        break;
    }
    close(err_fd);

    char id[48];
    char *secret = NULL, *mask = NULL, *key = NULL;
    pid_t pid;
    pthread_mutex_lock(&g_live_mu);
    g_strlcpy(id, g_live.job_id, sizeof(id));
    pid = g_live.pid;
    secret = g_live.target ? g_strdup(g_live.target) : NULL;
    mask = g_live.target_mask ? g_strdup(g_live.target_mask) : NULL;
    key = g_live.key ? g_strdup(g_live.key) : NULL;
    pthread_mutex_unlock(&g_live_mu);

    int status = 0;
    pid_t w;
    do { w = waitpid(pid, &status, 0); } while (w < 0 && errno == EINTR);

    int stopping;
    pthread_mutex_lock(&g_live_mu);
    stopping = g_live.stopping;
    g_live.active = 0;
    g_live.pid = 0;
    g_live.stopping = 0;
    g_live.stopped_at = time(NULL);
    pthread_mutex_unlock(&g_live_mu);

    char tail[400];
    tail[0] = '\0';
    char *endp = raw + rlen;
    while (endp > raw && (endp[-1] == '\n' || endp[-1] == '\r' || endp[-1] == ' ' || endp[-1] == '\t'))
        *--endp = '\0';
    if (endp > raw) {
        char *line = endp;
        while (line > raw && line[-1] != '\n') line--;
        size_t ll = strlen(line);
        while (ll > 0 && (line[ll - 1] == '\r' || line[ll - 1] == ' ' || line[ll - 1] == '\t'))
            line[--ll] = '\0';
        g_strlcpy(tail, line, sizeof(tail));
    }
    char *tail_clean = live_scrub_secret(tail, secret, mask, key);

    const char *state;
    char msg[700];
    int exited_ok = (w == pid && WIFEXITED(status));
    int signaled = (w == pid && WIFSIGNALED(status));
    int exit_code = exited_ok ? WEXITSTATUS(status) : -1;
    int term_sig = signaled ? WTERMSIG(status) : 0;
    if (stopping) {
        int normal_stop = (exited_ok && exit_code == 0) ||
                          (signaled && (term_sig == SIGINT || term_sig == SIGTERM)) ||
                          (tail_clean && strstr(tail_clean, "Exiting normally") != NULL);
        if (normal_stop) {
            state = "done";
            snprintf(msg, sizeof(msg), "直播已结束");
        } else {
            state = "failed";
            snprintf(msg, sizeof(msg), "结束直播时出错%s%s",
                     tail_clean[0] ? "：" : "", tail_clean);
        }
    } else {
        state = "failed";
        if (tail_clean[0])
            snprintf(msg, sizeof(msg), "推流已中断：%s", tail_clean);
        else if (exited_ok && exit_code == 0)
            snprintf(msg, sizeof(msg), "推流已中断：ffmpeg 已退出");
        else
            snprintf(msg, sizeof(msg), "推流已中断（ffmpeg 退出码 %d）", exit_code);
    }
    char *clean = live_scrub_secret(msg, secret, mask, key);

    pthread_mutex_lock(&g_live_mu);
    g_strlcpy(g_live.state, state, sizeof(g_live.state));
    g_strlcpy(g_live.last_message, clean, sizeof(g_live.last_message));
    pthread_mutex_unlock(&g_live_mu);

    live_emit(id, state, clean, mask);
    g_free(tail_clean);
    g_free(clean);
    g_free(secret);
    g_free(mask);
    g_free(key);
    return NULL;
}

static json_object *live_info(void)
{
    json_object *res = json_object_new_object();
    char *ff = burn_find_program("ffmpeg");
    json_object_object_add(res, "hasFfmpeg", json_object_new_boolean(ff != NULL));
    json_object_object_add(res, "ffmpegPath", json_object_new_string(ff ? ff : ""));
    int has_rtmp = 0, has_x264 = 0, has_aac = 0;
    live_probe_tools(ff, &has_rtmp, &has_x264, &has_aac);
    json_object_object_add(res, "hasRtmp", json_object_new_boolean(has_rtmp));
    json_object_object_add(res, "hasX264", json_object_new_boolean(has_x264));
    json_object_object_add(res, "hasAac", json_object_new_boolean(has_aac));
    struct record_audio_probe ap;
    memset(&ap, 0, sizeof(ap));
    if (ff) record_probe_audio(ff, &ap);
    g_free(ff);
    json_object_object_add(res, "audioAvailable", json_object_new_boolean(ap.available));
    json_object_object_add(res, "audioMic", json_object_new_boolean(ap.has_mic));
    json_object_object_add(res, "audioSystem", json_object_new_boolean(ap.has_sys));
    json_object_object_add(res, "micSource", json_object_new_string(ap.mic));
    json_object_object_add(res, "systemSource", json_object_new_string(ap.sys));
    const char *audio_default = ap.has_sys ? "system" : (ap.has_mic ? "mic" : "none");
    json_object_object_add(res, "audioDefault", json_object_new_string(audio_default));
    const char *disp = g_getenv("DISPLAY");
    json_object_object_add(res, "display", json_object_new_string(disp ? disp : ""));
    int sw = 0, sh = 0;
    int ok = record_screen_size(&sw, &sh) == 0;
    json_object_object_add(res, "screenOk", json_object_new_boolean(ok));
    json_object_object_add(res, "screenWidth", json_object_new_int(sw));
    json_object_object_add(res, "screenHeight", json_object_new_int(sh));
    live_add_cameras(res);
    return res;
}

static json_object *live_status(void)
{
    json_object *res = json_object_new_object();
    pthread_mutex_lock(&g_live_mu);
    json_object_object_add(res, "active", json_object_new_boolean(g_live.active));
    json_object_object_add(res, "stopping", json_object_new_boolean(g_live.stopping));
    json_object_object_add(res, "jobId", json_object_new_string(g_live.job_id));
    json_object_object_add(res, "state", json_object_new_string(g_live.state[0] ? g_live.state : "idle"));
    json_object_object_add(res, "message", json_object_new_string(g_live.last_message));
    json_object_object_add(res, "source", json_object_new_string(g_live.source));
    json_object_object_add(res, "audio", json_object_new_string(g_live.audio));
    json_object_object_add(res, "resolution", json_object_new_string(g_live.resolution));
    json_object_object_add(res, "x", json_object_new_int(g_live.x));
    json_object_object_add(res, "y", json_object_new_int(g_live.y));
    json_object_object_add(res, "width", json_object_new_int(g_live.w));
    json_object_object_add(res, "height", json_object_new_int(g_live.h));
    json_object_object_add(res, "fps", json_object_new_int(g_live.fps));
    json_object_object_add(res, "bitrate", json_object_new_int(g_live.bitrate));
    json_object_object_add(res, "drawMouse", json_object_new_boolean(g_live.draw_mouse));
    json_object_object_add(res, "camera", json_object_new_string(g_live.camera));
    json_object_object_add(res, "target", json_object_new_string(g_live.target_mask ? g_live.target_mask : ""));
    json_object_object_add(res, "startedAt", json_object_new_int64((int64_t)g_live.started_at));
    int elapsed = 0;
    if (g_live.started_at > 0) {
        time_t end = g_live.active ? time(NULL) : (g_live.stopped_at ? g_live.stopped_at : time(NULL));
        elapsed = (int)(end - g_live.started_at);
        if (elapsed < 0) elapsed = 0;
    }
    json_object_object_add(res, "elapsed", json_object_new_int(elapsed));
    pthread_mutex_unlock(&g_live_mu);
    return res;
}

static json_object *live_start(json_object *params, char **err_code, char **err_msg)
{
    pthread_mutex_lock(&g_live_mu);
    int already = g_live.active;
    pthread_mutex_unlock(&g_live_mu);
    if (already) {
        set_error(err_code, err_msg, "BUSY", "已有直播任务正在进行");
        return NULL;
    }

    const char *source = param_str(params, "source");
    if (!source || !*source) source = "full";
    if (strcmp(source, "full") != 0 && strcmp(source, "region") != 0 &&
        strcmp(source, "camera") != 0) {
        set_error(err_code, err_msg, "INVALID_PARAMS", "source 只能是 full、region 或 camera");
        return NULL;
    }

    int fps = param_int(params, "fps", 24);
    if (fps < 5) fps = 5;
    if (fps > 60) fps = 60;
    int draw_mouse = param_bool(params, "drawMouse", TRUE) ? 1 : 0;
    if (strcmp(source, "camera") == 0) draw_mouse = 0;
    int bitrate = param_int(params, "bitrate", 2500);
    if (bitrate < 500) bitrate = 500;
    if (bitrate > 12000) bitrate = 12000;

    const char *resolution = param_str(params, "resolution");
    if (!resolution || !*resolution) resolution = "1280x720";
    int out_w = 0, out_h = 0;
    int source_size = 0;
    if (strcmp(resolution, "source") == 0) {
        source_size = 1;
    } else {
        char extra = 0;
        if (sscanf(resolution, "%dx%d%c", &out_w, &out_h, &extra) != 2 ||
            out_w < 160 || out_h < 160 || out_w > 3840 || out_h > 2160 ||
            (out_w & 1) || (out_h & 1)) {
            set_error(err_code, err_msg, "INVALID_PARAMS",
                      "resolution 只能是 source 或有效的偶数分辨率（160×160 至 3840×2160）");
            return NULL;
        }
    }

    const char *audio = param_str(params, "audio");
    if (!audio || !*audio) audio = "none";
    if (strcmp(audio, "mic+system") == 0) audio = "both";
    int want_mic = 0, want_sys = 0;
    if (strcmp(audio, "none") == 0) {
        want_mic = want_sys = 0;
    } else if (strcmp(audio, "mic") == 0) {
        want_mic = 1;
    } else if (strcmp(audio, "system") == 0) {
        want_sys = 1;
    } else if (strcmp(audio, "both") == 0) {
        want_mic = want_sys = 1;
    } else {
        set_error(err_code, err_msg, "INVALID_PARAMS", "audio 只能是 none、mic、system 或 both");
        return NULL;
    }

    char *target = live_build_target(param_str(params, "url"), param_str(params, "key"),
                                     err_code, err_msg);
    if (!target) return NULL;

    int sw = 0, sh = 0, x = 0, y = 0, w = 0, h = 0;
    char camera_path[128] = "";
    if (strcmp(source, "camera") == 0) {
        const char *cam = param_str(params, "camera");
        if (!cam || !*cam) {
            if (live_first_camera(camera_path, sizeof(camera_path)) != 0) {
                set_error(err_code, err_msg, "NO_CAMERA", "未检测到摄像头设备（/dev/video*）");
                return NULL;
            }
        } else {
            if (!live_camera_valid(cam)) {
                set_error(err_code, err_msg, "NO_CAMERA", "指定的摄像头设备不可用");
                return NULL;
            }
            g_strlcpy(camera_path, cam, sizeof(camera_path));
        }
    } else {
        if (record_screen_size(&sw, &sh) != 0) {
            set_error(err_code, err_msg, "NO_DISPLAY", "无法连接 X 显示器");
            return NULL;
        }
        x = 0; y = 0; w = sw; h = sh;
        if (strcmp(source, "region") == 0) {
            x = param_int(params, "x", -1);
            y = param_int(params, "y", -1);
            w = param_int(params, "width", 0);
            h = param_int(params, "height", 0);
            if (x < 0 || y < 0 || w < 2 || h < 2 || x + w > sw || y + h > sh) {
                set_error(err_code, err_msg, "INVALID_PARAMS", "无效的直播区域");
                return NULL;
            }
            w &= ~1;
            h &= ~1;
            if (w < 2 || h < 2) {
                set_error(err_code, err_msg, "INVALID_PARAMS", "无效的直播区域");
                return NULL;
            }
        }
    }

    char *ff = burn_find_program("ffmpeg");
    if (!ff) {
        set_error(err_code, err_msg, "NO_FFMPEG", "未找到 ffmpeg，请安装 ffmpeg");
        g_free(target);
        return NULL;
    }

    struct record_audio_probe ap;
    memset(&ap, 0, sizeof(ap));
    if (want_mic || want_sys) {
        record_probe_audio(ff, &ap);
        if ((want_mic && !ap.has_mic) || (want_sys && !ap.has_sys)) {
            if (want_sys && !ap.has_sys)
                set_error(err_code, err_msg, "NO_AUDIO", "未检测到系统声音采集源（需要 PulseAudio/PipeWire）");
            else
                set_error(err_code, err_msg, "NO_AUDIO", "未检测到麦克风采集源（需要 PulseAudio/PipeWire）");
            g_free(target); g_free(ff);
            return NULL;
        }
    }

    char *key_copy = g_strdup(param_str(params, "key") ? param_str(params, "key") : "");
    g_strstrip(key_copy);
    char *mask = live_mask_target(target);

    const char *disp = g_getenv("DISPLAY");
    if (!disp || !*disp) disp = ":0";
    char input[256], fpsarg[16], sizearg[32], camerafps[16];
    if (strcmp(source, "camera") == 0) {
        input[0] = '\0';
        snprintf(camerafps, sizeof(camerafps), "%d", fps);
    } else {
        record_grab_input(disp, x, y, input, sizeof(input));
    }
    snprintf(fpsarg, sizeof(fpsarg), "%d", fps);
    snprintf(sizearg, sizeof(sizearg), "%dx%d", w, h);

    char vf[512];
    if (source_size) {
        snprintf(vf, sizeof(vf),
                 "fps=%d,pad=ceil(iw/2)*2:ceil(ih/2)*2,setsar=1", fps);
    } else {
        snprintf(vf, sizeof(vf),
                 "fps=%d,scale=%d:%d:force_original_aspect_ratio=decrease,"
                 "pad=%d:%d:(ow-iw)/2:(oh-ih)/2:color=black,setsar=1",
                 fps, out_w, out_h, out_w, out_h);
    }
    char filter[800];
    if (want_mic && want_sys) {
        snprintf(filter, sizeof(filter),
                 "[0:v:0]%s[vout];[1:a:0][2:a:0]amix=inputs=2:duration=longest:dropout_transition=0[aout]",
                 vf);
    } else {
        snprintf(filter, sizeof(filter), "[0:v:0]%s[vout]", vf);
    }

    char bitrate_arg[32], maxrate_arg[32], bufsize_arg[32], garg[24];
    snprintf(bitrate_arg, sizeof(bitrate_arg), "%dk", bitrate);
    snprintf(maxrate_arg, sizeof(maxrate_arg), "%dk", bitrate);
    snprintf(bufsize_arg, sizeof(bufsize_arg), "%dk", bitrate * 2);
    snprintf(garg, sizeof(garg), "%d", fps * 2);

    char *argv[96];
    int ac = 0;
    argv[ac++] = ff;
    argv[ac++] = (char *)"-hide_banner";
    argv[ac++] = (char *)"-loglevel";
    argv[ac++] = (char *)"info";
    argv[ac++] = (char *)"-nostdin";
    argv[ac++] = (char *)"-y";
    argv[ac++] = (char *)"-thread_queue_size";
    argv[ac++] = (char *)"512";
    if (strcmp(source, "camera") == 0) {
        argv[ac++] = (char *)"-f";
        argv[ac++] = (char *)"v4l2";
        argv[ac++] = (char *)"-framerate";
        argv[ac++] = camerafps;
        argv[ac++] = (char *)"-i";
        argv[ac++] = camera_path;
    } else {
        argv[ac++] = (char *)"-f";
        argv[ac++] = (char *)"x11grab";
        argv[ac++] = (char *)"-draw_mouse";
        argv[ac++] = (char *)(draw_mouse ? "1" : "0");
        argv[ac++] = (char *)"-framerate";
        argv[ac++] = fpsarg;
        argv[ac++] = (char *)"-video_size";
        argv[ac++] = sizearg;
        argv[ac++] = (char *)"-i";
        argv[ac++] = input;
    }
    if (want_mic) {
        argv[ac++] = (char *)"-thread_queue_size";
        argv[ac++] = (char *)"512";
        argv[ac++] = (char *)"-f";
        argv[ac++] = (char *)"pulse";
        argv[ac++] = (char *)"-i";
        argv[ac++] = ap.mic;
    }
    if (want_sys) {
        argv[ac++] = (char *)"-thread_queue_size";
        argv[ac++] = (char *)"512";
        argv[ac++] = (char *)"-f";
        argv[ac++] = (char *)"pulse";
        argv[ac++] = (char *)"-i";
        argv[ac++] = ap.sys;
    }
    argv[ac++] = (char *)"-filter_complex";
    argv[ac++] = filter;
    argv[ac++] = (char *)"-map";
    argv[ac++] = (char *)"[vout]";
    if (want_mic && want_sys) {
        argv[ac++] = (char *)"-map";
        argv[ac++] = (char *)"[aout]";
    } else if (want_mic || want_sys) {
        argv[ac++] = (char *)"-map";
        argv[ac++] = (char *)"1:a:0";
    } else {
        argv[ac++] = (char *)"-an";
    }
    argv[ac++] = (char *)"-c:v";
    argv[ac++] = (char *)"libx264";
    argv[ac++] = (char *)"-preset";
    argv[ac++] = (char *)"veryfast";
    argv[ac++] = (char *)"-tune";
    argv[ac++] = (char *)"zerolatency";
    argv[ac++] = (char *)"-b:v";
    argv[ac++] = bitrate_arg;
    argv[ac++] = (char *)"-maxrate";
    argv[ac++] = maxrate_arg;
    argv[ac++] = (char *)"-bufsize";
    argv[ac++] = bufsize_arg;
    argv[ac++] = (char *)"-pix_fmt";
    argv[ac++] = (char *)"yuv420p";
    argv[ac++] = (char *)"-g";
    argv[ac++] = garg;
    if (want_mic || want_sys) {
        argv[ac++] = (char *)"-c:a";
        argv[ac++] = (char *)"aac";
        argv[ac++] = (char *)"-b:a";
        argv[ac++] = (char *)"128k";
    }
    argv[ac++] = (char *)"-f";
    argv[ac++] = (char *)"flv";
    argv[ac++] = (char *)"-flvflags";
    argv[ac++] = (char *)"no_duration_filesize";
    argv[ac++] = target;
    argv[ac] = NULL;

    char jobid[48];
    int errpipe[2] = { -1, -1 };
    if (pipe(errpipe) != 0) {
        set_error(err_code, err_msg, "PIPE_FAILED", strerror(errno));
        g_free(target); g_free(mask); g_free(key_copy); g_free(ff);
        return NULL;
    }
    pthread_mutex_lock(&g_live_mu);
    if (g_live.active) {
        pthread_mutex_unlock(&g_live_mu);
        close(errpipe[0]); close(errpipe[1]);
        set_error(err_code, err_msg, "BUSY", "已有直播任务正在进行");
        g_free(target); g_free(mask); g_free(key_copy); g_free(ff);
        return NULL;
    }
    g_live.seq++;
    snprintf(g_live.job_id, sizeof(g_live.job_id), "live-%lu-%ld", g_live.seq, (long)time(NULL));
    g_strlcpy(jobid, g_live.job_id, sizeof(jobid));
    g_strlcpy(g_live.source, source, sizeof(g_live.source));
    g_strlcpy(g_live.audio, audio, sizeof(g_live.audio));
    g_strlcpy(g_live.display, disp, sizeof(g_live.display));
    g_strlcpy(g_live.resolution, resolution, sizeof(g_live.resolution));
    g_strlcpy(g_live.camera, camera_path, sizeof(g_live.camera));
    g_live.x = x; g_live.y = y; g_live.w = w; g_live.h = h;
    g_live.fps = fps;
    g_live.draw_mouse = draw_mouse;
    g_live.bitrate = bitrate;
    g_free(g_live.target); g_live.target = g_strdup(target);
    g_free(g_live.target_mask); g_live.target_mask = g_strdup(mask);
    g_free(g_live.key);
    g_live.key = *key_copy ? g_strdup(key_copy) : NULL;
    g_live.started_at = time(NULL);
    g_live.stopped_at = 0;
    g_live.active = 1;
    g_live.stopping = 0;
    g_live.pid = 0;
    g_strlcpy(g_live.state, "starting", sizeof(g_live.state));
    g_strlcpy(g_live.last_message, "正在连接推流服务器...", sizeof(g_live.last_message));

    pid_t pid = fork();
    if (pid < 0) {
        close(errpipe[0]); close(errpipe[1]);
        g_live.active = 0;
        g_strlcpy(g_live.state, "failed", sizeof(g_live.state));
        g_strlcpy(g_live.last_message, "无法启动 ffmpeg 进程", sizeof(g_live.last_message));
        pthread_mutex_unlock(&g_live_mu);
        set_error(err_code, err_msg, "FORK_FAILED", "无法启动 ffmpeg 进程");
        g_free(target); g_free(mask); g_free(key_copy); g_free(ff);
        return NULL;
    }
    if (pid == 0) {
        close(errpipe[0]);
        setpgid(0, 0);
        dup2(errpipe[1], STDOUT_FILENO);
        dup2(errpipe[1], STDERR_FILENO);
        if (errpipe[1] > 2) close(errpipe[1]);
        int dn = open("/dev/null", O_RDONLY);
        if (dn >= 0) {
            dup2(dn, STDIN_FILENO);
            if (dn > 2) close(dn);
        }
        for (int cfd = 3; cfd < 1024; cfd++) close(cfd);
        signal(SIGPIPE, SIG_DFL);
        char **envp = burn_child_env();
        execve(ff, argv, envp ? envp : environ);
        _exit(127);
    }
    close(errpipe[1]);
    g_live.pid = pid;
    g_strlcpy(g_live.state, "live", sizeof(g_live.state));
    g_strlcpy(g_live.last_message, "正在推流...", sizeof(g_live.last_message));
    time_t started_at = g_live.started_at;
    pthread_mutex_unlock(&g_live_mu);

    GThread *th = g_thread_new("okde-live", live_monitor_thread, (gpointer)(intptr_t)errpipe[0]);
    g_thread_unref(th);
    g_free(ff);

    live_emit(jobid, "live", "正在推流...", mask);
    json_object *res = json_object_new_object();
    json_object_object_add(res, "jobId", json_object_new_string(jobid));
    json_object_object_add(res, "target", json_object_new_string(mask));
    json_object_object_add(res, "source", json_object_new_string(source));
    json_object_object_add(res, "audio", json_object_new_string(audio));
    json_object_object_add(res, "resolution", json_object_new_string(resolution));
    json_object_object_add(res, "x", json_object_new_int(x));
    json_object_object_add(res, "y", json_object_new_int(y));
    json_object_object_add(res, "width", json_object_new_int(w));
    json_object_object_add(res, "height", json_object_new_int(h));
    json_object_object_add(res, "fps", json_object_new_int(fps));
    json_object_object_add(res, "bitrate", json_object_new_int(bitrate));
    json_object_object_add(res, "drawMouse", json_object_new_boolean(draw_mouse));
    json_object_object_add(res, "camera", json_object_new_string(camera_path));
    json_object_object_add(res, "startedAt", json_object_new_int64((int64_t)started_at));
    json_object_object_add(res, "state", json_object_new_string("live"));
    g_free(target);
    g_free(mask);
    g_free(key_copy);
    return res;
}

static json_object *live_stop(void)
{
    pthread_mutex_lock(&g_live_mu);
    int active = g_live.active;
    int stopping = g_live.stopping;
    pid_t pid = active ? g_live.pid : 0;
    char id[48];
    g_strlcpy(id, g_live.job_id, sizeof(id));
    char *mask = g_strdup(g_live.target_mask ? g_live.target_mask : "");
    if (active && !stopping) {
        g_live.stopping = 1;
        g_strlcpy(g_live.state, "stopping", sizeof(g_live.state));
        g_strlcpy(g_live.last_message, "正在结束直播...", sizeof(g_live.last_message));
    }
    pthread_mutex_unlock(&g_live_mu);

    json_object *res = json_object_new_object();
    if (!active) {
        json_object_object_add(res, "stopping", json_object_new_boolean(0));
        g_free(mask);
        return res;
    }
    if (!stopping) {
        if (pid > 0) kill(pid, SIGINT);
        live_emit(id, "stopping", "正在结束直播...", mask);
    }
    json_object_object_add(res, "stopping", json_object_new_boolean(1));
    json_object_object_add(res, "jobId", json_object_new_string(id));
    json_object_object_add(res, "target", json_object_new_string(mask));
    g_free(mask);
    return res;
}

static json_object *live_pick_region(char **err_code, char **err_msg)
{
    pthread_mutex_lock(&g_live_mu);
    int active = g_live.active;
    pthread_mutex_unlock(&g_live_mu);
    if (active) {
        set_error(err_code, err_msg, "BUSY", "直播中不能更改区域");
        return NULL;
    }
    return pick_region_impl(err_code, err_msg);
}

static void live_shutdown(void)
{
    pthread_mutex_lock(&g_live_mu);
    pid_t pid = g_live.active ? g_live.pid : 0;
    pthread_mutex_unlock(&g_live_mu);
    if (pid > 0) kill(pid, SIGINT);
}
/* ------------------------------------------------------------------ */
/* Request dispatch                                                   */
/* ------------------------------------------------------------------ */

#include "wechat.c"
#include "system_mgmt.c"

static json_object *dispatch(const char *method, json_object *params,
                             char **err_code, char **err_msg)
{
    if (!method) {
        set_error(err_code, err_msg, "INVALID_REQUEST", "method is missing");
        return NULL;
    }
    if (strcmp(method, "windows.list") == 0 ||
        strcmp(method, "windows.activate") == 0 ||
        strcmp(method, "windows.close") == 0 ||
        strcmp(method, "windows.minimize") == 0 ||
        strcmp(method, "windows.maximize") == 0 ||
        strcmp(method, "windows.restore") == 0 ||
        strcmp(method, "windows.move") == 0 ||
        strcmp(method, "windows.resize") == 0 ||
        strcmp(method, "windows.activate_workspace") == 0 ||
        strcmp(method, "workspaces.list") == 0 ||
        strcmp(method, "workspaces.activate") == 0 ||
        strcmp(method, "monitors.list") == 0)
        return wm_call(method, params, err_code, err_msg);

    if (strcmp(method, "apps.list") == 0) return apps_list();
    if (strcmp(method, "apps.get") == 0) {
        const char *id = param_str(params, "id");
        if (!id) { set_error(err_code, err_msg, "INVALID_PARAMS", "id is required"); return NULL; }
        GPtrArray *entries = scan_desktop_entries();
        json_object *found = NULL;
        for (guint i = 0; i < entries->len; i++) {
            struct desktop_entry *e = g_ptr_array_index(entries, i);
            if (strcmp(e->id, id) == 0) {
                found = json_object_new_object();
                json_object_object_add(found, "id", json_object_new_string(e->id));
                json_object_object_add(found, "name", json_object_new_string(e->name));
                json_object_object_add(found, "exec", json_object_new_string(e->exec));
                json_object_object_add(found, "icon", json_object_new_string(e->icon));
                json_object_object_add(found, "comment", json_object_new_string(e->comment));
                json_object_object_add(found, "categories", json_object_new_string(e->categories));
                json_object_object_add(found, "terminal", json_object_new_boolean(e->terminal));
                json_object_object_add(found, "path", json_object_new_string(e->path));
                break;
            }
        }
        g_ptr_array_unref(entries);
        if (!found) set_error(err_code, err_msg, "NOT_FOUND", "app not found");
        return found;
    }
    if (strcmp(method, "apps.launch") == 0) return apps_launch(params, err_code, err_msg);

    if (strcmp(method, "settings.get") == 0) {
        json_object *s = load_settings();
        const char *key = param_str(params, "key");
        if (key && *key) {
            char **parts = g_strsplit(key, ".", -1);
            json_object *cur = s;
            for (int i = 0; parts[i] && cur; i++) {
                json_object *next = NULL;
                if (json_object_object_get_ex(cur, parts[i], &next)) cur = next;
                else cur = NULL;
            }
            g_strfreev(parts);
            json_object *found = cur ? json_object_get(cur) : NULL;
            json_object_put(s);
            if (!found) { set_error(err_code, err_msg, "NOT_FOUND", "settings key not found"); return NULL; }
            json_object *res = json_object_new_object();
            json_object_object_add(res, "key", json_object_new_string(key));
            json_object_object_add(res, "value", found);
            return res;
        }
        return s;
    }
    if (strcmp(method, "settings.schema") == 0) return settings_schema();
    if (strcmp(method, "settings.set") == 0) {
        const char *key = param_str(params, "key");
        json_object *value = NULL;
        if (!key || !json_object_object_get_ex(params, "value", &value)) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "key and value are required");
            return NULL;
        }
        if (!setting_value_valid(key, value, err_code, err_msg)) return NULL;
        json_object *s = load_settings();
        char **parts = g_strsplit(key, ".", -1);
        json_object *cur = s;
        int n = (int)g_strv_length(parts);
        gboolean ok = n > 0;
        for (int i = 0; i < n - 1 && ok; i++) {
            json_object *next = NULL;
            if (json_object_object_get_ex(cur, parts[i], &next) && next &&
                json_object_is_type(next, json_type_object)) cur = next;
            else ok = FALSE;
        }
        if (ok) {
            json_object_object_add(cur, parts[n - 1], json_object_get(value));
            ok = save_settings(s);
        }
        g_strfreev(parts);
        json_object_put(s);
        if (!ok) {
            set_error(err_code, err_msg, "IO_ERROR", "failed to save settings");
            return NULL;
        }
        json_object *changed = json_object_new_object();
        json_object_object_add(changed, "key", json_object_new_string(key));
        json_object_object_add(changed, "value", json_object_get(value));
        broadcast_event("settings.changed", changed);
        json_object *res = json_object_new_object();
        json_object_object_add(res, "key", json_object_new_string(key));
        json_object_object_add(res, "value", json_object_get(value));
        return res;
    }

    if (strcmp(method, "files.list") == 0) return files_list(params, err_code, err_msg);
    if (strcmp(method, "files.stat") == 0) return files_stat(params, err_code, err_msg);
    if (strcmp(method, "files.mkdir") == 0) return files_mkdir(params, err_code, err_msg);
    if (strcmp(method, "files.rename") == 0) return files_rename(params, err_code, err_msg);
    if (strcmp(method, "files.copy") == 0) return files_copy(params, err_code, err_msg);
    if (strcmp(method, "files.move") == 0) return files_rename(params, err_code, err_msg);
    if (strcmp(method, "files.delete") == 0) return files_delete(params, err_code, err_msg);
    if (strcmp(method, "files.trash") == 0) return files_trash(params, err_code, err_msg);
    if (strcmp(method, "files.open") == 0) return files_open(params, err_code, err_msg);
    if (strcmp(method, "files.readText") == 0) return files_read_text(params, err_code, err_msg);
    if (strcmp(method, "files.writeText") == 0) return files_write_text(params, err_code, err_msg);
    if (strcmp(method, "files.writeBase64") == 0) return files_write_base64(params, err_code, err_msg);
    if (strcmp(method, "appdata.load") == 0) return appdata_load(params, err_code, err_msg);
    if (strcmp(method, "appdata.save") == 0) return appdata_save(params, err_code, err_msg);

    if (strcmp(method, "burn.devices") == 0) return burn_devices();
    if (strcmp(method, "burn.status") == 0) return burn_status();
    if (strcmp(method, "burn.start") == 0) return burn_start(params, err_code, err_msg);
    if (strcmp(method, "record.info") == 0) return record_info();
    if (strcmp(method, "record.status") == 0) return record_status();
    if (strcmp(method, "record.start") == 0) return record_start(params, err_code, err_msg);
    if (strcmp(method, "record.stop") == 0) return record_stop();
    if (strcmp(method, "record.pickRegion") == 0) return record_pick_region(err_code, err_msg);
    if (strcmp(method, "live.info") == 0) return live_info();
    if (strcmp(method, "live.status") == 0) return live_status();
    if (strcmp(method, "live.start") == 0) return live_start(params, err_code, err_msg);
    if (strcmp(method, "live.stop") == 0) return live_stop();
    if (strcmp(method, "live.pickRegion") == 0) return live_pick_region(err_code, err_msg);
    if (g_str_has_prefix(method, "wechat.")) return wechat_call(method, params, err_code, err_msg);
    if (strcmp(method, "burn.erase") == 0) return burn_erase(params, err_code, err_msg);
    if (strcmp(method, "burn.cancel") == 0) return burn_cancel();

    if (strcmp(method, "terminal.open") == 0) return terminal_open(params, err_code, err_msg);
    if (strcmp(method, "terminal.input") == 0) return terminal_input(params, err_code, err_msg);
    if (strcmp(method, "terminal.resize") == 0) return terminal_resize(params, err_code, err_msg);
    if (strcmp(method, "terminal.close") == 0) return terminal_close(params, err_code, err_msg);

    if (g_str_has_prefix(method, "session.")) return session_call(method, params, err_code, err_msg);
    if (g_str_has_prefix(method, "power.") || g_str_has_prefix(method, "network.") ||
        g_str_has_prefix(method, "printer.")) {
        json_object *r = system_mgmt_call(method, params, err_code, err_msg);
        if (!r && (!err_code || !*err_code))
            set_error(err_code, err_msg, "UNKNOWN_METHOD", "unknown method");
        return r;
    }

    if (strcmp(method, "shell.requestOpen") == 0 ||
        strcmp(method, "shell.requestClose") == 0) {
        const char *kind = param_str(params, "kind");
        if (!kind || !*kind) {
            set_error(err_code, err_msg, "INVALID_PARAMS", "kind is required");
            return NULL;
        }
        json_object *p = json_object_new_object();
        json_object_object_add(p, "kind", json_object_new_string(kind));
        broadcast_event(strcmp(method, "shell.requestOpen") == 0 ? "shell.open" : "shell.close", p);
        return json_object_new_object();
    }

    if (strcmp(method, "system.info") == 0) {
        json_object *res = json_object_new_object();
        json_object_object_add(res, "name", json_object_new_string("ok-de"));
        json_object_object_add(res, "version", json_object_new_string("0.2.0"));
        json_object_object_add(res, "socket", json_object_new_string(g_socket_path));
        json_object_object_add(res, "uiDir", json_object_new_string(g_ui_dir ? g_ui_dir : ""));
        return res;
    }

    set_error(err_code, err_msg, "UNKNOWN_METHOD", "unknown method");
    return NULL;
}

static json_object *make_json_null(void)
{
#if defined(JSON_C_VERSION_NUM) && JSON_C_VERSION_NUM >= 0x000E00
    return json_object_new_null();
#else
    /* json-c 0.13 accepts a NULL member pointer as JSON null. */
    return NULL;
#endif
}

static char *handle_frame(const char *frame)
{
    json_object *req = json_tokener_parse(frame);
    json_object *resp = json_object_new_object();
    json_object *idobj = NULL;
    if (!req || !json_object_is_type(req, json_type_object)) {
        json_object_object_add(resp, "id", make_json_null());
        json_object *err = json_object_new_object();
        json_object_object_add(err, "code", json_object_new_string("PARSE_ERROR"));
        json_object_object_add(err, "message", json_object_new_string("invalid json"));
        json_object_object_add(resp, "error", err);
        if (req) json_object_put(req);
        char *out = strdup(json_object_to_json_string_ext(resp, JSON_C_TO_STRING_PLAIN));
        json_object_put(resp);
        return out;
    }

    if (json_object_object_get_ex(req, "id", &idobj) && idobj)
        json_object_object_add(resp, "id", json_object_get(idobj));
    else
        json_object_object_add(resp, "id", make_json_null());

    json_object *mobj = NULL, *pobj = NULL;
    const char *method = NULL;
    if (json_object_object_get_ex(req, "method", &mobj) && mobj &&
        json_object_is_type(mobj, json_type_string))
        method = json_object_get_string(mobj);
    if (json_object_object_get_ex(req, "params", &pobj) && pobj &&
        !json_object_is_type(pobj, json_type_object)) pobj = NULL;

    char *code = NULL, *msg = NULL;
    json_object *result = dispatch(method, pobj, &code, &msg);
    if (code || msg) {
        json_object *err = json_object_new_object();
        json_object_object_add(err, "code", json_object_new_string(code ? code : "ERROR"));
        json_object_object_add(err, "message", json_object_new_string(msg ? msg : "error"));
        json_object_object_add(resp, "error", err);
    } else {
        json_object_object_add(resp, "result", result ? result : json_object_new_object());
    }
    g_free(code);
    g_free(msg);

    char *out = strdup(json_object_to_json_string_ext(resp, JSON_C_TO_STRING_PLAIN));
    json_object_put(req);
    json_object_put(resp);
    return out;
}

/* ------------------------------------------------------------------ */
/* Server                                                             */
/* ------------------------------------------------------------------ */

static gpointer client_thread(gpointer data)
{
    struct client *c = data;
    char *frame = NULL;
    while (okde_read_frame(c->fd, &frame, NULL) == 0) {
        char *out = handle_frame(frame);
        free(frame);
        frame = NULL;
        size_t len = strlen(out);
        pthread_mutex_lock(&c->wlock);
        okde_write_frame(c->fd, out, len);
        pthread_mutex_unlock(&c->wlock);
        free(out);
    }
    pthread_mutex_lock(&g_clients_mu);
    struct client **pp = &g_clients;
    while (*pp && *pp != c) pp = &(*pp)->next;
    if (*pp == c) *pp = c->next;
    pthread_mutex_unlock(&g_clients_mu);
    close(c->fd);
    pthread_mutex_destroy(&c->wlock);
    g_free(c);
    return NULL;
}

static int socket_path_is_safe(const char *path)
{
    struct sockaddr_un addr;
    return path && strlen(path) < sizeof(addr.sun_path);
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--socket") == 0 && i + 1 < argc) g_socket_path = g_strdup(argv[++i]);
        else if (strcmp(argv[i], "--wm-socket") == 0 && i + 1 < argc) g_wm_socket_path = g_strdup(argv[++i]);
        else if (strcmp(argv[i], "--ui-dir") == 0 && i + 1 < argc) g_ui_dir = g_strdup(argv[++i]);
    }
    const char *runtime = g_getenv("XDG_RUNTIME_DIR");
    char *derived_runtime = NULL;
    if (!runtime || !*runtime) {
        derived_runtime = g_strdup_printf("/tmp/okde-runtime-%lu", (unsigned long)getuid());
        runtime = derived_runtime;
    }
    char *derived_sock = NULL;
    if (!g_socket_path) {
        derived_sock = g_strdup_printf("%s/ok-de/backend.sock", runtime);
        g_socket_path = derived_sock;
    }
    char *derived_wm = NULL;
    if (!g_wm_socket_path) {
        derived_wm = g_strdup_printf("%s/ok-de/wmhelper.sock", runtime);
        g_wm_socket_path = derived_wm;
    }
    if (!socket_path_is_safe(g_socket_path) || !socket_path_is_safe(g_wm_socket_path)) {
        fprintf(stderr, "ok-de-backendd: socket path too long\n");
        return 2;
    }

    char *dir = g_path_get_dirname(g_socket_path);
    if (g_mkdir_with_parents(dir, 0700) != 0) {
        fprintf(stderr, "ok-de-backendd: mkdir %s: %s\n", dir, strerror(errno));
        return 1;
    }
    chmod(dir, 0700);
    g_free(dir);
    unlink(g_socket_path);

    int srv = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (srv < 0) {
        perror("socket");
        return 1;
    }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, g_socket_path, sizeof(addr.sun_path) - 1);
    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        perror("bind");
        close(srv);
        return 1;
    }
    chmod(g_socket_path, 0600);
    if (listen(srv, 32) != 0) {
        perror("listen");
        close(srv);
        return 1;
    }

    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    wechat_init_paths();

    while (g_running) {
        struct pollfd pfd = {.fd = srv, .events = POLLIN};
        int pr = poll(&pfd, 1, 500);
        if (pr <= 0) {
            if (pr < 0 && errno == EINTR) continue;
            continue;
        }
        int cfd = accept4(srv, NULL, NULL, SOCK_CLOEXEC);
        if (cfd < 0) continue;
        struct ucred cred;
        socklen_t clen = sizeof(cred);
        if (getsockopt(cfd, SOL_SOCKET, SO_PEERCRED, &cred, &clen) != 0 ||
            cred.uid != getuid()) {
            close(cfd);
            continue;
        }
        struct client *c = g_new0(struct client, 1);
        c->fd = cfd;
        pthread_mutex_init(&c->wlock, NULL);
        pthread_mutex_lock(&g_clients_mu);
        c->next = g_clients;
        g_clients = c;
        pthread_mutex_unlock(&g_clients_mu);
        GThread *th = g_thread_new("okde-client", client_thread, c);
        g_thread_unref(th);
    }

    record_shutdown();
    live_shutdown();
    wechat_shutdown();
    close(srv);
    unlink(g_socket_path);
    g_free(g_socket_path);
    g_free(g_wm_socket_path);
    g_free(g_ui_dir);
    g_free(derived_runtime);
    g_free(derived_sock);
    g_free(derived_wm);
    return 0;
}