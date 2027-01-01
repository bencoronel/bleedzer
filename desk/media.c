// MPRIS2 and notifications for the desk package, on sd-bus.
#include "bus.h"
#include "orders.h"
#include <dlfcn.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define PATH "/org/mpris/MediaPlayer2"
#define ROOT "org.mpris.MediaPlayer2"
#define PLAYER "org.mpris.MediaPlayer2.Player"
#define QUEUE 32

typedef struct { int kind; uint64_t num; float level; } order;

typedef struct {
    sd_bus *bus;
    // What show() was last told.
    bool has, on, loading, shuffle;
    char *track, *title, *album, *artists, *art, *url; // artists: one per line
    uint64_t at_ms, total_ms, stamp;
    float volume;
    int repeat;
    order queue[QUEUE];
    unsigned head, count;
} media;

static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

static void push(media *m, int kind, uint64_t num, float level) {
    if (m->count < QUEUE) m->queue[(m->head + m->count++) % QUEUE] = (order){ kind, num, level };
}

// The place in the track now, carried on from the last show().
static uint64_t position(const media *m) {
    uint64_t at = m->at_ms + (m->on && !m->loading ? now_ms() - m->stamp : 0);
    return m->total_ms && at > m->total_ms ? m->total_ms : at;
}

static const char *status(const media *m) { return !m->has ? "Stopped" : m->on ? "Playing" : "Paused"; }
static const char *loop_name(int repeat) { return repeat == 1 ? "Playlist" : repeat == 2 ? "Track" : "None"; }

static int get_fixed(sd_bus *b, const char *p, const char *i, const char *name, sd_bus_message *r, void *u, sd_bus_error *e) {
    (void)b, (void)p, (void)i, (void)u, (void)e;
    if (!strcmp(name, "Identity")) return sd_bus_message_append(r, "s", "Bleedzer");
    if (!strcmp(name, "DesktopEntry")) return sd_bus_message_append(r, "s", "bleedzer");
    if (!strncmp(name, "Supported", 9)) return sd_bus_message_append(r, "as", 0);
    if (!strcmp(name, "CanControl") || !strcmp(name, "CanRaise")) return sd_bus_message_append(r, "b", 1);
    if (!strcmp(name, "CanQuit") || !strcmp(name, "HasTrackList")) return sd_bus_message_append(r, "b", 0);
    return sd_bus_message_append(r, "d", 1.0); // the rates
}

static int get_metadata(media *m, sd_bus_message *r) {
    int e = sd_bus_message_open_container(r, 'a', "{sv}");
    if (e < 0) return e;
    if (!m->has) {
        e = sd_bus_message_append(r, "{sv}", "mpris:trackid", "o", PATH "/TrackList/NoTrack");
        return e < 0 ? e : sd_bus_message_close_container(r);
    }
    sd_bus_message_append(r, "{sv}", "mpris:trackid", "o", m->track);
    sd_bus_message_append(r, "{sv}", "mpris:length", "x", (int64_t)(m->total_ms * 1000));
    sd_bus_message_append(r, "{sv}", "xesam:title", "s", m->title);
    sd_bus_message_append(r, "{sv}", "xesam:album", "s", m->album);
    if (*m->art) sd_bus_message_append(r, "{sv}", "mpris:artUrl", "s", m->art);
    if (*m->url) sd_bus_message_append(r, "{sv}", "xesam:url", "s", m->url);
    sd_bus_message_open_container(r, 'e', "sv");
    sd_bus_message_append(r, "s", "xesam:artist");
    sd_bus_message_open_container(r, 'v', "as");
    sd_bus_message_open_container(r, 'a', "s");
    char *all = strdup(m->artists), *rest = all, *one;
    while (rest && (one = strsep(&rest, "\n")))
        if (*one) sd_bus_message_append(r, "s", one);
    free(all);
    for (int i = 0; i < 3; i++) sd_bus_message_close_container(r);
    return sd_bus_message_close_container(r);
}

static int get_player(sd_bus *b, const char *p, const char *i, const char *name, sd_bus_message *r, void *u, sd_bus_error *e) {
    (void)b, (void)p, (void)i, (void)e;
    media *m = u;
    if (!strcmp(name, "PlaybackStatus")) return sd_bus_message_append(r, "s", status(m));
    if (!strcmp(name, "LoopStatus")) return sd_bus_message_append(r, "s", loop_name(m->repeat));
    if (!strcmp(name, "Shuffle")) return sd_bus_message_append(r, "b", (int)m->shuffle);
    if (!strcmp(name, "Rate")) return sd_bus_message_append(r, "d", 1.0);
    if (!strcmp(name, "Volume")) return sd_bus_message_append(r, "d", (double)m->volume);
    if (!strcmp(name, "Position")) return sd_bus_message_append(r, "x", (int64_t)(position(m) * 1000));
    if (!strcmp(name, "Metadata")) return get_metadata(m, r);
    return sd_bus_message_append(r, "b", (int)m->has); // CanGoNext and the rest
}

static int set_player(sd_bus *b, const char *p, const char *i, const char *name, sd_bus_message *v, void *u, sd_bus_error *e) {
    (void)b, (void)p, (void)i;
    media *m = u;
    int r;
    if (!strcmp(name, "LoopStatus")) {
        const char *s;
        if ((r = sd_bus_message_read(v, "s", &s)) < 0) return r;
        for (int k = 0; k < 3; k++)
            if (!strcmp(s, loop_name(k))) return push(m, MEDIA_REPEAT, (uint64_t)k, 0), 0;
        return sd_bus_error_set_errno(e, -22);
    }
    if (!strcmp(name, "Shuffle")) {
        int on;
        if ((r = sd_bus_message_read(v, "b", &on)) < 0) return r;
        push(m, MEDIA_SHUFFLE, on != 0, 0);
    } else if (!strcmp(name, "Volume")) {
        double d;
        if ((r = sd_bus_message_read(v, "d", &d)) < 0) return r;
        push(m, MEDIA_VOLUME, 0, d > 0 ? (float)(d < 1 ? d : 1) : 0);
    } else {
        double rate; // only 1.0 is offered
        if ((r = sd_bus_message_read(v, "d", &rate)) < 0) return r;
    }
    return 0;
}

static int call(sd_bus_message *msg, void *u, sd_bus_error *e) {
    (void)e;
    media *m = u;
    const char *name = sd_bus_message_get_member(msg);
    if (!strcmp(name, "Next")) push(m, MEDIA_NEXT, 0, 0);
    else if (!strcmp(name, "Raise")) push(m, MEDIA_RAISE, 0, 0);
    else if (!strcmp(name, "Previous")) push(m, MEDIA_PREVIOUS, 0, 0);
    else if (!strcmp(name, "PlayPause")) push(m, MEDIA_TOGGLE, 0, 0);
    else if (!strcmp(name, "Play")) push(m, MEDIA_RESUME, 0, 0);
    else if (!strcmp(name, "Pause")) push(m, MEDIA_PAUSE, 0, 0);
    else if (!strcmp(name, "Stop")) push(m, MEDIA_PAUSE, 0, 0), push(m, MEDIA_SEEK, 0, 0);
    else if (!strcmp(name, "Seek")) {
        int64_t by;
        int r = sd_bus_message_read(msg, "x", &by);
        if (r < 0) return r;
        int64_t to = (int64_t)position(m) + by / 1000;
        if (m->has && m->total_ms && to > (int64_t)m->total_ms) push(m, MEDIA_NEXT, 0, 0);
        else if (m->has) push(m, MEDIA_SEEK, to > 0 ? (uint64_t)to : 0, 0);
    } else if (!strcmp(name, "SetPosition")) {
        const char *track;
        int64_t us;
        int r = sd_bus_message_read(msg, "ox", &track, &us);
        if (r < 0) return r;
        if (m->has && !strcmp(track, m->track) && us >= 0 && (!m->total_ms || (uint64_t)us / 1000 <= m->total_ms))
            push(m, MEDIA_SEEK, (uint64_t)us / 1000, 0);
    }
    return sd_bus_reply_method_return(msg, "");
}

#define METHOD(n, in) SD_BUS_METHOD(n, in, "", call, SD_BUS_VTABLE_UNPRIVILEGED)
#define FIXED(n, t) SD_BUS_PROPERTY(n, t, get_fixed, 0, SD_BUS_VTABLE_PROPERTY_CONST)
#define LIVE(n, t) SD_BUS_PROPERTY(n, t, get_player, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE)
#define RW(n, t) SD_BUS_WRITABLE_PROPERTY(n, t, get_player, set_player, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE | SD_BUS_VTABLE_UNPRIVILEGED)

static const sd_bus_vtable root_table[] = {
    SD_BUS_VTABLE_START(0),
    METHOD("Raise", ""), METHOD("Quit", ""),
    FIXED("CanQuit", "b"), FIXED("CanRaise", "b"), FIXED("HasTrackList", "b"), FIXED("Identity", "s"),
    FIXED("DesktopEntry", "s"), FIXED("SupportedUriSchemes", "as"), FIXED("SupportedMimeTypes", "as"),
    SD_BUS_VTABLE_END,
};

static const sd_bus_vtable player_table[] = {
    SD_BUS_VTABLE_START(0),
    METHOD("Next", ""), METHOD("Previous", ""), METHOD("Pause", ""), METHOD("PlayPause", ""),
    METHOD("Stop", ""), METHOD("Play", ""), METHOD("Seek", "x"), METHOD("SetPosition", "ox"), METHOD("OpenUri", "s"),
    SD_BUS_SIGNAL("Seeked", "x", 0),
    LIVE("PlaybackStatus", "s"), RW("LoopStatus", "s"), RW("Rate", "d"), RW("Shuffle", "b"), LIVE("Metadata", "a{sv}"),
    RW("Volume", "d"), SD_BUS_PROPERTY("Position", "x", get_player, 0, 0),
    FIXED("MinimumRate", "d"), FIXED("MaximumRate", "d"),
    LIVE("CanGoNext", "b"), LIVE("CanGoPrevious", "b"), LIVE("CanPlay", "b"), LIVE("CanPause", "b"), LIVE("CanSeek", "b"),
    FIXED("CanControl", "b"),
    SD_BUS_VTABLE_END,
};

static char *copy(const uint8_t *s, size_t n) { return strndup(n ? (const char *)s : "", n); }

bus_calls bd_bus;
// The tables point to it, only so that an old library does not link. Here none is linked.
const unsigned sd_bus_object_vtable_format = 242;
static bool bus_there;

static void bus_load(void) {
    static const char *const libs[] = { "libsystemd.so.0", "libelogind.so.0" };
#define X(f) #f,
    static const char *const names[] = { BUS_CALLS(X) };
#undef X
    enum { CALLS = sizeof names / sizeof *names };
    _Static_assert(sizeof bd_bus == CALLS * sizeof(void *), "a pointer for each name");
    for (size_t i = 0; i < sizeof libs / sizeof *libs && !bus_there; i++) {
        void *lib = dlopen(libs[i], RTLD_NOW | RTLD_LOCAL), *at[CALLS];
        if (!lib) continue;
        size_t n = 0;
        while (n < CALLS && (at[n] = dlsym(lib, names[n]))) n++;
        if (n < CALLS) { dlclose(lib); continue; }
        memcpy(&bd_bus, at, sizeof at);
        bus_there = true;
    }
}

sd_bus *bd_connect(const uint8_t *address, size_t n) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, bus_load);
    if (!bus_there) return NULL;
    sd_bus *bus = NULL;
    if (!n) return sd_bus_open_user(&bus) < 0 ? NULL : bus;
    char *a = copy(address, n);
    if (a && sd_bus_new(&bus) >= 0 && sd_bus_set_address(bus, a) >= 0 && sd_bus_set_bus_client(bus, 1) >= 0 && sd_bus_start(bus) >= 0) {
        free(a);
        return bus;
    }
    free(a);
    sd_bus_unref(bus);
    return NULL;
}

void bd_media_close(uint64_t h) {
    media *m = (media *)(uintptr_t)h;
    if (m->bus) sd_bus_flush_close_unref(m->bus);
    free(m->track), free(m->title), free(m->album), free(m->artists), free(m->art), free(m->url);
    free(m);
}

// Returns 0 if there is no bus or the name is taken.
uint64_t bd_media_open(const uint8_t *address, size_t n) {
    media *m = calloc(1, sizeof *m);
    if (!m) return 0;
    m->volume = 1;
    m->bus = bd_connect(address, n);
    if (!m->bus || sd_bus_add_object_vtable(m->bus, NULL, PATH, ROOT, root_table, m) < 0
        || sd_bus_add_object_vtable(m->bus, NULL, PATH, PLAYER, player_table, m) < 0
        || sd_bus_request_name(m->bus, ROOT ".bleedzer", 0) < 0) {
        bd_media_close((uint64_t)(uintptr_t)m);
        return 0;
    }
    return (uint64_t)(uintptr_t)m;
}

// Takes a new value into *slot; true if it differs.
static bool keep(char **slot, const uint8_t *s, size_t n) {
    char *next = copy(s, n);
    if (!next || (*slot && !strcmp(*slot, next))) return free(next), false;
    free(*slot);
    *slot = next;
    return true;
}

void bd_media_show(uint64_t h, const uint8_t *id, size_t id_n, const uint8_t *title, size_t title_n,
                   const uint8_t *album, size_t album_n, const uint8_t *artists, size_t artists_n,
                   const uint8_t *art, size_t art_n, const uint8_t *url, size_t url_n,
                   int32_t on, int32_t loading, uint64_t at_ms, uint64_t total_ms, float volume, int32_t shuffle, int32_t repeat) {
    media *m = (media *)(uintptr_t)h;
    // An object path takes letters, digits and _ only.
    char track[160] = "/org/bleedzer/track/_";
    size_t at = strlen(track) - (id_n ? 1 : 0);
    for (size_t i = 0; i < id_n && at < sizeof track - 1; i++) {
        uint8_t c = id[i];
        track[at++] = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ? (char)c : '_';
    }
    track[at] = 0;

    const char *old_status = status(m);
    uint64_t expected = position(m);
    bool had = m->has;
    bool same = !keep(&m->track, (const uint8_t *)track, strlen(track)) && had && id_n;
    bool meta = !same;
    meta |= keep(&m->title, title, title_n);
    meta |= keep(&m->album, album, album_n);
    meta |= keep(&m->artists, artists, artists_n);
    meta |= keep(&m->art, art, art_n);
    meta |= keep(&m->url, url, url_n);
    meta |= m->total_ms != total_ms;

    char *changed[12];
    int n = 0;
    if (m->shuffle != (shuffle != 0)) changed[n++] = "Shuffle";
    if (m->repeat != repeat) changed[n++] = "LoopStatus";
    if (m->volume != volume) changed[n++] = "Volume";
    m->has = id_n != 0;
    m->on = on != 0;
    m->loading = loading != 0;
    m->at_ms = at_ms;
    m->total_ms = total_ms;
    m->stamp = now_ms();
    m->volume = volume;
    m->shuffle = shuffle != 0;
    m->repeat = repeat;
    if (strcmp(old_status, status(m))) changed[n++] = "PlaybackStatus";
    if (meta) changed[n++] = "Metadata";
    if (had != m->has) {
        static char *can[] = { "CanGoNext", "CanGoPrevious", "CanPlay", "CanPause", "CanSeek" };
        for (int i = 0; i < 5; i++) changed[n++] = can[i];
    }
    changed[n] = NULL;
    if (n) sd_bus_emit_properties_changed_strv(m->bus, PATH, PLAYER, changed);
    if (same && (at_ms > expected + 1500 || expected > at_ms + 1500))
        sd_bus_emit_signal(m->bus, PATH, PLAYER, "Seeked", "x", (int64_t)(at_ms * 1000));
    sd_bus_flush(m->bus);
}

// Serves what has arrived, without waiting, and hands over the next order: its kind, or 0.
int32_t bd_media_next(uint64_t h, uint64_t *num, float *level) {
    media *m = (media *)(uintptr_t)h;
    while (sd_bus_process(m->bus, NULL) > 0) {}
    sd_bus_flush(m->bus);
    if (!m->count) return 0;
    order o = m->queue[m->head];
    m->head = (m->head + 1) % QUEUE;
    m->count--;
    *num = o.num;
    *level = o.level;
    return o.kind;
}

// Notifications: one bus for the process, and the id of the last one so the next replaces it.
static pthread_mutex_t note_mu = PTHREAD_MUTEX_INITIALIZER;
static sd_bus *note_bus;
static uint32_t note_id;

static int noted(sd_bus_message *r, void *u, sd_bus_error *e) {
    (void)u, (void)e;
    if (!sd_bus_message_is_method_error(r, NULL)) sd_bus_message_read(r, "u", &note_id);
    return 0;
}

static int note(const char *title, const char *body, const char *art) {
    sd_bus_message *m = NULL;
    int r = sd_bus_message_new_method_call(note_bus, &m, "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
                                           "org.freedesktop.Notifications", "Notify");
    if (r >= 0) r = sd_bus_message_append(m, "susssas", "Bleedzer", note_id, "bleedzer", title, body, 0);
    if (r >= 0) r = sd_bus_message_open_container(m, 'a', "{sv}");
    if (r >= 0) r = sd_bus_message_append(m, "{sv}", "desktop-entry", "s", "bleedzer");
    if (r >= 0) r = sd_bus_message_append(m, "{sv}", "transient", "b", 1);
    if (r >= 0 && *art) r = sd_bus_message_append(m, "{sv}", "image-path", "s", art);
    if (r >= 0) r = sd_bus_message_close_container(m);
    if (r >= 0) r = sd_bus_message_append(m, "i", -1);
    if (r >= 0) r = sd_bus_call_async(note_bus, NULL, m, noted, NULL, 0);
    sd_bus_message_unref(m);
    return r;
}

// Never waits for the notification server: its answer is read on the next call.
void bd_notify(const uint8_t *address, size_t address_n, const uint8_t *title, size_t title_n, const uint8_t *body, size_t body_n,
               const uint8_t *art, size_t art_n) {
    pthread_mutex_lock(&note_mu);
    if (!note_bus) note_bus = bd_connect(address, address_n);
    char *t = copy(title, title_n), *b = copy(body, body_n), *a = copy(art, art_n);
    if (note_bus && t && b && a) {
        int r;
        while ((r = sd_bus_process(note_bus, NULL)) > 0) {}
        if (r >= 0) r = note(t, b, a);
        if (r >= 0) r = sd_bus_flush(note_bus);
        if (r < 0) note_bus = sd_bus_flush_close_unref(note_bus);
    }
    free(t), free(b), free(a);
    pthread_mutex_unlock(&note_mu);
}
