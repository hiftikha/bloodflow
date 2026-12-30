#pragma once
#include <strings.h>

static int codec_usage(int encode, int result) {
    FILE *out = result ? stderr : stdout;
    if (encode)
        fprintf(out,
            "Usage: bloodflow encode INPUT OUTPUT.mp4 [--codec h264|hevc] [--video-only]\n"
            "       [--crf 0..51 | --bitrate 6M] [--preset veryfast|ultrafast|fast|medium|slow]\n"
            "       [--hardware]  Use Apple VideoToolbox with a target bitrate.\n"
            "The default is software H.264, veryfast, CRF 20. Use - for Y4M input.\n");
    else
        fprintf(out,
            "Usage: bloodflow decode INPUT [OUTPUT.y4m | OUTPUT.yuv | -] [--format y4m|raw] [--hardware]\n"
            "Without OUTPUT, decode and check all video frames. Use - for Y4M on stdout.\n"
            "Y4M contains a frame rate. Raw output is packed planar yuv420p without a header.\n");
    return result;
}

static int64_t parse_rate(const char *text, int suffix) {
    if (*text < '0' || *text > '9') return -1;
    char *end;
    errno = 0;
    long long value = strtoll(text, &end, 10);
    if (errno || value < 0 || value > 1000000000) return -1;
    if (!*end) return value;
    if (suffix && !strcasecmp(end, "k")) return value * 1000;
    if (suffix && !strcasecmp(end, "m")) return value * 1000000;
    return -1;
}

static int codec_command(int argc, char **argv, int encode) {
    const char *input = NULL, *output = NULL;
    hflow_EncodeOptions o = {.crf = -1};
    int format = 0, preset_set = 0, literal = 0;
    for (int i = 2; i < argc; ++i) {
        const char *arg = argv[i];
        if (!literal && !strcmp(arg, "--help")) return codec_usage(encode, 0);
        if (!literal && !strcmp(arg, "--")) {
            literal = 1;
        } else if (literal || arg[0] != '-' || !arg[1]) {
            if (!input) input = arg;
            else if (!output) output = arg;
            else return codec_usage(encode, 2);
        } else if (encode && !strcmp(arg, "--video-only")) {
            o.video_only = 1;
        } else if (!strcmp(arg, "--hardware")) {
            o.hardware = 1;
        } else {
            if (++i == argc) return codec_usage(encode, 2);
            const char *value = argv[i];
            if (!input && !strcmp(arg, "-i")) {
                input = value;
            } else if (encode && (!strcmp(arg, "--codec") || !strcmp(arg, "-c:v"))) {
                if (!strcmp(value, "h264") || !strcmp(value, "libx264")) o.codec = 0;
                else if (!strcmp(value, "hevc") || !strcmp(value, "libx265")) o.codec = 1;
                else if (!strcmp(value, "h264_videotoolbox")) { o.codec = 0; o.hardware = 1; }
                else if (!strcmp(value, "hevc_videotoolbox")) { o.codec = 1; o.hardware = 1; }
                else return codec_usage(1, 2);
            } else if (encode && (!strcmp(arg, "--crf") || !strcmp(arg, "-crf"))) {
                int64_t n = parse_rate(value, 0);
                if (n < 0 || n > 51) return codec_usage(1, 2);
                o.crf = (int32_t)n;
            } else if (encode && (!strcmp(arg, "--bitrate") || !strcmp(arg, "-b:v"))) {
                o.bitrate = parse_rate(value, 1);
                if (o.bitrate <= 0 || o.bitrate > 1000000000) return codec_usage(1, 2);
            } else if (encode && (!strcmp(arg, "--preset") || !strcmp(arg, "-preset"))) {
                const char *presets[] = {"veryfast", "ultrafast", "fast", "medium", "slow"};
                int n = 0;
                while (n < 5 && strcmp(presets[n], value)) ++n;
                if (n == 5) return codec_usage(1, 2);
                o.preset = n;
                preset_set = 1;
            } else if (!encode && (!strcmp(arg, "--format") || !strcmp(arg, "-f"))) {
                if (!strcmp(value, "y4m") || !strcmp(value, "yuv4mpegpipe")) format = 1;
                else if (!strcmp(value, "raw") || !strcmp(value, "rawvideo")) format = 2;
                else return codec_usage(0, 2);
            } else return codec_usage(encode, 2);
        }
    }
    if (!input || (encode && !output) || (format && !output) ||
        (o.hardware && (preset_set || o.crf >= 0)) || (o.bitrate && o.crf >= 0))
        return codec_usage(encode, 2);
    const char *ext = output ? strrchr(output, '.') : NULL;
    if (encode && (!ext || strcasecmp(ext, ".mp4"))) return codec_usage(1, 2);
    if (!encode && output && !format) {
        if (!strcmp(output, "-") || (ext && !strcasecmp(ext, ".y4m"))) format = 1;
        else if (ext && (!strcasecmp(ext, ".yuv") || !strcasecmp(ext, ".raw"))) format = 2;
        else return codec_usage(0, 2);
    }
    hflow_VideoStats s = {0};
    int rc = encode ? hflow_encode(input, output, &o, &s)
                    : hflow_decode(input, output ? output : "", format, o.hardware, &s);
    if (rc != 1) {
        if (!rc) fprintf(stderr, "Blood runtime error %d\n", blood_last_trap_code());
        else if (rc == -3) fprintf(stderr, "Invalid timestamps or incomplete frame count.\n");
        else fprintf(stderr, "Bloodflow %s failed. Check the media, options and output path.\n", argv[1]);
        return 1;
    }
    const char *codec = o.hardware ? (o.codec ? "hevc_videotoolbox" : "h264_videotoolbox")
                                   : (o.codec ? "libx265" : "libx264");
    FILE *report = output && !strcmp(output, "-") ? stderr : stdout;
    fprintf(report, "{\"decoded\":%lld,\"encoded\":%lld,\"hardware_frames\":%lld,\"width\":%d,\"height\":%d,"
            "\"audio_tracks\":%d,\"subtitle_tracks\":%d,\"output\":\"%s\"}\n",
            (long long)s.decoded, (long long)s.encoded, (long long)s.hardware_frames, s.width, s.height, s.audio_tracks,
            s.subtitle_tracks, encode ? codec : format == 1 ? "y4m" : format == 2 ? "yuv420p" : "check");
    return 0;
}
