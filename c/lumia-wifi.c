/* Lumia 925: Wi-Fi settings (/usr/local/bin/lumia-wifi), finger sized, dark like lumia-switcher.
 * C on top of lumia-ui (lui.c: Xlib + Cairo + Pango, no GTK): the window is up in ~0.3 s
 * (Python + GTK took ~4.5 s on the 918 MHz Krait, C + GTK ~2.4 s).
 * Talks to wpa_supplicant directly over its control socket (/var/run/wpa_supplicant/wlan0, from
 * ctrl_interface in /etc/wpa_supplicant/lumia.conf); switching Wi-Fi on/off and DHCP go through
 * /usr/local/sbin/lumia-wifi-up. Opened from the panel Wi-Fi icon (genmon, lumia-wifi-status).
 * A second start brings the running window to the front. */
#define _GNU_SOURCE
#include "lui.h"
#include <X11/keysym.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <signal.h>
#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <poll.h>

#define IFNAME "wlan0"
#define CTRL_DIR "/var/run/wpa_supplicant"
#define HELPER "/usr/local/sbin/lumia-wifi-up"
#define OFF_FLAG "/etc/lumia-wifi-off"

static const char *SIGNAL_ICONS[] = {
    "network-wireless-signal-none-symbolic", "network-wireless-signal-weak-symbolic",
    "network-wireless-signal-ok-symbolic", "network-wireless-signal-good-symbolic",
    "network-wireless-signal-excellent-symbolic"};
static const char *SIG_TEXT[] = {"Mycket svag", "Svag", "Okej", "Bra", "Utmärkt"};

/* ------------------------------------------------------------------ wpa_supplicant control socket */
static int ctrl_fd = -1;
static char local_path[108];

static void ctrl_close(void) {
    if (ctrl_fd >= 0) { close(ctrl_fd); unlink(local_path); ctrl_fd = -1; }
}

static gboolean ctrl_open(void) {
    if (ctrl_fd >= 0) return TRUE;
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return FALSE;
    struct sockaddr_un l = {.sun_family = AF_UNIX}, d = {.sun_family = AF_UNIX};
    snprintf(local_path, sizeof local_path, "/tmp/lumia-wifi-ctrl-%d", (int)getpid());
    unlink(local_path);
    strcpy(l.sun_path, local_path);
    snprintf(d.sun_path, sizeof d.sun_path, CTRL_DIR "/" IFNAME);
    if (bind(fd, (struct sockaddr *)&l, sizeof l) < 0 || connect(fd, (struct sockaddr *)&d, sizeof d) < 0) {
        close(fd);
        unlink(local_path);
        return FALSE;
    }
    ctrl_fd = fd;
    return TRUE;
}

/* send a command, return the reply (g_free) or NULL; "FAIL" replies are returned as NULL */
static char *wpa(const char *fmt, ...) G_GNUC_PRINTF(1, 2);
static char *wpa(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char *cmd = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    char *ret = NULL;
    for (int attempt = 0; attempt < 2 && !ret; attempt++) {
        if (!ctrl_open()) break;
        if (send(ctrl_fd, cmd, strlen(cmd), 0) < 0) { ctrl_close(); continue; }
        static char buf[16384];
        for (;;) {
            struct pollfd p = {ctrl_fd, POLLIN, 0};
            if (poll(&p, 1, 5000) <= 0) { ctrl_close(); break; }
            ssize_t n = recv(ctrl_fd, buf, sizeof buf - 1, 0);
            if (n < 0) { ctrl_close(); break; }
            buf[n] = 0;
            if (buf[0] == '<') continue;        /* unsolicited event (not attached, but be safe) */
            ret = g_strdup(buf);
            break;
        }
        if (!ret && ctrl_fd >= 0) break;       /* timeout on a live socket: give up */
    }
    g_free(cmd);
    if (ret) g_strchomp(ret);
    if (ret && (g_str_has_prefix(ret, "FAIL") || g_str_has_prefix(ret, "UNKNOWN COMMAND"))) {
        g_free(ret);
        ret = NULL;
    }
    return ret;
}

static gboolean wpa_ok(const char *fmt, ...) G_GNUC_PRINTF(1, 2);
static gboolean wpa_ok(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char *cmd = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    char *r = wpa("%s", cmd);
    gboolean ok = r && strcmp(r, "OK") == 0;
    g_free(r);
    g_free(cmd);
    return ok;
}

/* wpa_supplicant prints SSIDs with printf_encode(): \\ \" \e \n \r \t \xNN */
static char *unescape(const char *s) {
    GString *o = g_string_new(NULL);
    for (; *s; s++) {
        if (*s != '\\' || !s[1]) { g_string_append_c(o, *s); continue; }
        s++;
        switch (*s) {
        case 'n': g_string_append_c(o, '\n'); break;
        case 'r': g_string_append_c(o, '\r'); break;
        case 't': g_string_append_c(o, '\t'); break;
        case 'e': g_string_append_c(o, 27); break;
        case 'x':
            if (g_ascii_isxdigit(s[1]) && g_ascii_isxdigit(s[2])) {
                g_string_append_c(o, (char)(g_ascii_xdigit_value(s[1]) * 16 + g_ascii_xdigit_value(s[2])));
                s += 2;
            }
            break;
        default: g_string_append_c(o, *s);
        }
    }
    if (!g_utf8_validate(o->str, -1, NULL)) {
        char *v = g_utf8_make_valid(o->str, -1);
        g_string_free(o, TRUE);
        return v;
    }
    return g_string_free(o, FALSE);
}

static GHashTable *status(void) {   /* NULL if wpa_supplicant is not reachable */
    char *out = wpa("STATUS");
    if (!out) return NULL;
    GHashTable *d = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    char **lines = g_strsplit(out, "\n", -1);
    for (char **l = lines; *l; l++) {
        char *eq = strchr(*l, '=');
        if (!eq) continue;
        *eq = 0;
        g_hash_table_insert(d, g_strdup(*l), strcmp(*l, "ssid") == 0 ? unescape(eq + 1) : g_strdup(eq + 1));
    }
    g_strfreev(lines);
    g_free(out);
    return d;
}

static const char *st_get(GHashTable *st, const char *k) {
    const char *v = st ? g_hash_table_lookup(st, k) : NULL;
    return v ? v : "";
}

typedef struct {
    char *ssid;
    int has_signal, signal, freq;
    char *flags;
    char *saved_id;      /* NULL if not saved */
    char *saved_flags;
} Net;

static void net_free(gpointer p) {
    Net *n = p;
    g_free(n->ssid); g_free(n->flags); g_free(n->saved_id); g_free(n->saved_flags);
    g_free(n);
}

static Net *net_copy(const Net *n) {
    Net *c = g_new0(Net, 1);
    *c = *n;
    c->ssid = g_strdup(n->ssid); c->flags = g_strdup(n->flags);
    c->saved_id = g_strdup(n->saved_id); c->saved_flags = g_strdup(n->saved_flags);
    return c;
}

/* best BSS per SSID, strongest first */
static GPtrArray *scan_results(void) {
    GPtrArray *res = g_ptr_array_new_with_free_func(net_free);
    char *out = wpa("SCAN_RESULTS");
    if (!out) return res;
    GHashTable *best = g_hash_table_new(g_str_hash, g_str_equal);
    char **lines = g_strsplit(out, "\n", -1);
    for (char **l = lines + (lines[0] ? 1 : 0); *l; l++) {
        char **p = g_strsplit(*l, "\t", 5);
        if (g_strv_length(p) == 5 && p[4][0] && !g_str_has_prefix(p[4], "\\x00")) {
            char *ssid = unescape(p[4]);
            int sig = atoi(p[2]), freq = atoi(p[1]);
            Net *old = g_hash_table_lookup(best, ssid);
            if (!old || sig > old->signal) {
                if (!old) {
                    old = g_new0(Net, 1);
                    old->ssid = g_strdup(ssid);
                    g_ptr_array_add(res, old);
                    g_hash_table_insert(best, old->ssid, old);
                }
                old->has_signal = 1; old->signal = sig; old->freq = freq;
                g_free(old->flags);
                old->flags = g_strdup(p[3]);
            }
            g_free(ssid);
        }
        g_strfreev(p);
    }
    g_strfreev(lines);
    g_free(out);
    g_hash_table_destroy(best);
    return res;
}

/* ssid -> Net (saved_id, saved_flags) */
static GHashTable *saved_networks(void) {
    GHashTable *h = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, net_free);
    char *out = wpa("LIST_NETWORKS");
    if (!out) return h;
    char **lines = g_strsplit(out, "\n", -1);
    for (char **l = lines + (lines[0] ? 1 : 0); *l; l++) {
        char **p = g_strsplit(*l, "\t", 4);
        if (g_strv_length(p) >= 2) {
            Net *n = g_new0(Net, 1);
            n->ssid = unescape(p[1]);
            n->saved_id = g_strdup(p[0]);
            n->saved_flags = g_strdup(g_strv_length(p) > 3 ? p[3] : "");
            g_hash_table_replace(h, n->ssid, n);
        }
        g_strfreev(p);
    }
    g_strfreev(lines);
    g_free(out);
    return h;
}

typedef enum { SEC_OPEN, SEC_PSK, SEC_SAE, SEC_EAP, SEC_WEP } Sec;

static Sec security(const char *f) {
    if (strstr(f, "SAE") && !strstr(f, "PSK")) return SEC_SAE;
    if (strstr(f, "PSK")) return SEC_PSK;
    if (strstr(f, "EAP")) return SEC_EAP;
    if (strstr(f, "WEP")) return SEC_WEP;
    return SEC_OPEN;
}

static int bars(int sig) {
    return sig >= -55 ? 4 : sig >= -65 ? 3 : sig >= -75 ? 2 : sig >= -85 ? 1 : 0;
}

static const char *band(int freq) { return freq >= 4900 ? "5 GHz" : "2,4 GHz"; }

static char *ip_addr(void) {
    struct ifaddrs *ifa, *i;
    char *r = NULL;
    if (getifaddrs(&ifa) < 0) return NULL;
    for (i = ifa; i; i = i->ifa_next)
        if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && strcmp(i->ifa_name, IFNAME) == 0) {
            char b[INET_ADDRSTRLEN];
            inet_ntop(AF_INET, &((struct sockaddr_in *)i->ifa_addr)->sin_addr, b, sizeof b);
            r = g_strdup(b);
            break;
        }
    freeifaddrs(ifa);
    return r;
}

static gboolean wifi_off(void) { return access(OFF_FLAG, F_OK) == 0; }

/* ------------------------------------------------------------------ look */
#define C_BG 0x1e1e1e
#define C_ROW 0x2c2c2c
#define C_CUR 0x283d5a
#define C_ACTIVE 0x3584e4
#define C_TXT 0xf0f0f0
#define C_SUB 0xb8b8b8
#define C_DIM 0x707070
#define C_SECTION 0x8ab4f8
#define C_ERR 0xff7b72
#define C_DANGER 0xe01b24
#define PT 10.0
#define PT_HEAD 13.0
#define PT_SUB 8.5
#define ROW_H 104
#define BTN_H 96
#define ICON 48

/* ------------------------------------------------------------------ state */
enum { PAGE_LIST, PAGE_PASSWORD, PAGE_DETAIL };
static int page = PAGE_LIST;
static GPtrArray *results;        /* Net*, last scan */
static GPtrArray *nets;           /* Net*, shown "in range" (results + saved info), sorted */
static GPtrArray *away;           /* Net*, saved but not in range */
static GPtrArray *grave;          /* arrays replaced since the last frame (tap targets may point into them) */
static char *current;             /* connected SSID or NULL */
static int have_wpa;              /* wpa_supplicant reachable */
static int is_off;
static char *status1, *status2;
static int status_ok;             /* connected: blue status card */
static char *message;
static int message_error;
static int switch_busy;
static lui_scroll list_scroll;
static Net *det_net;
static char *det_info;
static char *pw_ssid;             /* NULL = hidden network */
static Sec pw_sec;
static lui_entry_t ssid_entry, pw_entry;
static int show_pw;
static struct {
    int active;
    char *ssid, *id;
    int is_new, seen_hs, ticks;
} conn;

static void set_message(const char *text, int error) {
    g_free(message);
    message = text && *text ? g_strdup(text) : NULL;
    message_error = error;
    lui_redraw();
}

static void bury(GPtrArray *a) { if (a) g_ptr_array_add(grave, a); }

/* ------------------------------------------------------------------ model */
static gint cmp_net(gconstpointer a, gconstpointer b) {
    const Net *x = *(Net *const *)a, *y = *(Net *const *)b;
    int xc = current && strcmp(x->ssid, current) == 0, yc = current && strcmp(y->ssid, current) == 0;
    if (xc != yc) return yc - xc;
    if (!!x->saved_id != !!y->saved_id) return !!y->saved_id - !!x->saved_id;
    return y->signal - x->signal;
}

static gint cmp_ssid(gconstpointer a, gconstpointer b) {
    return g_utf8_collate((*(Net *const *)a)->ssid, (*(Net *const *)b)->ssid);
}

static void refresh(void) {
    is_off = wifi_off();
    GHashTable *st = is_off ? NULL : status();
    have_wpa = st != NULL;
    g_clear_pointer(&current, g_free);
    g_free(status1); g_free(status2);
    status_ok = 0;
    const char *state = st_get(st, "wpa_state");
    if (is_off) {
        status1 = g_strdup("Wi-Fi är avstängt");
        status2 = g_strdup("Slå på med knappen uppe till höger");
    } else if (!st) {
        status1 = g_strdup("Wi-Fi startar…");
        status2 = g_strdup("Väntar på wpa_supplicant");
    } else if (!strcmp(state, "COMPLETED")) {
        status_ok = 1;
        current = g_strdup(st_get(st, "ssid"));
        char *ip = *st_get(st, "ip_address") ? g_strdup(st_get(st, "ip_address")) : ip_addr();
        int freq = atoi(st_get(st, "freq"));
        status1 = g_strdup_printf("Ansluten till %s", current);
        status2 = g_strdup_printf("%s%s%s", ip ? ip : "Hämtar IP-adress…", freq ? "  ·  " : "", freq ? band(freq) : "");
        g_free(ip);
    } else if (conn.active) {
        status1 = g_strdup_printf("Ansluter till %s…", conn.ssid);
        const char *s2 = "Söker";
        if (!strcmp(state, "ASSOCIATING") || !strcmp(state, "ASSOCIATED")) s2 = "Kontaktar routern";
        else if (!strcmp(state, "4WAY_HANDSHAKE") || !strcmp(state, "GROUP_HANDSHAKE")) s2 = "Kontrollerar lösenordet";
        status2 = g_strdup(s2);
    } else {
        status1 = g_strdup("Inte ansluten");
        status2 = g_strdup(strcmp(state, "SCANNING") ? "Välj ett nätverk nedan" : "Söker…");
    }
    if (st) g_hash_table_destroy(st);

    GHashTable *saved = have_wpa ? saved_networks() : g_hash_table_new_full(g_str_hash, g_str_equal, NULL, net_free);
    GPtrArray *n = g_ptr_array_new_with_free_func(net_free), *a = g_ptr_array_new_with_free_func(net_free);
    GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);
    if (!is_off)
        for (guint i = 0; i < results->len; i++) {
            Net *x = net_copy(g_ptr_array_index(results, i));
            Net *s = g_hash_table_lookup(saved, x->ssid);
            if (s) { x->saved_id = g_strdup(s->saved_id); x->saved_flags = g_strdup(s->saved_flags); }
            g_ptr_array_add(n, x);
            g_hash_table_add(seen, x->ssid);
        }
    g_ptr_array_sort(n, cmp_net);
    GHashTableIter it;
    gpointer k, v;
    g_hash_table_iter_init(&it, saved);
    while (g_hash_table_iter_next(&it, &k, &v))
        if (!g_hash_table_contains(seen, k)) {
            Net *x = net_copy(v);
            g_free(x->flags);
            x->flags = g_strdup("");
            g_ptr_array_add(a, x);
        }
    g_ptr_array_sort(a, cmp_ssid);
    g_hash_table_destroy(seen);
    g_hash_table_destroy(saved);
    bury(nets); bury(away);
    nets = n; away = a;
    lui_redraw();
}

/* ------------------------------------------------------------------ scanning */
static int collect(void *d) {
    GPtrArray *r = scan_results();
    if (r->len || !results->len) {
        bury(results);
        results = r;
    } else {
        g_ptr_array_unref(r);
    }
    if (page == PAGE_LIST) refresh();
    return 0;
}

static void scan(void *d) {
    if (wifi_off()) return;
    g_free(wpa("SCAN"));
    lui_timeout_add(3500, collect, NULL);
}

/* Scanning only when asked ("Sök igen") or while not connected: with the 2012 Riva firmware a scan
 * while associated often fails (hal_start_scan err=5), and the firmware is fragile enough already. */
static void scan_if_disconnected(void) {
    if (have_wpa && !current && !conn.active) scan(NULL);
}

static int periodic_scan(void *d) {
    scan_if_disconnected();
    return 1;
}

/* ------------------------------------------------------------------ connecting */
static void show_list(void) {
    page = PAGE_LIST;
    lui_focus(NULL);
    refresh();
}

static void start_connect(const char *ssid, const char *id, int is_new) {
    set_message(NULL, 0);
    g_free(wpa("SELECT_NETWORK %s", id));     /* disables the others until ENABLE_NETWORK all */
    g_free(conn.ssid); g_free(conn.id);
    conn.active = 1;
    conn.ssid = g_strdup(ssid);
    conn.id = g_strdup(id);
    conn.is_new = is_new;
    conn.seen_hs = 0;
    conn.ticks = 0;
    refresh();
}

static void finish_connect(int ok, const char *why) {
    conn.active = 0;
    if (ok) {
        g_free(wpa("ENABLE_NETWORK all"));
        g_free(wpa("SAVE_CONFIG"));
        char *argv[] = {HELPER, "dhcp", NULL};
        lui_spawn(argv, NULL, NULL);
        set_message(NULL, 0);
    } else {
        if (conn.is_new) g_free(wpa("REMOVE_NETWORK %s", conn.id));
        g_free(wpa("ENABLE_NETWORK all"));
        g_free(wpa("REASSOCIATE"));
        char *m = g_strdup_printf("Kunde inte ansluta till %s: %s", conn.ssid, why);
        set_message(m, 1);
        g_free(m);
    }
    refresh();
}

static void connect_new(const char *ssid, Sec sec, const char *pw, int hidden) {
    char *id = wpa("ADD_NETWORK");
    if (!id || !g_ascii_isdigit(id[0])) {
        g_free(id);
        set_message("Kunde inte prata med wpa_supplicant.", 1);
        return;
    }
    size_t len = strlen(ssid);
    char *hex = g_malloc(len * 2 + 1);
    for (size_t i = 0; i < len; i++) sprintf(hex + 2 * i, "%02x", (unsigned char)ssid[i]);
    hex[len * 2] = 0;
    int ok = wpa_ok("SET_NETWORK %s ssid %s", id, hex);
    g_free(hex);
    if (sec == SEC_OPEN) {
        ok &= wpa_ok("SET_NETWORK %s key_mgmt NONE", id);
    } else if (sec == SEC_SAE) {
        ok &= wpa_ok("SET_NETWORK %s key_mgmt SAE", id);
        ok &= wpa_ok("SET_NETWORK %s ieee80211w 2", id);
        ok &= wpa_ok("SET_NETWORK %s sae_password \"%s\"", id, pw);
    } else {
        ok &= wpa_ok("SET_NETWORK %s key_mgmt WPA-PSK", id);
        ok &= wpa_ok("SET_NETWORK %s psk \"%s\"", id, pw);
    }
    if (hidden) ok &= wpa_ok("SET_NETWORK %s scan_ssid 1", id);
    if (!ok) {
        g_free(wpa("REMOVE_NETWORK %s", id));
        g_free(id);
        set_message("Ogiltigt nätverksnamn eller lösenord.", 1);
        return;
    }
    start_connect(ssid, id, 1);
    g_free(id);
}

static int tick(void *d) {
    if (page != PAGE_LIST) return 1;
    if (conn.active) {
        conn.ticks++;
        GHashTable *st = status();
        const char *state = st_get(st, "wpa_state");
        int done = !strcmp(state, "COMPLETED") && !strcmp(st_get(st, "ssid"), conn.ssid);
        if (!strcmp(state, "4WAY_HANDSHAKE") || !strcmp(state, "GROUP_HANDSHAKE")) conn.seen_hs = 1;
        if (st) g_hash_table_destroy(st);
        if (done) { finish_connect(1, NULL); return 1; }
        GHashTable *saved = saved_networks();
        Net *s = g_hash_table_lookup(saved, conn.ssid);
        int temp_disabled = s && strstr(s->saved_flags, "TEMP-DISABLED");
        g_hash_table_destroy(saved);
        if (temp_disabled) { finish_connect(0, conn.seen_hs ? "fel lösenord?" : "routern svarar inte"); return 1; }
        if (conn.ticks >= 15) {            /* 30 s */
            finish_connect(0, conn.seen_hs ? "fel lösenord?" : "hittades inte eller svarar inte");
            return 1;
        }
    }
    refresh();
    return 1;
}

/* ------------------------------------------------------------------ actions */
static void ask_password(const char *ssid, Sec sec) {
    g_free(pw_ssid);
    pw_ssid = g_strdup(ssid);
    pw_sec = sec;
    g_string_truncate(ssid_entry.text, 0);
    g_string_truncate(pw_entry.text, 0);
    show_pw = 0;
    pw_entry.show = 0;
    page = PAGE_PASSWORD;
    lui_focus(ssid ? &pw_entry : &ssid_entry);
    lui_redraw();
}

static int pw_valid(void) {
    size_t len = pw_entry.text->len;
    return (len >= 8 && len <= 63) || (!pw_ssid && len == 0);
}

static void on_text_changed(void *d) { lui_redraw(); }

static void on_password_ok(void *d) {
    if (!pw_valid()) return;
    char *ssid = pw_ssid ? g_strdup(pw_ssid) : g_strstrip(g_strdup(ssid_entry.text->str));
    if (!*ssid) {
        g_free(ssid);
        lui_focus(&ssid_entry);
        return;
    }
    char *pw = g_strdup(pw_entry.text->str);
    Sec sec = *pw ? pw_sec : SEC_OPEN;
    int hidden = pw_ssid == NULL;
    memset(pw_entry.text->str, 0, pw_entry.text->len);
    g_string_truncate(pw_entry.text, 0);
    show_list();
    connect_new(ssid, sec, pw, hidden);
    memset(pw, 0, strlen(pw));
    g_free(pw);
    g_free(ssid);
}

static void on_ssid_activate(void *d) { lui_focus(&pw_entry); }

static void show_detail(Net *n) {
    if (det_net) net_free(det_net);
    det_net = net_copy(n);
    int cur = current && strcmp(n->ssid, current) == 0;
    GString *info = g_string_new(NULL);
    if (cur) {
        g_string_append(info, "Ansluten");
        GHashTable *st = status();
        char *ip = *st_get(st, "ip_address") ? g_strdup(st_get(st, "ip_address")) : ip_addr();
        if (ip) g_string_append_printf(info, "\nIP-adress: %s", ip);
        g_free(ip);
        if (st) g_hash_table_destroy(st);
        g_string_append_c(info, '\n');
    }
    if (n->has_signal)
        g_string_append_printf(info, "Signal: %s (%d dBm), %s", SIG_TEXT[bars(n->signal)], n->signal, band(n->freq));
    else
        g_string_append(info, "Inte i närheten just nu");
    if (n->saved_id && strstr(n->saved_flags, "TEMP-DISABLED"))
        g_string_append(info, "\nSenaste försöket misslyckades – fel lösenord? Glöm nätverket och anslut igen.");
    g_free(det_info);
    det_info = g_string_free(info, FALSE);
    page = PAGE_DETAIL;
    lui_redraw();
}

static void on_row(void *data) {
    Net *n = data;
    set_message(NULL, 0);
    if (n->saved_id || (current && strcmp(n->ssid, current) == 0)) {
        show_detail(n);
        return;
    }
    Sec sec = security(n->flags ? n->flags : "");
    if (sec == SEC_EAP || sec == SEC_WEP) {
        char *m = g_strdup_printf("%s använder %s, som inte stöds här än.", n->ssid,
                                  sec == SEC_EAP ? "företagsinloggning (802.1X)" : "WEP");
        set_message(m, 1);
        g_free(m);
        return;
    }
    if (sec == SEC_OPEN) connect_new(n->ssid, SEC_OPEN, NULL, 0);
    else ask_password(n->ssid, sec);
}

static void on_det_connect(void *d) {
    char *ssid = g_strdup(det_net->ssid), *id = g_strdup(det_net->saved_id);
    show_list();
    start_connect(ssid, id, 0);
    g_free(ssid); g_free(id);
}

static void on_disconnect(void *d) {
    g_free(wpa("DISCONNECT"));
    show_list();
    set_message("Frånkopplad. Ansluter igen automatiskt efter omstart eller när du väljer ett nätverk.", 0);
}

static void on_forget(void *d) {
    char *ssid = g_strdup(det_net->ssid);
    g_free(wpa("REMOVE_NETWORK %s", det_net->saved_id));
    g_free(wpa("SAVE_CONFIG"));
    if (current && strcmp(ssid, current) == 0) g_free(wpa("REASSOCIATE"));
    show_list();
    char *m = g_strdup_printf("%s glömdes.", ssid);
    set_message(m, 0);
    g_free(m); g_free(ssid);
}

static int delayed_scan(void *d) { scan(NULL); return 0; }

static void on_helper_done(int status_, void *data) {
    int on = GPOINTER_TO_INT(data);
    ctrl_close();                       /* wpa_supplicant was restarted or stopped */
    switch_busy = 0;
    set_message(NULL, 0);
    refresh();
    if (on) lui_timeout_add(2000, delayed_scan, NULL);
}

static void on_switch(void *d) {
    int on = wifi_off();                /* tapping flips the current state */
    switch_busy = 1;
    bury(results);
    results = g_ptr_array_new_with_free_func(net_free);
    set_message(on ? "Slår på Wi-Fi…" : "Stänger av Wi-Fi…", 0);
    char *argv[] = {HELPER, on ? "on" : "off", NULL};
    if (lui_spawn(argv, on_helper_done, GINT_TO_POINTER(on)) < 0) on_helper_done(0, GINT_TO_POINTER(on));
}

static void on_hidden(void *d) { ask_password(NULL, SEC_PSK); }
static void on_close(void *d) { lui_quit(); }
static void on_back(void *d) { show_list(); }
static void on_show_pw(void *d) { show_pw = !show_pw; pw_entry.show = show_pw; lui_redraw(); }

static int on_key(unsigned long ks) {
    if (ks == XK_Escape) {
        if (page != PAGE_LIST) show_list();
        else lui_quit();
        return 1;
    }
    return 0;
}

static void on_usr1(void *d) {
    show_list();
    lui_present();
    collect(NULL);             /* the last scan results wpa_supplicant has */
    scan_if_disconnected();
}

/* ------------------------------------------------------------------ drawing */
static double header(cairo_t *cr, const char *title, int w) {
    lui_text(cr, 20, 0, w - 160, 72, title, PT_HEAD, C_TXT, LUI_BOLD | LUI_ELLIPSIZE | LUI_VCENTER);
    return 72;
}

static void flat_button(cairo_t *cr, double x, double y, double w, double h, const char *text,
                        unsigned bg, unsigned pressed_bg, int sensitive, lui_cb cb, void *data) {
    int pr = sensitive && lui_pressed(x, y, w, h);
    lui_rect(cr, x, y, w, h, pr ? pressed_bg : bg);
    lui_text(cr, x + 8, y, w - 16, h, text, PT, sensitive ? C_TXT : C_DIM,
             LUI_BOLD | LUI_CENTER | LUI_VCENTER | LUI_ELLIPSIZE);
    if (sensitive) lui_hit(x, y, w, h, cb, data);
}

static void bottom_buttons(cairo_t *cr, int w, int h, int n, const char **labels, lui_cb *cbs, int *sens) {
    double bw = (w - 2.0 * (n - 1)) / n;
    for (int i = 0; i < n; i++)
        flat_button(cr, i * (bw + 2), h - BTN_H, bw, BTN_H, labels[i], C_ROW, C_ACTIVE, sens ? sens[i] : 1, cbs[i], NULL);
}

static double draw_row(cairo_t *cr, Net *n, double y, int w) {
    if (!lui_scroll_visible(&list_scroll, y, ROW_H)) return ROW_H + 2;   /* off screen: no text layout */
    int cur = current && strcmp(n->ssid, current) == 0;
    int pr = lui_pressed(0, y, w, ROW_H);
    lui_rect(cr, 0, y, w, ROW_H, pr ? C_ACTIVE : cur ? C_CUR : C_ROW);
    lui_icon(cr, n->has_signal ? SIGNAL_ICONS[bars(n->signal)] : "network-wireless-offline-symbolic",
             16, y + (ROW_H - ICON) / 2, ICON, C_TXT);
    int has_sec = n->flags && *n->flags;
    Sec sec = has_sec ? security(n->flags) : SEC_OPEN;
    GString *sub = g_string_new(NULL);
#define PART(s) do { if (sub->len) g_string_append(sub, "  ·  "); g_string_append(sub, s); } while (0)
    if (cur) PART("Ansluten");
    else if (conn.active && !strcmp(conn.ssid, n->ssid)) PART("Ansluter…");
    else if (n->saved_id) PART(strstr(n->saved_flags, "TEMP-DISABLED") ? "Sparat – fel lösenord?" : "Sparat");
    if (has_sec) {
        static const char *names[] = {"Öppet", "Lösenord", "WPA3", "Företag (stöds ej)", "WEP (stöds ej)"};
        PART(names[sec]);
    }
    if (n->freq) PART(band(n->freq));
#undef PART
    int locked = has_sec && sec != SEC_OPEN;
    double tx = 16 + ICON + 18, tw = w - tx - 16 - (locked ? 44 : 0);
    int h1 = lui_text_height(n->ssid, PT, tw, LUI_BOLD | LUI_ELLIPSIZE);
    int h2 = lui_text_height(sub->str, PT_SUB, tw, LUI_ELLIPSIZE);
    double ty = y + (ROW_H - h1 - h2) / 2;
    lui_text(cr, tx, ty, tw, 0, n->ssid, PT, C_TXT, LUI_BOLD | LUI_ELLIPSIZE);
    lui_text(cr, tx, ty + h1, tw, 0, sub->str, PT_SUB, C_SUB, LUI_ELLIPSIZE);
    g_string_free(sub, TRUE);
    if (locked) lui_icon(cr, "changes-prevent-symbolic", w - 16 - 28, y + (ROW_H - 28) / 2, 28, C_SUB);
    lui_hit(0, y, w, ROW_H, on_row, n);
    return ROW_H + 2;
}

static double section(cairo_t *cr, const char *text, double y, int w) {
    int h = lui_text(cr, 20, y + 16, w - 40, 0, text, PT_SUB, C_SECTION, LUI_BOLD);
    return 16 + h + 6;
}

static void draw_list(cairo_t *cr, int w, int h) {
    double y = header(cr, "Wi-Fi", w);
    lui_switch(cr, w - 20 - 96, (72 - 48) / 2, !is_off, !switch_busy, on_switch, NULL);
    /* status card */
    int h1 = lui_text_height(status1, PT, w - 40, LUI_BOLD | LUI_ELLIPSIZE);
    int h2 = lui_text_height(status2, PT_SUB, w - 40, LUI_ELLIPSIZE);
    double sh = 14 + h1 + h2 + 14;
    lui_rect(cr, 0, y, w, sh, status_ok ? C_CUR : C_ROW);
    lui_text(cr, 20, y + 14, w - 40, 0, status1, PT, C_TXT, LUI_BOLD | LUI_ELLIPSIZE);
    lui_text(cr, 20, y + 14 + h1, w - 40, 0, status2, PT_SUB, C_SUB, LUI_ELLIPSIZE);
    y += sh;
    if (message) {
        int mh = lui_text(cr, 20, y + 10, w - 40, 0, message, message_error ? PT : PT_SUB,
                          message_error ? C_ERR : C_SUB, LUI_WRAP);
        y += 10 + mh + 6;
    }
    /* network list */
    lui_scroll_begin(cr, &list_scroll, 0, y, w, h - BTN_H - y);
    double cy = 0;
    if (!is_off) {
        if (nets && nets->len) {
            cy += section(cr, "Nätverk i närheten", cy, w);
            for (guint i = 0; i < nets->len; i++) cy += draw_row(cr, g_ptr_array_index(nets, i), cy, w);
        }
        if (away && away->len) {
            cy += section(cr, "Sparade, inte i närheten", cy, w);
            for (guint i = 0; i < away->len; i++) cy += draw_row(cr, g_ptr_array_index(away, i), cy, w);
        }
        if ((!nets || !nets->len) && (!away || !away->len) && have_wpa)
            cy += 40 + lui_text(cr, 40, 40, w - 80, 0, "Söker efter nätverk…", PT, 0x909090, 0);
    }
    lui_scroll_end(cr, &list_scroll, cy);
    static const char *labels[] = {"Sök igen", "Dolt nätverk", "Stäng"};
    lui_cb cbs[] = {scan, on_hidden, on_close};
    int sens[] = {have_wpa, have_wpa, 1};
    bottom_buttons(cr, w, h, 3, labels, cbs, sens);
}

static void draw_password(cairo_t *cr, int w, int h) {
    /* the on-screen keyboard docks over the bottom 420 px: keep everything near the top */
    double y = header(cr, pw_ssid ? pw_ssid : "Dolt nätverk", w);
    if (!pw_ssid) {
        y += section(cr, "Nätverkets namn (SSID)", y - 16, w) - 16;
        lui_entry(cr, &ssid_entry, 20, y, w - 40, 80, 12);
        y += 80 + 8;
    }
    y += section(cr, "Lösenord", y - 16, w) - 16;
    lui_entry(cr, &pw_entry, 20, y, w - 40, 80, 12);
    y += 80 + 8;
    /* "show password" check box */
    int pr = lui_pressed(20, y, w - 40, 64);
    lui_round_rect(cr, 24, y + 14, 36, 36, 6, pr ? C_ACTIVE : 0x5a5a5a);
    lui_round_rect(cr, 27, y + 17, 30, 30, 4, show_pw ? C_ACTIVE : C_ROW);
    if (show_pw) {
        lui_color(cr, C_TXT);
        cairo_set_line_width(cr, 4);
        cairo_move_to(cr, 33, y + 32); cairo_line_to(cr, 40, y + 40); cairo_line_to(cr, 52, y + 24);
        cairo_stroke(cr);
    }
    lui_text(cr, 76, y, w - 96, 64, "Visa lösenord", PT, C_TXT, LUI_VCENTER);
    lui_hit(20, y, w - 40, 64, on_show_pw, NULL);
    y += 64;
    const char *hint = NULL;
    if (!pw_ssid) hint = "Lämna tomt om nätverket är öppet.";
    else if (pw_entry.text->len && !pw_valid()) hint = "Lösenordet ska vara 8–63 tecken.";
    if (hint) y += lui_text(cr, 20, y, w - 40, 0, hint, PT_SUB, C_SUB, LUI_WRAP) + 4;
    y += 16;
    double bw = (w - 2) / 2.0;
    flat_button(cr, 0, y, bw, BTN_H, "Avbryt", C_ROW, C_ACTIVE, 1, on_back, NULL);
    flat_button(cr, bw + 2, y, bw, BTN_H, "Anslut", C_ACTIVE, 0x1c5fb0, pw_valid(), on_password_ok, NULL);
}

static void draw_detail(cairo_t *cr, int w, int h) {
    double y = header(cr, det_net ? det_net->ssid : "", w);
    y += lui_text(cr, 20, y, w - 40, 0, det_info ? det_info : "", PT_SUB, C_SUB, LUI_WRAP) + 20;
    int cur = det_net && current && !strcmp(det_net->ssid, current);
    if (!cur && det_net && det_net->saved_id && det_net->has_signal) {
        flat_button(cr, 20, y, w - 40, BTN_H, "Anslut", C_ROW, C_ACTIVE, 1, on_det_connect, NULL);
        y += BTN_H + 2;
    }
    if (cur) {
        flat_button(cr, 20, y, w - 40, BTN_H, "Koppla från", C_ROW, C_ACTIVE, 1, on_disconnect, NULL);
        y += BTN_H + 2;
    }
    if (det_net && det_net->saved_id) {
        flat_button(cr, 20, y, w - 40, BTN_H, "Glöm nätverket", C_ROW, C_DANGER, 1, on_forget, NULL);
        y += BTN_H + 2;
    }
    static const char *labels[] = {"Tillbaka"};
    lui_cb cbs[] = {on_back};
    bottom_buttons(cr, w, h, 1, labels, cbs, NULL);
}

static void draw(cairo_t *cr, int w, int h) {
    g_ptr_array_set_size(grave, 0);    /* replaced arrays: the previous frame's tap targets are gone now */
    switch (page) {
    case PAGE_LIST: draw_list(cr, w, h); break;
    case PAGE_PASSWORD: draw_password(cr, w, h); break;
    case PAGE_DETAIL: draw_detail(cr, w, h); break;
    }
}

int main(int argc, char **argv) {
    if (lui_single_instance("lumia-wifi")) return 0;
    if (lui_init("lumia-wifi", "Wi-Fi")) return 1;
    lui_set_icon("nm-device-wireless");
    grave = g_ptr_array_new_with_free_func((GDestroyNotify)g_ptr_array_unref);
    results = g_ptr_array_new_with_free_func(net_free);
    ssid_entry.text = g_string_new(NULL);
    ssid_entry.max_bytes = 32;
    ssid_entry.changed = on_text_changed;
    ssid_entry.activate = on_ssid_activate;
    pw_entry.text = g_string_new(NULL);
    pw_entry.password = 1;
    pw_entry.max_bytes = 63;
    pw_entry.changed = on_text_changed;
    pw_entry.activate = on_password_ok;
    lui_set_draw(draw);
    lui_set_key_handler(on_key);
    lui_on_signal(SIGUSR1, on_usr1, NULL);
    refresh();
    collect(NULL);             /* show the last scan results right away, without a new scan */
    scan_if_disconnected();
    lui_timeout_add(2000, tick, NULL);
    lui_timeout_add(15000, periodic_scan, NULL);
    lui_run();
    ctrl_close();
    return 0;
}
