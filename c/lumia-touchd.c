/* Lumia 925: touchscreen -> X pointer translator with one- and two-finger scrolling (with inertia).
 * C port of the Python + evdev version (same behaviour and device names; ~13 MB -> well under 1 MB, and no
 * interpreter between the finger and the screen).
 * One finger: tap = click, drag = scroll + fling, hold LONGPRESS then drag = pointer drag
 * (touch /etc/lumia-touch-noflingscroll for the old pointer behaviour).
 *
 * Xorg's evdev driver treats the touchscreen as a single-finger absolute pointer and never sees a second
 * finger. This daemon grabs the real device (Synaptics RMI4, multitouch type B, 10 slots) and feeds X
 * virtual uinput devices instead:
 *   one finger   -> absolute pointer + BTN_TOUCH (= button 1)
 *   two fingers  -> smooth scrolling on a second device (high-resolution wheel, SCROLL_NAME), no button
 *                   press; the content follows the fingers ("natural" scrolling, as on a phone)
 *   Back/Search capacitive keys -> passed through unchanged; Start -> app switcher (open_switcher)
 * The button press for one finger is held back for PRESS_DELAY so that a second finger landing shortly
 * after the first does not click or start a text selection.
 *
 * lumia-gui starts this before Xorg and points /dev/input/touchscreen at the virtual device (X binds the
 * device nodes at start, so a restart of this daemon needs an X restart).
 *   lumia-touchd [real-device]    (default: the event node named "Synaptics*")
 *   lumia-touchd --test [dev]     dry run: no grab, devices named "... test", log of what would happen
 *
 * Screen off (short press on the power key, lumia-powerkey): while SCREEN_OFF_FLAG exists all touches and
 * keys are swallowed (pocket protection), the key light stays off and the pointer is parked in the
 * bottom-right corner. lumia-powerkey sends SIGUSR1 after changing the flag. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define NAME "Lumia touch (lumia-touchd)"
#define SCROLL_NAME "Lumia scroll (lumia-touchd)"   /* smooth wheel device, read by libinput */
#define LEGACY_WHEEL_FLAG "/etc/lumia-touch-legacywheel"
#ifndef REL_WHEEL_HI_RES
#define REL_WHEEL_HI_RES 0x0b
#define REL_HWHEEL_HI_RES 0x0c
#endif
#define PRESS_DELAY 0.06     /* s to wait for a second finger before pressing button 1 */
#define MOVE_SLOP 12         /* px of one-finger movement that presses at once (a drag, not a 2-finger start) */
#define SCROLL_STEP 80       /* px of two-finger movement per wheel click (48 felt too fast in Firefox) */
#define ONE_FINGER_FLAG "/etc/lumia-touch-noflingscroll"   /* exists: one finger = pointer as before */
#define LONGPRESS 0.40       /* s holding still before a one-finger drag becomes a pointer drag */
#define FLING_MIN_V 250.0    /* px/s finger speed at lift-off that starts a fling */
#define FLING_STOP_V 40.0    /* px/s below which the fling stops */
#define FLING_TAU 0.40       /* s, exponential slow-down of the fling */
#define FLING_TICK 0.016     /* s between fling steps */
#define VEL_WINDOW 0.10      /* s of movement used for the lift-off speed */
static const int KEYS[] = {KEY_BACK, KEY_HOMEPAGE, KEY_SEARCH};
/* Key backlight: PM8921 LED sinks (leds-pm8058, DT leds-925.dtsi): LED_0 lights Start, LED_1 Back and
 * Search. On at any touch or key press, faded out after KEYLIGHT_TIMEOUT s without one. The old labels are
 * the fallback for a DTB from before the LEDs were named. */
static const char *KEYLIGHTS[2][2] = {
    {"/sys/class/leds/lumia:start-key/brightness", "/sys/class/leds/pm8921:led0/brightness"},
    {"/sys/class/leds/lumia:back-search-keys/brightness", "/sys/class/leds/pm8921:led1/brightness"}};
#define KEYLIGHT_ON 16       /* of 31 */
#define KEYLIGHT_TIMEOUT 3.0
#define KEYLIGHT_FADE 0.6    /* s to dim from KEYLIGHT_ON to off, one brightness step at a time */
#define SCREEN_OFF_FLAG "/run/lumia-screen-off"
/* Start (middle) key opens/closes the full screen app switcher: SIGUSR1 to the running one, else start it */
#define SWITCHER "/usr/local/bin/lumia-switcher"
static const char *SWITCHER_PIDFILES[] = {"/run/user/0/lumia-switcher.pid", "/tmp/lumia-switcher-0.pid", NULL};
#define MAXSLOTS 16

static int test_mode;

static void logf_(const char *fmt, ...) {
    char ts[32];
    time_t t = time(NULL);
    strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", localtime(&t));
    va_list ap;
    va_start(ap, fmt);
    printf("%s ", ts);
    vprintf(fmt, ap);
    printf("\n");
    fflush(stdout);
    va_end(ap);
}

static double mono(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* ------------------------------------------------------------------ app switcher */
static void open_switcher(void) {
    for (int i = 0; SWITCHER_PIDFILES[i]; i++) {
        FILE *f = fopen(SWITCHER_PIDFILES[i], "r");
        if (!f) continue;
        int pid = 0;
        if (fscanf(f, "%d", &pid) != 1) pid = 0;
        fclose(f);
        if (pid <= 0) continue;
        char path[64], buf[1024];
        snprintf(path, sizeof path, "/proc/%d/cmdline", pid);
        f = fopen(path, "r");
        if (!f) continue;
        int n = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        buf[n > 0 ? n : 0] = 0;
        for (int k = 0; k < n; k++) if (!buf[k]) buf[k] = ' ';
        if (strstr(buf, "lumia-switcher") && kill(pid, SIGUSR1) == 0) return;
    }
    /* not running: start it with the X session's environment */
    char *env[8];
    int ne = 0;
    static char vars[4][1024];
    DIR *d = opendir("/proc");
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        char path[64], comm[64] = "";
        snprintf(path, sizeof path, "/proc/%s/comm", e->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        if (!fgets(comm, sizeof comm, f)) comm[0] = 0;
        fclose(f);
        if (strcmp(comm, "xfce4-session\n")) continue;
        snprintf(path, sizeof path, "/proc/%s/environ", e->d_name);
        f = fopen(path, "r");
        if (!f) break;
        static char envbuf[65536];
        int n = fread(envbuf, 1, sizeof envbuf - 1, f);
        fclose(f);
        envbuf[n > 0 ? n : 0] = 0;
        for (char *kv = envbuf; kv < envbuf + n && ne < 4; kv += strlen(kv) + 1)
            if (!strncmp(kv, "DISPLAY=", 8) || !strncmp(kv, "XAUTHORITY=", 11) ||
                !strncmp(kv, "DBUS_SESSION_BUS_ADDRESS=", 25) || !strncmp(kv, "HOME=", 5)) {
                snprintf(vars[ne], sizeof vars[ne], "%s", kv);
                env[ne] = vars[ne];
                ne++;
            }
        break;
    }
    if (d) closedir(d);
    env[ne] = NULL;
    pid_t pid = fork();
    if (pid == 0) {
        setenv("DISPLAY", ":0", 0);
        for (int i = 0; env[i]; i++) putenv(env[i]);
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); }
        setsid();
        signal(SIGCHLD, SIG_DFL);
        signal(SIGUSR1, SIG_DFL);
        execl(SWITCHER, SWITCHER, (char *)NULL);
        _exit(127);
    }
    if (pid < 0) logf_("lumia-touchd: cannot start %s: %s", SWITCHER, strerror(errno));
}

/* ------------------------------------------------------------------ key light */
static int light_level = -1;      /* brightness last written */
static double light_until, light_next;

static void light_write(int v) {
    if (v == light_level) return;
    char s[16];
    snprintf(s, sizeof s, "%d", v);
    for (int i = 0; i < 2; i++)
        for (int k = 0; k < 2; k++) {
            FILE *f = fopen(KEYLIGHTS[i][k], "w");
            if (!f) continue;       /* try the fallback name; no LED at all: just remember the level */
            fputs(s, f);
            fclose(f);
            break;
        }
    light_level = v;
}

static void light_poke(void) {
    light_until = mono() + KEYLIGHT_TIMEOUT;
    light_write(KEYLIGHT_ON);     /* also cancels a fade in progress */
}

static double light_deadline(void) { return light_level > 0 ? fmax(light_until, light_next) : -1; }

static void light_check(void) {
    double now = mono();
    if (light_level > 0 && now >= light_until && now >= light_next) {
        light_write(light_level - 1);
        light_next = now + KEYLIGHT_FADE / KEYLIGHT_ON;
    }
}

/* ------------------------------------------------------------------ uinput */
static int ui = -1, sw = -1;      /* touch device, smooth scroll device (-1 = legacy wheel) */

static void emit(int fd, int type, int code, int value) {
    struct input_event ev = {0};
    ev.type = type;
    ev.code = code;
    ev.value = value;
    if (write(fd, &ev, sizeof ev) < 0) {}
}

static void syn(int fd) { emit(fd, EV_SYN, SYN_REPORT, 0); }

static int uinput_create(const char *name, void (*caps)(int fd, void *ud), void *ud) {
    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return -1;
    caps(fd, ud);
    struct uinput_setup us = {0};
    us.id.bustype = BUS_USB;      /* same ids as python-evdev's UInput defaults */
    us.id.vendor = 0x1;
    us.id.product = 0x1;
    us.id.version = 0x1;
    snprintf(us.name, sizeof us.name, "%s%s", name, test_mode ? " test" : "");
    if (ioctl(fd, UI_DEV_SETUP, &us) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static struct input_absinfo ax, ay;

static void touch_caps(int fd, void *ud) {
    ioctl(fd, UI_SET_EVBIT, EV_SYN);
    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ioctl(fd, UI_SET_KEYBIT, BTN_TOUCH);
    for (int i = 0; i < 3; i++) ioctl(fd, UI_SET_KEYBIT, KEYS[i]);
    ioctl(fd, UI_SET_EVBIT, EV_ABS);
    struct uinput_abs_setup a = {0};
    a.code = ABS_X;
    a.absinfo.minimum = ax.minimum;
    a.absinfo.maximum = ax.maximum;
    a.absinfo.resolution = ax.resolution;
    ioctl(fd, UI_SET_ABSBIT, ABS_X);
    ioctl(fd, UI_ABS_SETUP, &a);
    a.code = ABS_Y;
    a.absinfo.minimum = ay.minimum;
    a.absinfo.maximum = ay.maximum;
    a.absinfo.resolution = ay.resolution;
    ioctl(fd, UI_SET_ABSBIT, ABS_Y);
    ioctl(fd, UI_ABS_SETUP, &a);
    ioctl(fd, UI_SET_EVBIT, EV_REL);
    ioctl(fd, UI_SET_RELBIT, REL_WHEEL);
    ioctl(fd, UI_SET_RELBIT, REL_HWHEEL);
    ioctl(fd, UI_SET_PROPBIT, INPUT_PROP_DIRECT);
}

/* REL_X/REL_Y/BTN_LEFT are never sent; libinput only accepts a pointer-like device */
static void scroll_caps(int fd, void *ud) {
    ioctl(fd, UI_SET_EVBIT, EV_SYN);
    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ioctl(fd, UI_SET_KEYBIT, BTN_LEFT);
    ioctl(fd, UI_SET_EVBIT, EV_REL);
    int rels[] = {REL_X, REL_Y, REL_WHEEL, REL_HWHEEL, REL_WHEEL_HI_RES, REL_HWHEEL_HI_RES};
    for (int i = 0; i < 6; i++) ioctl(fd, UI_SET_RELBIT, rels[i]);
}

/* ------------------------------------------------------------------ gesture state */
enum { IDLE, PENDING, POINTER, DRAG, SCROLL };
static const char *MODE_NAME[] = {"idle", "pending", "pointer", "drag", "scroll"};
static int mode = IDLE;
static double pending_since, hold;
static int start_x, start_y;
static int pressed;
static double acc[2];              /* two-finger movement not yet turned into wheel clicks */
static int have_c;
static double last_cx, last_cy;    /* last two-finger centroid */
static int one_finger;
static int have_p, last_px, last_py;   /* last one-finger position while drag-scrolling */
static double hires[2];            /* fractional high-resolution units not sent yet (h, v) */
static int notch[2];               /* high-resolution units sent since the last classic notch (h, v) */
#define NSAMP 64
static struct { double t, x, y; } samples[NSAMP];   /* scrolling finger / centroid, for the lift-off speed */
static int nsamp;
static int flinging;
static double fling_vx, fling_vy, fling_t;
static struct { int down, x, y; } slots[MAXSLOTS];
static int cur;

static void emit_pos(int x, int y) {
    emit(ui, EV_ABS, ABS_X, x);
    emit(ui, EV_ABS, ABS_Y, y);
}

static void smooth_scroll(double dx, double dy) {
    /* d = finger movement in px; 120 high-resolution units per SCROLL_STEP px */
    static const int HR[2] = {REL_HWHEEL_HI_RES, REL_WHEEL_HI_RES}, LEG[2] = {REL_HWHEEL, REL_WHEEL}, SIGN[2] = {-1, 1};
    double d[2] = {dx, dy};
    for (int i = 0; i < 2; i++) {
        hires[i] += SIGN[i] * d[i] * 120.0 / SCROLL_STEP;
        int v = (int)hires[i];       /* truncates toward zero, like Python's int() */
        if (!v) continue;
        hires[i] -= v;
        emit(sw, EV_REL, HR[i], v);
        notch[i] += v;
        while (abs(notch[i]) >= 120) {
            int step = notch[i] > 0 ? 1 : -1;
            emit(sw, EV_REL, LEG[i], step);
            notch[i] -= step * 120;
        }
    }
    syn(sw);
}

static void press(int on) {
    if (pressed != on) {
        emit(ui, EV_KEY, BTN_TOUCH, on ? 1 : 0);
        pressed = on;
    }
}

static void sample(double x, double y) {
    double t = mono();
    if (nsamp == NSAMP) { memmove(samples, samples + 1, (NSAMP - 1) * sizeof samples[0]); nsamp--; }
    samples[nsamp].t = t; samples[nsamp].x = x; samples[nsamp].y = y;
    nsamp++;
    while (nsamp > 2 && samples[0].t < t - VEL_WINDOW) {
        memmove(samples, samples + 1, (nsamp - 1) * sizeof samples[0]);
        nsamp--;
    }
}

static void start_fling(void) {
    flinging = 0;
    if (sw < 0 || nsamp < 2) return;
    double t0 = samples[0].t, t1 = samples[nsamp - 1].t;
    if (t1 - t0 < 0.02 || mono() - t1 > 0.05) return;   /* too short, or the finger had stopped */
    double vx = (samples[nsamp - 1].x - samples[0].x) / (t1 - t0);
    double vy = (samples[nsamp - 1].y - samples[0].y) / (t1 - t0);
    if (hypot(vx, vy) >= FLING_MIN_V) {
        flinging = 1;
        fling_vx = vx; fling_vy = vy; fling_t = mono();
    }
}

static void fling_step(void) {
    double now = mono(), dt = now - fling_t;
    smooth_scroll(fling_vx * dt, fling_vy * dt);
    double k = exp(-dt / FLING_TAU);
    fling_vx *= k; fling_vy *= k;
    fling_t = now;
    if (hypot(fling_vx, fling_vy) < FLING_STOP_V) flinging = 0;
}

static void frame(void) {
    int n = 0;
    double sx = 0, sy = 0;
    int fx = 0, fy = 0;
    for (int i = 0; i < MAXSLOTS; i++)
        if (slots[i].down) { n++; sx += slots[i].x; sy += slots[i].y; fx = slots[i].x; fy = slots[i].y; }
    if (n && flinging) flinging = 0;         /* a touch stops the glide */
    int old_mode = mode;
    if (n == 0) {
        if (mode == PENDING) { press(1); syn(ui); }     /* quick tap: press and release now */
        else if (mode == DRAG || mode == SCROLL) start_fling();
        press(0);
        mode = IDLE;
        have_c = have_p = 0;
        acc[0] = acc[1] = 0;
        nsamp = 0;
    } else if (n == 1 && (mode == IDLE || mode == PENDING || mode == POINTER || mode == DRAG)) {
        int x = fx, y = fy;
        if (mode == IDLE) {
            emit_pos(x, y);                  /* the widget under the finger gets the click / scroll */
            mode = PENDING;
            pending_since = mono();
            start_x = x; start_y = y;
            nsamp = 0;
            sample(x, y);
        } else if (mode == PENDING && (abs(x - start_x) > MOVE_SLOP || abs(y - start_y) > MOVE_SLOP)) {
            if (one_finger) {
                mode = DRAG;
                have_p = 1; last_px = x; last_py = y;
                hires[0] = hires[1] = 0;
                notch[0] = notch[1] = 0;
                smooth_scroll(x - start_x, y - start_y);
                sample(x, y);
            } else {
                emit_pos(x, y);
                mode = POINTER;
                press(1);
            }
        } else if (mode == DRAG) {
            smooth_scroll(x - last_px, y - last_py);
            last_px = x; last_py = y;
            sample(x, y);
        } else if (mode == POINTER) {
            emit_pos(x, y);
        }
    } else if (n >= 2) {
        double cx = sx / n, cy = sy / n;
        if (mode != SCROLL) {
            press(0);                        /* no click/selection from the first finger */
            mode = SCROLL;
            have_c = 1; last_cx = cx; last_cy = cy;
            acc[0] = acc[1] = 0;
            hires[0] = hires[1] = 0;
            notch[0] = notch[1] = 0;
            nsamp = 0;
            if (!have_p) emit_pos((int)cx, (int)cy);   /* scroll the widget under the fingers */
            have_p = 0;
        } else {
            acc[0] += cx - last_cx;
            acc[1] += cy - last_cy;
            last_cx = cx; last_cy = cy;
            sample(cx, cy);
            /* fingers move up (dy < 0) -> content moves up -> scroll down (wheel -1) */
            if (sw >= 0) {
                smooth_scroll(acc[0], acc[1]);
                acc[0] = acc[1] = 0;
            }
            while (acc[1] >= SCROLL_STEP) { emit(ui, EV_REL, REL_WHEEL, 1); acc[1] -= SCROLL_STEP; }
            while (acc[1] <= -SCROLL_STEP) { emit(ui, EV_REL, REL_WHEEL, -1); acc[1] += SCROLL_STEP; }
            while (acc[0] >= SCROLL_STEP) { emit(ui, EV_REL, REL_HWHEEL, -1); acc[0] -= SCROLL_STEP; }
            while (acc[0] <= -SCROLL_STEP) { emit(ui, EV_REL, REL_HWHEEL, 1); acc[0] += SCROLL_STEP; }
        }
    }
    /* n == 1 after a scroll: stay in scroll mode until every finger is up */
    syn(ui);
    if (test_mode && mode != old_mode) logf_("test: %d finger(s), %s -> %s", n, MODE_NAME[old_mode], MODE_NAME[mode]);
}

/* ------------------------------------------------------------------ main */
static int wake_pipe[2];
static volatile sig_atomic_t quit_sig;

static void on_usr1(int s) {
    int e = errno;
    char b = 1;
    if (write(wake_pipe[1], &b, 1) < 0) {}
    errno = e;
}

static void on_term(int s) {
    quit_sig = 1;
    on_usr1(s);
}

static int screen_off;

static void check_screen(void) {
    int off = access(SCREEN_OFF_FLAG, F_OK) == 0;
    if (off && !screen_off) {
        press(0);
        flinging = 0;
        mode = IDLE;
        have_c = 0;
        emit_pos(ax.maximum, ay.maximum);   /* park the (software) cursor in the corner */
        syn(ui);
        light_write(0);
    }
    if (off != screen_off) logf_("screen %s", off ? "off: input blocked" : "on");
    screen_off = off;
}

#define BITS_LONG (sizeof(long) * 8)
static int open_real(const char *arg) {
    if (arg) return open(arg, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    DIR *d = opendir("/dev/input");
    struct dirent *e;
    int fd = -1;
    while (d && fd < 0 && (e = readdir(d))) {
        if (strncmp(e->d_name, "event", 5)) continue;
        char path[300], name[256] = "";
        snprintf(path, sizeof path, "/dev/input/%s", e->d_name);
        int f = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (f < 0) continue;
        ioctl(f, EVIOCGNAME(sizeof name), name);
        if (!strncmp(name, "Synaptics", 9)) fd = f;
        else close(f);
    }
    if (d) closedir(d);
    return fd;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    const char *dev = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--test")) test_mode = 1;
        else dev = argv[i];
    }
    int real = open_real(dev);
    if (real < 0) {
        fprintf(stderr, "lumia-touchd: no Synaptics touchscreen found\n");
        return 1;
    }
    ioctl(real, EVIOCGABS(ABS_MT_POSITION_X), &ax);
    ioctl(real, EVIOCGABS(ABS_MT_POSITION_Y), &ay);
    ui = uinput_create(NAME, touch_caps, NULL);
    if (ui < 0) { fprintf(stderr, "lumia-touchd: cannot create %s: %s\n", NAME, strerror(errno)); return 1; }
    int legacy = access(LEGACY_WHEEL_FLAG, F_OK) == 0;
    sw = legacy ? -1 : uinput_create(SCROLL_NAME, scroll_caps, NULL);
    if (!test_mode && ioctl(real, EVIOCGRAB, 1) < 0) logf_("grab failed: %s", strerror(errno));
    one_finger = sw >= 0 && access(ONE_FINGER_FLAG, F_OK) != 0;
    hold = one_finger ? LONGPRESS : PRESS_DELAY;   /* pending -> pointer press after this */
    light_write(0);

    /* SIGUSR1 (from lumia-powerkey) wakes the poll() through this pipe; SIGTERM: clean exit */
    if (pipe2(wake_pipe, O_NONBLOCK | O_CLOEXEC) < 0) return 1;
    struct sigaction sa = {0};
    sa.sa_handler = on_usr1;
    sa.sa_flags = SA_RESTART;
    sigaction(SIGUSR1, &sa, NULL);
    sa.sa_handler = on_term;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGCHLD, SIG_IGN);       /* auto-reap a switcher started by open_switcher() */
    if (test_mode) logf_("test mode: x %d..%d, y %d..%d, one_finger=%d", ax.minimum, ax.maximum, ay.minimum, ay.maximum, one_finger);

    check_screen();
    while (!quit_sig) {
        double now = mono(), dl = -1;
        if (mode == PENDING) dl = pending_since + hold;
        if (flinging && (dl < 0 || fling_t + FLING_TICK < dl)) dl = fling_t + FLING_TICK;
        double ld = light_deadline();
        if (ld >= 0 && (dl < 0 || ld < dl)) dl = ld;
        int timeout = dl < 0 ? -1 : (dl - now > 0 ? (int)ceil((dl - now) * 1000) : 0);
        struct pollfd p[2] = {{real, POLLIN, 0}, {wake_pipe[0], POLLIN, 0}};
        int r = poll(p, 2, timeout);
        if (r < 0 && errno != EINTR) break;
        if (r > 0 && (p[1].revents & POLLIN)) {
            char b[64];
            while (read(wake_pipe[0], b, sizeof b) > 0) {}
            if (quit_sig) break;
            check_screen();
        }
        if (flinging && mono() >= fling_t + FLING_TICK && !screen_off) fling_step();
        if (r <= 0 || !(p[0].revents & POLLIN)) {
            if (mode == PENDING && mono() >= pending_since + hold) {
                mode = POINTER;              /* held still (long press) / no second finger came: a press */
                press(1);
                syn(ui);
                if (test_mode) logf_("test: long press -> pointer");
            }
            light_check();
            if (r > 0 && (p[0].revents & (POLLERR | POLLHUP))) break;
            continue;
        }
        check_screen();
        struct input_event evs[64];
        ssize_t n;
        int lit = 0;
        while ((n = read(real, evs, sizeof evs)) > 0) {
            for (int i = 0; i < (int)(n / sizeof evs[0]); i++) {
                struct input_event *ev = &evs[i];
                if (ev->type == EV_ABS && ev->code == ABS_MT_SLOT) {
                    cur = ev->value >= 0 && ev->value < MAXSLOTS ? ev->value : 0;
                } else if (ev->type == EV_ABS && ev->code == ABS_MT_TRACKING_ID) {
                    slots[cur].down = ev->value >= 0;
                    if (ev->value >= 0) slots[cur].x = slots[cur].y = 0;
                }
                if (screen_off) continue;    /* keep the slot table current so the first touch after waking starts clean */
                if (!lit) { light_poke(); lit = 1; }
                if (ev->type == EV_ABS) {
                    if (ev->code == ABS_MT_POSITION_X && slots[cur].down) slots[cur].x = ev->value;
                    else if (ev->code == ABS_MT_POSITION_Y && slots[cur].down) slots[cur].y = ev->value;
                } else if (ev->type == EV_KEY && ev->code == KEY_HOMEPAGE) {
                    if (ev->value == 1) {     /* press (not release / autorepeat) */
                        if (test_mode) logf_("test: Start key -> switcher");
                        else open_switcher();
                    }
                } else if (ev->type == EV_KEY && (ev->code == KEY_BACK || ev->code == KEY_SEARCH)) {
                    emit(ui, EV_KEY, ev->code, ev->value);
                    syn(ui);
                } else if (ev->type == EV_SYN && ev->code == SYN_REPORT) {
                    frame();
                } else if (ev->type == EV_SYN && ev->code == SYN_DROPPED) {
                    for (int k = 0; k < MAXSLOTS; k++) slots[k].down = 0;   /* resync: treat as all fingers up */
                    frame();
                }
            }
        }
        if (n < 0 && errno != EAGAIN && errno != EINTR) break;
    }
    light_write(0);
    if (!test_mode) ioctl(real, EVIOCGRAB, 0);
    if (ui >= 0) { ioctl(ui, UI_DEV_DESTROY); close(ui); }
    if (sw >= 0) { ioctl(sw, UI_DEV_DESTROY); close(sw); }
    return 0;
}
