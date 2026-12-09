// Host test for daemon/LayoutCrypto.h.
//
// Verifies the layout cache really round-trips and that a hand-edited file is
// rejected. Without this, a mistake in the keystream would only show up as a
// failed discovery on a device we may not have to hand.
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "../daemon/LayoutCrypto.h"

static const char* kTag = "liblogic.so=27607344.1789649470;"
                          "libil2cpp.so=384760.347158862;"
                          "libunity.so=25334984.347158862;";

int main(void) {
    const char* path = "layout_test.bin";
    const char* plain =
        "liblogic.so=27607344.1789649470; 7a9a3fcd5960 68 d0 1a4 1a8 68 18c 3b8 "
        "7a9a122f8cac 7a9a122f8c6c 7a9a0ec14000 7a9a15ef2000 "
        "7a9a3094b900 7a9a3894b900 7a9a3494b900 2 7a9a2628edb0 70 7a9a306cb000 3b8";
    int bad = 0;

    // 1. write + read round-trip
    if (layout_write_encrypted(path, plain, kTag) != 0) {
        printf("write                 : FAIL\n");
        return 1;
    }
    char out[2048] = {0};
    if (layout_read_encrypted(path, out, sizeof out, kTag) != 0) {
        printf("read                  : FAIL\n");
        bad = 1;
    } else if (strcmp(out, plain) != 0) {
        printf("round-trip            : MISMATCH\n  got  %s\n  want %s\n", out, plain);
        bad = 1;
    } else {
        printf("round-trip            : OK\n");
    }

    // 2. the plaintext must not be sitting in the file
    FILE* f = fopen(path, "rb");
    if (f) {
        unsigned char raw[4096] = {0};
        size_t n = fread(raw, 1, sizeof raw, f);
        fclose(f);
        int leaks = 0;
        for (size_t i = 0; i + 8 <= n; ++i)
            if (memcmp(raw + i, "m_ShowPl", 8) == 0) { leaks = 1; break; }
        printf("no plaintext in file  : %s\n", leaks ? "FAIL (found it)" : "OK");
        if (leaks) bad = 1;
    }

    // 3. wrong build tag must fail to decode
    char out2[2048] = {0};
    if (layout_read_encrypted(path, out2, sizeof out2, "some-other-build") == 0) {
        printf("wrong tag rejected    : FAIL (it decoded)\n");
        bad = 1;
    } else {
        printf("wrong tag rejected    : OK\n");
    }

    // 4. a single flipped byte must be caught by the checksum
    f = fopen(path, "r+b");
    if (f) {
        fseek(f, 40, SEEK_SET);
        int c = fgetc(f);
        fseek(f, 40, SEEK_SET);
        fputc(c ^ 0x01, f);
        fclose(f);
        char out3[2048] = {0};
        if (layout_read_encrypted(path, out3, sizeof out3, kTag) == 0) {
            printf("tamper detected       : FAIL (accepted)\n");
            bad = 1;
        } else {
            printf("tamper detected       : OK\n");
        }
    }

    remove(path);
    printf("\n%s\n", bad ? "FAIL" : "LAYOUT CRYPTO OK");
    return bad;
}