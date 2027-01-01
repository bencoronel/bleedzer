// An output that nobody hears. It takes as long as a real one, and holds a tenth of a second as they do.
#include "engine.h"
#include <libavutil/time.h>
#include <stdlib.h>

typedef struct {
    out o;
    out_calls calls;
    pthread_t thread;
    pthread_mutex_t mu;
    int rate;
    bool on, quit;
    size_t held;
    int64_t last, rest; // when it last played, and what was left over of a frame, in millionths
    float *pcm;
} nobody;

static void *play(void *user) {
    nobody *o = user;
    size_t full = (size_t)o->rate / 10;
    for (;;) {
        av_usleep(10000);
        pthread_mutex_lock(&o->mu);
        if (o->quit) break;
        int64_t now = av_gettime_relative(), played = (now - o->last) * o->rate + o->rest;
        o->last = now;
        if (o->on) {
            o->rest = played % 1000000;
            size_t n = (size_t)(played / 1000000);
            o->held = n < o->held ? o->held - n : 0;
            if (o->held < full) {
                size_t got = o->calls.fill(o->calls.user, o->pcm, full - o->held, o->held);
                o->on = got > 0;
                o->held += got;
            }
        }
        pthread_mutex_unlock(&o->mu);
    }
    pthread_mutex_unlock(&o->mu);
    return NULL;
}

static void run(out *out, bool on) {
    nobody *o = (nobody *)out;
    pthread_mutex_lock(&o->mu);
    if (on && !o->on) o->last = av_gettime_relative();
    o->on = on;
    pthread_mutex_unlock(&o->mu);
}

static void flush(out *out) {
    nobody *o = (nobody *)out;
    pthread_mutex_lock(&o->mu);
    o->held = 0;
    pthread_mutex_unlock(&o->mu);
}

static void shut(out *out) {
    nobody *o = (nobody *)out;
    pthread_mutex_lock(&o->mu);
    o->quit = true;
    pthread_mutex_unlock(&o->mu);
    pthread_join(o->thread, NULL);
    pthread_mutex_destroy(&o->mu);
    free(o->pcm);
    free(o);
}

out *out_null(int rate, out_calls calls) {
    nobody *o = calloc(1, sizeof *o);
    if (!o) return NULL;
    *o = (nobody){ .o = { run, flush, shut }, .calls = calls, .rate = rate, .pcm = malloc((size_t)rate / 10 * 2 * sizeof(float)) };
    pthread_mutex_init(&o->mu, NULL);
    if (o->pcm && !pthread_create(&o->thread, NULL, play, o)) return &o->o;
    pthread_mutex_destroy(&o->mu);
    free(o->pcm);
    free(o);
    return NULL;
}
