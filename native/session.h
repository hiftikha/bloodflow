#pragma once
#include <libavformat/avformat.h>
#include <libavutil/intreadwrite.h>

typedef struct {
    AVFormatContext *in, *out;
    AVPacket *packet;
    char *temporary, *destination;
    int created, video_track;
} Session;

static inline Session *session(uint64_t h) { return (Session *)(uintptr_t)h; }
uint64_t hf_begin(const char *input, const char *output, int probe);
int hf_destination(Session *s, const char *output);
int hf_publish(Session *s);
int hf_header(Session *s);
int hf_idr(const AVPacket *p);
void hf_close(uint64_t h);
int32_t hf_finish(uint64_t h);
