// Blood chooses ranges. The caller owns demux and ordered video publication.
// Workers own independent codec sessions. Mux writes and worker checkout share a lock.
#include "session.h"
#include <libavcodec/avcodec.h>
#include <VideoToolbox/VideoToolbox.h>
#include <libavutil/audio_fifo.h>
#include <stdio.h>
#include <dispatch/dispatch.h>
#include <stdatomic.h>
#include <pthread.h>
#include <mach/mach.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "hflow: %s failed (%s:%d)\n", #expr, __func__, __LINE__); return -1; \
} } while (0)

typedef struct { int64_t frames, ticks, scale; } Grid;
typedef struct { int64_t copied, encoded, surfaces; } Stats;
typedef struct {
    AVCodecContext *dec, *enc;
    AVAudioFifo *fifo;
    int64_t *edges;
    size_t index;
    int64_t next, submitted, total;
    int copy, lane;
} Audio;

typedef struct {
    int64_t *edges, offset, last;
    size_t index;
    int seen;
} Caption;

enum { MAX_GOP = 4096, MAX_WORKERS = 2, WINDOW = 12, AUDIO_BATCH = 256 };
typedef struct Smart Smart;
typedef struct {
    Grid grid;
    VTDecompressionSessionRef dec;
    CMVideoFormatDescriptionRef format;
    VTCompressionSessionRef enc;
    CFDictionaryRef force_key;
    CVPixelBufferRef pixels[MAX_GOP];
    int64_t submitted;
    int batch, software;
    AVCodecContext *cpu_dec, *cpu_enc;
    AVFrame *frame;
} Worker;

typedef struct {
    Smart *owner;
    Worker *worker;
    uint8_t key[32];
    AVPacket **packets;
    int size, count;
    int64_t start, bytes, encoder_start;
    CMSampleBufferRef *samples;
    AVPacket **output;
    dispatch_group_t done;
    int status;
} Piece;

typedef struct {
    Smart *owner;
    AVPacket *packet;
} AudioJob;

struct Smart {
    Session *s;
    Grid grid;
    Stats counts;
    AVPacket **group;
    AVPacket *pending;
    int capacity, size, eof;
    int64_t first, delay, written;
    size_t edges;
    Audio audio[32];
    Caption captions[32];
    pthread_mutex_t lock;
    atomic_bool failed;
    dispatch_queue_t lanes[2];
    dispatch_group_t audio_done;
    AudioJob jobs[AUDIO_BATCH];
    unsigned jobs_used;
    int64_t audio_bytes;

    AVCodecParameters *source;
    Worker workers[MAX_WORKERS];
    Worker *idle[MAX_WORKERS];
    int available, width;
    int64_t software_frames, reused;
    dispatch_semaphore_t permits;
    Piece window[WINDOW];
    int head, queued, encoding;
    int64_t queued_bytes, group_bytes;
};

static Smart *smart(uint64_t h) { return (Smart *)(uintptr_t)h; }

static void close_worker(Worker *m) {
    avcodec_free_context(&m->cpu_dec);
    avcodec_free_context(&m->cpu_enc);
    av_frame_free(&m->frame);
    if (m->dec) {
        VTDecompressionSessionWaitForAsynchronousFrames(m->dec);
        VTDecompressionSessionInvalidate(m->dec);
        CFRelease(m->dec);
    }
    if (m->format) CFRelease(m->format);
    for (int i = 0; i < MAX_GOP; i++) CVPixelBufferRelease(m->pixels[i]);
    if (m->enc) {
        VTCompressionSessionInvalidate(m->enc);
        CFRelease(m->enc);
    }
    if (m->force_key) CFRelease(m->force_key);
}

static void free_piece(Piece *p) {
    if (p->packets)
        for (int i = 0; i < p->size; i++) av_packet_free(&p->packets[i]);
    if (p->samples)
        for (int i = 0; i < p->count; i++) if (p->samples[i]) CFRelease(p->samples[i]);
    if (p->output)
        for (int i = 0; i < p->count; i++) av_packet_free(&p->output[i]);
    av_free(p->output);
    av_free(p->packets);
    av_free(p->samples);
    if (p->done) dispatch_release(p->done);
    *p = (Piece){0};
}

void hf_smart_close(uint64_t h) {
    Smart *m = smart(h);
    atomic_store(&m->failed, true);
    if (m->audio_done) {
        dispatch_group_wait(m->audio_done, DISPATCH_TIME_FOREVER);
        dispatch_release(m->audio_done);
    }
    for (int i = 0; i < 2; i++) if (m->lanes[i]) dispatch_release(m->lanes[i]);
    for (int i = 0; i < AUDIO_BATCH; i++) av_packet_free(&m->jobs[i].packet);
    for (int i = 0; i < WINDOW; i++)
        if (m->window[i].done) dispatch_group_wait(m->window[i].done, DISPATCH_TIME_FOREVER);
    for (int i = 0; i < m->width; i++) close_worker(&m->workers[i]);
    for (int i = 0; i < WINDOW; i++) free_piece(&m->window[i]);
    if (m->permits) dispatch_release(m->permits);
    avcodec_parameters_free(&m->source);
    pthread_mutex_destroy(&m->lock);
    for (int t = 0; t < 32; t++) {
        Audio *a = &m->audio[t];
        avcodec_free_context(&a->dec);
        avcodec_free_context(&a->enc);
        av_audio_fifo_free(a->fifo);
        av_free(a->edges);
        av_free(m->captions[t].edges);
    }
    for (int i = 0; i < m->size; i++) av_packet_free(&m->group[i]);
    av_packet_free(&m->pending);
    av_free(m->group);
    hf_close((uintptr_t)m->s);
    av_free(m);
}

uint64_t hf_smart_open(const char *input, const char *output, Grid *grid) {
    uint64_t handle = hf_begin(input, output, 1);
    if (!handle) return 0;
    Session *s = session(handle);
    AVStream *v = s->in->streams[s->video_track];
    if (v->start_time != 0 || v->nb_frames <= 0 || v->nb_frames > INT32_MAX ||
        v->duration <= 0 || v->duration % v->nb_frames ||
        v->duration / v->nb_frames > INT32_MAX || v->codecpar->format != AV_PIX_FMT_YUV420P ||
        avformat_index_get_entries_count(v) != v->nb_frames) {
        hf_close(handle);
        return 0;
    }
    Smart *m = av_mallocz(sizeof(*m));
    if (!m) { hf_close(handle); return 0; }
    if (pthread_mutex_init(&m->lock, NULL)) { av_free(m); hf_close(handle); return 0; }
    atomic_init(&m->failed, false);
    m->s = s;
    *grid = m->grid = (Grid){v->nb_frames, v->duration / v->nb_frames, v->time_base.den};
    return (uintptr_t)m;
}

static void decoded(void *ctx, void *slot, OSStatus status, VTDecodeInfoFlags flags,
                    CVImageBufferRef image, CMTime pts, CMTime duration) {
    (void)ctx; (void)pts; (void)duration;
    if (slot && !status && image && !(flags & kVTDecodeInfo_FrameDropped))
        *(CVPixelBufferRef *)slot = CVPixelBufferRetain(image);
}

// Each submission has a unique slot. CompleteFrames joins the callbacks
// before the muxer reads them or the next boundary reuses their slots.
static void compressed(void *ctx, void *slot, OSStatus status, VTEncodeInfoFlags flags,
                       CMSampleBufferRef sample) {
    (void)ctx;
    if (status == noErr && !(flags & kVTEncodeInfo_FrameDropped) && sample)
        *(CMSampleBufferRef *)slot = (CMSampleBufferRef)CFRetain(sample);
}

static CFDictionaryRef enabled(CFStringRef key) {
    const void *value = kCFBooleanTrue;
    const void *name = key;
    return CFDictionaryCreate(NULL, &name, &value, 1, &kCFTypeDictionaryKeyCallBacks,
                              &kCFTypeDictionaryValueCallBacks);
}

static int init_video(Worker *m, const AVCodecParameters *d) {
    // Use the original AVC configuration record, including all SPS/PPS.
    CFDataRef avcc = CFDataCreate(NULL, d->extradata, d->extradata_size);
    CHECK(avcc);
    CFStringRef atom = CFSTR("avcC");
    CFDictionaryRef atoms = CFDictionaryCreate(NULL, (const void **)&atom, (const void **)&avcc, 1,
                                                &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFRelease(avcc);
    CHECK(atoms);
    CFStringRef key = kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms;
    CFDictionaryRef extensions = CFDictionaryCreate(NULL, (const void **)&key, (const void **)&atoms, 1,
                                                    &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFRelease(atoms);
    CHECK(extensions);
    OSStatus format_status = CMVideoFormatDescriptionCreate(NULL, kCMVideoCodecType_H264,
                                                  d->width, d->height, extensions, &m->format);
    CFRelease(extensions);
    CHECK(!format_status);
    VTDecompressionOutputCallbackRecord callback = { decoded, NULL };
    CFDictionaryRef hw = enabled(kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder);
    CHECK(hw);
    OSStatus opened = VTDecompressionSessionCreate(NULL, m->format, hw, NULL, &callback, &m->dec);
    CFRelease(hw);
    CHECK(!opened);
    CFDictionaryRef spec = enabled(kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder);
    CHECK(spec);
    OSStatus status = VTCompressionSessionCreate(NULL, d->width, d->height, kCMVideoCodecType_H264,
                                                 spec, NULL, NULL, compressed, NULL, &m->enc);
    CFRelease(spec);
    CHECK(status == noErr);
    VTSessionSetProperty(m->enc, kVTCompressionPropertyKey_MaximizePowerEfficiency, kCFBooleanFalse);
    m->force_key = enabled(kVTEncodeFrameOptionKey_ForceKeyFrame);
    CHECK(m->force_key);
    CHECK(!VTSessionSetProperty(m->enc, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse));
    CHECK(!VTSessionSetProperty(m->enc, kVTCompressionPropertyKey_ProfileLevel,
                                kVTProfileLevel_H264_High_AutoLevel));
    double fps = (double)m->grid.scale / m->grid.ticks;
    CFNumberRef frequency = CFNumberCreate(NULL, kCFNumberDoubleType, &fps);
    CHECK(frequency);
    status = VTSessionSetProperty(m->enc, kVTCompressionPropertyKey_ExpectedFrameRate, frequency);
    CFRelease(frequency);
    CHECK(status == noErr);
    int rate = av_clip64(d->bit_rate, 2000000, 40000000);
    CFNumberRef bps = CFNumberCreate(NULL, kCFNumberIntType, &rate);
    CHECK(bps);
    status = VTSessionSetProperty(m->enc, kVTCompressionPropertyKey_AverageBitRate, bps);
    CFRelease(bps);
    CHECK(status == noErr);
    return 0;
}

static int write_packet(Smart *m, AVPacket *p) {
    pthread_mutex_lock(&m->lock);
    int rc = av_interleaved_write_frame(m->s->out, p);
    pthread_mutex_unlock(&m->lock);
    return rc;
}

#include "audio.h"
#include "captions.h"
#include "schedule.h"

// The MP4 sample table is in decode order. Accept a closed GOP only if
// its presentation timestamps are a permutation of its local frame grid.
static int closed(const Smart *m) {
    if (!m->size || !hf_idr(m->group[0])) return 0;
    uint8_t seen[MAX_GOP] = {0};
    for (int i = 0; i < m->size; i++) {
        const AVPacket *p = m->group[i];
        if (p->pts < 0 || p->pts % m->grid.ticks || p->duration != m->grid.ticks ||
            p->dts != (m->first + i) * m->grid.ticks - m->delay || p->pts < p->dts)
            return 0;
        int64_t pos = p->pts / m->grid.ticks - m->first;
        if (pos < 0 || pos >= m->size || seen[pos] || (!i && pos)) return 0;
        seen[pos] = 1;
    }
    return 1;
}

int64_t hf_smart_group(uint64_t h) {
    Smart *m = smart(h);
    Session *s = m->s;
    CHECK(!atomic_load(&m->failed));
    m->group_bytes = 0;
    m->first += m->size;
    for (int i = 0; i < m->size; i++) av_packet_free(&m->group[i]);
    m->size = 0;
    while (!m->eof) {
        AVPacket *p = s->packet;
        av_packet_unref(p);
        if (m->pending) {
            av_packet_move_ref(p, m->pending);
            av_packet_free(&m->pending);
        } else {
            int rc = av_read_frame(s->in, p);
            if (rc == AVERROR_EOF) { m->eof = 1; break; }
            CHECK(rc >= 0);
        }
        CHECK(!(p->flags & AV_PKT_FLAG_CORRUPT) && p->pts != AV_NOPTS_VALUE &&
              !av_packet_get_side_data(p, AV_PKT_DATA_NEW_EXTRADATA, NULL));
        if (p->stream_index != s->video_track) {
            if (m->captions[p->stream_index].edges) CHECK(!caption_packet(m, p));
            else CHECK(!queue_audio(m, p));
            continue;
        }
        CHECK(!(p->flags & AV_PKT_FLAG_DISCARD));
        if (!m->first && !m->size) {
            CHECK(p->dts <= 0 && p->dts >= -32 * m->grid.ticks);
            m->delay = -p->dts;
        }
        if (m->size && (p->flags & AV_PKT_FLAG_KEY)) {
            m->pending = av_packet_clone(p);
            CHECK(m->pending);
            break;
        }
        CHECK(m->size < MAX_GOP && m->first + m->size < m->grid.frames);
        if (m->size == m->capacity) {
            int cap = m->capacity ? 2 * m->capacity : 64;
            AVPacket **next = av_realloc_array(m->group, cap, sizeof(*next));
            CHECK(next);
            m->group = next;
            m->capacity = cap;
        }
        m->group_bytes += p->size;
        m->group[m->size] = av_packet_clone(p);
        CHECK(m->group[m->size]);
        m->size++;
    }
    if (m->size) CHECK(closed(m));
    return m->size;
}

static int video_write(Smart *m, AVPacket *p, int64_t pts) {
    p->stream_index = m->s->video_track;
    p->pts = pts;
    p->dts = m->written * m->grid.ticks - m->delay;
    p->duration = m->grid.ticks;
    p->pos = -1;
    CHECK(p->pts >= p->dts && write_packet(m, p) >= 0);
    m->written++;
    return 0;
}

// MP4 sample descriptions keep the source and VT parameter sets
// separate. Mark every transition explicitly, even returning to source.
static int description(AVPacket *p, const uint8_t *data, size_t n) {
    CHECK(data && n >= 7 && data[0] == 1 && (data[4] & 3) == 3);
    uint8_t *dst = av_packet_new_side_data(p, AV_PKT_DATA_NEW_EXTRADATA, n);
    CHECK(dst);
    memcpy(dst, data, n);
    return 0;
}

#include "cache.h"

static int save_frame(Boundary *b, AVPacket *p, int i) {
    if (!b->frames) return 0;
    b->bytes += sizeof(*p) + sizeof(p) + p->size;
    for (int j = 0; j < p->side_data_elems; j++) b->bytes += p->side_data[j].size;
    if (b->bytes > CACHE_BYTES) {
        discard_boundary(b);
        return 0;
    }
    b->frames[i] = av_packet_clone(p);
    CHECK(b->frames[i]);
    b->n++;
    return 0;
}

static int receive_encoded(Smart *m, Piece *piece, Boundary *b) {
    AVPacket *p = m->s->packet;
    for (int i = 0; i < piece->count; i++) {
        CMSampleBufferRef sample = piece->samples[i];
        CHECK(sample);
        int64_t pts = m->written * m->grid.ticks;
        CMTime expected = CMTimeMake((piece->encoder_start + i) * m->grid.ticks, m->grid.scale);
        CHECK(!CMTimeCompare(CMSampleBufferGetPresentationTimeStamp(sample), expected));
        CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
        CHECK(block);
        size_t n = CMBlockBufferGetDataLength(block);
        av_packet_unref(p);
        CHECK(n && n < INT_MAX && !av_new_packet(p, n));
        CHECK(!CMBlockBufferCopyDataBytes(block, 0, n, p->data));
        p->flags |= AV_PKT_FLAG_KEY;
        if (!hf_idr(p)) p->flags &= ~AV_PKT_FLAG_KEY;
        if (!i) {
            CHECK(p->flags & AV_PKT_FLAG_KEY);
            CMFormatDescriptionRef fmt = CMSampleBufferGetFormatDescription(sample);
            CFDictionaryRef atoms = CMFormatDescriptionGetExtension(fmt,
                kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms);
            CHECK(atoms);
            CFDataRef data = CFDictionaryGetValue(atoms, CFSTR("avcC"));
            CHECK(data && description(p, CFDataGetBytePtr(data), CFDataGetLength(data)) == 0);
        }
        CHECK(!save_frame(b, p, i));
        CHECK(video_write(m, p, pts) == 0);
        m->counts.encoded++;
    }
    m->counts.surfaces += piece->count;
    return 0;
}

static int submit_packet(Worker *m, AVPacket *p, CVPixelBufferRef *slot) {
    // The AVPacket owns the compressed bytes until the whole batch finishes.
    CMBlockBufferRef block = NULL;
    CHECK(p->size > 0 && !CMBlockBufferCreateWithMemoryBlock(NULL, p->data, p->size,
          kCFAllocatorNull, NULL, 0, p->size, 0, &block));
    CMSampleTimingInfo time = {
        CMTimeMake(m->grid.ticks, m->grid.scale),
        CMTimeMake(p->pts, m->grid.scale),
        CMTimeMake(p->dts, m->grid.scale)
    };
    size_t size = p->size;
    CMSampleBufferRef sample = NULL;
    OSStatus rc = CMSampleBufferCreateReady(NULL, block, m->format, 1, 1, &time, 1, &size, &sample);
    CFRelease(block);
    CHECK(!rc);
    rc = VTDecompressionSessionDecodeFrame(m->dec, sample, kVTDecodeFrame_EnableAsynchronousDecompression,
                                          slot, NULL);
    CFRelease(sample);
    CHECK(!rc);
    return 0;
}

static int encode_piece(Worker *m, Piece *piece) {
    if (!m->enc) CHECK(init_video(m, piece->owner->source) == 0);
    piece->encoder_start = m->submitted;
    int next = 0, count = piece->count;
    int waiting = 0;
    for (int i = 0; i < piece->size && next < count; i++) {
        AVPacket *p = piece->packets[i];
        int64_t pos = p->pts / m->grid.ticks - piece->start;
        CVPixelBufferRef *slot = NULL;
        if (pos >= 0 && pos < count) {
            slot = &m->pixels[pos];
            CHECK(++waiting <= 64);
        }
        CHECK(!submit_packet(m, p, slot));
        // Join in batches, then consume in presentation order. No pixel map,
        // conversion or CPU transfer between decoder output and encoder input.
        if ((i + 1) % m->batch != 0 && i+1 < piece->size && next + waiting < count) continue;
        CHECK(!VTDecompressionSessionWaitForAsynchronousFrames(m->dec));
        while (next < count && m->pixels[next]) {
            CVPixelBufferRef image = m->pixels[next];
            CHECK(CVPixelBufferGetIOSurface(image));
            CMTime pts = CMTimeMake(m->submitted * m->grid.ticks, m->grid.scale);
            CMTime duration = CMTimeMake(m->grid.ticks, m->grid.scale);
            CHECK(!VTCompressionSessionEncodeFrame(m->enc, image, pts, duration,
                  next == 0 ? m->force_key : NULL, &piece->samples[next], NULL));
            CVPixelBufferRelease(image);
            m->pixels[next++] = NULL;
            m->submitted++;
            waiting--;
        }
    }
    CHECK(next == count && !waiting);
    CHECK(!VTCompressionSessionCompleteFrames(m->enc, kCMTimeInvalid));
    CHECK(m->submitted - piece->encoder_start == count);
    return 0;
}

#include "software.h"
#include "pipeline.h"

int32_t hf_smart_finish(uint64_t h, int64_t expected, Stats *stats) {
    Smart *m = smart(h);
    while (m->queued) CHECK(drain_video(m) == 0);
    CHECK(join_audio(m) == 0);
    CHECK(m->written == expected && m->counts.encoded == m->software_frames + m->counts.surfaces);
    CHECK(m->counts.encoded + m->counts.copied + m->reused == expected);
    for (unsigned t = 0; t < m->s->in->nb_streams; t++)
        if ((int)t != m->s->video_track && !m->captions[t].edges) CHECK(!finish_audio(m, t));
    CHECK(hf_finish((uintptr_t)m->s) == 0);
    *stats = m->counts;
    return 0;
}
