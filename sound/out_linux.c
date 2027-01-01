// The system's output on Linux: PulseAudio, or PipeWire, which speaks the same.
#include "engine.h"
#include <pulse/pulseaudio.h>
#include <stdlib.h>

#define HELD_MS 100 // what the server holds of ours: less wakes up more often, more is slower to change the volume
#define FRAME (2 * sizeof(float))

typedef struct {
    out o;
    out_calls calls;
    pa_threaded_mainloop *loop;
    pa_context *context;
    pa_stream *stream;
    int rate;
    bool on, up;
} pulse;

static void rest(pulse *o, bool rest) {
    pa_operation *op = pa_stream_cork(o->stream, rest, NULL, NULL);
    if (op) pa_operation_unref(op);
}

// All of these run with the loop's lock.
static void feed(pulse *o) {
    while (o->on) {
        size_t room = pa_stream_writable_size(o->stream);
        if (room == (size_t)-1 || room < FRAME) return;
        void *to = NULL;
        if (pa_stream_begin_write(o->stream, &to, &room) < 0 || !to) return;
        size_t frames = room / FRAME;
        pa_usec_t late = 0;
        int before = 0;
        if (pa_stream_get_latency(o->stream, &late, &before) < 0 || before) late = 0;
        if (!frames || !o->calls.fill(o->calls.user, to, frames, (size_t)(late * (pa_usec_t)o->rate / PA_USEC_PER_SEC))) {
            pa_stream_cancel_write(o->stream);
            if (!frames) return;
            o->on = false;
            rest(o, true);
            return;
        }
        if (pa_stream_write(o->stream, to, frames * FRAME, NULL, 0, PA_SEEK_RELATIVE) < 0) return;
    }
}

static void on_room(pa_stream *stream, size_t n, void *user) { (void)stream; (void)n; feed(user); }

static void changed(pulse *o, bool good) {
    if (!good && o->up) { o->up = false; o->calls.gone(o->calls.user); }
    pa_threaded_mainloop_signal(o->loop, 0);
}
static void on_context(pa_context *c, void *user) { changed(user, PA_CONTEXT_IS_GOOD(pa_context_get_state(c))); }
static void on_stream(pa_stream *s, void *user) { changed(user, PA_STREAM_IS_GOOD(pa_stream_get_state(s))); }

static void run(out *out, bool on) {
    pulse *o = (pulse *)out;
    pa_threaded_mainloop_lock(o->loop);
    if (on != o->on) {
        o->on = on;
        rest(o, !on);
        // The server may have asked while nobody listened, and does not ask twice.
        feed(o);
    }
    pa_threaded_mainloop_unlock(o->loop);
}

static void flush(out *out) {
    pulse *o = (pulse *)out;
    pa_threaded_mainloop_lock(o->loop);
    pa_operation *op = pa_stream_flush(o->stream, NULL, NULL);
    if (op) pa_operation_unref(op);
    pa_threaded_mainloop_unlock(o->loop);
}

static void shut(out *out) {
    pulse *o = (pulse *)out;
    if (o->loop) pa_threaded_mainloop_stop(o->loop);
    if (o->stream) {
        pa_stream_set_state_callback(o->stream, NULL, NULL);
        pa_stream_set_write_callback(o->stream, NULL, NULL);
        pa_stream_disconnect(o->stream);
        pa_stream_unref(o->stream);
    }
    if (o->context) {
        pa_context_set_state_callback(o->context, NULL, NULL);
        pa_context_disconnect(o->context);
        pa_context_unref(o->context);
    }
    if (o->loop) pa_threaded_mainloop_free(o->loop);
    free(o);
}

static bool connect(pulse *o) {
    if (pa_context_connect(o->context, NULL, PA_CONTEXT_NOFLAGS, NULL) < 0) return false;
    for (pa_context_state_t now; (now = pa_context_get_state(o->context)) != PA_CONTEXT_READY; pa_threaded_mainloop_wait(o->loop))
        if (!PA_CONTEXT_IS_GOOD(now)) return false;
    pa_sample_spec spec = { .format = PA_SAMPLE_FLOAT32NE, .rate = (uint32_t)o->rate, .channels = 2 };
    pa_proplist *about = pa_proplist_new();
    pa_proplist_sets(about, PA_PROP_MEDIA_ROLE, "music");
    o->stream = pa_stream_new_with_proplist(o->context, "Bleedzer", &spec, NULL, about);
    pa_proplist_free(about);
    if (!o->stream) return false;
    pa_stream_set_state_callback(o->stream, on_stream, o);
    pa_stream_set_write_callback(o->stream, on_room, o);
    uint32_t held = (uint32_t)(o->rate * HELD_MS / 1000) * FRAME;
    pa_buffer_attr sizes = { .maxlength = UINT32_MAX, .tlength = held, .prebuf = 0, .minreq = held / 4 / FRAME * FRAME, .fragsize = UINT32_MAX };
    pa_stream_flags_t flags = PA_STREAM_START_CORKED | PA_STREAM_INTERPOLATE_TIMING | PA_STREAM_AUTO_TIMING_UPDATE | PA_STREAM_ADJUST_LATENCY;
    if (pa_stream_connect_playback(o->stream, NULL, &sizes, flags, NULL, NULL) < 0) return false;
    for (pa_stream_state_t now; (now = pa_stream_get_state(o->stream)) != PA_STREAM_READY; pa_threaded_mainloop_wait(o->loop))
        if (!PA_STREAM_IS_GOOD(now)) return false;
    return true;
}

out *out_system(int rate, out_calls calls) {
    pulse *o = calloc(1, sizeof *o);
    if (!o) return NULL;
    *o = (pulse){ .o = { run, flush, shut }, .calls = calls, .rate = rate, .loop = pa_threaded_mainloop_new() };
    if (o->loop) o->context = pa_context_new(pa_threaded_mainloop_get_api(o->loop), "Bleedzer");
    if (!o->context) { shut(&o->o); return NULL; }
    pa_context_set_state_callback(o->context, on_context, o);
    if (pa_threaded_mainloop_start(o->loop) < 0) { shut(&o->o); return NULL; }
    pa_threaded_mainloop_lock(o->loop);
    bool ok = o->up = connect(o);
    pa_threaded_mainloop_unlock(o->loop);
    if (ok) return &o->o;
    shut(&o->o);
    return NULL;
}
