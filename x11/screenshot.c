/*
 * ok-de-screenshot: native X11 screenshot tool with region selection and PNG output.
 * No external dependencies beyond Xlib and zlib.
 */
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>

struct chan_info {
    unsigned long mask;
    int shift;
    unsigned max;
};

static struct chan_info chan_make(unsigned long mask)
{
    struct chan_info c = { mask, 0, 0 };
    if (!mask) return c;
    while ((mask & 1UL) == 0) { mask >>= 1; c.shift++; }
    unsigned bits = 0;
    while (mask & 1UL) { mask >>= 1; bits++; }
    c.max = (1u << bits) - 1u;
    return c;
}

static unsigned chan_get(unsigned long pixel, struct chan_info c)
{
    if (!c.mask || !c.max) return 0;
    unsigned v = (unsigned)((pixel & c.mask) >> c.shift);
    if (c.max == 255u) return v;
    return (unsigned)((v * 255u + c.max / 2u) / c.max);
}

static unsigned long chan_put(unsigned v, struct chan_info c)
{
    if (!c.mask || !c.max) return 0;
    unsigned q = (unsigned)((v * c.max + 127u) / 255u);
    return ((unsigned long)q << c.shift) & c.mask;
}

static void put_be32(FILE *f, uint32_t v)
{
    unsigned char b[4];
    b[0] = (unsigned char)(v >> 24);
    b[1] = (unsigned char)(v >> 16);
    b[2] = (unsigned char)(v >> 8);
    b[3] = (unsigned char)v;
    fwrite(b, 1, 4, f);
}

static void png_chunk(FILE *f, const char type[4], const unsigned char *data, uint32_t len)
{
    put_be32(f, len);
    fwrite(type, 1, 4, f);
    if (len) fwrite(data, 1, len, f);
    uLong crc = crc32(0L, Z_NULL, 0);
    crc = crc32(crc, (const Bytef *)type, 4);
    if (len) crc = crc32(crc, data, len);
    put_be32(f, (uint32_t)crc);
}

static int write_png_region(const char *path, XImage *img, int x0, int y0, int w, int h)
{
    if (!img || w <= 0 || h <= 0) return -1;
    if (x0 < 0) { w += x0; x0 = 0; }
    if (y0 < 0) { h += y0; y0 = 0; }
    if (x0 + w > (int)img->width) w = (int)img->width - x0;
    if (y0 + h > (int)img->height) h = (int)img->height - y0;
    if (w <= 0 || h <= 0) return -1;

    struct chan_info cr = chan_make(img->red_mask);
    struct chan_info cg = chan_make(img->green_mask);
    struct chan_info cb = chan_make(img->blue_mask);
    size_t rowbytes = (size_t)w * 3u + 1u;
    size_t rawlen = rowbytes * (size_t)h;
    unsigned char *raw = malloc(rawlen);
    if (!raw) return -1;
    for (int y = 0; y < h; y++) {
        unsigned char *row = raw + (size_t)y * rowbytes;
        row[0] = 0; /* no PNG filter */
        for (int x = 0; x < w; x++) {
            unsigned long p = XGetPixel(img, x0 + x, y0 + y);
            row[1 + x * 3 + 0] = (unsigned char)chan_get(p, cr);
            row[1 + x * 3 + 1] = (unsigned char)chan_get(p, cg);
            row[1 + x * 3 + 2] = (unsigned char)chan_get(p, cb);
        }
    }
    uLongf zlen = compressBound((uLong)rawlen);
    unsigned char *zbuf = malloc((size_t)zlen);
    if (!zbuf) { free(raw); return -1; }
    if (compress2(zbuf, &zlen, raw, (uLong)rawlen, Z_BEST_SPEED) != Z_OK) {
        free(raw); free(zbuf); return -1;
    }
    FILE *f = fopen(path, "wb");
    if (!f) { free(raw); free(zbuf); return -1; }
    static const unsigned char sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    fwrite(sig, 1, 8, f);
    unsigned char ihdr[13];
    ihdr[0] = (unsigned char)((unsigned)w >> 24); ihdr[1] = (unsigned char)((unsigned)w >> 16);
    ihdr[2] = (unsigned char)((unsigned)w >> 8); ihdr[3] = (unsigned char)w;
    ihdr[4] = (unsigned char)((unsigned)h >> 24); ihdr[5] = (unsigned char)((unsigned)h >> 16);
    ihdr[6] = (unsigned char)((unsigned)h >> 8); ihdr[7] = (unsigned char)h;
    ihdr[8] = 8;  /* bit depth */
    ihdr[9] = 2;  /* RGB */
    ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    png_chunk(f, "IHDR", ihdr, 13);
    png_chunk(f, "IDAT", zbuf, (uint32_t)zlen);
    png_chunk(f, "IEND", NULL, 0);
    int bad = ferror(f);
    fclose(f);
    free(raw);
    free(zbuf);
    chmod(path, 0644);
    return bad ? -1 : 0;
}

static char *make_default_path(void)
{
    const char *home = getenv("HOME");
    if (!home || !*home) home = ".";
    char dir[1024];
    snprintf(dir, sizeof(dir), "%s/Pictures", home);
    if (access(dir, F_OK) != 0) mkdir(dir, 0755);
    if (access(dir, W_OK) != 0) {
        snprintf(dir, sizeof(dir), "%s/Downloads", home);
        if (access(dir, W_OK) != 0) snprintf(dir, sizeof(dir), "%s", home);
    }
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    char base[1200];
    snprintf(base, sizeof(base), "%s/ok-de-screenshot-%04d%02d%02d-%02d%02d%02d",
             dir, tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
             tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    char *out = malloc(1400);
    if (!out) return NULL;
    snprintf(out, 1400, "%s.png", base);
    for (int i = 1; i < 1000 && access(out, F_OK) == 0; i++)
        snprintf(out, 1400, "%s-%d.png", base, i);
    return out;
}

static void show_toast(Display *dpy, int screen, const char *msg)
{
    int sw = DisplayWidth(dpy, screen), sh = DisplayHeight(dpy, screen);
    int len = (int)strlen(msg);
    int w = len * 7 + 28;
    if (w < 360) w = 360;
    if (w > sw - 40) w = sw - 40;
    int x = (sw - w) / 2;
    int y = sh - 58;
    if (y < 10) y = 10;
    XSetWindowAttributes a;
    memset(&a, 0, sizeof(a));
    a.override_redirect = True;
    a.background_pixel = 0x1f4f86;
    a.event_mask = ExposureMask | ButtonPressMask;
    Window t = XCreateWindow(dpy, DefaultRootWindow(dpy), x, y, (unsigned)w, 34, 0,
                             CopyFromParent, InputOutput, CopyFromParent,
                             CWOverrideRedirect | CWBackPixel | CWEventMask, &a);
    if (!t) return;
    XStoreName(dpy, t, "ok-de-screenshot");
    XMapRaised(dpy, t);
    GC gc = XCreateGC(dpy, t, 0, NULL);
    XFontStruct *font = XLoadQueryFont(dpy, "fixed");
    if (font) XSetFont(dpy, gc, font->fid);
    XSetForeground(dpy, gc, 0xffffff);
    XDrawString(dpy, t, gc, 12, 22, msg, (int)strlen(msg));
    XFlush(dpy);
    int fd = ConnectionNumber(dpy);
    long deadline = (long)time(NULL) * 1000L + 1800L;
    while (1) {
        long nowms = (long)time(NULL) * 1000L;
        if (nowms >= deadline) break;
        while (XPending(dpy)) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            if (ev.type == Expose)
                XDrawString(dpy, t, gc, 12, 22, msg, (int)strlen(msg));
            else if (ev.type == ButtonPress) { deadline = 0; break; }
            XFlush(dpy);
        }
        struct pollfd pfd = { fd, POLLIN, 0 };
        poll(&pfd, 1, 120);
    }
    if (font) XFreeFont(dpy, font);
    XFreeGC(dpy, gc);
    XDestroyWindow(dpy, t);
    XFlush(dpy);
}

static void draw_overlay(Display *dpy, Window win, Pixmap pm, XImage *shot, GC gc,
                         XFontStruct *font, int w, int h,
                         int have_rect, int rx, int ry, int rw, int rh)
{
    XCopyArea(dpy, pm, win, gc, 0, 0, (unsigned)w, (unsigned)h, 0, 0);
    if (have_rect && rw > 1 && rh > 1) {
        XPutImage(dpy, win, gc, shot, rx, ry, rx, ry, (unsigned)rw, (unsigned)rh);
        XSetForeground(dpy, gc, 0xffffff);
        XDrawRectangle(dpy, win, gc, rx, ry, (unsigned)(rw - 1), (unsigned)(rh - 1));
        XSetForeground(dpy, gc, 0x1f4f86);
        XDrawRectangle(dpy, win, gc, rx - 1, ry - 1, (unsigned)(rw + 1), (unsigned)(rh + 1));
        if (font) {
            char dims[64];
            snprintf(dims, sizeof(dims), "%d x %d", rw, rh);
            int tx = rx + 6, ty = ry - 8;
            if (ty < 14) ty = ry + 18;
            int tw = (int)strlen(dims) * 7;
            if (tx + tw > w - 4) tx = w - tw - 8;
            if (tx < 4) tx = 4;
            XSetForeground(dpy, gc, 0x000000);
            XFillRectangle(dpy, win, gc, tx - 4, ty - 13, (unsigned)tw + 8, 18);
            XSetForeground(dpy, gc, 0xffffff);
            XDrawString(dpy, win, gc, tx, ty, dims, (int)strlen(dims));
        }
    }
    XFlush(dpy);
}

static XImage *grab_screen(Display *dpy, int *w_out, int *h_out)
{
    int screen = DefaultScreen(dpy);
    int w = DisplayWidth(dpy, screen), h = DisplayHeight(dpy, screen);
    XImage *img = XGetImage(dpy, DefaultRootWindow(dpy), 0, 0, (unsigned)w, (unsigned)h,
                            AllPlanes, ZPixmap);
    if (!img) return NULL;
    *w_out = w; *h_out = h;
    return img;
}

static int capture_full(Display *dpy, const char *out_opt, int delay_sec)
{
    if (delay_sec > 0) sleep((unsigned)delay_sec);
    int w = 0, h = 0;
    XImage *img = grab_screen(dpy, &w, &h);
    if (!img) { fprintf(stderr, "ok-de-screenshot: XGetImage failed\n"); return 1; }
    char *path = out_opt ? strdup(out_opt) : make_default_path();
    if (!path) { XDestroyImage(img); return 1; }
    int rc = write_png_region(path, img, 0, 0, w, h);
    XDestroyImage(img);
    if (rc != 0) {
        fprintf(stderr, "ok-de-screenshot: failed to write %s: %s\n", path, strerror(errno));
        free(path);
        return 1;
    }
    printf("%s\n", path);
    fflush(stdout);
    char msg[512];
    snprintf(msg, sizeof(msg), "Saved: %s", path);
    show_toast(dpy, DefaultScreen(dpy), msg);
    free(path);
    return 0;
}

static int capture_region(Display *dpy, const char *out_opt, int delay_sec, int geometry_only)
{
    int screen = DefaultScreen(dpy);
    Window root = DefaultRootWindow(dpy);
    int depth = DefaultDepth(dpy, screen);
    int w = DisplayWidth(dpy, screen), h = DisplayHeight(dpy, screen);
    if (delay_sec > 0) sleep((unsigned)delay_sec);

    XImage *shot = grab_screen(dpy, &w, &h);
    if (!shot) { fprintf(stderr, "ok-de-screenshot: XGetImage failed\n"); return 1; }

    struct chan_info cr = chan_make(shot->red_mask);
    struct chan_info cg = chan_make(shot->green_mask);
    struct chan_info cb = chan_make(shot->blue_mask);
    XImage *dim = XCreateImage(dpy, DefaultVisual(dpy, screen), (unsigned)depth,
                               ZPixmap, 0, NULL, (unsigned)w, (unsigned)h, 32, 0);
    if (!dim) { XDestroyImage(shot); return 1; }
    size_t dsize = (size_t)shot->bytes_per_line * (size_t)h;
    dim->data = malloc(dsize);
    if (!dim->data) { XDestroyImage(shot); XFree(dim); return 1; }
    dim->bytes_per_line = shot->bytes_per_line;
    memcpy(dim->data, shot->data, dsize);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            unsigned long p = XGetPixel(dim, x, y);
            unsigned r = chan_get(p, cr) * 45 / 100;
            unsigned g = chan_get(p, cg) * 45 / 100;
            unsigned b = chan_get(p, cb) * 45 / 100;
            unsigned long q = chan_put(r, cr) | chan_put(g, cg) | chan_put(b, cb);
            XPutPixel(dim, x, y, q);
        }
    }

    XSetWindowAttributes a;
    memset(&a, 0, sizeof(a));
    a.override_redirect = True;
    a.background_pixel = BlackPixel(dpy, screen);
    a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask |
                   PointerMotionMask | KeyPressMask;
    Window win = XCreateWindow(dpy, root, 0, 0, (unsigned)w, (unsigned)h, 0,
                               depth, InputOutput, DefaultVisual(dpy, screen),
                               CWOverrideRedirect | CWBackPixel | CWEventMask, &a);
    if (!win) { XDestroyImage(dim); XDestroyImage(shot); return 1; }
    XStoreName(dpy, win, "ok-de-screenshot");
    GC gc = XCreateGC(dpy, win, 0, NULL);
    Pixmap pm = XCreatePixmap(dpy, win, (unsigned)w, (unsigned)h, (unsigned)depth);
    XPutImage(dpy, pm, gc, dim, 0, 0, 0, 0, (unsigned)w, (unsigned)h);
    XImage *dim_done = dim;
    XDestroyImage(dim_done);

    XFontStruct *font = XLoadQueryFont(dpy, "fixed");
    if (font) XSetFont(dpy, gc, font->fid);
    Cursor cur = XCreateFontCursor(dpy, XC_crosshair);
    XDefineCursor(dpy, win, cur);
    XMapRaised(dpy, win);
    XGrabPointer(dpy, win, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                 GrabModeAsync, GrabModeAsync, win, cur, CurrentTime);
    XGrabKeyboard(dpy, win, False, GrabModeAsync, GrabModeAsync, CurrentTime);

    int selecting = 0, sx = 0, sy = 0, ex = 0, ey = 0;
    int have_rect = 0, rx = 0, ry = 0, rw = 0, rh = 0;
    int result = 2;
    char *saved_path = NULL;

    while (1) {
        XEvent ev;
        XNextEvent(dpy, &ev);
        if (ev.type == Expose) {
            draw_overlay(dpy, win, pm, shot, gc, font, w, h,
                         have_rect, rx, ry, rw, rh);
        } else if (ev.type == ButtonPress && ev.xbutton.button == Button1) {
            selecting = 1;
            sx = ex = ev.xbutton.x;
            sy = ey = ev.xbutton.y;
            have_rect = 1;
            rx = sx; ry = sy; rw = 1; rh = 1;
            draw_overlay(dpy, win, pm, shot, gc, font, w, h,
                         have_rect, rx, ry, rw, rh);
        } else if (ev.type == MotionNotify && selecting) {
            ex = ev.xmotion.x; ey = ev.xmotion.y;
            if (ex < 0) ex = 0;
            if (ex >= w) ex = w - 1;
            if (ey < 0) ey = 0;
            if (ey >= h) ey = h - 1;
            rx = sx < ex ? sx : ex;
            ry = sy < ey ? sy : ey;
            rw = (sx < ex ? ex - sx : sx - ex) + 1;
            rh = (sy < ey ? ey - sy : sy - ey) + 1;
            draw_overlay(dpy, win, pm, shot, gc, font, w, h,
                         have_rect, rx, ry, rw, rh);
        } else if (ev.type == ButtonRelease && ev.xbutton.button == Button1 && selecting) {
            selecting = 0;
            ex = ev.xbutton.x; ey = ev.xbutton.y;
            rx = sx < ex ? sx : ex;
            ry = sy < ey ? sy : ey;
            rw = (sx < ex ? ex - sx : sx - ex) + 1;
            rh = (sy < ey ? ey - sy : sy - ey) + 1;
            if (rw >= 2 && rh >= 2 && rx < w && ry < h) {
                if (rx + rw > w) rw = w - rx;
                if (ry + rh > h) rh = h - ry;
                if (geometry_only) {
                    printf("%d %d %d %d\n", rx, ry, rw, rh);
                    fflush(stdout);
                    result = 0;
                    break;
                }
                saved_path = out_opt ? strdup(out_opt) : make_default_path();
                if (saved_path && write_png_region(saved_path, shot, rx, ry, rw, rh) == 0) {
                    result = 0;
                    printf("%s\n", saved_path);
                    fflush(stdout);
                } else {
                    result = 1;
                    fprintf(stderr, "ok-de-screenshot: failed to write PNG\n");
                }
                break;
            }
            have_rect = 0;
            draw_overlay(dpy, win, pm, shot, gc, font, w, h,
                         have_rect, rx, ry, rw, rh);
        } else if (ev.type == KeyPress) {
            KeySym ks = XLookupKeysym(&ev.xkey, 0);
            if (ks == XK_Escape || ks == XK_q) { result = 2; break; }
            if (ks == XK_Return || ks == XK_KP_Enter || ks == XK_space) {
                if (geometry_only) {
                    printf("0 0 %d %d\n", w, h);
                    fflush(stdout);
                    result = 0;
                    break;
                }
                saved_path = out_opt ? strdup(out_opt) : make_default_path();
                if (saved_path && write_png_region(saved_path, shot, 0, 0, w, h) == 0) {
                    result = 0;
                    printf("%s\n", saved_path);
                    fflush(stdout);
                } else {
                    result = 1;
                    fprintf(stderr, "ok-de-screenshot: failed to write PNG\n");
                }
                break;
            }
        }
    }

    XUngrabPointer(dpy, CurrentTime);
    XUngrabKeyboard(dpy, CurrentTime);
    XDestroyWindow(dpy, win);
    XFreePixmap(dpy, pm);
    if (font) XFreeFont(dpy, font);
    XFreeCursor(dpy, cur);
    XFreeGC(dpy, gc);
    XDestroyImage(shot);
    XFlush(dpy);

    if (result == 0 && saved_path) {
        char msg[512];
        snprintf(msg, sizeof(msg), "Saved: %s", saved_path);
        show_toast(dpy, screen, msg);
    }
    free(saved_path);
    return result;
}

int main(int argc, char **argv)
{
    int full = 0, delay = 0, geometry_only = 0;
    const char *out = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--full") == 0 || strcmp(argv[i], "-f") == 0) full = 1;
        else if (strcmp(argv[i], "--geometry") == 0) geometry_only = 1;
        else if ((strcmp(argv[i], "--delay") == 0 || strcmp(argv[i], "-d") == 0) && i + 1 < argc)
            delay = atoi(argv[++i]);
        else if ((strcmp(argv[i], "--output") == 0 || strcmp(argv[i], "-o") == 0) && i + 1 < argc)
            out = argv[++i];
        else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: ok-de-screenshot [--full] [--delay SEC] [--output FILE]\n"
                   "       ok-de-screenshot --geometry   (select a region, print: x y w h)\n");
            return 0;
        }
    }
    if (delay < 0) delay = 0;
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) {
        fprintf(stderr, "ok-de-screenshot: cannot open X display\n");
        return 1;
    }
    if (geometry_only) full = 0;
    int rc = full ? capture_full(dpy, out, delay) : capture_region(dpy, out, delay, geometry_only);
    XCloseDisplay(dpy);
    return rc;
}
