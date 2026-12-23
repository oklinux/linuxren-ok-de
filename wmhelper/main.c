/*
 * ok-de-wmhelper: small EWMH/X11 RPC daemon for the common C shell.
 * No GTK, no HTTP. One length-prefixed JSON request per Unix socket frame.
 */
#define _GNU_SOURCE
#include "../common/okde_glib.h"
#include "../common/okde_json.h"
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xrandr.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "../common/okde_rpc.h"

static volatile sig_atomic_t g_running = 1;

static void on_signal(int sig)
{
    (void)sig;
    g_running = 0;
}

struct atoms {
    Atom net_supported;
    Atom net_client_list;
    Atom net_client_list_stacking;
    Atom net_active_window;
    Atom net_close_window;
    Atom net_wm_name;
    Atom net_wm_pid;
    Atom net_wm_state;
    Atom net_wm_state_hidden;
    Atom net_wm_state_maximized_vert;
    Atom net_wm_state_maximized_horz;
    Atom net_wm_state_above;
    Atom net_wm_state_below;
    Atom net_wm_state_skip_taskbar;
    Atom net_wm_state_fullscreen;
    Atom net_wm_desktop;
    Atom net_wm_window_type;
    Atom net_wm_window_type_desktop;
    Atom net_wm_window_type_dock;
    Atom net_wm_window_type_toolbar;
    Atom net_wm_window_type_menu;
    Atom net_wm_window_type_utility;
    Atom net_wm_window_type_splash;
    Atom net_wm_window_type_dialog;
    Atom net_wm_window_type_normal;
    Atom net_number_of_desktops;
    Atom net_current_desktop;
    Atom net_desktop_names;
    Atom utf8_string;
};

static struct atoms A;
static Display *g_dpy = NULL;

static void init_atoms(Display *dpy)
{
    A.net_supported = XInternAtom(dpy, "_NET_SUPPORTED", False);
    A.net_client_list = XInternAtom(dpy, "_NET_CLIENT_LIST", False);
    A.net_client_list_stacking = XInternAtom(dpy, "_NET_CLIENT_LIST_STACKING", False);
    A.net_active_window = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
    A.net_close_window = XInternAtom(dpy, "_NET_CLOSE_WINDOW", False);
    A.net_wm_name = XInternAtom(dpy, "_NET_WM_NAME", False);
    A.net_wm_pid = XInternAtom(dpy, "_NET_WM_PID", False);
    A.net_wm_state = XInternAtom(dpy, "_NET_WM_STATE", False);
    A.net_wm_state_hidden = XInternAtom(dpy, "_NET_WM_STATE_HIDDEN", False);
    A.net_wm_state_maximized_vert = XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_VERT", False);
    A.net_wm_state_maximized_horz = XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
    A.net_wm_state_above = XInternAtom(dpy, "_NET_WM_STATE_ABOVE", False);
    A.net_wm_state_below = XInternAtom(dpy, "_NET_WM_STATE_BELOW", False);
    A.net_wm_state_skip_taskbar = XInternAtom(dpy, "_NET_WM_STATE_SKIP_TASKBAR", False);
    A.net_wm_state_fullscreen = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
    A.net_wm_desktop = XInternAtom(dpy, "_NET_WM_DESKTOP", False);
    A.net_wm_window_type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
    A.net_wm_window_type_desktop = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
    A.net_wm_window_type_dock = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DOCK", False);
    A.net_wm_window_type_toolbar = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_TOOLBAR", False);
    A.net_wm_window_type_menu = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_MENU", False);
    A.net_wm_window_type_utility = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_UTILITY", False);
    A.net_wm_window_type_splash = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_SPLASH", False);
    A.net_wm_window_type_dialog = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DIALOG", False);
    A.net_wm_window_type_normal = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_NORMAL", False);
    A.net_number_of_desktops = XInternAtom(dpy, "_NET_NUMBER_OF_DESKTOPS", False);
    A.net_current_desktop = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
    A.net_desktop_names = XInternAtom(dpy, "_NET_DESKTOP_NAMES", False);
    A.utf8_string = XInternAtom(dpy, "UTF8_STRING", False);
}

static unsigned char *get_prop(Display *dpy, Window win, Atom prop, Atom type,
                               unsigned long *nitems)
{
    Atom actual_type = None;
    int actual_format = 0;
    unsigned long bytes_after = 0;
    unsigned char *data = NULL;
    if (nitems) *nitems = 0;
    if (XGetWindowProperty(dpy, win, prop, 0, 1024, False, type,
                           &actual_type, &actual_format, nitems,
                           &bytes_after, &data) != Success) {
        return NULL;
    }
    if (actual_type == None || actual_format == 0) {
        if (data) XFree(data);
        if (nitems) *nitems = 0;
        return NULL;
    }
    return data;
}

static gboolean get_cardinal(Display *dpy, Window win, Atom prop, unsigned long *out)
{
    unsigned long n = 0;
    unsigned char *data = get_prop(dpy, win, prop, XA_CARDINAL, &n);
    if (!data || n < 1 || !data) {
        if (data) XFree(data);
        return FALSE;
    }
    if (out) *out = *(unsigned long *)data;
    XFree(data);
    return TRUE;
}

static char *get_utf8_prop(Display *dpy, Window win, Atom prop, Atom req_type)
{
    unsigned long n = 0;
    unsigned char *data = get_prop(dpy, win, prop, req_type, &n);
    if (!data) return NULL;
    char *s = g_strndup((const char *)data, n);
    XFree(data);
    return s;
}

static char *window_title(Display *dpy, Window win)
{
    char *s = get_utf8_prop(dpy, win, A.net_wm_name, A.utf8_string);
    if (s && *s) return s;
    g_free(s);
    s = get_utf8_prop(dpy, win, XA_WM_NAME, XA_STRING);
    if (s) return s;
    return g_strdup("");
}

static char *window_class(Display *dpy, Window win)
{
    XClassHint hint;
    memset(&hint, 0, sizeof(hint));
    if (XGetClassHint(dpy, win, &hint) == 0) return g_strdup("");
    char *out;
    if (hint.res_name && hint.res_class)
        out = g_strdup_printf("%s.%s", hint.res_name, hint.res_class);
    else if (hint.res_name)
        out = g_strdup(hint.res_name);
    else if (hint.res_class)
        out = g_strdup(hint.res_class);
    else
        out = g_strdup("");
    if (hint.res_name) XFree(hint.res_name);
    if (hint.res_class) XFree(hint.res_class);
    return out;
}

static const char *type_name(Atom atom)
{
    if (atom == A.net_wm_window_type_desktop) return "desktop";
    if (atom == A.net_wm_window_type_dock) return "dock";
    if (atom == A.net_wm_window_type_toolbar) return "toolbar";
    if (atom == A.net_wm_window_type_menu) return "menu";
    if (atom == A.net_wm_window_type_utility) return "utility";
    if (atom == A.net_wm_window_type_splash) return "splash";
    if (atom == A.net_wm_window_type_dialog) return "dialog";
    if (atom == A.net_wm_window_type_normal) return "normal";
    return NULL;
}

static char *window_type(Display *dpy, Window win)
{
    unsigned long n = 0;
    unsigned char *data = get_prop(dpy, win, A.net_wm_window_type, XA_ATOM, &n);
    if (!data || n < 1) {
        if (data) XFree(data);
        return g_strdup("normal");
    }
    char *out = NULL;
    Atom *atoms = (Atom *)data;
    for (unsigned long i = 0; i < n; i++) {
        const char *tn = type_name(atoms[i]);
        if (tn) { out = g_strdup(tn); break; }
    }
    XFree(data);
    return out ? out : g_strdup("normal");
}

static json_object *window_states(Display *dpy, Window win,
                                  gboolean *minimized, gboolean *maximized,
                                  gboolean *skip_taskbar, gboolean *above,
                                  gboolean *fullscreen)
{
    *minimized = *maximized = *skip_taskbar = *above = *fullscreen = FALSE;
    json_object *arr = json_object_new_array();
    unsigned long n = 0;
    unsigned char *data = get_prop(dpy, win, A.net_wm_state, XA_ATOM, &n);
    if (!data) return arr;
    Atom *atoms = (Atom *)data;
    gboolean maxv = FALSE, maxh = FALSE;
    for (unsigned long i = 0; i < n; i++) {
        char *name = XGetAtomName(dpy, atoms[i]);
        if (name) {
            json_object_array_add(arr, json_object_new_string(name));
            XFree(name);
        }
        if (atoms[i] == A.net_wm_state_hidden) *minimized = TRUE;
        if (atoms[i] == A.net_wm_state_maximized_vert) maxv = TRUE;
        if (atoms[i] == A.net_wm_state_maximized_horz) maxh = TRUE;
        if (atoms[i] == A.net_wm_state_skip_taskbar) *skip_taskbar = TRUE;
        if (atoms[i] == A.net_wm_state_above) *above = TRUE;
        if (atoms[i] == A.net_wm_state_fullscreen) *fullscreen = TRUE;
    }
    XFree(data);
    *maximized = maxv && maxh;
    return arr;
}

static void send_wm_message(Display *dpy, Window win, Atom type, long l0, long l1, long l2)
{
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = win;
    ev.xclient.message_type = type;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = l0;
    ev.xclient.data.l[1] = l1;
    ev.xclient.data.l[2] = l2;
    ev.xclient.data.l[3] = 2;
    ev.xclient.data.l[4] = 0;
    XSendEvent(dpy, DefaultRootWindow(dpy), False,
               SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XFlush(dpy);
}

static Window parse_window(json_object *params, gboolean *ok)
{
    *ok = FALSE;
    json_object *v = NULL;
    if (!params || !json_object_object_get_ex(params, "id", &v) || !v) return None;
    const char *s = json_object_get_string(v);
    if (!s || !*s) return None;
    char *end = NULL;
    unsigned long xid = strtoul(s, &end, 0);
    if (!end || *end != '\0' || xid == 0) return None;
    *ok = TRUE;
    return (Window)xid;
}

static json_object *window_info(Display *dpy, Window win, Window root, Window active)
{
    (void)root;
    XWindowAttributes wa;
    if (XGetWindowAttributes(dpy, win, &wa) == 0) return NULL;

    json_object *o = json_object_new_object();
    char xid[32];
    snprintf(xid, sizeof(xid), "0x%lx", (unsigned long)win);
    json_object_object_add(o, "id", json_object_new_string(xid));

    char *title = window_title(dpy, win);
    char *cls = window_class(dpy, win);
    char *type = window_type(dpy, win);
    json_object_object_add(o, "title", json_object_new_string(title ? title : ""));
    json_object_object_add(o, "appId", json_object_new_string(cls ? cls : ""));
    json_object_object_add(o, "className", json_object_new_string(cls ? cls : ""));
    json_object_object_add(o, "type", json_object_new_string(type ? type : "normal"));
    g_free(title);
    g_free(cls);
    g_free(type);

    int absx = wa.x, absy = wa.y;
    {
        Window child = None;
        XTranslateCoordinates(dpy, win, root, 0, 0, &absx, &absy, &child);
    }
    json_object *geometry = json_object_new_object();
    json_object_object_add(geometry, "x", json_object_new_int(absx));
    json_object_object_add(geometry, "y", json_object_new_int(absy));
    json_object_object_add(geometry, "width", json_object_new_int(wa.width));
    json_object_object_add(geometry, "height", json_object_new_int(wa.height));
    json_object_object_add(o, "geometry", geometry);

    unsigned long desktop = 0;
    gboolean has_desktop = get_cardinal(dpy, win, A.net_wm_desktop, &desktop);
    if (has_desktop && desktop == 0xffffffffUL) desktop = 0;
    json_object_object_add(o, "workspace", json_object_new_int((int)desktop));

    unsigned long pid = 0;
    gboolean has_pid = get_cardinal(dpy, win, A.net_wm_pid, &pid);
    json_object_object_add(o, "pid", json_object_new_int64(has_pid ? (int64_t)pid : 0));

    gboolean minimized, maximized, skip, above, fullscreen;
    json_object *states = window_states(dpy, win, &minimized, &maximized,
                                        &skip, &above, &fullscreen);
    json_object_object_add(o, "state", states);
    json_object_object_add(o, "minimized", json_object_new_boolean(minimized));
    json_object_object_add(o, "maximized", json_object_new_boolean(maximized));
    json_object_object_add(o, "skipTaskbar", json_object_new_boolean(skip));
    json_object_object_add(o, "fullscreen", json_object_new_boolean(fullscreen));
    json_object_object_add(o, "focused", json_object_new_boolean(win == active));
    json_object_object_add(o, "onWorkspace", json_object_new_boolean(desktop == 0 || TRUE));

    int layer = 2;
    if (above) layer = 3;
    else if (fullscreen) layer = 4;
    else if (wa.override_redirect) layer = 1;
    json_object_object_add(o, "layer", json_object_new_int(layer));
    return o;
}

static json_object *do_windows_list(Display *dpy, json_object *params, char **err_code, char **err_msg)
{
    (void)params;
    Window root = DefaultRootWindow(dpy);
    Window active = None;
    unsigned long n = 0;
    unsigned char *data = get_prop(dpy, root, A.net_active_window, XA_WINDOW, &n);
    if (data && n >= 1) active = *(Window *)data;
    if (data) XFree(data);

    json_object *arr = json_object_new_array();
    unsigned long count = 0;
    unsigned char *list = get_prop(dpy, root, A.net_client_list_stacking, XA_WINDOW, &count);
    if (!list) list = get_prop(dpy, root, A.net_client_list, XA_WINDOW, &count);
    if (!list) {
        /* Fallback: direct children of root that manage their own geometry. */
        Window r, parent, *children = NULL;
        unsigned int nchildren = 0;
        if (XQueryTree(dpy, root, &r, &parent, &children, &nchildren) != 0) {
            for (unsigned int i = 0; i < nchildren; i++) {
                XWindowAttributes wa;
                if (XGetWindowAttributes(dpy, children[i], &wa) && wa.map_state == IsViewable) {
                    json_object *info = window_info(dpy, children[i], root, active);
                    if (info) json_object_array_add(arr, info);
                }
            }
            if (children) XFree(children);
        }
        return arr;
    }
    Window *wins = (Window *)list;
    for (unsigned long i = 0; i < count; i++) {
        json_object *info = window_info(dpy, wins[i], root, active);
        if (info) json_object_array_add(arr, info);
    }
    XFree(list);
    (void)err_code;
    (void)err_msg;
    return arr;
}

static json_object *do_workspaces_list(Display *dpy, json_object *params, char **err_code, char **err_msg)
{
    (void)params; (void)err_code; (void)err_msg;
    Window root = DefaultRootWindow(dpy);
    unsigned long n = 1, current = 0;
    get_cardinal(dpy, root, A.net_number_of_desktops, &n);
    if (n < 1 || n > 64) n = 1;
    get_cardinal(dpy, root, A.net_current_desktop, &current);
    if (current >= n) current = 0;

    char **names = g_new0(char *, n + 1);
    unsigned long names_len = 0;
    unsigned char *raw = get_prop(dpy, root, A.net_desktop_names, A.utf8_string, &names_len);
    if (raw) {
        const char *p = (const char *)raw;
        const char *end = p + names_len;
        unsigned long idx = 0;
        while (p < end && idx < n) {
            names[idx++] = g_strndup(p, (gsize)(strnlen(p, (size_t)(end - p))));
            p += strnlen(p, (size_t)(end - p)) + 1;
        }
        XFree(raw);
    }
    for (unsigned long i = 0; i < n; i++) {
        if (!names[i] || !*names[i]) {
            g_free(names[i]);
            names[i] = g_strdup_printf("Workspace %lu", i + 1);
        }
    }

    json_object *arr = json_object_new_array();
    for (unsigned long i = 0; i < n; i++) {
        json_object *o = json_object_new_object();
        json_object_object_add(o, "id", json_object_new_int((int)i));
        json_object_object_add(o, "name", json_object_new_string(names[i] ? names[i] : ""));
        json_object_object_add(o, "active", json_object_new_boolean(i == current));
        json_object_array_add(arr, o);
        g_free(names[i]);
    }
    g_free(names);
    return arr;
}

static json_object *do_monitors_list(Display *dpy, json_object *params, char **err_code, char **err_msg)
{
    (void)params; (void)err_code; (void)err_msg;
    Window root = DefaultRootWindow(dpy);
    json_object *arr = json_object_new_array();
    int nmon = 0;
    XRRMonitorInfo *mons = XRRGetMonitors(dpy, root, True, &nmon);
    if (mons && nmon > 0) {
        for (int i = 0; i < nmon; i++) {
            json_object *o = json_object_new_object();
            char idbuf[32];
            snprintf(idbuf, sizeof(idbuf), "mon-%d", i);
            json_object_object_add(o, "id", json_object_new_string(idbuf));
            char *name = mons[i].name ? XGetAtomName(dpy, mons[i].name) : NULL;
            json_object_object_add(o, "name", json_object_new_string(name ? name : ""));
            if (name) XFree(name);
            json_object_object_add(o, "x", json_object_new_int(mons[i].x));
            json_object_object_add(o, "y", json_object_new_int(mons[i].y));
            json_object_object_add(o, "width", json_object_new_int(mons[i].width));
            json_object_object_add(o, "height", json_object_new_int(mons[i].height));
            json_object_object_add(o, "primary", json_object_new_boolean(mons[i].primary));
            json_object_object_add(o, "scale", json_object_new_double(1.0));
            json_object_array_add(arr, o);
        }
        XRRFreeMonitors(mons);
        return arr;
    }
    if (mons) XRRFreeMonitors(mons);
    XWindowAttributes wa;
    if (XGetWindowAttributes(dpy, root, &wa)) {
        json_object *o = json_object_new_object();
        json_object_object_add(o, "id", json_object_new_string("mon-0"));
        json_object_object_add(o, "name", json_object_new_string("default"));
        json_object_object_add(o, "x", json_object_new_int(0));
        json_object_object_add(o, "y", json_object_new_int(0));
        json_object_object_add(o, "width", json_object_new_int(wa.width));
        json_object_object_add(o, "height", json_object_new_int(wa.height));
        json_object_object_add(o, "primary", json_object_new_boolean(TRUE));
        json_object_object_add(o, "scale", json_object_new_double(1.0));
        json_object_array_add(arr, o);
    }
    return arr;
}

static json_object *do_window_action(Display *dpy, const char *method, json_object *params,
                                     char **err_code, char **err_msg)
{
    gboolean id_ok = FALSE;
    Window win = parse_window(params, &id_ok);
    if (!id_ok) {
        *err_code = g_strdup("INVALID_PARAMS");
        *err_msg = g_strdup("window id is required");
        return NULL;
    }
    XWindowAttributes wa;
    if (XGetWindowAttributes(dpy, win, &wa) == 0) {
        *err_code = g_strdup("NOT_FOUND");
        *err_msg = g_strdup("window does not exist");
        return NULL;
    }

    if (strcmp(method, "windows.activate") == 0) {
        send_wm_message(dpy, win, A.net_active_window, 2, CurrentTime, 0);
    } else if (strcmp(method, "windows.close") == 0) {
        send_wm_message(dpy, win, A.net_close_window, CurrentTime, 2, 0);
    } else if (strcmp(method, "windows.minimize") == 0) {
        XIconifyWindow(dpy, win, DefaultScreen(dpy));
        XFlush(dpy);
    } else if (strcmp(method, "windows.maximize") == 0) {
        send_wm_message(dpy, win, A.net_wm_state, 1,
                        (long)A.net_wm_state_maximized_vert,
                        (long)A.net_wm_state_maximized_horz);
    } else if (strcmp(method, "windows.restore") == 0) {
        send_wm_message(dpy, win, A.net_wm_state, 0,
                        (long)A.net_wm_state_maximized_vert,
                        (long)A.net_wm_state_maximized_horz);
        XMapWindow(dpy, win);
        XFlush(dpy);
    } else if (strcmp(method, "windows.move") == 0 || strcmp(method, "windows.resize") == 0) {
        int bx = wa.x, by = wa.y;
        {
            Window child = None;
            XTranslateCoordinates(dpy, win, DefaultRootWindow(dpy), 0, 0, &bx, &by, &child);
        }
        int x = bx, y = by, w = wa.width, h = wa.height;
        json_object *v = NULL;
        if (json_object_object_get_ex(params, "x", &v) && v) x = json_object_get_int(v);
        if (json_object_object_get_ex(params, "y", &v) && v) y = json_object_get_int(v);
        if (json_object_object_get_ex(params, "width", &v) && v) w = json_object_get_int(v);
        if (json_object_object_get_ex(params, "height", &v) && v) h = json_object_get_int(v);
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        XMoveResizeWindow(dpy, win, x, y, (unsigned int)w, (unsigned int)h);
        XFlush(dpy);
    } else if (strcmp(method, "windows.activate_workspace") == 0) {
        /* placeholder never dispatched here */
    } else {
        *err_code = g_strdup("UNKNOWN_METHOD");
        *err_msg = g_strdup("unknown window action");
        return NULL;
    }
    return json_object_new_object();
}

static json_object *dispatch(Display *dpy, const char *method, json_object *params,
                             char **err_code, char **err_msg)
{
    if (!dpy) {
        *err_code = g_strdup("DISPLAY_UNAVAILABLE");
        *err_msg = g_strdup("cannot connect to X display");
        return NULL;
    }
    if (strcmp(method, "windows.list") == 0) return do_windows_list(dpy, params, err_code, err_msg);
    if (strcmp(method, "workspaces.list") == 0) return do_workspaces_list(dpy, params, err_code, err_msg);
    if (strcmp(method, "monitors.list") == 0) return do_monitors_list(dpy, params, err_code, err_msg);
    if (strcmp(method, "workspaces.activate") == 0) {
        unsigned long id = 0;
        json_object *v = NULL;
        if (!params || !json_object_object_get_ex(params, "id", &v) || !v) {
            *err_code = g_strdup("INVALID_PARAMS");
            *err_msg = g_strdup("workspace id is required");
            return NULL;
        }
        id = (unsigned long)json_object_get_int(v);
        send_wm_message(dpy, DefaultRootWindow(dpy), A.net_current_desktop, (long)id, CurrentTime, 0);
        return json_object_new_object();
    }
    if (strcmp(method, "windows.activate") == 0 ||
        strcmp(method, "windows.close") == 0 ||
        strcmp(method, "windows.minimize") == 0 ||
        strcmp(method, "windows.maximize") == 0 ||
        strcmp(method, "windows.restore") == 0 ||
        strcmp(method, "windows.move") == 0 ||
        strcmp(method, "windows.resize") == 0) {
        return do_window_action(dpy, method, params, err_code, err_msg);
    }
    *err_code = g_strdup("UNKNOWN_METHOD");
    *err_msg = g_strdup_printf("unknown wmhelper method: %s", method);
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
    if (json_object_object_get_ex(req, "method", &mobj) && mobj)
        method = json_object_get_string(mobj);
    if (json_object_object_get_ex(req, "params", &pobj) && pobj &&
        !json_object_is_type(pobj, json_type_object)) pobj = NULL;
    if (!method) {
        json_object *err = json_object_new_object();
        json_object_object_add(err, "code", json_object_new_string("INVALID_REQUEST"));
        json_object_object_add(err, "message", json_object_new_string("method is required"));
        json_object_object_add(resp, "error", err);
    } else {
        char *code = NULL, *msg = NULL;
        json_object *result = dispatch(g_dpy, method, pobj, &code, &msg);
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
    }

    char *out = strdup(json_object_to_json_string_ext(resp, JSON_C_TO_STRING_PLAIN));
    json_object_put(req);
    json_object_put(resp);
    return out;
}

static int socket_path_is_safe(const char *path)
{
    struct sockaddr_un addr;
    return path && strlen(path) < sizeof(addr.sun_path);
}

int main(int argc, char **argv)
{
    const char *sock_path = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--socket") == 0 && i + 1 < argc) sock_path = argv[++i];
    }
    char *derived = NULL;
    if (!sock_path) {
        const char *runtime = g_getenv("XDG_RUNTIME_DIR");
        if (!runtime || !*runtime) {
            derived = g_strdup_printf("/tmp/okde-runtime-%lu", (unsigned long)getuid());
            runtime = derived;
        }
        derived = g_strdup_printf("%s/ok-de/wmhelper.sock", runtime);
        sock_path = derived;
    }
    if (!socket_path_is_safe(sock_path)) {
        fprintf(stderr, "ok-de-wmhelper: socket path too long: %s\n", sock_path ? sock_path : "(null)");
        g_free(derived);
        return 2;
    }

    char *dir = g_path_get_dirname(sock_path);
    if (g_mkdir_with_parents(dir, 0700) != 0) {
        fprintf(stderr, "ok-de-wmhelper: mkdir %s: %s\n", dir, strerror(errno));
        g_free(dir);
        g_free(derived);
        return 1;
    }
    chmod(dir, 0700);
    g_free(dir);
    unlink(sock_path);

    int srv = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (srv < 0) {
        perror("socket");
        g_free(derived);
        return 1;
    }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, sock_path, sizeof(addr.sun_path) - 1);
    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        perror("bind");
        close(srv);
        g_free(derived);
        return 1;
    }
    chmod(sock_path, 0600);
    if (listen(srv, 16) != 0) {
        perror("listen");
        close(srv);
        g_free(derived);
        return 1;
    }

    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    g_dpy = XOpenDisplay(NULL);
    if (!g_dpy) fprintf(stderr, "ok-de-wmhelper: WARNING: cannot open DISPLAY; methods will fail\n");
    else init_atoms(g_dpy);

    while (g_running) {
        int cfd = accept4(srv, NULL, NULL, SOCK_CLOEXEC);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            break;
        }
        struct ucred cred;
        socklen_t clen = sizeof(cred);
        if (getsockopt(cfd, SOL_SOCKET, SO_PEERCRED, &cred, &clen) == 0 &&
            cred.uid != getuid()) {
            close(cfd);
            continue;
        }
        char *frame = NULL;
        size_t flen = 0;
        while (okde_read_frame(cfd, &frame, &flen) == 0) {
            if (g_dpy) XSync(g_dpy, False);
            char *out = handle_frame(frame);
            free(frame);
            frame = NULL;
            size_t olen = strlen(out);
            okde_write_frame(cfd, out, olen);
            free(out);
        }
        close(cfd);
    }

    if (g_dpy) XCloseDisplay(g_dpy);
    close(srv);
    unlink(sock_path);
    g_free(derived);
    return 0;
}