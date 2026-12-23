/*
 * ok-de-settingsd: minimal X11-only XSETTINGS manager.
 * Uses Xlib only. No GTK, GDK, GLib, GIO, Xfconf or D-Bus.
 */
#define _GNU_SOURCE
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xproto.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define XSETTINGS_TYPE_INTEGER 0
#define XSETTINGS_TYPE_STRING  1
#define XSETTINGS_TYPE_COLOR   2

typedef struct {
    unsigned char type;
    const char *name;   /* no leading slash */
    const char *str;
    int32_t num;
} Setting;

static const Setting settings[] = {
    { XSETTINGS_TYPE_STRING,  "Net/ThemeName",            "RedFlag-Classic", 0 },
    { XSETTINGS_TYPE_STRING,  "Net/IconThemeName",        "ok-de", 0 },
    { XSETTINGS_TYPE_STRING,  "Net/SoundThemeName",       "default", 0 },
    { XSETTINGS_TYPE_STRING,  "Gtk/FontName",             "Sans 10", 0 },
    { XSETTINGS_TYPE_STRING,  "Gtk/ColorScheme",          "", 0 },
    { XSETTINGS_TYPE_STRING,  "Xft/HintStyle",            "hintslight", 0 },
    { XSETTINGS_TYPE_STRING,  "Xft/RGBA",                 "none", 0 },
    { XSETTINGS_TYPE_STRING,  "Xft/Lcdfilter",            "lcddefault", 0 },
    { XSETTINGS_TYPE_INTEGER, "Xft/DPI",                  NULL, 96 * 1024 },
    { XSETTINGS_TYPE_INTEGER, "Xft/Antialias",            NULL, 1 },
    { XSETTINGS_TYPE_INTEGER, "Xft/Hinting",              NULL, 1 },
    { XSETTINGS_TYPE_INTEGER, "Net/CursorBlink",          NULL, 1 },
    { XSETTINGS_TYPE_INTEGER, "Net/CursorBlinkTime",      NULL, 1200 },
    { XSETTINGS_TYPE_INTEGER, "Net/EnableEventSounds",    NULL, 0 },
    { XSETTINGS_TYPE_INTEGER, "Net/EnableInputFeedbackSounds", NULL, 0 },
    { XSETTINGS_TYPE_INTEGER, "Gtk/EnableAnimations",     NULL, 1 },
    { XSETTINGS_TYPE_INTEGER, "Gtk/EnablePrimaryPaste",   NULL, 1 },
    { XSETTINGS_TYPE_INTEGER, "Gtk/ShellShowsAppMenu",    NULL, 0 },
    { XSETTINGS_TYPE_INTEGER, "Gtk/ShowInputMethodMenu",  NULL, 1 },
    { XSETTINGS_TYPE_INTEGER, "Gtk/ShowUnicodeMenu",      NULL, 1 },
    { XSETTINGS_TYPE_INTEGER, "Gtk/AutoMnemonics",        NULL, 1 },
    { XSETTINGS_TYPE_INTEGER, "Gtk/DialogsUseHeader",     NULL, 0 },
    { XSETTINGS_TYPE_INTEGER, "Gtk/RecentFilesMaxAge",    NULL, 30 },
};

static Display *dpy;
static Window root, win;
static Atom sel, xsettings_atom, targets_atom;
static unsigned char *prop_buf;
static size_t prop_len;
static volatile sig_atomic_t quit_flag;
static int sig_pipe[2] = { -1, -1 };

static void on_signal(int sig)
{
    (void)sig;
    quit_flag = 1;
    if (sig_pipe[1] >= 0) {
        char b = 1;
        ssize_t r = write(sig_pipe[1], &b, 1);
        (void)r;
    }
}

static void put_u16(unsigned char *p, uint16_t v) { memcpy(p, &v, 2); }
static void put_u32(unsigned char *p, uint32_t v) { memcpy(p, &v, 4); }

static size_t pad4(size_t n) { return (n + 3) & ~((size_t)3); }

static unsigned char *build_property(size_t *out_len)
{
    size_t cap = 4096;
    unsigned char *buf = calloc(1, cap);
    if (!buf) return NULL;
    size_t off = 12;
    uint32_t nset = 0;
    for (size_t i = 0; i < sizeof(settings) / sizeof(settings[0]); i++) {
        const Setting *s = &settings[i];
        size_t nlen = strlen(s->name);
        size_t nlen_pad = pad4(nlen);
        size_t need = 8 + nlen_pad;
        size_t vlen = 0, vlen_pad = 0;
        if (s->type == XSETTINGS_TYPE_STRING) {
            vlen = strlen(s->str);
            vlen_pad = pad4(vlen);
            need += 4 + vlen_pad;
        } else if (s->type == XSETTINGS_TYPE_COLOR) {
            need += 8;
        } else {
            need += 4;
        }
        if (off + need > cap) {
            cap = (off + need) * 2;
            unsigned char *nb = realloc(buf, cap);
            if (!nb) { free(buf); return NULL; }
            buf = nb;
            memset(buf + off, 0, cap - off);
        }
        unsigned char *p = buf + off;
        p[0] = s->type;
        p[1] = 0;
        put_u16(p + 2, (uint16_t)nlen);
        memcpy(p + 4, s->name, nlen);
        memset(p + 4 + nlen, 0, nlen_pad - nlen);
        p += 4 + nlen_pad;
        put_u32(p, (uint32_t)(i + 1)); /* last-change serial */
        p += 4;
        if (s->type == XSETTINGS_TYPE_STRING) {
            put_u32(p, (uint32_t)vlen);
            p += 4;
            memcpy(p, s->str, vlen);
            memset(p + vlen, 0, vlen_pad - vlen);
        } else if (s->type == XSETTINGS_TYPE_COLOR) {
            memset(p, 0, 8);
        } else {
            put_u32(p, (uint32_t)s->num);
        }
        off += need;
        nset++;
    }
    buf[0] = (*(const unsigned char *)&(uint32_t){1} == 1) ? 0 : 1; /* LSBFirst(0) or MSBFirst(1) */
    buf[1] = buf[2] = buf[3] = 0;
    put_u32(buf + 4, 1);       /* manager serial */
    put_u32(buf + 8, nset);
    *out_len = off;
    return buf;
}

static void set_xft_resources(void)
{
    const char *rm =
        "Xft.antialias:\t1\n"
        "Xft.hinting:\t1\n"
        "Xft.hintstyle:\thintslight\n"
        "Xft.rgba:\tnone\n"
        "Xft.lcdfilter:\tlcddefault\n"
        "Xft.dpi:\t96\n"
        "Xcursor.theme:\tok-de\n"
        "Xcursor.size:\t24\n"
        "Xcursor.theme_core:\t1\n";
    XChangeProperty(dpy, root, XA_RESOURCE_MANAGER, XA_STRING, 8, PropModeReplace,
                    (const unsigned char *)rm, (int)strlen(rm));
}

static void publish(void)
{
    XChangeProperty(dpy, win, xsettings_atom, xsettings_atom, 8, PropModeReplace,
                    prop_buf, (int)prop_len);
    XFlush(dpy);
}

static void send_selection_notify(XSelectionRequestEvent *req, Atom property)
{
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xselection.type = SelectionNotify;
    ev.xselection.display = req->display;
    ev.xselection.requestor = req->requestor;
    ev.xselection.selection = req->selection;
    ev.xselection.target = req->target;
    ev.xselection.property = property;
    ev.xselection.time = req->time;
    XSendEvent(dpy, req->requestor, False, NoEventMask, &ev);
    XFlush(dpy);
}

static void handle_selection_request(XSelectionRequestEvent *req)
{
    Atom property = req->property;
    if (property == None) property = req->target;
    if (req->target == xsettings_atom) {
        XChangeProperty(dpy, req->requestor, property, xsettings_atom, 8,
                        PropModeReplace, prop_buf, (int)prop_len);
        send_selection_notify(req, property);
    } else if (req->target == targets_atom) {
        Atom targets[2] = { xsettings_atom, targets_atom };
        XChangeProperty(dpy, req->requestor, property, XA_ATOM, 32,
                        PropModeReplace, (unsigned char *)targets, 2);
        send_selection_notify(req, property);
    } else {
        send_selection_notify(req, None);
    }
}

static int acquire_selection(void)
{
    XSetSelectionOwner(dpy, sel, win, CurrentTime);
    XFlush(dpy);
    if (XGetSelectionOwner(dpy, sel) != win) {
        fprintf(stderr, "ok-de-settingsd: failed to own _XSETTINGS_S0\n");
        return -1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    const char *display_name = NULL;
    bool print_version = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--version") == 0 || strcmp(argv[i], "-V") == 0)
            print_version = true;
        else if (strcmp(argv[i], "--display") == 0 && i + 1 < argc)
            display_name = argv[++i];
        else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc)
            display_name = argv[++i];
        else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: ok-de-settingsd [-D] [--replace] [--display DISPLAY]\n");
            return 0;
        }
    }
    if (print_version) {
        printf("ok-de-settingsd 0.1 (X11-only XSETTINGS)\n");
        return 0;
    }

    dpy = XOpenDisplay(display_name);
    if (!dpy) {
        fprintf(stderr, "ok-de-settingsd: cannot open display\n");
        return 1;
    }
    root = DefaultRootWindow(dpy);
    sel = XInternAtom(dpy, "_XSETTINGS_S0", False);
    xsettings_atom = XInternAtom(dpy, "_XSETTINGS_SETTINGS", False);
    targets_atom = XInternAtom(dpy, "TARGETS", False);

    win = XCreateSimpleWindow(dpy, root, -10, -10, 1, 1, 0, 0, 0);
    XSelectInput(dpy, win, PropertyChangeMask | StructureNotifyMask);
    prop_buf = build_property(&prop_len);
    if (!prop_buf) {
        fprintf(stderr, "ok-de-settingsd: out of memory\n");
        return 1;
    }
    if (acquire_selection() != 0) {
        free(prop_buf);
        XCloseDisplay(dpy);
        return 1;
    }
    set_xft_resources();
    publish();

    if (pipe(sig_pipe) == 0) {
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = on_signal;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGINT, &sa, NULL);
        sigaction(SIGTERM, &sa, NULL);
        sigaction(SIGHUP, &sa, NULL);
    }

    int xfd = ConnectionNumber(dpy);
    while (!quit_flag) {
        while (XPending(dpy)) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            if (ev.type == SelectionRequest) {
                handle_selection_request(&ev.xselectionrequest);
            } else if (ev.type == SelectionClear) {
                if (ev.xselectionclear.selection == sel) {
                    fprintf(stderr, "ok-de-settingsd: lost _XSETTINGS_S0 selection\n");
                    quit_flag = 1;
                }
            } else if (ev.type == DestroyNotify && ev.xdestroywindow.window == win) {
                quit_flag = 1;
            }
        }
        if (XQLength(dpy) == 0) {
            struct pollfd pf[2];
            pf[0].fd = xfd; pf[0].events = POLLIN; pf[0].revents = 0;
            pf[1].fd = sig_pipe[0]; pf[1].events = POLLIN; pf[1].revents = 0;
            int pr = poll(pf, 2, 500);
            if (pr < 0 && errno == EINTR) continue;
            if (pf[1].revents & POLLIN) { char b; ssize_t rr = read(sig_pipe[0], &b, 1); (void)rr; break; }
            if (pr == 0) XSync(dpy, False);
        }
    }
    if (XGetSelectionOwner(dpy, sel) == win)
        XSetSelectionOwner(dpy, sel, None, CurrentTime);
    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    free(prop_buf);
    return 0;
}
