/* Lumia 925 fuel gauge (/usr/local/bin/lumia-gauge): battery % from the PM8921 BMS coulomb counter instead
 * of the voltage. C port of the Python version (same algorithm, same state file).
 *
 * The pm8921 charger driver's "capacity" is a voltage estimate. Plugging in the charger raises the battery
 * voltage by 0.1-0.2 V at once, so the panel jumped e.g. 50 % -> 70 %. This daemon counts the charge that
 * really goes in and out (/sys/kernel/debug/lumia-bms, lumia-bms.ko) and only uses the voltage to anchor
 * the scale:
 *   - 100 % when charging has finished (charger status Full, or >= 4.08 V with < 80 mA charge current)
 *   - 0-5 % when the loaded voltage falls below 3.55 V (near empty)
 *   - first start / implausible state: OCV estimate from voltage + current * internal resistance
 * Usable capacity is learned from a full -> near-empty discharge (default 1600 mAh: BL-4YW 2000 mAh,
 * charged only to 4.1 V, aged; 2026-12-02 log: 479 mAh = 38 % of the voltage scale).
 *
 * Output: /run/lumia-gauge (key=value lines, read by /usr/local/bin/lumia-battery).
 * State:  /var/lib/lumia-gauge/state.json (saved every 5 min and on SIGTERM, so it survives reboot).
 * Log:    /var/log/lumia-gauge.log. Start detached: setsid /usr/local/bin/lumia-gauge & */
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define BMS "/sys/kernel/debug/lumia-bms"
#define PS "/sys/class/power_supply"
#define OUT "/run/lumia-gauge"
#define STATE_DIR "/var/lib/lumia-gauge"
#define STATE STATE_DIR "/state.json"
#define INTERVAL 20            /* s between samples */
#define SAVE_EVERY 300         /* s between state saves */
#define RS 10.0                /* sense resistor, mOhm */
#define UAH_PER_COUNT (86.8056 * 55 / 32768 / 3600 * 1000 / RS)   /* cc_raw -> µAh (cc_raw rises on discharge) */
#define MA_PER_VSENSE (5.42535 / RS)                               /* vsense raw -> mA (+ = discharge) */
#define R_INT 0.15             /* battery + path internal resistance, ohm (estimate) */
#define CAP_DEFAULT 1600000.0  /* µAh */
#define CAP_MIN 800000.0
#define CAP_MAX 2100000.0
#define FULL_MV 4080
#define FULL_MA 80
#define EMPTY_MV 3550          /* loaded voltage that means "nearly empty" */
#define EMPTY_PCT 3

/* OCV (mV) -> % of the capacity usable up to 4.1 V. Generic Li-ion curve rescaled so 4.10 V = 100 %. */
static const int OCV[][2] = {{3400, 0}, {3610, 6}, {3690, 11}, {3710, 17}, {3730, 22}, {3750, 28}, {3770, 34},
                             {3790, 39}, {3800, 45}, {3820, 51}, {3840, 56}, {3850, 62}, {3870, 67}, {3910, 73},
                             {3950, 79}, {3980, 84}, {4020, 90}, {4060, 95}, {4100, 100}};
#define NOCV (int)(sizeof OCV / sizeof OCV[0])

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

static int rd(const char *path, char *buf, int len) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int n = fread(buf, 1, len - 1, f);
    fclose(f);
    if (n < 0) n = 0;
    buf[n] = 0;
    while (n && (buf[n - 1] == '\n' || buf[n - 1] == ' ')) buf[--n] = 0;
    return 1;
}

static double ocv_pct(double mv) {
    if (mv <= OCV[0][0]) return 0;
    for (int i = 1; i < NOCV; i++)
        if (mv <= OCV[i][0])
            return OCV[i - 1][1] + (OCV[i][1] - OCV[i - 1][1]) * (mv - OCV[i - 1][0]) / (OCV[i][0] - OCV[i - 1][0]);
    return 100;
}

typedef struct {
    long cc;
    double ma;
    int mv, usb, temp;
    char status[32];
} Sample;

static int sample(Sample *s) {
    char buf[256];
    long vs;
    if (!rd(BMS, buf, sizeof buf) || sscanf(buf, "cc %ld vsense %ld", &s->cc, &vs) != 2) return 0;
    s->ma = vs * MA_PER_VSENSE;
    s->mv = rd(PS "/battery/voltage_now", buf, sizeof buf) ? atoi(buf) / 1000 : 0;
    if (!rd(PS "/battery/status", s->status, sizeof s->status)) strcpy(s->status, "Unknown");
    s->usb = rd(PS "/usb/online", buf, sizeof buf) && !strcmp(buf, "1");
    s->temp = rd(PS "/battery/temp", buf, sizeof buf) ? atoi(buf) : 0;
    return 1;
}

static double cc_delta(long now, long old) {   /* µAh, + = discharged; 32-bit counter */
    long long d = (long long)(unsigned)((unsigned)now - (unsigned)old);
    if (d >= (1LL << 31)) d -= 1LL << 32;
    return d * UAH_PER_COUNT;
}

/* ------------------------------------------------------------------ gauge */
static double cap = CAP_DEFAULT, soc = -1;
static long last_cc;
static double full_anchor;      /* µAh discharged since the last full charge; NAN = unknown */
static int charged_since_full;
static time_t last_save;

static double pct(void) { return 100.0 * soc / cap; }

static void boot_id(char *buf, int len) {
    if (!rd("/proc/sys/kernel/random/boot_id", buf, len)) buf[0] = 0;
}

/* tiny reader for the flat JSON object we write ourselves */
static const char *jfind(const char *j, const char *key) {
    char k[64];
    snprintf(k, sizeof k, "\"%s\"", key);
    const char *p = strstr(j, k);
    if (!p) return NULL;
    p = strchr(p + strlen(k), ':');
    if (!p) return NULL;
    p++;
    while (*p == ' ') p++;
    return p;
}

static int jnum(const char *j, const char *key, double *out) {
    const char *p = jfind(j, key);
    if (!p || !strncmp(p, "null", 4)) return 0;
    if (!strncmp(p, "true", 4)) { *out = 1; return 1; }
    if (!strncmp(p, "false", 5)) { *out = 0; return 1; }
    char *end;
    *out = strtod(p, &end);
    return end != p;
}

static int jstr(const char *j, const char *key, char *out, int len) {
    const char *p = jfind(j, key);
    if (!p || *p != '"') return 0;
    p++;
    int n = 0;
    while (*p && *p != '"' && n < len - 1) out[n++] = *p++;
    out[n] = 0;
    return 1;
}

static int load(const Sample *s) {
    char j[1024];
    if (!rd(STATE, j, sizeof j)) { logf_("no saved state"); return 0; }
    double v, saved_soc, saved_cc;
    if (!jnum(j, "soc", &saved_soc) || !jnum(j, "cc", &saved_cc)) { logf_("no saved state"); return 0; }
    if (jnum(j, "cap", &v)) cap = v;
    if (cap < CAP_MIN) cap = CAP_MIN;
    if (cap > CAP_MAX) cap = CAP_MAX;
    char saved_boot[64] = "", boot[64];
    jstr(j, "boot", saved_boot, sizeof saved_boot);
    boot_id(boot, sizeof boot);
    double d = cc_delta(s->cc, (long)saved_cc);
    double x = saved_soc;
    if (!strcmp(saved_boot, boot)) {
        x -= d;                              /* daemon restart: CC is continuous */
    } else {
        /* after a reboot the CC may have been reset (a hard reset does; 2026-12-11 that gave "-465 mAh" =
         * charged, after 1.7 h hung without charger, and the saved 71 % became 100 %). Only trust a plausible
         * delta: less than the capacity, and a charge only with the charger in. Otherwise the saved % is stale
         * too (unknown time and drain since), so start again from the voltage. */
        int ok = fabs(d) < cap && (d > -20000 || s->usb);
        logf_("new boot: saved %.0f%%, cc delta %.0f mAh %s", 100 * saved_soc / cap, d / 1000,
              ok ? "applied" : "implausible, re-initialising");
        if (!ok) return 0;
        x -= d;
    }
    soc = x < 0 ? 0 : x > cap ? cap : x;
    full_anchor = jnum(j, "full_anchor", &v) ? v : NAN;
    charged_since_full = jnum(j, "charged_since_full", &v) && v != 0;
    last_cc = s->cc;
    /* sanity check against the voltage (only when not charging: then it is fairly honest) */
    if (!s->usb) {
        double vp = ocv_pct(s->mv + s->ma * R_INT);
        if (fabs(pct() - vp) > 30) {
            logf_("saved %.0f%% disagrees with voltage %.0f%%, re-initialising", pct(), vp);
            return 0;
        }
    }
    logf_("loaded state: %.1f%% of %.0f mAh", pct(), cap / 1000);
    return 1;
}

static void save(void) {
    mkdir(STATE_DIR, 0755);
    char boot[64];
    boot_id(boot, sizeof boot);
    FILE *f = fopen(STATE ".tmp", "w");
    if (!f) return;
    char fa[32];
    if (isnan(full_anchor)) strcpy(fa, "null");
    else snprintf(fa, sizeof fa, "%.1f", full_anchor);
    fprintf(f, "{\"soc\": %.1f, \"cap\": %.1f, \"cc\": %ld, \"boot\": \"%s\", \"full_anchor\": %s, "
               "\"charged_since_full\": %s, \"time\": %ld}",
            soc, cap, last_cc, boot, fa, charged_since_full ? "true" : "false", (long)time(NULL));
    fflush(f);
    fsync(fileno(f));
    fclose(f);
    rename(STATE ".tmp", STATE);
    last_save = time(NULL);
}

static void init_from_voltage(const Sample *s) {
    /* open-circuit voltage ~ terminal voltage + I*R (I < 0 while charging) */
    double p = ocv_pct(s->mv + s->ma * R_INT);
    soc = cap * p / 100;
    last_cc = s->cc;
    full_anchor = NAN;
    logf_("init from voltage: %d mV, %.0f mA -> %.0f%%", s->mv, s->ma, p);
}

static void step(const Sample *s) {
    double d = cc_delta(s->cc, last_cc);
    last_cc = s->cc;
    if (fabs(d) > 200000) {     /* > 200 mAh in one interval: counter reset or glitch, ignore */
        logf_("cc jump %.0f mAh ignored", d / 1000);
        d = 0;
    }
    soc -= d;
    if (!isnan(full_anchor)) full_anchor += d;
    if (d < 0) charged_since_full = 1;
    int full = !strcmp(s->status, "Full") || (s->usb && s->mv >= FULL_MV && -FULL_MA < s->ma && s->ma < FULL_MA / 2);
    if (full) {                 /* anchor: charge finished */
        if (pct() < 99.5) logf_("full: %.1f%% -> 100%%", pct());
        soc = cap;
        full_anchor = 0;
        charged_since_full = 0;
    } else if (!s->usb && s->mv > 0 && s->mv < EMPTY_MV && s->ma < 600) {   /* anchor: nearly empty */
        if (!isnan(full_anchor) && !charged_since_full && full_anchor > 0.4 * cap) {
            double nw = full_anchor / (1 - EMPTY_PCT / 100.0);
            if (nw < CAP_MIN) nw = CAP_MIN;
            if (nw > CAP_MAX) nw = CAP_MAX;
            double c = 0.6 * cap + 0.4 * nw;
            logf_("capacity learned: %.0f mAh used since full -> %.0f mAh (was %.0f)", full_anchor / 1000, c / 1000, cap / 1000);
            cap = c;
            full_anchor = NAN;
        }
        if (pct() > EMPTY_PCT + 2) {
            logf_("near empty at %d mV: %.1f%% -> %d%%", s->mv, pct(), EMPTY_PCT);
            soc = cap * EMPTY_PCT / 100;
        }
    }
    /* while discharging the gauge must not claim 100 %; while charging not 0 % */
    if (soc < 0) soc = 0;
    if (soc > cap) soc = cap;
    if (s->usb && !full && soc > cap * 0.99) soc = cap * 0.99;
}

static void write_out(const Sample *s) {
    FILE *f = fopen(OUT ".tmp", "w");
    if (!f) return;
    fprintf(f, "capacity=%d\npercent=%.1f\nremaining_mah=%.0f\nfull_mah=%.0f\ncurrent_ma=%.0f\n"
               "voltage_mv=%d\nstatus=%s\nusb=%d\nupdated=%ld\n",
            (int)lround(pct()), pct(), soc / 1000, cap / 1000, s->ma, s->mv, s->status, s->usb, (long)time(NULL));
    fclose(f);
    rename(OUT ".tmp", OUT);
}

static volatile sig_atomic_t stop_sig;
static void on_stop(int sig) { stop_sig = sig; }

int main(void) {
    setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
    if (system("mountpoint -q /sys/kernel/debug || mount -t debugfs none /sys/kernel/debug; "
               "lsmod | grep -q lumia_bms || modprobe lumia-bms") < 0) {}
    for (int i = 0; i < 30 && (access(BMS, F_OK) || access(PS "/battery", F_OK)); i++) sleep(2);
    Sample s;
    while (!sample(&s)) sleep(5);
    if (!load(&s)) init_from_voltage(&s);
    struct sigaction sa = {0};
    sa.sa_handler = on_stop;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    int prev_usb = s.usb;
    while (!stop_sig) {
        if (sample(&s)) {
            step(&s);
            write_out(&s);
            if (s.usb != prev_usb) {
                logf_("usb %s at %.1f%% (%d mV, %.0f mA)", s.usb ? "in" : "out", pct(), s.mv, s.ma);
                prev_usb = s.usb;
                save();
            } else if (time(NULL) - last_save > SAVE_EVERY) {
                save();
            }
        } else {
            logf_("error: cannot read %s", BMS);
        }
        if (!stop_sig) sleep(INTERVAL);    /* returns early on SIGTERM (no SA_RESTART) */
    }
    save();
    logf_("stopped, saved %.1f%%", pct());
    return 0;
}
