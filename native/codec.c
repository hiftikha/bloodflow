// Full-file codecs. Blood drives the send/receive loops and verifies counts.
// The adapter owns one pending input packet, one decoded frame and one output
// packet. Decoder references, encoder lookahead and the MP4 index are separate.
#include "session.h"
#include <libavcodec/avcodec.h>
#include <libavutil/avstring.h>
#include <libavutil/hwcontext.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

enum { VERIFY, Y4M, RAW, ENCODE };
typedef struct {
    int32_t codec, hardware, crf, preset;
    int64_t bitrate;
    int32_t video_only;
} EncodeOptions;
typedef struct {
    int64_t expected;
    int32_t width, height, audio, subtitles;
} VideoInfo;

typedef struct {
    Session *io;
    AVCodecContext *decoder, *encoder;
    AVPacket *encoded;
    AVFrame *frame, *converted, *download;
    struct EncodeAudio *audio[32];
    SwsContext *scaler;
    AVRational rate;
    int64_t first, y4m_end;
    unsigned stream_count;
    int mode, pipe_out, video_only, direct, draining_decoder, draining_encoder;
} Video;

static int fail(const char *what, int error) {
    fprintf(stderr, "bloodflow: %s", what);
    if (error < 0) fprintf(stderr, " (%s)", av_err2str(error));
    fputc('\n', stderr);
    return -1;
}

#define AV_TRY(expr, label) do { int err_ = (expr); if (err_ < 0) return fail(label, err_); } while (0)

static int mux(Video *v, AVPacket *p, int index, AVRational clock);
#include "codec_audio.h"

void hf_video_close(uint64_t handle) {
    Video *v = (Video *)(uintptr_t)handle;
    for (int i = 0; i < 32; ++i) release_track(v->audio[i]);
    avcodec_free_context(&v->decoder);
    avcodec_free_context(&v->encoder);
    sws_free_context(&v->scaler);
    av_frame_free(&v->frame);
    av_frame_free(&v->converted);
    av_frame_free(&v->download);
    av_packet_free(&v->encoded);
    if (v->io) hf_close((uintptr_t)v->io);
    av_free(v);
}

static enum AVPixelFormat prefer_vt(AVCodecContext *ctx, const enum AVPixelFormat *formats) {
    (void)ctx;
    for (; *formats != AV_PIX_FMT_NONE; ++formats)
        if (*formats == AV_PIX_FMT_VIDEOTOOLBOX) return *formats;
    return AV_PIX_FMT_NONE;
}

static int input_open(Video *v, const char *path, int hardware, VideoInfo *info) {
    Session *s = v->io;
    int pipe_in = !strcmp(path, "-");
    struct stat st;
    if (!pipe_in && (stat(path, &st) || !S_ISREG(st.st_mode)))
        return fail("Expected a local video file or a Y4M pipe", 0);

    char *url = pipe_in ? av_strdup("pipe:0") : av_asprintf("file:%s", path);
    if (!url) return -1;
    AVDictionary *opts = NULL;
    const AVInputFormat *forced = pipe_in ? av_find_input_format("yuv4mpegpipe") : NULL;
    int err = av_dict_set(&opts, "protocol_whitelist", pipe_in ? "pipe" : "file", 0);
    if (!err) err = av_dict_set(&opts, "format_whitelist", "mov,mp4,m4a,3gp,3g2,mj2,matroska,webm,yuv4mpegpipe", 0);
    if (!err) err = avformat_open_input(&s->in, url, forced, &opts);
    av_free(url);
    av_dict_free(&opts);
    AV_TRY(err, "Could not open video. Use MP4, MOV, Matroska, WebM or Y4M");
    v->y4m_end = !strcmp(s->in->iformat->name, "yuv4mpegpipe") ? 0 : -1;
    AV_TRY(avformat_find_stream_info(s->in, NULL), "Could not read stream information");
    if (!s->in->nb_streams || s->in->nb_streams > 32) return fail("Expected 1 to 32 streams", 0);
    v->stream_count = s->in->nb_streams;

    s->video_track = -1;
    for (unsigned i = 0; i < s->in->nb_streams; ++i) {
        AVStream *src = s->in->streams[i];
        if (src->codecpar->codec_type != AVMEDIA_TYPE_VIDEO) continue;
        if (s->video_track != -1 || (src->disposition & AV_DISPOSITION_ATTACHED_PIC))
            return fail("Expected one video track without cover art", 0);
        s->video_track = (int)i;
    }
    if (s->video_track < 0) return fail("No video track", 0);
    AVStream *src = s->in->streams[s->video_track];
    AVCodecParameters *p = src->codecpar;
    if (p->width <= 0 || p->height <= 0 || src->time_base.num <= 0 || src->time_base.den <= 0)
        return fail("Missing video dimensions or clock", 0);
    if (v->mode != VERIFY && ((p->width | p->height) & 1))
        return fail("YUV 4:2:0 output requires even width and height", 0);
    v->rate = av_guess_frame_rate(s->in, src, NULL);
    if (v->mode != VERIFY && (v->rate.num <= 0 || v->rate.den <= 0))
        return fail("No usable frame rate", 0);

    const AVCodec *codec = avcodec_find_decoder(p->codec_id);
    if (!codec) return fail("No decoder for this video codec", 0);
    AVCodecContext *d = v->decoder = avcodec_alloc_context3(codec);
    if (!d) return -1;
    AV_TRY(avcodec_parameters_to_context(d, p), "Invalid decoder parameters");
    d->thread_count = 2;
    d->pkt_timebase = src->time_base;
    d->err_recognition = AV_EF_EXPLODE;
    v->direct = hardware && (p->codec_id == AV_CODEC_ID_H264 || p->codec_id == AV_CODEC_ID_HEVC) &&
                (p->format == AV_PIX_FMT_YUV420P || p->format == AV_PIX_FMT_YUVJ420P);
    if (hardware && !v->direct && v->mode != ENCODE)
        return fail("Hardware decoding needs 8-bit 4:2:0 H.264 or HEVC", 0);
    if (v->direct) {
        AV_TRY(av_hwdevice_ctx_create(&d->hw_device_ctx, AV_HWDEVICE_TYPE_VIDEOTOOLBOX,
                                      NULL, NULL, 0), "VideoToolbox unavailable");
        d->get_format = prefer_vt;
        d->thread_count = 1;
    }
    AV_TRY(avcodec_open2(d, codec, NULL), "Could not start the decoder");
    info->expected = src->nb_frames;
    info->width = p->width;
    info->height = p->height;
    return 0;
}

static int encoder_open(Video *v, const EncodeOptions *o, AVStream *dst) {
    Session *s = v->io;
    AVStream *src = s->in->streams[s->video_track];
    AVCodecParameters *p = src->codecpar;
    const char *name = o->hardware ? (o->codec ? "hevc_videotoolbox" : "h264_videotoolbox")
                                   : (o->codec ? "libx265" : "libx264");
    const AVCodec *codec = avcodec_find_encoder_by_name(name);
    if (!codec) return fail("Requested encoder is unavailable", 0);
    AVCodecContext *e = v->encoder = avcodec_alloc_context3(codec);
    if (!e) return -1;
    e->width = p->width;
    e->height = p->height;
    e->pix_fmt = v->direct ? AV_PIX_FMT_VIDEOTOOLBOX : AV_PIX_FMT_YUV420P;
    if (v->direct) e->sw_pix_fmt = AV_PIX_FMT_NV12;
    e->time_base = src->time_base;
    e->framerate = v->rate;
    e->sample_aspect_ratio = av_guess_sample_aspect_ratio(s->in, src, NULL);
    e->colorspace = p->color_space;
    e->color_primaries = p->color_primaries;
    e->color_trc = p->color_trc;
    e->color_range = p->color_range;
    e->chroma_sample_location = p->chroma_location;
    e->thread_count = 4;
    e->log_level_offset = AV_LOG_VERBOSE - AV_LOG_INFO;
    e->flags |= AV_CODEC_FLAG_GLOBAL_HEADER | AV_CODEC_FLAG_FRAME_DURATION;
    e->bit_rate = o->bitrate;
    if (o->hardware) {
        if (e->color_range == AVCOL_RANGE_UNSPECIFIED) e->color_range = AVCOL_RANGE_MPEG;
        if (!e->bit_rate) e->bit_rate = av_clip64((int64_t)e->width * e->height * 4, 1000000, 80000000);
        AV_TRY(av_opt_set_int(e->priv_data, "allow_sw", 0, 0), "Cannot require hardware encoding");
    } else {
        const char *presets[] = {"veryfast", "ultrafast", "fast", "medium", "slow"};
        AV_TRY(av_opt_set(e->priv_data, "preset", presets[o->preset], 0), "Invalid preset");
        if (!o->bitrate)
            AV_TRY(av_opt_set_int(e->priv_data, "crf", o->crf < 0 ? 20 : o->crf, 0), "Invalid CRF");
        if (o->codec)
            AV_TRY(av_opt_set(e->priv_data, "x265-params", "pools=4:frame-threads=2:log-level=error", 0),
                   "Could not set HEVC options");
    }
    AV_TRY(avcodec_open2(e, codec, NULL), "Could not start the requested encoder");
    AV_TRY(avcodec_parameters_from_context(dst->codecpar, e), "Invalid encoder parameters");
    if (o->codec) dst->codecpar->codec_tag = MKTAG('h','v','c','1');
    dst->sample_aspect_ratio = e->sample_aspect_ratio;
    dst->avg_frame_rate = src->avg_frame_rate.num > 0 ? src->avg_frame_rate : v->rate;
    dst->time_base = e->time_base;
    // Keep the display transform on portrait recordings. Pixels stay unrotated.
    const AVPacketSideData *matrix = av_packet_side_data_get(p->coded_side_data,
                                     p->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
    if (matrix) {
        AVCodecParameters *d = dst->codecpar;
        AVPacketSideData *copy = av_packet_side_data_new(&d->coded_side_data, &d->nb_coded_side_data,
                                                        matrix->type, matrix->size, 0);
        if (!copy) return -1;
        memcpy(copy->data, matrix->data, matrix->size);
    }
    return 0;
}

static int output_open(Video *v, const char *path, const EncodeOptions *o, VideoInfo *info) {
    Session *s = v->io;
    if (v->mode == VERIFY) return 0;
    v->pipe_out = !strcmp(path, "-");
    struct stat st;
    if (!*path || (!v->pipe_out && (!lstat(path, &st) || errno != ENOENT)))
        return fail("Choose a new, writable output path", 0);
    if (v->mode != ENCODE) {
        s->out = avformat_alloc_context();
        if (!s->out) return -1;
        if (v->pipe_out) return avio_open(&s->out->pb, "pipe:1", AVIO_FLAG_WRITE);
        return hf_destination(s, path);
    }
    if (v->pipe_out) return fail("MP4 encoding requires a seekable output file", 0);
    AV_TRY(avformat_alloc_output_context2(&s->out, NULL, "mp4", NULL), "Could not create MP4");
    for (unsigned i = 0; i < s->in->nb_streams; ++i) {
        int video = (int)i == s->video_track;
        if (!video && v->video_only) continue;
        AVStream *src = s->in->streams[i], *dst = avformat_new_stream(s->out, NULL);
        if (!dst) return -1;
        dst->disposition = src->disposition;
        AV_TRY(av_dict_copy(&dst->metadata, src->metadata, 0), "Cannot copy track metadata");
        if (video) {
            if (encoder_open(v, o, dst)) return -1;
        } else {
            if (src->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
                ++info->audio;
                if (src->codecpar->codec_id != AV_CODEC_ID_AAC) {
                    if (open_track(v, src, dst)) return -1;
                    continue;
                }
            } else if (src->codecpar->codec_id == AV_CODEC_ID_MOV_TEXT) ++info->subtitles;
            else return fail("Cannot preserve this track in MP4. Use --video-only to omit all other tracks", 0);
            AV_TRY(avcodec_parameters_copy(dst->codecpar, src->codecpar), "Cannot copy track parameters");
            dst->codecpar->codec_tag = 0;
            dst->time_base = src->time_base;
        }
    }
    if (hf_destination(s, path)) return fail("Cannot create output file", 0);
    AV_TRY(avformat_write_header(s->out, NULL), "Could not write MP4 header");
    return 0;
}

uint64_t hf_video_open(const char *input, const char *output, int32_t mode,
                       const EncodeOptions *options, VideoInfo *info) {
    Video *v = av_mallocz(sizeof(*v));
    if (!v) return 0;
    v->mode = mode;
    v->video_only = options->video_only;
    v->io = av_mallocz(sizeof(*v->io));
    v->frame = av_frame_alloc();
    v->converted = av_frame_alloc();
    v->encoded = av_packet_alloc();
    if (!v->io || !v->frame || !v->converted || !v->encoded ||
        !(v->io->packet = av_packet_alloc()) || input_open(v, input, options->hardware, info) ||
        output_open(v, output, options, info)) {
        hf_video_close((uintptr_t)v);
        return 0;
    }
    return (uintptr_t)v;
}

static int mux(Video *v, AVPacket *p, int index, AVRational clock) {
    p->stream_index = index;
    p->pos = -1;
    av_packet_rescale_ts(p, clock, v->io->out->streams[index]->time_base);
    AV_TRY(av_interleaved_write_frame(v->io->out, p), "MP4 packet write failed");
    return 0;
}

int32_t hf_video_read(uint64_t handle) {
    Video *v = (Video *)(uintptr_t)handle;
    Session *s = v->io;
    AVPacket *p = s->packet;
    for (;;) {
        av_packet_unref(p);
        int rc = av_read_frame(s->in, p);
        // Streams discovered after the MP4 header was written have no mapped output.
        if (s->in->nb_streams != v->stream_count ||
            (rc >= 0 && (unsigned)p->stream_index >= v->stream_count))
            return fail("Input tracks changed during decoding", 0);
        if (rc == AVERROR_EOF) {
            AV_TRY(s->in->pb->error, "Input read failed");
            // The Y4M demuxer reports a short final plane as ordinary EOF.
            // Only accept EOF exactly after the last complete pixel payload.
            if (v->y4m_end >= 0 && avio_tell(s->in->pb) != v->y4m_end)
                return fail("Truncated Y4M frame", 0);
            for (unsigned i = 0; i < s->in->nb_streams; ++i)
                if (v->audio[i] && audio_packet(v, (int)i, NULL)) return -1;
            AV_TRY(avcodec_send_packet(v->decoder, NULL), "Decoder flush failed");
            v->draining_decoder = 1;
            return 0;
        }
        AV_TRY(rc, "Invalid media packet");
        if (p->flags & AV_PKT_FLAG_CORRUPT) return fail("Corrupt input packet", 0);
        if (p->stream_index == s->video_track) {
            if (v->y4m_end >= 0) {
                if (p->pos < 0 || p->pos > INT64_MAX - p->size) return -1;
                v->y4m_end = p->pos + p->size;
            }
            AV_TRY(avcodec_send_packet(v->decoder, p), "Video packet rejected");
            return 1;
        }
        if (v->mode == ENCODE && !v->video_only) {
            AVStream *src = s->in->streams[p->stream_index];
            if (v->audio[p->stream_index]) {
                if (audio_packet(v, p->stream_index, p)) return -1;
            } else if (mux(v, p, p->stream_index, src->time_base) < 0) return -1;
        }
    }
}

int32_t hf_video_receive(uint64_t handle, int64_t *pts) {
    Video *v = (Video *)(uintptr_t)handle;
    AVFrame *f = v->frame;
    int rc = avcodec_receive_frame(v->decoder, f);
    if (rc == (v->draining_decoder ? AVERROR_EOF : AVERROR(EAGAIN))) return 0;
    AV_TRY(rc, "Frame decode failed");
    if ((f->flags & AV_FRAME_FLAG_CORRUPT) || f->decode_error_flags) return fail("Corrupt frame", 0);
    AVCodecParameters *p = v->io->in->streams[v->io->video_track]->codecpar;
    if (f->width != p->width || f->height != p->height) return fail("Video dimensions changed", 0);
    *pts = f->best_effort_timestamp;
    if (*pts == AV_NOPTS_VALUE) return fail("Missing presentation timestamp", 0);
    f->pts = *pts;
    if (v->direct && (f->format != AV_PIX_FMT_VIDEOTOOLBOX || !f->data[3]))
        return fail("Expected a VideoToolbox pixel buffer", 0);
    return v->direct ? 2 : 1;
}

// Export packed planes in display order, excluding decoder line padding.
static int write_pixels(Video *v, const AVFrame *f, int64_t index) {
    AVIOContext *out = v->io->out->pb;
    if (v->mode == Y4M) {
        AVStream *src = v->io->in->streams[v->io->video_track];
        if (!index) {
            v->first = f->pts;
            AVRational sar = av_guess_sample_aspect_ratio(v->io->in, src, v->frame);
            if (sar.num <= 0 || sar.den <= 0) sar = (AVRational){1, 1};
            const char *chroma = f->chroma_location == AVCHROMA_LOC_LEFT ? "420mpeg2" : "420jpeg";
            avio_printf(out, "YUV4MPEG2 W%d H%d F%d:%d Ip A%d:%d C%s XCOLORRANGE=%s\n",
                        f->width, f->height, v->rate.num, v->rate.den, sar.num, sar.den,
                        chroma, f->color_range == AVCOL_RANGE_JPEG ? "FULL" : "LIMITED");
        }
        int64_t tick = av_rescale_q(index, av_inv_q(v->rate), src->time_base);
        if (tick < 0 || v->first > INT64_MAX - tick || f->pts != v->first + tick)
            return fail("Variable frame rate cannot be represented in Y4M. Use raw YUV or encode directly", 0);
        avio_write(out, (const uint8_t *)"FRAME\n", 6);
    }
    for (int plane = 0; plane < 3; ++plane) {
        int w = f->width >> (plane != 0), h = f->height >> (plane != 0);
        for (int y = 0; y < h; ++y)
            avio_write(out, f->data[plane] + (ptrdiff_t)y * f->linesize[plane], w);
    }
    AV_TRY(out->error, "Could not write decoded frames");
    return 0;
}

int32_t hf_video_submit(uint64_t handle, int64_t index) {
    Video *v = (Video *)(uintptr_t)handle;
    AVFrame *f = v->frame;
    if (v->mode == VERIFY) return 0;
    if ((f->flags & AV_FRAME_FLAG_INTERLACED) || f->color_trc == AVCOL_TRC_SMPTE2084 ||
        f->color_trc == AVCOL_TRC_ARIB_STD_B67)
        return fail("This output requires progressive SDR video", 0);
    // Only download hardware surfaces when raw pixels were explicitly requested.
    if (v->direct && v->mode != ENCODE) {
        if (!v->download) v->download = av_frame_alloc();
        if (!v->download) return -1;
        av_frame_unref(v->download);
        AV_TRY(av_hwframe_transfer_data(v->download, f, 0), "Cannot read hardware frame");
        AV_TRY(av_frame_copy_props(v->download, f), "Cannot copy hardware frame properties");
        f = v->download;
    }
    if (f->format != AV_PIX_FMT_YUV420P && f->format != AV_PIX_FMT_VIDEOTOOLBOX) {
        AVFrame *dst = v->converted;
        av_frame_unref(dst);
        dst->width = f->width;
        dst->height = f->height;
        dst->format = AV_PIX_FMT_YUV420P;
        AV_TRY(av_frame_copy_props(dst, f), "Cannot copy frame metadata");
        if (!v->scaler) v->scaler = sws_alloc_context();
        if (!v->scaler) return -1;
        AV_TRY(sws_scale_frame(v->scaler, dst, f), "Cannot convert pixels to YUV 4:2:0");
        f = dst;
    }
    if (v->mode != ENCODE) return write_pixels(v, f, index);
    f->pict_type = AV_PICTURE_TYPE_NONE;
    f->flags &= ~AV_FRAME_FLAG_KEY;
    if (f->duration <= 0) f->duration = av_rescale_q(1, av_inv_q(v->rate), v->encoder->time_base);
    AV_TRY(avcodec_send_frame(v->encoder, f), "Encoder rejected the picture");
    return 0;
}

int32_t hf_video_flush(uint64_t handle) {
    Video *v = (Video *)(uintptr_t)handle;
    AV_TRY(avcodec_send_frame(v->encoder, NULL), "Encoder flush failed");
    v->draining_encoder = 1;
    return 0;
}

int32_t hf_video_packet(uint64_t handle) {
    Video *v = (Video *)(uintptr_t)handle;
    int rc = avcodec_receive_packet(v->encoder, v->encoded);
    if (rc == (v->draining_encoder ? AVERROR_EOF : AVERROR(EAGAIN))) return 0;
    AV_TRY(rc, "Video encode failed");
    int index = v->video_only ? 0 : v->io->video_track;
    if (mux(v, v->encoded, index, v->encoder->time_base)) return -1;
    return 1;
}

int32_t hf_video_publish(uint64_t handle) {
    Video *v = (Video *)(uintptr_t)handle;
    if (v->mode == VERIFY) return 0;
    if (v->pipe_out) return avio_closep(&v->io->out->pb);
    if (v->mode == ENCODE) return hf_finish((uintptr_t)v->io);
    return hf_publish(v->io);
}
