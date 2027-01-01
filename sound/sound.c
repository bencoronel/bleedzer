// The speaker for the sound package. A worker decodes ahead into a ring and the output takes from it, so neither the
// network nor the decoder is ever waited for by what sounds, nor by the caller.
//
// Locks, in the order they are taken: all_mu, out_mu, the output's own, mu, a track's.
#include "engine.h"
#include <libavutil/log.h>
#include <libavutil/time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define RING ((size_t)1 << 16) // frames: a second and a half at 44100
#define START_MS 50 // decoded before a track begins to sound
#define STALL_MS 500 // the same once the bytes have run short, so that it does not stutter
#define OUTPUT_TRIES 10

typedef struct speaker {
    struct speaker *next;
    uint64_t id;
    bool silent, nowhere;
    pthread_t worker;

    pthread_mutex_t out_mu; // guards out
    out *out;

    pthread_mutex_t mu; // guards the rest
    pthread_cond_t cv; // wakes the worker
    bool quit, lost; // lost: the output has gone away
    track *cur, *queued; // queued: whole, and goes on where cur ends
    uint64_t made; // tracks so far
    uint64_t turn, from; // each start or seek is a turn, which begins at `from` ms of cur

    // Frames, counted from the start of the turn: decoded, given to the output, and heard.
    float ring[RING * 2];
    uint64_t written, taken, heard;
    int rate;
    bool over; // all of the track is in the ring
    bool resting; // the output has been left alone
    int need_ms; // to have in the ring before going on
    // What the output has: how much when it was last known, the silence at its end, and the sound before that.
    uint64_t held, quiet, run;
    int64_t held_at; // 0: it stands still

    // In the ring, `queued` begins at mark; and the output has begun with it, but the end of the old one still sounds.
    bool joined, crossing;
    uint64_t mark, zero; // zero: where the track that sounds began
    uint64_t base_ms, total_ms, next_total_ms;
    bool paused, failed, turned;
    float volume, gain;
} speaker;

// Handles are numbers, never reused, so a feed that outlives its speaker finds nothing.
static pthread_mutex_t all_mu = PTHREAD_MUTEX_INITIALIZER;
static speaker *all;
static uint64_t ids;

static void track_free(track *t) {
    if (!t) return;
    track_set(t, &t->dead, true);
    track_drop(t);
}

static uint64_t least(uint64_t a, uint64_t b) { return a < b ? a : b; }

// --- With mu held

static uint64_t held_now(const speaker *s, int64_t now) {
    if (!s->held_at || now <= s->held_at) return s->held;
    uint64_t gone = (uint64_t)(now - s->held_at) * (uint64_t)s->rate / 1000000;
    return gone < s->held ? s->held - gone : 0;
}

static void listen(speaker *s, int64_t now) {
    uint64_t held = held_now(s, now);
    uint64_t heard = s->taken - least(s->run, held > s->quiet ? held - s->quiet : 0);
    if (heard > s->heard) s->heard = heard;
    if (s->crossing && s->heard >= s->mark) {
        s->crossing = false;
        s->turned = true;
        s->zero = s->mark;
        s->base_ms = 0;
        s->total_ms = s->next_total_ms;
        pthread_cond_broadcast(&s->cv);
    }
    if (s->over && s->queued && s->heard == s->written) pthread_cond_broadcast(&s->cv);
}

static bool enough(const speaker *s) {
    uint64_t have = s->written - s->taken;
    return s->over || have >= least((uint64_t)s->need_ms * (uint64_t)s->rate / 1000, RING / 2);
}

// Forgets what is decoded, to begin at ms of cur.
static void turn_to(speaker *s, uint64_t ms) {
    s->turn++;
    s->from = s->base_ms = ms;
    s->written = s->taken = s->heard = s->zero = s->mark = 0;
    s->held = s->quiet = s->run = 0;
    s->held_at = 0;
    s->over = s->joined = s->crossing = s->failed = false;
    s->resting = true;
    s->need_ms = START_MS;
    if (s->cur) track_set(s->cur, &s->cur->stir, true);
    pthread_cond_broadcast(&s->cv);
}

// --- The output

static size_t on_fill(void *user, float *to, size_t frames, size_t held) {
    speaker *s = user;
    pthread_mutex_lock(&s->mu);
    if (s->paused || s->resting) { pthread_mutex_unlock(&s->mu); return 0; }
    size_t n = 0;
    if (enough(s)) {
        s->need_ms = 0;
        n = (size_t)least(s->written - s->taken, frames);
    }
    if (n < frames && !s->over && !s->need_ms) s->need_ms = STALL_MS;
    float gain = s->gain, step = 100.0f / (float)s->rate; // from nothing to all in 10 ms: no clicks
    for (size_t i = 0; i < n; i++) {
        const float *in = s->ring + (s->taken + i) % RING * 2;
        gain = gain < s->volume ? (gain + step < s->volume ? gain + step : s->volume) : (gain - step > s->volume ? gain - step : s->volume);
        to[2 * i] = in[0] * gain;
        to[2 * i + 1] = in[1] * gain;
    }
    s->gain = gain;
    memset(to + 2 * n, 0, (frames - n) * 2 * sizeof *to);
    s->taken += n;
    if (n) s->run = s->quiet ? n : s->run + n;
    s->quiet = n ? frames - n : s->quiet + frames;
    s->held = held + frames;
    s->held_at = av_gettime_relative();
    if (s->joined && s->taken > s->mark) {
        s->joined = false;
        s->crossing = true;
        track_free(s->cur);
        s->cur = s->queued;
        s->queued = NULL;
    }
    // By now all has been heard, however far the output is.
    if (s->quiet > s->held + (uint64_t)s->rate) {
        s->resting = true;
        s->held = 0;
    }
    listen(s, s->held_at);
    if (s->written - s->taken <= RING / 2) pthread_cond_broadcast(&s->cv);
    pthread_mutex_unlock(&s->mu);
    return frames;
}

static void on_gone(void *user) {
    speaker *s = user;
    pthread_mutex_lock(&s->mu);
    s->lost = true;
    pthread_cond_broadcast(&s->cv);
    pthread_mutex_unlock(&s->mu);
}

// Has the output run or stand still, as things are now.
static void settle(speaker *s) {
    pthread_mutex_lock(&s->out_mu);
    pthread_mutex_lock(&s->mu);
    if (s->resting && !s->paused && s->written > s->taken && enough(s)) s->resting = false;
    bool on = s->out && !s->paused && !s->resting;
    int64_t now = av_gettime_relative();
    if (!on) s->held = held_now(s, now);
    s->held_at = on ? (s->held_at ? s->held_at : now) : 0;
    pthread_mutex_unlock(&s->mu);
    if (s->out) s->out->run(s->out, on);
    pthread_mutex_unlock(&s->out_mu);
}

// For whoever controls: swaps the track, or not, and begins at ms of it.
static void begin(speaker *s, track *t, bool swap, uint64_t ms) {
    pthread_mutex_lock(&s->out_mu);
    pthread_mutex_lock(&s->mu);
    if (swap) {
        track_free(s->cur);
        track_free(s->queued);
        s->cur = t;
        s->queued = NULL;
        s->total_ms = 0;
        s->turned = false;
    }
    if (!swap) s->gain = 0;
    turn_to(s, ms);
    s->failed = !s->cur;
    pthread_mutex_unlock(&s->mu);
    if (s->out) {
        s->out->run(s->out, false);
        s->out->flush(s->out);
    }
    pthread_mutex_unlock(&s->out_mu);
}

// --- The worker

// Opens the output at that rate, unless it is there.
static bool output(speaker *s, int rate) {
    pthread_mutex_lock(&s->out_mu);
    pthread_mutex_lock(&s->mu);
    bool there = s->out && !s->lost && s->rate == rate;
    out *old = there ? NULL : s->out;
    if (!there) {
        s->out = NULL;
        s->rate = rate;
        s->lost = false;
        s->held = 0;
        s->held_at = 0;
    }
    pthread_mutex_unlock(&s->mu);
    pthread_mutex_unlock(&s->out_mu);
    if (there) return true;
    if (old) old->close(old);
    out_calls calls = { on_fill, on_gone, s };
    out *new = s->nowhere ? NULL : s->silent ? out_null(rate, calls) : out_system(rate, calls);
    pthread_mutex_lock(&s->out_mu);
    s->out = new;
    pthread_mutex_unlock(&s->out_mu);
    return new != NULL;
}

// The output is wanted, and is not there.
static bool missed(const speaker *s) { return s->lost && !s->paused && s->written > s->taken; }

// Gets the output back, which may take a while: a sound server that starts again, say.
static void revive(speaker *s) {
    for (int i = 0; i < OUTPUT_TRIES; i++) {
        pthread_mutex_lock(&s->mu);
        uint64_t turn = s->turn;
        int rate = s->rate;
        if (i) {
            struct timespec until;
            clock_gettime(CLOCK_REALTIME, &until);
            until.tv_nsec += 500000000;
            if (until.tv_nsec >= 1000000000) { until.tv_sec++; until.tv_nsec -= 1000000000; }
            while (!s->quit && turn == s->turn && pthread_cond_timedwait(&s->cv, &s->mu, &until) == 0) {}
        }
        bool stop = s->quit || turn != s->turn;
        pthread_mutex_unlock(&s->mu);
        if (stop) return;
        if (output(s, rate)) { settle(s); return; }
    }
    pthread_mutex_lock(&s->mu);
    s->failed = true;
    pthread_mutex_unlock(&s->mu);
}

// Whether what is decoded of the track `gen` in that turn is still wanted.
static bool wanted(const speaker *s, uint64_t turn, uint64_t gen) {
    return !s->quit && turn == s->turn && !s->failed && ((s->cur && s->cur->gen == gen) || (s->joined && s->queued && s->queued->gen == gen));
}

static bool put(speaker *s, uint64_t turn, uint64_t gen, const float *pcm, size_t n) {
    pthread_mutex_lock(&s->mu);
    while (n) {
        while (wanted(s, turn, gen) && !missed(s) && s->written - s->taken == RING) pthread_cond_wait(&s->cv, &s->mu);
        if (!wanted(s, turn, gen)) break;
        if (missed(s)) {
            pthread_mutex_unlock(&s->mu);
            revive(s);
            pthread_mutex_lock(&s->mu);
            continue;
        }
        size_t at = (size_t)(s->written % RING), k = (size_t)least(least(RING - (s->written - s->taken), RING - at), n);
        memcpy(s->ring + at * 2, pcm, k * 2 * sizeof *pcm);
        s->written += k;
        pcm += k * 2;
        n -= k;
        if (s->resting && !s->paused && enough(s)) {
            pthread_mutex_unlock(&s->mu);
            settle(s);
            pthread_mutex_lock(&s->mu);
        }
    }
    pthread_mutex_unlock(&s->mu);
    return !n;
}

// What the worker does next: a new turn, the track that is queued, or nothing for now.
static track *take_work(speaker *s, uint64_t *turn, bool idle, bool *fresh, uint64_t *ms) {
    track *t = NULL;
    pthread_mutex_lock(&s->mu);
    for (;;) {
        *fresh = *turn != s->turn;
        if (s->quit) break;
        if (missed(s)) {
            pthread_mutex_unlock(&s->mu);
            revive(s);
            pthread_mutex_lock(&s->mu);
            if (!s->failed) continue;
            s->lost = false;
        }
        if (*fresh) {
            *turn = s->turn;
            *ms = s->from;
            t = s->cur;
            if (t) { track_set(t, &t->stir, false); break; }
            idle = true;
        }
        if (!idle) break;
        if (s->queued && s->over && !s->joined && !s->crossing && !s->failed) { t = s->queued; *ms = 0; break; }
        pthread_cond_wait(&s->cv, &s->mu);
    }
    if (t) track_hold(t);
    pthread_mutex_unlock(&s->mu);
    return t;
}

// Takes note of a track that is open, or that cannot be. False if there is nothing to decode.
static bool opened(speaker *s, uint64_t turn, bool fresh, const track *t, const decoder *d) {
    pthread_mutex_lock(&s->mu);
    bool ours = turn == s->turn && !s->quit && t == (fresh ? s->cur : s->queued);
    if (ours && fresh && d) s->total_ms = dec_total_ms(d);
    if (ours && fresh && !d) s->failed = true;
    if (ours && !fresh && d && dec_rate(d) == s->rate) {
        s->next_total_ms = dec_total_ms(d);
        s->mark = s->written;
        s->joined = true;
        s->over = false;
    }
    if (ours && !fresh && !d) {
        track_free(s->queued);
        s->queued = NULL;
    }
    pthread_mutex_unlock(&s->mu);
    return ours && d;
}

// A queued track with a rate of its own cannot share the ring: once the old one has sounded it begins a turn, for
// which the output is opened again. True if it did not have to, or has begun.
static bool parted(speaker *s, uint64_t *turn, track *t, const decoder *d) {
    pthread_mutex_lock(&s->mu);
    if (*turn == s->turn && s->joined) { pthread_mutex_unlock(&s->mu); return true; }
    while (!s->quit && !s->failed && *turn == s->turn && s->queued == t && s->heard < s->written) {
        if (!missed(s)) { pthread_cond_wait(&s->cv, &s->mu); continue; }
        pthread_mutex_unlock(&s->mu);
        revive(s);
        pthread_mutex_lock(&s->mu);
    }
    bool ours = !s->quit && !s->failed && *turn == s->turn && s->queued == t;
    if (ours) {
        track_free(s->cur);
        s->cur = t;
        s->queued = NULL;
        turn_to(s, 0);
        track_set(t, &t->stir, false); // the decoder is there already
        *turn = s->turn;
        s->total_ms = dec_total_ms(d);
        s->turned = true;
    }
    pthread_mutex_unlock(&s->mu);
    return ours;
}

// The track is all in the ring, or cannot go on.
static void finished(speaker *s, uint64_t turn, uint64_t gen, bool well) {
    pthread_mutex_lock(&s->mu);
    if (wanted(s, turn, gen)) {
        s->over = true;
        s->failed = !well;
        // A place beyond the end is the end.
        if (!s->written && s->total_ms && s->base_ms > s->total_ms) s->base_ms = s->total_ms;
    }
    pthread_mutex_unlock(&s->mu);
    settle(s);
}

static void *work(void *user) {
    speaker *s = user;
    decoder *d = NULL;
    uint64_t turn = 0, gen = 0;
    bool idle = true, heard_of = false; // heard_of: the output is known to be there in this turn
    for (;;) {
        bool fresh;
        uint64_t ms;
        track *t = take_work(s, &turn, idle, &fresh, &ms);
        pthread_mutex_lock(&s->mu);
        bool quit = s->quit;
        pthread_mutex_unlock(&s->mu);
        if (quit) { if (t) track_drop(t); break; }
        if (t) {
            gen = t->gen;
            if (fresh) heard_of = false;
            dec_place(&d, t, ms);
            idle = !opened(s, turn, fresh, t, d);
            if (!idle && !fresh) {
                uint64_t was = turn;
                idle = !parted(s, &turn, t, d);
                if (turn != was) heard_of = false;
            }
            track_drop(t);
            if (idle) continue;
        }
        int rate = 0, more = dec_next(d, &rate);
        if (more > 0 && !heard_of) {
            heard_of = output(s, rate);
            if (!heard_of) { finished(s, turn, gen, false); idle = true; continue; }
        }
        const float *pcm = NULL;
        int n = more >= 0 && heard_of ? dec_pcm(d, s->rate, &pcm) : 0;
        if (n > 0 && !put(s, turn, gen, pcm, (size_t)n)) { idle = true; continue; }
        if (more <= 0) { finished(s, turn, gen, more == 0); idle = true; }
    }
    dec_close(d);
    return NULL;
}

// --- What Blood calls

// name is "" for the system's output, or "null". Returns 0 on failure.
uint64_t bs_new(const char *name, size_t n) {
    speaker *s = calloc(1, sizeof *s);
    if (!s) return 0;
    av_log_set_level(AV_LOG_QUIET);
    s->silent = n == 4 && !memcmp(name, "null", 4);
    s->nowhere = n && !s->silent;
    s->resting = true;
    s->volume = s->gain = 1;
    pthread_mutex_init(&s->out_mu, NULL);
    pthread_mutex_init(&s->mu, NULL);
    pthread_cond_init(&s->cv, NULL);
    if (pthread_create(&s->worker, NULL, work, s)) {
        pthread_cond_destroy(&s->cv);
        pthread_mutex_destroy(&s->mu);
        pthread_mutex_destroy(&s->out_mu);
        free(s);
        return 0;
    }
    pthread_mutex_lock(&all_mu);
    uint64_t id = s->id = ++ids;
    s->next = all;
    all = s;
    pthread_mutex_unlock(&all_mu);
    return id;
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

static track *numbered(speaker *s, track *t) {
    pthread_mutex_lock(&s->mu);
    s->made++;
    if (t) t->gen = s->made;
    pthread_mutex_unlock(&s->mu);
    return t;
}

void bs_begin(uint64_t h, uint64_t size) {
    speaker *s = of(h);
    begin(s, numbered(s, track_new(size)), true, 0);
}

// Too late once the output has begun with it.
void bs_unappend(uint64_t h) {
    speaker *s = of(h);
    pthread_mutex_lock(&s->mu);
    track_free(s->queued);
    s->queued = NULL;
    if (s->joined) {
        s->written = s->mark;
        s->joined = false;
        s->over = true;
    }
    pthread_cond_broadcast(&s->cv);
    pthread_mutex_unlock(&s->mu);
}

// A whole track, to sound right after the current one. It takes the place of another that waits.
void bs_append(uint64_t h, const uint8_t *bytes, size_t n) {
    speaker *s = of(h);
    bs_unappend(h);
    track *t = n ? track_new(n) : NULL;
    if (!t) return;
    if (!track_push(t, bytes, n)) { track_free(t); return; }
    t->done = true;
    numbered(s, t);
    pthread_mutex_lock(&s->mu);
    s->queued = t;
    pthread_cond_broadcast(&s->cv);
    pthread_mutex_unlock(&s->mu);
}

// Goes to the next track now, unless it is there already.
void bs_turn(uint64_t h) {
    speaker *s = of(h);
    pthread_mutex_lock(&s->mu);
    track *t = s->queued;
    s->queued = NULL;
    if (!t && s->crossing) {
        s->heard = s->mark;
        listen(s, av_gettime_relative());
    }
    s->turned = false;
    pthread_mutex_unlock(&s->mu);
    if (t) begin(s, t, true, 0);
}

// The number of the current track, for a feed.
uint64_t bs_track(uint64_t h) {
    speaker *s = of(h);
    pthread_mutex_lock(&s->mu);
    uint64_t gen = s->cur ? s->cur->gen : 0;
    pthread_mutex_unlock(&s->mu);
    return gen;
}

// push and finish may come from any thread. The track is held only if it is still the current one.
static track *hold(uint64_t h, uint64_t gen) {
    track *t = NULL;
    pthread_mutex_lock(&all_mu);
    speaker *s = *find(h);
    if (s) {
        pthread_mutex_lock(&s->mu);
        if (s->cur && s->cur->gen == gen) t = track_hold(s->cur);
        pthread_mutex_unlock(&s->mu);
    }
    pthread_mutex_unlock(&all_mu);
    return t;
}

// False once the track has been dropped, or takes no more.
bool bs_push(uint64_t h, uint64_t gen, const uint8_t *bytes, size_t n) {
    track *t = hold(h, gen);
    if (!t) return false;
    bool ok = track_push(t, bytes, n);
    track_drop(t);
    return ok;
}

void bs_finish(uint64_t h, uint64_t gen) {
    track *t = hold(h, gen);
    if (!t) return;
    track_set(t, &t->done, true);
    track_drop(t);
}

void bs_pause(uint64_t h, int32_t on) {
    speaker *s = of(h);
    pthread_mutex_lock(&s->mu);
    s->paused = on != 0;
    pthread_cond_broadcast(&s->cv);
    pthread_mutex_unlock(&s->mu);
    settle(s);
}

void bs_seek(uint64_t h, uint64_t ms) {
    speaker *s = of(h);
    pthread_mutex_lock(&s->mu);
    // The new one has begun: the place is in that.
    if (s->crossing) {
        s->heard = s->mark;
        listen(s, av_gettime_relative());
    }
    bool can = s->cur && !s->failed;
    pthread_mutex_unlock(&s->mu);
    if (can) begin(s, NULL, false, least(ms, INT32_MAX));
}

void bs_volume(uint64_t h, float v) {
    speaker *s = of(h);
    pthread_mutex_lock(&s->mu);
    s->volume = v > 0 ? (v < 1 ? v : 1) : 0;
    if (s->resting && !s->taken) s->gain = s->volume;
    pthread_mutex_unlock(&s->mu);
}

// flags: 1 ended, 2 failed, 4 went on to the appended track, told once.
void bs_state(uint64_t h, uint64_t *at_ms, uint64_t *total_ms, uint32_t *flags) {
    speaker *s = of(h);
    pthread_mutex_lock(&s->mu);
    listen(s, av_gettime_relative());
    *at_ms = s->base_ms + (s->rate ? (s->heard - s->zero) * 1000 / (uint64_t)s->rate : 0);
    *total_ms = s->total_ms;
    // With another behind it, the end is not one.
    bool ended = s->over && !s->failed && !s->queued && !s->crossing && s->heard == s->written;
    *flags = (ended ? 1u : 0u) | (s->failed ? 2u : 0u) | (s->turned ? 4u : 0u);
    s->turned = false;
    pthread_mutex_unlock(&s->mu);
}

void bs_close(uint64_t h) {
    pthread_mutex_lock(&all_mu);
    speaker **p = find(h);
    speaker *s = *p;
    if (s) *p = s->next;
    pthread_mutex_unlock(&all_mu);
    if (!s) return;
    pthread_mutex_lock(&s->mu);
    s->quit = true;
    if (s->cur) track_set(s->cur, &s->cur->dead, true);
    pthread_cond_broadcast(&s->cv);
    pthread_mutex_unlock(&s->mu);
    pthread_join(s->worker, NULL);
    if (s->out) s->out->close(s->out);
    track_free(s->cur);
    track_free(s->queued);
    pthread_cond_destroy(&s->cv);
    pthread_mutex_destroy(&s->mu);
    pthread_mutex_destroy(&s->out_mu);
    free(s);
}
