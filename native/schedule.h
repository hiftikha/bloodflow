// State for an AAC track belongs to one serial queue for the entire edit.
// Wait before reusing the batch, flushing codecs, or closing the muxer.
#pragma once
static void process_audio(void *context) {
    AudioJob *job = context;
    Smart *m = job->owner;
    if (!atomic_load(&m->failed) && audio_packet(m, job->packet))
        atomic_store(&m->failed, true);
    av_packet_unref(job->packet);
}

static int join_audio(Smart *m) {
    if (m->jobs_used) dispatch_group_wait(m->audio_done, DISPATCH_TIME_FOREVER);
    m->jobs_used = 0;
    m->audio_bytes = 0;
    return atomic_load(&m->failed) ? -1 : 0;
}

static int queue_audio(Smart *m, AVPacket *p) {
    Audio *a = &m->audio[p->stream_index];
    if (a->copy) return audio_packet(m, p);
    if (m->jobs_used == AUDIO_BATCH || m->audio_bytes + p->size > 1024 * 1024)
        CHECK(join_audio(m) == 0);
    AudioJob *job = &m->jobs[m->jobs_used++];
    job->owner = m;
    if (!job->packet) job->packet = av_packet_alloc();
    CHECK(job->packet);
    m->audio_bytes += p->size;
    av_packet_move_ref(job->packet, p);
    dispatch_group_async_f(m->audio_done, m->lanes[a->lane], job, process_audio);
    return 0;
}

// Estimate immediate headroom from reclaimable pages. The limit here covers
// estimated decoder batches and CPU codec frames. Codec overhead varies.
static int64_t surface_budget(void) {
    mach_port_t host = mach_host_self();
    vm_statistics64_data_t vm;
    mach_msg_type_number_t n = HOST_VM_INFO64_COUNT;
    kern_return_t rc = host_statistics64(host, HOST_VM_INFO64, (host_info64_t)&vm, &n);
    mach_port_deallocate(mach_task_self(), host);
    if (rc != KERN_SUCCESS) return 32 * 1024 * 1024;
    int64_t bytes = ((int64_t)vm.free_count + vm.inactive_count) * getpagesize();
    return av_clip64(bytes / 32, 16 * 1024 * 1024, 96 * 1024 * 1024);
}

static int start_workers(Smart *m, int partial) {
    AVCodecParameters *d = m->s->in->streams[m->s->video_track]->codecpar;
    CHECK(d->width > 0 && d->height > 0);
    m->source = avcodec_parameters_alloc();
    CHECK(m->source && !avcodec_parameters_copy(m->source, d));
    // Reserve eight frame equivalents per VT worker and twenty for x264,
    // including H.264 references. Prefer CPU for small pictures, then a
    // mixed pair. Never start a session for a copied prefix.
    int64_t pixels = (int64_t)d->width * d->height;
    int slots = surface_budget() / (pixels + pixels / 2);
    int cores = sysconf(_SC_NPROCESSORS_ONLN);
    int limit = FFMIN(FFMAX(1, cores / 2), MAX_WORKERS);
    m->width = av_clip(slots / 8, 1, FFMIN(limit, partial));
    const char *cap = getenv("HFLOW_WORKERS");
    if (cap && !strcmp(cap, "1")) m->width = 1;

    const char *video = getenv("HFLOW_VIDEO");
    int cpu = 0;
    if ((!video || !strcmp(video, "auto")) && avcodec_find_encoder_by_name("libx264")) {
        if (pixels <= 1280 * 720 && slots >= 20 * m->width) cpu = m->width;
        else if (pixels <= 1920 * 1080 && slots >= 28 && m->width == 2) cpu = 1;
    }
    int batch = av_clip((slots - cpu * 20) / FFMAX(1, m->width - cpu), 1, 16);
    for (int i = 0; i < m->width; i++) {
        Worker *w = &m->workers[i];
        w->software = i < cpu;
        w->grid = m->grid;
        w->batch = batch;
        m->idle[m->available++] = w;
    }
    m->permits = dispatch_semaphore_create(m->width);
    CHECK(m->permits);
    return 0;
}

int32_t hf_smart_prepare(uint64_t h, const int64_t *edges, size_t n) {
    Smart *m = smart(h);
    Session *s = m->s;
    AVStream *v = s->in->streams[s->video_track];
    int partial = 0, tracks = 0;
    m->edges = n;
    for (size_t i = 0; i < n; i++) {
        if (edges[i] == m->grid.frames) continue;
        const AVIndexEntry *entry = avformat_index_get_entry(v, edges[i]);
        CHECK(entry);
        if (!(entry->flags & AVINDEX_KEYFRAME) && partial < MAX_WORKERS) partial++;
    }
    if (partial) CHECK(!start_workers(m, partial));
    for (unsigned t = 0; t < s->in->nb_streams; t++) {
        if ((int)t == s->video_track) continue;
        if (s->in->streams[t]->codecpar->codec_id == AV_CODEC_ID_MOV_TEXT) {
            CHECK(!init_captions(m, t, edges));
            continue;
        }
        CHECK(!init_audio(m, t, edges));
        if (!m->audio[t].copy) m->audio[t].lane = tracks++ % 2;
    }
    if (tracks) {
        m->audio_done = dispatch_group_create();
        CHECK(m->audio_done);
        for (int i = 0; i < FFMIN(2, tracks); i++) {
            m->lanes[i] = dispatch_queue_create("hflow.aac", DISPATCH_QUEUE_SERIAL);
            CHECK(m->lanes[i]);
        }
    }
    return hf_header(s);
}
