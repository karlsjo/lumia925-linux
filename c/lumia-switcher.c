/* Lumia 925: full screen "recent apps" switcher (/usr/local/bin/lumia-switcher). Every open window as a
 * finger sized row (icon, program, window title): tap a row to switch to it, tap x to close it.
 * C + lumia-ui, window list straight from the window manager (EWMH: _NET_CLIENT_LIST_STACKING,
 * _NET_ACTIVE_WINDOW, _NET_CLOSE_WINDOW) instead of Python + GTK + Wnck, which took ~4.5 s to load and
 * so had to stay resident (53 MB). This one starts in well under a second, so it simply runs per use.
 * Opened by the panel launcher and the Start key (lumia-touchd); a second start (SIGUSR1 via the pid
 * file /tmp/lumia-switcher-0.pid) closes it again (toggle). "--daemon" (old autostart entry) exits. */
#define _GNU_SOURCE
#include "lui.h"
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <signal.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdint.h>

#define C_ROW 0x2c2c2c
#define C_CUR 0x283d5a
#define C_ACTIVE 0x3584e4
#define C_DANGER 0xe01b24
#define C_TXT 0xf0f0f0
#define C_SUB 0xb8b8b8
#define PT 10.0
#define PT_HEAD 13.0
#define PT_SUB 8.5
#define ICON 64
#define ROW 112
#define BTN_H 96

static Display *dpy;
static Window root;
static Atom A_CLIENT_LIST_STACKING, A_ACTIVE, A_CLOSE, A_WM_NAME, A_UTF8, A_WM_ICON, A_WM_PID, A_TYPE, A_STATE,
    A_SKIP_TASKBAR, A_HIDDEN, A_TYPE_NORMAL, A_TYPE_DIALOG, A_TYPE_UTILITY, A_DESKTOP, A_CURRENT_DESKTOP;

typedef struct {
    Window w;
    char *app, *title;
    int minimized;
    cairo_surface_t *icon;
    int closing;
} Win;

static GPtrArray *wins, *grave;
static Window active;
static lui_scroll scroll;
static gint64 shown_at;

/* ------------------------------------------------------------------ X properties */
static unsigned char *prop(Window w, Atom a, Atom type, unsigned long *n) {
    Atom rt;
    int rf;
    unsigned long after;
    unsigned char *data = NULL;
    *n = 0;
    if (XGetWindowProperty(dpy, w, a, 0, 1 << 20, False, type, &rt, &rf, n, &after, &data) != Success || !data) {
        *n = 0;
        return NULL;
    }
    return data;
}

static int has_atom(Window w, Atom list, Atom which) {
    unsigned long n;
    Atom *a = (Atom *)prop(w, list, XA_ATOM, &n);
    int r = 0;
    for (unsigned long i = 0; i < n; i++)
        if (a[i] == which) r = 1;
    if (a) XFree(a);
    return r;
}

static char *window_title(Window w) {
    unsigned long n;
    unsigned char *s = prop(w, A_WM_NAME, A_UTF8, &n);
    char *r = NULL;
    if (s) { r = g_strndup((char *)s, n); XFree(s); }
    if (!r || !*r) {
        g_free(r);
        r = NULL;
        char *name;
        if (XFetchName(dpy, w, &name) && name) {
            r = g_convert(name, -1, "UTF-8", "ISO-8859-1", NULL, NULL, NULL);
            XFree(name);
        }
    }
    return r ? r : g_strdup("");
}

/* _NET_WM_ICON: pick the size closest to ICON (prefer larger), scale to ICON */
static cairo_surface_t *window_icon(Window w) {
    unsigned long n;
    unsigned long *d = (unsigned long *)prop(w, A_WM_ICON, XA_CARDINAL, &n);
    if (!d) return NULL;
    unsigned long best = 0, best_sz = 0, i = 0;
    int found = 0;
    while (i + 2 <= n) {
        unsigned long iw = d[i], ih = d[i + 1];
        if (!iw || !ih || i + 2 + iw * ih > n) break;
        unsigned long sz = iw > ih ? iw : ih;
        int better = !found || (best_sz < ICON ? sz > best_sz : (sz >= ICON && sz < best_sz));
        if (better) { best = i; best_sz = sz; found = 1; }
        i += 2 + iw * ih;
    }
    cairo_surface_t *out = NULL;
    if (found) {
        int iw = d[best], ih = d[best + 1];
        cairo_surface_t *src = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, iw, ih);
        uint32_t *px = (uint32_t *)cairo_image_surface_get_data(src);
        int stride = cairo_image_surface_get_stride(src) / 4;
        for (int y = 0; y < ih; y++)
            for (int x = 0; x < iw; x++) {
                uint32_t p = (uint32_t)d[best + 2 + y * iw + x];
                unsigned a = p >> 24, r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
                /* cairo wants premultiplied alpha */
                px[y * stride + x] = a << 24 | (r * a / 255) << 16 | (g * a / 255) << 8 | (b * a / 255);
            }
        cairo_surface_mark_dirty(src);
        out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, ICON, ICON);
        cairo_t *c = cairo_create(out);
        double sc = (double)ICON / (iw > ih ? iw : ih);
        cairo_scale(c, sc, sc);
        cairo_set_source_surface(c, src, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(c), CAIRO_FILTER_GOOD);
        cairo_paint(c);
        cairo_destroy(c);
        cairo_surface_destroy(src);
    }
    XFree(d);
    return out;
}

static void win_free(gpointer p) {
    Win *w = p;
    g_free(w->app); g_free(w->title);
    if (w->icon) cairo_surface_destroy(w->icon);
    g_free(w);
}

static Window active_window(void) {
    unsigned long n;
    Window *a = (Window *)prop(root, A_ACTIVE, XA_WINDOW, &n);
    Window r = n ? a[0] : 0;
    if (a) XFree(a);
    return r;
}

static int x_error(Display *d, XErrorEvent *e) { return 0; }   /* windows vanish while we look at them */

static void refresh(void) {
    unsigned long n;
    Window *list = (Window *)prop(root, A_CLIENT_LIST_STACKING, XA_WINDOW, &n);
    GPtrArray *nw = g_ptr_array_new_with_free_func(win_free);
    pid_t me = getpid();
    for (long i = (long)n - 1; i >= 0; i--) {       /* most recently used (top of the stack) first */
        Window w = list[i];
        if (w == lui_xwindow()) continue;
        unsigned long m;
        unsigned long *pid = (unsigned long *)prop(w, A_WM_PID, XA_CARDINAL, &m);
        int mine = m && (pid_t)pid[0] == me;
        if (pid) XFree(pid);
        if (mine) continue;
        if (has_atom(w, A_STATE, A_SKIP_TASKBAR)) continue;
        Atom *types = (Atom *)prop(w, A_TYPE, XA_ATOM, &m);
        int ok = !m;   /* no type = normal */
        for (unsigned long t = 0; t < m; t++)
            if (types[t] == A_TYPE_NORMAL || types[t] == A_TYPE_DIALOG || types[t] == A_TYPE_UTILITY) ok = 1;
        if (types) XFree(types);
        if (!ok) continue;
        Win *x = g_new0(Win, 1);
        x->w = w;
        XClassHint ch = {0};
        if (XGetClassHint(dpy, w, &ch)) {
            x->app = g_strdup(ch.res_class ? ch.res_class : ch.res_name ? ch.res_name : "");
            if (ch.res_name) XFree(ch.res_name);
            if (ch.res_class) XFree(ch.res_class);
        } else x->app = g_strdup("");
        x->title = window_title(w);
        x->minimized = has_atom(w, A_STATE, A_HIDDEN);
        x->icon = window_icon(w);
        /* keep the "closing" mark of rows that are still there */
        for (guint j = 0; wins && j < wins->len; j++) {
            Win *o = g_ptr_array_index(wins, j);
            if (o->w == w) x->closing = o->closing;
        }
        g_ptr_array_add(nw, x);
    }
    if (list) XFree(list);
    if (wins) g_ptr_array_add(grave, wins);
    wins = nw;
    active = active_window();
    lui_redraw();
}

/* ------------------------------------------------------------------ window manager requests */
static void wm_message(Window w, Atom type, long l0, long l1, long l2) {
    XEvent ev = {0};
    ev.xclient.type = ClientMessage;
    ev.xclient.window = w;
    ev.xclient.message_type = type;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = l0;
    ev.xclient.data.l[1] = l1;
    ev.xclient.data.l[2] = l2;
    XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XFlush(dpy);
}

static void activate(Window w) {
    unsigned long n;
    unsigned long *desk = (unsigned long *)prop(w, A_DESKTOP, XA_CARDINAL, &n);
    if (n && desk[0] != 0xFFFFFFFF) wm_message(root, A_CURRENT_DESKTOP, desk[0], lui_time(), 0);
    if (desk) XFree(desk);
    wm_message(w, A_ACTIVE, 2, lui_time(), 0);       /* 2 = from a pager: no focus-stealing check */
}

static void close_window(Window w) { wm_message(w, A_CLOSE, lui_time(), 2, 0); }

static int window_exists(Window w) {
    for (guint i = 0; i < wins->len; i++)
        if (((Win *)g_ptr_array_index(wins, i))->w == w) return 1;
    return 0;
}

/* ------------------------------------------------------------------ actions */
static void on_row(void *d) {
    Win *w = d;
    activate(w->w);
    lui_quit();
}

/* a program that asks "save changes?" opens a dialog: get out of the way so it can be answered */
static int check_dialog(void *d) {
    Window w = (Window)(uintptr_t)d;
    refresh();
    if (window_exists(w)) {
        activate(w);
        lui_quit();
    }
    return 0;
}

static void on_close(void *d) {
    Win *w = d;
    w->closing = 1;            /* greyed until the program is gone */
    close_window(w->w);
    lui_timeout_add(700, check_dialog, (void *)(uintptr_t)w->w);
    lui_redraw();
}

static int after_close_all(void *d) {
    refresh();
    if (wins->len) {           /* someone asks to save: show it */
        activate(((Win *)g_ptr_array_index(wins, 0))->w);
        lui_quit();
    }
    return 0;
}

static void on_close_all(void *d) {
    for (guint i = 0; i < wins->len; i++) {
        Win *w = g_ptr_array_index(wins, i);
        w->closing = 1;
        close_window(w->w);
    }
    lui_timeout_add(1200, after_close_all, NULL);
    lui_redraw();
}

static void on_back(void *d) { lui_quit(); }
static void on_toggle(void *d) { lui_quit(); }

static int on_key(unsigned long ks) {
    if (ks == XK_Escape) { lui_quit(); return 1; }
    return 0;
}

static int lost_focus_check(void *d) {
    Window focus;
    int rev;
    XGetInputFocus(dpy, &focus, &rev);
    if (focus != lui_xwindow()) lui_quit();
    return 0;
}

static void on_xevent(void *e) {
    XEvent *ev = e;
    if (ev->type == PropertyNotify && ev->xproperty.window == root &&
        (ev->xproperty.atom == A_CLIENT_LIST_STACKING || ev->xproperty.atom == A_ACTIVE))
        refresh();
    /* another window took over (e.g. a program came to the front): close, but not in the first second */
    if (ev->type == FocusOut && ev->xfocus.window == lui_xwindow() && ev->xfocus.mode == NotifyNormal &&
        g_get_monotonic_time() - shown_at > 1000000)
        lui_timeout_add(300, lost_focus_check, NULL);
}

/* ------------------------------------------------------------------ drawing */
static void draw(cairo_t *cr, int w, int h) {
    g_ptr_array_set_size(grave, 0);
    char *head = g_strdup_printf("Öppna program (%u)", wins->len);
    lui_text(cr, 20, 0, w - 40, 76, head, PT_HEAD, C_TXT, LUI_BOLD | LUI_VCENTER | LUI_ELLIPSIZE);
    g_free(head);
    double top = 76;
    lui_scroll_begin(cr, &scroll, 0, top, w, h - top - BTN_H);
    double y = 0;
    if (!wins->len) y += 40 + lui_text(cr, 40, 40, w - 80, 0, "Inga öppna program", PT, 0x909090, 0);
    for (guint i = 0; i < wins->len; i++) {
        Win *x = g_ptr_array_index(wins, i);
        if (!lui_scroll_visible(&scroll, y, ROW)) { y += ROW + 2; continue; }   /* off screen */
        double rw = w - ROW - 2;
        int pr = !x->closing && lui_pressed(0, y, rw, ROW);
        lui_rect(cr, 0, y, rw, ROW, pr ? C_ACTIVE : x->w == active ? C_CUR : C_ROW);
        if (x->closing) cairo_push_group(cr);
        if (x->icon) {
            cairo_set_source_surface(cr, x->icon, 16, y + (ROW - ICON) / 2);
            cairo_paint(cr);
        } else lui_icon(cr, "application-x-executable", 16, y + (ROW - ICON) / 2, ICON, C_TXT);
        double tx = 16 + ICON + 18, tw = rw - tx - 16;
        const char *app = *x->app ? x->app : x->title;
        char *title = x->minimized ? g_strdup_printf("(minimerat) %s", x->title) : g_strdup(x->title);
        int two = *x->app && strcmp(x->title, x->app) != 0;
        int h1 = lui_text_height(app, PT, tw, LUI_BOLD | LUI_ELLIPSIZE);
        int h2 = two ? lui_text_height(title, PT_SUB, tw, LUI_ELLIPSIZE) : 0;
        double ty = y + (ROW - h1 - h2) / 2;
        lui_text(cr, tx, ty, tw, 0, app, PT, C_TXT, LUI_BOLD | LUI_ELLIPSIZE);
        if (two) lui_text(cr, tx, ty + h1, tw, 0, title, PT_SUB, C_SUB, LUI_ELLIPSIZE);
        g_free(title);
        if (x->closing) {
            cairo_pop_group_to_source(cr);
            cairo_paint_with_alpha(cr, 0.4);
        } else lui_hit(0, y, rw, ROW, on_row, x);
        /* close button */
        int cp = !x->closing && lui_pressed(rw + 2, y, ROW, ROW);
        lui_rect(cr, rw + 2, y, ROW, ROW, cp ? C_DANGER : C_ROW);
        lui_text(cr, rw + 2, y, ROW, ROW, "✕", 16, x->closing ? 0x707070 : C_TXT, LUI_CENTER | LUI_VCENTER);
        if (!x->closing) lui_hit(rw + 2, y, ROW, ROW, on_close, x);
        y += ROW + 2;
    }
    lui_scroll_end(cr, &scroll, y);
    /* bottom buttons */
    double bw = (w - 2) / 2.0;
    int any = wins->len > 0;
    int p1 = any && lui_pressed(0, h - BTN_H, bw, BTN_H), p2 = lui_pressed(bw + 2, h - BTN_H, bw, BTN_H);
    lui_rect(cr, 0, h - BTN_H, bw, BTN_H, p1 ? C_DANGER : C_ROW);
    lui_text(cr, 0, h - BTN_H, bw, BTN_H, "Stäng alla", PT, any ? C_TXT : 0x707070, LUI_BOLD | LUI_CENTER | LUI_VCENTER);
    if (any) lui_hit(0, h - BTN_H, bw, BTN_H, on_close_all, NULL);
    lui_rect(cr, bw + 2, h - BTN_H, bw, BTN_H, p2 ? C_ACTIVE : C_ROW);
    lui_text(cr, bw + 2, h - BTN_H, bw, BTN_H, "Tillbaka", PT, C_TXT, LUI_BOLD | LUI_CENTER | LUI_VCENTER);
    lui_hit(bw + 2, h - BTN_H, bw, BTN_H, on_back, NULL);
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "--daemon")) return 0;   /* old autostart entry: nothing to keep resident */
    if (lui_single_instance("lumia-switcher")) return 0;      /* it was open: the running one closes (toggle) */
    if (lui_init("lumia-switcher", "Öppna program")) return 1;
    dpy = lui_display();
    root = DefaultRootWindow(dpy);
    XSetErrorHandler(x_error);
#define ATOM(v, s) v = XInternAtom(dpy, s, False)
    ATOM(A_CLIENT_LIST_STACKING, "_NET_CLIENT_LIST_STACKING");
    ATOM(A_ACTIVE, "_NET_ACTIVE_WINDOW");
    ATOM(A_CLOSE, "_NET_CLOSE_WINDOW");
    ATOM(A_WM_NAME, "_NET_WM_NAME");
    ATOM(A_UTF8, "UTF8_STRING");
    ATOM(A_WM_ICON, "_NET_WM_ICON");
    ATOM(A_WM_PID, "_NET_WM_PID");
    ATOM(A_TYPE, "_NET_WM_WINDOW_TYPE");
    ATOM(A_STATE, "_NET_WM_STATE");
    ATOM(A_SKIP_TASKBAR, "_NET_WM_STATE_SKIP_TASKBAR");
    ATOM(A_HIDDEN, "_NET_WM_STATE_HIDDEN");
    ATOM(A_TYPE_NORMAL, "_NET_WM_WINDOW_TYPE_NORMAL");
    ATOM(A_TYPE_DIALOG, "_NET_WM_WINDOW_TYPE_DIALOG");
    ATOM(A_TYPE_UTILITY, "_NET_WM_WINDOW_TYPE_UTILITY");
    ATOM(A_DESKTOP, "_NET_WM_DESKTOP");
    ATOM(A_CURRENT_DESKTOP, "_NET_CURRENT_DESKTOP");
    grave = g_ptr_array_new_with_free_func((GDestroyNotify)g_ptr_array_unref);
    XSelectInput(dpy, root, PropertyChangeMask);
    lui_set_fullscreen();
    lui_set_icon("applications-all");
    lui_set_draw(draw);
    lui_set_key_handler(on_key);
    lui_set_xevent_handler(on_xevent);
    lui_on_signal(SIGUSR1, on_toggle, NULL);
    refresh();
    shown_at = g_get_monotonic_time();
    lui_run();
    return 0;
}
