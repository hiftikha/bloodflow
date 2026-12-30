// libavformat owns container parsing, packet storage and MP4 serialization.
// Blood owns the edit decisions, completeness checks and output timeline.
#include "session.h"
#include <libavutil/avstring.h>
#include <libavutil/intreadwrite.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    uint64_t track;
    int64_t pts, duration;
    int32_t independent;
} PacketInfo;


static void clear_output(Session *s) {
    if (s->out) {
        avio_closep(&s->out->pb);
        avformat_free_context(s->out);
    }
    if (s->created) unlink(s->temporary);
    s->out = NULL;
    s->created = 0;
    av_freep(&s->temporary);
    av_freep(&s->destination);
}

void hf_close(uint64_t h) {
    Session *s = session(h);
    av_packet_free(&s->packet);
    avformat_close_input(&s->in);
    clear_output(s);
    av_free(s);
}

static int start_output(Session *s, const char *output, int probe) {
    if (avformat_alloc_output_context2(&s->out, NULL, "mp4", NULL) < 0) return -1;
    int video = 0;
    for (unsigned i = 0; i < s->in->nb_streams; i++) {
        AVStream *src = s->in->streams[i];
        AVCodecParameters *p = src->codecpar;
        if (src->time_base.num != 1 || src->time_base.den <= 0 ||
            (src->disposition & AV_DISPOSITION_ATTACHED_PIC)) return -1;
        if (p->codec_id == AV_CODEC_ID_H264) {
            s->video_track = i;
            if (++video > 1 || p->extradata_size < 7 || p->extradata[0] != 1 ||
                (p->extradata[4] & 3) != 3) return -1;
        } else if (p->codec_id != AV_CODEC_ID_AAC &&
                   !(probe && p->codec_id == AV_CODEC_ID_MOV_TEXT)) return -1;
        AVStream *dst = avformat_new_stream(s->out, NULL);
        if (!dst || avcodec_parameters_copy(dst->codecpar, p) < 0 ||
            av_dict_copy(&dst->metadata, src->metadata, 0) < 0) return -1;
        dst->time_base = src->time_base;
        dst->avg_frame_rate = src->avg_frame_rate;
        dst->disposition = src->disposition;
    }
    if (!video) return -1;
    return hf_destination(s, output);
}

int hf_destination(Session *s, const char *output) {
    s->destination = av_strdup(output);
    s->temporary = av_asprintf("%s.hflow.XXXXXX", output);
    if (!s->temporary || !s->destination) return -1;
    int fd = mkstemp(s->temporary);
    if (fd < 0) return -1;
    s->created = 1;
    close(fd);
    char *url = av_asprintf("file:%s", s->temporary);
    int rc = url ? avio_open(&s->out->pb, url, AVIO_FLAG_WRITE) : -1;
    av_free(url);
    if (rc < 0) return -1;
    return 0;
}

uint64_t hf_begin(const char *input, const char *output, int probe) {
    Session *s = av_mallocz(sizeof(*s));
    if (!s) return 0;
    uint64_t h = (uintptr_t)s;
    char *url = av_asprintf("file:%s", input);
    int rc = url ? avformat_open_input(&s->in, url, av_find_input_format("mov"), NULL) : -1;
    av_free(url);
    if (rc < 0 || !s->in->nb_streams || s->in->nb_streams > 32) goto fail;
    if (probe && avformat_find_stream_info(s->in, NULL) < 0) goto fail;
    s->packet = av_packet_alloc();
    if (!s->packet || start_output(s, output, probe) < 0) goto fail;
    return h;
fail:
    hf_close(h);
    return 0;
}

int hf_header(Session *s) {
    if (avformat_write_header(s->out, NULL) < 0) return -1;
    for (unsigned i = 0; i < s->in->nb_streams; i++)
        if (av_cmp_q(s->in->streams[i]->time_base, s->out->streams[i]->time_base)) return -1;
    return 0;
}

uint64_t hf_open(const char *input, const char *output) {
    uint64_t h = hf_begin(input, output, 0);
    if (h && hf_header(session(h)) < 0) {
        hf_close(h);
        return 0;
    }
    return h;
}

// Reuse the demuxer and its sample tables. Every output gets an independent
// muxer and temporary file. The next Blood range always starts with a seek.
int32_t hf_next_output(uint64_t h, const char *output) {
    Session *s = session(h);
    clear_output(s);
    av_packet_unref(s->packet);
    if (start_output(s, output, 0) < 0) return -1;
    return hf_header(s);
}

uint64_t hf_count(uint64_t h) { return session(h)->in->nb_streams; }
int64_t hf_scale(uint64_t h, uint64_t track) {
    return session(h)->in->streams[track]->time_base.den;
}

// Seek at or before the requested time. Blood checks the actual first
// packet independently for each track, even when the demuxer rounds.
int32_t hf_seek(uint64_t h, int64_t ms) {
    Session *s = session(h);
    AVStream *v = s->in->streams[s->video_track];
    return av_seek_frame(s->in, s->video_track, ms * v->time_base.den / 1000,
                         AVSEEK_FLAG_BACKWARD);
}

// Require an IDR slice, not just an MP4 sync sample flag.
int hf_idr(const AVPacket *p) {
    if (!(p->flags & AV_PKT_FLAG_KEY)) return 0;
    for (int pos = 0; pos <= p->size - 5;) {
        uint32_t size = AV_RB32(p->data + pos);
        pos += 4;
        if (!size || size > (uint32_t)(p->size - pos)) return 0;
        unsigned type = p->data[pos] & 31;
        if (type >= 1 && type <= 5) return type == 5;
        pos += size;
    }
    return 0;
}

int32_t hf_read(uint64_t h, PacketInfo *info) {
    Session *s = session(h);
    AVPacket *p = s->packet;
    av_packet_unref(p);
    int rc = av_read_frame(s->in, p);
    if (rc == AVERROR_EOF) return 0;
    if (rc < 0 || p->pts == AV_NOPTS_VALUE || p->pts != p->dts ||
        (p->flags & AV_PKT_FLAG_CORRUPT) || ((p->flags & AV_PKT_FLAG_DISCARD) && p->pts >= 0) ||
        av_packet_get_side_data(p, AV_PKT_DATA_NEW_EXTRADATA, NULL)) return -1;
    int audio = s->in->streams[p->stream_index]->codecpar->codec_id == AV_CODEC_ID_AAC;
    *info = (PacketInfo){p->stream_index, p->pts, p->duration, audio || hf_idr(p)};
    return 1;
}

int32_t hf_write(uint64_t h, int64_t pts) {
    Session *s = session(h);
    s->packet->pts = s->packet->dts = pts;
    s->packet->pos = -1;
    return av_interleaved_write_frame(s->out, s->packet);
}

int hf_publish(Session *s) {
    if (avio_closep(&s->out->pb) < 0) return -1;
    // Atomic, same-directory publication. An existing output wins the race.
    return link(s->temporary, s->destination);
}

int32_t hf_finish(uint64_t h) {
    Session *s = session(h);
    if (av_write_trailer(s->out) < 0) return -1;
    return hf_publish(s);
}
