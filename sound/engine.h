// What the parts of the sound engine share: the bytes of a track, its decoder and the output.
#pragma once
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The bytes of one track. Held by the speaker, by whoever brings them and by its decoder.
typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    uint8_t *buf;
    size_t len, cap;
    uint64_t size; // 0: unknown
    uint64_t base, read; // where buf begins, and the furthest byte read
    bool done, dead;
    bool stir; // whoever waits for bytes is wanted elsewhere
    int refs;
    uint64_t gen;
} track;

track *track_new(uint64_t size);
track *track_hold(track *t);
void track_drop(track *t);
void track_set(track *t, bool *flag, bool to);
bool track_push(track *t, const uint8_t *bytes, size_t n);

// Turns the bytes of a track into stereo floats.
typedef struct decoder decoder;

// Makes *d stand at ms of t, keeping it if it can. False if t is not sound, or was told to stir.
bool dec_place(decoder **d, track *t, uint64_t ms);
void dec_close(decoder *d);
uint64_t dec_total_ms(const decoder *d); // 0: unknown
int dec_rate(const decoder *d); // as the file says
// The next piece: 1 and its rate, 0 at the end, -1 if it cannot go on.
int dec_next(decoder *d, int *rate);
// That piece at `rate`, or after the end what the resampler still held. Returns the frames.
int dec_pcm(decoder *d, int rate, const float **pcm);

// An output asks for sound from a thread of its own, with `held` frames given to it and not heard yet. fill gives all
// the frames, or 0 to be left alone until the next run. `gone` tells that the output is lost.
typedef struct {
    size_t (*fill)(void *user, float *to, size_t frames, size_t held);
    void (*gone)(void *user);
    void *user;
} out_calls;

typedef struct out {
    void (*run)(struct out *o, bool on); // off keeps what is held, for later
    void (*flush)(struct out *o);
    void (*close)(struct out *o);
} out;

// They begin stopped. NULL if there is no such output.
out *out_system(int rate, out_calls calls);
out *out_null(int rate, out_calls calls); // silent, but takes its time, for tests
