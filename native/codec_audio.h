// For whole-file transcodes, copy AAC packets and convert other audio to AAC.
// Keep the original sample clock. The FIFO carries the partial encoder frame
// across decoder calls, including the final short block.
#pragma once
#include <libavutil/audio_fifo.h>
#include <libswresample/swresample.h>

typedef struct EncodeAudio {
    AVCodecContext *dec, *enc;
    SwrContext *convert;
    AVAudioFifo *fifo;
    AVFrame *in, *pcm, *block;
    AVPacket *out;
    int64_t start, received, sent;
} EncodeAudio;

static void release_track(EncodeAudio *a) {
    if (!a) return;
    avcodec_free_context(&a->dec);
    avcodec_free_context(&a->enc);
    swr_free(&a->convert);
    if (a->fifo) av_audio_fifo_free(a->fifo);
    av_frame_free(&a->in);
    av_frame_free(&a->pcm);
    av_frame_free(&a->block);
    av_packet_free(&a->out);
    av_free(a);
}

static int open_track(Video *v, AVStream *src, AVStream *dst) {
    AVCodecParameters *p = src->codecpar;
    const AVCodec *decoder = avcodec_find_decoder(p->codec_id);
    const AVCodec *encoder = avcodec_find_encoder(AV_CODEC_ID_AAC);
    if (!decoder || !encoder || p->sample_rate <= 0 ||
        p->ch_layout.nb_channels < 1 || p->ch_layout.nb_channels > 8)
        return fail("Cannot convert this audio track to AAC", 0);
    EncodeAudio *a = v->audio[src->index] = av_mallocz(sizeof(*a));
    if (!a) return -1;
    AVCodecContext *d = a->dec = avcodec_alloc_context3(decoder);
    AVCodecContext *e = a->enc = avcodec_alloc_context3(encoder);
    if (!d || !e) return -1;
    AV_TRY(avcodec_parameters_to_context(d, p), "Invalid audio parameters");
    d->pkt_timebase = src->time_base;
    d->err_recognition = AV_EF_EXPLODE;
    AV_TRY(avcodec_open2(d, decoder, NULL), "Could not open the audio decoder");

    e->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    e->time_base = (AVRational){1, d->sample_rate};
    e->sample_rate = d->sample_rate;
    e->sample_fmt = AV_SAMPLE_FMT_FLTP;
    e->bit_rate = 96000 * d->ch_layout.nb_channels;
    e->log_level_offset = AV_LOG_VERBOSE - AV_LOG_INFO;
    if (d->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
        av_channel_layout_default(&e->ch_layout, d->ch_layout.nb_channels);
    else AV_TRY(av_channel_layout_copy(&e->ch_layout, &d->ch_layout), "Invalid channel layout");
    AV_TRY(avcodec_open2(e, encoder, NULL), "Unsupported AAC sample rate or layout");
    if (e->frame_size <= 0) return -1;
    AV_TRY(avcodec_parameters_from_context(dst->codecpar, e), "Invalid AAC parameters");
    dst->time_base = e->time_base;
    a->in = av_frame_alloc();
    a->pcm = av_frame_alloc();
    a->block = av_frame_alloc();
    a->out = av_packet_alloc();
    a->fifo = av_audio_fifo_alloc(e->sample_fmt, e->ch_layout.nb_channels, e->frame_size);
    return a->in && a->pcm && a->block && a->out && a->fifo ? 0 : -1;
}

static int send_audio_block(Video *v, int track, AVFrame *block) {
    EncodeAudio *a = v->audio[track];
    AV_TRY(avcodec_send_frame(a->enc, block), "AAC encoder rejected samples");
    int rc;
    while ((rc = avcodec_receive_packet(a->enc, a->out)) == 0) {
        if (mux(v, a->out, track, a->enc->time_base)) return -1;
    }
    return rc == (block ? AVERROR(EAGAIN) : AVERROR_EOF) ? 0 : fail("AAC encoding failed", rc);
}

static int allocate_samples(AVFrame *f, AVCodecContext *e, int samples) {
    av_frame_unref(f);
    f->format = e->sample_fmt;
    f->sample_rate = e->sample_rate;
    f->nb_samples = samples;
    AV_TRY(av_channel_layout_copy(&f->ch_layout, &e->ch_layout), "Invalid PCM layout");
    AV_TRY(av_frame_get_buffer(f, 0), "Cannot allocate PCM samples");
    return 0;
}

static int emit_audio(Video *v, int track, int finish) {
    EncodeAudio *a = v->audio[track];
    int count;
    while ((count = av_audio_fifo_size(a->fifo)) > 0 && (finish || count >= a->enc->frame_size)) {
        int n = FFMIN(count, a->enc->frame_size);
        if (allocate_samples(a->block, a->enc, n)) return -1;
        if (av_audio_fifo_read(a->fifo, (void **)a->block->extended_data, n) != n) return -1;
        a->block->pts = a->start + a->sent;
        if (send_audio_block(v, track, a->block)) return -1;
        a->sent += n;
    }
    return 0;
}

static int queue_audio(Video *v, int track) {
    EncodeAudio *a = v->audio[track];
    AVFrame *f = a->in;
    AVCodecContext *e = a->enc;
    if (f->sample_rate != e->sample_rate || f->format != a->dec->sample_fmt ||
        f->ch_layout.nb_channels != e->ch_layout.nb_channels || f->nb_samples <= 0 ||
        f->pts == AV_NOPTS_VALUE || f->decode_error_flags || (f->flags & AV_FRAME_FLAG_CORRUPT))
        return fail("Unsupported or damaged audio frame", 0);
    AVRational time = a->dec->pkt_timebase;
    int64_t pts = av_rescale_q(f->pts, time, e->time_base);
    if (!a->received) a->start = pts;
    int64_t tolerance = FFMAX(1, av_rescale_q(1, time, e->time_base));
    // One source tick covers e.g. the millisecond rounding of WebM packets.
    if (pts < INT64_MIN / 4 || pts > INT64_MAX / 4 || a->received > INT64_MAX / 4 ||
        llabs(pts - (a->start + a->received)) > tolerance)
        return fail("Audio timestamps are discontinuous", 0);

    if (f->format != e->sample_fmt) {
        if (!a->convert) {
            AV_TRY(swr_alloc_set_opts2(&a->convert, &e->ch_layout, e->sample_fmt, e->sample_rate,
                                       &e->ch_layout, f->format, f->sample_rate, 0, NULL), "Invalid PCM format");
            AV_TRY(swr_init(a->convert), "Cannot initialize audio conversion");
        }
        if (allocate_samples(a->pcm, e, f->nb_samples)) return -1;
        int n = swr_convert(a->convert, a->pcm->extended_data, f->nb_samples,
                            (const uint8_t *const *)f->extended_data, f->nb_samples);
        if (n != f->nb_samples) return fail("PCM sample count changed", n);
        f = a->pcm;
    }
    if (av_audio_fifo_write(a->fifo, (void **)f->extended_data, f->nb_samples) != f->nb_samples) return -1;
    a->received += f->nb_samples;
    return emit_audio(v, track, 0);
}

static int audio_packet(Video *v, int track, const AVPacket *p) {
    EncodeAudio *a = v->audio[track];
    AV_TRY(avcodec_send_packet(a->dec, p), "Invalid audio packet");
    int rc;
    while ((rc = avcodec_receive_frame(a->dec, a->in)) == 0) {
        if (queue_audio(v, track)) return -1;
    }
    if (rc != (p ? AVERROR(EAGAIN) : AVERROR_EOF)) return fail("Audio decoding failed", rc);
    if (p) return 0;
    if (emit_audio(v, track, 1) || !a->sent || a->sent != a->received) return -1;
    return send_audio_block(v, track, NULL);
}
