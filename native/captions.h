#pragma once
// A tx3g sample can straddle several kept intervals. Retain its styling and
// text payload, split at the cuts, and rebase to the selected video grid.
static int init_captions(Smart *m, unsigned t, const int64_t *frames) {
    Caption *c = &m->captions[t];
    c->edges = av_calloc(m->edges, sizeof(*c->edges));
    CHECK(c->edges);
    for (size_t i = 0; i < m->edges; i++) {
        c->edges[i] = av_rescale(frames[i] * m->grid.ticks,
                                 m->s->in->streams[t]->time_base.den, m->grid.scale);
        CHECK(c->edges[i] >= 0);
    }
    return 0;
}

static int caption_packet(Smart *m, AVPacket *p) {
    Caption *c = &m->captions[p->stream_index];
    CHECK(p->duration >= 0 && p->pts <= INT64_MAX - p->duration);
    if (!p->duration) return 0;
    CHECK(p->pts >= c->last || !c->seen);
    c->seen = 1;
    int64_t end = c->last = p->pts + p->duration;
    while (c->index < m->edges) {
        int64_t a = c->edges[c->index], b = c->edges[c->index+1];
        if (end <= a) break;
        int64_t start = FFMAX(a, p->pts), stop = FFMIN(b, end);
        if (stop > start) {
            AVPacket *cue = av_packet_clone(p);
            CHECK(cue);
            cue->pts = cue->dts = c->offset + (start - a);
            cue->duration = stop - start;
            cue->pos = -1;
            int rc = write_packet(m, cue);
            av_packet_free(&cue);
            CHECK(rc >= 0);
        }
        if (end < b) break;
        c->offset += b - a;
        c->index += 2;
    }
    return 0;
}
