/* lumia-ui (lui): a tiny immediate-mode UI layer for the Lumia 925 apps.
 * Xlib + XInput2 + Cairo + Pango + librsvg, no GTK: an app window is on screen in ~0.3 s instead of
 * ~2.4 s (C + GTK3) or ~4.5 s (Python + GTK3) on the 918 MHz Krait.
 *
 * Model: the app registers one draw callback. Every frame it draws the whole window and, while
 * drawing, declares tap targets (lui_hit), scroll areas (lui_scroll_begin/end) and text fields
 * (lui_entry). Taps call the target's callback after the frame. Call lui_redraw() after changing state.
 * Input: lumia-touchd turns a tap into button 1 and a finger drag into smooth (XI2) wheel scrolling,
 * 120 units = 80 px of finger movement, so scroll areas move 1:1 with the finger. */
#ifndef LUI_H
#define LUI_H
#include <cairo.h>
#include <glib.h>
#include <sys/types.h>

typedef void (*lui_cb)(void *data);

/* ---- app lifecycle */
/* returns 1 if another instance with this name was running and has been told to come to the front
 * (SIGUSR1): the caller should exit. Call before lui_init. */
int lui_single_instance(const char *name);
int lui_init(const char *name, const char *title);   /* 0 = ok; name = WM_CLASS / process name */
void lui_set_draw(void (*draw)(cairo_t *cr, int w, int h));
void lui_set_key_handler(int (*key)(unsigned long keysym));   /* return 1 = handled */
void lui_redraw(void);
int lui_run(void);
void lui_quit(void);
void lui_present(void);          /* raise + focus the window */
void lui_set_icon(const char *icon_name);   /* window icon (panel window list) from the icon theme */
void lui_set_fullscreen(void);   /* over the panel, above, not in the task list; call before lui_show/run */
void lui_show(void);             /* map the window (lui_run does it if not done yet) */
/* raw X access for apps that talk to the window manager (EWMH) */
void *lui_display(void);         /* Display* */
unsigned long lui_xwindow(void); /* Window */
unsigned long lui_time(void);    /* server time of the last input event (for _NET_ACTIVE_WINDOW etc.) */
void lui_set_xevent_handler(void (*cb)(void *xevent));   /* every core X event (XEvent*), e.g. FocusOut */
/* horizontal scrolling (one-finger sideways swipe via lumia-touchd), px: negative = finger moved right */
void lui_set_hscroll_handler(void (*cb)(double dx));
/* all finger drags (both axes, px, + = content moves left/up), e.g. a map; replaces scroll areas and
 * the hscroll handler while set */
void lui_set_scroll_handler(void (*cb)(double dx, double dy));
void lui_on_signal(int signo, lui_cb cb, void *data);   /* e.g. SIGUSR1 = bring to front */
int lui_width(void);
int lui_height(void);

/* ---- timers / processes */
unsigned lui_timeout_add(int ms, int (*cb)(void *data), void *data);  /* cb returns 1 to repeat */
void lui_timeout_remove(unsigned id);
/* from any thread: run cb(data) in the UI thread (e.g. with the result of a network request) */
void lui_post(lui_cb cb, void *data);
/* run argv (searched in PATH); done(status) is called on exit (may be NULL). returns pid or -1 */
pid_t lui_spawn(char *const argv[], void (*done)(int status, void *data), void *data);

/* ---- drawing helpers */
void lui_color(cairo_t *cr, unsigned rgb);
void lui_rect(cairo_t *cr, double x, double y, double w, double h, unsigned rgb);
void lui_round_rect(cairo_t *cr, double x, double y, double w, double h, double r, unsigned rgb);

enum { LUI_BOLD = 1, LUI_ELLIPSIZE = 2, LUI_WRAP = 4, LUI_CENTER = 8, LUI_VCENTER = 16, LUI_RIGHT = 32 };
/* font size in points at the X server's Xft.dpi (168 on the phone), like GTK. Returns the text height.
 * With LUI_VCENTER the text is centred in [y, y+h]; otherwise h is ignored. */
int lui_text(cairo_t *cr, double x, double y, double w, double h, const char *text, double pt,
             unsigned rgb, int flags);
int lui_text_height(const char *text, double pt, double w, int flags);
/* icon from the icon theme (Papirus, Adwaita, hicolor) by name, size px; symbolic icons are drawn
 * in rgb. Returns 0 if not found. */
int lui_icon(cairo_t *cr, const char *name, double x, double y, int size, unsigned rgb);
int lui_icon_exists(const char *name);
/* decode a JPEG/PNG/... (any thread; EXIF orientation applied); NULL on error */
cairo_surface_t *lui_image_from_data(const void *data, size_t len);
/* draw img scaled to fit and centred in the box */
void lui_image_fit(cairo_t *cr, cairo_surface_t *img, double x, double y, double w, double h);

/* ---- interaction (call while drawing) */
/* tap target in the current coordinates (inside a scroll area: content coordinates) */
void lui_hit(double x, double y, double w, double h, lui_cb cb, void *data);
/* is a finger down on this rectangle right now (for the pressed highlight)? */
int lui_pressed(double x, double y, double w, double h);

typedef struct {
    double offset;        /* scrolled distance, px */
    double content;       /* content height from the last frame */
    double view;
} lui_scroll;
/* clips to the area and translates so the content starts at (x, y - offset) */
void lui_scroll_begin(cairo_t *cr, lui_scroll *s, double x, double y, double w, double h);
void lui_scroll_end(cairo_t *cr, lui_scroll *s, double content_height);
void lui_scroll_reset(lui_scroll *s);
/* inside lui_scroll_begin/end: is content rectangle [y, y+h] on screen? Draw only those rows (long lists:
 * laying out text for hundreds of hidden rows made every scroll frame slow) */
int lui_scroll_visible(const lui_scroll *s, double y, double h);

typedef struct {
    GString *text;
    int password;         /* draw dots */
    int show;             /* show the password anyway */
    int max_bytes;        /* 0 = no limit */
    lui_cb activate;      /* Enter */
    lui_cb changed;
    void *data;
    const char *placeholder;   /* grey hint while empty */
} lui_entry_t;
/* text field; tap focuses it and shows the on-screen keyboard (Onboard over D-Bus) */
void lui_entry(cairo_t *cr, lui_entry_t *e, double x, double y, double w, double h, double pt);
void lui_focus(lui_entry_t *e);   /* NULL = no field focused, hides the on-screen keyboard */
lui_entry_t *lui_focused(void);

/* on/off switch, 96 x 48 */
void lui_switch(cairo_t *cr, double x, double y, int on, int sensitive, lui_cb cb, void *data);

#endif
