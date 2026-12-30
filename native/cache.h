#pragma once
#include <CommonCrypto/CommonDigest.h>

// An explicit, thread-local revision session. Only the ordered mux thread
// accesses it. Entries contain complete independently decodable boundaries,
// including their MP4 sample description, never decoded surfaces or audio.
enum { CACHE_SLOTS = 256, CACHE_BYTES = 32 * 1024 * 1024 };
typedef struct {
    uint8_t key[32];
    AVPacket **frames;
    int n;
    size_t bytes;
    uint64_t used;
} Boundary;

typedef struct {
    Boundary entries[CACHE_SLOTS];
    size_t bytes;
    uint64_t tick;
    int64_t hits;
} Revisions;

static _Thread_local Revisions *cache;

static void discard_boundary(Boundary *b) {
    for (int i = 0; i < b->n; i++) av_packet_free(&b->frames[i]);
    av_free(b->frames);
    *b = (Boundary){0};
}

int32_t hf_cache_begin(void) {
    if (cache) return -1;
    cache = av_mallocz(sizeof(*cache));
    return cache ? 0 : -1;
}

void hf_cache_end(void) {
    if (!cache) return;
    for (int i = 0; i < CACHE_SLOTS; i++) discard_boundary(&cache->entries[i]);
    av_freep(&cache);
}

int64_t hf_cache_hits(void) {
    return cache ? cache->hits : 0;
}

static int boundary_key(Smart *m, int64_t start, int count, uint8_t key[32]) {
    const AVCodecParameters *s = m->source;
    CC_SHA256_CTX ctx;
    CHECK(s && CC_SHA256_Init(&ctx));
    const int64_t fields[] = { start, count, m->grid.ticks, m->grid.scale, m->size,
        s->width, s->height, s->format, s->bit_rate, s->sample_aspect_ratio.num,
        s->sample_aspect_ratio.den, s->color_range, s->color_primaries, s->color_trc,
        s->color_space, s->extradata_size };
    CC_SHA256_Update(&ctx, (const uint8_t *)fields, sizeof(fields));
    CC_SHA256_Update(&ctx, s->extradata, s->extradata_size);
    for (int i = 0; i < m->size; i++) {
        AVPacket *p = m->group[i];
        const int64_t timing[] = {p->pts, p->dts, p->duration, p->size};
        CC_SHA256_Update(&ctx, (const uint8_t *)timing, sizeof(timing));
        CC_SHA256_Update(&ctx, p->data, p->size);
    }
    CHECK(CC_SHA256_Final(key, &ctx));
    return 0;
}

static Boundary *lookup_boundary(const uint8_t key[32]) {
    for (int i = 0; i < CACHE_SLOTS; i++) {
        Boundary *b = &cache->entries[i];
        if (b->n && !memcmp(b->key, key, 32)) {
            b->used = ++cache->tick;
            return b;
        }
    }
    return NULL;
}

static void publish_boundary(Boundary *b) {
    Boundary *slot = NULL;
    do {
        Boundary *oldest = NULL;
        for (int i = 0; i < CACHE_SLOTS; i++) {
            Boundary *e = &cache->entries[i];
            if (!e->n) slot = e;
            else if (!oldest || e->used < oldest->used) oldest = e;
        }
        if (slot && cache->bytes + b->bytes <= CACHE_BYTES) break;
        if (!oldest) return;
        cache->bytes -= oldest->bytes;
        discard_boundary(oldest);
        slot = oldest;
    } while (cache->bytes + b->bytes > CACHE_BYTES);
    b->used = ++cache->tick;
    cache->bytes += b->bytes;
    *slot = *b;
    *b = (Boundary){0};
}
