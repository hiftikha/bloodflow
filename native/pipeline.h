#pragma once
// Reuse whichever codec session finishes first. A worker never waits for
// an earlier piece, and its output slots belong to the piece, not the worker.
static void process_video(void *context) {
    Piece *p = context;
    Smart *m = p->owner;
    p->status = atomic_load(&m->failed) ? -1 :
                p->output ? encode_cpu(p->worker, p) : encode_piece(p->worker, p);
    if (p->status) atomic_store(&m->failed, true);
    pthread_mutex_lock(&m->lock);
    m->idle[m->available++] = p->worker;
    pthread_mutex_unlock(&m->lock);
    dispatch_semaphore_signal(m->permits);
}

static int write_copy(Smart *m, AVPacket **packets, int size, int64_t start) {
    for (int i = 0; i < size; i++) {
        AVPacket *p = packets[i];
        if (!i && (m->counts.encoded || m->reused))
            CHECK(!description(p, m->source->extradata, m->source->extradata_size));
        int64_t pts = p->pts + (m->written - i - start) * m->grid.ticks;
        CHECK(!video_write(m, p, pts));
        m->counts.copied++;
    }
    return 0;
}

static int drain_video(Smart *m) {
    Piece *p = &m->window[m->head];
    if (p->done) {
        dispatch_group_wait(p->done, DISPATCH_TIME_FOREVER);
        CHECK(!p->status);
        Boundary saved = {0};
        if (cache) {
            memcpy(saved.key, p->key, sizeof(saved.key));
            saved.frames = av_calloc(p->count, sizeof(*saved.frames));
        }
        int rc = 0;
        if (p->output) {
            for (int i = 0; i < p->count; i++) {
                if (save_frame(&saved, p->output[i], i) ||
                    video_write(m, p->output[i], m->written * m->grid.ticks)) {
                    rc = -1;
                    break;
                }
                m->counts.encoded++;
                m->software_frames++;
            }
        } else rc = receive_encoded(m, p, &saved);
        if (!rc && saved.n == p->count) publish_boundary(&saved);
        discard_boundary(&saved);
        CHECK(!rc);
        m->encoding -= p->count;
    } else {
        CHECK(!write_copy(m, p->packets, p->size, p->start));
    }
    m->queued_bytes -= p->bytes;
    free_piece(p);
    m->head = (m->head + 1) % WINDOW;
    m->queued--;
    return 0;
}

int64_t hf_smart_prefix_end(uint64_t h, int64_t count) {
    Smart *m = smart(h);
    CHECK(count > 0 && count <= m->size);
    int64_t last = 0;
    for (int i = 0; i < count; i++) last = FFMAX(last, m->group[i]->pts);
    return last / m->grid.ticks + 1;
}

int32_t hf_smart_emit(uint64_t h, int64_t start, int64_t stop, int32_t copy) {
    Smart *m = smart(h);
    CHECK(start >= m->first && start < stop && stop <= m->first + m->size);
    int count = stop - start;
    if (copy) CHECK(start == m->first);
    uint8_t key[32] = {0};
    if (!copy && cache) {
        CHECK(!boundary_key(m, start, count, key));
        Boundary *hit = lookup_boundary(key);
        if (hit) {
            // Draining can evict entries. Look up again before borrowing.
            while (m->queued) CHECK(!drain_video(m));
            hit = lookup_boundary(key);
            if (hit) {
                CHECK(hit->n == count);
                for (int i = 0; i < count; i++) {
                    AVPacket *packet = av_packet_clone(hit->frames[i]);
                    CHECK(packet);
                    int rc = video_write(m, packet, m->written * m->grid.ticks);
                    av_packet_free(&packet);
                    CHECK(!rc);
                }
                cache->hits += count;
                m->reused += count;
                return 0;
            }
        }
    }
    // Backpressure applies to retained packet bytes and encoded samples.
    // An oversized group runs alone. Never split an interdependent GOP.
    while (m->queued) {
        Piece *first = &m->window[m->head];
        if (m->queued < WINDOW && m->queued_bytes + m->group_bytes <= 16 * 1024 * 1024 &&
            m->encoding + (copy ? 0 : count) <= 256 &&
            first->done && dispatch_group_wait(first->done, DISPATCH_TIME_NOW)) break;
        CHECK(!drain_video(m));
    }
    CHECK(!atomic_load(&m->failed));
    // Writing transfers packet ownership. Keep the original packets intact
    // if another selection in this GOP might need the prefix for decoding.
    if (copy && !m->queued && count == m->size) return write_copy(m, m->group, count, start);
    Piece *p = &m->window[(m->head + m->queued) % WINDOW];
    memcpy(p->key, key, sizeof(key));
    p->owner = m;
    p->start = start;
    p->count = count;
    p->size = copy ? count : m->size;
    p->bytes = m->group_bytes;
    p->packets = av_calloc(p->size, sizeof(*p->packets));
    CHECK(p->packets);
    for (int i = 0; i < p->size; i++) {
        p->packets[i] = av_packet_clone(m->group[i]);
        CHECK(p->packets[i]);
    }
    m->queued_bytes += p->bytes;
    m->queued++;
    if (copy) return 0;
    CHECK(m->permits);
    m->encoding += count;
    dispatch_semaphore_wait(m->permits, DISPATCH_TIME_FOREVER);
    pthread_mutex_lock(&m->lock);
    p->worker = m->idle[--m->available];
    pthread_mutex_unlock(&m->lock);
    if (p->worker->software) p->output = av_calloc(count, sizeof(*p->output));
    else p->samples = av_calloc(count, sizeof(*p->samples));
    p->done = dispatch_group_create();
    CHECK((p->samples || p->output) && p->done);
    dispatch_group_async_f(p->done, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0),
                           p, process_video);
    return 0;
}
