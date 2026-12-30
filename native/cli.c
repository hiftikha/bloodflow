#include "hflow.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int usage(void) {
    fprintf(stderr, "Usage: bloodflow cut|smart INPUT OUTPUT START_MS END_MS [START_MS END_MS ...]\n"
                    "       bloodflow <ffmpeg arguments>  (pass through unchanged)\n"
                    "       bloodflow turbo <ffturbo arguments>\n");
    return 2;
}

int main(int argc, char **argv) {
    if (argc < 2 || !strcmp(argv[1], "--help")) return usage();
    int smart = !strcmp(argv[1], "smart");
    if (!smart && strcmp(argv[1], "cut")) {
        int turbo = !strcmp(argv[1], "turbo");
        argv += turbo;
        argv[0] = turbo ? "ffturbo" : "ffmpeg";
        execvp(argv[0], argv);
        perror(argv[0]);
        return 127;
    }
    if (argc < 6 || argc % 2) return usage();
    int64_t *ms = calloc(argc - 4, sizeof(*ms));
    if (!ms) return 1;
    for (int i = 4; i < argc; ++i) {
        char *end;
        errno = 0;
        ms[i - 4] = strtoll(argv[i], &end, 10);
        if (errno || end == argv[i] || *end) {
            free(ms);
            return usage();
        }
    }
    hflow_CutStats stats = {0};
    int rc = smart ? hflow_smart(argv[2], argv[3], ms, argc - 4, &stats)
                   : hflow_cut(argv[2], argv[3], ms, argc - 4);
    if (smart && rc == 1) {
        printf("{\"copied\":%lld,\"encoded\":%lld,\"surfaces\":%lld}\n",
               (long long)stats.copied, (long long)stats.encoded, (long long)stats.surfaces);
    }
    free(ms);
    if (rc == 1) return 0;
    if (rc == 0) fprintf(stderr, "Blood runtime error %d\n", blood_last_trap_code());
    else if (smart && rc == -1) fprintf(stderr, "Invalid ranges or no frames selected.\n");
    else if (rc == -1) fprintf(stderr, "Expected ordered, separated ranges on exact IDR and audio packet boundaries.\n");
    else fprintf(stderr, "Unsupported media, existing destination or I/O error.\n");
    return 1;
}
