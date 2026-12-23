/*
 * ok-de-shell: common C host for the HTML/JS desktop.
 * It owns the engine ABI, the Unix-socket RPC bridge and surface lifecycle.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include "../common/okde_glib.h"
#include "../common/okde_json.h"
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "../common/okde_rpc.h"
#include "../common/okde_engine.h"

static const struct okde_engine_ops *g_engine = NULL;
static char *g_socket_path = NULL;
static char *g_ui_dir = NULL;
static char *g_config_path = NULL;
static char *g_engine_name = NULL;
static char *g_engine_dir = NULL;
static char *g_engine_lib = NULL;

static int g_mon_x = 0, g_mon_y = 0, g_mon_w = 1024, g_mon_h = 768;
static int g_panel_height = 34;
static char g_panel_position[16] = "bottom";

struct surface_ref {
    uint32_t id;
    char kind[32];
    gboolean visible;
    gboolean maximized;
    int x, y, width, height;
    int rx, ry, rw, rh;
};

static GArray *g_surfaces = NULL;
static pthread_mutex_t g_surf_mu = PTHREAD_MUTEX_INITIALIZER;
static volatile sig_atomic_t g_running = 1;
static int g_signal_pipe[2] = {-1, -1};

static void on_signal(int sig)
{
    (void)sig;
    g_running = 0;
    char b = 1;
    if (g_signal_pipe[1] >= 0) {
        ssize_t r = write(g_signal_pipe[1], &b, 1);
        (void)r;
    }
}

static int connect_unix(const char *path)
{
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (!path || strlen(path) >= sizeof(addr.sun_path)) {
        close(fd);
        return -1;
    }
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static json_object *backend_result(const char *method, json_object *params)
{
    int fd = connect_unix(g_socket_path);
    if (fd < 0) return NULL;
    json_object *req = json_object_new_object();
    json_object_object_add(req, "id", json_object_new_int(1));
    json_object_object_add(req, "method", json_object_new_string(method));
    json_object_object_add(req, "params", params ? json_object_get(params) : json_object_new_object());
    const char *text = json_object_to_json_string_ext(req, JSON_C_TO_STRING_PLAIN);
    int w = okde_write_frame(fd, text, strlen(text));
    json_object_put(req);
    if (w != 0) {
        close(fd);
        return NULL;
    }
    char *frame = NULL;
    if (okde_read_frame(fd, &frame, NULL) != 0) {
        close(fd);
        return NULL;
    }
    close(fd);
    json_object *resp = json_tokener_parse(frame);
    free(frame);
    if (!resp || !json_object_is_type(resp, json_type_object)) {
        if (resp) json_object_put(resp);
        return NULL;
    }
    json_object *result = NULL;
    if (json_object_object_get_ex(resp, "result", &result) && result)
        result = json_object_get(result);
    json_object_put(resp);
    return result;
}

static char *make_error_json(const char *code, const char *message)
{
    json_object *o = json_object_new_object();
    json_object_object_add(o, "ok", json_object_new_boolean(FALSE));
    json_object *err = json_object_new_object();
    json_object_object_add(err, "code", json_object_new_string(code ? code : "ERROR"));
    json_object_object_add(err, "message", json_object_new_string(message ? message : "error"));
    json_object_object_add(o, "error", err);
    char *out = strdup(json_object_to_json_string_ext(o, JSON_C_TO_STRING_PLAIN));
    json_object_put(o);
    return out;
}

static char *make_ok_json(json_object *result)
{
    json_object *o = json_object_new_object();
    json_object_object_add(o, "ok", json_object_new_boolean(TRUE));
    json_object_object_add(o, "result", result ? result : json_object_new_object());
    char *out = strdup(json_object_to_json_string_ext(o, JSON_C_TO_STRING_PLAIN));
    json_object_put(o);
    return out;
}

static json_object *surface_geometry_json(const struct surface_ref *r)
{
    json_object *o = json_object_new_object();
    json_object_object_add(o, "x", json_object_new_int(r->x));
    json_object_object_add(o, "y", json_object_new_int(r->y));
    json_object_object_add(o, "width", json_object_new_int(r->width));
    json_object_object_add(o, "height", json_object_new_int(r->height));
    json_object_object_add(o, "maximized", json_object_new_boolean(r->maximized));
    return o;
}

static struct surface_ref *find_surface_ref_locked(uint32_t id)
{
    if (!g_surfaces) return NULL;
    for (guint i = 0; i < g_surfaces->len; i++) {
        struct surface_ref *r = &g_array_index(g_surfaces, struct surface_ref, i);
        if (r->id == id) return r;
    }
    return NULL;
}

/* Shell-local RPCs for window geometry; returns NULL if not handled locally. */
static char *local_shell_rpc(uint32_t surface_id, const char *method, json_object *params)
{
    if (!g_engine || !method || strncmp(method, "shell.", 6) != 0) return NULL;
    if (strcmp(method, "shell.requestOpen") == 0 ||
        strcmp(method, "shell.requestClose") == 0) return NULL;

    if (strcmp(method, "shell.moveSurface") == 0) {
        json_object *v = NULL;
        int dx = 0, dy = 0;
        if (params && json_object_object_get_ex(params, "dx", &v) && v) dx = json_object_get_int(v);
        if (params && json_object_object_get_ex(params, "dy", &v) && v) dy = json_object_get_int(v);
        int x = 0, y = 0, w = 0, h = 0;
        gboolean ok = FALSE;
        pthread_mutex_lock(&g_surf_mu);
        struct surface_ref *r = find_surface_ref_locked(surface_id);
        if (r && strcmp(r->kind, "panel") != 0 && strcmp(r->kind, "desktop") != 0) {
            if (!r->maximized) {
                r->x += dx;
                r->y += dy;
                r->rx = r->x;
                r->ry = r->y;
            }
            x = r->x; y = r->y; w = r->width; h = r->height;
            ok = TRUE;
        }
        pthread_mutex_unlock(&g_surf_mu);
        if (!ok) return make_error_json("INVALID_SURFACE", "surface cannot be moved");
        if (g_engine->set_geometry) g_engine->set_geometry(surface_id, x, y, w, h);
        json_object *res = json_object_new_object();
        json_object_object_add(res, "x", json_object_new_int(x));
        json_object_object_add(res, "y", json_object_new_int(y));
        return make_ok_json(res);
    }

    if (strcmp(method, "shell.resizeSurface") == 0) {
        json_object *v = NULL;
        int dw = 0, dh = 0;
        if (params && json_object_object_get_ex(params, "dw", &v) && v) dw = json_object_get_int(v);
        if (params && json_object_object_get_ex(params, "dh", &v) && v) dh = json_object_get_int(v);
        int x = 0, y = 0, w = 0, h = 0;
        gboolean ok = FALSE;
        pthread_mutex_lock(&g_surf_mu);
        struct surface_ref *r = find_surface_ref_locked(surface_id);
        if (r && strcmp(r->kind, "panel") != 0 && strcmp(r->kind, "desktop") != 0) {
            if (!r->maximized) {
                r->width += dw;
                r->height += dh;
                if (r->width < 360) r->width = 360;
                if (r->height < 240) r->height = 240;
                r->rw = r->width;
                r->rh = r->height;
            }
            x = r->x; y = r->y; w = r->width; h = r->height;
            ok = TRUE;
        }
        pthread_mutex_unlock(&g_surf_mu);
        if (!ok) return make_error_json("INVALID_SURFACE", "surface cannot be resized");
        if (g_engine->set_geometry) g_engine->set_geometry(surface_id, x, y, w, h);
        json_object *res = json_object_new_object();
        json_object_object_add(res, "width", json_object_new_int(w));
        json_object_object_add(res, "height", json_object_new_int(h));
        return make_ok_json(res);
    }

    if (strcmp(method, "shell.toggleMaximize") == 0) {
        int x = 0, y = 0, w = 0, h = 0;
        gboolean maximized = FALSE, ok = FALSE;
        pthread_mutex_lock(&g_surf_mu);
        struct surface_ref *r = find_surface_ref_locked(surface_id);
        if (r && strcmp(r->kind, "panel") != 0 && strcmp(r->kind, "desktop") != 0) {
            if (!r->maximized) {
                r->rx = r->x; r->ry = r->y; r->rw = r->width; r->rh = r->height;
                int wy = g_mon_y, wh = g_mon_h;
                if (strcmp(g_panel_position, "top") == 0) {
                    wy += g_panel_height;
                    wh -= g_panel_height;
                } else {
                    wh -= g_panel_height;
                }
                if (wh < 200) wh = 200;
                r->x = g_mon_x; r->y = wy;
                r->width = g_mon_w; r->height = wh;
                r->maximized = TRUE;
            } else {
                r->x = r->rx; r->y = r->ry;
                r->width = r->rw; r->height = r->rh;
                r->maximized = FALSE;
            }
            x = r->x; y = r->y; w = r->width; h = r->height;
            maximized = r->maximized;
            ok = TRUE;
        }
        pthread_mutex_unlock(&g_surf_mu);
        if (!ok) return make_error_json("INVALID_SURFACE", "surface cannot be maximized");
        if (g_engine->set_geometry) g_engine->set_geometry(surface_id, x, y, w, h);
        json_object *res = json_object_new_object();
        json_object_object_add(res, "x", json_object_new_int(x));
        json_object_object_add(res, "y", json_object_new_int(y));
        json_object_object_add(res, "width", json_object_new_int(w));
        json_object_object_add(res, "height", json_object_new_int(h));
        json_object_object_add(res, "maximized", json_object_new_boolean(maximized));
        return make_ok_json(res);
    }

    if (strcmp(method, "shell.getSurface") == 0) {
        json_object *res = NULL;
        pthread_mutex_lock(&g_surf_mu);
        struct surface_ref *r = find_surface_ref_locked(surface_id);
        if (r) res = surface_geometry_json(r);
        pthread_mutex_unlock(&g_surf_mu);
        if (!res) return make_error_json("NOT_FOUND", "surface not found");
        return make_ok_json(res);
    }
    return NULL;
}

/* Host callback used by the engine adapter's native JS bridge. */
static char *shell_rpc(void *userdata, uint32_t surface_id, const char *method, const char *params_json)
{
    (void)userdata;
    json_object *params = NULL;
    if (params_json && *params_json) {
        params = json_tokener_parse(params_json);
        if (params && !json_object_is_type(params, json_type_object)) {
            json_object_put(params);
            params = NULL;
        }
    }

    char *local = local_shell_rpc(surface_id, method, params);
    if (local) {
        if (params) json_object_put(params);
        return local;
    }

    int fd = connect_unix(g_socket_path);
    if (fd < 0) {
        if (params) json_object_put(params);
        return make_error_json("BACKEND_UNAVAILABLE", "cannot connect to ok-de-backendd socket");
    }
    json_object *req = json_object_new_object();
    json_object_object_add(req, "id", json_object_new_int(1));
    json_object_object_add(req, "method", json_object_new_string(method ? method : ""));
    json_object_object_add(req, "params", params ? params : json_object_new_object());
    const char *text = json_object_to_json_string_ext(req, JSON_C_TO_STRING_PLAIN);
    int w = okde_write_frame(fd, text, strlen(text));
    json_object_put(req);
    if (w != 0) {
        close(fd);
        return make_error_json("BACKEND_IO", "failed to write backend request");
    }

    char *frame = NULL;
    if (okde_read_frame(fd, &frame, NULL) != 0) {
        close(fd);
        return make_error_json("BACKEND_IO", "failed to read backend response");
    }
    close(fd);
    json_object *resp = json_tokener_parse(frame);
    free(frame);
    if (!resp || !json_object_is_type(resp, json_type_object)) {
        if (resp) json_object_put(resp);
        return make_error_json("BACKEND_PROTOCOL", "invalid backend response");
    }

    json_object *out = json_object_new_object();
    json_object *errobj = NULL;
    if (json_object_object_get_ex(resp, "error", &errobj) && errobj) {
        json_object_object_add(out, "ok", json_object_new_boolean(FALSE));
        json_object_object_add(out, "error", json_object_get(errobj));
    } else {
        json_object_object_add(out, "ok", json_object_new_boolean(TRUE));
        json_object *result = NULL;
        if (json_object_object_get_ex(resp, "result", &result) && result)
            json_object_object_add(out, "result", json_object_get(result));
        else
            json_object_object_add(out, "result", json_object_new_object());
    }
    json_object_put(resp);
    char *result = strdup(json_object_to_json_string_ext(out, JSON_C_TO_STRING_PLAIN));
    json_object_put(out);
    return result;
}

static char *engine_config_value(const char *path)
{
    char *contents = NULL;
    if (!path || !g_file_get_contents(path, &contents, NULL, NULL)) return NULL;
    char *found = NULL;
    char **lines = g_strsplit(contents, "\n", -1);
    for (int i = 0; lines[i] && !found; i++) {
        char *s = g_strstrip(lines[i]);
        if (*s == '\0' || *s == '#') continue;
        char *eq = strchr(s, '=');
        char *val = eq ? eq + 1 : s;
        val = g_strstrip(val);
        if (strncmp(val, "engine", 6) == 0) {
            /* tolerate "engine = name" even if we split at first '=' differently */
            char *eq2 = strchr(val, '=');
            if (eq2) val = g_strstrip(eq2 + 1);
        }
        if (*val) found = g_strdup(val);
    }
    g_strfreev(lines);
    g_free(contents);
    return found;
}

static const char *resolve_engine_lib_name(const char *name)
{
    if (strcmp(name, "webkitgtk") == 0) return "libok-de-engine-webkitgtk.so";
    if (strcmp(name, "qtwebkit") == 0) return "libok-de-engine-qtwebkit.so";
    if (strcmp(name, "qtwebengine6") == 0) return "libok-de-engine-qtwebengine6.so";
    if (strcmp(name, "qtwebengine5") == 0 || strcmp(name, "qtwebengine") == 0)
        return "libok-de-engine-qtwebengine5.so";
    return NULL;
}

static void query_monitor_and_settings(void)
{
    json_object *mons = backend_result("monitors.list", NULL);
    if (mons && json_object_is_type(mons, json_type_array)) {
        int n = (int)json_object_array_length(mons);
        json_object *chosen = NULL;
        for (int i = 0; i < n; i++) {
            json_object *m = json_object_array_get_idx(mons, i);
            json_object *prim = NULL;
            if (json_object_object_get_ex(m, "primary", &prim) && prim &&
                json_object_get_boolean(prim)) {
                chosen = m;
                break;
            }
            if (!chosen) chosen = m;
        }
        if (chosen) {
            json_object *v = NULL;
            if (json_object_object_get_ex(chosen, "x", &v) && v) g_mon_x = json_object_get_int(v);
            if (json_object_object_get_ex(chosen, "y", &v) && v) g_mon_y = json_object_get_int(v);
            if (json_object_object_get_ex(chosen, "width", &v) && v) g_mon_w = json_object_get_int(v);
            if (json_object_object_get_ex(chosen, "height", &v) && v) g_mon_h = json_object_get_int(v);
        }
    }
    if (mons) json_object_put(mons);

    json_object *settings = backend_result("settings.get", NULL);
    if (settings && json_object_is_type(settings, json_type_object)) {
        json_object *panel = NULL, *v = NULL;
        if (json_object_object_get_ex(settings, "panel", &panel) && panel &&
            json_object_object_get_ex(panel, "height", &v) && v) {
            int h = json_object_get_int(v);
            if (h >= 20 && h <= 120) g_panel_height = h;
        }
        if (json_object_object_get_ex(settings, "panel", &panel) && panel &&
            json_object_object_get_ex(panel, "position", &v) && v &&
            json_object_is_type(v, json_type_string)) {
            const char *pos = json_object_get_string(v);
            g_strlcpy(g_panel_position, (pos && strcmp(pos, "top") == 0) ? "top" : "bottom",
                      sizeof(g_panel_position));
        }
    }
    if (settings) json_object_put(settings);
    if (g_mon_w < 320) g_mon_w = 1024;
    if (g_mon_h < 240) g_mon_h = 768;
}

static void apply_panel_geometry(void)
{
    uint32_t panel_id = 0, desktop_id = 0;
    int py = (strcmp(g_panel_position, "top") == 0)
                 ? g_mon_y
                 : g_mon_y + g_mon_h - g_panel_height;
    pthread_mutex_lock(&g_surf_mu);
    if (g_surfaces) {
        for (guint i = 0; i < g_surfaces->len; i++) {
            struct surface_ref *r = &g_array_index(g_surfaces, struct surface_ref, i);
            if (strcmp(r->kind, "panel") == 0) {
                r->x = g_mon_x; r->y = py;
                r->width = g_mon_w; r->height = g_panel_height;
                panel_id = r->id;
            } else if (strcmp(r->kind, "desktop") == 0) {
                r->x = g_mon_x; r->y = g_mon_y;
                r->width = g_mon_w; r->height = g_mon_h;
                desktop_id = r->id;
            }
        }
    }
    pthread_mutex_unlock(&g_surf_mu);
    if (panel_id && g_engine && g_engine->set_geometry)
        g_engine->set_geometry(panel_id, g_mon_x, py, g_mon_w, g_panel_height);
    if (desktop_id && g_engine && g_engine->set_geometry)
        g_engine->set_geometry(desktop_id, g_mon_x, g_mon_y, g_mon_w, g_mon_h);
}

static void add_surface_ref(uint32_t id, const char *kind, int x, int y, int width, int height)
{
    struct surface_ref ref;
    memset(&ref, 0, sizeof(ref));
    ref.id = id;
    ref.visible = TRUE;
    ref.x = x; ref.y = y; ref.width = width; ref.height = height;
    ref.rx = x; ref.ry = y; ref.rw = width; ref.rh = height;
    strncpy(ref.kind, kind ? kind : "", sizeof(ref.kind) - 1);
    pthread_mutex_lock(&g_surf_mu);
    if (!g_surfaces) g_surfaces = g_array_new(FALSE, FALSE, sizeof(struct surface_ref));
    g_array_append_val(g_surfaces, ref);
    pthread_mutex_unlock(&g_surf_mu);
}

static gboolean set_surface_visible(const char *kind, gboolean visible, uint32_t *id_out)
{
    gboolean found = FALSE;
    pthread_mutex_lock(&g_surf_mu);
    if (g_surfaces) {
        for (guint i = 0; i < g_surfaces->len; i++) {
            struct surface_ref *r = &g_array_index(g_surfaces, struct surface_ref, i);
            if (strcmp(r->kind, kind) == 0) {
                r->visible = visible;
                if (id_out) *id_out = r->id;
                found = TRUE;
                break;
            }
        }
    }
    pthread_mutex_unlock(&g_surf_mu);
    return found;
}

static void hide_surface_kind(const char *kind)
{
    uint32_t id = 0;
    if (kind && set_surface_visible(kind, FALSE, &id) && id && g_engine->hide_surface)
        g_engine->hide_surface(id);
}

static uint32_t open_named_surface(const char *kind)
{
    if (!g_engine || !kind || !*kind) return 0;
    if (strcmp(kind, "panel") == 0 || strcmp(kind, "desktop") == 0) return 0;
    uint32_t existing_id = 0;
    gboolean existing_visible = FALSE;
    pthread_mutex_lock(&g_surf_mu);
    if (g_surfaces) {
        for (guint i = 0; i < g_surfaces->len; i++) {
            struct surface_ref *r = &g_array_index(g_surfaces, struct surface_ref, i);
            if (strcmp(r->kind, kind) == 0) {
                existing_id = r->id;
                existing_visible = r->visible;
                break;
            }
        }
    }
    pthread_mutex_unlock(&g_surf_mu);
    if (existing_id) {
        if (existing_visible) {
            hide_surface_kind(kind);
        } else {
            set_surface_visible(kind, TRUE, NULL);
            if (g_engine->show_surface) g_engine->show_surface(existing_id);
        }
        return existing_id;
    }
    int w = 700, h = 500;
    if (strcmp(kind, "launcher") == 0) { w = 460; h = 560; }
    else if (strcmp(kind, "settings") == 0) { w = 680; h = 520; }
    else if (strcmp(kind, "files") == 0) { w = 760; h = 520; }
    else if (strcmp(kind, "terminal") == 0) { w = 760; h = 480; }
    int x = g_mon_x + (g_mon_w - w) / 2;
    int y = g_mon_y + (g_mon_h - g_panel_height - h) / 2;
    if (y < g_mon_y + 10) y = g_mon_y + 10;
    char *url = g_strdup_printf("okde-ui://%s/index.html", kind);
    uint32_t id = g_engine->create_surface(kind, url, x, y, w, h, 0);
    g_free(url);
    if (id && g_engine->bind_bridge)
        g_engine->bind_bridge(id, shell_rpc, NULL);
    if (id) add_surface_ref(id, kind, x, y, w, h);
    return id;
}

static gpointer backend_event_thread(gpointer data)
{
    (void)data;
    while (g_running) {
        int fd = connect_unix(g_socket_path);
        if (fd < 0) {
            g_usleep(1000 * 1000);
            continue;
        }
        char *frame = NULL;
        while (g_running && okde_read_frame(fd, &frame, NULL) == 0) {
            json_object *ev = json_tokener_parse(frame);
            free(frame);
            frame = NULL;
            if (!ev || !json_object_is_type(ev, json_type_object)) {
                if (ev) json_object_put(ev);
                continue;
            }
            json_object *eobj = NULL, *pobj = NULL;
            const char *ename = NULL;
            if (json_object_object_get_ex(ev, "event", &eobj) && eobj)
                ename = json_object_get_string(eobj);
            if (json_object_object_get_ex(ev, "params", &pobj) && pobj &&
                !json_object_is_type(pobj, json_type_object)) pobj = NULL;
            gboolean forward_to_js = TRUE;
            if (ename && strcmp(ename, "shell.open") == 0) {
                const char *kind = NULL;
                json_object *k = NULL;
                if (pobj && json_object_object_get_ex(pobj, "kind", &k) && k)
                    kind = json_object_get_string(k);
                open_named_surface(kind);
                forward_to_js = FALSE;
            } else if (ename && strcmp(ename, "shell.close") == 0) {
                const char *kind = NULL;
                json_object *k = NULL;
                if (pobj && json_object_object_get_ex(pobj, "kind", &k) && k)
                    kind = json_object_get_string(k);
                if (kind && strcmp(kind, "panel") != 0 && strcmp(kind, "desktop") != 0) {
                    hide_surface_kind(kind);
                }
                forward_to_js = FALSE;
            } else if (ename && strcmp(ename, "settings.changed") == 0) {
                query_monitor_and_settings();
                apply_panel_geometry();
            }
            if (forward_to_js && g_engine && g_engine->eval_js) {
                const char *evtext = json_object_to_json_string_ext(ev, JSON_C_TO_STRING_PLAIN);
                char *script = g_strdup_printf(
                    "window.okde && window.okde.__dispatch ? window.okde.__dispatch(%s) : 0;",
                    evtext);
                pthread_mutex_lock(&g_surf_mu);
                if (g_surfaces) {
                    for (guint i = 0; i < g_surfaces->len; i++) {
                        struct surface_ref *r = &g_array_index(g_surfaces, struct surface_ref, i);
                        g_engine->eval_js(r->id, script);
                    }
                }
                pthread_mutex_unlock(&g_surf_mu);
                g_free(script);
            }
            json_object_put(ev);
        }
        close(fd);
    }
    return NULL;
}

static gpointer signal_thread(gpointer data)
{
    (void)data;
    char b;
    while (read(g_signal_pipe[0], &b, 1) > 0) {
        if (g_engine && g_engine->quit) g_engine->quit();
        break;
    }
    return NULL;
}

static void print_usage(void)
{
    fprintf(stderr,
            "Usage: ok-de-shell [--engine NAME] [--engine-lib PATH] [--engine-dir DIR]\n"
            "                   [--ui-dir DIR] [--socket PATH] [--config PATH]\n");
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--engine") == 0 && i + 1 < argc) g_engine_name = g_strdup(argv[++i]);
        else if (strcmp(argv[i], "--engine-lib") == 0 && i + 1 < argc) g_engine_lib = g_strdup(argv[++i]);
        else if (strcmp(argv[i], "--engine-dir") == 0 && i + 1 < argc) g_engine_dir = g_strdup(argv[++i]);
        else if (strcmp(argv[i], "--ui-dir") == 0 && i + 1 < argc) g_ui_dir = g_strdup(argv[++i]);
        else if (strcmp(argv[i], "--socket") == 0 && i + 1 < argc) g_socket_path = g_strdup(argv[++i]);
        else if (strcmp(argv[i], "--config") == 0 && i + 1 < argc) g_config_path = g_strdup(argv[++i]);
        else if (strcmp(argv[i], "--help") == 0) { print_usage(); return 0; }
    }

    const char *runtime = g_getenv("XDG_RUNTIME_DIR");
    char *tmp_runtime = NULL;
    if (!runtime || !*runtime) {
        tmp_runtime = g_strdup_printf("/tmp/okde-runtime-%lu", (unsigned long)getuid());
        runtime = tmp_runtime;
    }
    char *tmp_sock = NULL;
    if (!g_socket_path) {
        tmp_sock = g_strdup_printf("%s/ok-de/backend.sock", runtime);
        g_socket_path = g_strdup(tmp_sock);
        g_free(tmp_sock);
    }
    if (!g_config_path) {
        const char *env = g_getenv("OKDE_WEBENGINE_CONF");
        g_config_path = g_strdup(env && *env ? env : "/etc/ok-de/webengine.conf");
    }
    if (!g_ui_dir) g_ui_dir = g_strdup("/usr/lib/ok-de/share/ok-de/ui");
    if (!g_engine_dir) {
        const char *env = g_getenv("OKDE_ENGINE_DIR");
        g_engine_dir = g_strdup(env && *env ? env : "/usr/lib/ok-de/lib/ok-de/shell/engines");
    }
    if (!g_engine_name) g_engine_name = engine_config_value(g_config_path);
    if (!g_engine_name || !*g_engine_name) {
        fprintf(stderr, "ok-de-shell: no web engine configured in %s (expected engine = qtwebengine6)\n",
                g_config_path);
        return 2;
    }
    if (!g_engine_name) g_engine_name = g_strdup("");
    char *engine_name_trim = g_strstrip(g_strdup(g_engine_name));
    g_free(g_engine_name);
    g_engine_name = engine_name_trim;

    char *lib_path = NULL;
    if (g_engine_lib) lib_path = g_strdup(g_engine_lib);
    else {
        const char *fname = resolve_engine_lib_name(g_engine_name);
        if (!fname) {
            fprintf(stderr, "ok-de-shell: unknown web engine '%s' in %s\n", g_engine_name, g_config_path);
            return 2;
        }
        lib_path = g_build_filename(g_engine_dir, fname, NULL);
    }

    void *handle = dlopen(lib_path, RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        fprintf(stderr, "ok-de-shell: cannot load engine %s: %s\n", lib_path, dlerror());
        return 1;
    }
    okde_engine_get_ops_fn get_ops = (okde_engine_get_ops_fn)dlsym(handle, "okde_engine_get_ops");
    if (!get_ops) {
        fprintf(stderr, "ok-de-shell: %s has no okde_engine_get_ops: %s\n", lib_path, dlerror());
        return 1;
    }
    g_engine = get_ops();
    if (!g_engine || g_engine->abi_version != OKDE_ENGINE_ABI_VERSION) {
        fprintf(stderr, "ok-de-shell: engine ABI mismatch in %s\n", lib_path);
        return 1;
    }
    fprintf(stderr, "ok-de-shell: loaded engine %s %s from %s\n",
            g_engine->name ? g_engine->name : "?", g_engine->version ? g_engine->version : "?", lib_path);

    if (pipe(g_signal_pipe) == 0) {
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = on_signal;
        sigaction(SIGINT, &sa, NULL);
        sigaction(SIGTERM, &sa, NULL);
    }

    if (g_engine->init(g_ui_dir, g_config_path) != 0) {
        fprintf(stderr, "ok-de-shell: engine init failed\n");
        return 1;
    }

    query_monitor_and_settings();

    /* Desktop background surface. */
    char *desktop_url = g_strdup("okde-ui://desktop/index.html");
    uint32_t desktop_id = g_engine->create_surface("desktop", desktop_url,
                                                   g_mon_x, g_mon_y, g_mon_w, g_mon_h,
                                                   OKDE_SURFACE_FLAG_ALWAYS_BOTTOM | OKDE_SURFACE_FLAG_SKIP_TASKBAR);
    g_free(desktop_url);
    if (desktop_id) {
        if (g_engine->bind_bridge) g_engine->bind_bridge(desktop_id, shell_rpc, NULL);
        add_surface_ref(desktop_id, "desktop", g_mon_x, g_mon_y, g_mon_w, g_mon_h);
    }

    /* Panel surface at the bottom edge. */
    char *panel_url = g_strdup("okde-ui://panel/index.html");
    int panel_y = (strcmp(g_panel_position, "top") == 0)
                      ? g_mon_y
                      : g_mon_y + g_mon_h - g_panel_height;
    uint32_t panel_id = g_engine->create_surface("panel", panel_url,
                                                 g_mon_x, panel_y,
                                                 g_mon_w, g_panel_height,
                                                 OKDE_SURFACE_FLAG_ALWAYS_TOP | OKDE_SURFACE_FLAG_SKIP_TASKBAR);
    g_free(panel_url);
    if (panel_id) {
        if (g_engine->bind_bridge) g_engine->bind_bridge(panel_id, shell_rpc, NULL);
        add_surface_ref(panel_id, "panel", g_mon_x, panel_y, g_mon_w, g_panel_height);
    }
    if (!desktop_id && !panel_id) {
        fprintf(stderr, "ok-de-shell: failed to create desktop or panel surface\n");
        g_engine->shutdown();
        return 1;
    }

    GThread *event_thread = g_thread_new("okde-backend-events", backend_event_thread, NULL);
    g_thread_unref(event_thread);
    GThread *sig_thread = g_thread_new("okde-signals", signal_thread, NULL);
    g_thread_unref(sig_thread);

    int rc = g_engine->run();
    g_running = 0;

    pthread_mutex_lock(&g_surf_mu);
    if (g_surfaces) {
        for (guint i = 0; i < g_surfaces->len; i++) {
            struct surface_ref *r = &g_array_index(g_surfaces, struct surface_ref, i);
            if (g_engine->destroy_surface) g_engine->destroy_surface(r->id);
        }
        g_array_unref(g_surfaces);
        g_surfaces = NULL;
    }
    pthread_mutex_unlock(&g_surf_mu);
    if (g_engine->shutdown) g_engine->shutdown();
    dlclose(handle);
    return rc;
}