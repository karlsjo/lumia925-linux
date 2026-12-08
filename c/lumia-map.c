/* lumia-map: a simple map for the Lumia 925 with the phone's own GPS.
 *
 * Map: OpenStreetMap tiles (tile.openstreetmap.org, drawn 1.5x for the 768 px / 4.7" screen), fetched
 * by two worker threads with libcurl and cached on disk in ~/.cache/lumia-map/z/x/y.png. While a tile
 * loads, its parent tile is shown magnified. Drag with a finger to pan (lumia-touchd sends drags and
 * flings as smooth scrolling), buttons zoom and centre on the position.
 *
 * GPS: the modem's QMI LOC service (16) over QRTR (libqrtr), no gpsd/libqmi: register for position
 * reports + NMEA, start a 1 s periodic session. The session belongs to this process's QRTR socket and
 * ends when the app exits, so the GPS only runs while the map is open. Needs the modem running
 * (modem/tools/modem-up.sh).
 *
 * Map data (c) OpenStreetMap contributors, ODbL; the tile usage policy asks for an identifying
 * User-Agent and for caching, both done here. */
#include "lui.h"
#include <curl/curl.h>
#include <errno.h>
#include <signal.h>
#include <libqrtr.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define TILE 256
#define SCALE 1.5                 /* screen px per tile px */
#define MINZ 3
#define MAXZ 19
#define CACHE_MAX 160             /* tiles kept in memory (256x256x4 = 256 KB each) */
#define WORKERS 2
#define TILE_URL "https://tile.openstreetmap.org/%d/%d/%d.png"
#define USER_AGENT "lumia-map/1.0 (Lumia 925 Linux hobby port; low volume, cached)"
#define LOC_SERVICE 16

#define C_TXT 0xf0f0f0
#define C_SUB 0xb8b8b8
#define C_BTN 0x2c2c2c
#define C_BTN_PR 0x3584e4
#define C_POS 0x3584e4
#define PT 10.0
#define PT_SUB 8.5

/* ------------------------------------------------------------------ view */
static int z = 10;
static double cx, cy;            /* view centre, world px at zoom z (TILE units) */
static int follow = 1;           /* keep the GPS position centred */
static int view_dirty;
static char *conf_path;

static double world(int zoom) { return (double)TILE * (1 << zoom); }
static double lon2x(double lon, int zoom) { return (lon + 180.0) / 360.0 * world(zoom); }
static double lat2y(double lat, int zoom) {
    double r = lat * M_PI / 180.0;
    return (1.0 - log(tan(r) + 1.0 / cos(r)) / M_PI) / 2.0 * world(zoom);
}
static double x2lon(double x, int zoom) { return x / world(zoom) * 360.0 - 180.0; }
static double y2lat(double y, int zoom) {
    double n = M_PI - 2.0 * M_PI * y / world(zoom);
    return 180.0 / M_PI * atan(0.5 * (exp(n) - exp(-n)));
}

static void clamp_view(void) {
    double W = world(z);
    cx = fmod(cx, W);
    if (cx < 0) cx += W;
    if (cy < 0) cy = 0;
    if (cy > W) cy = W;
}

static void set_center(double lat, double lon) {
    cx = lon2x(lon, z);
    cy = lat2y(lat, z);
    clamp_view();
}

static void load_view(void) {
    double lat = 59.3293, lon = 18.0686;   /* Stockholm until the first fix */
    int zz = 10;
    FILE *f = fopen(conf_path, "r");
    if (f) {
        if (fscanf(f, "%lf %lf %d", &lat, &lon, &zz) != 3) { lat = 59.3293; lon = 18.0686; zz = 10; }
        fclose(f);
    }
    z = zz < MINZ ? MINZ : zz > MAXZ ? MAXZ : zz;
    set_center(lat, lon);
}

static void save_view(void) {
    FILE *f = fopen(conf_path, "w");
    if (!f) return;
    fprintf(f, "%.6f %.6f %d\n", y2lat(cy, z), x2lon(cx, z), z);
    fclose(f);
    view_dirty = 0;
}

static int save_tick(void *d) {
    if (view_dirty) save_view();
    return 1;
}

/* ------------------------------------------------------------------ tiles */
enum { T_QUEUED, T_OK, T_FAILED };
typedef struct {
    cairo_surface_t *img;
    int state;
    unsigned used;               /* frame number of the last frame that wanted it */
    gint64 failed_at;
} Tile;

typedef struct { int z, x, y; cairo_surface_t *img; } TileJob;

static GHashTable *tiles;        /* gint64 key -> Tile* */
static GAsyncQueue *jobs;
static unsigned frame_no;
static char *cache_dir;

static gint64 tkey(int tz, int tx, int ty) { return ((gint64)tz << 50) | ((gint64)tx << 25) | ty; }

static void tile_free(gpointer p) {
    Tile *t = p;
    if (t->img) cairo_surface_destroy(t->img);
    g_free(t);
}

static size_t on_body(char *p, size_t sz, size_t n, void *ud) {
    g_byte_array_append(ud, (guint8 *)p, sz * n);
    return sz * n;
}

static void tile_done(void *d) {          /* UI thread */
    TileJob *j = d;
    gint64 k = tkey(j->z, j->x, j->y);
    Tile *t = g_hash_table_lookup(tiles, &k);
    if (!t) {
        t = g_new0(Tile, 1);
        gint64 *kp = g_new(gint64, 1);
        *kp = k;
        g_hash_table_insert(tiles, kp, t);
    }
    if (t->img) cairo_surface_destroy(t->img);
    t->img = j->img;
    t->state = j->img ? T_OK : T_FAILED;
    if (!j->img) t->failed_at = g_get_monotonic_time();
    g_free(j);
    lui_redraw();
}

static gpointer tile_worker(gpointer unused) {
    CURL *c = curl_easy_init();
    curl_easy_setopt(c, CURLOPT_USERAGENT, USER_AGENT);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_body);
    for (;;) {
        TileJob *j = g_async_queue_pop(jobs);
        char *path = g_strdup_printf("%s/%d/%d/%d.png", cache_dir, j->z, j->x, j->y);
        gchar *data = NULL;
        gsize len = 0;
        if (g_file_get_contents(path, &data, &len, NULL) && len > 0) {
            j->img = lui_image_from_data(data, len);
            g_free(data);
        }
        if (!j->img) {
            char url[128];
            snprintf(url, sizeof url, TILE_URL, j->z, j->x, j->y);
            GByteArray *body = g_byte_array_new();
            long code = 0;
            curl_easy_setopt(c, CURLOPT_URL, url);
            curl_easy_setopt(c, CURLOPT_WRITEDATA, body);
            if (curl_easy_perform(c) == CURLE_OK) curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
            if (code == 200 && body->len > 0) {
                j->img = lui_image_from_data(body->data, body->len);
                if (j->img) {
                    char *dir = g_path_get_dirname(path);
                    g_mkdir_with_parents(dir, 0755);
                    g_free(dir);
                    g_file_set_contents(path, (gchar *)body->data, body->len, NULL);
                }
            } else {
                fprintf(stderr, "lumia-map: %s -> %ld\n", url, code);
            }
            g_byte_array_unref(body);
        }
        g_free(path);
        lui_post(tile_done, j);
    }
    return NULL;
}

/* the tile for drawing, or NULL; queues a load if needed */
static cairo_surface_t *tile_get(int tz, int tx, int ty, int request) {
    gint64 k = tkey(tz, tx, ty);
    Tile *t = g_hash_table_lookup(tiles, &k);
    if (t) {
        t->used = frame_no;
        if (t->state == T_FAILED && request && g_get_monotonic_time() - t->failed_at > 30 * G_USEC_PER_SEC) {
            t->state = T_QUEUED;
            TileJob *j = g_new0(TileJob, 1);
            j->z = tz; j->x = tx; j->y = ty;
            g_async_queue_push_front(jobs, j);
        }
        return t->state == T_OK ? t->img : NULL;
    }
    if (!request) return NULL;
    t = g_new0(Tile, 1);
    t->state = T_QUEUED;
    t->used = frame_no;
    gint64 *kp = g_new(gint64, 1);
    *kp = k;
    g_hash_table_insert(tiles, kp, t);
    TileJob *j = g_new0(TileJob, 1);
    j->z = tz; j->x = tx; j->y = ty;
    g_async_queue_push_front(jobs, j);   /* newest first: what is on screen now */
    return NULL;
}

static gboolean evict_one(gpointer k, gpointer v, gpointer d) {
    Tile *t = v;
    return t->used != frame_no && t->state != T_QUEUED;
}

/* ------------------------------------------------------------------ GPS (QMI LOC over QRTR) */
typedef struct {
    int modem;                   /* 0 = LOC service not found, 1 = talking to it */
    int fix;
    int approx;                  /* intermediate report (session still in progress): rough position */
    double lat, lon;
    float acc;                   /* m, circular */
    int seen, used;              /* satellites in view (GSV) / used in the fix (GGA) */
    gint64 utc_ms;
    gint64 at;                   /* monotonic time of the last fix */
} Gps;

static Gps gps;                   /* UI thread copy */

/* zoom level at which the accuracy circle is ~250 px in radius (17 for good fixes) */
static int zoom_for(double lat, double acc) {
    if (acc <= 0) return 16;
    double zz = log2(250.0 * 156543.03392 * cos(lat * M_PI / 180.0) / (acc * SCALE));
    int r = (int)floor(zz);
    return r < MINZ ? MINZ : r > 17 ? 17 : r;
}

static void set_zoom(int nz) {
    double lat = y2lat(cy, z), lon = x2lon(cx, z);
    z = nz;
    set_center(lat, lon);
}

static void gps_update(void *d) {          /* UI thread */
    Gps *g = d;
    int first = g->fix && !gps.fix;
    int sharpened = g->fix && !g->approx && gps.fix && gps.approx;
    gps = *g;
    g_free(g);
    if (gps.fix && follow) {
        if (first || sharpened) set_zoom(zoom_for(gps.lat, gps.acc));
        set_center(gps.lat, gps.lon);
        view_dirty = 1;
    }
    lui_redraw();
}

static void post_gps(const Gps *g) { lui_post(gps_update, g_memdup2(g, sizeof *g)); }

static void loc_send(int fd, unsigned node, unsigned port, int *txn, int msg, const void *tlv, size_t len) {
    unsigned char buf[256];
    buf[0] = 0;                                  /* request */
    buf[1] = *txn & 0xff; buf[2] = *txn >> 8;
    buf[3] = msg & 0xff; buf[4] = msg >> 8;
    buf[5] = len & 0xff; buf[6] = len >> 8;
    memcpy(buf + 7, tlv, len);
    qrtr_sendto(fd, node, port, buf, 7 + len);
    (*txn)++;
}

static size_t put_tlv(unsigned char *p, int type, const void *v, int len) {
    p[0] = type; p[1] = len & 0xff; p[2] = len >> 8;
    memcpy(p + 3, v, len);
    return 3 + len;
}

/* find TLV type in a QMI message body; returns its length or -1 */
static int get_tlv(const unsigned char *b, int len, int type, const unsigned char **val) {
    while (len >= 3) {
        int t = b[0], l = b[1] | b[2] << 8;
        if (3 + l > len) break;
        if (t == type) { *val = b + 3; return l; }
        b += 3 + l; len -= 3 + l;
    }
    return -1;
}

/* satellites actually heard (SNR > 0), per talker (GP = GPS, GL = GLONASS, ...): GSV lists every satellite
 * the almanac expects in view, with an empty SNR field for those not received */
static int heard[4], heard_acc[4];
static int talker(const char *f0) {
    return !strncmp(f0 + 1, "GP", 2) ? 0 : !strncmp(f0 + 1, "GL", 2) ? 1 : !strncmp(f0 + 1, "GA", 2) ? 2 : 3;
}

static void parse_nmea(Gps *g, const char *s) {
    /* $GPGSV,<msgs>,<n>,<in view>,{prn,elev,azim,snr}x4*cs   $GPGGA,time,lat,N,lon,E,<quality>,<used>,... */
    char *star = strchr(s, '*');
    char *body = star ? g_strndup(s, star - s) : g_strdup(s);
    char **f = g_strsplit(body, ",", 0);
    int n = g_strv_length(f);
    if (n > 3 && g_str_has_suffix(f[0], "GSV")) {
        int t = talker(f[0]), msgs = atoi(f[1]), num = atoi(f[2]);
        if (num == 1) heard_acc[t] = 0;
        for (int i = 7; i < n; i += 4)
            if (f[i][0] && atoi(f[i]) > 0) heard_acc[t]++;
        if (num == msgs) heard[t] = heard_acc[t];
        g->seen = heard[0] + heard[1] + heard[2] + heard[3];
    }
    if (n > 7 && g_str_has_suffix(f[0], "GGA")) g->used = atoi(f[7]);
    g_strfreev(f);
    g_free(body);
}

static gpointer gps_thread(gpointer unused) {
    Gps g = { 0 };
    for (;;) {
        int fd = qrtr_open(0);
        unsigned node = 0, port = 0;
        int found = 0, txn = 1;
        if (fd < 0) { g.modem = 0; post_gps(&g); sleep(5); continue; }
        qrtr_new_lookup(fd, LOC_SERVICE, 0, 0);
        gint64 until = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
        while (!found && g_get_monotonic_time() < until) {
            struct pollfd p = { fd, POLLIN, 0 };
            if (poll(&p, 1, 500) <= 0) continue;
            unsigned char buf[4096];
            struct sockaddr_qrtr sq;
            socklen_t sl = sizeof sq;
            ssize_t n = recvfrom(fd, buf, sizeof buf, 0, (struct sockaddr *)&sq, &sl);
            struct qrtr_packet pkt;
            if (n <= 0 || qrtr_decode(&pkt, buf, n, &sq) < 0) continue;
            if (pkt.type == QRTR_TYPE_NEW_SERVER && pkt.service == LOC_SERVICE) {
                node = pkt.node; port = pkt.port; found = 1;
            }
        }
        if (!found) {
            qrtr_close(fd);
            g.modem = 0; g.fix = 0;
            post_gps(&g);
            sleep(5);
            continue;
        }
        g.modem = 1;
        post_gps(&g);
        unsigned char t[64];
        size_t l;
        guint64 mask = 0x1 | 0x4;                        /* position report, NMEA */
        l = put_tlv(t, 0x01, &mask, 8);
        loc_send(fd, node, port, &txn, 0x21, t, l);      /* REG_EVENTS */
        guint8 sid = 1;
        guint32 periodic = 1, interval = 1000, intermediate = 1;
        l = put_tlv(t, 0x01, &sid, 1);
        l += put_tlv(t + l, 0x10, &periodic, 4);
        l += put_tlv(t + l, 0x12, &intermediate, 4);
        l += put_tlv(t + l, 0x13, &interval, 4);
        loc_send(fd, node, port, &txn, 0x22, t, l);      /* START */

        gint64 last_rx = g_get_monotonic_time();
        for (;;) {
            struct pollfd p = { fd, POLLIN, 0 };
            int r = poll(&p, 1, 1000);
            gint64 now = g_get_monotonic_time();
            if (g.fix && now - g.at > 10 * G_USEC_PER_SEC) { g.fix = 0; post_gps(&g); }
            if (now - last_rx > 30 * G_USEC_PER_SEC) break;   /* modem gone quiet: start over */
            if (r <= 0) continue;
            unsigned char buf[4096];
            struct sockaddr_qrtr sq;
            socklen_t sl = sizeof sq;
            ssize_t n = recvfrom(fd, buf, sizeof buf, 0, (struct sockaddr *)&sq, &sl);
            struct qrtr_packet pkt;
            if (n <= 0 || qrtr_decode(&pkt, buf, n, &sq) < 0) continue;
            if (pkt.type == QRTR_TYPE_DEL_SERVER && pkt.service == LOC_SERVICE) break;
            if (pkt.type != QRTR_TYPE_DATA || pkt.data_len < 7) continue;
            const unsigned char *d = pkt.data;
            int msg = d[3] | d[4] << 8, len = d[5] | d[6] << 8;
            if (7 + len > (int)pkt.data_len) continue;
            const unsigned char *b = d + 7, *v;
            last_rx = now;
            if (d[0] != 4) continue;                         /* indications only */
            if (msg == 0x26 && get_tlv(b, len, 0x01, &v) > 0) {
                char *s = g_strndup((const char *)v, get_tlv(b, len, 0x01, &v));
                Gps old = g;
                parse_nmea(&g, s);
                static gint64 last_gga;
                if (strstr(s, "GGA") && now - last_gga > 10 * G_USEC_PER_SEC) {   /* debug log */
                    last_gga = now;
                    fprintf(stderr, "lumia-map: %s\n", g_strchomp(s));
                }
                g_free(s);
                if (old.seen != g.seen || old.used != g.used) post_gps(&g);
            } else if (msg == 0x24) {
                guint32 st = 1;
                double lat, lon;
                float acc = -1;
                if (get_tlv(b, len, 0x01, &v) == 4) memcpy(&st, v, 4);
                static gint64 last_pos_log;
                if (now - last_pos_log > 10 * G_USEC_PER_SEC) {        /* debug log */
                    double la = 0, lo = 0;
                    float ac = -1;
                    last_pos_log = now;
                    if (get_tlv(b, len, 0x10, &v) == 8) memcpy(&la, v, 8);
                    if (get_tlv(b, len, 0x11, &v) == 8) memcpy(&lo, v, 8);
                    if (get_tlv(b, len, 0x12, &v) == 4) memcpy(&ac, v, 4);
                    fprintf(stderr, "lumia-map: position report status %u lat %.5f lon %.5f acc %.0f\n",
                            st, la, lo, ac);
                }
                /* status 0 = fix; 1 = in progress, whose intermediate reports already carry a rough
                 * position (km accuracy) during a cold start */
                if ((st == 0 || st == 1) && get_tlv(b, len, 0x10, &v) == 8) {
                    memcpy(&lat, v, 8);
                    if (get_tlv(b, len, 0x11, &v) != 8) continue;
                    memcpy(&lon, v, 8);
                    if (get_tlv(b, len, 0x12, &v) == 4) memcpy(&acc, v, 4);
                    if (lat == 0 && lon == 0) continue;
                    if (st == 1 && acc <= 0) continue;
                    if (get_tlv(b, len, 0x25, &v) == 8) memcpy(&g.utc_ms, v, 8);
                    g.fix = 1; g.approx = st != 0;
                    g.lat = lat; g.lon = lon; g.acc = acc; g.at = now;
                    post_gps(&g);
                }
            }
        }
        qrtr_close(fd);                                    /* ends the LOC client and its session */
        g.modem = 0; g.fix = 0;
        post_gps(&g);
        sleep(2);
    }
    return NULL;
}

/* ------------------------------------------------------------------ UI */
static void zoom_by(int dz) {
    int nz = z + dz;
    if (nz < MINZ || nz > MAXZ) return;
    if (dz > 0) { cx *= 2; cy *= 2; } else { cx /= 2; cy /= 2; }
    z = nz;
    clamp_view();
    view_dirty = 1;
    lui_redraw();
}
static void on_zoom_in(void *d) { zoom_by(1); }
static void on_zoom_out(void *d) { zoom_by(-1); }

static char toast[128];
static gint64 toast_until;

static int toast_off(void *d) { lui_redraw(); return 0; }

static void show_toast(const char *text) {
    g_strlcpy(toast, text, sizeof toast);
    toast_until = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
    lui_timeout_add(3100, toast_off, NULL);
}

static void on_locate(void *d) {
    follow = 1;
    if (gps.fix) {
        set_zoom(zoom_for(gps.lat, gps.acc));
        set_center(gps.lat, gps.lon);
        view_dirty = 1;
    } else if (!gps.modem) {
        show_toast("GPS:en är inte igång (modemet är avstängt)");
    } else {
        show_toast("Ingen position än – kartan centreras när den kommer");
    }
    lui_redraw();
}

static void on_scroll(double dx, double dy) {
    cx += dx / SCALE;
    cy += dy / SCALE;
    clamp_view();
    follow = 0;
    view_dirty = 1;
}

static void draw_tiles(cairo_t *cr, int w, int h) {
    const double D = TILE * SCALE;
    int n = 1 << z;
    double left = cx - w / 2.0 / SCALE, top = cy - h / 2.0 / SCALE;
    int tx0 = (int)floor(left / TILE), ty0 = (int)floor(top / TILE);
    int tx1 = (int)floor((left + w / SCALE) / TILE), ty1 = (int)floor((top + h / SCALE) / TILE);
    for (int ty = ty0; ty <= ty1; ty++) {
        if (ty < 0 || ty >= n) continue;
        for (int tx = tx0; tx <= tx1; tx++) {
            int wx = ((tx % n) + n) % n;
            double sx = floor((tx * TILE - left) * SCALE), sy = floor((ty * TILE - top) * SCALE);
            cairo_surface_t *img = tile_get(z, wx, ty, 1);
            cairo_save(cr);
            cairo_rectangle(cr, sx, sy, D + 1, D + 1);
            cairo_clip(cr);
            if (img) {
                cairo_translate(cr, sx, sy);
                cairo_scale(cr, SCALE, SCALE);
                cairo_set_source_surface(cr, img, 0, 0);
                cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
                cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);   /* no light seams */
                cairo_paint(cr);
            } else {
                cairo_surface_t *par = z > 0 ? tile_get(z - 1, wx / 2, ty / 2, 0) : NULL;
                if (par) {           /* parent tile magnified while this one loads */
                    cairo_translate(cr, sx - (wx & 1) * D, sy - (ty & 1) * D);
                    cairo_scale(cr, 2 * SCALE, 2 * SCALE);
                    cairo_set_source_surface(cr, par, 0, 0);
                    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
                    cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
                    cairo_paint(cr);
                } else {
                    lui_rect(cr, sx, sy, D + 1, D + 1, 0xe5e3df);
                }
            }
            cairo_restore(cr);
        }
    }
}

static void draw_position(cairo_t *cr, int w, int h) {
    if (!gps.fix) return;
    double W = world(z);
    double dx = lon2x(gps.lon, z) - cx;
    if (dx > W / 2) dx -= W;
    if (dx < -W / 2) dx += W;
    double sx = w / 2.0 + dx * SCALE, sy = h / 2.0 + (lat2y(gps.lat, z) - cy) * SCALE;
    double mpp = 156543.03392 * cos(gps.lat * M_PI / 180.0) / (1 << z);   /* m per tile px */
    double r = gps.acc > 0 ? gps.acc / mpp * SCALE : 0;
    if (r > 14) {
        cairo_arc(cr, sx, sy, r, 0, 2 * M_PI);
        cairo_set_source_rgba(cr, 0x35 / 255.0, 0x84 / 255.0, 0xe4 / 255.0, 0.18);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, 0x35 / 255.0, 0x84 / 255.0, 0xe4 / 255.0, 0.6);
        cairo_set_line_width(cr, 2);
        cairo_stroke(cr);
    }
    cairo_arc(cr, sx, sy, 14, 0, 2 * M_PI);
    lui_color(cr, 0xffffff);
    cairo_fill(cr);
    cairo_arc(cr, sx, sy, 10, 0, 2 * M_PI);
    lui_color(cr, gps.approx ? 0x8a9bb0 : C_POS);   /* grey-blue = rough position */
    cairo_fill(cr);
}

static void button(cairo_t *cr, double x, double y, double s, const char *label, const char *icon,
                   int active, lui_cb cb) {
    int pr = lui_pressed(x, y, s, s);
    lui_round_rect(cr, x, y, s, s, 14, pr ? C_BTN_PR : active ? 0x24456e : C_BTN);
    if (icon && lui_icon_exists(icon))
        lui_icon(cr, icon, x + (s - 40) / 2, y + (s - 40) / 2, 40, C_TXT);
    else
        lui_text(cr, x, y, s, s, label, 16, C_TXT, LUI_BOLD | LUI_CENTER | LUI_VCENTER);
    lui_hit(x, y, s, s, cb, NULL);
}

static void draw(cairo_t *cr, int w, int h) {
    frame_no++;
    draw_tiles(cr, w, h);
    draw_position(cr, w, h);

    /* status */
    char line[160];
    if (!gps.modem)
        snprintf(line, sizeof line, "GPS: modemet är inte igång");
    else if (gps.fix && gps.approx)
        snprintf(line, sizeof line, "GPS: ungefärlig position ±%.1f km · hör %d satelliter", gps.acc / 1000.0, gps.seen);
    else if (gps.fix)
        snprintf(line, sizeof line, "GPS: ±%.0f m · %d satelliter", gps.acc, gps.used ? gps.used : gps.seen);
    else
        snprintf(line, sizeof line, "GPS: söker… hör %d satellit%s", gps.seen, gps.seen == 1 ? "" : "er");
    int th = lui_text_height(line, PT_SUB, w - 48, 0);
    cairo_set_source_rgba(cr, 0.12, 0.12, 0.12, 0.85);
    cairo_rectangle(cr, 0, 0, w, th + 20);
    cairo_fill(cr);
    lui_text(cr, 16, 10, w - 32, 0, line, PT_SUB, gps.fix ? C_TXT : C_SUB, 0);

    /* buttons, bottom right, above the on-screen keyboard's icon palette (Onboard, y ~1204) */
    double s = 88, x = w - s - 20, y = h - 3 * (s + 16) - 110;
    button(cr, x, y, s, "+", NULL, 0, on_zoom_in);
    button(cr, x, y + s + 16, s, "−", NULL, 0, on_zoom_out);
    button(cr, x, y + 2 * (s + 16), s, "◎", "find-location-symbolic", follow, on_locate);

    /* short message (e.g. locate without a fix) */
    if (toast[0] && g_get_monotonic_time() < toast_until) {
        double tw = w - 80;
        int h2 = lui_text_height(toast, PT_SUB, tw - 40, LUI_WRAP);
        double ty = h / 2.0 - h2 / 2.0 - 20;
        lui_round_rect(cr, 40, ty, tw, h2 + 40, 16, 0x2c2c2c);
        lui_text(cr, 60, ty + 20, tw - 40, 0, toast, PT_SUB, C_TXT, LUI_WRAP | LUI_CENTER);
    }

    /* attribution (ODbL) */
    const char *attr = "© OpenStreetMap-bidragsgivare";
    int ah = lui_text_height(attr, 7, w, 0);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.75);
    cairo_rectangle(cr, 0, h - ah - 8, 330, ah + 8);
    cairo_fill(cr);
    lui_text(cr, 8, h - ah - 4, 330, 0, attr, 7, 0x333333, 0);

    /* memory: drop tiles not on screen once there are too many */
    if (g_hash_table_size(tiles) > CACHE_MAX) g_hash_table_foreach_remove(tiles, evict_one, NULL);
}

static int on_key(unsigned long ks) {
    switch (ks) {
    case 0x2b: case 0xffab: zoom_by(1); return 1;      /* + */
    case 0x2d: case 0xffad: zoom_by(-1); return 1;     /* - */
    }
    return 0;
}

static void on_front(void *d) { lui_present(); }

int main(int argc, char **argv) {
    if (lui_single_instance("lumia-map")) return 0;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    char *cfg = g_build_filename(g_get_user_config_dir(), NULL);
    g_mkdir_with_parents(cfg, 0755);
    conf_path = g_build_filename(cfg, "lumia-map.conf", NULL);
    g_free(cfg);
    cache_dir = g_build_filename(g_get_user_cache_dir(), "lumia-map", NULL);
    g_mkdir_with_parents(cache_dir, 0755);
    load_view();

    tiles = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, tile_free);
    jobs = g_async_queue_new();

    if (lui_init("lumia-map", "Karta")) return 1;
    lui_set_icon("map");
    lui_set_draw(draw);
    lui_set_key_handler(on_key);
    lui_set_scroll_handler(on_scroll);
    lui_on_signal(SIGUSR1, on_front, NULL);
    lui_timeout_add(10000, save_tick, NULL);

    for (int i = 0; i < WORKERS; i++) g_thread_unref(g_thread_new("tiles", tile_worker, NULL));
    g_thread_unref(g_thread_new("gps", gps_thread, NULL));

    int r = lui_run();
    save_view();
    return r;
}
