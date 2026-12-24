/*
 * ok-de-wm: X11-only window manager for ok-de.
 * Depends only on Xlib (plus libc). No GTK, GLib, WNck or Xfce libs.
 *
 * Preserves the desktop window-management functionality required by
 * ok-de: move/resize, edge tiling, maximize/fullscreen, shade, minimize,
 * workspaces, Alt+Tab cycling, keyboard shortcuts, focus and dock struts.
 */
#define _GNU_SOURCE
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define TITLE_H 22
#define N_WORKSPACES 4
#define EDGE_MARGIN 6

typedef struct Client Client;
struct Client {
    Window win;
    Window frame;          /* 0 when frameless */
    int x, y, w, h;        /* outer frame geometry, or client geometry if frameless */
    int rx, ry, rw, rh;    /* restore geometry for maximize */
    bool has_restore;
    long desktop;
    bool decorated;
    bool sticky;
    bool mapped;
    bool minimized;
    bool max_h, max_v, fullscreen;
    bool above, below, skip_taskbar;
    bool dock, desktop_type;
    bool shaded;
    int tile;              /* 0 none, 1 left, 2 right, 3 top */
    int strut_l, strut_r, strut_t, strut_b;
    int ignore_unmap;
    char *title;
    Client *next;
};

static Display *dpy;
static int scr;
static Window root;
static Window check_win;
static Client *clients;
static Client *active;
static long cur_desktop = 0;
static int screen_w, screen_h;
static int work_x, work_y, work_w, work_h;
static GC gc;
static XFontStruct *font;
static bool running = true;
static volatile sig_atomic_t sig_flag = 0;
static int sig_pipe[2] = {-1, -1};

/* drag / keyboard interaction state */
static Client *drag_c;
static int drag_mode; /* 1 move, 2 resize */
static unsigned int drag_edge; /* bit 1 left, 2 right, 4 bottom */
static bool drag_started;
static int drag_click_x, drag_click_y;
static int drag_sx, drag_sy, drag_ox, drag_oy, drag_ow, drag_oh;
static int kb_mode; /* 1 keyboard move, 2 keyboard resize */
static int kb_start_x, kb_start_y, kb_start_w, kb_start_h;
static Time last_click_time;
static Client *last_click_client;

/* alt-tab overlay */
static Window cycle_win;
static int64_t cycle_until_ms;
static bool cycle_visible;
static Client *cycle_sel;

static struct {
    Atom net_supported, net_supporting_wm_check, net_wm_name, utf8_string;
    Atom net_client_list, net_client_list_stacking, net_active_window;
    Atom net_close_window, net_wm_state, net_wm_state_hidden;
    Atom net_wm_state_modal, net_wm_state_maximized_vert, net_wm_state_maximized_horz;
    Atom net_wm_state_fullscreen, net_wm_state_above, net_wm_state_below;
    Atom net_wm_state_skip_taskbar, net_wm_state_skip_pager;
    Atom net_wm_desktop, net_wm_window_type, net_wm_window_type_desktop;
    Atom net_wm_window_type_dock, net_wm_window_type_toolbar, net_wm_window_type_menu;
    Atom net_wm_window_type_utility, net_wm_window_type_splash, net_wm_window_type_dialog;
    Atom net_wm_window_type_normal, net_number_of_desktops, net_current_desktop;
    Atom net_desktop_names, net_workarea, net_frame_extents, net_move_resize;
    Atom net_wm_strut, net_wm_strut_partial;
    Atom wm_protocols, wm_delete_window, wm_state, wm_change_state, wm_s0;
    Atom motif_hints, okde_wm_name;
} A;

static void apply_geometry(Client *c);
static void maximize_apply(Client *c);
static void draw_frame(Client *c);
static void focus_client(Client *c, bool do_raise);
static void update_workarea(void);
static void restack_docks(void);

static int frame_height(const Client *c)
{
    if (!c) return TITLE_H;
    return c->shaded ? TITLE_H : c->h + TITLE_H;
}

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int ignore_xerror(Display *d, XErrorEvent *e) { (void)d; (void)e; return 0; }

static void sig_handler(int sig)
{
    (void)sig;
    sig_flag = 1;
    if (sig_pipe[1] >= 0) {
        char b = 1;
        ssize_t r = write(sig_pipe[1], &b, 1);
        (void)r;
    }
}

static Atom atom(const char *name) { return XInternAtom(dpy, name, False); }

static void init_atoms(void)
{
    A.net_supported = atom("_NET_SUPPORTED");
    A.net_supporting_wm_check = atom("_NET_SUPPORTING_WM_CHECK");
    A.net_wm_name = atom("_NET_WM_NAME");
    A.utf8_string = atom("UTF8_STRING");
    A.net_client_list = atom("_NET_CLIENT_LIST");
    A.net_client_list_stacking = atom("_NET_CLIENT_LIST_STACKING");
    A.net_active_window = atom("_NET_ACTIVE_WINDOW");
    A.net_close_window = atom("_NET_CLOSE_WINDOW");
    A.net_wm_state = atom("_NET_WM_STATE");
    A.net_wm_state_hidden = atom("_NET_WM_STATE_HIDDEN");
    A.net_wm_state_modal = atom("_NET_WM_STATE_MODAL");
    A.net_wm_state_maximized_vert = atom("_NET_WM_STATE_MAXIMIZED_VERT");
    A.net_wm_state_maximized_horz = atom("_NET_WM_STATE_MAXIMIZED_HORZ");
    A.net_wm_state_fullscreen = atom("_NET_WM_STATE_FULLSCREEN");
    A.net_wm_state_above = atom("_NET_WM_STATE_ABOVE");
    A.net_wm_state_below = atom("_NET_WM_STATE_BELOW");
    A.net_wm_state_skip_taskbar = atom("_NET_WM_STATE_SKIP_TASKBAR");
    A.net_wm_state_skip_pager = atom("_NET_WM_STATE_SKIP_PAGER");
    A.net_wm_desktop = atom("_NET_WM_DESKTOP");
    A.net_wm_window_type = atom("_NET_WM_WINDOW_TYPE");
    A.net_wm_window_type_desktop = atom("_NET_WM_WINDOW_TYPE_DESKTOP");
    A.net_wm_window_type_dock = atom("_NET_WM_WINDOW_TYPE_DOCK");
    A.net_wm_window_type_toolbar = atom("_NET_WM_WINDOW_TYPE_TOOLBAR");
    A.net_wm_window_type_menu = atom("_NET_WM_WINDOW_TYPE_MENU");
    A.net_wm_window_type_utility = atom("_NET_WM_WINDOW_TYPE_UTILITY");
    A.net_wm_window_type_splash = atom("_NET_WM_WINDOW_TYPE_SPLASH");
    A.net_wm_window_type_dialog = atom("_NET_WM_WINDOW_TYPE_DIALOG");
    A.net_wm_window_type_normal = atom("_NET_WM_WINDOW_TYPE_NORMAL");
    A.net_number_of_desktops = atom("_NET_NUMBER_OF_DESKTOPS");
    A.net_current_desktop = atom("_NET_CURRENT_DESKTOP");
    A.net_desktop_names = atom("_NET_DESKTOP_NAMES");
    A.net_workarea = atom("_NET_WORKAREA");
    A.net_frame_extents = atom("_NET_FRAME_EXTENTS");
    A.net_move_resize = atom("_NET_MOVERESIZE_WINDOW");
    A.net_wm_strut = atom("_NET_WM_STRUT");
    A.net_wm_strut_partial = atom("_NET_WM_STRUT_PARTIAL");
    A.wm_protocols = atom("WM_PROTOCOLS");
    A.wm_delete_window = atom("WM_DELETE_WINDOW");
    A.wm_state = atom("WM_STATE");
    A.wm_change_state = atom("WM_CHANGE_STATE");
    A.wm_s0 = atom("WM_S0");
    A.motif_hints = atom("_MOTIF_WM_HINTS");
    A.okde_wm_name = atom("_NET_WM_NAME");
}

static Client *find_client(Window win, bool include_frame)
{
    for (Client *c = clients; c; c = c->next)
        if (c->win == win || (include_frame && c->frame && c->frame == win))
            return c;
    return NULL;
}

static bool get_cardinals(Window w, Atom prop, unsigned long *out, int count)
{
    Atom actual = None;
    int fmt = 0;
    unsigned long n = 0, after = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(dpy, w, prop, 0, count, False, XA_CARDINAL,
                           &actual, &fmt, &n, &after, &data) != Success || !data)
        return false;
    bool ok = fmt == 32 && n >= (unsigned long)count;
    if (ok) {
        unsigned long *v = (unsigned long *)data;
        for (int i = 0; i < count; i++) out[i] = v[i];
    }
    XFree(data);
    return ok;
}

static void read_struts(Client *c)
{
    c->strut_l = c->strut_r = c->strut_t = c->strut_b = 0;
    if (!c || !c->dock) return;
    unsigned long v[12];
    if (get_cardinals(c->win, A.net_wm_strut_partial, v, 12)) {
        c->strut_l = (int)v[0]; c->strut_r = (int)v[1];
        c->strut_t = (int)v[2]; c->strut_b = (int)v[3];
    } else if (get_cardinals(c->win, A.net_wm_strut, v, 4)) {
        c->strut_l = (int)v[0]; c->strut_r = (int)v[1];
        c->strut_t = (int)v[2]; c->strut_b = (int)v[3];
    }
}

static void update_workarea(void)
{
    int l = 0, r = 0, t = 0, b = 0;
    for (Client *c = clients; c; c = c->next) {
        if (!c->dock || !c->mapped) continue;
        int sl = c->strut_l, sr = c->strut_r, st = c->strut_t, sb = c->strut_b;
        /* Some docks (including ok-de Panel) only set the dock type hint and
         * never publish EWMH struts. In that case reserve a full-width or
         * full-height edge-attached dock from its geometry. */
        if (sl == 0 && sr == 0 && st == 0 && sb == 0) {
            if (c->w >= screen_w - 2) {
                if (c->y <= 0) st = c->y + c->h;
                else if (c->y + c->h >= screen_h - 2) sb = screen_h - c->y;
            }
            if (c->h >= screen_h - 2) {
                if (c->x <= 0) sl = c->x + c->w;
                else if (c->x + c->w >= screen_w - 2) sr = screen_w - c->x;
            }
        }
        if (sl > l) l = sl;
        if (sr > r) r = sr;
        if (st > t) t = st;
        if (sb > b) b = sb;
    }
    if (l > screen_w - 100) l = 0;
    if (r > screen_w - 100) r = 0;
    if (t > screen_h - 100) t = 0;
    if (b > screen_h - 100) b = 0;
    int nw = screen_w - l - r, nh = screen_h - t - b;
    if (nw < 100) { l = 0; r = 0; nw = screen_w; }
    if (nh < 100) { t = 0; b = 0; nh = screen_h; }
    if (work_x == l && work_y == t && work_w == nw && work_h == nh) return;
    work_x = l; work_y = t; work_w = nw; work_h = nh;
    unsigned long wa[4 * N_WORKSPACES];
    for (int i = 0; i < N_WORKSPACES; i++) {
        wa[i * 4 + 0] = (unsigned long)work_x;
        wa[i * 4 + 1] = (unsigned long)work_y;
        wa[i * 4 + 2] = (unsigned long)work_w;
        wa[i * 4 + 3] = (unsigned long)work_h;
    }
    XChangeProperty(dpy, root, A.net_workarea, XA_CARDINAL, 32, PropModeReplace,
                    (unsigned char *)wa, 4 * N_WORKSPACES);
    for (Client *c = clients; c; c = c->next) {
        if (c->dock || c->desktop_type) continue;
        if (c->tile || c->max_h || c->max_v || c->fullscreen) maximize_apply(c);
    }
    XFlush(dpy);
}

static void set_cardinal(Window w, Atom prop, Atom type, unsigned long val)
{
    XChangeProperty(dpy, w, prop, type, 32, PropModeReplace,
                    (unsigned char *)&val, 1);
}

static bool get_cardinal(Window w, Atom prop, unsigned long *out)
{
    Atom actual = None;
    int fmt = 0;
    unsigned long n = 0, after = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(dpy, w, prop, 0, 1, False, AnyPropertyType,
                           &actual, &fmt, &n, &after, &data) != Success || !data)
        return false;
    bool ok = false;
    if (fmt == 32 && n >= 1) { *out = *(unsigned long *)data; ok = true; }
    XFree(data);
    return ok;
}

static void set_wm_state_prop(Client *c)
{
    Atom states[10];
    int n = 0;
    if (c->minimized) states[n++] = A.net_wm_state_hidden;
    if (c->max_v) states[n++] = A.net_wm_state_maximized_vert;
    if (c->max_h) states[n++] = A.net_wm_state_maximized_horz;
    if (c->fullscreen) states[n++] = A.net_wm_state_fullscreen;
    if (c->above) states[n++] = A.net_wm_state_above;
    if (c->below) states[n++] = A.net_wm_state_below;
    if (c->skip_taskbar) states[n++] = A.net_wm_state_skip_taskbar;
    if (n) XChangeProperty(dpy, c->win, A.net_wm_state, XA_ATOM, 32, PropModeReplace,
                           (unsigned char *)states, n);
    else XDeleteProperty(dpy, c->win, A.net_wm_state);

    unsigned long wmstate[2] = { c->minimized ? IconicState : NormalState, None };
    XChangeProperty(dpy, c->win, A.wm_state, A.wm_state, 32, PropModeReplace,
                    (unsigned char *)wmstate, 2);
}

static void update_client_list(void)
{
    int n = 0;
    for (Client *c = clients; c; c = c->next) n++;
    if (n == 0) {
        XDeleteProperty(dpy, root, A.net_client_list);
        XDeleteProperty(dpy, root, A.net_client_list_stacking);
        return;
    }
    Client **list = calloc((size_t)n, sizeof(Client *));
    Window *arr = calloc((size_t)n, sizeof(Window));
    Window *stack = calloc((size_t)n, sizeof(Window));
    bool *used = calloc((size_t)n, sizeof(bool));
    if (!list || !arr || !stack || !used) {
        free(list); free(arr); free(stack); free(used);
        return;
    }
    int i = 0;
    for (Client *c = clients; c; c = c->next) { list[i] = c; arr[i] = c->win; i++; }

    /* Bottom-to-top stacking order taken from the actual X server tree. */
    Window r = 0, parent = 0, *children = NULL;
    unsigned int nn = 0;
    int si = 0;
    if (XQueryTree(dpy, root, &r, &parent, &children, &nn)) {
        for (unsigned int k = 0; k < nn && si < n; k++) {
            Window child = children[k];
            for (int j = 0; j < n; j++) {
                if (used[j]) continue;
                Window top = list[j]->frame ? list[j]->frame : list[j]->win;
                if (top == child) { stack[si++] = list[j]->win; used[j] = true; break; }
            }
        }
        if (children) XFree(children);
    }
    for (int j = 0; j < n; j++) if (!used[j]) stack[si++] = list[j]->win;

    XChangeProperty(dpy, root, A.net_client_list, XA_WINDOW, 32, PropModeReplace,
                    (unsigned char *)arr, n);
    XChangeProperty(dpy, root, A.net_client_list_stacking, XA_WINDOW, 32, PropModeReplace,
                    (unsigned char *)stack, si);
    free(list); free(arr); free(stack); free(used);
}

static void set_active(Client *c)
{
    active = c;
    if (c) set_cardinal(root, A.net_active_window, XA_WINDOW, c->win);
    else XDeleteProperty(dpy, root, A.net_active_window);
    XFlush(dpy);
}

static char *get_text_prop(Window w, Atom prop, Atom req)
{
    Atom actual = None;
    int fmt = 0;
    unsigned long n = 0, after = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(dpy, w, prop, 0, 4096, False, req,
                           &actual, &fmt, &n, &after, &data) != Success || !data)
        return NULL;
    if (fmt == 0 || n == 0) { XFree(data); return NULL; }
    if (fmt == 32) {
        /* UTF8_STRING is 8-bit; this path is mostly for WM_NAME fallback. */
        XFree(data);
        return NULL;
    }
    char *s = malloc(n + 1);
    if (s) { memcpy(s, data, n); s[n] = '\0'; }
    XFree(data);
    return s;
}

static void client_title(Client *c)
{
    char *s = get_text_prop(c->win, A.net_wm_name, A.utf8_string);
    if (!s) s = get_text_prop(c->win, XA_WM_NAME, XA_STRING);
    if (!s) s = strdup("");
    free(c->title);
    c->title = s;
}

static void draw_frame(Client *c)
{
    if (!c->frame || !c->decorated) return;
    bool is_active = (c == active);
    unsigned long bg = is_active ? 0x3a6ea5 : 0x7f8fa6;
    XSetWindowBackground(dpy, c->frame, bg);
    XClearWindow(dpy, c->frame);
    XSetForeground(dpy, gc, 0xffffff);
    int maxc = (c->w - 64) / 7;
    if (maxc < 0) maxc = 0;
    char buf[256];
    snprintf(buf, sizeof(buf), "%.*s", maxc, c->title ? c->title : "");
    int ty = (TITLE_H + (font ? font->ascent - font->descent : 0)) / 2;
    if (ty < 8) ty = 14;
    XDrawString(dpy, c->frame, gc, 6, ty, buf, (int)strlen(buf));

    /* buttons: minimize, maximize, close (18x18) */
    int bsz = 18;
    int by = (TITLE_H - bsz) / 2;
    int bx = c->w - 3 * (bsz + 2) - 2;
    XSetForeground(dpy, gc, 0xcfd8e3);
    for (int i = 0; i < 3; i++) {
        int x = bx + i * (bsz + 2);
        XDrawRectangle(dpy, c->frame, gc, x, by, bsz - 1, bsz - 1);
    }
    /* symbols */
    XSetForeground(dpy, gc, 0xffffff);
    if (bx >= 0) {
        /* minimize: horizontal line */
        XDrawLine(dpy, c->frame, gc, bx + 5, by + 14, bx + 13, by + 14);
        /* maximize: square */
        int mx = bx + (bsz + 2);
        XDrawRectangle(dpy, c->frame, gc, mx + 4, by + 4, 10, 10);
        /* close: X */
        int cx = bx + 2 * (bsz + 2);
        XDrawLine(dpy, c->frame, gc, cx + 5, by + 5, cx + 13, by + 13);
        XDrawLine(dpy, c->frame, gc, cx + 13, by + 5, cx + 5, by + 13);
    }
    XFlush(dpy);
}

static void apply_geometry(Client *c)
{
    if (c->decorated && c->frame) {
        XMoveResizeWindow(dpy, c->frame, c->x, c->y, (unsigned)(c->w > 0 ? c->w : 1),
                          (unsigned)frame_height(c));
        int cw = c->w > 0 ? c->w : 1;
        int ch = c->h > 0 ? c->h : 1;
        XMoveResizeWindow(dpy, c->win, 0, TITLE_H, (unsigned)cw, (unsigned)ch);
    } else {
        XMoveResizeWindow(dpy, c->win, c->x, c->y, (unsigned)(c->w > 0 ? c->w : 1),
                          (unsigned)(c->h > 0 ? c->h : 1));
    }
}

static void restack_docks(void)
{
    for (Client *p = clients; p; p = p->next)
        if (p->desktop_type && p->mapped)
            XLowerWindow(dpy, p->frame ? p->frame : p->win);
    for (Client *p = clients; p; p = p->next) {
        if (!p->dock || !p->mapped || p->minimized) continue;
        XRaiseWindow(dpy, p->frame ? p->frame : p->win);
    }
    if (active && active->fullscreen && active->mapped && !active->minimized)
        XRaiseWindow(dpy, active->frame ? active->frame : active->win);
    update_client_list();
}

static void raise_client(Client *c)
{
    Window w = c->frame ? c->frame : c->win;
    if (c->below || c->desktop_type) XLowerWindow(dpy, w);
    else XRaiseWindow(dpy, w);
    restack_docks();
    /* move to end of stacking list */
    if (c != clients && !c->below && !c->desktop_type) {
        Client *p = clients;
        while (p && p->next != c) p = p->next;
        if (p) {
            p->next = c->next;
            c->next = NULL;
            if (!clients) clients = c;
            else { Client *t = clients; while (t->next) t = t->next; t->next = c; }
        }
        update_client_list();
    }
    XFlush(dpy);
}

static void send_protocol(Client *c, Atom proto)
{
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = c->win;
    ev.xclient.message_type = A.wm_protocols;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = (long)proto;
    ev.xclient.data.l[1] = CurrentTime;
    XSendEvent(dpy, c->win, False, NoEventMask, &ev);
    XFlush(dpy);
}

static bool focusable(Client *c)
{
    return c && !c->dock && !c->desktop_type && !c->minimized && c->mapped &&
           (c->sticky || c->desktop == cur_desktop);
}

static void ready_focus(void)
{
    Client *cand = active;
    if (!focusable(cand)) {
        cand = NULL;
        for (Client *p = clients; p; p = p->next)
            if (focusable(p) && !p->skip_taskbar) cand = p;
        if (!cand) {
            for (Client *p = clients; p; p = p->next)
                if (focusable(p)) cand = p;
        }
    }
    if (cand) {
        active = cand;
        XSetInputFocus(dpy, cand->win, RevertToPointerRoot, CurrentTime);
        set_active(cand);
        draw_frame(cand);
    } else {
        set_active(NULL);
    }
}

static void focus_client(Client *c, bool do_raise)
{
    if (!c) return;
    if (c->minimized) {
        c->minimized = false;
        if (!c->mapped && (c->sticky || c->desktop == cur_desktop)) {
            c->ignore_unmap = 0;
            XMapWindow(dpy, c->frame ? c->frame : c->win);
            c->mapped = true;
        }
        set_wm_state_prop(c);
    }
    if (do_raise) raise_client(c);
    Client *old = active;
    if (old && old != c) draw_frame(old);
    active = c;
    draw_frame(c);
    XSetInputFocus(dpy, c->win, RevertToPointerRoot, CurrentTime);
    set_active(c);
}

static void map_client(Client *c)
{
    if (c->mapped) return;
    XMapWindow(dpy, c->frame ? c->frame : c->win);
    c->mapped = true;
    restack_docks();
    XFlush(dpy);
}

static void unmap_client_internal(Client *c)
{
    if (!c->mapped) return;
    c->ignore_unmap++;
    XUnmapWindow(dpy, c->frame ? c->frame : c->win);
    c->mapped = false;
}

static void minimize_client(Client *c)
{
    if (!c || c->minimized || c->dock || c->desktop_type) return;
    c->minimized = true;
    unmap_client_internal(c);
    set_wm_state_prop(c);
    if (active == c) {
        set_active(NULL);
        for (Client *p = clients; p; p = p->next) {
            if (p != c && !p->minimized && !p->dock && !p->desktop_type &&
                (p->sticky || p->desktop == cur_desktop)) {
                focus_client(p, true);
                break;
            }
        }
        if (!active) ready_focus();
    }
    XFlush(dpy);
}

static void maximize_apply(Client *c)
{
    if (!c) return;
    if (!(c->tile || c->max_h || c->max_v || c->fullscreen)) return;
    if (!c->has_restore) {
        c->rx = c->x; c->ry = c->y; c->rw = c->w; c->rh = c->h;
        c->has_restore = true;
    }
    int wx = work_x, wy = work_y, ww = work_w, wh = work_h;
    int deco_h = c->decorated ? TITLE_H : 0;
    int fh = wh - deco_h; if (fh < 1) fh = 1;
    c->shaded = false;
    if (c->fullscreen) {
        c->x = 0; c->y = 0; c->w = screen_w;
        c->h = screen_h - deco_h; if (c->h < 1) c->h = 1;
    } else if (c->tile == 1) {
        c->x = wx; c->y = wy; c->w = ww / 2; c->h = fh;
    } else if (c->tile == 2) {
        int hw = ww - ww / 2;
        c->x = wx + ww - hw; c->y = wy; c->w = hw; c->h = fh;
    } else if (c->max_h && c->max_v) {
        c->x = wx; c->y = wy; c->w = ww; c->h = fh;
    } else if (c->max_v) {
        c->x = c->rx; c->w = c->rw; c->y = wy; c->h = fh;
    } else if (c->max_h) {
        c->x = wx; c->w = ww; c->y = c->ry; c->h = c->rh;
    }
    apply_geometry(c);
    if (c->mapped && !c->minimized) map_client(c);
    draw_frame(c);
    set_wm_state_prop(c);
    restack_docks();
    XFlush(dpy);
}

static void restore_size(Client *c)
{
    if (!c || !c->has_restore) return;
    c->x = c->rx; c->y = c->ry; c->w = c->rw; c->h = c->rh;
    c->has_restore = false;
    apply_geometry(c);
    draw_frame(c);
    set_wm_state_prop(c);
    restack_docks();
    XFlush(dpy);
}

static void set_max_state(Client *c, bool horz, bool vert, bool toggle)
{
    if (!c) return;
    if (horz && vert && c->tile) c->tile = 0;
    if (toggle) {
        if (horz) c->max_h = !c->max_h;
        if (vert) c->max_v = !c->max_v;
    } else {
        if (horz) c->max_h = true;
        if (vert) c->max_v = true;
    }
    if (c->max_h || c->max_v) maximize_apply(c);
    else restore_size(c);
}

static void clear_max_state(Client *c, bool horz, bool vert)
{
    if (!c) return;
    if (horz) c->max_h = false;
    if (vert) c->max_v = false;
    if (c->tile && ((c->tile == 1 || c->tile == 2) && vert)) c->tile = 0;
    if (!c->tile && !c->max_h && !c->max_v && !c->fullscreen) restore_size(c);
    else maximize_apply(c);
}

static void toggle_maximize(Client *c)
{
    if (!c) return;
    if (c->tile || c->max_h || c->max_v || c->fullscreen) {
        c->tile = 0; c->max_h = c->max_v = c->fullscreen = false;
        restore_size(c);
    } else {
        c->max_h = c->max_v = true;
        maximize_apply(c);
    }
}

static void toggle_fullscreen(Client *c)
{
    if (!c) return;
    if (c->fullscreen) {
        c->fullscreen = false;
        if (c->tile || c->max_h || c->max_v) maximize_apply(c);
        else restore_size(c);
    } else {
        c->fullscreen = true;
        maximize_apply(c);
    }
}

static void set_tile(Client *c, int mode)
{
    if (!c) return;
    if (!mode) {
        c->tile = 0; c->max_h = false; c->max_v = false; c->fullscreen = false;
        if (c->has_restore) restore_size(c);
        else set_wm_state_prop(c);
        return;
    }
    c->fullscreen = false;
    c->tile = mode;
    c->max_v = true;
    c->max_h = false;
    maximize_apply(c);
}

static void toggle_shade(Client *c)
{
    if (!c || !c->decorated) return;
    c->shaded = !c->shaded;
    apply_geometry(c);
    draw_frame(c);
    XFlush(dpy);
}

static void unmanage(Client *c, bool destroy_frame)
{
    if (!c) return;
    bool was_dock = c->dock;
    if (active == c) set_active(NULL);
    if (clients == c) clients = c->next;
    else {
        for (Client *p = clients; p; p = p->next) {
            if (p->next == c) { p->next = c->next; break; }
        }
    }
    if (destroy_frame && c->frame) XDestroyWindow(dpy, c->frame);
    free(c->title);
    free(c);
    update_client_list();
    if (was_dock) update_workarea();
    restack_docks();
    ready_focus();
    XFlush(dpy);
}

static void close_client(Client *c)
{
    if (!c) return;
    /* Prefer WM_DELETE_WINDOW if the client advertises it. */
    Atom actual = None;
    int fmt = 0;
    unsigned long n = 0, after = 0;
    unsigned char *data = NULL;
    bool has_delete = false;
    if (XGetWindowProperty(dpy, c->win, A.wm_protocols, 0, 32, False, XA_ATOM,
                           &actual, &fmt, &n, &after, &data) == Success && data) {
        Atom *a = (Atom *)data;
        for (unsigned long i = 0; i < n; i++)
            if (a[i] == A.wm_delete_window) has_delete = true;
        XFree(data);
    }
    if (has_delete) send_protocol(c, A.wm_delete_window);
    else XKillClient(dpy, c->win);
    XFlush(dpy);
}

static bool is_type(Window w, Atom type)
{
    Atom actual = None;
    int fmt = 0;
    unsigned long n = 0, after = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(dpy, w, A.net_wm_window_type, 0, 32, False, XA_ATOM,
                           &actual, &fmt, &n, &after, &data) != Success || !data)
        return false;
    bool found = false;
    Atom *a = (Atom *)data;
    for (unsigned long i = 0; i < n; i++) if (a[i] == type) found = true;
    XFree(data);
    return found;
}

static bool motif_frameless(Window w)
{
    Atom actual = None;
    int fmt = 0;
    unsigned long n = 0, after = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(dpy, w, A.motif_hints, 0, 5, False, AnyPropertyType,
                           &actual, &fmt, &n, &after, &data) != Success || !data)
        return false;
    bool no_dec = false;
    if (fmt == 32 && n >= 3) {
        unsigned long *v = (unsigned long *)data;
        unsigned long flags = v[0], decorations = v[2];
        if ((flags & 2UL) && decorations == 0) no_dec = true;
    }
    XFree(data);
    return no_dec;
}

static void read_initial_state(Client *c)
{
    Atom actual = None;
    int fmt = 0;
    unsigned long n = 0, after = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(dpy, c->win, A.net_wm_state, 0, 32, False, XA_ATOM,
                           &actual, &fmt, &n, &after, &data) == Success && data) {
        Atom *a = (Atom *)data;
        for (unsigned long i = 0; i < n; i++) {
            if (a[i] == A.net_wm_state_maximized_vert) c->max_v = true;
            else if (a[i] == A.net_wm_state_maximized_horz) c->max_h = true;
            else if (a[i] == A.net_wm_state_fullscreen) c->fullscreen = true;
            else if (a[i] == A.net_wm_state_above) c->above = true;
            else if (a[i] == A.net_wm_state_below) c->below = true;
            else if (a[i] == A.net_wm_state_skip_taskbar) c->skip_taskbar = true;
        }
        XFree(data);
    }
}

static void manage_window(Window win, bool from_request)
{
    Client *existing = find_client(win, false);
    if (existing) {
        if (from_request && existing->minimized) {
            existing->minimized = false;
            if (!existing->mapped) map_client(existing);
            set_wm_state_prop(existing);
            focus_client(existing, true);
        }
        return;
    }
    XWindowAttributes wa;
    if (XGetWindowAttributes(dpy, win, &wa) == 0) return;
    if (wa.override_redirect) {
        if (from_request) XMapWindow(dpy, win);
        return;
    }
    Client *c = calloc(1, sizeof(*c));
    if (!c) return;
    c->win = win;
    c->desktop_type = is_type(win, A.net_wm_window_type_desktop);
    c->dock = is_type(win, A.net_wm_window_type_dock);
    read_struts(c);
    bool menu = is_type(win, A.net_wm_window_type_menu);
    bool toolbar = is_type(win, A.net_wm_window_type_toolbar);
    bool splash = is_type(win, A.net_wm_window_type_splash);
    c->sticky = c->desktop_type || c->dock;
    c->decorated = !(c->desktop_type || c->dock || menu || toolbar || splash || motif_frameless(win));
    c->desktop = cur_desktop;
    unsigned long d = 0;
    if (get_cardinal(win, A.net_wm_desktop, &d)) {
        if (d != 0xffffffffUL && d < N_WORKSPACES) c->desktop = (long)d;
        if (d == 0xffffffffUL) c->sticky = true;
    }
    int ax = wa.x, ay = wa.y;
    Window child;
    XTranslateCoordinates(dpy, win, root, 0, 0, &ax, &ay, &child);
    c->x = ax; c->y = ay; c->w = wa.width; c->h = wa.height;
    read_initial_state(c);
    client_title(c);
    XSelectInput(dpy, win, PropertyChangeMask | StructureNotifyMask | FocusChangeMask);

    c->next = NULL;
    if (!clients) clients = c;
    else { Client *t = clients; while (t->next) t = t->next; t->next = c; }

    if (c->decorated) {
        c->frame = XCreateSimpleWindow(dpy, root, c->x, c->y,
                                       (unsigned)c->w, (unsigned)(c->h + TITLE_H),
                                       0, 0, 0x3a6ea5);
        XSelectInput(dpy, c->frame, ExposureMask | ButtonPressMask |
                     ButtonReleaseMask | PointerMotionMask | SubstructureRedirectMask |
                     SubstructureNotifyMask | FocusChangeMask);
        XAddToSaveSet(dpy, win);
        XReparentWindow(dpy, win, c->frame, 0, TITLE_H);
        XResizeWindow(dpy, win, (unsigned)c->w, (unsigned)c->h);
        unsigned long ext[4] = { 0, 0, TITLE_H, 0 };
        XChangeProperty(dpy, win, A.net_frame_extents, XA_CARDINAL, 32, PropModeReplace,
                        (unsigned char *)ext, 4);
    } else {
        XSetWindowBorderWidth(dpy, win, 0);
        unsigned long ext[4] = { 0, 0, 0, 0 };
        XChangeProperty(dpy, win, A.net_frame_extents, XA_CARDINAL, 32, PropModeReplace,
                        (unsigned char *)ext, 4);
    }
    set_cardinal(win, A.net_wm_desktop, XA_CARDINAL,
                 (unsigned long)(c->sticky ? 0xffffffffUL : (unsigned long)c->desktop));
    set_wm_state_prop(c);
    update_client_list();

    if (c->desktop_type) {
        c->above = false; c->below = true;
        XLowerWindow(dpy, c->frame ? c->frame : c->win);
    } else if (c->dock) {
        c->above = true;
    }
    map_client(c);
    if (c->max_h || c->max_v || c->fullscreen) maximize_apply(c);
    if (!c->dock && !c->desktop_type) focus_client(c, true);
    else if (c->dock) {
        XRaiseWindow(dpy, c->frame ? c->frame : c->win);
        update_workarea();
    }
    draw_frame(c);
    XFlush(dpy);
    (void)from_request;
}

static void switch_workspace(long d)
{
    if (d < 0 || d >= N_WORKSPACES) return;
    cur_desktop = d;
    for (Client *c = clients; c; c = c->next) {
        bool visible = c->sticky || c->desktop == cur_desktop;
        if (visible && !c->minimized) {
            if (!c->mapped) map_client(c);
        } else if (c->mapped) {
            unmap_client_internal(c);
        }
    }
    set_cardinal(root, A.net_current_desktop, XA_CARDINAL, (unsigned long)d);
    if (active && (!active->sticky && active->desktop != cur_desktop)) {
        set_active(NULL);
    }
    ready_focus();
    XFlush(dpy);
}

static void apply_state_atom(Client *c, long action, Atom a)
{
    if (!c || !a) return;
    bool toggle = (action == 2);
    bool add = (action == 1);
    if (a == A.net_wm_state_maximized_vert) {
        if (c->tile) c->tile = 0;
        if (toggle) c->max_v = !c->max_v;
        else c->max_v = add;
        if (c->max_v) maximize_apply(c); else clear_max_state(c, false, true);
    } else if (a == A.net_wm_state_maximized_horz) {
        if (c->tile) c->tile = 0;
        if (toggle) c->max_h = !c->max_h;
        else c->max_h = add;
        if (c->max_h) maximize_apply(c); else clear_max_state(c, true, false);
    } else if (a == A.net_wm_state_fullscreen) {
        if (toggle) c->fullscreen = !c->fullscreen;
        else c->fullscreen = add;
        if (c->fullscreen) maximize_apply(c);
        else if (!c->tile && !c->max_h && !c->max_v) restore_size(c);
        else maximize_apply(c);
        set_wm_state_prop(c);
    } else if (a == A.net_wm_state_above) {
        if (toggle) c->above = !c->above;
        else c->above = add;
        if (c->above) { c->below = false; raise_client(c); }
        set_wm_state_prop(c);
    } else if (a == A.net_wm_state_below) {
        if (toggle) c->below = !c->below;
        else c->below = add;
        if (c->below) { c->above = false; XLowerWindow(dpy, c->frame ? c->frame : c->win); }
        set_wm_state_prop(c);
    } else if (a == A.net_wm_state_skip_taskbar) {
        if (toggle) c->skip_taskbar = !c->skip_taskbar;
        else c->skip_taskbar = add;
        set_wm_state_prop(c);
    } else if (a == A.net_wm_state_hidden) {
        if (toggle) c->minimized = !c->minimized;
        else c->minimized = add;
        if (c->minimized) minimize_client(c);
        else focus_client(c, true);
    }
}

static void handle_client_message(XClientMessageEvent *ev)
{
    if (ev->message_type == A.net_active_window) {
        Client *c = find_client(ev->window, false);
        if (c) {
            if (c->desktop != cur_desktop && !c->sticky) switch_workspace(c->desktop);
            focus_client(c, true);
        }
    } else if (ev->message_type == A.net_close_window) {
        Client *c = find_client(ev->window, false);
        close_client(c);
    } else if (ev->message_type == A.net_wm_state) {
        Client *c = find_client(ev->window, false);
        if (!c) return;
        long action = ev->data.l[0];
        Atom a1 = (Atom)ev->data.l[1];
        Atom a2 = (Atom)ev->data.l[2];
        apply_state_atom(c, action, a1);
        apply_state_atom(c, action, a2);
        if (c->minimized && action == 0) {
            c->minimized = false;
            if (!c->mapped) map_client(c);
            set_wm_state_prop(c);
            focus_client(c, true);
        }
    } else if (ev->message_type == A.net_current_desktop) {
        switch_workspace(ev->data.l[0]);
    } else if (ev->message_type == A.net_move_resize) {
        Client *c = find_client(ev->window, false);
        if (!c) return;
        long flags = ev->data.l[0];
        int x = c->x, y = c->y, w = c->w, h = c->h;
        if (flags & 0x100) x = ev->data.l[1];
        if (flags & 0x200) y = ev->data.l[2];
        if (flags & 0x400) w = ev->data.l[3];
        if (flags & 0x800) h = ev->data.l[4];
        c->x = x; c->y = y; if (w > 0) c->w = w; if (h > 0) c->h = h;
        apply_geometry(c);
    } else if (ev->message_type == A.wm_change_state && ev->data.l[0] == IconicState) {
        Client *c = find_client(ev->window, false);
        if (c) minimize_client(c);
    }
}

static void grab_pointer_for_drag(void)
{
    XGrabPointer(dpy, root, False, ButtonReleaseMask | PointerMotionMask,
                 GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
}

static void start_move(Client *c, XButtonEvent *be, int lx, int ly)
{
    focus_client(c, true);
    drag_c = c; drag_mode = 1; drag_edge = 0; drag_started = false;
    drag_click_x = lx; drag_click_y = ly;
    drag_sx = be->x_root; drag_sy = be->y_root;
    drag_ox = c->x; drag_oy = c->y; drag_ow = c->w; drag_oh = c->h;
    grab_pointer_for_drag();
}

static void start_resize(Client *c, XButtonEvent *be, unsigned int edge)
{
    focus_client(c, true);
    drag_c = c; drag_mode = 2; drag_edge = edge; drag_started = true;
    drag_sx = be->x_root; drag_sy = be->y_root;
    drag_ox = c->x; drag_oy = c->y; drag_ow = c->w; drag_oh = c->h;
    grab_pointer_for_drag();
}

/* Returns true when the press was consumed by the WM. */
static bool handle_frame_press(Client *c, XButtonEvent *be, int lx, int ly)
{
    if (!c || c->dock || c->desktop_type) return false;
    if (c->decorated && c->frame && ly >= 0 && ly < TITLE_H) {
        if (be->button == Button2) {
            focus_client(c, true);
            toggle_shade(c);
            return true;
        }
        if (be->button == Button1) {
            int bsz = 18, by = (TITLE_H - bsz) / 2;
            int bx = c->w - 3 * (bsz + 2) - 2;
            if (lx >= bx && lx < c->w && ly >= by - 2 && ly < by + bsz + 2) {
                int which = (lx - bx) / (bsz + 2);
                if (which == 0) minimize_client(c);
                else if (which == 1) toggle_maximize(c);
                else if (which == 2) close_client(c);
                return true;
            }
            if (be->time - last_click_time < 300 && last_click_client == c) {
                toggle_maximize(c);
                last_click_client = NULL;
                return true;
            }
            last_click_time = be->time; last_click_client = c;
            start_move(c, be, lx, ly);
            return true;
        }
        if (be->button == Button3) {
            focus_client(c, true);
            return true;
        }
    }

    unsigned int edge = 0;
    if (c->decorated) {
        if (lx >= 0 && lx < EDGE_MARGIN) edge |= 1;
        if (lx > c->w - EDGE_MARGIN && lx <= c->w + EDGE_MARGIN) edge |= 2;
        if (ly > frame_height(c) - EDGE_MARGIN && ly <= frame_height(c) + EDGE_MARGIN) edge |= 4;
    }
    if (be->button == Button1 && (be->state & Mod1Mask)) {
        start_move(c, be, lx, ly);
        return true;
    }
    if (be->button == Button3 && (be->state & Mod1Mask)) {
        start_resize(c, be, edge ? edge : (2 | 4));
        return true;
    }
    if (be->button == Button1 && edge) {
        start_resize(c, be, edge);
        return true;
    }
    focus_client(c, true);
    return false; /* replay the click to the client */
}

static void handle_root_button_press(XButtonEvent *be)
{
    Client *c = NULL;
    if (be->subwindow != None) c = find_client(be->subwindow, true);
    if (!c) c = find_client(be->window, true);
    if (!c) {
        XAllowEvents(dpy, ReplayPointer, be->time);
        XFlush(dpy);
        return;
    }
    if (c->dock || c->desktop_type) {
        XAllowEvents(dpy, ReplayPointer, be->time);
        XFlush(dpy);
        return;
    }
    int lx = be->x - c->x;
    int ly = be->y - c->y;
    bool consumed = handle_frame_press(c, be, lx, ly);
    if (consumed) {
        XAllowEvents(dpy, AsyncPointer, be->time);
        XFlush(dpy);
    } else {
        XAllowEvents(dpy, ReplayPointer, be->time);
        XFlush(dpy);
    }
}

static void finish_drag(int rx, int ry)
{
    if (!drag_c) return;
    Client *c = drag_c;
    XUngrabPointer(dpy, CurrentTime);
    if (drag_mode == 1 && drag_started) {
        bool snap = false;
        bool was_max = c->tile || c->max_h || c->max_v || c->fullscreen;
        if (rx <= 10 || rx >= screen_w - 10 || ry <= 8) {
            /* Restore target for a snap is the pre-drag geometry, not the
             * position where the pointer crossed the screen edge. */
            if (!was_max) {
                c->x = drag_ox; c->y = drag_oy;
                c->w = drag_ow; c->h = drag_oh;
                c->has_restore = false;
            }
            if (rx <= 10) { set_tile(c, 1); snap = true; }
            else if (rx >= screen_w - 10) { set_tile(c, 2); snap = true; }
            else {
                c->tile = 0; c->fullscreen = false;
                c->max_h = c->max_v = true;
                maximize_apply(c);
                snap = true;
            }
        }
        if (!snap) {
            if (c->x + c->w < 80) c->x = 80 - c->w;
            if (c->x > screen_w - 80) c->x = screen_w - 80;
            if (c->y < 0) c->y = 0;
            if (c->y > screen_h - TITLE_H) c->y = screen_h - TITLE_H;
            apply_geometry(c);
            draw_frame(c);
        }
    } else if (drag_mode == 2) {
        apply_geometry(c);
        draw_frame(c);
    }
    drag_c = NULL; drag_mode = 0; drag_edge = 0; drag_started = false;
    XFlush(dpy);
}

static void handle_motion(XMotionEvent *me)
{
    if (!drag_c || !drag_mode) return;
    int dx = me->x_root - drag_sx;
    int dy = me->y_root - drag_sy;
    if (drag_mode == 1) {
        if (!drag_started) {
            if (abs(dx) + abs(dy) < 5) return;
            Client *c = drag_c;
            if (c->tile || c->max_h || c->max_v || c->fullscreen) {
                int oldw = c->w > 0 ? c->w : 1;
                int rw = c->has_restore ? c->rw : c->w;
                int rh = c->has_restore ? c->rh : c->h;
                double ratio = (double)drag_click_x / (double)oldw;
                if (ratio < 0.05) ratio = 0.05;
                if (ratio > 0.95) ratio = 0.95;
                c->tile = 0; c->max_h = c->max_v = c->fullscreen = false;
                c->has_restore = false;
                if (rw < 120) rw = c->w;
                if (rh < 80) rh = c->h;
                c->w = rw; c->h = rh;
                c->x = me->x_root - (int)(rw * ratio);
                c->y = me->y_root - drag_click_y;
                if (c->y < 0) c->y = 0;
                drag_ox = c->x; drag_oy = c->y;
                drag_ow = c->w; drag_oh = c->h;
                drag_sx = me->x_root; drag_sy = me->y_root;
                dx = dy = 0;
                set_wm_state_prop(c);
                apply_geometry(c);
            }
            drag_started = true;
        }
        drag_c->x = drag_ox + dx;
        drag_c->y = drag_oy + dy;
        apply_geometry(drag_c);
        draw_frame(drag_c);
    } else {
        int nx = drag_ox, ny = drag_oy, nw = drag_ow, nh = drag_oh;
        if (drag_edge & 1) {
            nx = drag_ox + dx; nw = drag_ow - dx;
            if (nw < 80) { nx = drag_ox + drag_ow - 80; nw = 80; }
        }
        if (drag_edge & 2) {
            nw = drag_ow + dx;
            if (nw < 80) nw = 80;
        }
        if (drag_edge & 4) {
            nh = drag_oh + dy;
            if (nh < 50) nh = 50;
        }
        drag_c->x = nx; drag_c->y = ny; drag_c->w = nw; drag_c->h = nh;
        apply_geometry(drag_c);
        draw_frame(drag_c);
    }
    XFlush(dpy);
}

static void hide_cycle_overlay(void)
{
    if (cycle_visible && cycle_win) XUnmapWindow(dpy, cycle_win);
    cycle_visible = false;
    cycle_sel = NULL;
    XFlush(dpy);
}

static void draw_cycle_overlay(Client *sel)
{
    Client *arr[32];
    int n = 0;
    for (Client *p = clients; p && n < 32; p = p->next) {
        if (p->dock || p->desktop_type || p->skip_taskbar || p->minimized) continue;
        if (p->sticky || p->desktop == cur_desktop) arr[n++] = p;
    }
    if (n == 0) return;
    int row = 24, w = 380, h = n * row + 10;
    int x = (screen_w - w) / 2, y = (screen_h - h) / 2;
    if (!cycle_win) {
        XSetWindowAttributes swa;
        memset(&swa, 0, sizeof(swa));
        swa.override_redirect = True;
        swa.background_pixel = 0x1b2430;
        swa.border_pixel = 0xb8c7d9;
        swa.event_mask = ExposureMask;
        cycle_win = XCreateWindow(dpy, root, x, y, (unsigned)w, (unsigned)h, 1,
                                  CopyFromParent, InputOutput, CopyFromParent,
                                  CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWEventMask,
                                  &swa);
    } else {
        XMoveResizeWindow(dpy, cycle_win, x, y, (unsigned)w, (unsigned)h);
    }
    cycle_sel = sel;
    XMapRaised(dpy, cycle_win);
    cycle_visible = true;
    XSetForeground(dpy, gc, 0x1b2430);
    XFillRectangle(dpy, cycle_win, gc, 0, 0, (unsigned)w, (unsigned)h);
    if (font) XSetFont(dpy, gc, font->fid);
    int maxc = (w - 28) / 7;
    if (maxc < 0) maxc = 0;
    for (int i = 0; i < n; i++) {
        int ry = 5 + i * row;
        if (arr[i] == sel) {
            XSetForeground(dpy, gc, 0x3a6ea5);
            XFillRectangle(dpy, cycle_win, gc, 4, ry, (unsigned)(w - 8), (unsigned)row);
        }
        XSetForeground(dpy, gc, arr[i] == sel ? 0xffffff : 0xd7dee8);
        char buf[512];
        const char *title = (arr[i]->title && *arr[i]->title) ? arr[i]->title : "(无标题)";
        snprintf(buf, sizeof(buf), "%.*s", maxc, title);
        int ty = ry + (row + (font ? font->ascent - font->descent : 0)) / 2;
        if (ty < ry + 12) ty = ry + 17;
        XDrawString(dpy, cycle_win, gc, 14, ty, buf, (int)strlen(buf));
    }
    XSetForeground(dpy, gc, 0xb8c7d9);
    XDrawRectangle(dpy, cycle_win, gc, 0, 0, (unsigned)(w - 1), (unsigned)(h - 1));
    cycle_until_ms = now_ms() + 1100;
    XFlush(dpy);
}

static void cycle_windows(int dir)
{
    Client *arr[64];
    int n = 0;
    for (Client *p = clients; p && n < 64; p = p->next) {
        if (p->dock || p->desktop_type || p->skip_taskbar) continue;
        if (p->minimized) continue;
        if (p->sticky || p->desktop == cur_desktop) arr[n++] = p;
    }
    if (n == 0) return;
    int idx = -1;
    for (int i = 0; i < n; i++) if (arr[i] == active) { idx = i; break; }
    Client *cand = NULL;
    if (idx < 0) cand = dir > 0 ? arr[n - 1] : arr[0];
    else {
        for (int step = 1; step < n; step++) {
            int j = (idx + (dir > 0 ? step : -step) + n * 4) % n;
            if (arr[j] != active) { cand = arr[j]; break; }
        }
    }
    if (!cand) return;
    focus_client(cand, true);
    raise_client(cand);
    draw_cycle_overlay(cand);
}

static void grab_key(KeySym sym, unsigned int mods)
{
    KeyCode kc = XKeysymToKeycode(dpy, sym);
    if (!kc) return;
    unsigned int extra[4] = { 0, LockMask, Mod2Mask, LockMask | Mod2Mask };
    for (int i = 0; i < 4; i++)
        XGrabKey(dpy, kc, mods | extra[i], root, True,
                 GrabModeAsync, GrabModeAsync);
}

static void setup_keys(void)
{
    grab_key(XK_Tab, Mod1Mask);
    grab_key(XK_Tab, Mod1Mask | ShiftMask);
    grab_key(XK_F4, Mod1Mask);
    grab_key(XK_F7, Mod1Mask);
    grab_key(XK_F8, Mod1Mask);
    grab_key(XK_F9, Mod1Mask);
    grab_key(XK_F10, Mod1Mask);
    grab_key(XK_F11, Mod1Mask);
    grab_key(XK_Left, ControlMask | Mod1Mask);
    grab_key(XK_Right, ControlMask | Mod1Mask);
    grab_key(XK_1, ControlMask | Mod1Mask);
    grab_key(XK_2, ControlMask | Mod1Mask);
    grab_key(XK_3, ControlMask | Mod1Mask);
    grab_key(XK_4, ControlMask | Mod1Mask);
    grab_key(XK_Left, Mod4Mask);
    grab_key(XK_Right, Mod4Mask);
    grab_key(XK_Up, Mod4Mask);
    grab_key(XK_Down, Mod4Mask);
}

static void setup_buttons(void)
{
    for (unsigned int b = Button1; b <= Button3; b++)
        XGrabButton(dpy, b, AnyModifier, root, False,
                    ButtonPressMask, GrabModeSync, GrabModeAsync, None, None);
}

static void kb_mode_end(void)
{
    if (!kb_mode) return;
    XUngrabKeyboard(dpy, CurrentTime);
    kb_mode = 0;
    if (active) draw_frame(active);
    XFlush(dpy);
}

static void handle_key_press(XKeyEvent *ke)
{
    KeySym sym = XLookupKeysym(ke, 0);
    unsigned int st = ke->state & ~(LockMask | Mod2Mask);
    if (kb_mode) {
        Client *c = active;
        if (!c) { kb_mode_end(); return; }
        if (sym == XK_Escape) {
            c->x = kb_start_x; c->y = kb_start_y;
            c->w = kb_start_w; c->h = kb_start_h;
            apply_geometry(c); draw_frame(c);
            kb_mode_end();
            return;
        }
        if (sym == XK_Return || sym == XK_KP_Enter) { kb_mode_end(); return; }
        int step = (st & ShiftMask) ? 1 : 10;
        if (kb_mode == 1) {
            if (sym == XK_Left) c->x -= step;
            else if (sym == XK_Right) c->x += step;
            else if (sym == XK_Up) c->y -= step;
            else if (sym == XK_Down) c->y += step;
        } else {
            if (sym == XK_Left) { c->w -= step; if (c->w < 80) c->w = 80; }
            else if (sym == XK_Right) c->w += step;
            else if (sym == XK_Up) { c->h -= step; if (c->h < 50) c->h = 50; }
            else if (sym == XK_Down) c->h += step;
        }
        apply_geometry(c); draw_frame(c);
        XFlush(dpy);
        return;
    }
    if (st == Mod1Mask && sym == XK_Tab) { cycle_windows(1); return; }
    if (st == (Mod1Mask | ShiftMask) && sym == XK_Tab) { cycle_windows(-1); return; }
    if (st == Mod1Mask && sym == XK_F4) { if (active) close_client(active); return; }
    if (st == Mod1Mask && sym == XK_F9) { if (active) minimize_client(active); return; }
    if (st == Mod1Mask && sym == XK_F10) { if (active) toggle_maximize(active); return; }
    if (st == Mod1Mask && sym == XK_F11) { if (active) toggle_fullscreen(active); return; }
    if (st == Mod1Mask && (sym == XK_F7 || sym == XK_F8)) {
        if (!active) return;
        kb_mode = (sym == XK_F7) ? 1 : 2;
        kb_start_x = active->x; kb_start_y = active->y;
        kb_start_w = active->w; kb_start_h = active->h;
        XGrabKeyboard(dpy, root, False, GrabModeAsync, GrabModeAsync, CurrentTime);
        return;
    }
    if (st == (ControlMask | Mod1Mask) && (sym == XK_Left || sym == XK_Right)) {
        long d = cur_desktop + (sym == XK_Left ? -1 : 1);
        if (d >= 0 && d < N_WORKSPACES) switch_workspace(d);
        return;
    }
    if (st == (ControlMask | Mod1Mask) && sym >= XK_1 && sym <= XK_4) {
        switch_workspace((long)(sym - XK_1));
        return;
    }
    if (st == Mod4Mask && active) {
        if (sym == XK_Left) set_tile(active, 1);
        else if (sym == XK_Right) set_tile(active, 2);
        else if (sym == XK_Up) {
            if (!(active->max_h && active->max_v) || active->tile) {
                active->tile = 0; active->fullscreen = false;
                active->max_h = active->max_v = true;
                maximize_apply(active);
            }
        } else if (sym == XK_Down) {
            active->tile = 0; active->max_h = active->max_v = active->fullscreen = false;
            if (active->has_restore) restore_size(active); else set_wm_state_prop(active);
        }
    }
}

static void handle_event(XEvent *ev)
{
    switch (ev->type) {
    case MapRequest: {
        XMapRequestEvent *e = &ev->xmaprequest;
        Client *c = find_client(e->window, false);
        if (c) {
            if (c->minimized) {
                c->minimized = false;
                if (!c->mapped) map_client(c);
                set_wm_state_prop(c);
                focus_client(c, true);
            } else if (!c->mapped) {
                map_client(c);
            }
            break;
        }
        manage_window(e->window, true);
        break;
    }
    case ConfigureRequest: {
        XConfigureRequestEvent *e = &ev->xconfigurerequest;
        Client *c = find_client(e->window, false);
        if (c) {
            if (c->decorated) {
                if (e->width > 0) c->w = e->width;
                if (e->height > 0) c->h = e->height;
                if (c->max_h || c->max_v || c->fullscreen) {
                    maximize_apply(c);
                } else {
                    apply_geometry(c);
                }
            } else {
                if (e->value_mask & CWX) c->x = e->x;
                if (e->value_mask & CWY) c->y = e->y;
                if ((e->value_mask & CWWidth) && e->width > 0) c->w = e->width;
                if ((e->value_mask & CWHeight) && e->height > 0) c->h = e->height;
                if (!(c->max_h || c->max_v || c->fullscreen)) {
                    XMoveResizeWindow(dpy, c->win, c->x, c->y,
                                      (unsigned)c->w, (unsigned)c->h);
                }
            }
            XFlush(dpy);
        } else {
            XWindowChanges wc;
            wc.x = e->x; wc.y = e->y; wc.width = e->width; wc.height = e->height;
            wc.border_width = e->border_width; wc.sibling = e->above;
            wc.stack_mode = e->detail;
            XConfigureWindow(dpy, e->window, e->value_mask, &wc);
        }
        break;
    }
    case UnmapNotify: {
        XUnmapEvent *e = &ev->xunmap;
        Client *c = find_client(e->window, true);
        if (!c) break;
        if (c->ignore_unmap > 0) {
            c->ignore_unmap--;
            c->mapped = false;
            break;
        }
        /* Client unmapped itself: withdraw */
        if (e->window == c->win && !c->minimized) {
            if (c->frame) {
                XReparentWindow(dpy, c->win, root, c->x, c->y);
                XDestroyWindow(dpy, c->frame);
                c->frame = 0;
            }
            unmanage(c, false);
        }
        break;
    }
    case DestroyNotify: {
        XDestroyWindowEvent *e = &ev->xdestroywindow;
        Client *c = find_client(e->window, true);
        if (c) {
            if (e->window == c->frame) {
                c->frame = 0;
                if (!c->mapped) unmanage(c, false);
            } else {
                unmanage(c, true);
            }
        }
        break;
    }
    case PropertyNotify: {
        XPropertyEvent *e = &ev->xproperty;
        Client *c = find_client(e->window, false);
        if (c && (e->atom == XA_WM_NAME || e->atom == A.net_wm_name)) {
            client_title(c);
            draw_frame(c);
        } else if (c && c->dock && (e->atom == A.net_wm_strut || e->atom == A.net_wm_strut_partial)) {
            read_struts(c);
            update_workarea();
        }
        break;
    }
    case Expose: {
        if (ev->xexpose.count == 0) {
            if (cycle_win && ev->xexpose.window == cycle_win && cycle_visible && cycle_sel) {
                draw_cycle_overlay(cycle_sel);
            } else {
                Client *c = find_client(ev->xexpose.window, true);
                if (c && ev->xexpose.window == c->frame) draw_frame(c);
            }
        }
        break;
    }
    case ButtonPress: {
        if (ev->xbutton.window == root) {
            handle_root_button_press(&ev->xbutton);
        } else {
            Client *c = find_client(ev->xbutton.window, true);
            if (c && ev->xbutton.window == c->frame) {
                handle_frame_press(c, &ev->xbutton, ev->xbutton.x, ev->xbutton.y);
            } else if (c) {
                focus_client(c, true);
            }
        }
        break;
    }
    case MotionNotify:
        handle_motion(&ev->xmotion);
        break;
    case ButtonRelease:
        if (drag_c) finish_drag(ev->xbutton.x_root, ev->xbutton.y_root);
        break;
    case KeyPress:
        handle_key_press(&ev->xkey);
        break;
    case KeyRelease:
        break;
    case ClientMessage:
        handle_client_message(&ev->xclient);
        break;
    case SelectionClear:
        if (ev->xselectionclear.selection == A.wm_s0) {
            fprintf(stderr, "ok-de-wm: lost WM_S0 selection, exiting\n");
            running = false;
        }
        break;
    case FocusIn: {
        Client *c = find_client(ev->xfocus.window, false);
        if (c && c != active && !c->dock && !c->desktop_type) {
            if (active) draw_frame(active);
            active = c;
            draw_frame(c);
            set_active(c);
        }
        break;
    }
    default:
        break;
    }
}

static void set_root_props(void)
{
    Atom supported[] = {
        A.net_supported, A.net_supporting_wm_check, A.net_wm_name,
        A.net_client_list, A.net_client_list_stacking, A.net_active_window,
        A.net_close_window, A.net_wm_state, A.net_wm_state_hidden,
        A.net_wm_state_maximized_vert, A.net_wm_state_maximized_horz,
        A.net_wm_state_fullscreen, A.net_wm_state_above, A.net_wm_state_below,
        A.net_wm_state_skip_taskbar, A.net_wm_state_skip_pager,
        A.net_wm_desktop, A.net_wm_window_type, A.net_wm_window_type_desktop,
        A.net_wm_window_type_dock, A.net_wm_window_type_toolbar,
        A.net_wm_window_type_menu, A.net_wm_window_type_utility,
        A.net_wm_window_type_splash, A.net_wm_window_type_dialog,
        A.net_wm_window_type_normal, A.net_number_of_desktops,
        A.net_current_desktop, A.net_desktop_names, A.net_workarea,
        A.net_frame_extents, A.net_move_resize
    };
    XChangeProperty(dpy, root, A.net_supported, XA_ATOM, 32, PropModeReplace,
                    (unsigned char *)supported, (int)(sizeof(supported) / sizeof(supported[0])));
    set_cardinal(root, A.net_number_of_desktops, XA_CARDINAL, N_WORKSPACES);
    set_cardinal(root, A.net_current_desktop, XA_CARDINAL, (unsigned long)cur_desktop);
    char names[512];
    int off = 0;
    for (int i = 0; i < N_WORKSPACES; i++)
        off += snprintf(names + off, sizeof(names) - (size_t)off, "Workspace %d", i + 1) + 1;
    XChangeProperty(dpy, root, A.net_desktop_names, A.utf8_string, 8, PropModeReplace,
                    (unsigned char *)names, off);
    unsigned long wa[4 * N_WORKSPACES];
    for (int i = 0; i < N_WORKSPACES; i++) {
        wa[i * 4 + 0] = (unsigned long)work_x; wa[i * 4 + 1] = (unsigned long)work_y;
        wa[i * 4 + 2] = (unsigned long)work_w; wa[i * 4 + 3] = (unsigned long)work_h;
    }
    XChangeProperty(dpy, root, A.net_workarea, XA_CARDINAL, 32, PropModeReplace,
                    (unsigned char *)wa, 4 * N_WORKSPACES);
}

static void setup_wm_check(void)
{
    check_win = XCreateSimpleWindow(dpy, root, -10, -10, 1, 1, 0, 0, 0);
    XSelectInput(dpy, check_win, StructureNotifyMask);
    XChangeProperty(dpy, check_win, A.net_supporting_wm_check, XA_WINDOW, 32,
                    PropModeReplace, (unsigned char *)&check_win, 1);
    XChangeProperty(dpy, check_win, A.net_wm_name, A.utf8_string, 8, PropModeReplace,
                    (unsigned char *)"ok-de-wm", (int)strlen("ok-de-wm"));
    XChangeProperty(dpy, root, A.net_supporting_wm_check, XA_WINDOW, 32,
                    PropModeReplace, (unsigned char *)&check_win, 1);
    XSetSelectionOwner(dpy, A.wm_s0, check_win, CurrentTime);
    if (XGetSelectionOwner(dpy, A.wm_s0) != check_win)
        fprintf(stderr, "ok-de-wm: warning: WM_S0 selection owner is not this WM\n");
}

static void scan_existing(void)
{
    Window r, parent, *children = NULL;
    unsigned int n = 0;
    if (XQueryTree(dpy, root, &r, &parent, &children, &n) == 0) return;
    for (unsigned int i = 0; i < n; i++) {
        Window w = children[i];
        if (w == check_win) continue;
        XWindowAttributes wa;
        if (XGetWindowAttributes(dpy, w, &wa) == 0) continue;
        if (wa.override_redirect || wa.class == InputOnly) continue;
        if (wa.map_state == IsViewable || wa.map_state == IsUnviewable)
            manage_window(w, false);
    }
    if (children) XFree(children);
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) {
            printf("Usage: ok-de-wm [-c on|off] [-d DISPLAY]\n");
            return 0;
        }
        if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) { i++; continue; }
        if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) { i++; continue; }
        if (strcmp(argv[i], "--display") == 0 && i + 1 < argc) { i++; continue; }
    }
    dpy = XOpenDisplay(NULL);
    if (!dpy) { fprintf(stderr, "ok-de-wm: cannot open display\n"); return 1; }
    scr = DefaultScreen(dpy);
    root = RootWindow(dpy, scr);
    screen_w = DisplayWidth(dpy, scr);
    screen_h = DisplayHeight(dpy, scr);
    work_x = 0; work_y = 0; work_w = screen_w; work_h = screen_h;
    XSetErrorHandler(ignore_xerror);
    init_atoms();
    gc = XCreateGC(dpy, root, 0, NULL);
    font = XLoadQueryFont(dpy, "fixed");
    if (font) XSetFont(dpy, gc, font->fid);

    if (pipe(sig_pipe) == 0) {
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = sig_handler;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGINT, &sa, NULL);
        sigaction(SIGTERM, &sa, NULL);
        sigaction(SIGHUP, &sa, NULL);
    }
    XSelectInput(dpy, root, SubstructureRedirectMask | SubstructureNotifyMask |
                 PropertyChangeMask | StructureNotifyMask | FocusChangeMask);
    setup_wm_check();
    set_root_props();
    XSync(dpy, False);
    scan_existing();
    setup_keys();
    setup_buttons();
    XSync(dpy, False);

    int xfd = ConnectionNumber(dpy);
    while (running && !sig_flag) {
        while (XPending(dpy)) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            handle_event(&ev);
        }
        if (cycle_visible && now_ms() >= cycle_until_ms) hide_cycle_overlay();
        if (XQLength(dpy) == 0) {
            struct pollfd pf[2];
            pf[0].fd = xfd; pf[0].events = POLLIN; pf[0].revents = 0;
            pf[1].fd = sig_pipe[0]; pf[1].events = POLLIN; pf[1].revents = 0;
            int timeout = 500;
            if (cycle_visible) {
                int64_t rem = cycle_until_ms - now_ms();
                if (rem < 1) rem = 1;
                if (rem < timeout) timeout = (int)rem;
            }
            int pr = poll(pf, 2, timeout);
            if (pr < 0 && errno == EINTR) continue;
            if (pf[1].revents & POLLIN) { char b; ssize_t rr = read(sig_pipe[0], &b, 1); (void)rr; running = false; break; }
            if (pr == 0) { XSync(dpy, False); continue; }
        }
    }
    while (XPending(dpy)) { XEvent ev; XNextEvent(dpy, &ev); }
    if (font) XFreeFont(dpy, font);
    XFreeGC(dpy, gc);
    XCloseDisplay(dpy);
    return 0;
}
