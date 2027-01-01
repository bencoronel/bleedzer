// The bytes of a track, and FFmpeg to turn them into sound.
#include "engine.h"
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswresample/swresample.h>
#include <stdlib.h>
#include <string.h>

#define LIMIT ((size_t)512 << 20)
#define TAIL 128
// A live station never ends: past KEEP, what has been read is let go, but for its last half.
#ifndef KEEP
#define KEEP ((size_t)64 << 20)
#endif
#define FORMATS "mp3,aac,flac,wav,ogg,mov"
// An mp3 needs some of what comes before a place to sound right there.
#define RUN_UP_US 200000
#define MOST_BAD 100 // pieces in a row that make no sound

track *track_new(uint64_t size) {
    track *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    pthread_mutex_init(&t->mu, NULL);
    pthread_cond_init(&t->cv, NULL);
    t->refs = 1;
    t->size = size <= LIMIT ? size : 0;
    return t;
}

track *track_hold(track *t) {
    pthread_mutex_lock(&t->mu);
    t->refs++;
    pthread_mutex_unlock(&t->mu);
    return t;
}

void track_drop(track *t) {
    pthread_mutex_lock(&t->mu);
    int left = --t->refs;
    pthread_mutex_unlock(&t->mu);
    if (left) return;
    pthread_mutex_destroy(&t->mu);
    pthread_cond_destroy(&t->cv);
    free(t->buf);
    free(t);
}

void track_set(track *t, bool *flag, bool to) {
    pthread_mutex_lock(&t->mu);
    *flag = to;
    pthread_cond_broadcast(&t->cv);
    pthread_mutex_unlock(&t->mu);
}

// False if the track takes no more.
bool track_push(track *t, const uint8_t *bytes, size_t n) {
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
        } else {
            t->done = true;
        }
        pthread_cond_broadcast(&t->cv);
    }
    pthread_mutex_unlock(&t->mu);
    return ok;
}

struct decoder {
    track *t;
    uint64_t pos; // in the bytes
    bool opening, peeks, hurt;
    AVFormatContext *f;
    AVCodecContext *c;
    AVPacket *p;
    AVFrame *fr;
    AVStream *st;
    int64_t start; // of the first sound, in the stream's time
    int64_t at_us; // of the last packet
    int64_t to_ms; // -1: what comes before it is dropped
    bool any, ended;
    int bad;
    SwrContext *swr;
    AVChannelLayout layout;
    int format, in_rate, out_rate;
    int lead; // frames of the piece to drop
    float *pcm;
    int cap;
};

static int on_read(void *user, uint8_t *out, int want) {
    decoder *d = user;
    track *t = d->t;
    int n = AVERROR_EXIT;
    pthread_mutex_lock(&t->mu);
    for (;;) {
        if (t->dead || t->stir) { d->hurt = true; break; }
        if (d->pos < t->base) d->pos = t->base;
        if (d->pos < t->base + t->len) {
            size_t at = (size_t)(d->pos - t->base);
            n = t->len - at < (size_t)want ? (int)(t->len - at) : want;
            memcpy(out, t->buf + at, (size_t)n);
            break;
        }
        if (t->done || (t->size && d->pos >= t->size)) { n = AVERROR_EOF; break; }
        // While opening, lavf jumps to the last bytes (ID3v1); waiting would delay the start to the end of the download.
        if (d->peeks) {
            n = t->size - d->pos < (uint64_t)want ? (int)(t->size - d->pos) : want;
            memset(out, 0, (size_t)n);
            break;
        }
        pthread_cond_wait(&t->cv, &t->mu);
    }
    if (n > 0) d->pos += (uint64_t)n;
    if (!d->peeks && d->pos > t->read) t->read = d->pos;
    pthread_mutex_unlock(&t->mu);
    return n;
}

static int64_t on_seek(void *user, int64_t to, int whence) {
    decoder *d = user;
    track *t = d->t;
    pthread_mutex_lock(&t->mu);
    int64_t size = t->size ? (int64_t)t->size : t->done ? (int64_t)(t->base + t->len) : AVERROR(ENOSYS);
    if (whence == SEEK_CUR) to += (int64_t)d->pos;
    if (whence == SEEK_END) to = size < 0 ? -1 : to + size;
    if (whence == AVSEEK_SIZE) {
        to = size;
    } else if (to < 0) {
        to = AVERROR(EINVAL);
    } else {
        d->pos = (uint64_t)to;
        d->peeks = d->opening && t->size > TAIL && d->pos >= t->size - TAIL;
    }
    pthread_mutex_unlock(&t->mu);
    return to;
}

void dec_close(decoder *d) {
    if (!d) return;
    if (d->f) {
        AVIOContext *io = d->f->pb;
        avformat_close_input(&d->f);
        if (io) av_freep(&io->buffer);
        avio_context_free(&io);
    }
    avcodec_free_context(&d->c);
    av_packet_free(&d->p);
    av_frame_free(&d->fr);
    swr_free(&d->swr);
    av_channel_layout_uninit(&d->layout);
    track_drop(d->t);
    free(d->pcm);
    free(d);
}

static decoder *dec_open(track *t) {
    enum { BUFFER = 1 << 15 };
    decoder *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->t = track_hold(t);
    d->opening = true;
    d->to_ms = -1;
    d->p = av_packet_alloc();
    d->fr = av_frame_alloc();
    d->f = avformat_alloc_context();
    uint8_t *buffer = av_malloc(BUFFER);
    AVIOContext *io = buffer ? avio_alloc_context(buffer, BUFFER, 0, d, on_read, NULL, on_seek) : NULL;
    if (!io) av_free(buffer);
    if (!d->p || !d->fr || !d->f || !io) goto no;
    d->f->pb = io;
    d->f->flags |= AVFMT_FLAG_CUSTOM_IO;
    d->f->format_whitelist = av_strdup(FORMATS);
    if (avformat_open_input(&d->f, NULL, NULL, NULL) < 0) goto no; // it has freed f
    if (avformat_find_stream_info(d->f, NULL) < 0) goto no;
    const AVCodec *codec = NULL;
    int n = av_find_best_stream(d->f, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
    if (n < 0 || !codec) goto no;
    for (unsigned i = 0; i < d->f->nb_streams; i++) if ((int)i != n) d->f->streams[i]->discard = AVDISCARD_ALL;
    d->st = d->f->streams[n];
    d->start = d->st->start_time == AV_NOPTS_VALUE ? 0 : d->st->start_time;
    d->c = avcodec_alloc_context3(codec);
    if (!d->c || avcodec_parameters_to_context(d->c, d->st->codecpar) < 0) goto no;
    d->c->pkt_timebase = d->st->time_base; // without it, trimmed frames keep the time they had
    d->c->thread_count = 1;
    if (avcodec_open2(d->c, codec, NULL) < 0) goto no;
    d->opening = d->peeks = false;
    return d;
no:
    if (!d->f && io) { av_freep(&io->buffer); avio_context_free(&io); }
    else if (d->f) d->f->pb = io;
    dec_close(d);
    return NULL;
}

bool dec_place(decoder **p, track *t, uint64_t ms) {
    decoder *d = *p;
    // Forward it only reads on, which never needs bytes from beyond that place; back, it begins again.
    if (d && (d->t != t || d->hurt || d->ended || (int64_t)ms * 1000 < d->at_us + RUN_UP_US)) {
        dec_close(d);
        d = NULL;
    }
    if (!d) {
        d = dec_open(t);
    } else {
        avcodec_flush_buffers(d->c);
        swr_free(&d->swr);
    }
    if (d) d->to_ms = ms ? (int64_t)ms : -1;
    *p = d;
    return d != NULL;
}

uint64_t dec_total_ms(const decoder *d) { return d->f->duration > 0 ? (uint64_t)(d->f->duration + 500) / 1000 : 0; }

int dec_rate(const decoder *d) { return d->st->codecpar->sample_rate; }

static int64_t since_start(const decoder *d, int64_t ts, AVRational to) { return av_rescale_q(ts - d->start, d->st->time_base, to); }

// Whether the packet ends too early to matter for the place wanted.
static bool too_early(decoder *d) {
    if (d->p->pts == AV_NOPTS_VALUE) return false;
    d->at_us = since_start(d, d->p->pts, AV_TIME_BASE_Q);
    return d->to_ms >= 0 && since_start(d, d->p->pts + d->p->duration, AV_TIME_BASE_Q) < d->to_ms * 1000 - RUN_UP_US;
}

// Whether something is left of the frame once what comes before the place wanted is dropped.
static bool frame_counts(decoder *d) {
    AVFrame *f = d->fr;
    d->any = true;
    d->bad = 0;
    d->lead = 0;
    if (f->nb_samples <= 0 || f->sample_rate <= 0) return false;
    if (d->to_ms < 0 || f->best_effort_timestamp == AV_NOPTS_VALUE) return true;
    int64_t lead = av_rescale(d->to_ms, f->sample_rate, 1000) - since_start(d, f->best_effort_timestamp, (AVRational){ 1, f->sample_rate });
    if (lead >= f->nb_samples) return false;
    d->lead = lead > 0 ? (int)lead : 0;
    d->to_ms = -1;
    return true;
}

int dec_next(decoder *d, int *rate) {
    while (d->bad < MOST_BAD) {
        int r = avcodec_receive_frame(d->c, d->fr);
        if (r == 0) {
            if (!frame_counts(d)) continue;
            *rate = d->fr->sample_rate;
            return 1;
        }
        if (r == AVERROR_EOF) { d->ended = true; return d->any ? 0 : -1; }
        if (r != AVERROR(EAGAIN)) d->bad++;
        r = av_read_frame(d->f, d->p);
        if (d->hurt) { av_packet_unref(d->p); return -1; }
        if (r == AVERROR_EOF) { avcodec_send_packet(d->c, NULL); continue; }
        if (r < 0) { d->bad++; continue; }
        if (d->p->stream_index == d->st->index) {
            if (too_early(d)) d->any = true;
            else if (avcodec_send_packet(d->c, d->p) < 0) d->bad++;
        }
        av_packet_unref(d->p);
    }
    return -1;
}

static bool resampler(decoder *d, int rate) {
    AVFrame *f = d->fr;
    if (f->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) av_channel_layout_default(&f->ch_layout, f->ch_layout.nb_channels);
    // A station can change what it sends.
    if (d->swr && d->out_rate == rate && d->in_rate == f->sample_rate && d->format == f->format && !av_channel_layout_compare(&d->layout, &f->ch_layout)) return true;
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    swr_free(&d->swr);
    if (swr_alloc_set_opts2(&d->swr, &stereo, AV_SAMPLE_FMT_FLT, rate, &f->ch_layout, f->format, f->sample_rate, 0, NULL) < 0) return false;
    // One channel goes whole to both sides, not 3 dB down.
    if (f->ch_layout.nb_channels == 1 && swr_set_matrix(d->swr, (const double[]){ 1, 1 }, 1) < 0) return false;
    if (swr_init(d->swr) < 0 || av_channel_layout_copy(&d->layout, &f->ch_layout) < 0) { swr_free(&d->swr); return false; }
    d->format = f->format;
    d->in_rate = f->sample_rate;
    d->out_rate = rate;
    return true;
}

int dec_pcm(decoder *d, int rate, const float **pcm) {
    if (d->ended ? !d->swr : !resampler(d, rate)) return 0;
    int in = d->ended ? 0 : d->fr->nb_samples;
    int most = swr_get_out_samples(d->swr, in);
    if (most <= 0) return 0;
    if (most > d->cap) {
        float *more = realloc(d->pcm, (size_t)most * 2 * sizeof *more);
        if (!more) return 0;
        d->pcm = more;
        d->cap = most;
    }
    int n = swr_convert(d->swr, (uint8_t *[]){ (uint8_t *)d->pcm }, most, d->ended ? NULL : (const uint8_t **)d->fr->extended_data, in);
    int lead = d->ended ? 0 : (int)av_rescale(d->lead, rate, d->in_rate);
    if (lead > n) lead = n < 0 ? 0 : n;
    *pcm = d->pcm + 2 * lead;
    return n < 0 ? 0 : n - lead;
}
