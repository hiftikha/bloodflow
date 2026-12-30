// Compile with the Homebrew include directory and link against libhflow.
#include <inttypes.h>
#include <stdio.h>
#include "hflow.h"

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "Usage: codec INPUT OUTPUT.mp4\n");
        return 2;
    }
    hflow_EncodeOptions options = {.crf = 18};
    hflow_VideoStats written = {0}, read = {0};
    if (hflow_encode(argv[1], argv[2], &options, &written) != 1) return 1;
    // Mode 0 checks all frames without exporting a pixel file.
    if (hflow_decode(argv[2], "", 0, 0, &read) != 1) return 1;
    if (written.encoded != read.decoded) return 1;
    printf("Verified %" PRId64 " frames.\n", read.decoded);
    return 0;
}
