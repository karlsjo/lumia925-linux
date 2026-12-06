/* Power key daemon for the Lumia (/usr/local/bin/lumia-powerkey, started from /etc/local.d/start.sh).
 * C port of the Python + evdev version (same behaviour, same files and signals).
 *   short press      -> screen off / on: X screensaver blanks to black (AMOLED: black = pixels off) plus real
 *                       panel sleep (lumia-panel.ko), and lumia-touchd ignores touches and keys while the
 *                       flag file exists
 *   hold HOLD_S s    -> clean power-off (lumia-shutdown poweroff)
 *   SIGUSR2          -> screen off (sent by lumia-autoscreen when the X screensaver timer fires = idle)
 *   A short press that turns the screen off also suspends the phone (s2idle, ~51 mA; Wi-Fi/SSH are
 *   unreachable while suspended); the next press wakes it and turns the screen on. If something else
 *   wakes it (RTC alarm) while the screen is off, it suspends again after RESUSPEND_S. Idle screen-off
 *   (SIGUSR2) does not suspend. touch /etc/lumia-nosuspend to disable suspending.
 *   While audio plays (an ALSA playback stream RUNNING/DRAINING) the phone stays awake with the screen
 *   off (music); it suspends once playback has been quiet for QUIET_S.
 * Input device: pmic8xxx-pwrkey (DT node pwrkey@1c under the PM8921). Log: /var/log/lumia-powerkey.log */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define HOLD_S 2.0
#define SCREEN_OFF_FLAG "/run/lumia-screen-off"   /* read by lumia-touchd */
#define REBLANK_S 10.0        /* re-activate the blanking while off (video players reset the X screensaver) */
#define SUSPEND_DELAY_S 1     /* let the panel sleep and X blank first */
#define RESUSPEND_S 5.0
#define AUDIO_POLL_S 10.0
#define QUIET_S 30.0
/* lumia-panel.ko: real panel sleep (DCS display off + sleep in) and MDP refresh stop, ~-68 mA.
 * touch /etc/lumia-nopanelsleep to only blank X as before. */
#define PANEL "/sys/kernel/debug/lumia-panel"
static const char *LEDS[] = {"/sys/class/leds/lumia:start-key", "/sys/class/leds/lumia:back-search-keys", NULL};

static double last_audio;     /* monotonic time audio was last seen playing */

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

static int exists(const char *p) { return access(p, F_OK) == 0; }

/* run argv, wait for it; extra_env (NULL-terminated "K=V" list) is added to the environment */
static int run(char *const argv[], char *const extra_env[]) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        for (int i = 0; extra_env && extra_env[i]; i++) putenv(extra_env[i]);
        int n = open("/dev/null", O_RDWR);
        if (n >= 0) { dup2(n, 0); dup2(n, 2); }
        sigset_t s;
        sigemptyset(&s);
        sigprocmask(SIG_SETMASK, &s, NULL);
        signal(SIGUSR1, SIG_DFL);
        signal(SIGUSR2, SIG_DFL);
        execvp(argv[0], argv);
        _exit(127);
    }
    int st;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    return st;
}

static void panel(const char *state) {
    if (exists("/etc/lumia-nopanelsleep")) return;
    if (!exists(PANEL)) {
        char *argv[] = {"modprobe", "lumia-panel", NULL};
        run(argv, NULL);
    }
    FILE *f = fopen(PANEL, "w");
    if (!f || fputs(state, f) < 0 || fclose(f) != 0) {
        logf_("panel %s failed: %s", state, strerror(errno));
        if (f) fclose(f);
    }
}

/* processes whose first or second argument contains word; calls fn(pid, args, len) */
static void for_pids_named(const char *word, void (*fn)(int pid, char *args, int len, void *ud), void *ud) {
    DIR *d = opendir("/proc");
    if (!d) return;
    struct dirent *e;
    int me = getpid();
    while ((e = readdir(d))) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        int pid = atoi(e->d_name);
        if (pid == me) continue;
        char path[64], buf[4096];
        snprintf(path, sizeof path, "/proc/%d/cmdline", pid);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        int n = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        if (n <= 0) continue;
        buf[n] = 0;
        char *a1 = buf + strlen(buf) + 1;
        if (strstr(buf, word) || (a1 < buf + n && strstr(a1, word))) fn(pid, buf, n, ud);
    }
    closedir(d);
}

static void find_auth(int pid, char *args, int len, void *ud) {
    for (char *a = args; a < args + len; a += strlen(a) + 1)
        if (!strcmp(a, "-auth") && a + strlen(a) + 1 < args + len) snprintf(ud, 1024, "%s", a + strlen(a) + 1);
}

static void xset(const char *a1, const char *a2) {
    char auth[1024] = "";
    for_pids_named("Xorg", find_auth, auth);
    if (!*auth) return;
    static char e_disp[] = "DISPLAY=:0";
    static char e_auth[1100];
    snprintf(e_auth, sizeof e_auth, "XAUTHORITY=%s", auth);
    char *env[] = {e_disp, e_auth, NULL};
    char *argv[] = {"xset", (char *)a1, (char *)a2, NULL};
    run(argv, env);
}

static void leds(int on) {
    for (int i = 0; LEDS[i]; i++) {
        char p[128];
        snprintf(p, sizeof p, "%s/brightness", LEDS[i]);
        FILE *f = fopen(p, "w");
        if (f) { fputs(on ? "31" : "0", f); fclose(f); }
    }
}

static void signal_touchd(int pid, char *args, int len, void *ud) { kill(pid, SIGUSR1); }

static void set_screen(int off) {
    if (off) {
        FILE *f = fopen(SCREEN_OFF_FLAG, "w");
        if (f) fclose(f);
        xset("s", "blank");
        xset("s", "activate");
        panel("off");
    } else {
        panel("on");
        unlink(SCREEN_OFF_FLAG);
        xset("s", "reset");      /* blanking + idle timeout stay set (lumia-autoscreen) */
    }
    for_pids_named("lumia-touchd", signal_touchd, NULL);
    logf_("screen %s", off ? "off" : "on");
}

/* start argv without waiting (double fork: no zombie, own session) */
static void run_detached(char *const argv[]) {
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            setsid();
            int n = open("/dev/null", O_RDWR);
            if (n >= 0) { dup2(n, 0); dup2(n, 1); dup2(n, 2); }
            sigset_t s;
            sigemptyset(&s);
            sigprocmask(SIG_SETMASK, &s, NULL);
            signal(SIGUSR1, SIG_DFL);
            signal(SIGUSR2, SIG_DFL);
            execvp(argv[0], argv);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0) while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
}

/* Wi-Fi goes down before a suspend and comes back after: the Riva firmware sometimes stopped answering
 * across suspend/resume and the whole phone was reset 2 s after waking (2026-12-06). */
#define WIFI_HELPER "/usr/local/sbin/lumia-wifi-up"

/* suspend to RAM (blocks until woken). Returns 1 if the kernel suspended. */
static int suspend_now(void) {
    if (exists("/etc/lumia-nosuspend")) return 0;
    sleep(SUSPEND_DELAY_S);
    char *down[] = {WIFI_HELPER, "suspend", NULL};
    char *up[] = {WIFI_HELPER, "resume", NULL};
    run(down, NULL);
    logf_("suspend");
    int fd = open("/sys/power/state", O_WRONLY);
    if (fd < 0 || write(fd, "mem", 3) < 0) {
        logf_("suspend failed: %s", strerror(errno));
        if (fd >= 0) close(fd);
        run_detached(up);
        return 0;
    }
    close(fd);
    logf_("resumed");
    run_detached(up);          /* reconnects in the background (wpa_supplicant + DHCP, a few seconds) */
    return 1;
}

/* any ALSA playback substream running (or draining its last buffer)? */
static int audio_playing(void) {
    glob_t g;
    int r = 0;
    if (glob("/proc/asound/card*/pcm*p/sub*/status", 0, NULL, &g) != 0) return 0;
    for (size_t i = 0; i < g.gl_pathc && !r; i++) {
        FILE *f = fopen(g.gl_pathv[i], "r");
        if (!f) continue;
        char line[128] = "";
        if (fgets(line, sizeof line, f) && !strncmp(line, "state:", 6) &&
            (strstr(line, "RUNNING") || strstr(line, "DRAINING")))
            r = 1;
        fclose(f);
    }
    globfree(&g);
    return r;
}

/* screen is off: suspend unless audio plays or played less than QUIET_S ago.
 * Returns the seconds until the next check, or 0 for none. */
static double try_suspend(void) {
    if (exists("/etc/lumia-nosuspend")) return 0;
    double now = mono();
    if (audio_playing()) {
        if (now - last_audio > AUDIO_POLL_S * 1.5) logf_("audio playing: screen off, staying awake");
        last_audio = now;
        return AUDIO_POLL_S;
    }
    if (last_audio && now - last_audio < QUIET_S) return AUDIO_POLL_S;
    return suspend_now() ? RESUSPEND_S : 0;
}

#define BITS_LONG (sizeof(long) * 8)
static int find_device(char *path, size_t plen, char *name, size_t nlen) {
    DIR *d = opendir("/dev/input");
    if (!d) return -1;
    struct dirent *e;
    int fd = -1;
    while (fd < 0 && (e = readdir(d))) {
        if (strncmp(e->d_name, "event", 5)) continue;
        snprintf(path, plen, "/dev/input/%s", e->d_name);
        int f = open(path, O_RDONLY | O_CLOEXEC);
        if (f < 0) continue;
        unsigned long keys[KEY_MAX / BITS_LONG + 1] = {0};
        name[0] = 0;
        ioctl(f, EVIOCGNAME(nlen), name);
        if (strcasestr(name, "pwrkey") && ioctl(f, EVIOCGBIT(EV_KEY, sizeof keys), keys) >= 0 &&
            (keys[KEY_POWER / BITS_LONG] >> (KEY_POWER % BITS_LONG)) & 1)
            fd = f;
        else
            close(f);
    }
    closedir(d);
    return fd;
}

static int sig_pipe[2];
static void on_usr2(int s) {
    int e = errno;
    char b = 2;
    if (write(sig_pipe[1], &b, 1) < 0) {}
    errno = e;
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    char path[300], name[256];
    int fd = -1;
    for (int i = 0; i < 30 && (fd = find_device(path, sizeof path, name, sizeof name)) < 0; i++) sleep(1);
    if (fd < 0) {
        logf_("no power key input device (is pmic8xxx-pwrkey loaded?)");
        return 1;
    }
    logf_("using %s (%s): short press = screen off/on, hold %.1f s = power off", path, name, HOLD_S);
    if (exists(SCREEN_OFF_FLAG)) set_screen(0);
    /* SIGUSR2 from lumia-autoscreen: idle -> screen off, delivered through a pipe so poll() returns */
    if (pipe(sig_pipe) < 0) return 1;
    fcntl(sig_pipe[0], F_SETFL, O_NONBLOCK);
    fcntl(sig_pipe[1], F_SETFL, O_NONBLOCK);
    fcntl(sig_pipe[0], F_SETFD, FD_CLOEXEC);
    fcntl(sig_pipe[1], F_SETFD, FD_CLOEXEC);
    struct sigaction sa = {0};
    sa.sa_handler = on_usr2;
    sa.sa_flags = SA_RESTART;
    sigaction(SIGUSR2, &sa, NULL);
    signal(SIGUSR1, SIG_IGN);      /* a stray USR1 used to kill the daemon */
    signal(SIGPIPE, SIG_IGN);
    double pressed_at = -1, next_reblank = -1, resuspend_at = -1;
    for (;;) {
        double now = mono(), dl = -1;
        if (pressed_at >= 0) dl = pressed_at + HOLD_S;
        if (next_reblank >= 0 && (dl < 0 || next_reblank < dl)) dl = next_reblank;
        if (resuspend_at >= 0 && (dl < 0 || resuspend_at < dl)) dl = resuspend_at;
        int timeout = dl < 0 ? -1 : (dl - now > 0 ? (int)((dl - now) * 1000) + 1 : 0);
        struct pollfd p[2] = {{fd, POLLIN, 0}, {sig_pipe[0], POLLIN, 0}};
        int r = poll(p, 2, timeout);
        now = mono();
        if (r > 0 && (p[1].revents & POLLIN)) {
            char b[64];
            int got = 0;
            ssize_t n;
            while ((n = read(sig_pipe[0], b, sizeof b)) > 0) got = 1;
            if (got && !exists(SCREEN_OFF_FLAG)) {
                logf_("idle timeout");
                set_screen(1);
                next_reblank = now + REBLANK_S;
            }
        }
        if (r > 0 && (p[0].revents & POLLIN)) {
            struct input_event ev[16];
            ssize_t n = read(fd, ev, sizeof ev);
            for (int i = 0; n > 0 && i < (int)(n / sizeof ev[0]); i++) {
                if (ev[i].type != EV_KEY || ev[i].code != KEY_POWER) continue;
                if (ev[i].value == 1) {
                    pressed_at = now;
                } else if (ev[i].value == 0 && pressed_at >= 0) {
                    double held = now - pressed_at;
                    pressed_at = -1;
                    if (held < HOLD_S) {
                        int off = !exists(SCREEN_OFF_FLAG);
                        set_screen(off);
                        next_reblank = off ? now + REBLANK_S : -1;
                        resuspend_at = -1;
                        if (off) {
                            /* after a wake-up a power key press arrives as an event and turns the screen on;
                             * anything else (RTC, audio) is re-checked via resuspend_at */
                            double d = try_suspend();
                            resuspend_at = d ? mono() + d : -1;
                        }
                    }
                }
            }
        }
        now = mono();
        if (pressed_at >= 0 && now - pressed_at >= HOLD_S) {
            logf_("power key held -> power off");
            leds(1);               /* visible feedback until the power goes */
            char *argv[] = {"/usr/local/sbin/lumia-shutdown", "poweroff", NULL};
            run(argv, NULL);
            pressed_at = -1;
            sleep(60);
        }
        if (resuspend_at >= 0 && now >= resuspend_at) {
            resuspend_at = -1;
            if (exists(SCREEN_OFF_FLAG) && pressed_at < 0) {
                double d = try_suspend();
                resuspend_at = d ? mono() + d : -1;
            }
        }
        if (next_reblank >= 0 && now >= next_reblank) {
            if (exists(SCREEN_OFF_FLAG)) {
                xset("s", "activate");
                next_reblank = now + REBLANK_S;
            } else {
                next_reblank = -1;
            }
        }
    }
}
