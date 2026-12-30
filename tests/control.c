// Timing control only. Same I/O and CLI as Bloodflow, specialized to known
// valid benchmark ranges. No general-purpose validation or public API.
#include "../native/av.c"
#include "hflow.h"

int32_t blood_last_trap_code(void) { return 0; }

int32_t hflow_cut(const char *input, const char *output, const int64_t *ms, size_t n) {
    if (!n || n % 2 || n > 32) return -1;
    uint64_t h = hf_open(input, output);
    if (!h) return -2;
    size_t cursor[32] = {0};
    int64_t written[32] = {0}, bounds[32][32], next[32];
    unsigned remaining = hf_count(h);
    int rc = -1;
    for (unsigned t = 0; t < remaining; t++) {
        for (size_t j = 0; j < n; j++) bounds[t][j] = ms[j] * hf_scale(h, t) / 1000;
        next[t] = bounds[t][0];
    }
    PacketInfo p;
    for (size_t range = 0; range < n; range += 2) {
        if (hf_seek(h, ms[range]) < 0) goto done;
        remaining = hf_count(h);
        while (remaining && hf_read(h, &p) == 1) {
            unsigned t = p.track;
            size_t j = cursor[t];
            if (j != range || p.pts + p.duration <= bounds[t][j]) continue;
            if (p.pts != next[t] || p.pts + p.duration > bounds[t][j+1] ||
                (p.pts == bounds[t][j] && !p.independent) || hf_write(h, written[t])) goto done;
            next[t] += p.duration;
            written[t] += p.duration;
            if (next[t] == bounds[t][j+1]) {
                cursor[t] += 2;
                remaining--;
                if (cursor[t] < n) next[t] = bounds[t][j+2];
            }
        }
        if (remaining) goto done;
    }
    if (!hf_finish(h)) rc = 1;
done:
    hf_close(h);
    return rc;
}

int32_t hflow_smart(const char *in, const char *out, const int64_t *ms, size_t n, hflow_CutStats *stats) {
    (void)in; (void)out; (void)ms; (void)n; (void)stats;
    return -2;
}
