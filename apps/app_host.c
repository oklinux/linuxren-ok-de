/*
 * ok-de-app-host: shared C host for independent ok-de applications.
 * Each app is its own process with one X11 surface, the same native bridge,
 * the same HTML/CSS/JS helpers and the same backend socket as ok-de-shell.
 */
#define _GNU_SOURCE
#include "app_host.h"
#include "../common/okde_engine.h"
#include "../common/okde_glib.h"
#include "../common/okde_json.h"
#include "../common/okde_rpc.h"
#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static const struct okde_engine_ops *g_engine = NULL;
static const struct okde_app_desc *g_desc = NULL;
static char *g_socket_path = NULL;
static char *g_ui_dir = NULL;
static char *g_config_path = NULL;
static char *g_engine_name = NULL;
static char *g_engine_dir = NULL;
static char *g_engine_lib = NULL;
static char **g_app_args = NULL;
static int g_app_argc = 0;

static uint32_t g_surface_id = 0;
static int g_x = 0, g_y = 0, g_w = 720, g_h = 520;
static int g_rx = 0, g_ry = 0, g_rw = 720, g_rh = 520;
static gboolean g_maximized = FALSE;
static int g_mon_x = 0, g_mon_y = 0, g_mon_w = 1024, g_mon_h = 768;
static int g_panel_height = 34;
static char g_panel_position[16] = "bottom";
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

static json_object *app_info_json(void)
{
    json_object *res = json_object_new_object();
    json_object_object_add(res, "id", json_object_new_string(g_desc->id));
    json_object_object_add(res, "title", json_object_new_string(g_desc->title));
    json_object *args = json_object_new_array();
    for (int i = 0; i < g_app_argc; i++)
        json_object_array_add(args, json_object_new_string(g_app_args[i]));
    json_object_object_add(res, "args", args);
    return res;
}

static void request_quit(void)
{
    g_running = 0;
    if (g_engine && g_engine->quit) g_engine->quit();
}

static json_object *surface_geometry_json(void)
{
    json_object *o = json_object_new_object();
    json_object_object_add(o, "x", json_object_new_int(g_x));
    json_object_object_add(o, "y", json_object_new_int(g_y));
    json_object_object_add(o, "width", json_object_new_int(g_w));
    json_object_object_add(o, "height", json_object_new_int(g_h));
    json_object_object_add(o, "maximized", json_object_new_boolean(g_maximized));
    return o;
}

static char *local_rpc(const char *method, json_object *params)
{
    if (!method) return NULL;
    if (strcmp(method, "app.info") == 0) return make_ok_json(app_info_json());
    if (strcmp(method, "app.quit") == 0 || strcmp(method, "shell.requestClose") == 0) {
        request_quit();
        return make_ok_json(json_object_new_object());
    }
    if (strcmp(method, "shell.requestOpen") == 0) return NULL;
    if (strncmp(method, "shell.", 6) != 0) return NULL;

    json_object *v = NULL;
    if (strcmp(method, "shell.moveSurface") == 0) {
        int dx = 0, dy = 0;
        if (params && json_object_object_get_ex(params, "dx", &v) && v) dx = json_object_get_int(v);
        if (params && json_object_object_get_ex(params, "dy", &v) && v) dy = json_object_get_int(v);
        if (!g_maximized) {
            g_x += dx; g_y += dy; g_rx = g_x; g_ry = g_y;
        }
        if (g_engine && g_engine->set_geometry && g_surface_id)
            g_engine->set_geometry(g_surface_id, g_x, g_y, g_w, g_h);
        json_object *res = json_object_new_object();
        json_object_object_add(res, "x", json_object_new_int(g_x));
        json_object_object_add(res, "y", json_object_new_int(g_y));
        return make_ok_json(res);
    }
    if (strcmp(method, "shell.resizeSurface") == 0) {
        int dw = 0, dh = 0;
        if (params && json_object_object_get_ex(params, "dw", &v) && v) dw = json_object_get_int(v);
        if (params && json_object_object_get_ex(params, "dh", &v) && v) dh = json_object_get_int(v);
        if (!g_maximized) {
            g_w += dw; g_h += dh;
            if (g_w < 360) g_w = 360;
            if (g_h < 240) g_h = 240;
            g_rw = g_w; g_rh = g_h;
        }
        if (g_engine && g_engine->set_geometry && g_surface_id)
            g_engine->set_geometry(g_surface_id, g_x, g_y, g_w, g_h);
        json_object *res = json_object_new_object();
        json_object_object_add(res, "width", json_object_new_int(g_w));
        json_object_object_add(res, "height", json_object_new_int(g_h));
        return make_ok_json(res);
    }
    if (strcmp(method, "shell.toggleMaximize") == 0) {
        if (!g_maximized) {
            g_rx = g_x; g_ry = g_y; g_rw = g_w; g_rh = g_h;
            int wy = g_mon_y, wh = g_mon_h - g_panel_height;
            if (strcmp(g_panel_position, "top") == 0) wy += g_panel_height;
            if (wh < 200) wh = 200;
            g_x = g_mon_x; g_y = wy; g_w = g_mon_w; g_h = wh;
            g_maximized = TRUE;
        } else {
            g_x = g_rx; g_y = g_ry; g_w = g_rw; g_h = g_rh;
            g_maximized = FALSE;
        }
        if (g_engine && g_engine->set_geometry && g_surface_id)
            g_engine->set_geometry(g_surface_id, g_x, g_y, g_w, g_h);
        return make_ok_json(surface_geometry_json());
    }
    if (strcmp(method, "shell.getSurface") == 0)
        return make_ok_json(surface_geometry_json());
    return NULL;
}

static char *app_rpc(void *userdata, uint32_t surface_id, const char *method, const char *params_json)
{
    (void)userdata; (void)surface_id;
    json_object *params = NULL;
    if (params_json && *params_json) {
        params = json_tokener_parse(params_json);
        if (params && !json_object_is_type(params, json_type_object)) {
            json_object_put(params);
            params = NULL;
        }
    }
    char *local = local_rpc(method, params);
    if (local) {
        if (params) json_object_put(params);
        return local;
    }
    if (g_desc && g_desc->rpc && method && strncmp(method, "mail.", 5) == 0) {
        char *hooked = g_desc->rpc(g_desc->rpc_userdata, surface_id, method, params_json);
        if (hooked) {
            if (params) json_object_put(params);
            return hooked;
        }
    }
    int fd = connect_unix(g_socket_path);
    if (fd < 0) {
        if (params) json_object_put(params);
        return make_error_json("BACKEND_UNAVAILABLE", "cannot connect to ok-de-backendd socket");
    }
    json_object *req = json_object_new_object();
    json_object_object_add(req, "id", json_object_new_int(1));
    json_object_object_add(req, "method", json_object_new_string(method ? method : ""));
    json_object_object_add(req, "params", params ? json_object_get(params) : json_object_new_object());
    const char *text = json_object_to_json_string_ext(req, JSON_C_TO_STRING_PLAIN);
    int w = okde_write_frame(fd, text, strlen(text));
    json_object_put(req);
    if (params) json_object_put(params);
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
        if (eq) {
            *eq = '\0';
            char *key = g_strstrip(s);
            char *val = g_strstrip(eq + 1);
            if (strcmp(key, "engine") == 0 && *val) found = g_strdup(val);
        } else if (*s) {
            found = g_strdup(s);
        }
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

static char *prefix_from_exe(void)
{
    const char *env = g_getenv("OKDE_PREFIX");
    if (env && *env) return g_strdup(env);
    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0) return g_strdup("/usr/lib/ok-de");
    exe[n] = '\0';
    char *dir = g_path_get_dirname(exe);
    char *base = g_path_get_basename(dir);
    if (strcmp(base, "bin") == 0) {
        char *parent = g_path_get_dirname(dir);
        g_free(base);
        g_free(dir);
        return parent;
    }
    g_free(base);
    g_free(dir);
    return g_strdup("/usr/lib/ok-de");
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
                json_object_get_boolean(prim)) { chosen = m; break; }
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
            if (g_engine && g_engine->eval_js && g_surface_id) {
                const char *evtext = json_object_to_json_string_ext(ev, JSON_C_TO_STRING_PLAIN);
                char *script = g_strdup_printf(
                    "window.okde && window.okde.__dispatch ? window.okde.__dispatch(%s) : 0;",
                    evtext);
                g_engine->eval_js(g_surface_id, script);
                g_free(script);
            }
            json_object *eobj = NULL;
            const char *ename = NULL;
            if (json_object_object_get_ex(ev, "event", &eobj) && eobj)
                ename = json_object_get_string(eobj);
            if (ename && strcmp(ename, "settings.changed") == 0)
                query_monitor_and_settings();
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
        request_quit();
        break;
    }
    return NULL;
}

static void print_usage(const char *prog)
{
    fprintf(stderr,
            "Usage: %s [--ui-dir DIR] [--engine NAME] [--engine-lib PATH]\n"
            "          [--engine-dir DIR] [--socket PATH] [--config PATH]\n"
            "          [--geometry WxH] [-- ARGS...]\n", prog);
}

int okde_app_main(const struct okde_app_desc *desc, int argc, char **argv)
{
    g_desc = desc;
    if (!desc || !desc->id || !desc->title || !*desc->id || !*desc->title) return 2;
    g_w = g_rw = desc->width > 0 ? desc->width : 720;
    g_h = g_rh = desc->height > 0 ? desc->height : 520;

    int out_argc = 0;
    g_app_args = calloc((size_t)argc + 1, sizeof(char *));
    if (!g_app_args) return 1;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--ui-dir") == 0 && i + 1 < argc) g_ui_dir = g_strdup(argv[++i]);
        else if (strcmp(argv[i], "--engine") == 0 && i + 1 < argc) g_engine_name = g_strdup(argv[++i]);
        else if (strcmp(argv[i], "--engine-lib") == 0 && i + 1 < argc) g_engine_lib = g_strdup(argv[++i]);
        else if (strcmp(argv[i], "--engine-dir") == 0 && i + 1 < argc) g_engine_dir = g_strdup(argv[++i]);
        else if (strcmp(argv[i], "--socket") == 0 && i + 1 < argc) g_socket_path = g_strdup(argv[++i]);
        else if (strcmp(argv[i], "--config") == 0 && i + 1 < argc) g_config_path = g_strdup(argv[++i]);
        else if (strcmp(argv[i], "--geometry") == 0 && i + 1 < argc) {
            int w = 0, h = 0;
            if (sscanf(argv[++i], "%dx%d", &w, &h) == 2 && w >= 360 && h >= 240) {
                g_w = g_rw = w; g_h = g_rh = h;
            }
        } else if (strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else if (strcmp(argv[i], "--") == 0) {
            for (int j = i + 1; j < argc; j++) g_app_args[out_argc++] = argv[j];
            break;
        } else {
            g_app_args[out_argc++] = argv[i];
        }
    }
    g_app_argc = out_argc;

    char *prefix = prefix_from_exe();
    const char *runtime = g_getenv("XDG_RUNTIME_DIR");
    char *tmp_runtime = NULL;
    if (!runtime || !*runtime) {
        tmp_runtime = g_strdup_printf("/tmp/okde-runtime-%lu", (unsigned long)getuid());
        runtime = tmp_runtime;
    }
    if (!g_socket_path) {
        const char *env = g_getenv("OKDE_SOCKET");
        if (env && *env) g_socket_path = g_strdup(env);
        else g_socket_path = g_strdup_printf("%s/ok-de/backend.sock", runtime);
    }
    if (!g_ui_dir) {
        const char *env = g_getenv("OKDE_APP_UI_DIR");
        if (env && *env) g_ui_dir = g_strdup(env);
        else g_ui_dir = g_build_filename(prefix, "share", "ok-de", "apps", desc->id, NULL);
    }
    if (!g_config_path) {
        const char *env = g_getenv("OKDE_CONFIG");
        if (env && *env) g_config_path = g_strdup(env);
        else {
            char *p = g_build_filename(prefix, "etc", "ok-de", "webengine.conf", NULL);
            if (g_file_test(p, G_FILE_TEST_IS_REGULAR)) g_config_path = p;
            else { g_free(p); g_config_path = g_strdup("/etc/ok-de/webengine.conf"); }
        }
    }
    if (!g_engine_dir) {
        const char *env = g_getenv("OKDE_ENGINE_DIR");
        if (env && *env) g_engine_dir = g_strdup(env);
        else g_engine_dir = g_build_filename(prefix, "lib", "ok-de", "shell", "engines", NULL);
    }
    if (!g_engine_name) {
        const char *env = g_getenv("OKDE_WEBENGINE");
        if (env && *env) g_engine_name = g_strdup(env);
        else g_engine_name = engine_config_value(g_config_path);
    }
    g_free(prefix);
    if (!g_engine_name || !*g_engine_name) {
        fprintf(stderr, "%s: no web engine configured in %s\n", argv[0], g_config_path);
        return 2;
    }
    char *trimmed = g_strstrip(g_strdup(g_engine_name));
    g_free(g_engine_name);
    g_engine_name = trimmed;

    char *lib_path = NULL;
    if (g_engine_lib) lib_path = g_strdup(g_engine_lib);
    else {
        const char *fname = resolve_engine_lib_name(g_engine_name);
        if (!fname) {
            fprintf(stderr, "%s: unknown web engine '%s'\n", argv[0], g_engine_name);
            return 2;
        }
        lib_path = g_build_filename(g_engine_dir, fname, NULL);
    }
    void *handle = dlopen(lib_path, RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        fprintf(stderr, "%s: cannot load engine %s: %s\n", argv[0], lib_path, dlerror());
        return 1;
    }
    okde_engine_get_ops_fn get_ops = (okde_engine_get_ops_fn)dlsym(handle, "okde_engine_get_ops");
    if (!get_ops) {
        fprintf(stderr, "%s: %s has no okde_engine_get_ops\n", argv[0], lib_path);
        return 1;
    }
    g_engine = get_ops();
    if (!g_engine || g_engine->abi_version != OKDE_ENGINE_ABI_VERSION) {
        fprintf(stderr, "%s: engine ABI mismatch in %s\n", argv[0], lib_path);
        return 1;
    }

    if (pipe(g_signal_pipe) == 0) {
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = on_signal;
        sigaction(SIGINT, &sa, NULL);
        sigaction(SIGTERM, &sa, NULL);
    }

    if (g_engine->init(g_ui_dir, g_config_path) != 0) {
        fprintf(stderr, "%s: engine init failed\n", argv[0]);
        return 1;
    }
    query_monitor_and_settings();
    g_x = g_mon_x + (g_mon_w - g_w) / 2;
    g_y = g_mon_y + (g_mon_h - g_panel_height - g_h) / 2;
    if (g_x < g_mon_x) g_x = g_mon_x;
    if (g_y < g_mon_y + 8) g_y = g_mon_y + 8;
    g_rx = g_x; g_ry = g_y;

    char *url = g_strdup("okde-ui://index.html");
    g_surface_id = g_engine->create_surface(desc->id, url, g_x, g_y, g_w, g_h, 0);
    g_free(url);
    if (!g_surface_id) {
        fprintf(stderr, "%s: failed to create application surface\n", argv[0]);
        if (g_engine->shutdown) g_engine->shutdown();
        dlclose(handle);
        return 1;
    }
    if (g_engine->bind_bridge) g_engine->bind_bridge(g_surface_id, app_rpc, NULL);

    GThread *event_thread = g_thread_new("okde-app-events", backend_event_thread, NULL);
    g_thread_unref(event_thread);
    GThread *sig_thread = g_thread_new("okde-app-signals", signal_thread, NULL);
    g_thread_unref(sig_thread);

    int rc = g_engine->run();
    g_running = 0;
    if (g_surface_id && g_engine->destroy_surface) g_engine->destroy_surface(g_surface_id);
    if (g_engine->shutdown) g_engine->shutdown();
    dlclose(handle);
    return rc;
}