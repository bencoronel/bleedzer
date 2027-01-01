// The system's output on a Mac: CoreAudio's default one, which follows the speakers that the person chooses.
#include "engine.h"
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/HostTime.h>
#include <dispatch/dispatch.h>
#include <stdlib.h>
#include <string.h>

#define FRAME (2 * sizeof(float))

typedef struct {
    out o;
    out_calls calls;
    AudioUnit unit;
    dispatch_queue_t line; // starts and stops one at a time: stopping waits for fill, and fill may ask for it
    pthread_mutex_t mu; // guards on and quit
    int rate;
    bool on, quit;
    bool running; // only for the queue
} core;

// Starts or stops, as was last asked.
static void turn(void *user) {
    core *o = user;
    pthread_mutex_lock(&o->mu);
    bool on = o->on, quit = o->quit;
    pthread_mutex_unlock(&o->mu);
    if (quit || on == o->running) return;
    if (!on) { AudioOutputUnitStop(o->unit); o->running = false; return; }
    o->running = AudioOutputUnitStart(o->unit) == noErr;
    if (o->running) return;
    pthread_mutex_lock(&o->mu);
    o->on = false;
    pthread_mutex_unlock(&o->mu);
    o->calls.gone(o->calls.user);
}

static OSStatus play(void *user, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *when, UInt32 bus, UInt32 frames, AudioBufferList *io) {
    (void)bus;
    core *o = user;
    float *to = io->mBuffers[0].mData;
    // This will be heard then: what is between is ahead of it.
    UInt64 now = AudioGetCurrentHostTime(), late = 0;
    if (when->mFlags & kAudioTimeStampHostTimeValid && when->mHostTime > now) late = AudioConvertHostTimeToNanos(when->mHostTime - now);
    // Held all along, so that being told to run while fill says that there is nothing is not lost.
    pthread_mutex_lock(&o->mu);
    bool was = o->on;
    if (was) o->on = o->calls.fill(o->calls.user, to, frames, (size_t)(late * (UInt64)o->rate / 1000000000)) > 0;
    bool on = o->on;
    if (was && !on) dispatch_async_f(o->line, o, turn);
    pthread_mutex_unlock(&o->mu);
    if (!on) {
        memset(to, 0, frames * FRAME);
        *flags |= kAudioUnitRenderAction_OutputIsSilence;
    }
    return noErr;
}

static void run(out *out, bool on) {
    core *o = (core *)out;
    pthread_mutex_lock(&o->mu);
    o->on = on;
    pthread_mutex_unlock(&o->mu);
    dispatch_async_f(o->line, o, turn);
}

// CoreAudio takes a hundredth of a second at a time: there is nothing worth taking back.
static void flush(out *out) { (void)out; }

static void end(void *user) {
    core *o = user;
    if (o->running) AudioOutputUnitStop(o->unit);
}
static void nothing(void *user) { (void)user; }

static void shut(out *out) {
    core *o = (core *)out;
    pthread_mutex_lock(&o->mu);
    o->quit = true;
    o->on = false;
    pthread_mutex_unlock(&o->mu);
    if (o->line) {
        dispatch_sync_f(o->line, o, end);
        // What fill asked for while it stopped.
        dispatch_sync_f(o->line, o, nothing);
        dispatch_release(o->line);
    }
    if (o->unit) {
        AudioUnitUninitialize(o->unit);
        AudioComponentInstanceDispose(o->unit);
    }
    pthread_mutex_destroy(&o->mu);
    free(o);
}

static bool open_unit(core *o) {
    AudioComponentDescription which = { .componentType = kAudioUnitType_Output, .componentSubType = kAudioUnitSubType_DefaultOutput,
                                        .componentManufacturer = kAudioUnitManufacturer_Apple };
    AudioComponent c = AudioComponentFindNext(NULL, &which);
    if (!c || AudioComponentInstanceNew(c, &o->unit) != noErr) return false;
    AudioStreamBasicDescription as = { .mSampleRate = o->rate, .mFormatID = kAudioFormatLinearPCM, .mFormatFlags = kAudioFormatFlagsNativeFloatPacked,
                                       .mBytesPerPacket = FRAME, .mFramesPerPacket = 1, .mBytesPerFrame = FRAME, .mChannelsPerFrame = 2, .mBitsPerChannel = 32 };
    AURenderCallbackStruct from = { play, o };
    return AudioUnitSetProperty(o->unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &as, sizeof as) == noErr
        && AudioUnitSetProperty(o->unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &from, sizeof from) == noErr
        && AudioUnitInitialize(o->unit) == noErr;
}

out *out_system(int rate, out_calls calls) {
    core *o = calloc(1, sizeof *o);
    if (!o) return NULL;
    *o = (core){ .o = { run, flush, shut }, .calls = calls, .rate = rate, .line = dispatch_queue_create("bleedzer.sound", NULL) };
    pthread_mutex_init(&o->mu, NULL);
    if (o->line && open_unit(o)) return &o->o;
    shut(&o->o);
    return NULL;
}
