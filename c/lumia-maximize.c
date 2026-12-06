/* Lumia 925: maximize every new normal application window, like on a phone (/usr/local/bin/lumia-maximize).
 * xfwm4 has no such option. Started by XFCE autostart (~/.config/autostart/lumia-maximize.desktop).
 * C + plain Xlib/EWMH port of the Python + Wnck version (which held 50 MB of RAM for this).
 *
 * Only NORMAL, non-transient windows are maximized: dialogs, Onboard, the panel and the desktop are left
 * alone. Fit to screen: every other managed window (dialogs, transient and utility windows) that is wider
 * or taller than the work area, or sticks out of it, is shrunk and moved inside it (Firefox's "Close
 * Firefox" dialog came up 1193 px wide on the 768 px screen). Windows whose minimum size is too large get
 * MAX_FITS attempts, then are left alone. */
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <poll.h>
#include <time.h>

#define MAX_FITS 5
#define FIT_DELAY_MS 150
#define MAXWIN 256

static const char *SKIP[] = {"onboard", "xfce4-panel", "xfdesktop", "xfce4-notifyd", "wrapper-2.0", NULL};

static Display *dpy;
static Window root;
static Atom A_CLIENT_LIST, A_TYPE, A_STATE, A_MAX_V, A_MAX_H, A_FULLSCREEN, A_HIDDEN, A_WORKAREA,
    A_FRAME_EXTENTS, A_MOVERESIZE, T_NORMAL, T_DIALOG, T_UTILITY, T_SPLASH;

static struct { Window w; int fits; long long fit_at; int seen; } wins[MAXWIN];
static int nwins;

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

static int x_error(Display *d, XErrorEvent *e) { return 0; }   /* windows vanish while we look at them */

static unsigned char *prop(Window w, Atom a, Atom type, unsigned long *n) {
    Atom rt;
    int rf;
    unsigned long after;
    unsigned char *data = NULL;
    *n = 0;
    if (XGetWindowProperty(dpy, w, a, 0, 4096, False, type, &rt, &rf, n, &after, &data) != Success || !data) {
        *n = 0;
        return NULL;
    }
    return data;
}

static Atom window_type(Window w) {
    unsigned long n;
    Atom *t = (Atom *)prop(w, A_TYPE, XA_ATOM, &n);
    Atom r = n ? t[0] : T_NORMAL;
    if (t) XFree(t);
    return r;
}

static int has_state(Window w, Atom s) {
    unsigned long n;
    Atom *a = (Atom *)prop(w, A_STATE, XA_ATOM, &n);
    int r = 0;
    for (unsigned long i = 0; i < n; i++)
        if (a[i] == s) r = 1;
    if (a) XFree(a);
    return r;
}

static int skipped(Window w) {
    XClassHint ch = {0};
    int r = 0;
    if (XGetClassHint(dpy, w, &ch)) {
        for (int i = 0; SKIP[i] && ch.res_name; i++)
            if (!strcasecmp(ch.res_name, SKIP[i])) r = 1;
        if (ch.res_name) XFree(ch.res_name);
        if (ch.res_class) XFree(ch.res_class);
    }
    return r;
}

static void client_message(Window w, Atom type, long l0, long l1, long l2, long l3, long l4) {
    XEvent ev = {0};
    ev.xclient.type = ClientMessage;
    ev.xclient.window = w;
    ev.xclient.message_type = type;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = l0; ev.xclient.data.l[1] = l1; ev.xclient.data.l[2] = l2;
    ev.xclient.data.l[3] = l3; ev.xclient.data.l[4] = l4;
    XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
}

static void maximize(Window w) {
    client_message(w, A_STATE, 1 /* add */, A_MAX_V, A_MAX_H, 2, 0);
    XFlush(dpy);
}

static int workarea(long *x, long *y, long *w, long *h) {
    unsigned long n;
    long *a = (long *)prop(root, A_WORKAREA, XA_CARDINAL, &n);
    if (n < 4) {
        if (a) XFree(a);
        *x = *y = 0;
        *w = DisplayWidth(dpy, DefaultScreen(dpy));
        *h = DisplayHeight(dpy, DefaultScreen(dpy));
        return 0;
    }
    *x = a[0]; *y = a[1]; *w = a[2]; *h = a[3];
    XFree(a);
    return 1;
}

static int find(Window w) {
    for (int i = 0; i < nwins; i++)
        if (wins[i].w == w) return i;
    return -1;
}

/* shrink/move w so its frame lies inside the work area */
static void fit(int idx) {
    Window w = wins[idx].w;
    Atom t = window_type(w);
    if (t != T_NORMAL && t != T_DIALOG && t != T_UTILITY && t != T_SPLASH) return;
    if (skipped(w) || (has_state(w, A_MAX_V) && has_state(w, A_MAX_H)) || has_state(w, A_FULLSCREEN) ||
        has_state(w, A_HIDDEN))
        return;
    if (wins[idx].fits >= MAX_FITS) return;
    long ax, ay, aw, ah;
    workarea(&ax, &ay, &aw, &ah);
    /* client geometry in root coordinates + decoration sizes (_NET_FRAME_EXTENTS: left right top bottom) */
    XWindowAttributes wa;
    if (!XGetWindowAttributes(dpy, w, &wa)) return;
    Window child;
    int cx, cy;
    XTranslateCoordinates(dpy, w, root, 0, 0, &cx, &cy, &child);
    long l = 0, r = 0, tp = 0, b = 0;
    unsigned long n;
    long *fe = (long *)prop(w, A_FRAME_EXTENTS, XA_CARDINAL, &n);
    if (n >= 4) { l = fe[0]; r = fe[1]; tp = fe[2]; b = fe[3]; }
    if (fe) XFree(fe);
    long cw = wa.width, ch = wa.height;
    long x = cx - l, y = cy - tp, fw = cw + l + r, fh = ch + tp + b;
    long dw = l + r, dh = tp + b;
    long nw = fw < aw ? fw : aw;
    long ncw = nw - dw, nch = ch;
    if (ncw < cw && ncw > 0)
        /* narrower -> wrapped text needs more lines; fixed-size dialogs clamp this themselves */
        nch = ch * cw / ncw;
    long nh = nch + dh < ah ? nch + dh : ah;
    nch = nh - dh;
    long nx = x < ax ? ax : x;
    if (nx > ax + aw - nw) nx = ax + aw - nw;
    long ny = y < ay ? ay : y;
    if (ny > ay + ah - nh) ny = ay + ah - nh;
    if (nx == x && ny == y && nw == fw && nh == fh) return;
    wins[idx].fits++;
    /* _NET_MOVERESIZE_WINDOW: gravity NorthWest, x/y/w/h present, source 2; x/y = frame, w/h = client */
    client_message(w, A_MOVERESIZE, NorthWestGravity | (0xf << 8) | (2 << 12), nx, ny, ncw, nch);
    XFlush(dpy);
}

static void opened(Window w) {
    if (nwins == MAXWIN) return;
    int i = nwins++;
    wins[i].w = w;
    wins[i].fits = 0;
    wins[i].fit_at = 0;
    XSelectInput(dpy, w, StructureNotifyMask | PropertyChangeMask);
    Window transient = 0;
    if (window_type(w) == T_NORMAL && !skipped(w) && !XGetTransientForHint(dpy, w, &transient)) {
        maximize(w);
        return;
    }
    wins[i].fit_at = now_ms() + FIT_DELAY_MS;
}

static void scan_clients(void) {
    unsigned long n;
    Window *list = (Window *)prop(root, A_CLIENT_LIST, XA_WINDOW, &n);
    for (int i = 0; i < nwins; i++) wins[i].seen = 0;
    for (unsigned long j = 0; j < n; j++) {
        int i = find(list[j]);
        if (i < 0) {
            opened(list[j]);
            i = find(list[j]);
        }
        if (i >= 0) wins[i].seen = 1;
    }
    if (list) XFree(list);
    for (int i = 0; i < nwins;)       /* closed windows */
        if (!wins[i].seen) wins[i] = wins[--nwins];
        else i++;
}

int main(void) {
    dpy = XOpenDisplay(NULL);
    if (!dpy) { fprintf(stderr, "lumia-maximize: cannot open display\n"); return 1; }
    XSetErrorHandler(x_error);
    root = DefaultRootWindow(dpy);
#define ATOM(v, s) v = XInternAtom(dpy, s, False)
    ATOM(A_CLIENT_LIST, "_NET_CLIENT_LIST");
    ATOM(A_TYPE, "_NET_WM_WINDOW_TYPE");
    ATOM(A_STATE, "_NET_WM_STATE");
    ATOM(A_MAX_V, "_NET_WM_STATE_MAXIMIZED_VERT");
    ATOM(A_MAX_H, "_NET_WM_STATE_MAXIMIZED_HORZ");
    ATOM(A_FULLSCREEN, "_NET_WM_STATE_FULLSCREEN");
    ATOM(A_HIDDEN, "_NET_WM_STATE_HIDDEN");
    ATOM(A_WORKAREA, "_NET_WORKAREA");
    ATOM(A_FRAME_EXTENTS, "_NET_FRAME_EXTENTS");
    ATOM(A_MOVERESIZE, "_NET_MOVERESIZE_WINDOW");
    ATOM(T_NORMAL, "_NET_WM_WINDOW_TYPE_NORMAL");
    ATOM(T_DIALOG, "_NET_WM_WINDOW_TYPE_DIALOG");
    ATOM(T_UTILITY, "_NET_WM_WINDOW_TYPE_UTILITY");
    ATOM(T_SPLASH, "_NET_WM_WINDOW_TYPE_SPLASH");
    XSelectInput(dpy, root, PropertyChangeMask);
    scan_clients();               /* windows that were already open when we started */
    int xfd = ConnectionNumber(dpy);
    for (;;) {
        while (XPending(dpy)) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            if (ev.type == PropertyNotify && ev.xproperty.window == root && ev.xproperty.atom == A_CLIENT_LIST)
                scan_clients();
            else if (ev.type == ConfigureNotify || (ev.type == PropertyNotify && ev.xproperty.atom == A_FRAME_EXTENTS)) {
                /* geometry changed: check again a little later (the WM may still be placing it) */
                int i = find(ev.type == ConfigureNotify ? ev.xconfigure.window : ev.xproperty.window);
                if (i >= 0) wins[i].fit_at = now_ms() + FIT_DELAY_MS;
            }
        }
        long long t = now_ms(), next = -1;
        for (int i = 0; i < nwins; i++) {
            if (!wins[i].fit_at) continue;
            if (wins[i].fit_at <= t) {
                wins[i].fit_at = 0;
                fit(i);
            } else if (next < 0 || wins[i].fit_at < next) next = wins[i].fit_at;
        }
        XFlush(dpy);
        if (XPending(dpy)) continue;
        struct pollfd p = {xfd, POLLIN, 0};
        poll(&p, 1, next < 0 ? -1 : (int)(next - now_ms() > 0 ? next - now_ms() : 0));
    }
}
