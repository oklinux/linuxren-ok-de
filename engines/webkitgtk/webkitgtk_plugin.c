/*
 * ok-de WebKitGTK engine adapter (C, GTK3 + webkit2gtk-4.x).
 * Tested against GTK 3.24 / WebKit2GTK 2.38 on Ubuntu 20.04 (x86_64).
 */
#define _GNU_SOURCE
#include <gtk/gtk.h>
#include <webkit2/webkit2.h>
#include <jsc/jsc.h>
#include <json-c/json.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../common/okde_engine.h"

#define MAX_SURFACES 64

struct WkSurface {
    uint32_t id;
    char kind[32];
    GtkWidget *window;
    GtkWidget *webview;
    okde_engine_rpc_fn rpc;
    void *userdata;
    gboolean visible;
    uint32_t flags;
    int x, y, width, height;
    char *uri;
};

static struct WkSurface g_surfaces[MAX_SURFACES];
static int g_surface_count = 0;
static uint32_t g_next_id = 0;
static char *g_ui_dir = NULL;
static pthread_t g_main_thread;
static gboolean g_initialized = FALSE;

struct MainCall {
    void (*fn)(void *);
    void *arg;
    GMutex mu;
    GCond cond;
    gboolean done;
};

static gboolean main_call_cb(gpointer data)
{
    struct MainCall *c = data;
    c->fn(c->arg);
    g_mutex_lock(&c->mu);
    c->done = TRUE;
    g_cond_signal(&c->cond);
    g_mutex_unlock(&c->mu);
    return G_SOURCE_REMOVE;
}

static void call_on_gtk_main(void (*fn)(void *), void *arg)
{
    if (!g_initialized) return;
    if (pthread_equal(pthread_self(), g_main_thread)) {
        fn(arg);
        return;
    }
    struct MainCall c;
    memset(&c, 0, sizeof(c));
    c.fn = fn;
    c.arg = arg;
    g_mutex_init(&c.mu);
    g_cond_init(&c.cond);
    g_main_context_invoke(NULL, main_call_cb, &c);
    g_mutex_lock(&c.mu);
    while (!c.done) g_cond_wait(&c.cond, &c.mu);
    g_mutex_unlock(&c.mu);
    g_mutex_clear(&c.mu);
    g_cond_clear(&c.cond);
}

static struct WkSurface *find_surface(uint32_t id)
{
    for (int i = 0; i < g_surface_count; i++) {
        if (g_surfaces[i].id == id) return &g_surfaces[i];
    }
    return NULL;
}

static gboolean path_under_ui_dir(const char *path)
{
    if (!g_ui_dir || !path) return FALSE;
    char *canon = g_canonicalize_filename(path, NULL);
    size_t n = strlen(g_ui_dir);
    gboolean ok = (strcmp(canon, g_ui_dir) == 0) ||
                  (strncmp(canon, g_ui_dir, n) == 0 && canon[n] == '/');
    g_free(canon);
    return ok;
}

static char *resolve_ui_uri(const char *uri)
{
    if (!uri) return NULL;
    if (g_str_has_prefix(uri, "okde-ui://")) {
        const char *rest = uri + strlen("okde-ui://");
        while (*rest == '/') rest++;
        char *suffix = NULL;
        const char *q = strpbrk(rest, "?#");
        char *rel = NULL;
        if (q) {
            rel = g_strndup(rest, (gsize)(q - rest));
            suffix = g_strdup(q);
        } else {
            rel = g_strdup(rest);
        }
        char *path = g_build_filename(g_ui_dir, rel, NULL);
        g_free(rel);
        if (!g_file_test(path, G_FILE_TEST_IS_REGULAR) || !path_under_ui_dir(path)) {
            g_free(path);
            path = g_build_filename(g_ui_dir, "panel", "index.html", NULL);
        }
        char *base = g_filename_to_uri(path, NULL, NULL);
        g_free(path);
        if (base && suffix) {
            char *full = g_strconcat(base, suffix, NULL);
            g_free(base);
            g_free(suffix);
            return full;
        }
        g_free(suffix);
        return base;
    }
    if (g_str_has_prefix(uri, "file://")) {
        char *path = g_filename_from_uri(uri, NULL, NULL);
        if (!path) return NULL;
        gboolean ok = path_under_ui_dir(path);
        g_free(path);
        if (!ok) return NULL;
        return g_strdup(uri);
    }
    return NULL;
}

static const char *kWkBridgeJs =
"(function(){\n"
"  var seq=0, pending={}, listeners={};\n"
"  window.__okdeBridgeReply=function(id, raw){\n"
"    var p=pending[id]; if(!p) return; delete pending[id];\n"
"    var r=raw; if(typeof r==='string'){ try{r=JSON.parse(r);}catch(e){} }\n"
"    if(r && r.ok===true) p.resolve(r.result);\n"
"    else p.reject(r && r.error ? r.error : {code:'BRIDGE_PROTOCOL',message:'invalid bridge response'});\n"
"  };\n"
"  window.okde={\n"
"    ready:true,\n"
"    call:function(method, params){\n"
"      return new Promise(function(resolve,reject){\n"
"        var id=++seq; pending[id]={resolve:resolve,reject:reject};\n"
"        try { window.webkit.messageHandlers.okdeBridge.postMessage(JSON.stringify({id:id,method:method,params:params||{}})); }\n"
"        catch(e){ delete pending[id]; reject({code:'BRIDGE_UNAVAILABLE',message:String(e)}); }\n"
"      });\n"
"    },\n"
"    on:function(event,cb){ if(!listeners[event]) listeners[event]=[]; listeners[event].push(cb); return function(){ var a=listeners[event]||[]; var i=a.indexOf(cb); if(i>=0)a.splice(i,1); }; },\n"
"    __dispatch:function(ev){ if(!ev||!ev.event)return; var a=listeners[ev.event]||[]; a.slice().forEach(function(cb){ try{cb(ev.params||{});}catch(e){console.error(e);} }); }\n"
"  };\n"
"  try { window.dispatchEvent(new Event('okde-ready')); } catch(e) {}\n"
"})();\n";

static void reply_to_js(struct WkSurface *s, gint64 req_id, const char *resp_json)
{
    if (!s || !s->webview || !resp_json) return;
    char *script = g_strdup_printf(
        "window.__okdeBridgeReply && window.__okdeBridgeReply(%" G_GINT64_FORMAT ", %s);",
        req_id, resp_json);
    webkit_web_view_run_javascript(WEBKIT_WEB_VIEW(s->webview), script, NULL, NULL, NULL);
    g_free(script);
}

static void on_script_message(WebKitUserContentManager *ucm,
                              WebKitJavascriptResult *js_result,
                              gpointer user_data)
{
    (void)ucm;
    struct WkSurface *s = user_data;
    JSCValue *val = webkit_javascript_result_get_js_value(js_result);
    char *text = val ? jsc_value_to_string(val) : NULL;
    if (!text) return;
    json_object *req = json_tokener_parse(text);
    g_free(text);
    if (!req || !json_object_is_type(req, json_type_object)) {
        if (req) json_object_put(req);
        reply_to_js(s, 0,
            "{\"ok\":false,\"error\":{\"code\":\"BRIDGE_PROTOCOL\",\"message\":\"invalid request json\"}}");
        return;
    }
    json_object *idobj = NULL, *mobj = NULL, *pobj = NULL;
    gint64 req_id = 0;
    if (json_object_object_get_ex(req, "id", &idobj) && idobj)
        req_id = json_object_get_int64(idobj);
    const char *method = NULL;
    if (json_object_object_get_ex(req, "method", &mobj) && mobj)
        method = json_object_get_string(mobj);
    const char *params_text = "{}";
    char *owned_params = NULL;
    if (json_object_object_get_ex(req, "params", &pobj) && pobj &&
        json_object_is_type(pobj, json_type_object)) {
        owned_params = g_strdup(json_object_to_json_string_ext(pobj, JSON_C_TO_STRING_PLAIN));
        params_text = owned_params;
    }
    char *resp = NULL;
    if (s && s->rpc && method)
        resp = s->rpc(s->userdata, s->id, method, params_text);
    else
        resp = g_strdup("{\"ok\":false,\"error\":{\"code\":\"BRIDGE_NOT_BOUND\",\"message\":\"bridge not bound\"}}");
    if (!resp)
        resp = g_strdup("{\"ok\":false,\"error\":{\"code\":\"BRIDGE_ERROR\",\"message\":\"empty response\"}}");
    reply_to_js(s, req_id, resp);
    g_free(resp);
    g_free(owned_params);
    json_object_put(req);
}

static gboolean decide_policy_cb(WebKitWebView *webview,
                                 WebKitPolicyDecision *decision,
                                 WebKitPolicyDecisionType type,
                                 gpointer user_data)
{
    struct WkSurface *s = user_data;
    (void)webview;
    if (type != WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION &&
        type != WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION)
        return FALSE;
    if (type == WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION) {
        webkit_policy_decision_ignore(decision);
        return TRUE;
    }
    WebKitNavigationPolicyDecision *nav = WEBKIT_NAVIGATION_POLICY_DECISION(decision);
    WebKitNavigationAction *action = webkit_navigation_policy_decision_get_navigation_action(nav);
    WebKitURIRequest *req = action ? webkit_navigation_action_get_request(action) : NULL;
    const char *uri = req ? webkit_uri_request_get_uri(req) : NULL;
    if (!uri) return FALSE;
    if (strcmp(uri, "about:blank") == 0) return FALSE;
    if (s && strcmp(s->kind, "ok-de-browser") == 0 &&
        (strncasecmp(uri, "http://", 7) == 0 || strncasecmp(uri, "https://", 8) == 0))
        return FALSE;
    char *resolved = resolve_ui_uri(uri);
    if (!resolved) {
        webkit_policy_decision_ignore(decision);
        return TRUE;
    }
    g_free(resolved);
    return FALSE;
}

static gboolean on_delete_event(GtkWidget *w, GdkEvent *ev, gpointer data)
{
    (void)ev;
    struct WkSurface *s = data;
    gtk_widget_hide(w);
    if (s) s->visible = FALSE;
    return TRUE;
}

static const char *surface_title(const char *kind)
{
    if (!kind) return "ok-de";
    if (strcmp(kind, "launcher") == 0) return "ok-de Launcher";
    if (strcmp(kind, "settings") == 0) return "ok-de Settings";
    if (strcmp(kind, "files") == 0) return "ok-de Files";
    if (strcmp(kind, "terminal") == 0) return "ok-de Terminal";
    if (strcmp(kind, "panel") == 0) return "ok-de Panel";
    if (strcmp(kind, "desktop") == 0) return "ok-de Desktop";
    if (strcmp(kind, "ok-de-settings") == 0) return "ok-de 设置中心";
    if (strcmp(kind, "ok-de-calculator") == 0) return "ok-de 计算器";
    if (strcmp(kind, "ok-de-paint") == 0) return "ok-de 画图";
    if (strcmp(kind, "ok-de-burn") == 0) return "ok-de 光盘刻录";
    if (strcmp(kind, "ok-de-screenrecord") == 0) return "ok-de 录屏";
    if (strcmp(kind, "ok-de-livecast") == 0) return "ok-de 直播助手";
    if (strcmp(kind, "ok-de-wechat") == 0) return "ok-de 网页版微信";
    if (strcmp(kind, "ok-de-editor") == 0) return "ok-de 文本编辑器";
    if (strcmp(kind, "ok-de-calendar") == 0) return "ok-de 日历";
    if (strcmp(kind, "ok-de-browser") == 0) return "ok-de 浏览器";
    if (strcmp(kind, "ok-de-video") == 0) return "ok-de 视频播放器";
    if (strcmp(kind, "ok-de-music") == 0) return "ok-de 音乐播放器";
    if (strcmp(kind, "ok-de-mail") == 0) return "ok-de 邮件";
    if (strcmp(kind, "ok-de-games-doudizhu") == 0) return "ok-de 斗地主";
    if (strcmp(kind, "ok-de-games-shark") == 0) return "ok-de 大鲨鱼";
    if (strcmp(kind, "ok-de-games-house") == 0) return "ok-de 拆房子";
    if (strcmp(kind, "ok-de-games-go") == 0) return "ok-de 围棋";
    if (strcmp(kind, "ok-de-games-xiangqi") == 0) return "ok-de 象棋";
    if (strcmp(kind, "ok-de-games-gomoku") == 0) return "ok-de 五子棋";
    if (strcmp(kind, "ok-de-games-dj") == 0) return "ok-de 打碟机";
    if (strcmp(kind, "ok-de-games-plane") == 0) return "ok-de 打飞机";
    if (*kind) return kind;
    return "ok-de";
}

static gboolean on_context_menu(WebKitWebView *webview, WebKitContextMenu *menu,
                                GdkEvent *event, WebKitHitTestResult *hit, gpointer data)
{
    (void)webview; (void)menu; (void)event; (void)hit; (void)data;
    return TRUE;
}

static void do_create(void *arg)
{
    struct WkSurface *s = arg;
    GtkWidget *window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
    gtk_window_set_title(GTK_WINDOW(window), surface_title(s->kind));

    if (strcmp(s->kind, "panel") == 0) {
        gtk_window_set_type_hint(GTK_WINDOW(window), GDK_WINDOW_TYPE_HINT_DOCK);
        gtk_window_set_skip_taskbar_hint(GTK_WINDOW(window), TRUE);
        gtk_window_set_skip_pager_hint(GTK_WINDOW(window), TRUE);
    } else if (strcmp(s->kind, "desktop") == 0) {
        gtk_window_set_type_hint(GTK_WINDOW(window), GDK_WINDOW_TYPE_HINT_DESKTOP);
        gtk_window_set_skip_taskbar_hint(GTK_WINDOW(window), TRUE);
        gtk_window_set_skip_pager_hint(GTK_WINDOW(window), TRUE);
    }
    if (s->flags & OKDE_SURFACE_FLAG_ALWAYS_TOP) gtk_window_set_keep_above(GTK_WINDOW(window), TRUE);
    if (s->flags & OKDE_SURFACE_FLAG_ALWAYS_BOTTOM) gtk_window_set_keep_below(GTK_WINDOW(window), TRUE);
    if (s->flags & OKDE_SURFACE_FLAG_SKIP_TASKBAR) gtk_window_set_skip_taskbar_hint(GTK_WINDOW(window), TRUE);

    WebKitUserContentManager *ucm = webkit_user_content_manager_new();
    webkit_user_content_manager_register_script_message_handler(ucm, "okdeBridge");
    g_signal_connect(ucm, "script-message-received::okdeBridge",
                     G_CALLBACK(on_script_message), s);
    WebKitUserScript *script = webkit_user_script_new(
        kWkBridgeJs,
        WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
        WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START,
        NULL, NULL);
    webkit_user_content_manager_add_script(ucm, script);
    webkit_user_script_unref(script);

    GtkWidget *webview = webkit_web_view_new_with_user_content_manager(ucm);
    g_object_unref(ucm);
    WebKitSettings *wsettings = webkit_settings_new_with_settings(
        "enable-developer-extras", TRUE,
        "allow-file-access-from-file-urls", TRUE,
        NULL);
    if (strcmp(s->kind, "ok-de-browser") == 0)
        webkit_settings_set_allow_universal_access_from_file_urls(wsettings, TRUE);
    webkit_web_view_set_settings(WEBKIT_WEB_VIEW(webview), wsettings);
    g_object_unref(wsettings);
    g_signal_connect(webview, "decide-policy", G_CALLBACK(decide_policy_cb), s);
    g_signal_connect(webview, "context-menu", G_CALLBACK(on_context_menu), s);
    gtk_container_add(GTK_CONTAINER(window), webview);
    g_signal_connect(window, "delete-event", G_CALLBACK(on_delete_event), s);

    s->window = window;
    s->webview = webview;
    gtk_window_move(GTK_WINDOW(window), s->x, s->y);
    gtk_window_resize(GTK_WINDOW(window),
                      s->width < 1 ? 1 : s->width, s->height < 1 ? 1 : s->height);
    gtk_widget_show_all(window);
    if (s->uri) webkit_web_view_load_uri(WEBKIT_WEB_VIEW(s->webview), s->uri);
}

struct IdArg { uint32_t id; uint32_t id2; };

static void do_destroy(void *arg)
{
    struct IdArg *a = arg;
    struct WkSurface *s = find_surface(a->id);
    if (!s) return;
    if (s->window) {
        gtk_widget_destroy(s->window);
        s->window = NULL;
    }
    s->webview = NULL;
    s->visible = FALSE;
    g_free(s->uri);
    s->uri = NULL;
    s->rpc = NULL;
    s->userdata = NULL;
    s->id = 0;
}

static void do_show(void *arg)
{
    uint32_t id = *(uint32_t *)arg;
    struct WkSurface *s = find_surface(id);
    if (s && s->window) { gtk_widget_show_all(s->window); s->visible = TRUE; }
}

static void do_hide(void *arg)
{
    uint32_t id = *(uint32_t *)arg;
    struct WkSurface *s = find_surface(id);
    if (s && s->window) { gtk_widget_hide(s->window); s->visible = FALSE; }
}

struct GeoArg { uint32_t id; int x, y, w, h; };

static void do_geometry(void *arg)
{
    struct GeoArg *c = arg;
    struct WkSurface *s = find_surface(c->id);
    if (!s || !s->window) return;
    gtk_window_move(GTK_WINDOW(s->window), c->x, c->y);
    gtk_window_resize(GTK_WINDOW(s->window), c->w < 1 ? 1 : c->w, c->h < 1 ? 1 : c->h);
}

struct LayerArg { uint32_t id; int layer; gboolean skip; };

static void do_layer(void *arg)
{
    struct LayerArg *c = arg;
    struct WkSurface *s = find_surface(c->id);
    if (!s || !s->window) return;
    gtk_window_set_keep_above(GTK_WINDOW(s->window), c->layer >= 3);
    gtk_window_set_keep_below(GTK_WINDOW(s->window), c->layer <= 0);
}

static void do_skip_taskbar(void *arg)
{
    struct LayerArg *c = arg;
    struct WkSurface *s = find_surface(c->id);
    if (s && s->window)
        gtk_window_set_skip_taskbar_hint(GTK_WINDOW(s->window), c->skip);
}

struct EvalArg { uint32_t id; char *script; };

static void do_eval(void *arg)
{
    struct EvalArg *c = arg;
    struct WkSurface *s = find_surface(c->id);
    if (s && s->webview)
        webkit_web_view_run_javascript(WEBKIT_WEB_VIEW(s->webview), c->script, NULL, NULL, NULL);
    g_free(c->script);
}

struct BindArg { uint32_t id; okde_engine_rpc_fn rpc; void *ud; int rc; };

static void do_bind(void *arg)
{
    struct BindArg *c = arg;
    struct WkSurface *s = find_surface(c->id);
    if (s) { s->rpc = c->rpc; s->userdata = c->ud; c->rc = 0; }
}

static void do_devtools(void *arg)
{
    uint32_t id = *(uint32_t *)arg;
    struct WkSurface *s = find_surface(id);
    if (!s || !s->webview) return;
    WebKitWebInspector *ins = webkit_web_view_get_inspector(WEBKIT_WEB_VIEW(s->webview));
    if (ins) webkit_web_inspector_show(ins);
}

static void do_quit(void *arg)
{
    (void)arg;
    if (gtk_main_level() > 0) gtk_main_quit();
}

static int engine_init(const char *ui_dir, const char *config_file)
{
    (void)config_file;
    if (g_initialized) return 0;
    int argc = 1;
    char arg0[] = "ok-de-shell";
    char *argv[] = {arg0, NULL};
    char **argvp = argv;
    gtk_init(&argc, &argvp);
    g_ui_dir = g_canonicalize_filename(ui_dir ? ui_dir : "", NULL);
    g_main_thread = pthread_self();
    g_initialized = TRUE;
    return 0;
}

uint32_t engine_create_surface(const char *kind, const char *url,
                               int x, int y, int width, int height, uint32_t flags)
{
    if (!g_initialized) return 0;
    struct WkSurface *s = NULL;
    for (int i = 0; i < g_surface_count; i++) {
        if (g_surfaces[i].id == 0) { s = &g_surfaces[i]; break; }
    }
    if (!s) {
        if (g_surface_count >= MAX_SURFACES) return 0;
        s = &g_surfaces[g_surface_count++];
    }
    uint32_t id = ++g_next_id;
    memset(s, 0, sizeof(*s));
    s->id = id;
    s->flags = flags;
    s->x = x; s->y = y; s->width = width; s->height = height;
    s->visible = TRUE;
    g_strlcpy(s->kind, kind ? kind : "unknown", sizeof(s->kind));
    s->uri = resolve_ui_uri(url);
    call_on_gtk_main(do_create, s);
    return id;
}

void engine_destroy_surface(uint32_t id)
{
    struct IdArg arg = {id, 0};
    call_on_gtk_main(do_destroy, &arg);
}

void engine_show_surface(uint32_t id)
{
    call_on_gtk_main(do_show, &id);
}

void engine_hide_surface(uint32_t id)
{
    call_on_gtk_main(do_hide, &id);
}

void engine_set_geometry(uint32_t id, int x, int y, int width, int height)
{
    struct GeoArg arg = {id, x, y, width, height};
    call_on_gtk_main(do_geometry, &arg);
}

void engine_set_window_type(uint32_t id, const char *type)
{
    (void)id; (void)type;
}

void engine_set_layer(uint32_t id, int layer)
{
    struct LayerArg arg = {id, layer, FALSE};
    call_on_gtk_main(do_layer, &arg);
}

void engine_set_skip_taskbar(uint32_t id, int skip)
{
    struct LayerArg arg = {id, 0, skip != 0};
    call_on_gtk_main(do_skip_taskbar, &arg);
}

void engine_eval_js(uint32_t id, const char *script)
{
    if (!script) return;
    struct EvalArg arg = {id, g_strdup(script)};
    call_on_gtk_main(do_eval, &arg);
}

int engine_bind_bridge(uint32_t id, okde_engine_rpc_fn rpc, void *userdata)
{
    struct BindArg arg = {id, rpc, userdata, -1};
    call_on_gtk_main(do_bind, &arg);
    return arg.rc;
}

void engine_open_devtools(uint32_t id)
{
    call_on_gtk_main(do_devtools, &id);
}

static int engine_run(void)
{
    if (!g_initialized) return 1;
    gtk_main();
    return 0;
}

static void engine_quit(void)
{
    call_on_gtk_main(do_quit, NULL);
}

static void engine_shutdown(void)
{
    if (!g_initialized) return;
    for (int i = 0; i < g_surface_count; i++) {
        if (g_surfaces[i].id == 0) continue;
        if (g_surfaces[i].window) gtk_widget_destroy(g_surfaces[i].window);
        g_free(g_surfaces[i].uri);
        memset(&g_surfaces[i], 0, sizeof(g_surfaces[i]));
    }
    g_surface_count = 0;
    g_initialized = FALSE;
    g_free(g_ui_dir);
    g_ui_dir = NULL;
}

const struct okde_engine_ops g_wk_ops = {
    OKDE_ENGINE_ABI_VERSION,
    "webkitgtk",
    "webkit2gtk-4.x",
    engine_init,
    engine_shutdown,
    engine_run,
    engine_quit,
    engine_create_surface,
    engine_destroy_surface,
    engine_show_surface,
    engine_hide_surface,
    engine_set_geometry,
    engine_set_window_type,
    engine_set_layer,
    engine_set_skip_taskbar,
    engine_eval_js,
    engine_bind_bridge,
    engine_open_devtools
};

OKDE_ENGINE_EXPORT const struct okde_engine_ops *okde_engine_get_ops(void)
{
    return &g_wk_ops;
}