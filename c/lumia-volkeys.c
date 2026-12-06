/* Volume keys for the Lumia 925 (/usr/local/bin/lumia-volkeys, started from /etc/local.d/start.sh).
 * C port of the Python + evdev version (12 MB resident -> well under 1 MB); ALSA controls are set
 * directly instead of through amixer.
 * Input: gpio-keys (DT node /gpio-keys: PM8921 GPIO 8 = KEY_VOLUMEUP, GPIO 6 = KEY_VOLUMEDOWN, autorepeat).
 * Each press/repeat moves the digital volume of the ACTIVE output (ALSA enum "Output", set by
 * lumia-jackd): "Speaker Digital" or "Headphone Digital" (card Lumia925, raw 0..124 = -84..+40 dB,
 * 1 dB steps) by STEP_DB between MIN_DB and that output's max; one step below MIN_DB mutes (raw 0).
 * Each output's level is saved in its own state file and restored whenever the card (re)appears.
 * Log: /var/log/lumia-volkeys.log */
#include <alsa/asoundlib.h>
#include <linux/input.h>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <stdarg.h>
#include <sys/stat.h>

#define CARD "Lumia925"
#define STEP_DB 3
#define MIN_DB (-60)
#define RAW0 84                  /* raw value for 0 dB */

/* headphones: max 0 dB (raised -12 -> -6 -> 0 on 2026-12-02 at the user's request); default -40 dB */
static const struct { const char *name, *ctl, *state; int max_db, def_raw; } OUT[] = {
    {"Speaker", "Speaker Digital Volume", "/var/lib/lumia-volume", 0, -1},
    {"Headphones", "Headphone Digital Volume", "/var/lib/lumia-volume-hp", 0, RAW0 - 40},
};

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

static snd_ctl_t *ctl;

static int card_present(void) {
    FILE *f = fopen("/proc/asound/cards", "r");
    if (!f) return 0;
    char line[256];
    int r = 0;
    while (fgets(line, sizeof line, f))
        if (strstr(line, CARD)) r = 1;
    fclose(f);
    return r;
}

static int ctl_open(void) {
    if (ctl) return 0;
    return snd_ctl_open(&ctl, "hw:" CARD, 0);
}

static void ctl_close(void) {
    if (ctl) snd_ctl_close(ctl);
    ctl = NULL;
}

static int elem_read(const char *name, snd_ctl_elem_value_t *v) {
    snd_ctl_elem_value_clear(v);
    snd_ctl_elem_value_set_interface(v, SND_CTL_ELEM_IFACE_MIXER);
    snd_ctl_elem_value_set_name(v, name);
    if (ctl_open() < 0) return -1;
    int r = snd_ctl_elem_read(ctl, v);
    if (r < 0) ctl_close();
    return r;
}

static int get_raw(const char *name) {
    snd_ctl_elem_value_t *v;
    snd_ctl_elem_value_alloca(&v);
    if (elem_read(name, v) < 0) return -1;
    return snd_ctl_elem_value_get_integer(v, 0);
}

static int set_raw_ctl(const char *name, int raw) {
    snd_ctl_elem_value_t *v;
    snd_ctl_elem_value_alloca(&v);
    if (elem_read(name, v) < 0) return -1;
    for (int ch = 0; ch < 2; ch++) snd_ctl_elem_value_set_integer(v, ch, raw);   /* mono: ch 1 ignored */
    int r = snd_ctl_elem_write(ctl, v);
    if (r < 0) ctl_close();
    return r;
}

static int active_output(void) {
    snd_ctl_elem_value_t *v;
    snd_ctl_elem_value_alloca(&v);
    if (elem_read("Output", v) < 0) return 0;     /* driver without an "Output" control */
    return snd_ctl_elem_value_get_enumerated(v, 0) == 1 ? 1 : 0;   /* items: Speaker, Headphones */
}

static void save_state(int o, int raw) {
    mkdir("/var/lib", 0755);
    FILE *f = fopen(OUT[o].state, "w");
    if (f) { fprintf(f, "%d\n", raw); fclose(f); }
}

static int step(int raw, int up, int max_db) {
    int db = raw - RAW0;
    if (raw == 0) return up ? RAW0 + MIN_DB : 0;      /* muted */
    if (up) return RAW0 + (db + STEP_DB < max_db ? db + STEP_DB : max_db);
    return db - STEP_DB < MIN_DB ? 0 : RAW0 + (db - STEP_DB < max_db ? db - STEP_DB : max_db);
}

static void restore(void) {
    for (int o = 0; o < 2; o++) {
        int raw = OUT[o].def_raw;
        FILE *f = fopen(OUT[o].state, "r");
        if (f) {
            if (fscanf(f, "%d", &raw) != 1) raw = OUT[o].def_raw;
            fclose(f);
        }
        if (raw < 0) continue;
        if (raw != 0) {
            if (raw < RAW0 + MIN_DB) raw = RAW0 + MIN_DB;
            if (raw > RAW0 + OUT[o].max_db) raw = RAW0 + OUT[o].max_db;
        }
        if (set_raw_ctl(OUT[o].ctl, raw) >= 0) logf_("restored %.*s raw %d", (int)(strlen(OUT[o].ctl) - 7), OUT[o].ctl, raw);
    }
}

#define BITS_LONG (sizeof(long) * 8)
static int find_device(char *path, size_t len) {
    DIR *d = opendir("/dev/input");
    if (!d) return -1;
    struct dirent *e;
    int fd = -1;
    while (fd < 0 && (e = readdir(d))) {
        if (strncmp(e->d_name, "event", 5)) continue;
        snprintf(path, len, "/dev/input/%s", e->d_name);
        int f = open(path, O_RDONLY | O_CLOEXEC);
        if (f < 0) continue;
        unsigned long keys[KEY_MAX / BITS_LONG + 1] = {0};
        if (ioctl(f, EVIOCGBIT(EV_KEY, sizeof keys), keys) >= 0 &&
            (keys[KEY_VOLUMEUP / BITS_LONG] >> (KEY_VOLUMEUP % BITS_LONG)) & 1)
            fd = f;
        else
            close(f);
    }
    closedir(d);
    return fd;
}

int main(void) {
    char path[300], name[256] = "?";
    int fd;
    while ((fd = find_device(path, sizeof path)) < 0) sleep(5);
    ioctl(fd, EVIOCGNAME(sizeof name), name);
    logf_("using %s (%s)", path, name);
    int had_card = 0;
    for (;;) {
        int present = card_present();
        if (present && !had_card) restore();
        if (!present) ctl_close();
        had_card = present;
        if (!present) { sleep(2); continue; }
        struct pollfd p = {fd, POLLIN, 0};
        if (poll(&p, 1, 5000) <= 0) continue;       /* check the card again after 5 s */
        struct input_event ev[16];
        ssize_t n = read(fd, ev, sizeof ev);
        if (n <= 0) continue;
        for (int i = 0; i < (int)(n / sizeof ev[0]); i++) {
            struct input_event *r = &ev[i];
            if (r->type != EV_KEY || r->value == 0 || (r->code != KEY_VOLUMEUP && r->code != KEY_VOLUMEDOWN)) continue;
            int o = active_output();
            int raw = get_raw(OUT[o].ctl);
            if (raw < 0) continue;
            int up = r->code == KEY_VOLUMEUP;
            int nw = step(raw, up, OUT[o].max_db);
            if (nw != raw && set_raw_ctl(OUT[o].ctl, nw) >= 0) save_state(o, nw);
            if (r->value == 1) {
                if (nw == 0) logf_("%s %s: raw %d -> %d (mute)", OUT[o].name, up ? "up" : "down", raw, nw);
                else logf_("%s %s: raw %d -> %d (%d dB)", OUT[o].name, up ? "up" : "down", raw, nw, nw - RAW0);
            }
        }
    }
}
