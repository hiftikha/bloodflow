// Short H.264 boundaries can finish on the CPU before hardware setup
// completes. Consume one decoded picture at a time, without a GOP arena.
#pragma once
static int open_cpu(Worker *w, const AVCodecParameters *src) {
    const AVCodec *decoder = avcodec_find_decoder(AV_CODEC_ID_H264);
    const AVCodec *encoder = avcodec_find_encoder_by_name("libx264");
    CHECK(decoder && encoder);
    AVCodecContext *d = w->cpu_dec = avcodec_alloc_context3(decoder);
    AVCodecContext *e = w->cpu_enc = avcodec_alloc_context3(encoder);
    w->frame = av_frame_alloc();
    CHECK(d && e && w->frame && avcodec_parameters_to_context(d, src) == 0);
    d->thread_count = 1;
    d->pkt_timebase = (AVRational){1, w->grid.scale};
    d->err_recognition = AV_EF_EXPLODE;
    CHECK(!avcodec_open2(d, decoder, NULL));
    e->width = src->width;
    e->height = src->height;
    e->pix_fmt = AV_PIX_FMT_YUV420P;
    e->sample_aspect_ratio = src->sample_aspect_ratio;
    e->color_range = src->color_range;
    e->colorspace = src->color_space;
    e->color_trc = src->color_trc;
    e->color_primaries = src->color_primaries;
    e->time_base = (AVRational){w->grid.ticks, w->grid.scale};
    e->framerate = av_inv_q(e->time_base);
    e->thread_count = 1;
    e->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    e->log_level_offset = AV_LOG_VERBOSE - AV_LOG_INFO;
    AVDictionary *opts = NULL;
    int rc = av_dict_set(&opts, "preset", "superfast", 0) ||
             av_dict_set(&opts, "tune", "zerolatency", 0) ||
             av_dict_set(&opts, "crf", "21", 0) ||
             av_dict_set(&opts, "forced-idr", "1", 0) ||
             av_dict_set(&opts, "x264-params", "annexb=0:scenecut=0:ref=1", 0) ||
             avcodec_open2(e, encoder, &opts) || av_dict_count(opts);
    av_dict_free(&opts);
    CHECK(!rc && e->extradata_size >= 7 && e->extradata[0] == 1);
    return 0;
}

static int encode_cpu(Worker *w, Piece *p) {
    if (!w->cpu_enc) CHECK(!open_cpu(w, p->owner->source));
    AVCodecContext *e = w->cpu_enc, *d = w->cpu_dec;
    AVFrame *f = w->frame;
    avcodec_flush_buffers(d);
    int sent = 0, count = 0;
    while (count < p->count) {
        int rc = avcodec_receive_frame(d, f);
        if (rc == AVERROR(EAGAIN)) {
            CHECK(sent <= p->size);
            CHECK(!avcodec_send_packet(d, sent < p->size ? p->packets[sent] : NULL));
            sent++;
            continue;
        }
        CHECK(rc == 0 && f->pts != AV_NOPTS_VALUE && f->format == e->pix_fmt &&
              f->width == e->width && f->height == e->height);
        if (f->pts < p->start * w->grid.ticks) continue;
        CHECK(f->pts == (p->start + count) * w->grid.ticks);
        f->pts = w->submitted;
        f->duration = 1;
        f->pict_type = count == 0 ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
        CHECK(!avcodec_send_frame(e, f));
        AVPacket *packet = p->output[count] = av_packet_alloc();
        CHECK(packet && !avcodec_receive_packet(e, packet) && packet->pts == w->submitted);
        if (!count) CHECK(hf_idr(packet) && !description(packet, e->extradata, e->extradata_size));
        count++;
        w->submitted++;
    }
    av_frame_unref(f);
    return 0;
}
