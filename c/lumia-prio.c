/* Foreground/background CPU priority for the Lumia (/usr/local/bin/lumia-prio, run in a restart loop from
 * /etc/local.d/start.sh). C port of the Python + ctypes version. cgroup v2 "cpu" weights, no clock changes:
 *   ui    (800) X, window manager, panel, touch/key daemons, on-screen keyboard  -> touch + drawing stay smooth
 *   audio (800) audio-only players (mpv --no-video, aplay)                       -> music does not stutter
 *   fg    (300) the app that owns the active window (+ all its child processes, e.g. Firefox content)
 *   bg     (25) every other app with a window; with the screen off all apps are bg
 * Weights only matter when the CPU is contended: an idle CPU still runs background apps at full speed.
 * Everything else (sshd, kernel threads, small daemons) stays in the root group.
 * Event-driven via PropertyNotify on the X root window (_NET_ACTIVE_WINDOW / _NET_CLIENT_LIST) and the
 * screen-off flag, plus a cheap scan of new pids only (new audio players). Exits when X goes away; the
 * start.sh loop restarts it. touch /etc/lumia-noprio to disable. Log: /var/log/lumia-prio.log */
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <dirent.h>
#include <errno.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define CG "/sys/fs/cgroup"
#define SCREEN_OFF_FLAG "/run/lumia-screen-off"
#define RESCAN_MS 4000
#define PF_KTHREAD 0x00200000

enum { G_NONE, G_UI, G_AUDIO, G_FG, G_BG };
static const char *GNAME[] = {"", "ui", "audio", "fg", "bg"};
static const int WEIGHT[] = {0, 800, 800, 300, 25};

static const char *UI_NAMES[] = {
    "Xorg", "xfwm4", "xfce4-panel", "wrapper-2.0", "xfdesktop", "xfsettingsd", "xfce4-session", "xfconfd",
    "xfce4-notifyd", "xfce4-power-manager", "onboard", "dbus-daemon", "at-spi-bus-launcher",
    "at-spi2-registryd", "dconf-service", "lumia-touchd", "lumia-switcher", "lumia-powerkey", "lumia-volkeys",
    "lumia-jackd", "lumia-maximize", "lumia-autoscreen", "lumia-osk", "lumia-prio", NULL};
static const char *AUDIO_NAMES[] = {"aplay", "speaker-test", "paplay", "mpg123", NULL};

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

static long long mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

/* ------------------------------------------------------------------ processes */
typedef struct {
    unsigned long long start;
    int valid;                  /* cached */
    int kthread;
    char *name;                 /* script basename for interpreters */
    char *args;                 /* NUL-separated */
    int args_len;
} Proc;

static int pid_max = 32768;
static Proc *cache;             /* indexed by pid: cmdline is read once per process */
static unsigned char *known;    /* quick_scan: pids seen */
static unsigned char *want;     /* group per pid */
static int *ppid_of;

static int has_arg(const Proc *p, const char *a) {
    for (int i = 0; i < p->args_len; i += strlen(p->args + i) + 1)
        if (!strcmp(p->args + i, a)) return 1;
    return 0;
}

static const char *base(const char *s) {
    const char *b = strrchr(s, '/');
    return b ? b + 1 : s;
}

/* fills cache[pid]; returns it (NULL = gone / kernel thread / zombie); *ppid set */
static Proc *proc_info(int pid, int *ppid) {
    char path[64], st[1024];
    snprintf(path, sizeof path, "/proc/%d/stat", pid);
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    size_t n = fread(st, 1, sizeof st - 1, f);
    fclose(f);
    st[n] = 0;
    char *rp = strrchr(st, ')');
    if (!rp) return NULL;
    /* fields after ") ": state ppid pgrp session tty tpgid flags ... starttime is the 20th (index 19) */
    char *fields[24];
    int nf = 0;
    for (char *tok = strtok(rp + 2, " "); tok && nf < 24; tok = strtok(NULL, " ")) fields[nf++] = tok;
    if (nf < 20) return NULL;
    *ppid = atoi(fields[1]);
    unsigned long long start = strtoull(fields[19], NULL, 10);
    Proc *p = &cache[pid];
    if (p->valid && p->start == start) return p->kthread ? NULL : p;
    free(p->name);
    free(p->args);
    memset(p, 0, sizeof *p);
    snprintf(path, sizeof path, "/proc/%d/cmdline", pid);
    char buf[8192];
    f = fopen(path, "r");
    int len = 0;
    if (f) { len = fread(buf, 1, sizeof buf - 1, f); fclose(f); }
    if (len <= 0) {
        if (fields[0][0] != 'Z' && (strtoul(fields[6], NULL, 10) & PF_KTHREAD)) {
            p->start = start;
            p->kthread = 1;
            p->valid = 1;
        }
        return NULL;            /* kernel thread (or zombie / exiting) */
    }
    buf[len] = 0;
    p->start = start;
    p->valid = 1;
    p->args = malloc(len + 1);
    memcpy(p->args, buf, len + 1);
    p->args_len = len;
    const char *name = base(buf);
    if (!strncmp(name, "python", 6) || !strcmp(name, "sh") || !strcmp(name, "bash") || !strcmp(name, "perl")) {
        for (int i = strlen(buf) + 1; i < len; i += strlen(buf + i) + 1)
            if (buf[i] && buf[i] != '-') { name = base(buf + i); break; }
    }
    p->name = strdup(name);
    return p;
}

static int static_group(const Proc *p) {
    for (int i = 0; UI_NAMES[i]; i++)
        if (!strcmp(p->name, UI_NAMES[i])) return G_UI;
    for (int i = 0; AUDIO_NAMES[i]; i++)
        if (!strcmp(p->name, AUDIO_NAMES[i])) return G_AUDIO;
    if (!strcmp(p->name, "mpv") && (has_arg(p, "--no-video") || has_arg(p, "--vid=no"))) return G_AUDIO;
    return G_NONE;
}

static int list_pids(int **out) {
    DIR *d = opendir("/proc");
    int n = 0, cap = 512;
    int *pids = malloc(cap * sizeof *pids);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        int pid = atoi(e->d_name);
        if (pid <= 0 || pid >= pid_max) continue;
        if (n == cap) pids = realloc(pids, (cap *= 2) * sizeof *pids);
        pids[n++] = pid;
    }
    if (d) closedir(d);
    *out = pids;
    return n;
}

/* ------------------------------------------------------------------ cgroups */
static void write_file(const char *path, const char *s) {
    FILE *f = fopen(path, "w");
    if (f) { fputs(s, f); fclose(f); }
}

static void cg_setup(void) {
    if (access(CG "/cgroup.controllers", F_OK) != 0) {
        mkdir(CG, 0755);
        if (mount("none", CG, "cgroup2", 0, NULL) != 0) {
            logf_("cannot mount cgroup2");
            exit(1);
        }
    }
    write_file(CG "/cgroup.subtree_control", "+cpu");
    for (int g = G_UI; g <= G_BG; g++) {
        char p[128], w[16];
        snprintf(p, sizeof p, CG "/%s", GNAME[g]);
        mkdir(p, 0755);
        snprintf(p, sizeof p, CG "/%s/cpu.weight", GNAME[g]);
        snprintf(w, sizeof w, "%d", WEIGHT[g]);
        write_file(p, w);
    }
}

static int move(int pid, int g) {
    char path[128], cur[256] = "";
    snprintf(path, sizeof path, "/proc/%d/cgroup", pid);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    if (!fgets(cur, sizeof cur, f)) cur[0] = 0;
    fclose(f);
    char *c = strstr(cur, "::");
    c = c ? c + 2 : cur;
    while (*c == '/') c++;
    c[strcspn(c, "\n")] = 0;
    if (!strcmp(c, GNAME[g])) return 0;
    snprintf(path, sizeof path, CG "/%s/cgroup.procs", GNAME[g]);
    f = fopen(path, "w");
    if (!f) return 0;
    int ok = fprintf(f, "%d", pid) > 0;
    ok = (fclose(f) == 0) && ok;
    return ok;
}

/* ------------------------------------------------------------------ X */
static Display *dpy;
static Window root;
static Atom A_ACTIVE, A_CLIENTS, A_PID;

static int x_error(Display *d, XErrorEvent *e) { return 0; }   /* destroyed windows must not kill us */
static int x_io_error(Display *d) { logf_("X gone"); exit(0); }

static unsigned long *longs(Window w, Atom a, Atom type, unsigned long *n) {
    Atom rt;
    int rf;
    unsigned long after;
    unsigned char *data = NULL;
    *n = 0;
    if (XGetWindowProperty(dpy, w, a, 0, 1024, False, type, &rt, &rf, n, &after, &data) != Success || !data || rf != 32) {
        if (data) XFree(data);
        *n = 0;
        return NULL;
    }
    return (unsigned long *)data;
}

static int x_auth(char *out, int len) {
    int *pids, n = list_pids(&pids), found = 0;
    for (int i = 0; i < n && !found; i++) {
        int ppid;
        Proc *p = proc_info(pids[i], &ppid);
        if (!p || strcmp(p->name, "Xorg")) continue;
        for (int k = 0; k < p->args_len; k += strlen(p->args + k) + 1)
            if (!strcmp(p->args + k, "-auth") && k + 6 < p->args_len) {
                snprintf(out, len, "%s", p->args + k + 6);
                found = 1;
            }
    }
    free(pids);
    return found;
}

/* ------------------------------------------------------------------ policy */
static void quick_scan(void) {
    /* only processes started since the last scan: new audio players / UI helpers get their group (they
     * inherit the parent's group at fork, e.g. Emby's mpv would otherwise sit in fg/bg) */
    int *pids, n = list_pids(&pids);
    static unsigned char *seen;
    if (!seen) seen = calloc(pid_max, 1);
    for (int i = 0; i < n; i++) seen[pids[i]] = 1;
    for (int pid = 1; pid < pid_max; pid++) {
        if (!seen[pid]) {
            known[pid] = 0;
            if (cache[pid].valid) { free(cache[pid].name); free(cache[pid].args); memset(&cache[pid], 0, sizeof cache[pid]); }
        }
    }
    for (int i = 0; i < n; i++) {
        int pid = pids[i];
        seen[pid] = 0;
        if (known[pid]) continue;
        known[pid] = 1;
        int ppid;
        Proc *p = proc_info(pid, &ppid);
        if (!p) continue;
        int g = static_group(p);
        if (g && move(pid, g)) logf_("%s (%d) -> %s", p->name, pid, GNAME[g]);
    }
    free(pids);
}

static char last_state[2048] = "\x01";

static void apply(void) {
    int *pids, n = list_pids(&pids);
    memset(want, 0, pid_max);
    for (int i = 0; i < n; i++) {
        int ppid = 0;
        Proc *p = proc_info(pids[i], &ppid);
        ppid_of[pids[i]] = p ? ppid : -1;
        if (p) want[pids[i]] = static_group(p);
    }
    int screen_off = access(SCREEN_OFF_FLAG, F_OK) == 0;
    unsigned long nc, na;
    unsigned long *clients = longs(root, A_CLIENTS, XA_WINDOW, &nc);
    unsigned long *act = longs(root, A_ACTIVE, XA_WINDOW, &na);
    Window active = na ? act[0] : 0;
    int fg_pid = 0;
    int apps[256], napps = 0;
    for (unsigned long i = 0; i < nc; i++) {
        unsigned long np;
        unsigned long *wp = longs(clients[i], A_PID, XA_CARDINAL, &np);
        int pid = np ? (int)wp[0] : 0;
        if (wp) XFree(wp);
        if (pid <= 1 || pid >= pid_max || ppid_of[pid] < 0 || !cache[pid].valid || cache[pid].kthread || !cache[pid].name) continue;
        if (clients[i] == active && !screen_off) fg_pid = pid;
        if (want[pid]) continue;               /* ui/audio processes keep their group */
        int dup = 0;
        for (int k = 0; k < napps; k++) dup |= apps[k] == pid;
        if (!dup && napps < 256) apps[napps++] = pid;
    }
    if (clients) XFree(clients);
    if (act) XFree(act);
    /* each app and its whole process tree: fg or bg (ui/audio children keep their own group) */
    unsigned char *mark = calloc(pid_max, 1);
    for (int k = 0; k < napps; k++) {
        int g = apps[k] == fg_pid ? G_FG : G_BG;
        mark[apps[k]] = g;
        int changed = 1;
        while (changed) {           /* propagate to descendants (a few iterations: trees are shallow) */
            changed = 0;
            for (int i = 0; i < n; i++) {
                int p = pids[i], pp = ppid_of[p];
                if (pp > 0 && pp < pid_max && mark[pp] == g && !mark[p]) { mark[p] = g; changed = 1; }
            }
        }
    }
    for (int i = 0; i < n; i++)
        if (mark[pids[i]] && !want[pids[i]]) want[pids[i]] = mark[pids[i]];
    free(mark);
    int moved = 0;
    for (int i = 0; i < n; i++)
        if (want[pids[i]]) moved += move(pids[i], want[pids[i]]);
    for (int i = 0; i < n; i++) known[pids[i]] = 1;
    /* log when something changed */
    const char *fg_name = "-";
    int fg_is_app = 0;
    for (int k = 0; k < napps; k++) fg_is_app |= apps[k] == fg_pid;
    if (fg_pid && fg_is_app && cache[fg_pid].name) fg_name = cache[fg_pid].name;
    /* sorted app names */
    const char *names[256];
    for (int k = 0; k < napps; k++) names[k] = cache[apps[k]].name ? cache[apps[k]].name : "?";
    for (int a = 1; a < napps; a++)
        for (int b = a; b > 0 && strcmp(names[b - 1], names[b]) > 0; b--) {
            const char *t = names[b]; names[b] = names[b - 1]; names[b - 1] = t;
        }
    char appl[1800] = "";
    for (int k = 0; k < napps; k++) {
        if (k) strncat(appl, ",", sizeof appl - strlen(appl) - 1);
        strncat(appl, names[k], sizeof appl - strlen(appl) - 1);
    }
    char state[2048];
    snprintf(state, sizeof state, "%s|%d|%s", fg_name, screen_off, appl);
    if (moved || strcmp(state, last_state))
        logf_("fg=%s screen_off=%s apps=%s moved=%d", fg_name, screen_off ? "True" : "False", *appl ? appl : "-", moved);
    snprintf(last_state, sizeof last_state, "%s", state);
    free(pids);
}

static int drain(void) {   /* read all queued events; 1 if a root property changed */
    int changed = 0;
    while (XPending(dpy)) {
        XEvent ev;
        XNextEvent(dpy, &ev);
        if (ev.type == PropertyNotify) changed = 1;
    }
    return changed;
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (access("/etc/lumia-noprio", F_OK) == 0) {
        logf_("disabled by /etc/lumia-noprio");
        sleep(3600);
        return 0;
    }
    FILE *f = fopen("/proc/sys/kernel/pid_max", "r");
    if (f) { if (fscanf(f, "%d", &pid_max) != 1) pid_max = 32768; fclose(f); }
    pid_max++;
    cache = calloc(pid_max, sizeof *cache);
    known = calloc(pid_max, 1);
    want = calloc(pid_max, 1);
    ppid_of = calloc(pid_max, sizeof *ppid_of);
    cg_setup();
    char auth[1024];
    while (!x_auth(auth, sizeof auth)) sleep(5);
    setenv("DISPLAY", ":0", 1);
    setenv("XAUTHORITY", auth, 1);
    for (int i = 0; i < 30 && !(dpy = XOpenDisplay(NULL)); i++) sleep(2);
    if (!dpy) { logf_("cannot open X display"); return 1; }
    XSetErrorHandler(x_error);
    XSetIOErrorHandler(x_io_error);
    root = DefaultRootWindow(dpy);
    A_ACTIVE = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
    A_CLIENTS = XInternAtom(dpy, "_NET_CLIENT_LIST", False);
    A_PID = XInternAtom(dpy, "_NET_WM_PID", False);
    XSelectInput(dpy, root, PropertyChangeMask);
    XFlush(dpy);
    logf_("started ui=%d audio=%d fg=%d bg=%d", WEIGHT[G_UI], WEIGHT[G_AUDIO], WEIGHT[G_FG], WEIGHT[G_BG]);
    apply();
    long long last_scan = mono_ms();
    int flag = access(SCREEN_OFF_FLAG, F_OK) == 0;
    int xfd = ConnectionNumber(dpy);
    for (;;) {
        struct pollfd p = {xfd, POLLIN, 0};
        int r = poll(&p, 1, 2000);
        if (r > 0 && (p.revents & (POLLHUP | POLLERR))) { logf_("X gone"); return 0; }
        int changed = drain();     /* XPending reads the socket; a dead connection calls x_io_error */
        if (changed) {
            usleep(150000);        /* let a window switch settle (several properties change) */
            drain();
        }
        int fl = access(SCREEN_OFF_FLAG, F_OK) == 0;
        long long now = mono_ms();
        if (changed || fl != flag) {
            flag = fl;
            last_scan = now;
            apply();
        } else if (now - last_scan >= RESCAN_MS) {
            last_scan = now;
            quick_scan();
        }
    }
}
