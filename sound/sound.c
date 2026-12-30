// The speaker for the sound package, on libmpv. Every mpv call is async, so none blocks the caller.
#include <math.h>
#include <mpv/client.h>
#include <mpv/stream_cb.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LIMIT ((size_t)512 << 20)
#define TAIL 128
// A live station never ends: past KEEP, what has been read is let go, but for its last half.
#ifndef KEEP
#define KEEP ((size_t)64 << 20)
#endif

// The bytes of one track. Held by the speaker and by each open mpv stream.
typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    uint8_t *buf;
    size_t len, cap;
    uint64_t size; // 0: unknown
    uint64_t base, read; // where buf begins, and the furthest byte read
    bool done, dead, loaded;
    int refs;
    uint64_t gen;
} track;

typedef struct {
    track *t;
    uint64_t pos;
} cursor;

typedef struct speaker {
    struct speaker *next;
    uint64_t id;
    mpv_handle *mpv;
    pthread_mutex_t mu; // guards cur and queued
    track *cur, *queued; // queued: whole, and goes on where cur ends
    // The rest belongs to the thread that controls.
    uint64_t made, gen, at_ms, total_ms;
    int64_t next_entry;
    // mpv is on what was next, but the end of the old one still sounds; and it is over, not told yet.
    bool crossing, turned;
    uint64_t next_total_ms;
    int64_t end_us; // mpv says a track has ended when it is all in the output, which still has to sound
    int64_t entry, seek_ms; // -1: none
    // Until a seek is over mpv still tells the old position. Orders not answered yet, what comes next, and when to give up.
    int asked;
    enum { SETTLED, TO_SEEK, TO_RESTART } turn;
    int64_t until_us;
    bool paused, loaded, ended, failed;
} speaker;

// Handles are numbers, never reused, so a feed that outlives its speaker finds nothing.
static pthread_mutex_t all_mu = PTHREAD_MUTEX_INITIALIZER;
static speaker *all;
static uint64_t ids;

static void track_drop(track *t) {
    pthread_mutex_lock(&t->mu);
    int left = --t->refs;
    pthread_mutex_unlock(&t->mu);
    if (left) return;
    pthread_mutex_destroy(&t->mu);
    pthread_cond_destroy(&t->cv);
    free(t->buf);
    free(t);
}

static void track_set(track *t, bool *flag) {
    pthread_mutex_lock(&t->mu);
    *flag = true;
    pthread_cond_broadcast(&t->cv);
    pthread_mutex_unlock(&t->mu);
}

static int64_t cb_read(void *cookie, char *out, uint64_t want) {
    cursor *c = cookie;
    track *t = c->t;
    int64_t n = 0;
    pthread_mutex_lock(&t->mu);
    for (;;) {
        if (t->dead) { n = -1; break; }
        if (c->pos < t->base) c->pos = t->base;
        if (c->pos < t->base + t->len) {
            size_t at = (size_t)(c->pos - t->base);
            n = (int64_t)(t->len - at < want ? t->len - at : want);
            memcpy(out, t->buf + at, (size_t)n);
            break;
        }
        if (t->done || (t->size && c->pos >= t->size)) break;
        // While opening, lavf peeks at the last bytes (ID3v1); waiting would delay the start to the end of the download.
        if (!t->loaded && t->size > TAIL && c->pos >= t->size - TAIL) {
            n = (int64_t)(t->size - c->pos < want ? t->size - c->pos : want);
            memset(out, 0, (size_t)n);
            break;
        }
        pthread_cond_wait(&t->cv, &t->mu);
    }
    if (n > 0) c->pos += (uint64_t)n;
    if (c->pos > t->read) t->read = c->pos;
    pthread_mutex_unlock(&t->mu);
    return n;
}

static int64_t cb_seek(void *cookie, int64_t to) {
    cursor *c = cookie;
    if (to < 0) return MPV_ERROR_GENERIC;
    pthread_mutex_lock(&c->t->mu);
    c->pos = (uint64_t)to;
    pthread_mutex_unlock(&c->t->mu);
    return to;
}

static int64_t cb_size(void *cookie) {
    track *t = ((cursor *)cookie)->t;
    pthread_mutex_lock(&t->mu);
    int64_t n = t->size ? (int64_t)t->size : t->done ? (int64_t)(t->base + t->len) : MPV_ERROR_UNSUPPORTED;
    pthread_mutex_unlock(&t->mu);
    return n;
}

static void cb_close(void *cookie) {
    cursor *c = cookie;
    track_drop(c->t);
    free(c);
}

static int cb_open(void *user, char *uri, mpv_stream_cb_info *info) {
    speaker *s = user;
    unsigned long long gen = 0;
    cursor *c = calloc(1, sizeof *c);
    if (!c || sscanf(uri, "bleedzer://%llu", &gen) != 1) goto no;
    pthread_mutex_lock(&s->mu);
    track *t = s->cur && s->cur->gen == gen ? s->cur : s->queued && s->queued->gen == gen ? s->queued : NULL;
    if (t) {
        c->t = t;
        pthread_mutex_lock(&c->t->mu);
        c->t->refs++;
        pthread_mutex_unlock(&c->t->mu);
    }
    pthread_mutex_unlock(&s->mu);
    if (!c->t) goto no;
    // No cancel_fn: mpv 0.42 can call it on a cookie it has already closed. Dropping the track wakes its reads.
    *info = (mpv_stream_cb_info){ .cookie = c, .read_fn = cb_read, .seek_fn = cb_seek, .size_fn = cb_size, .close_fn = cb_close };
    return 0;
no:
    free(c);
    return MPV_ERROR_LOADING_FAILED;
}

#define SEEK_ID UINT64_MAX

static void command(speaker *s, uint64_t id, const char **args) { mpv_command_async(s->mpv, id, args); }

static void set_pause(speaker *s) {
    int flag = s->paused;
    mpv_set_property_async(s->mpv, 0, "pause", MPV_FORMAT_FLAG, &flag);
}

static void seek_now(speaker *s, int64_t ms) {
    char secs[32];
    // Integers only: the decimal point of %f follows the locale.
    snprintf(secs, sizeof secs, "%lld.%03lld", (long long)(ms / 1000), (long long)(ms % 1000));
    s->asked++;
    s->turn = TO_SEEK;
    // What cannot be sought in never says so: its position must not stay still for good.
    s->until_us = mpv_get_time_us(s->mpv) + 2000000;
    command(s, SEEK_ID, (const char *[]){ "seek", secs, "absolute+exact", NULL });
}

static void track_free(track *t) {
    if (!t) return;
    track_set(t, &t->dead);
    track_drop(t);
}

// Swaps the current track, waking whoever waits on the old one.
static void replace(speaker *s, track *t) {
    pthread_mutex_lock(&s->mu);
    track *old = s->cur;
    s->cur = t;
    pthread_mutex_unlock(&s->mu);
    track_free(old);
}

// Takes the next track out of its place.
static track *take_next(speaker *s) {
    pthread_mutex_lock(&s->mu);
    track *t = s->queued;
    s->queued = NULL;
    pthread_mutex_unlock(&s->mu);
    s->next_entry = -1;
    return t;
}

static void observe(speaker *s) {
    mpv_observe_property(s->mpv, s->gen, "time-pos", MPV_FORMAT_DOUBLE);
    mpv_observe_property(s->mpv, s->gen, "duration", MPV_FORMAT_DOUBLE);
    mpv_observe_property(s->mpv, s->gen, "eof-reached", MPV_FORMAT_FLAG);
}

// mpv went on to the next track by itself.
static void cross(speaker *s) {
    mpv_unobserve_property(s->mpv, s->gen);
    s->entry = s->next_entry;
    track *t = take_next(s);
    s->gen = t->gen;
    replace(s, t);
    s->next_total_ms = 0;
    s->seek_ms = -1;
    s->turn = SETTLED;
    s->loaded = s->ended = s->failed = false;
    s->crossing = true;
    observe(s);
}

static void end(speaker *s) {
    uint64_t total = s->crossing ? s->next_total_ms : s->total_ms;
    int64_t left = total > s->at_ms ? (int64_t)(total - s->at_ms) : 0;
    if (!s->ended) s->end_us = mpv_get_time_us(s->mpv) + (left < 1000 ? left : 0) * 1000;
    s->ended = true;
}

static void crossed(speaker *s) {
    if (!s->crossing) return;
    s->crossing = false;
    s->turned = true;
    s->at_ms = 0;
    s->total_ms = s->next_total_ms;
}

// Takes in what mpv has said, without waiting.
static void drain(speaker *s) {
    for (;;) {
        mpv_event *e = mpv_wait_event(s->mpv, 0);
        switch (e->event_id) {
        case MPV_EVENT_NONE:
            return;
        case MPV_EVENT_COMMAND_REPLY: {
            if (e->reply_userdata == SEEK_ID) {
                if (--s->asked == 0 && e->error < 0) s->turn = SETTLED;
                break;
            }
            bool ahead = s->queued && e->reply_userdata == s->queued->gen;
            if (!ahead && e->reply_userdata != s->gen) break;
            if (e->error < 0) {
                if (ahead) track_free(take_next(s));
                else s->failed = true;
                break;
            }
            mpv_node *r = &((mpv_event_command *)e->data)->result;
            if (r->format != MPV_FORMAT_NODE_MAP) break;
            for (int i = 0; i < r->u.list->num; i++)
                if (!strcmp(r->u.list->keys[i], "playlist_entry_id")) *(ahead ? &s->next_entry : &s->entry) = r->u.list->values[i].u.int64;
            break;
        }
        case MPV_EVENT_SEEK:
            if (s->turn == TO_SEEK && !s->asked) s->turn = TO_RESTART;
            break;
        case MPV_EVENT_PLAYBACK_RESTART:
            if (s->turn == TO_RESTART) s->turn = SETTLED;
            break;
        case MPV_EVENT_START_FILE: {
            int64_t entry = ((mpv_event_start_file *)e->data)->playlist_entry_id;
            // Observed afresh for each track, so that a late value of the old one cannot pass for this one.
            if (s->queued && entry == s->next_entry) cross(s);
            else if (entry == s->entry) observe(s);
            break;
        }
        case MPV_EVENT_FILE_LOADED:
            if (s->entry < 0 || !s->cur) break;
            s->loaded = true;
            track_set(s->cur, &s->cur->loaded);
            if (s->seek_ms >= 0) seek_now(s, s->seek_ms);
            s->seek_ms = -1;
            break;
        case MPV_EVENT_PROPERTY_CHANGE: {
            mpv_event_property *p = e->data;
            if (e->reply_userdata != s->gen || p->format == MPV_FORMAT_NONE) break;
            if (!strcmp(p->name, "eof-reached")) {
                if (*(int *)p->data) end(s);
                else s->ended = false;
                // The next one came just as this ended, and mpv had paused there.
                if (s->ended && s->queued) set_pause(s);
            } else {
                double v = *(double *)p->data;
                uint64_t ms = v > 0 ? (uint64_t)(v * 1000 + .5) : 0;
                if (!strcmp(p->name, "duration")) *(s->crossing ? &s->next_total_ms : &s->total_ms) = ms;
                // It stays at 0 until the old one has sounded to its end.
                else if (s->crossing && v <= 0) break;
                else if (s->seek_ms < 0 && (s->turn == SETTLED || mpv_get_time_us(s->mpv) > s->until_us)) {
                    crossed(s);
                    s->at_ms = ms;
                }
            }
            break;
        }
        case MPV_EVENT_END_FILE: {
            mpv_event_end_file *f = e->data;
            if (f->playlist_entry_id != s->entry) break;
            crossed(s);
            if (f->reason == MPV_END_FILE_REASON_ERROR) s->failed = true;
            if (f->reason == MPV_END_FILE_REASON_EOF) end(s);
            break;
        }
        default:
            break;
        }
    }
}

// ao is "" for the system's output, or an mpv output name such as "null". Returns 0 on failure.
uint64_t bs_new(const char *ao, size_t ao_len) {
    char name[64];
    if (ao_len >= sizeof name) return 0;
    memcpy(name, ao, ao_len);
    name[ao_len] = 0;
    speaker *s = calloc(1, sizeof *s);
    if (!s) return 0;
    pthread_mutex_init(&s->mu, NULL);
    s->entry = s->next_entry = s->seek_ms = -1;
    s->mpv = mpv_create();
    if (!s->mpv) goto no;
    static const char *const options[][2] = {
        { "config", "no" }, { "terminal", "no" }, { "load-scripts", "no" }, { "ytdl", "no" }, { "osc", "no" },
        { "input-default-bindings", "no" }, { "vo", "null" }, { "vid", "no" }, { "audio-display", "no" },
        { "load-stats-overlay", "no" }, { "load-console", "no" }, { "load-commands", "no" }, { "load-select", "no" },
        { "load-positioning", "no" }, { "load-context-menu", "no" }, { "load-auto-profiles", "no" }, { "idle", "yes" }, { "keep-open", "yes" }, { "demuxer", "lavf" }, { "audio-client-name", "Bleedzer" },
    };
    for (size_t i = 0; i < sizeof options / sizeof *options; i++)
        mpv_set_option_string(s->mpv, options[i][0], options[i][1]);
    if (name[0] && mpv_set_option_string(s->mpv, "ao", name) < 0) goto no;
    if (mpv_initialize(s->mpv) < 0) goto no;
    if (mpv_stream_cb_add_ro(s->mpv, "bleedzer", s, cb_open) < 0) goto no;
    pthread_mutex_lock(&all_mu);
    s->id = ++ids;
    s->next = all;
    all = s;
    uint64_t id = s->id;
    pthread_mutex_unlock(&all_mu);
    return id;
no:
    if (s->mpv) mpv_terminate_destroy(s->mpv);
    pthread_mutex_destroy(&s->mu);
    free(s);
    return 0;
}

// The link that points at the speaker of this handle; call with all_mu held.
static speaker **find(uint64_t h) {
    speaker **p = &all;
    while (*p && (*p)->id != h) p = &(*p)->next;
    return p;
}

// For the thread that controls, which is also the only one that closes.
static speaker *of(uint64_t h) {
    pthread_mutex_lock(&all_mu);
    speaker *s = *find(h);
    pthread_mutex_unlock(&all_mu);
    return s;
}

static track *track_new(uint64_t size) {
    track *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    pthread_mutex_init(&t->mu, NULL);
    pthread_cond_init(&t->cv, NULL);
    t->refs = 1;
    t->size = size <= LIMIT ? size : 0;
    return t;
}

static void load(speaker *s, const track *t, const char *how) {
    char uri[40];
    snprintf(uri, sizeof uri, "bleedzer://%llu", (unsigned long long)t->gen);
    command(s, t->gen, (const char *[]){ "loadfile", uri, how, NULL });
}

// Drops what there is and starts t.
static void start(speaker *s, track *t) {
    if (s->gen) mpv_unobserve_property(s->mpv, s->gen);
    track_free(take_next(s));
    s->gen = ++s->made;
    s->at_ms = s->total_ms = 0;
    s->entry = s->seek_ms = -1;
    s->turn = SETTLED;
    s->loaded = s->ended = s->crossing = s->turned = false;
    s->failed = !t;
    if (t) t->gen = s->gen;
    replace(s, t);
    if (!t) return;
    set_pause(s);
    load(s, t, "replace");
}

void bs_begin(uint64_t h, uint64_t size) {
    speaker *s = of(h);
    drain(s);
    start(s, track_new(size));
}

void bs_unappend(uint64_t h) {
    speaker *s = of(h);
    drain(s);
    if (!s->queued) return;
    track_free(take_next(s));
    command(s, 0, (const char *[]){ "playlist-clear", NULL });
}

// A whole track, to sound right after the current one. It takes the place of another that waits.
void bs_append(uint64_t h, const uint8_t *bytes, size_t n) {
    speaker *s = of(h);
    bs_unappend(h);
    if (!n || n > LIMIT) return;
    track *t = track_new(n);
    if (!t) return;
    t->buf = malloc(n);
    if (!t->buf) { track_free(t); return; }
    memcpy(t->buf, bytes, n);
    t->len = t->cap = n;
    t->done = true;
    t->gen = ++s->made;
    pthread_mutex_lock(&s->mu);
    s->queued = t;
    pthread_mutex_unlock(&s->mu);
    load(s, t, "append");
}

// Goes to the next track now, unless it is there already.
void bs_turn(uint64_t h) {
    speaker *s = of(h);
    drain(s);
    if (s->queued) {
        start(s, take_next(s));
        return;
    }
    crossed(s);
    s->turned = false;
}

// The number of the current track, for a feed.
uint64_t bs_track(uint64_t h) { return of(h)->gen; }

// push and finish may come from any thread. The track is held only if it is still the current one.
static track *hold(uint64_t h, uint64_t gen) {
    track *t = NULL;
    pthread_mutex_lock(&all_mu);
    speaker *s = *find(h);
    if (s) {
        pthread_mutex_lock(&s->mu);
        if (s->cur && s->cur->gen == gen) {
            t = s->cur;
            pthread_mutex_lock(&t->mu);
            t->refs++;
            pthread_mutex_unlock(&t->mu);
        }
        pthread_mutex_unlock(&s->mu);
    }
    pthread_mutex_unlock(&all_mu);
    return t;
}

// False once the track has been dropped, or takes no more.
bool bs_push(uint64_t h, uint64_t gen, const uint8_t *bytes, size_t n) {
    track *t = hold(h, gen);
    if (!t) return false;
    bool ok = false;
    pthread_mutex_lock(&t->mu);
    if (!t->size && t->len > KEEP && t->read > t->base + KEEP - KEEP / 4) {
        size_t old = (size_t)(t->read - t->base - KEEP / 2);
        if (old > t->len) old = t->len;
        memmove(t->buf, t->buf + old, t->len - old);
        t->base += old;
        t->len -= old;
    }
    if (!t->done && !t->dead && n <= LIMIT - t->len) {
        if (t->len + n > t->cap) {
            size_t cap = t->cap ? t->cap : t->size ? (size_t)t->size : 1 << 20;
            while (cap < t->len + n) cap *= 2;
            uint8_t *more = realloc(t->buf, cap);
            if (more) { t->buf = more; t->cap = cap; }
        }
        if (t->len + n <= t->cap) {
            if (n) memcpy(t->buf + t->len, bytes, n);
            t->len += n;
            ok = true;
            pthread_cond_broadcast(&t->cv);
        } else {
            t->done = true;
        }
    }
    pthread_mutex_unlock(&t->mu);
    track_drop(t);
    return ok;
}

void bs_finish(uint64_t h, uint64_t gen) {
    track *t = hold(h, gen);
    if (!t) return;
    track_set(t, &t->done);
    track_drop(t);
}

void bs_pause(uint64_t h, int32_t on) {
    speaker *s = of(h);
    s->paused = on != 0;
    set_pause(s);
}

void bs_seek(uint64_t h, uint64_t ms) {
    speaker *s = of(h);
    drain(s);
    if (ms > INT64_MAX) ms = INT64_MAX;
    s->at_ms = ms;
    s->ended = false;
    if (s->loaded) seek_now(s, (int64_t)ms);
    else s->seek_ms = (int64_t)ms;
}

void bs_volume(uint64_t h, float v) {
    // mpv cubes its volume into the gain; the cube root makes ours the gain itself.
    double percent = v > 0 ? 100 * cbrt(v < 1 ? v : 1) : 0;
    mpv_set_property_async(of(h)->mpv, 0, "volume", MPV_FORMAT_DOUBLE, &percent);
}

// flags: 1 ended, 2 failed, 4 went on to the appended track, told once.
void bs_state(uint64_t h, uint64_t *at_ms, uint64_t *total_ms, uint32_t *flags) {
    speaker *s = of(h);
    drain(s);
    *at_ms = s->at_ms;
    *total_ms = s->total_ms;
    // With another behind it, the end is not one: mpv goes on.
    bool ended = s->ended && !s->queued && !s->crossing && mpv_get_time_us(s->mpv) >= s->end_us;
    *flags = (ended ? 1u : 0u) | (s->failed ? 2u : 0u) | (s->turned ? 4u : 0u);
    s->turned = false;
}

void bs_close(uint64_t h) {
    pthread_mutex_lock(&all_mu);
    speaker **p = find(h);
    speaker *s = *p;
    if (s) *p = s->next;
    pthread_mutex_unlock(&all_mu);
    if (!s) return;
    track_free(take_next(s));
    replace(s, NULL); // first, so that no read keeps mpv from ending
    mpv_terminate_destroy(s->mpv);
    pthread_mutex_destroy(&s->mu);
    free(s);
}
