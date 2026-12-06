/* Lumia 925: small touch client for an Emby server (/usr/local/bin/lumia-emby). C + lumia-ui port of the
 * Python + GTK version (same behaviour, ~10x faster start, a fraction of the RAM).
 *   * log in on the phone (server, user, password); only the access token is stored, in
 *     ~/.config/lumia-emby/auth.json (mode 600)
 *   * browse libraries -> folders / series / seasons / albums; tap to play
 *   * video (movies, episodes): mpv full screen, HLS transcoded by the server to H.264 <= 768 px wide
 *     (the phone decodes in software; 768 = screen width, mpv shows video unscaled)
 *   * music: the album / folder from the tapped track on plays as an mpv playlist (audio only) with
 *     a "now playing" bar; keeps playing with the screen off (lumia-powerkey does not suspend
 *     while audio plays)
 * Network requests run in worker threads (libcurl, json-glib); results come back through lui_post. */
#define _GNU_SOURCE
#include "lui.h"
#include <X11/keysym.h>
#include <curl/curl.h>
#include <json-glib/json-glib.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <errno.h>

#define APP "Lumia Emby"
#define MPV_SOCK "/tmp/lumia-emby-mpv.sock"

#define C_ROW 0x2c2c2c
#define C_NP 0x283d5a
#define C_ACTIVE 0x3584e4
#define C_TXT 0xf0f0f0
#define C_SUB 0xa8a8a8
#define C_DIM 0x707070
#define C_ERR 0xff7b72
#define PT 11.0
#define PT_TITLE 13.0
#define PT_SUB 8.5
#define BAR 104
#define BTN 96

/* ------------------------------------------------------------------ Emby state (UI thread) */
static char *server, *user_id, *token, *device_id;
static char *auth_path;

static void load_auth(void) {
    auth_path = g_build_filename(g_get_home_dir(), ".config", "lumia-emby", "auth.json", NULL);
    JsonParser *p = json_parser_new();
    if (json_parser_load_from_file(p, auth_path, NULL) && JSON_NODE_HOLDS_OBJECT(json_parser_get_root(p))) {
        JsonObject *o = json_node_get_object(json_parser_get_root(p));
#define S(k) (json_object_has_member(o, k) && !json_object_get_null_member(o, k) ? g_strdup(json_object_get_string_member(o, k)) : NULL)
        server = S("server");
        user_id = S("user_id");
        token = S("token");
        device_id = S("device_id");
#undef S
    }
    g_object_unref(p);
    if (!device_id) device_id = g_strdup_printf("lumia925-%06x%06x", g_random_int() & 0xffffff, g_random_int() & 0xffffff);
}

static void save_auth(void) {
    char *dir = g_path_get_dirname(auth_path);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    JsonBuilder *b = json_builder_new();
    json_builder_begin_object(b);
#define S(k, v) json_builder_set_member_name(b, k); if (v) json_builder_add_string_value(b, v); else json_builder_add_null_value(b)
    S("server", server);
    S("user_id", user_id);
    S("token", token);
    S("device_id", device_id);
#undef S
    json_builder_end_object(b);
    JsonGenerator *g = json_generator_new();
    JsonNode *root = json_builder_get_root(b);
    json_generator_set_root(g, root);
    char *txt = json_generator_to_data(g, NULL);
    int fd = open(auth_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) {
        if (write(fd, txt, strlen(txt)) < 0) {}
        fchmod(fd, 0600);
        close(fd);
    }
    g_free(txt);
    json_node_unref(root);
    g_object_unref(g);
    g_object_unref(b);
}

static int logged_in(void) { return server && user_id && token; }

/* ------------------------------------------------------------------ HTTP (worker threads) */
typedef struct {
    /* request (copied: the UI thread may change the globals meanwhile) */
    char *server, *token, *device_id;
    /* result */
    JsonNode *json;
    char *error;
} Http;

static size_t on_body(char *p, size_t sz, size_t n, void *ud) {
    g_string_append_len(ud, p, sz * n);
    return sz * n;
}

static char *auth_header(const char *dev, const char *tok) {
    return g_strdup_printf("X-Emby-Authorization: MediaBrowser Client=\"%s\", Device=\"Lumia 925\", DeviceId=\"%s\", "
                           "Version=\"1.0\"%s%s%s", APP, dev, tok ? ", Token=\"" : "", tok ? tok : "", tok ? "\"" : "");
}

/* GET (body NULL) or POST json; path may contain a query string. Returns parsed JSON (or NULL for an
 * empty body) and sets *err on failure. */
static JsonNode *http(const char *srv, const char *tok, const char *dev, const char *path, const char *body, char **err) {
    *err = NULL;
    CURL *c = curl_easy_init();
    if (!c) { *err = g_strdup("curl"); return NULL; }
    char *base = g_strdup(srv);
    while (*base && base[strlen(base) - 1] == '/') base[strlen(base) - 1] = 0;
    char *url = g_strconcat(base, path, NULL);
    g_free(base);
    GString *out = g_string_new(NULL);
    struct curl_slist *h = NULL;
    char *ah = auth_header(dev, tok);
    h = curl_slist_append(h, ah);
    h = curl_slist_append(h, "Accept: application/json");
    if (body) h = curl_slist_append(h, "Content-Type: application/json");
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_body);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, out);
    if (body) curl_easy_setopt(c, CURLOPT_POSTFIELDS, body);
    CURLcode rc = curl_easy_perform(c);
    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    JsonNode *res = NULL;
    if (rc != CURLE_OK) {
        *err = g_strdup(curl_easy_strerror(rc));
    } else if (status >= 400) {
        *err = g_strdup_printf("HTTP %ld%s%.80s", status, out->len ? ": " : "", out->str);
    } else if (out->len) {
        JsonParser *p = json_parser_new();
        GError *ge = NULL;
        if (json_parser_load_from_data(p, out->str, out->len, &ge)) res = json_node_copy(json_parser_get_root(p));
        else { *err = g_strdup_printf("JSON: %s", ge->message); g_error_free(ge); }
        g_object_unref(p);
    }
    curl_slist_free_all(h);
    curl_easy_cleanup(c);
    g_free(ah);
    g_free(url);
    g_string_free(out, TRUE);
    return res;
}

static char *urlenc(const char *s) {
    char *e = curl_easy_escape(NULL, s, 0);
    char *r = g_strdup(e);
    curl_free(e);
    return r;
}

/* ------------------------------------------------------------------ items */
typedef struct {
    char *id, *name, *type, *media_type, *sort_name;
    char *image_tag;              /* ImageTags.Primary: the item has a picture (photo, poster, cover) */
    int is_folder, has_index, index, parent_index, year, is_photo;
    gint64 ticks;
} Item;

static void item_free(gpointer p) {
    Item *i = p;
    g_free(i->id); g_free(i->name); g_free(i->type); g_free(i->media_type); g_free(i->sort_name);
    g_free(i->image_tag);
    g_free(i);
}

static const char *ostr(JsonObject *o, const char *k) {
    JsonNode *n = json_object_get_member(o, k);
    return n && JSON_NODE_HOLDS_VALUE(n) && json_node_get_value_type(n) == G_TYPE_STRING ? json_node_get_string(n) : NULL;
}

static gint64 oint(JsonObject *o, const char *k, int *has) {
    JsonNode *n = json_object_get_member(o, k);
    if (n && JSON_NODE_HOLDS_VALUE(n)) { if (has) *has = 1; return json_node_get_int(n); }
    if (has) *has = 0;
    return 0;
}

static Item *item_from(JsonObject *o) {
    Item *i = g_new0(Item, 1);
    i->id = g_strdup(ostr(o, "Id"));
    i->name = g_strdup(ostr(o, "Name") ? ostr(o, "Name") : "?");
    i->type = g_strdup(ostr(o, "Type") ? ostr(o, "Type") : "");
    i->media_type = g_strdup(ostr(o, "MediaType") ? ostr(o, "MediaType") : "");
    i->sort_name = g_utf8_strdown(ostr(o, "SortName") ? ostr(o, "SortName") : i->name, -1);
    JsonNode *f = json_object_get_member(o, "IsFolder");
    i->is_folder = f && JSON_NODE_HOLDS_VALUE(f) && json_node_get_boolean(f);
    i->index = oint(o, "IndexNumber", &i->has_index);
    i->parent_index = oint(o, "ParentIndexNumber", NULL);
    i->year = oint(o, "ProductionYear", NULL);
    i->ticks = oint(o, "RunTimeTicks", NULL);
    i->is_photo = !strcmp(i->type, "Photo");
    JsonNode *tags = json_object_get_member(o, "ImageTags");
    if (tags && JSON_NODE_HOLDS_OBJECT(tags) && ostr(json_node_get_object(tags), "Primary"))
        i->image_tag = g_strdup(ostr(json_node_get_object(tags), "Primary"));
    return i;
}

/* Sorting by name alone put album tracks and TV episodes out of order (tracks 17, 18, 5, 12, ...).
 * Folders first, then disc/season + track/episode number, unnumbered items after by name. */
static gint cmp_item(gconstpointer a, gconstpointer b) {
    const Item *x = *(Item *const *)a, *y = *(Item *const *)b;
    if (x->is_folder != y->is_folder) return y->is_folder - x->is_folder;
    if (x->has_index != y->has_index) return y->has_index - x->has_index;
    if (x->parent_index != y->parent_index) return x->parent_index - y->parent_index;
    if (x->index != y->index) return x->index - y->index;
    return strcmp(x->sort_name, y->sort_name);
}

static GPtrArray *items_from(JsonNode *root, int sort) {
    GPtrArray *r = g_ptr_array_new_with_free_func(item_free);
    if (!root || !JSON_NODE_HOLDS_OBJECT(root)) return r;
    JsonObject *o = json_node_get_object(root);
    JsonNode *arr = json_object_get_member(o, "Items");
    if (!arr || !JSON_NODE_HOLDS_ARRAY(arr)) return r;
    JsonArray *a = json_node_get_array(arr);
    for (guint i = 0; i < json_array_get_length(a); i++) {
        JsonNode *n = json_array_get_element(a, i);
        if (JSON_NODE_HOLDS_OBJECT(n)) g_ptr_array_add(r, item_from(json_node_get_object(n)));
    }
    if (sort) g_ptr_array_sort(r, cmp_item);
    return r;
}

static int is_video(Item *i) {
    static const char *v[] = {"Movie", "Episode", "Video", "MusicVideo", "Trailer", NULL};
    for (int k = 0; v[k]; k++)
        if (!strcmp(i->type, v[k])) return 1;
    return !strcmp(i->media_type, "Video");
}

/* ------------------------------------------------------------------ jobs */
enum { JOB_VIEWS, JOB_CHILDREN, JOB_LOGIN, JOB_VIDEO, JOB_DISCOVER, JOB_LOGOUT };
typedef struct {
    int kind, gen;
    char *srv, *tok, *dev, *uid;
    char *arg, *arg2, *arg3, *title;
    /* results */
    GPtrArray *items;
    char *s1, *s2;          /* login: token, user id; video: url; discover: address */
    char *error;
} Job;

static int gen;             /* navigation generation: results of older jobs are dropped */

static void job_free(Job *j) {
    g_free(j->srv); g_free(j->tok); g_free(j->dev); g_free(j->uid);
    g_free(j->arg); g_free(j->arg2);
    if (j->arg3) { memset(j->arg3, 0, strlen(j->arg3)); g_free(j->arg3); }
    g_free(j->title);
    if (j->items) g_ptr_array_unref(j->items);
    g_free(j->s1); g_free(j->s2); g_free(j->error);
    g_free(j);
}

static void job_done(void *d);

static gpointer job_run(gpointer d) {
    Job *j = d;
    char *err = NULL;
    switch (j->kind) {
    case JOB_VIEWS: {
        char *path = g_strdup_printf("/Users/%s/Views", j->uid);
        JsonNode *r = http(j->srv, j->tok, j->dev, path, NULL, &err);
        j->items = items_from(r, 0);
        if (r) json_node_unref(r);
        g_free(path);
        break;
    }
    case JOB_CHILDREN: {
        char *pid = urlenc(j->arg);
        char *path = g_strdup_printf("/Users/%s/Items?ParentId=%s&SortBy=SortName&SortOrder=Ascending&Fields="
                                     "RunTimeTicks%%2CProductionYear%%2CChildCount%%2CIndexNumber%%2CParentIndexNumber%%2CSortName"
                                     "&Limit=500", j->uid, pid);
        JsonNode *r = http(j->srv, j->tok, j->dev, path, NULL, &err);
        j->items = items_from(r, 1);
        if (r) json_node_unref(r);
        g_free(path); g_free(pid);
        break;
    }
    case JOB_LOGIN: {
        JsonBuilder *b = json_builder_new();
        json_builder_begin_object(b);
        json_builder_set_member_name(b, "Username");
        json_builder_add_string_value(b, j->arg2);
        json_builder_set_member_name(b, "Pw");
        json_builder_add_string_value(b, j->arg3);
        json_builder_end_object(b);
        JsonGenerator *g = json_generator_new();
        JsonNode *root = json_builder_get_root(b);
        json_generator_set_root(g, root);
        char *body = json_generator_to_data(g, NULL);
        JsonNode *r = http(j->srv, NULL, j->dev, "/Users/AuthenticateByName", body, &err);
        memset(body, 0, strlen(body));
        g_free(body);
        json_node_unref(root);
        g_object_unref(g);
        g_object_unref(b);
        if (r && JSON_NODE_HOLDS_OBJECT(r)) {
            JsonObject *o = json_node_get_object(r);
            const char *t = ostr(o, "AccessToken");
            JsonNode *u = json_object_get_member(o, "User");
            const char *uid = u && JSON_NODE_HOLDS_OBJECT(u) ? ostr(json_node_get_object(u), "Id") : NULL;
            if (t && uid) { j->s1 = g_strdup(t); j->s2 = g_strdup(uid); }
            else if (!err) err = g_strdup("oväntat svar från servern");
        } else if (!err) err = g_strdup("tomt svar från servern");
        if (r) json_node_unref(r);
        break;
    }
    case JOB_VIDEO: {
        /* Emby 4.9 media sources have their own ids (e.g. "mediasource_21787") */
        char *path = g_strdup_printf("/Users/%s/Items/%s", j->uid, j->arg);
        JsonNode *r = http(j->srv, j->tok, j->dev, path, NULL, &err);
        g_free(path);
        char *msid = g_strdup(j->arg);
        if (r && JSON_NODE_HOLDS_OBJECT(r)) {
            JsonNode *ms = json_object_get_member(json_node_get_object(r), "MediaSources");
            if (ms && JSON_NODE_HOLDS_ARRAY(ms) && json_array_get_length(json_node_get_array(ms))) {
                JsonNode *first = json_array_get_element(json_node_get_array(ms), 0);
                if (JSON_NODE_HOLDS_OBJECT(first) && ostr(json_node_get_object(first), "Id")) {
                    g_free(msid);
                    msid = g_strdup(ostr(json_node_get_object(first), "Id"));
                }
            }
        }
        if (r) json_node_unref(r);
        if (!err) {
            char *e_ms = urlenc(msid), *e_dev = urlenc(j->dev), *e_tok = urlenc(j->tok);
            char *base = g_strdup(j->srv);
            while (*base && base[strlen(base) - 1] == '/') base[strlen(base) - 1] = 0;
            j->s1 = g_strdup_printf("%s/Videos/%s/master.m3u8?MediaSourceId=%s&DeviceId=%s&PlaySessionId=%08x%08x%08x%08x"
                                    "&VideoCodec=h264&AudioCodec=aac&Profile=main&Level=31&MaxWidth=768&MaxHeight=576"
                                    "&VideoBitrate=1500000&AudioBitrate=128000&MaxAudioChannels=2&SegmentContainer=ts&api_key=%s",
                                    base, j->arg, e_ms, e_dev, g_random_int(), g_random_int(), g_random_int(),
                                    g_random_int(), e_tok);
            g_free(e_ms); g_free(e_dev); g_free(e_tok); g_free(base);
        }
        g_free(msid);
        break;
    }
    case JOB_DISCOVER: {
        /* Emby LAN discovery (UDP 7359) */
        int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
        if (s >= 0) {
            int one = 1;
            setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
            struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(7359)};
            a.sin_addr.s_addr = htonl(INADDR_BROADCAST);
            const char *q = "who is EmbyServer?";
            if (sendto(s, q, strlen(q), 0, (struct sockaddr *)&a, sizeof a) > 0) {
                struct pollfd p = {s, POLLIN, 0};
                char buf[4096];
                if (poll(&p, 1, 2000) > 0) {
                    ssize_t n = recv(s, buf, sizeof buf - 1, 0);
                    if (n > 0) {
                        buf[n] = 0;
                        JsonParser *jp = json_parser_new();
                        if (json_parser_load_from_data(jp, buf, n, NULL) && JSON_NODE_HOLDS_OBJECT(json_parser_get_root(jp))) {
                            const char *addr = ostr(json_node_get_object(json_parser_get_root(jp)), "Address");
                            if (addr) j->s1 = g_strdup(addr);
                        }
                        g_object_unref(jp);
                    }
                }
            }
            close(s);
        }
        break;
    }
    case JOB_LOGOUT: {
        JsonNode *r = http(j->srv, j->tok, j->dev, "/Sessions/Logout", "{}", &err);
        if (r) json_node_unref(r);
        g_free(err);
        err = NULL;
        break;
    }
    }
    j->error = err;
    lui_post(job_done, j);
    return NULL;
}

static Job *job_new(int kind) {
    Job *j = g_new0(Job, 1);
    j->kind = kind;
    j->gen = gen;
    j->srv = g_strdup(server);
    j->tok = g_strdup(token);
    j->dev = g_strdup(device_id);
    j->uid = g_strdup(user_id);
    return j;
}

static void job_start(Job *j) {
    GThread *t = g_thread_new("emby", job_run, j);
    g_thread_unref(t);
}

/* ------------------------------------------------------------------ player (mpv + JSON IPC) */
static pid_t mpv_pid;
static GPtrArray *music_titles;
static int np_visible;
static char *np_line, *np_time;
static int np_paused;          /* the pause button shows "play" while paused */

/* one request over the IPC socket; returns the reply's "data" as a JsonNode (caller unrefs) or NULL */
static JsonNode *mpv(const char *cmd_json) {
    if (!mpv_pid) return NULL;
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s < 0) return NULL;
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    g_strlcpy(a.sun_path, MPV_SOCK, sizeof a.sun_path);
    JsonNode *res = NULL;
    if (connect(s, (struct sockaddr *)&a, sizeof a) == 0) {
        char *line = g_strdup_printf("{\"command\": %s, \"request_id\": 7}\n", cmd_json);
        if (write(s, line, strlen(line)) > 0) {
            GString *buf = g_string_new(NULL);
            gint64 until = g_get_monotonic_time() + 1000000;
            int done = 0;
            while (!done && g_get_monotonic_time() < until) {
                struct pollfd p = {s, POLLIN, 0};
                if (poll(&p, 1, 200) <= 0) continue;
                char tmp[2048];
                ssize_t n = read(s, tmp, sizeof tmp);
                if (n <= 0) break;
                g_string_append_len(buf, tmp, n);
                char *nl;
                while (!done && (nl = strchr(buf->str, '\n'))) {
                    *nl = 0;
                    JsonParser *jp = json_parser_new();
                    if (json_parser_load_from_data(jp, buf->str, -1, NULL) && JSON_NODE_HOLDS_OBJECT(json_parser_get_root(jp))) {
                        JsonObject *o = json_node_get_object(json_parser_get_root(jp));
                        if (json_object_has_member(o, "request_id")) {     /* not an event */
                            done = 1;
                            if (json_object_has_member(o, "data")) res = json_node_copy(json_object_get_member(o, "data"));
                        }
                    }
                    g_object_unref(jp);
                    g_string_erase(buf, 0, nl - buf->str + 1);
                }
            }
            g_string_free(buf, TRUE);
        }
        g_free(line);
    }
    close(s);
    return res;
}

static void mpv_cmd(const char *cmd_json) {
    JsonNode *r = mpv(cmd_json);
    if (r) json_node_unref(r);
}

static int kill_later(void *d) {
    pid_t pid = GPOINTER_TO_INT(d);
    if (kill(pid, 0) == 0) kill(pid, SIGKILL);
    return 0;
}

static void player_stop(void) {
    if (!mpv_pid) return;
    pid_t pid = mpv_pid;
    mpv_cmd("[\"quit\"]");
    kill(pid, SIGTERM);
    lui_timeout_add(2000, kill_later, GINT_TO_POINTER(pid));
    mpv_pid = 0;
    np_visible = 0;
    lui_redraw();
}

static void player_play(GPtrArray *urls, int video, const char *title) {
    player_stop();
    unlink(MPV_SOCK);
    GPtrArray *a = g_ptr_array_new_with_free_func(g_free);
    /* Light on CPU/RAM: no Lua scripts (osc ran even without a window), no youtube-dl hook, and a
     * small network cache (mpv's default is up to 150 MB of RAM per stream). */
    g_ptr_array_add(a, g_strdup("mpv"));
    g_ptr_array_add(a, g_strdup("--input-ipc-server=" MPV_SOCK));
    g_ptr_array_add(a, g_strdup_printf("--title=%s", title && *title ? title : APP));
    g_ptr_array_add(a, g_strdup("--load-scripts=no"));
    g_ptr_array_add(a, g_strdup("--osc=no"));
    g_ptr_array_add(a, g_strdup("--ytdl=no"));
    g_ptr_array_add(a, g_strdup("--demuxer-max-back-bytes=4MiB"));
    if (!video) {
        g_ptr_array_add(a, g_strdup("--no-video"));
        g_ptr_array_add(a, g_strdup("--force-window=no"));
        g_ptr_array_add(a, g_strdup("--demuxer-max-bytes=8MiB"));
    } else {
        g_ptr_array_add(a, g_strdup("--demuxer-max-bytes=48MiB"));
    }
    for (guint i = 0; i < urls->len; i++) g_ptr_array_add(a, g_strdup(g_ptr_array_index(urls, i)));
    g_ptr_array_add(a, NULL);
    pid_t pid = lui_spawn((char *const *)a->pdata, NULL, NULL);   /* reaped by lui; update_np notices the exit */
    if (pid > 0) mpv_pid = pid;
    g_ptr_array_free(a, TRUE);
}

/* ------------------------------------------------------------------ UI state */
enum { PAGE_LOGIN, PAGE_LIST, PAGE_BUSY, PAGE_ERROR, PAGE_PHOTO };
static int page;
static char *title;
static char *error_text;
static GPtrArray *items, *grave;
static char *parent_id;                 /* NULL = the library list */
static GPtrArray *nav;                  /* (char *title, char *parent_id) pairs */
static lui_scroll list_scroll;
static lui_entry_t e_srv, e_usr, e_pw;
static char *login_msg;
static int login_busy;

typedef struct { char *title, *parent; } Nav;
static void nav_free(gpointer p) { Nav *n = p; g_free(n->title); g_free(n->parent); g_free(n); }

static void set_title(const char *t) { g_free(title); title = g_strdup(t); }

static void busy(const char *t) {
    gen++;
    set_title(t);
    page = PAGE_BUSY;
    lui_focus(NULL);
    lui_redraw();
}

static void show_error(const char *msg) {
    g_free(error_text);
    error_text = g_strdup(msg);
    set_title("Fel");
    page = PAGE_ERROR;
    lui_redraw();
}

static void load_views(void) {
    busy("Emby");
    g_clear_pointer(&parent_id, g_free);
    Job *j = job_new(JOB_VIEWS);
    j->title = g_strdup("Emby");
    job_start(j);
}

static void load_children(const char *pid, const char *t) {
    busy(t);
    Job *j = job_new(JOB_CHILDREN);
    j->arg = g_strdup(pid);
    j->title = g_strdup(t);
    job_start(j);
}

static void show_login(void);

static void job_done(void *d) {
    Job *j = d;
    switch (j->kind) {
    case JOB_VIEWS:
    case JOB_CHILDREN:
        if (j->gen != gen) break;
        if (j->error) {
            char *m = g_strdup_printf("Kunde inte hämta listan: %s", j->error);
            show_error(m);
            g_free(m);
            break;
        }
        if (items) g_ptr_array_add(grave, items);
        items = j->items;
        j->items = NULL;
        g_free(parent_id);
        parent_id = j->kind == JOB_CHILDREN ? g_strdup(j->arg) : NULL;
        set_title(j->title);
        lui_scroll_reset(&list_scroll);
        page = PAGE_LIST;
        lui_redraw();
        break;
    case JOB_LOGIN:
        login_busy = 0;
        g_free(login_msg);
        if (j->error || !j->s1) {
            login_msg = g_strdup_printf("Inloggningen misslyckades: %s", j->error ? j->error : "?");
            lui_redraw();
            break;
        }
        login_msg = NULL;
        g_free(server); server = g_strdup(j->srv);
        g_free(token); token = g_strdup(j->s1);
        g_free(user_id); user_id = g_strdup(j->s2);
        save_auth();
        g_ptr_array_set_size(nav, 0);
        load_views();
        break;
    case JOB_VIDEO:
        if (j->error || !j->s1) {
            char *m = g_strdup_printf("Kan inte spela %s: %s", j->title, j->error ? j->error : "?");
            show_error(m);
            g_free(m);
            break;
        }
        {
            GPtrArray *u = g_ptr_array_new();
            g_ptr_array_add(u, j->s1);
            player_play(u, 1, j->title);
            g_ptr_array_free(u, TRUE);
        }
        break;
    case JOB_DISCOVER:
        if (j->s1 && page == PAGE_LOGIN && !e_srv.text->len) {
            g_string_assign(e_srv.text, j->s1);
            lui_redraw();
        }
        break;
    case JOB_LOGOUT:
        break;
    }
    job_free(j);
}

/* ------------------------------------------------------------------ images (thumbnails + photo viewer) */
/* The server scales: a full-screen photo is ~15 KB, an 80 px thumbnail ~2 KB. Downloads run in a pool of
 * two threads, newest request first; thumbnails that scrolled away long ago are skipped. */
#define THUMB 80
typedef struct { char *key, *url; int seq, thumb; cairo_surface_t *img; int stale, failed; } ImgJob;
static GHashTable *img_cache;     /* key -> cairo_surface_t* (NULL = failed); key present = done */
static GHashTable *img_pending;   /* key -> 1 while downloading */
static GThreadPool *img_pool;
static gint img_seq;

static size_t on_bytes(char *p, size_t sz, size_t n, void *ud) {
    g_byte_array_append(ud, (guint8 *)p, sz * n);
    return sz * n;
}

static void img_done(void *d);

static void img_work(gpointer data, gpointer ud) {
    ImgJob *j = data;
    if (j->thumb && g_atomic_int_get(&img_seq) - j->seq > 60) {   /* scrolled past long ago */
        j->stale = 1;
        lui_post(img_done, j);
        return;
    }
    CURL *c = curl_easy_init();
    GByteArray *buf = g_byte_array_new();
    long status = 0;
    if (c) {
        curl_easy_setopt(c, CURLOPT_URL, j->url);
        curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
        curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_bytes);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, buf);
        if (curl_easy_perform(c) == CURLE_OK) curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
        curl_easy_cleanup(c);
    }
    if (status == 200 && buf->len) j->img = lui_image_from_data(buf->data, buf->len);
    j->failed = !j->img;
    g_byte_array_unref(buf);
    lui_post(img_done, j);
}

static void img_done(void *d) {
    ImgJob *j = d;
    g_hash_table_remove(img_pending, j->key);
    if (!j->stale) {
        if (j->thumb && g_hash_table_size(img_cache) > 400) g_hash_table_remove_all(img_cache);   /* ~10 MB max */
        g_hash_table_replace(img_cache, g_strdup(j->key), j->img);
        lui_redraw();
    }
    g_free(j->key); g_free(j->url);
    g_free(j);
}

static gint img_newest_first(gconstpointer a, gconstpointer b, gpointer ud) {
    return ((const ImgJob *)b)->seq - ((const ImgJob *)a)->seq;
}

static char *img_url(Item *it, int w, int h, int quality) {
    char *base = g_strdup(server);
    while (*base && base[strlen(base) - 1] == '/') base[strlen(base) - 1] = 0;
    char *e_tok = urlenc(token), *e_tag = urlenc(it->image_tag ? it->image_tag : "");
    char *u = g_strdup_printf("%s/Items/%s/Images/Primary?maxWidth=%d&maxHeight=%d&quality=%d&tag=%s&api_key=%s",
                              base, it->id, w, h, quality, e_tag, e_tok);
    g_free(base); g_free(e_tok); g_free(e_tag);
    return u;
}

/* the image if it is here; otherwise start the download and return NULL. *failed: tried and failed */
static cairo_surface_t *img_get(Item *it, int thumb, int w, int h, int *failed) {
    char *key = thumb ? g_strdup_printf("t:%s", it->id) : g_strdup_printf("f:%s:%dx%d", it->id, w, h);
    cairo_surface_t *s = NULL;
    if (failed) *failed = 0;
    if (g_hash_table_lookup_extended(img_cache, key, NULL, (gpointer *)&s)) {
        if (!s && failed) *failed = 1;
        g_free(key);
        return s;
    }
    if (!g_hash_table_contains(img_pending, key) && it->image_tag && token && server) {
        ImgJob *j = g_new0(ImgJob, 1);
        j->key = g_strdup(key);
        j->url = img_url(it, w, h, thumb ? 70 : 85);
        j->thumb = thumb;
        j->seq = g_atomic_int_add(&img_seq, 1) + 1;
        g_hash_table_add(img_pending, g_strdup(key));
        g_thread_pool_push(img_pool, j, NULL);
    } else if (!it->image_tag && failed) {
        *failed = 1;
    }
    g_free(key);
    return NULL;
}

/* ---- photo viewer: full screen, swipe or tap the left/right third to change, tap the middle for the bar */
static GPtrArray *photos;          /* Item* of the current list (owned by items) */
static int photo_idx, photo_bar = 1;
static double swipe_acc;
static gint64 swipe_last, swipe_lock_until;

static void drop_full_images(void) {
    /* keep only the shown photo and its neighbours (a full-screen image is ~3.5 MB decoded) */
    GHashTableIter iter;
    gpointer k, v;
    g_hash_table_iter_init(&iter, img_cache);
    while (g_hash_table_iter_next(&iter, &k, &v)) {
        if (strncmp(k, "f:", 2)) continue;
        int keep = 0;
        for (int d = -1; d <= 1; d++) {
            int i = photo_idx + d;
            if (i < 0 || i >= (int)photos->len) continue;
            Item *it = g_ptr_array_index(photos, i);
            if (!strncmp((char *)k + 2, it->id, strlen(it->id)) && ((char *)k)[2 + strlen(it->id)] == ':') keep = 1;
        }
        if (!keep) g_hash_table_iter_remove(&iter);
    }
}

static void photo_go(int d) {
    if (!photos || !photos->len) return;
    int n = photo_idx + d;
    if (n < 0 || n >= (int)photos->len) return;
    photo_idx = n;
    drop_full_images();
    lui_redraw();
}

static void photo_prev(void *d) { photo_go(-1); }
static void photo_next(void *d) { photo_go(1); }
static void photo_toggle_bar(void *d) { photo_bar = !photo_bar; lui_redraw(); }

static void open_photo(Item *it) {
    if (photos) g_ptr_array_free(photos, TRUE);
    photos = g_ptr_array_new();
    for (guint i = 0; i < items->len; i++) {
        Item *x = g_ptr_array_index(items, i);
        if (x->is_photo) {
            if (x == it) photo_idx = photos->len;
            g_ptr_array_add(photos, x);
        }
    }
    photo_bar = 1;
    swipe_acc = 0;
    page = PAGE_PHOTO;
    lui_redraw();
}

static void close_photo(void *d) {
    page = PAGE_LIST;
    g_hash_table_remove_all(img_cache);       /* frees the big images (thumbnails come back as needed) */
    lui_redraw();
}

/* one-finger sideways swipe (horizontal scroll from lumia-touchd): dx < 0 = finger moved right */
static void on_hscroll(double dx) {
    if (page != PAGE_PHOTO) return;
    gint64 now = g_get_monotonic_time();
    if (now < swipe_lock_until) {             /* the rest of the swipe / its fling */
        swipe_lock_until = now + 250000;
        return;
    }
    if (now - swipe_last > 300000) swipe_acc = 0;
    swipe_last = now;
    swipe_acc += dx;
    if (swipe_acc <= -120 || swipe_acc >= 120) {
        photo_go(swipe_acc < 0 ? -1 : 1);
        swipe_acc = 0;
        swipe_lock_until = now + 400000;
    }
}

static void draw_photo(cairo_t *cr, int w, int h) {
    lui_rect(cr, 0, 0, w, h, 0x000000);
    if (!photos || !photos->len) return;
    Item *it = g_ptr_array_index(photos, photo_idx);
    int failed;
    cairo_surface_t *img = img_get(it, 0, w, h, &failed);
    for (int d = -1; d <= 1; d += 2)          /* prefetch the neighbours */
        if (photo_idx + d >= 0 && photo_idx + d < (int)photos->len)
            img_get(g_ptr_array_index(photos, photo_idx + d), 0, w, h, NULL);
    if (img) lui_image_fit(cr, img, 0, 0, w, h);
    else lui_text(cr, 0, 0, w, h, failed ? "Kunde inte visa bilden" : "Hämtar…", PT, failed ? C_ERR : C_SUB, LUI_CENTER | LUI_VCENTER);
    /* tap zones: left third = previous, right third = next, middle = show/hide the bar */
    lui_hit(0, 0, w * 0.3, h, photo_prev, NULL);
    lui_hit(w * 0.7, 0, w * 0.3, h, photo_next, NULL);
    lui_hit(w * 0.3, 0, w * 0.4, h, photo_toggle_bar, NULL);
    if (photo_bar) {
        cairo_set_source_rgba(cr, 0, 0, 0, 0.6);
        cairo_rectangle(cr, 0, 0, w, BAR);
        cairo_fill(cr);
        int pr = lui_pressed(4, 4, BTN, BTN);
        if (pr) lui_round_rect(cr, 4, 4, BTN, BTN, 8, C_ACTIVE);
        lui_icon(cr, "go-previous-symbolic", 4 + (BTN - 48) / 2, 4 + (BTN - 48) / 2, 48, C_TXT);
        lui_hit(0, 0, BTN + 8, BAR, close_photo, NULL);
        char *t = g_strdup_printf("%d / %u", photo_idx + 1, photos->len);
        int h1 = lui_text_height(t, PT_TITLE, 0, LUI_BOLD);
        int h2 = lui_text_height(it->name, PT_SUB, w - BTN - 32, LUI_ELLIPSIZE);
        double ty = (BAR - h1 - h2) / 2;
        lui_text(cr, BTN + 16, ty, w - BTN - 32, 0, t, PT_TITLE, C_TXT, LUI_BOLD);
        lui_text(cr, BTN + 16, ty + h1, w - BTN - 32, 0, it->name, PT_SUB, C_SUB, LUI_ELLIPSIZE);
        g_free(t);
    }
}

/* ------------------------------------------------------------------ actions */
static void do_login(void *d) {
    if (login_busy) return;
    char *s = g_strstrip(g_strdup(e_srv.text->str));
    char *u = g_strstrip(g_strdup(e_usr.text->str));
    if (!*s || !*u) {
        g_free(login_msg);
        login_msg = g_strdup("Fyll i server och användare.");
        g_free(s); g_free(u);
        lui_redraw();
        return;
    }
    /* "host" -> "http://host:8096" */
    char *srv = strstr(s, "://") ? g_strdup(s) : g_strconcat("http://", s, NULL);
    while (*srv && srv[strlen(srv) - 1] == '/') srv[strlen(srv) - 1] = 0;
    const char *host = strstr(srv, "://") + 3;
    const char *slash = strchr(host, '/');
    char *hostpart = slash ? g_strndup(host, slash - host) : g_strdup(host);
    int no_port = hostpart[0] == '[' ? !strstr(hostpart, "]:") : !strchr(hostpart, ':');   /* [v6]:port */
    if (no_port) {
        char *t = g_strconcat(srv, ":8096", NULL);
        g_free(srv);
        srv = t;
    }
    g_free(hostpart);
    Job *j = job_new(JOB_LOGIN);
    g_free(j->srv);
    j->srv = srv;
    j->arg2 = u;
    j->arg3 = g_strdup(e_pw.text->str);
    memset(e_pw.text->str, 0, e_pw.text->len);
    g_string_truncate(e_pw.text, 0);
    g_free(s);
    login_busy = 1;
    g_free(login_msg);
    login_msg = g_strdup("Loggar in…");
    lui_focus(NULL);
    lui_redraw();
    job_start(j);
}

static void show_login(void) {
    gen++;
    g_ptr_array_set_size(nav, 0);
    set_title("Logga in på Emby");
    g_string_assign(e_srv.text, server ? server : "");
    g_string_truncate(e_usr.text, 0);
    g_string_truncate(e_pw.text, 0);
    g_clear_pointer(&login_msg, g_free);
    page = PAGE_LOGIN;
    lui_redraw();
    if (!e_srv.text->len) job_start(job_new(JOB_DISCOVER));
}

static void do_logout(void *d) {
    player_stop();
    if (logged_in()) job_start(job_new(JOB_LOGOUT));
    g_clear_pointer(&token, g_free);
    save_auth();
    show_login();
}

static void go_back(void *d) {
    if (!nav->len) return;
    Nav *n = g_ptr_array_steal_index(nav, nav->len - 1);
    if (!n->parent) {
        load_views();
    } else {
        load_children(n->parent, n->title);
    }
    nav_free(n);
}

static void open_folder(Item *it) {
    Nav *n = g_new0(Nav, 1);
    n->title = g_strdup(title);
    n->parent = g_strdup(parent_id);
    g_ptr_array_add(nav, n);
    char *id = g_strdup(it->id), *name = g_strdup(it->name);
    load_children(id, name);
    g_free(id); g_free(name);
}

static void play_music(GPtrArray *tracks, guint start) {
    GPtrArray *urls = g_ptr_array_new_with_free_func(g_free);
    if (music_titles) g_ptr_array_unref(music_titles);
    music_titles = g_ptr_array_new_with_free_func(g_free);
    char *base = g_strdup(server);
    while (*base && base[strlen(base) - 1] == '/') base[strlen(base) - 1] = 0;
    char *e_dev = urlenc(device_id), *e_tok = urlenc(token);
    for (guint k = 0; k < tracks->len; k++) {
        Item *t = g_ptr_array_index(tracks, (start + k) % tracks->len);
        g_ptr_array_add(music_titles, g_strdup(t->name));
        /* the original file (mpv plays mp3/flac/aac/ogg/opus); /Audio/{id}/universal returns HTTP 500 on Emby 4.9 */
        g_ptr_array_add(urls, g_strdup_printf("%s/Audio/%s/stream?static=true&DeviceId=%s&api_key=%s", base, t->id, e_dev, e_tok));
    }
    g_free(base); g_free(e_dev); g_free(e_tok);
    player_play(urls, 0, NULL);
    g_ptr_array_unref(urls);
    np_visible = 1;
    np_paused = 0;
    g_free(np_line); np_line = g_strdup(music_titles->len ? g_ptr_array_index(music_titles, 0) : "");
    g_free(np_time); np_time = g_strdup("");
    lui_redraw();
}

static GPtrArray *audio_items(void) {
    GPtrArray *a = g_ptr_array_new();
    for (guint i = 0; items && i < items->len; i++) {
        Item *it = g_ptr_array_index(items, i);
        if (!strcmp(it->type, "Audio")) g_ptr_array_add(a, it);
    }
    return a;
}

static void on_play_all(void *d) {
    GPtrArray *a = audio_items();
    if (a->len) play_music(a, 0);
    g_ptr_array_free(a, TRUE);
}

static void on_item(void *d) {
    Item *it = d;
    if (it->is_folder || !strcmp(it->type, "CollectionFolder") || !strcmp(it->type, "UserView")) {
        open_folder(it);
    } else if (!strcmp(it->type, "Audio")) {
        GPtrArray *a = audio_items();
        guint idx = 0;
        for (guint i = 0; i < a->len; i++)
            if (g_ptr_array_index(a, i) == it) idx = i;
        play_music(a, idx);
        g_ptr_array_free(a, TRUE);
    } else if (it->is_photo) {
        open_photo(it);
    } else if (is_video(it)) {
        np_visible = 0;
        Job *j = job_new(JOB_VIDEO);
        j->arg = g_strdup(it->id);
        j->title = g_strdup(it->name);
        job_start(j);           /* network: look up the media source, then start mpv */
        lui_redraw();
    }
}

static void np_prev(void *d) { mpv_cmd("[\"playlist-prev\"]"); }
static void np_pause(void *d) {
    mpv_cmd("[\"cycle\", \"pause\"]");
    np_paused = !np_paused;     /* icon flips at once; update_np confirms it from mpv every second */
    lui_redraw();
}
static void np_next(void *d) { mpv_cmd("[\"playlist-next\"]"); }
static void np_stop(void *d) { player_stop(); }

static double num(JsonNode *n, int *ok) {
    *ok = n && JSON_NODE_HOLDS_VALUE(n) && (json_node_get_value_type(n) == G_TYPE_DOUBLE || json_node_get_value_type(n) == G_TYPE_INT64);
    return *ok ? json_node_get_double(n) : 0;
}

static int update_np(void *d) {
    if (access("/run/lumia-screen-off", F_OK) == 0) return 1;   /* nobody can see it: skip the IPC round trips */
    if (!np_visible) return 1;
    if (!mpv_pid || kill(mpv_pid, 0) != 0) {
        mpv_pid = 0;
        np_visible = 0;
        lui_redraw();
        return 1;
    }
    JsonNode *pos = mpv("[\"get_property\", \"playlist-pos\"]");
    JsonNode *t = mpv("[\"get_property\", \"time-pos\"]");
    JsonNode *dur = mpv("[\"get_property\", \"duration\"]");
    JsonNode *paused = mpv("[\"get_property\", \"pause\"]");
    int okp, okt, okd;
    int p = (int)num(pos, &okp);
    double tt = num(t, &okt), dd = num(dur, &okd);
    int is_paused = paused && JSON_NODE_HOLDS_VALUE(paused) && json_node_get_value_type(paused) == G_TYPE_BOOLEAN &&
                    json_node_get_boolean(paused);
    if (paused && JSON_NODE_HOLDS_VALUE(paused)) np_paused = is_paused;   /* keep the last state if mpv did not answer */
    if (okp && music_titles && p >= 0 && p < (int)music_titles->len) {
        g_free(np_line);
        np_line = g_strdup_printf("%s %s", is_paused ? "⏸" : "♪", (char *)g_ptr_array_index(music_titles, p));
    }
    if (okt) {
        g_free(np_time);
        char dstr[32] = "?";
        if (okd) snprintf(dstr, sizeof dstr, "%d:%02d", (int)dd / 60, (int)dd % 60);
        np_time = g_strdup_printf("%d:%02d / %s", (int)tt / 60, (int)tt % 60, dstr);
    }
    if (pos) json_node_unref(pos);
    if (t) json_node_unref(t);
    if (dur) json_node_unref(dur);
    if (paused) json_node_unref(paused);
    lui_redraw();
    return 1;
}

static int on_key(unsigned long ks) {
    if (ks == XK_Escape) {
        if (page == PAGE_PHOTO) { close_photo(NULL); return 1; }
        if (nav->len) go_back(NULL);
        return 1;
    }
    return 0;
}

static void on_usr1(void *d) { lui_present(); }

/* ------------------------------------------------------------------ drawing */
static void icon_button(cairo_t *cr, double x, double y, double w, double h, const char *icon, int sensitive,
                        lui_cb cb, void *data) {
    int pr = sensitive && lui_pressed(x, y, w, h);
    if (pr) lui_round_rect(cr, x, y, w, h, 8, C_ACTIVE);
    lui_icon(cr, icon, x + (w - 48) / 2, y + (h - 48) / 2, 48, sensitive ? C_TXT : C_DIM);
    if (sensitive) lui_hit(x, y, w, h, cb, data);
}

#define ROW_H 100
static int h_line1, h_line2;      /* single-line heights of the two fonts, measured once */

static double row(cairo_t *cr, double y, int w, const char *icon, Item *pic, const char *l1, const char *l2, lui_cb cb,
                  void *data) {
    double rh = ROW_H;            /* fixed: hidden rows are skipped without laying out any text */
    if (!lui_scroll_visible(&list_scroll, y, rh)) return rh + 2;
    double tx = 24, tw = w - 48;
    if (icon) tx += 48 + 16, tw -= 48 + 16;
    if (pic && pic->image_tag) tx = 16 + THUMB + 16, tw = w - tx - 24;   /* picture instead of the icon */
    if (!h_line1) {
        h_line1 = lui_text_height("Ag", PT, 0, 0);
        h_line2 = lui_text_height("Ag", PT_SUB, 0, 0);
    }
    int h1 = h_line1, h2 = l2 && *l2 ? h_line2 : 0;
    int pr = lui_pressed(0, y, w, rh);
    lui_rect(cr, 0, y, w, rh, pr ? C_ACTIVE : C_ROW);
    if (pic && pic->image_tag) {
        cairo_surface_t *t = img_get(pic, 1, THUMB, THUMB, NULL);
        if (t) lui_image_fit(cr, t, 16, y + (rh - THUMB) / 2, THUMB, THUMB);
        else lui_icon(cr, pic->is_folder ? "folder" : "image-x-generic", 16 + (THUMB - 48) / 2, y + (rh - 48) / 2, 48, C_SUB);
    } else     if (icon) lui_icon(cr, icon, 24, y + (rh - 48) / 2, 48, C_TXT);
    double ty = y + (rh - h1 - h2) / 2;
    lui_text(cr, tx, ty, tw, 0, l1, PT, C_TXT, LUI_ELLIPSIZE);
    if (h2) lui_text(cr, tx, ty + h1, tw, 0, l2, PT_SUB, C_SUB, LUI_ELLIPSIZE);
    lui_hit(0, y, w, rh, cb, data);
    return rh + 2;
}

static double draw_np(cairo_t *cr, int w, int h) {
    if (!np_visible) return h;
    int h1 = lui_text_height(np_line ? np_line : "", PT, w - 32, LUI_ELLIPSIZE);
    int h2 = lui_text_height(np_time && *np_time ? np_time : " ", PT_SUB, w - 32, 0);
    double bh = 8 + h1 + h2 + 4 + BTN + 8;
    double y = h - bh;
    lui_rect(cr, 0, y, w, bh, C_NP);
    lui_text(cr, 16, y + 8, w - 32, 0, np_line ? np_line : "", PT, C_TXT, LUI_ELLIPSIZE);
    lui_text(cr, 16, y + 8 + h1, w - 32, 0, np_time ? np_time : "", PT_SUB, C_SUB, 0);
    /* keep clear of Onboard's keyboard icon (bottom right corner) */
    double bw = (w - 84 - 8 - 3 * 6) / 4.0, by = y + 8 + h1 + h2 + 4;
    const char *icons[] = {"media-skip-backward-symbolic",
                           np_paused ? "media-playback-start-symbolic" : "media-playback-pause-symbolic",
                                  "media-skip-forward-symbolic", "media-playback-stop-symbolic"};
    lui_cb cbs[] = {np_prev, np_pause, np_next, np_stop};
    for (int i = 0; i < 4; i++) {
        double bx = 8 + i * (bw + 6);
        int pr = lui_pressed(bx, by, bw, BTN);
        lui_round_rect(cr, bx, by, bw, BTN, 8, pr ? C_ACTIVE : 0x1f3048);
        lui_icon(cr, icons[i], bx + (bw - 48) / 2, by + (BTN - 48) / 2, 48, C_TXT);
        lui_hit(bx, by, bw, BTN, cbs[i], NULL);
    }
    return y;
}

static void draw_login(cairo_t *cr, int w, double y) {
    struct { const char *label; lui_entry_t *e; } f[] = {{"Server", &e_srv}, {"Användare", &e_usr}, {"Lösenord", &e_pw}};
    y += 12;
    for (int i = 0; i < 3; i++) {
        y += lui_text(cr, 20, y, w - 40, 0, f[i].label, PT_SUB, 0x8ab4f8, LUI_BOLD) + 4;
        lui_entry(cr, f[i].e, 20, y, w - 40, 80, PT);
        y += 80 + 14;
    }
    int pr = !login_busy && lui_pressed(20, y, w - 40, BTN);
    lui_rect(cr, 20, y, w - 40, BTN, pr ? 0x1c5fb0 : login_busy ? 0x505050 : C_ACTIVE);
    lui_text(cr, 20, y, w - 40, BTN, "Logga in", PT, C_TXT, LUI_BOLD | LUI_CENTER | LUI_VCENTER);
    if (!login_busy) lui_hit(20, y, w - 40, BTN, do_login, NULL);
    y += BTN + 12;
    if (login_msg) lui_text(cr, 20, y, w - 40, 0, login_msg, PT_SUB, login_busy ? C_SUB : C_ERR, LUI_WRAP);
}

static void draw(cairo_t *cr, int w, int h) {
    g_ptr_array_set_size(grave, 0);
    if (page == PAGE_PHOTO) { draw_photo(cr, w, h); return; }
    /* top bar: back, title, log out */
    int can_back = nav->len > 0 && page != PAGE_LOGIN;
    icon_button(cr, 4, 4, BTN, BTN, "go-previous-symbolic", can_back, go_back, NULL);
    lui_text(cr, BTN + 16, 0, w - 2 * BTN - 32, BAR, title ? title : "", PT_TITLE, C_TXT, LUI_BOLD | LUI_ELLIPSIZE | LUI_VCENTER);
    if (logged_in() && page != PAGE_LOGIN)
        icon_button(cr, w - BTN - 4, 4, BTN, BTN, "system-log-out-symbolic", 1, do_logout, NULL);
    double y = BAR, bottom = draw_np(cr, w, h);
    switch (page) {
    case PAGE_LOGIN: draw_login(cr, w, y); break;
    case PAGE_BUSY: lui_text(cr, 0, y, w, bottom - y, "Hämtar…", PT, C_SUB, LUI_CENTER | LUI_VCENTER); break;
    case PAGE_ERROR: lui_text(cr, 24, y + 24, w - 48, 0, error_text ? error_text : "", PT, C_ERR, LUI_WRAP); break;
    case PAGE_LIST: {
        lui_scroll_begin(cr, &list_scroll, 0, y, w, bottom - y);
        double cy = 0;
        GPtrArray *a = audio_items();
        if (a->len) {
            char *t = g_strdup_printf("Spela alla (%u)", a->len);
            cy += row(cr, cy, w, "media-playback-start-symbolic", NULL, t, NULL, on_play_all, NULL);
            g_free(t);
        }
        g_ptr_array_free(a, TRUE);
        for (guint i = 0; i < items->len; i++) {
            Item *it = g_ptr_array_index(items, i);
            if (!lui_scroll_visible(&list_scroll, cy, ROW_H)) { cy += ROW_H + 2; continue; }
            char *name = !strcmp(it->type, "Audio") && it->has_index && it->index ? g_strdup_printf("%d. %s", it->index, it->name)
                                                                               : g_strdup(it->name);
            GString *sub = g_string_new(NULL);
            if (it->year) g_string_append_printf(sub, "%d", it->year);
            if (it->ticks) g_string_append_printf(sub, "%s%d min", sub->len ? " · " : "", (int)((it->ticks + 300000000) / 600000000));
            if (it->is_folder && *it->type) g_string_append_printf(sub, "%s%s", sub->len ? " · " : "", it->type);
            cy += row(cr, cy, w, it->is_folder ? "folder" : NULL, it, name, sub->str, on_item, it);
            g_string_free(sub, TRUE);
            g_free(name);
        }
        if (!items->len) cy += 40 + lui_text(cr, 0, 40, w, 0, "(tomt)", PT, C_SUB, LUI_CENTER);
        lui_scroll_end(cr, &list_scroll, cy);
        break;
    }
    }
}

int main(int argc, char **argv) {
    if (lui_single_instance("lumia-emby")) return 0;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    if (lui_init("lumia-emby", "Emby")) return 1;
    lui_set_icon("emby-server");
    signal(SIGPIPE, SIG_IGN);
    load_auth();
    nav = g_ptr_array_new_with_free_func(nav_free);
    grave = g_ptr_array_new_with_free_func((GDestroyNotify)g_ptr_array_unref);
    items = g_ptr_array_new_with_free_func(item_free);
    e_srv.text = g_string_new(NULL);
    e_srv.placeholder = "server:8096";
    e_usr.text = g_string_new(NULL);
    e_usr.placeholder = "användarnamn";
    e_pw.text = g_string_new(NULL);
    e_pw.placeholder = "lösenord";
    e_pw.password = 1;
    e_pw.activate = do_login;
    lui_set_draw(draw);
    lui_set_key_handler(on_key);
    lui_set_hscroll_handler(on_hscroll);
    img_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)cairo_surface_destroy);
    img_pending = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    img_pool = g_thread_pool_new(img_work, NULL, 2, FALSE, NULL);
    g_thread_pool_set_sort_function(img_pool, img_newest_first, NULL);
    lui_on_signal(SIGUSR1, on_usr1, NULL);
    lui_timeout_add(1000, update_np, NULL);
    if (logged_in()) load_views();
    else show_login();
    lui_run();
    player_stop();
    return 0;
}
