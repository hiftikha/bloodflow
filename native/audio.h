// AAC is packet-copied when all edges align. Otherwise decode continuously
// (including priming) and feed exactly the selected PCM samples into one
// encoder per track. This avoids inserting encoder delay at every splice.
#pragma once
static int init_audio(Smart *m, unsigned t, const int64_t *frames) {
    Audio *a = &m->audio[t];
    AVStream *src = m->s->in->streams[t], *dst = m->s->out->streams[t];
    AVCodecParameters *p = src->codecpar;
    int rate = p->sample_rate;
    CHECK(rate > 0 && rate == src->time_base.den && src->start_time == 0);
    a->edges = av_calloc(m->edges, sizeof(int64_t));
    CHECK(a->edges);
    a->copy = 1;
    for (size_t i = 0; i < m->edges; i++) {
        int64_t tick = frames[i] * m->grid.ticks;
        int64_t sample = av_rescale_rnd(tick, rate, m->grid.scale, AV_ROUND_NEAR_INF);
        CHECK(sample >= 0 && sample <= src->duration);
        a->edges[i] = sample;
        if (sample % 1024) a->copy = 0;
        if (i % 2) a->total += sample - a->edges[i-1];
    }
    a->next = a->edges[0];
    if (a->copy) return 0;
    const AVCodec *dec = avcodec_find_decoder(AV_CODEC_ID_AAC);
    const AVCodec *enc = avcodec_find_encoder(AV_CODEC_ID_AAC);
    CHECK(dec && enc && p->ch_layout.nb_channels >= 1 && p->ch_layout.nb_channels <= 8);
    AVCodecContext *d = a->dec = avcodec_alloc_context3(dec);
    AVCodecContext *e = a->enc = avcodec_alloc_context3(enc);
    CHECK(d && e && avcodec_parameters_to_context(d, p) == 0);
    d->pkt_timebase = src->time_base;
    d->err_recognition = AV_EF_EXPLODE;
    CHECK(avcodec_open2(d, dec, NULL) == 0);
    e->log_level_offset = AV_LOG_VERBOSE - AV_LOG_INFO;
    e->sample_rate = rate;
    e->time_base = src->time_base;
    e->sample_fmt = AV_SAMPLE_FMT_FLTP;
    e->bit_rate = 128000 * FFMIN(p->ch_layout.nb_channels, 2);
    e->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    CHECK(av_channel_layout_copy(&e->ch_layout, &p->ch_layout) == 0);
    CHECK(avcodec_open2(e, enc, NULL) == 0 && e->frame_size > 0);
    CHECK(avcodec_parameters_from_context(dst->codecpar, e) == 0);
    a->fifo = av_audio_fifo_alloc(e->sample_fmt, e->ch_layout.nb_channels, e->frame_size);
    CHECK(a->fifo);
    return 0;
}

static int audio_send(Smart *m, unsigned t, AVFrame *frame) {
    Audio *a = &m->audio[t];
    CHECK(avcodec_send_frame(a->enc, frame) == 0);
    AVPacket *p = av_packet_alloc();
    CHECK(p);
    int rc;
    while ((rc = avcodec_receive_packet(a->enc, p)) == 0) {
        p->stream_index = t;
        if (p->pts + p->duration > a->total) p->duration = a->total - p->pts;
        if (p->duration <= 0 || write_packet(m, p) < 0) break;
    }
    av_packet_free(&p);
    CHECK(rc == (frame ? AVERROR(EAGAIN) : AVERROR_EOF));
    return 0;
}

static int drain_pcm(Smart *m, unsigned t, int finish) {
    Audio *a = &m->audio[t];
    int available = av_audio_fifo_size(a->fifo);
    while (available >= a->enc->frame_size || (finish && available)) {
        AVFrame *f = av_frame_alloc();
        CHECK(f);
        f->pts = a->submitted;
        f->format = a->enc->sample_fmt;
        f->sample_rate = a->enc->sample_rate;
        int n = f->nb_samples = FFMIN(available, a->enc->frame_size);
        int ok = av_channel_layout_copy(&f->ch_layout, &a->enc->ch_layout) == 0 &&
                 av_frame_get_buffer(f, 0) == 0 &&
                 av_audio_fifo_read(a->fifo, (void **)f->extended_data, n) == n &&
                 audio_send(m, t, f) == 0;
        av_frame_free(&f);
        CHECK(ok);
        a->submitted += n;
        available -= n;
    }
    return 0;
}

static int retain_audio(Smart *m, unsigned t, AVPacket *p, AVFrame *f) {
    Audio *a = &m->audio[t];
    int64_t pts = p ? p->pts : f->pts;
    int64_t length = p ? p->duration : f->nb_samples;
    CHECK(pts != AV_NOPTS_VALUE && length > 0 && pts <= INT64_MAX - length);
    int64_t end = pts + length;
    while (a->index < m->edges && end > a->next) {
        int64_t stop = FFMIN(end, a->edges[a->index+1]);
        CHECK(pts <= a->next && stop > a->next);
        if (p) {
            CHECK(pts == a->next && stop == end);
            p->pts = p->dts = a->submitted;
            p->pos = -1;
            CHECK(write_packet(m, p) >= 0);
            a->submitted += length;
        } else {
            CHECK(f->format == AV_SAMPLE_FMT_FLTP && f->sample_rate == a->enc->sample_rate &&
                  f->ch_layout.nb_channels == a->enc->ch_layout.nb_channels);
            void *planes[8];
            for (int c = 0; c < f->ch_layout.nb_channels; c++)
                planes[c] = (float *)f->extended_data[c] + (a->next - pts);
            int n = stop - a->next;
            CHECK(av_audio_fifo_write(a->fifo, planes, n) == n);
            CHECK(drain_pcm(m, t, 0) == 0);
        }
        a->next = stop;
        if (stop == a->edges[a->index+1]) {
            a->index += 2;
            if (a->index < m->edges) a->next = a->edges[a->index];
        }
    }
    return 0;
}

static int audio_decode(Smart *m, unsigned t, AVPacket *p) {
    Audio *a = &m->audio[t];
    CHECK(avcodec_send_packet(a->dec, p) == 0);
    AVFrame *f = av_frame_alloc();
    CHECK(f);
    int rc;
    while ((rc = avcodec_receive_frame(a->dec, f)) == 0) {
        if (retain_audio(m, t, NULL, f)) break;
        av_frame_unref(f);
    }
    av_frame_free(&f);
    CHECK(rc == (p ? AVERROR(EAGAIN) : AVERROR_EOF));
    return 0;
}

static int audio_packet(Smart *m, AVPacket *p) {
    unsigned t = p->stream_index;
    Audio *a = &m->audio[t];
    if (a->index == m->edges) return 0;
    return a->copy ? retain_audio(m, t, p, NULL) : audio_decode(m, t, p);
}

static int finish_audio(Smart *m, unsigned t) {
    Audio *a = &m->audio[t];
    if (!a->copy) {
        CHECK(audio_decode(m, t, NULL) == 0 && drain_pcm(m, t, 1) == 0);
        CHECK(audio_send(m, t, NULL) == 0);
    }
    CHECK(a->index == m->edges && a->submitted == a->total);
    return 0;
}
