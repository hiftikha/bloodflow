#include "hflow.h"
#include <errno.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifndef HF_CONTROL
#include "codec_cli.h"
#endif

static int usage(void) {
    fprintf(stderr, "Usage: bloodflow encode INPUT OUTPUT.mp4 [--codec h264|hevc] [--hardware]\n"
                    "       bloodflow decode INPUT [OUTPUT.y4m | OUTPUT.yuv | -] [--hardware]\n"
                    "       bloodflow encode|decode --help\n"
                    "       bloodflow --version\n"
                    "       bloodflow trim|cut|smart INPUT OUTPUT START_MS END_MS [START_MS END_MS ...]\n"
                    "       bloodflow trim INPUT OUTPUT --from MM:SS --to MM:SS\n"
                    "       bloodflow split INPUT DIRECTORY START_MS END_MS [...]\n"
                    "       bloodflow split INPUT DIRECTORY --every SECONDS\n"
                    "       bloodflow revise INPUT  (read tab-separated edits on stdin)\n"
                    "       bloodflow silence INPUT OUTPUT [--preview] [--noise -35] [--minimum 0.6] [--pad 0.12]\n"
                    "       bloodflow <ffmpeg arguments>  (pass through unchanged)\n"
                    "       bloodflow turbo <ffturbo arguments>\n"
                    "trim tries packet copy, then smart editing, then an FFmpeg transcode.\n"
                    "Use cut to require exact packet copies or smart to require native editing.\n");
    return 2;
}

// Resolve companions beside the executable, including Homebrew symlinks.
static int companion(const char *name, char **argv) {
    char buf[PATH_MAX], path[PATH_MAX];
    uint32_t size = sizeof(buf);
    if (_NSGetExecutablePath(buf, &size) || !realpath(buf, path)) return 1;
    char *leaf = strrchr(path, '/') + 1;
    if (strlen(name) >= sizeof(path) - (size_t)(leaf - path)) return 1;
    strcpy(leaf, name);
    argv[0] = path;
    execv(path, argv);
    perror(path);
    return 127;
}

int main(int argc, char **argv) {
    if (argc < 2) return usage();
    if (!strcmp(argv[1], "--help")) { usage(); return 0; }
#ifndef HF_CONTROL
    if (!strcmp(argv[1], "--version")) { puts("bloodflow " BLOODFLOW_VERSION); return 0; }
    if (!strcmp(argv[1], "encode") || !strcmp(argv[1], "decode"))
        return codec_command(argc, argv, !strcmp(argv[1], "encode"));
#endif
    if (!strcmp(argv[1], "split") && argc > 4 && !strcmp(argv[4], "--every"))
        return companion("bloodflow.py", argv);
    if (!strcmp(argv[1], "split") || !strcmp(argv[1], "revise"))
        return companion("bloodflow-session", argv);
    if (!strcmp(argv[1], "silence") ||
        (!strcmp(argv[1], "trim") && argc > 4 && !strcmp(argv[4], "--from")))
        return companion("bloodflow.py", argv);
    int smart = !strcmp(argv[1], "smart"), automatic = !strcmp(argv[1], "trim");
    if (!smart && !automatic && strcmp(argv[1], "cut")) {
        int turbo = !strcmp(argv[1], "turbo");
        argv += turbo;
        argv[0] = turbo ? "ffturbo" : "ffmpeg";
        execvp(argv[0], argv);
        perror(argv[0]);
        return 127;
    }
    if (argc < 6 || argc % 2) return usage();
    struct stat st;
    if (!lstat(argv[3], &st) || errno != ENOENT) {
        fprintf(stderr, "Choose a new, writable output path: %s\n", argv[3]);
        return 1;
    }
    if (stat(argv[2], &st) || !S_ISREG(st.st_mode)) {
        fprintf(stderr, "Expected a local media file: %s\n", argv[2]);
        return 1;
    }
    int64_t *ms = calloc(argc - 4, sizeof(*ms));
    if (!ms) return 1;
    for (int i = 4; i < argc; ++i) {
        char *end;
        errno = 0;
        ms[i - 4] = strtoll(argv[i], &end, 10);
        if (errno || end == argv[i] || *end || ms[i-4] < 0 || ms[i-4] > INT32_MAX ||
            (i > 4 && ms[i-4] <= ms[i-5])) {
            free(ms);
            fprintf(stderr, "Expected increasing millisecond bounds in [0, 2147483647].\n");
            return 1;
        }
    }
    hflow_CutStats stats = {0};
    int rc = smart ? -1 : hflow_cut(argv[2], argv[3], ms, argc - 4);
    if (smart || (automatic && rc < 0)) {
        smart = 1;
        rc = hflow_smart(argv[2], argv[3], ms, argc - 4, &stats);
    }
    free(ms);
    if (automatic && rc == -2) {
        argv[1] = "fallback";
        return companion("bloodflow.py", argv);
    }
    if (rc == 1) {
        if (smart) printf("{%s\"copied\":%lld,\"encoded\":%lld,\"surfaces\":%lld}\n",
                          automatic ? "\"engine\":\"smart\"," : "",
                          (long long)stats.copied, (long long)stats.encoded, (long long)stats.surfaces);
        else if (automatic) puts("{\"engine\":\"copy\"}");
        return 0;
    }
    if (rc == 0) fprintf(stderr, "Blood runtime error %d\n", blood_last_trap_code());
    else if (smart && rc == -1) fprintf(stderr, "Invalid ranges or no frames selected.\n");
    else if (rc == -1) fprintf(stderr, "Expected ordered, separated ranges on exact IDR and audio packet boundaries. Try trim.\n");
    else fprintf(stderr, "Native edit failed. Check H.264, constant frame rate, closed GOPs, AAC, mov_text and output permissions.\n");
    return 1;
}
