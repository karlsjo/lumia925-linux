/* Automatic screen off for the Lumia (/usr/local/bin/lumia-autoscreen, run in a restart loop from
 * /etc/local.d/start.sh). C port of the Python + ctypes version.
 * The X screensaver timer measures idle time: it is set to IDLE_S with blanking; video players (mpv)
 * suspend/reset it while playing. When the saver turns on, lumia-powerkey gets SIGUSR2 and does its normal
 * "screen off" (flag file, touch + keys locked by lumia-touchd, key lights off); the power key wakes it as
 * before. Exits when X goes away (Xlib cannot survive that), the loop restarts it.
 * Config: /etc/lumia-autoscreen = idle seconds (0 = never). Log: /var/log/lumia-autoscreen.log */
#include <X11/Xlib.h>
#include <X11/extensions/scrnsaver.h>
#include <dirent.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <stdarg.h>

#define IDLE_S 60
#define POLL_MS 2000
#define FLAG "/run/lumia-screen-off"

static const char *VIDEO_PLAYERS[] = {"mpv", "ffplay", "vlc", "celluloid", "totem", "clapper", NULL};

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

/* read /proc/PID/cmdline; returns length */
static int cmdline(const char *pid, char *buf, int len) {
    char p[64];
    snprintf(p, sizeof p, "/proc/%s/cmdline", pid);
    FILE *f = fopen(p, "r");
    if (!f) return 0;
    int n = fread(buf, 1, len - 1, f);
    fclose(f);
    buf[n > 0 ? n : 0] = 0;
    return n > 0 ? n : 0;
}

/* pid of a process whose first or second argument contains word */
static int pid_of(const char *word) {
    DIR *d = opendir("/proc");
    if (!d) return 0;
    struct dirent *e;
    int found = 0;
    char buf[4096];
    while (!found && (e = readdir(d))) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        int n = cmdline(e->d_name, buf, sizeof buf);
        if (!n) continue;
        const char *a0 = buf, *a1 = buf + strlen(buf) + 1;
        if (strstr(a0, word) || (a1 < buf + n && strstr(a1, word))) found = atoi(e->d_name);
    }
    closedir(d);
    return found;
}

static int x_auth(char *out, int len) {
    int pid = pid_of("Xorg");
    if (!pid) return 0;
    char p[16], buf[4096];
    snprintf(p, sizeof p, "%d", pid);
    int n = cmdline(p, buf, sizeof buf);
    for (char *a = buf; a < buf + n; a += strlen(a) + 1)
        if (!strcmp(a, "-auth") && a + strlen(a) + 1 < buf + n) {
            snprintf(out, len, "%s", a + strlen(a) + 1);
            return 1;
        }
    return 0;
}

static int video_playing(void) {
    DIR *d = opendir("/proc");
    if (!d) return 0;
    struct dirent *e;
    int r = 0;
    while (!r && (e = readdir(d))) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        char p[64], comm[64] = "";
        snprintf(p, sizeof p, "/proc/%s/comm", e->d_name);
        FILE *f = fopen(p, "r");
        if (!f) continue;
        if (!fgets(comm, sizeof comm, f)) comm[0] = 0;
        fclose(f);
        comm[strcspn(comm, "\n")] = 0;
        int player = 0;
        for (int i = 0; VIDEO_PLAYERS[i]; i++)
            if (!strcmp(comm, VIDEO_PLAYERS[i])) player = 1;
        if (!player) continue;
        char buf[8192];
        int n = cmdline(e->d_name, buf, sizeof buf);
        int audio_only = 0;          /* audio-only mpv: the screen may go off */
        for (char *a = buf; a < buf + n; a += strlen(a) + 1)
            if (!strcmp(a, "--no-video") || !strcmp(a, "--vid=no")) audio_only = 1;
        if (!audio_only) r = 1;
    }
    closedir(d);
    return r;
}

static int idle_setting(void) {
    FILE *f = fopen("/etc/lumia-autoscreen", "r");
    int t = IDLE_S;
    if (f) {
        if (fscanf(f, "%d", &t) != 1) t = IDLE_S;
        fclose(f);
    }
    return t;
}

static int io_error(Display *d) {
    logf_("X connection lost");
    exit(1);
}

int main(void) {
    char auth[1024];
    while (!x_auth(auth, sizeof auth)) sleep(5);
    setenv("DISPLAY", ":0", 1);
    setenv("XAUTHORITY", auth, 1);
    Display *dpy = NULL;
    for (int i = 0; i < 30 && !(dpy = XOpenDisplay(NULL)); i++) sleep(2);
    if (!dpy) { logf_("cannot open X display"); return 1; }
    XSetIOErrorHandler(io_error);
    Window root = DefaultRootWindow(dpy);
    XScreenSaverInfo *info = XScreenSaverAllocInfo();
    int timeout = -12345;
    double set_at = 0;
    logf_("started");
    for (;;) {
        int t = idle_setting();
        if (t != timeout || mono() - set_at > 30) {       /* lumia-gui runs `xset s off` at X start */
            set_at = mono();
            /* timeout, interval, prefer_blanking=1 (black: AMOLED pixels off), allow_exposures=default */
            XSetScreenSaver(dpy, t > 0 ? t : 0, 600, 1, 2);
            XFlush(dpy);
            if (t != timeout) {
                if (t > 0) logf_("idle timeout %d s", t);
                else logf_("idle timeout off");
            }
            timeout = t;
        }
        if (access(FLAG, F_OK) == 0) {          /* screen already off: nothing to decide (no /proc scans) */
            usleep(POLL_MS * 1000);
            continue;
        }
        XScreenSaverQueryInfo(dpy, root, info);
        /* X's own saver timer stops firing after the clock jumps (1970 -> NTP time at boot), so also use the
         * idle time (ms since the last input) directly; video players keep the screen on. */
        double idle = info->idle / 1000.0;
        int saver_on = info->state == ScreenSaverOn;
        if (t > 0 && (saver_on || (idle >= t + 2 && !video_playing())) && access(FLAG, F_OK) != 0) {
            int pk = pid_of("lumia-powerkey");
            if (pk) {
                logf_("idle %.0f s (saver %s): screen off", idle, saver_on ? "on" : "off");
                kill(pk, SIGUSR2);
                sleep(3);              /* let powerkey set the flag */
            }
        }
        usleep(POLL_MS * 1000);
    }
}
