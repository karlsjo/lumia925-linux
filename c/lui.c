/* lumia-ui (lui): see lui.h. */
#define _GNU_SOURCE
#include "lui.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/Xresource.h>
#include <X11/keysym.h>
#include <X11/extensions/XInput2.h>
#include <cairo-xlib.h>
#include <pango/pangocairo.h>
#include <librsvg/rsvg.h>
#include <gio/gio.h>
#include <poll.h>
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <sys/prctl.h>
#include <time.h>
#include <stdint.h>

#define SCROLL_PX_PER_CLICK 80.0     /* lumia-touchd: 120 hi-res units = one click = 80 px of finger */

static Display *dpy;
static Window win;
static Pixmap back;
static cairo_surface_t *back_surf;
static int W = 768, H = 1215, back_w, back_h;
static int xi_opcode;
static Atom A_WM_PROTOCOLS, A_WM_DELETE, A_NET_WM_NAME, A_UTF8, A_NET_WM_PID, A_NET_WM_STATE,
    A_MAX_V, A_MAX_H, A_MOTIF, A_NET_ACTIVE;
static double dpi = 96;
static PangoContext *pctx;
static void (*draw_cb)(cairo_t *, int, int);
static int (*key_cb)(unsigned long);
static void (*xevent_cb)(void *);
static void (*hscroll_cb)(double dx);   /* horizontal scrolling / swipes, px (+ = content moves left) */
static void (*scroll2d_cb)(double dx, double dy);   /* both axes (map); takes precedence */
static int need_redraw = 1, quitting, mapped;
static Time last_time;
static char app_name[64];

/* ------------------------------------------------------------------ monotonic time */
static gint64 now_ms(void) { return g_get_monotonic_time() / 1000; }

/* LUI_TIMING=1: startup timestamps on stderr (CLOCK_MONOTONIC, compare with /proc/uptime) */
static void T(const char *what) {
    static int timing = -1;
    if (timing < 0) timing = getenv("LUI_TIMING") != NULL;
    if (!timing) return;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    fprintf(stderr, "lui %ld.%03ld %s\n", (long)ts.tv_sec, ts.tv_nsec / 1000000, what);
}

/* ------------------------------------------------------------------ signals (self-pipe) */
static int sig_pipe[2] = {-1, -1};
typedef struct { int signo; lui_cb cb; void *data; } SigHandler;
static GArray *sig_handlers;

static void on_os_signal(int signo) {
    int e = errno;
    unsigned char b = signo;
    if (write(sig_pipe[1], &b, 1) < 0) {}
    errno = e;
}

static void install_signal(int signo) {
    struct sigaction sa = {0};
    sa.sa_handler = on_os_signal;
    sa.sa_flags = SA_RESTART;
    sigemptyset(&sa.sa_mask);
    sigaction(signo, &sa, NULL);
}

void lui_on_signal(int signo, lui_cb cb, void *data) {
    SigHandler h = {signo, cb, data};
    g_array_append_val(sig_handlers, h);
    install_signal(signo);
}

/* ------------------------------------------------------------------ work from other threads */
typedef struct { lui_cb cb; void *data; } Posted;
static GMutex post_lock;
static GArray *posted;

void lui_post(lui_cb cb, void *data) {
    Posted p = {cb, data};
    g_mutex_lock(&post_lock);
    g_array_append_val(posted, p);
    g_mutex_unlock(&post_lock);
    unsigned char b = 0;          /* 0 = "posted work" (no signal has number 0) */
    if (write(sig_pipe[1], &b, 1) < 0) {}
}

static void run_posted(void) {
    for (;;) {
        g_mutex_lock(&post_lock);
        if (!posted->len) { g_mutex_unlock(&post_lock); return; }
        Posted p = g_array_index(posted, Posted, 0);
        g_array_remove_index(posted, 0);
        g_mutex_unlock(&post_lock);
        p.cb(p.data);
    }
}

/* ------------------------------------------------------------------ child processes */
typedef struct { pid_t pid; void (*done)(int, void *); void *data; } Child;
static GArray *children;

pid_t lui_spawn(char *const argv[], void (*done)(int, void *), void *data) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        sigset_t s;
        sigemptyset(&s);
        sigprocmask(SIG_SETMASK, &s, NULL);
        for (int sg = 1; sg < 32; sg++) signal(sg, SIG_DFL);
        int n = open("/dev/null", O_RDWR);
        if (n >= 0) { dup2(n, 0); dup2(n, 1); dup2(n, 2); if (n > 2) close(n); }
        setsid();
        execvp(argv[0], argv);
        _exit(127);
    }
    Child c = {pid, done, data};
    g_array_append_val(children, c);
    return pid;
}

static void reap_children(void) {
    int status;
    pid_t pid;
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        for (guint i = 0; i < children->len; i++) {
            Child c = g_array_index(children, Child, i);
            if (c.pid == pid) {
                g_array_remove_index(children, i);
                if (c.done) c.done(status, c.data);
                break;
            }
        }
    }
}

/* ------------------------------------------------------------------ timers */
typedef struct { unsigned id; gint64 due; int ms; int (*cb)(void *); void *data; int dead; } Timer;
static GArray *timers;
static unsigned next_timer_id = 1;

unsigned lui_timeout_add(int ms, int (*cb)(void *), void *data) {
    Timer t = {next_timer_id++, now_ms() + ms, ms, cb, data, 0};
    g_array_append_val(timers, t);
    return t.id;
}

void lui_timeout_remove(unsigned id) {
    for (guint i = 0; i < timers->len; i++)
        if (g_array_index(timers, Timer, i).id == id) g_array_index(timers, Timer, i).dead = 1;
}

static int run_timers(void) {   /* returns ms until the next timer, -1 if none */
    gint64 t = now_ms();
    guint n = timers->len;      /* timers added by callbacks run next round */
    for (guint i = 0; i < n; i++) {
        Timer *tm = &g_array_index(timers, Timer, i);
        if (tm->dead || tm->due > t) continue;
        int (*cb)(void *) = tm->cb;
        void *data = tm->data;
        unsigned id = tm->id;
        int again = cb(data);
        tm = &g_array_index(timers, Timer, i);   /* the array may have grown */
        if (tm->id == id) {
            if (again && !tm->dead) tm->due = now_ms() + tm->ms;
            else tm->dead = 1;
        }
    }
    int wait = -1;
    t = now_ms();
    for (guint i = 0; i < timers->len;) {
        Timer *tm = &g_array_index(timers, Timer, i);
        if (tm->dead) { g_array_remove_index(timers, i); continue; }
        int w = tm->due > t ? (int)(tm->due - t) : 0;
        if (wait < 0 || w < wait) wait = w;
        i++;
    }
    return wait;
}

/* ------------------------------------------------------------------ single instance */
static char pidfile[128];

static void remove_pidfile(void) {
    FILE *f = fopen(pidfile, "r");
    if (!f) return;
    int pid = 0;
    if (fscanf(f, "%d", &pid) == 1 && pid == getpid()) unlink(pidfile);
    fclose(f);
}

int lui_single_instance(const char *name) {
    T("main");
    snprintf(pidfile, sizeof pidfile, "/tmp/%s-%d.pid", name, (int)getuid());
    FILE *f = fopen(pidfile, "r");
    if (f) {
        int pid = 0;
        if (fscanf(f, "%d", &pid) != 1) pid = 0;
        fclose(f);
        if (pid > 0 && pid != getpid()) {
            char path[64], comm[64] = "";
            snprintf(path, sizeof path, "/proc/%d/comm", pid);
            FILE *c = fopen(path, "r");
            if (c) {
                if (!fgets(comm, sizeof comm, c)) comm[0] = 0;
                fclose(c);
                g_strchomp(comm);
                /* comm is cut to 15 chars */
                if (strncmp(comm, name, 15) == 0 && kill(pid, SIGUSR1) == 0) return 1;
            }
        }
    }
    f = fopen(pidfile, "w");
    if (f) { fprintf(f, "%d\n", (int)getpid()); fclose(f); }
    atexit(remove_pidfile);
    return 0;
}

/* ------------------------------------------------------------------ drawing helpers */
void lui_color(cairo_t *cr, unsigned rgb) {
    cairo_set_source_rgb(cr, ((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0);
}

void lui_rect(cairo_t *cr, double x, double y, double w, double h, unsigned rgb) {
    lui_color(cr, rgb);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);
}

static void round_path(cairo_t *cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

void lui_round_rect(cairo_t *cr, double x, double y, double w, double h, double r, unsigned rgb) {
    lui_color(cr, rgb);
    round_path(cr, x, y, w, h, r);
    cairo_fill(cr);
}

/* ---- text */
static PangoFontDescription *font(double pt, int bold) {
    static struct { int key; PangoFontDescription *fd; } cache[32];
    static int n;
    int key = (int)(pt * 10) * 2 + !!bold;
    for (int i = 0; i < n; i++)
        if (cache[i].key == key) return cache[i].fd;
    PangoFontDescription *fd = pango_font_description_new();
    pango_font_description_set_family(fd, "Sans");
    pango_font_description_set_size(fd, (int)(pt * PANGO_SCALE));
    pango_font_description_set_weight(fd, bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
    if (n < 32) { cache[n].key = key; cache[n].fd = fd; n++; }
    return fd;
}

static PangoLayout *layout(const char *text, double pt, double w, int flags) {
    PangoLayout *l = pango_layout_new(pctx);
    pango_layout_set_font_description(l, font(pt, flags & LUI_BOLD));
    pango_layout_set_text(l, text, -1);
    if (w > 0) {
        pango_layout_set_width(l, (int)(w * PANGO_SCALE));
        if (flags & LUI_WRAP) pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
        else if (flags & LUI_ELLIPSIZE) pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
        if (flags & LUI_CENTER) pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
        else if (flags & LUI_RIGHT) pango_layout_set_alignment(l, PANGO_ALIGN_RIGHT);
    }
    if (!(flags & LUI_WRAP) && (flags & LUI_ELLIPSIZE)) pango_layout_set_single_paragraph_mode(l, TRUE);
    return l;
}

int lui_text_height(const char *text, double pt, double w, int flags) {
    PangoLayout *l = layout(text, pt, w, flags);
    int lw, lh;
    pango_layout_get_pixel_size(l, &lw, &lh);
    g_object_unref(l);
    return lh;
}

int lui_text(cairo_t *cr, double x, double y, double w, double h, const char *text, double pt, unsigned rgb, int flags) {
    if (!text) text = "";
    PangoLayout *l = layout(text, pt, w, flags);
    int lw, lh;
    pango_layout_get_pixel_size(l, &lw, &lh);
    if (flags & LUI_VCENTER) y += (h - lh) / 2;
    lui_color(cr, rgb);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
    return lh;
}

/* ---- icons */
static const char *ICON_DIRS[] = {
    "/usr/share/icons/Papirus/symbolic/status", "/usr/share/icons/Papirus/symbolic/actions",
    "/usr/share/icons/Papirus/symbolic/devices", "/usr/share/icons/Papirus/symbolic/apps",
    "/usr/share/icons/Papirus/symbolic/places", "/usr/share/icons/Papirus/symbolic/categories",
    "/usr/share/icons/Papirus/symbolic/emblems", "/usr/share/icons/Papirus/symbolic/mimetypes",
    "/usr/share/icons/Papirus/48x48/apps", "/usr/share/icons/Papirus/48x48/devices",
    "/usr/share/icons/Papirus/48x48/places", "/usr/share/icons/Papirus/48x48/status",
    "/usr/share/icons/Papirus/48x48/actions", "/usr/share/icons/Papirus/48x48/categories",
    "/usr/share/icons/Papirus/48x48/mimetypes",
    "/usr/share/icons/Adwaita/symbolic/status", "/usr/share/icons/Adwaita/symbolic/actions",
    "/usr/share/icons/Adwaita/symbolic/devices", "/usr/share/icons/Adwaita/symbolic/apps",
    "/usr/share/icons/Adwaita/symbolic/places", "/usr/share/icons/Adwaita/symbolic/ui",
    "/usr/share/icons/Adwaita/scalable/apps", "/usr/share/icons/hicolor/scalable/apps",
    "/usr/share/icons/hicolor/48x48/apps", "/usr/share/icons/hicolor/128x128/apps",
    "/usr/share/pixmaps", NULL};

static char *icon_path(const char *name) {
    static GHashTable *paths;
    if (!paths) paths = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    char *p;
    if (g_hash_table_lookup_extended(paths, name, NULL, (gpointer *)&p)) return p;
    p = NULL;
    if (name[0] == '/') {
        if (access(name, R_OK) == 0) p = g_strdup(name);
    } else {
        for (int i = 0; ICON_DIRS[i] && !p; i++) {
            static const char *ext[] = {".svg", ".png"};
            for (int e = 0; e < 2 && !p; e++) {
                char *c = g_strconcat(ICON_DIRS[i], "/", name, ext[e], NULL);
                if (access(c, R_OK) == 0) p = c;
                else g_free(c);
            }
        }
    }
    g_hash_table_insert(paths, g_strdup(name), p);
    return p;
}

int lui_icon_exists(const char *name) { return icon_path(name) != NULL; }

static cairo_surface_t *icon_surface(const char *name, int size) {
    static GHashTable *cache;
    if (!cache) cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)cairo_surface_destroy);
    char key[256];
    snprintf(key, sizeof key, "%s@%d", name, size);
    cairo_surface_t *s;
    if (g_hash_table_lookup_extended(cache, key, NULL, (gpointer *)&s)) return s;
    s = NULL;
    const char *path = icon_path(name);
    if (path) {
        s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
        cairo_t *c = cairo_create(s);
        if (g_str_has_suffix(path, ".svg")) {
            RsvgHandle *h = rsvg_handle_new_from_file(path, NULL);
            if (h) {
                RsvgRectangle vp = {0, 0, size, size};
                rsvg_handle_render_document(h, c, &vp, NULL);
                g_object_unref(h);
            }
        } else {
            cairo_surface_t *png = cairo_image_surface_create_from_png(path);
            if (cairo_surface_status(png) == CAIRO_STATUS_SUCCESS) {
                double sc = (double)size / MAX(cairo_image_surface_get_width(png), cairo_image_surface_get_height(png));
                cairo_scale(c, sc, sc);
                cairo_set_source_surface(c, png, 0, 0);
                cairo_paint(c);
            }
            cairo_surface_destroy(png);
        }
        cairo_destroy(c);
    }
    g_hash_table_insert(cache, g_strdup(key), s);
    return s;
}

int lui_icon(cairo_t *cr, const char *name, double x, double y, int size, unsigned rgb) {
    cairo_surface_t *s = icon_surface(name, size);
    if (!s) return 0;
    if (g_str_has_suffix(name, "-symbolic")) {
        lui_color(cr, rgb);
        cairo_mask_surface(cr, s, x, y);
    } else {
        cairo_set_source_surface(cr, s, x, y);
        cairo_paint(cr);
    }
    return 1;
}

/* ------------------------------------------------------------------ interaction state */
typedef struct { double x, y, w, h; lui_cb cb; void *data; lui_entry_t *entry; } Hit;
typedef struct { double x, y, w, h; lui_scroll *s; } ScrollArea;
static GArray *hits, *scroll_areas;
static double tx, ty;                        /* current translation (inside a scroll area) */
static double clip_x, clip_y, clip_w, clip_h; /* current clip, window coordinates */
static double ptr_x = -1, ptr_y = -1;        /* last pointer position */
static int button_down, press_cancelled;
static double press_x, press_y;
static lui_entry_t *focus_entry;

static int clip_rect(double *x, double *y, double *w, double *h) {
    double x1 = MAX(*x, clip_x), y1 = MAX(*y, clip_y);
    double x2 = MIN(*x + *w, clip_x + clip_w), y2 = MIN(*y + *h, clip_y + clip_h);
    if (x2 <= x1 || y2 <= y1) return 0;
    *x = x1; *y = y1; *w = x2 - x1; *h = y2 - y1;
    return 1;
}

static void add_hit(double x, double y, double w, double h, lui_cb cb, void *data, lui_entry_t *e) {
    x += tx; y += ty;
    if (!clip_rect(&x, &y, &w, &h)) return;
    Hit hit = {x, y, w, h, cb, data, e};
    g_array_append_val(hits, hit);
}

void lui_hit(double x, double y, double w, double h, lui_cb cb, void *data) { add_hit(x, y, w, h, cb, data, NULL); }

static int inside(double px, double py, double x, double y, double w, double h) {
    return px >= x && px < x + w && py >= y && py < y + h;
}

int lui_pressed(double x, double y, double w, double h) {
    if (!button_down || press_cancelled) return 0;
    x += tx; y += ty;
    if (!clip_rect(&x, &y, &w, &h)) return 0;
    return inside(press_x, press_y, x, y, w, h);
}

void lui_scroll_reset(lui_scroll *s) { s->offset = 0; }

int lui_scroll_visible(const lui_scroll *s, double y, double h) {
    return y + h > s->offset && y < s->offset + s->view;
}

void lui_scroll_begin(cairo_t *cr, lui_scroll *s, double x, double y, double w, double h) {
    s->view = h;
    ScrollArea a = {x, y, w, h, s};
    g_array_append_val(scroll_areas, a);
    cairo_save(cr);
    cairo_rectangle(cr, x, y, w, h);
    cairo_clip(cr);
    cairo_translate(cr, x, y - s->offset);
    tx = x; ty = y - s->offset;
    clip_x = x; clip_y = y; clip_w = w; clip_h = h;
}

static void clamp_scroll(lui_scroll *s) {
    double max = MAX(0, s->content - s->view);
    if (s->offset > max) s->offset = max;
    if (s->offset < 0) s->offset = 0;
}

void lui_scroll_end(cairo_t *cr, lui_scroll *s, double content_height) {
    cairo_restore(cr);
    tx = ty = 0;
    clip_x = clip_y = 0; clip_w = W; clip_h = H;
    double old = s->offset;
    s->content = content_height;
    clamp_scroll(s);
    if (s->offset != old) need_redraw = 1;
}

static void do_scroll(double dy) {
    if (button_down) press_cancelled = 1;
    ScrollArea *best = NULL;
    for (guint i = 0; i < scroll_areas->len; i++) {
        ScrollArea *a = &g_array_index(scroll_areas, ScrollArea, i);
        if (!best || inside(ptr_x, ptr_y, a->x, a->y, a->w, a->h)) best = a;
        if (inside(ptr_x, ptr_y, a->x, a->y, a->w, a->h)) break;
    }
    if (!best) return;
    double old = best->s->offset;
    best->s->offset += dy;
    clamp_scroll(best->s);
    if (best->s->offset != old) need_redraw = 1;
}

/* ---- on-screen keyboard (Onboard) */
static void osk(const char *method) {
    static GDBusConnection *bus;
    if (!bus) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!bus) return;
    g_dbus_connection_call(bus, "org.onboard.Onboard", "/org/onboard/Onboard/Keyboard",
                           "org.onboard.Onboard.Keyboard", method, NULL, NULL,
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, NULL, NULL, NULL);
    g_dbus_connection_flush(bus, NULL, NULL, NULL);
}

void lui_focus(lui_entry_t *e) {
    if (e == focus_entry) return;
    focus_entry = e;
    osk(e ? "Show" : "Hide");
    need_redraw = 1;
}

lui_entry_t *lui_focused(void) { return focus_entry; }

static void entry_tap(void *data) { lui_focus(data); }

void lui_entry(cairo_t *cr, lui_entry_t *e, double x, double y, double w, double h, double pt) {
    int focused = e == focus_entry;
    lui_round_rect(cr, x, y, w, h, 6, focused ? 0x3584e4 : 0x5a5a5a);
    lui_round_rect(cr, x + 2, y + 2, w - 4, h - 4, 5, 0x2c2c2c);
    const char *t = e->text->str;
    char *shown = NULL;
    if (e->password && !e->show) {
        glong n = g_utf8_strlen(t, -1);
        GString *d = g_string_new(NULL);
        for (glong i = 0; i < n; i++) g_string_append(d, "•");
        shown = g_string_free(d, FALSE);
        t = shown;
    }
    PangoLayout *l = layout(t, pt, 0, 0);
    int lw, lh;
    pango_layout_get_pixel_size(l, &lw, &lh);
    double avail = w - 32, sx = x + 16;
    cairo_save(cr);
    cairo_rectangle(cr, x + 4, y, w - 8, h);
    cairo_clip(cr);
    if (lw > avail - 4) sx -= lw - (avail - 4);          /* keep the end (the caret) visible */
    if (!*t && e->placeholder) {
        PangoLayout *ph = layout(e->placeholder, pt, avail, LUI_ELLIPSIZE);
        int pw_, ph_;
        pango_layout_get_pixel_size(ph, &pw_, &ph_);
        lui_color(cr, 0x808080);
        cairo_move_to(cr, x + 16, y + (h - ph_) / 2);
        pango_cairo_show_layout(cr, ph);
        g_object_unref(ph);
    }
    lui_color(cr, 0xf0f0f0);
    cairo_move_to(cr, sx, y + (h - lh) / 2);
    pango_cairo_show_layout(cr, l);
    if (focused) lui_rect(cr, sx + lw + 1, y + (h - lh) / 2, 2, lh, 0x8ab4f8);
    cairo_restore(cr);
    g_object_unref(l);
    g_free(shown);
    add_hit(x, y, w, h, entry_tap, e, e);
}

static void entry_key(lui_entry_t *e, KeySym ks) {
    GString *s = e->text;
    if (ks == XK_BackSpace) {
        if (s->len) {
            const char *p = g_utf8_find_prev_char(s->str, s->str + s->len);
            g_string_truncate(s, p ? (gsize)(p - s->str) : 0);
            if (e->changed) e->changed(e->data);
        }
        return;
    }
    if (ks == XK_Return || ks == XK_KP_Enter) {
        if (e->activate) e->activate(e->data);
        return;
    }
    gunichar u = 0;
    if ((ks >= 0x20 && ks <= 0x7e) || (ks >= 0xa0 && ks <= 0xff)) u = ks;
    else if ((ks & 0xff000000) == 0x01000000) u = ks & 0xffffff;
    else if (ks >= XK_KP_0 && ks <= XK_KP_9) u = '0' + (ks - XK_KP_0);
    if (!u) return;
    char buf[8];
    int n = g_unichar_to_utf8(u, buf);
    if (e->max_bytes && (int)s->len + n > e->max_bytes) return;
    g_string_append_len(s, buf, n);
    if (e->changed) e->changed(e->data);
}

void lui_switch(cairo_t *cr, double x, double y, int on, int sensitive, lui_cb cb, void *data) {
    double a = sensitive ? 1 : 0.5;
    cairo_save(cr);
    unsigned bg = on ? 0x3584e4 : 0x505050;
    cairo_set_source_rgba(cr, ((bg >> 16) & 255) / 255.0, ((bg >> 8) & 255) / 255.0, (bg & 255) / 255.0, a);
    round_path(cr, x, y, 96, 48, 24);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, a);
    cairo_arc(cr, on ? x + 72 : x + 24, y + 24, 21, 0, 2 * G_PI);
    cairo_fill(cr);
    cairo_restore(cr);
    if (sensitive && cb) add_hit(x - 16, y - 16, 128, 80, cb, data, NULL);
}

/* ------------------------------------------------------------------ window */
/* _NET_WM_ICON for the panel's window list, rendered from the icon theme (symbolic icons in light grey) */
void lui_set_icon(const char *name) {
    static const int sizes[] = {32, 48, 64};
    GArray *data = g_array_new(FALSE, FALSE, sizeof(unsigned long));
    for (int i = 0; i < 3; i++) {
        int sz = sizes[i];
        cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, sz, sz);
        cairo_t *c = cairo_create(s);
        int ok = lui_icon(c, name, 0, 0, sz, 0x404040);
        cairo_destroy(c);
        cairo_surface_flush(s);
        if (ok) {
            unsigned long v = sz;
            g_array_append_val(data, v);
            g_array_append_val(data, v);
            uint32_t *px = (uint32_t *)cairo_image_surface_get_data(s);
            int stride = cairo_image_surface_get_stride(s) / 4;
            for (int y = 0; y < sz; y++)
                for (int x = 0; x < sz; x++) {
                    unsigned long p = px[y * stride + x];
                    g_array_append_val(data, p);
                }
        }
        cairo_surface_destroy(s);
    }
    if (data->len)
        XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_ICON", False), XA_CARDINAL, 32, PropModeReplace,
                        (unsigned char *)data->data, data->len);
    g_array_free(data, TRUE);
}

void lui_show(void) {
    if (mapped) return;
    mapped = 1;
    XMapWindow(dpy, win);
    XFlush(dpy);
}

/* full screen over the panel, above other windows, not in the task list (before lui_show) */
void lui_set_fullscreen(void) {
    Atom st[4] = {XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False), XInternAtom(dpy, "_NET_WM_STATE_ABOVE", False),
                  XInternAtom(dpy, "_NET_WM_STATE_SKIP_TASKBAR", False), XInternAtom(dpy, "_NET_WM_STATE_SKIP_PAGER", False)};
    XChangeProperty(dpy, win, A_NET_WM_STATE, XA_ATOM, 32, PropModeReplace, (unsigned char *)st, 4);
    int scr = DefaultScreen(dpy);
    W = DisplayWidth(dpy, scr);
    H = DisplayHeight(dpy, scr);
    XMoveResizeWindow(dpy, win, 0, 0, W, H);
}

void *lui_display(void) { return dpy; }
unsigned long lui_xwindow(void) { return win; }
unsigned long lui_time(void) { return last_time; }
void lui_set_xevent_handler(void (*cb)(void *xevent)) { xevent_cb = cb; }
void lui_set_hscroll_handler(void (*cb)(double dx)) { hscroll_cb = cb; }
void lui_set_scroll_handler(void (*cb)(double dx, double dy)) { scroll2d_cb = cb; }

/* a drag of (dx, dy) px; returns 1 if the 2D handler took it */
static int scroll2d(double dx, double dy) {
    if (!scroll2d_cb || (dx == 0 && dy == 0)) return 0;
    if (button_down) press_cancelled = 1;
    scroll2d_cb(dx, dy);
    need_redraw = 1;
    return 1;
}

int lui_width(void) { return W; }
int lui_height(void) { return H; }
void lui_set_draw(void (*d)(cairo_t *, int, int)) { draw_cb = d; }
void lui_set_key_handler(int (*k)(unsigned long)) { key_cb = k; }
void lui_redraw(void) { need_redraw = 1; }
void lui_quit(void) { quitting = 1; }

void lui_present(void) {
    XMapRaised(dpy, win);
    XEvent ev = {0};
    ev.xclient.type = ClientMessage;
    ev.xclient.window = win;
    ev.xclient.message_type = A_NET_ACTIVE;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = 2;            /* from a pager: the WM does not second-guess it */
    ev.xclient.data.l[1] = CurrentTime;
    XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XFlush(dpy);
    need_redraw = 1;
}

static void read_dpi(void) {
    char *rms = XResourceManagerString(dpy);
    if (!rms) return;
    XrmInitialize();
    XrmDatabase db = XrmGetStringDatabase(rms);
    char *type;
    XrmValue v;
    if (XrmGetResource(db, "Xft.dpi", "Xft.Dpi", &type, &v) && v.addr) dpi = atof(v.addr);
    XrmDestroyDatabase(db);
    if (dpi < 50) dpi = 96;
}

int lui_init(const char *name, const char *title) {
    g_strlcpy(app_name, name, sizeof app_name);
    prctl(PR_SET_NAME, name, 0, 0, 0);
    hits = g_array_new(FALSE, FALSE, sizeof(Hit));
    scroll_areas = g_array_new(FALSE, FALSE, sizeof(ScrollArea));
    timers = g_array_new(FALSE, FALSE, sizeof(Timer));
    children = g_array_new(FALSE, FALSE, sizeof(Child));
    sig_handlers = g_array_new(FALSE, FALSE, sizeof(SigHandler));
    posted = g_array_new(FALSE, FALSE, sizeof(Posted));
    if (pipe2(sig_pipe, O_CLOEXEC | O_NONBLOCK) < 0) return -1;
    install_signal(SIGCHLD);
    install_signal(SIGTERM);
    install_signal(SIGINT);

    T("init start");
    dpy = XOpenDisplay(NULL);
    if (!dpy) { fprintf(stderr, "%s: cannot open display\n", name); return -1; }
    fcntl(ConnectionNumber(dpy), F_SETFD, FD_CLOEXEC);
    int scr = DefaultScreen(dpy);
    read_dpi();
    W = DisplayWidth(dpy, scr);
    H = DisplayHeight(dpy, scr) - 65;
    A_WM_PROTOCOLS = XInternAtom(dpy, "WM_PROTOCOLS", False);
    A_WM_DELETE = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    A_NET_WM_NAME = XInternAtom(dpy, "_NET_WM_NAME", False);
    A_UTF8 = XInternAtom(dpy, "UTF8_STRING", False);
    A_NET_WM_PID = XInternAtom(dpy, "_NET_WM_PID", False);
    A_NET_WM_STATE = XInternAtom(dpy, "_NET_WM_STATE", False);
    A_MAX_V = XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_VERT", False);
    A_MAX_H = XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
    A_MOTIF = XInternAtom(dpy, "_MOTIF_WM_HINTS", False);
    A_NET_ACTIVE = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);

    XSetWindowAttributes wa = {0};
    wa.background_pixel = 0x1e1e1e;
    wa.bit_gravity = NorthWestGravity;
    wa.event_mask = ExposureMask | StructureNotifyMask | KeyPressMask | FocusChangeMask;
    win = XCreateWindow(dpy, RootWindow(dpy, scr), 0, 65, W, H, 0, CopyFromParent, InputOutput, CopyFromParent,
                        CWBackPixel | CWBitGravity | CWEventMask, &wa);
    XClassHint ch = {(char *)name, (char *)name};
    char cls[64];
    g_strlcpy(cls, name, sizeof cls);
    cls[0] = g_ascii_toupper(cls[0]);
    ch.res_class = cls;
    XSetClassHint(dpy, win, &ch);
    XStoreName(dpy, win, title);
    XChangeProperty(dpy, win, A_NET_WM_NAME, A_UTF8, 8, PropModeReplace, (unsigned char *)title, strlen(title));
    long pid = getpid();
    XChangeProperty(dpy, win, A_NET_WM_PID, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&pid, 1);
    XSetWMProtocols(dpy, win, &A_WM_DELETE, 1);
    long motif[5] = {2, 0, 0, 0, 0};    /* flags = decorations, decorations = none */
    XChangeProperty(dpy, win, A_MOTIF, A_MOTIF, 32, PropModeReplace, (unsigned char *)motif, 5);
    Atom st[2] = {A_MAX_V, A_MAX_H};
    XChangeProperty(dpy, win, A_NET_WM_STATE, XA_ATOM, 32, PropModeReplace, (unsigned char *)st, 2);
    XWMHints wmh = {.flags = InputHint | StateHint, .input = True, .initial_state = NormalState};
    XSetWMHints(dpy, win, &wmh);

    int ev, err;
    if (XQueryExtension(dpy, "XInputExtension", &xi_opcode, &ev, &err)) {
        int maj = 2, min = 2;
        if (XIQueryVersion(dpy, &maj, &min) == Success) {
            unsigned char m[XIMaskLen(XI_LASTEVENT)] = {0};
            XISetMask(m, XI_ButtonPress);
            XISetMask(m, XI_ButtonRelease);
            XISetMask(m, XI_Motion);
            XISetMask(m, XI_Enter);
            XISetMask(m, XI_Leave);
            XIEventMask em = {XIAllMasterDevices, sizeof m, m};
            XISelectEvents(dpy, win, &em, 1);
        } else xi_opcode = 0;
    } else xi_opcode = 0;
    if (!xi_opcode) XSelectInput(dpy, win, wa.event_mask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask);

    T("window created");
    PangoFontMap *fm = pango_cairo_font_map_get_default();
    pctx = pango_font_map_create_context(fm);
    pango_cairo_context_set_resolution(pctx, dpi);
    cairo_font_options_t *fo = cairo_font_options_create();
    cairo_font_options_set_antialias(fo, CAIRO_ANTIALIAS_GRAY);
    cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_SLIGHT);
    pango_cairo_context_set_font_options(pctx, fo);
    cairo_font_options_destroy(fo);

    T("pango ready");
    return 0;      /* mapped by lui_show() / lui_run(), so apps can still set window properties */
}

static void ensure_back(void) {
    if (back && back_w == W && back_h == H) return;
    if (back_surf) cairo_surface_destroy(back_surf);
    if (back) XFreePixmap(dpy, back);
    int scr = DefaultScreen(dpy);
    back = XCreatePixmap(dpy, win, W, H, DefaultDepth(dpy, scr));
    back_surf = cairo_xlib_surface_create(dpy, back, DefaultVisual(dpy, scr), W, H);
    back_w = W; back_h = H;
}

static void do_draw(void) {
    need_redraw = 0;
    ensure_back();
    g_array_set_size(hits, 0);
    g_array_set_size(scroll_areas, 0);
    tx = ty = 0;
    clip_x = clip_y = 0; clip_w = W; clip_h = H;
    cairo_t *cr = cairo_create(back_surf);
    pango_cairo_update_context(cr, pctx);
    lui_rect(cr, 0, 0, W, H, 0x1e1e1e);
    T("frame start");
    if (draw_cb) draw_cb(cr, W, H);
    T("frame drawn");
    cairo_destroy(cr);
    cairo_surface_flush(back_surf);
    GC gc = DefaultGC(dpy, DefaultScreen(dpy));
    XCopyArea(dpy, back, win, gc, 0, 0, W, H, 0, 0);
    XFlush(dpy);
}

/* ---- XI2 smooth scrolling: valuator deltas of the source (slave) device's scroll classes */
typedef struct { int dev; int nval; struct { int number, vertical; double incr, last; int has_last; } v[4]; } ScrollDev;
static ScrollDev sdevs[8];
static int nsdevs;

static ScrollDev *scroll_dev(int id) {
    for (int i = 0; i < nsdevs; i++)
        if (sdevs[i].dev == id) return &sdevs[i];
    if (nsdevs == 8) nsdevs = 0;
    ScrollDev *d = &sdevs[nsdevs++];
    memset(d, 0, sizeof *d);
    d->dev = id;
    int n;
    XIDeviceInfo *info = XIQueryDevice(dpy, id, &n);
    if (info) {
        for (int c = 0; c < info->num_classes && d->nval < 4; c++) {
            if (info->classes[c]->type != XIScrollClass) continue;
            XIScrollClassInfo *s = (XIScrollClassInfo *)info->classes[c];
            d->v[d->nval].number = s->number;
            d->v[d->nval].vertical = s->scroll_type == XIScrollTypeVertical;
            d->v[d->nval].incr = s->increment ? s->increment : 1;
            d->nval++;
        }
        XIFreeDeviceInfo(info);
    }
    return d;
}

static void reset_scroll_valuators(void) {
    for (int i = 0; i < nsdevs; i++)
        for (int j = 0; j < sdevs[i].nval; j++) sdevs[i].v[j].has_last = 0;
}

static void xi_motion(XIDeviceEvent *e) {
    ptr_x = e->event_x;
    ptr_y = e->event_y;
    ScrollDev *d = scroll_dev(e->sourceid);
    double *val = e->valuators.values;
    for (int i = 0; i < e->valuators.mask_len * 8; i++) {
        if (!XIMaskIsSet(e->valuators.mask, i)) continue;
        double v = *val++;
        for (int j = 0; j < d->nval; j++) {
            if (d->v[j].number != i) continue;
            if (d->v[j].has_last) {
                double px = (v - d->v[j].last) / d->v[j].incr * SCROLL_PX_PER_CLICK;
                if (scroll2d(d->v[j].vertical ? 0 : px, d->v[j].vertical ? px : 0)) ;
                else if (d->v[j].vertical) do_scroll(px);
                else if (hscroll_cb && px != 0) { if (button_down) press_cancelled = 1; hscroll_cb(px); need_redraw = 1; }
            }
            d->v[j].last = v;
            d->v[j].has_last = 1;
        }
    }
}

static void pointer_press(double x, double y) {
    ptr_x = press_x = x;
    ptr_y = press_y = y;
    button_down = 1;
    press_cancelled = 0;
    need_redraw = 1;
}

static void pointer_release(double x, double y) {
    int was = button_down && !press_cancelled;
    button_down = 0;
    need_redraw = 1;
    if (!was) return;
    for (int i = (int)hits->len - 1; i >= 0; i--) {     /* topmost (drawn last) first */
        Hit h = g_array_index(hits, Hit, i);
        if (inside(press_x, press_y, h.x, h.y, h.w, h.h) && inside(x, y, h.x - 24, h.y - 24, h.w + 48, h.h + 48)) {
            if (!h.entry && focus_entry) lui_focus(NULL);   /* tapping a button ends text input */
            if (h.cb) h.cb(h.data);
            return;
        }
    }
}

static void handle_event(XEvent *ev) {
    if (ev->type == GenericEvent && xi_opcode && ev->xcookie.extension == xi_opcode && XGetEventData(dpy, &ev->xcookie)) {
        XIDeviceEvent *e = ev->xcookie.data;
        if (ev->xcookie.evtype != XI_Enter && ev->xcookie.evtype != XI_Leave) last_time = e->time;
        switch (ev->xcookie.evtype) {
        case XI_Motion: xi_motion(e); break;
        case XI_ButtonPress:
            if (e->detail == 1) pointer_press(e->event_x, e->event_y);
            else if (e->detail >= 4 && e->detail <= 7 && !(e->flags & XIPointerEmulated) &&
                     scroll2d(e->detail == 6 ? -SCROLL_PX_PER_CLICK : e->detail == 7 ? SCROLL_PX_PER_CLICK : 0,
                              e->detail == 4 ? -SCROLL_PX_PER_CLICK : e->detail == 5 ? SCROLL_PX_PER_CLICK : 0))
                ;
            else if (e->detail >= 4 && e->detail <= 5 && !(e->flags & XIPointerEmulated))
                do_scroll(e->detail == 4 ? -SCROLL_PX_PER_CLICK : SCROLL_PX_PER_CLICK);
            else if (e->detail >= 6 && e->detail <= 7 && !(e->flags & XIPointerEmulated) && hscroll_cb) {
                hscroll_cb(e->detail == 6 ? -SCROLL_PX_PER_CLICK : SCROLL_PX_PER_CLICK);
                need_redraw = 1;
            }
            break;
        case XI_ButtonRelease:
            if (e->detail == 1) pointer_release(e->event_x, e->event_y);
            break;
        case XI_Enter:
        case XI_Leave: reset_scroll_valuators(); break;
        }
        XFreeEventData(dpy, &ev->xcookie);
        return;
    }
    if (xevent_cb) xevent_cb(ev);
    switch (ev->type) {
    case Expose:
        if (ev->xexpose.count == 0) {
            if (back && back_w == W && back_h == H) {
                XCopyArea(dpy, back, win, DefaultGC(dpy, DefaultScreen(dpy)), 0, 0, W, H, 0, 0);
            } else need_redraw = 1;
        }
        break;
    case ConfigureNotify:
        if (ev->xconfigure.width != W || ev->xconfigure.height != H) {
            W = ev->xconfigure.width;
            H = ev->xconfigure.height;
            need_redraw = 1;
        }
        break;
    case ButtonPress:
        if (ev->xbutton.button == 1) pointer_press(ev->xbutton.x, ev->xbutton.y);
        else if (ev->xbutton.button == 4) do_scroll(-SCROLL_PX_PER_CLICK);
        else if (ev->xbutton.button == 5) do_scroll(SCROLL_PX_PER_CLICK);
        break;
    case ButtonRelease:
        if (ev->xbutton.button == 1) pointer_release(ev->xbutton.x, ev->xbutton.y);
        break;
    case KeyPress: {
        char buf[16];
        KeySym ks = 0;
        XLookupString(&ev->xkey, buf, sizeof buf, &ks, NULL);
        if (ks == XK_Escape || !focus_entry) {
            if (key_cb) key_cb(ks);
        } else {
            entry_key(focus_entry, ks);
        }
        need_redraw = 1;
        break;
    }
    case ClientMessage:
        if (ev->xclient.message_type == A_WM_PROTOCOLS && (Atom)ev->xclient.data.l[0] == A_WM_DELETE) quitting = 1;
        break;
    }
}

int lui_run(void) {
    int xfd = ConnectionNumber(dpy);
    lui_show();
    while (!quitting) {
        while (XPending(dpy) && !quitting) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            handle_event(&ev);
        }
        if (quitting) break;
        int wait = run_timers();
        if (need_redraw) {
            do_draw();
            continue;             /* drawing may have queued events or redraw requests */
        }
        if (XPending(dpy)) continue;
        struct pollfd p[2] = {{xfd, POLLIN, 0}, {sig_pipe[0], POLLIN, 0}};
        if (poll(p, 2, wait) < 0 && errno != EINTR) break;
        if (p[1].revents & POLLIN) {
            unsigned char b[32];
            ssize_t n;
            while ((n = read(sig_pipe[0], b, sizeof b)) > 0)
                for (ssize_t i = 0; i < n; i++) {
                    if (b[i] == 0) { run_posted(); continue; }
                    if (b[i] == SIGCHLD) reap_children();
                    else if (b[i] == SIGTERM || b[i] == SIGINT) quitting = 1;
                    for (guint j = 0; j < sig_handlers->len; j++) {
                        SigHandler h = g_array_index(sig_handlers, SigHandler, j);
                        if (h.signo == b[i]) h.cb(h.data);
                    }
                }
        }
    }
    if (focus_entry) osk("Hide");
    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    return 0;
}

/* ------------------------------------------------------------------ images (any thread) */
#include <gdk-pixbuf/gdk-pixbuf.h>

cairo_surface_t *lui_image_from_data(const void *data, size_t len) {
    GdkPixbufLoader *ld = gdk_pixbuf_loader_new();
    cairo_surface_t *s = NULL;
    if (gdk_pixbuf_loader_write(ld, data, len, NULL) && gdk_pixbuf_loader_close(ld, NULL)) {
        GdkPixbuf *pb = gdk_pixbuf_loader_get_pixbuf(ld);
        if (pb) {
            GdkPixbuf *o = gdk_pixbuf_apply_embedded_orientation(pb);   /* EXIF rotation from cameras */
            int w = gdk_pixbuf_get_width(o), h = gdk_pixbuf_get_height(o), n = gdk_pixbuf_get_n_channels(o);
            int alpha = gdk_pixbuf_get_has_alpha(o), rs = gdk_pixbuf_get_rowstride(o);
            const guchar *px = gdk_pixbuf_read_pixels(o);
            s = cairo_image_surface_create(alpha ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24, w, h);
            unsigned char *dst = cairo_image_surface_get_data(s);
            int ds = cairo_image_surface_get_stride(s);
            for (int y = 0; y < h; y++) {
                const guchar *p = px + y * rs;
                uint32_t *q = (uint32_t *)(dst + y * ds);
                for (int x = 0; x < w; x++, p += n) {
                    unsigned a = alpha ? p[3] : 255;
                    q[x] = a << 24 | (p[0] * a / 255) << 16 | (p[1] * a / 255) << 8 | (p[2] * a / 255);
                }
            }
            cairo_surface_mark_dirty(s);
            g_object_unref(o);
        }
    } else {
        gdk_pixbuf_loader_close(ld, NULL);
    }
    g_object_unref(ld);
    return s;
}

/* draw an image scaled to fit (never enlarged beyond 2x) and centred in the box */
void lui_image_fit(cairo_t *cr, cairo_surface_t *img, double x, double y, double w, double h) {
    double iw = cairo_image_surface_get_width(img), ih = cairo_image_surface_get_height(img);
    if (iw <= 0 || ih <= 0) return;
    double sc = MIN(w / iw, h / ih);
    if (sc > 2) sc = 2;
    cairo_save(cr);
    cairo_rectangle(cr, x, y, w, h);
    cairo_clip(cr);
    cairo_translate(cr, x + (w - iw * sc) / 2, y + (h - ih * sc) / 2);
    cairo_scale(cr, sc, sc);
    cairo_set_source_surface(cr, img, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), sc < 1 ? CAIRO_FILTER_GOOD : CAIRO_FILTER_BILINEAR);
    cairo_paint(cr);
    cairo_restore(cr);
}
