// Obfuscated storage for the daemon's layout cache.
//
// The cache used to be written as plain text, so anyone with root could run
//   adb shell cat /data/local/tmp/mlesp_layout3.txt
// and read every field offset straight off the device - no reversing needed.
// That undid the work of hiding those strings in the binary, so the file is now
// stored obfuscated with a per-build keystream.
//
// Threat model, stated plainly: this is OBFUSCATION, not cryptography. The key
// material lives in this binary, so someone who seriously reverses mlrd can
// recover it. What it does buy is that the offsets are no longer handed over by
// a one-line adb command, and hand-edits are detected via the checksum.
// Real secrecy for these offsets means serving them from a licence-checked
// server, which is the later phase.
//
// The tag is passed in rather than computed here so this header stays testable
// off-device (see tools/test_layout_crypto.c).
#ifndef MLESP_LAYOUTCRYPTO_H
#define MLESP_LAYOUTCRYPTO_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define LAYOUT_MAGIC "MLESPv1"

// Mixed into the keystream so the key differs per game build.
static const char MLS_LAYOUT_SECRET[] = "mlesp-layout-v1";

static uint64_t splitmix64(uint64_t* s) {
    uint64_t z = (*s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

static uint64_t layout_key_seed(const char* tag) {
    uint64_t h = 1469598103934665603ull;
    for (const char* p = MLS_LAYOUT_SECRET; *p; ++p) {
        h ^= (unsigned char)*p;
        h *= 1099511628211ull;
    }
    for (const char* p = tag; *p && p < tag + 191; ++p) {
        h ^= (unsigned char)*p;
        h *= 1099511628211ull;
    }
    return h ? h : 0x9E3779B97F4A7C15ull;
}

static void layout_scramble(unsigned char* buf, size_t len, const char* tag,
                            uint64_t salt) {
    uint64_t s = layout_key_seed(tag) ^ (salt * 0xD6E8FEB86659FD93ull);
    size_t i = 0;
    while (i < len) {
        uint64_t k = splitmix64(&s);
        for (int b = 0; b < 8 && i < len; ++b, ++i)
            buf[i] ^= (unsigned char)(k >> (b * 8));
    }
}

static uint64_t layout_tag(const char* tag, const unsigned char* buf, size_t len) {
    uint64_t s = layout_key_seed(tag) ^ 0xA24BAED4963EE407ull;
    for (size_t i = 0; i < len; ++i) {
        s ^= buf[i];
        s *= 1099511628211ull;
    }
    return s;
}

static int layout_write_encrypted(const char* path, const char* text,
                                  const char* tag) {
    size_t len = strlen(text);
    if (len == 0 || len > 64 * 1024) return -1;

    uint64_t salt = splitmix64(&(uint64_t){(uint64_t)len});

    unsigned char* buf = (unsigned char*)malloc(len);
    if (!buf) return -1;
    memcpy(buf, text, len);
    layout_scramble(buf, len, tag, salt);
    uint64_t check = layout_tag(tag, buf, len);

    FILE* f = fopen(path, "wb");
    if (!f) {
        free(buf);
        return -1;
    }
    unsigned char head[8];
    memcpy(head, LAYOUT_MAGIC, 8);
    fwrite(head, 1, 8, f);
    fwrite(&salt, sizeof salt, 1, f);
    fwrite(&len, sizeof len, 1, f);
    fwrite(&check, sizeof check, 1, f);
    fwrite(buf, 1, len, f);
    fclose(f);
    free(buf);
    chmod(path, 0600);
    return 0;
}

static int layout_read_encrypted(const char* path, char* out, size_t cap,
                                 const char* tag) {
    FILE* f = fopen(path, "rb");
    if (!f) return -1;

    unsigned char magic[8];
    uint64_t salt = 0, check = 0, len = 0;
    int bad = 0;

    if (fread(magic, 1, 8, f) != 8 || memcmp(magic, LAYOUT_MAGIC, 8) != 0) bad = 1;
    if (!bad && (fread(&salt, 1, sizeof salt, f) != sizeof salt ||
                 fread(&len, 1, sizeof len, f) != sizeof len ||
                 fread(&check, 1, sizeof check, f) != sizeof check)) bad = 1;
    if (!bad && (len == 0 || len + 1 > cap)) bad = 1;

    unsigned char* buf = NULL;
    if (!bad) {
        buf = (unsigned char*)malloc((size_t)len);
        if (!buf) bad = 1;
        else if (fread(buf, 1, (size_t)len, f) != (size_t)len) bad = 1;
    }
    fclose(f);
    if (bad) {
        free(buf);
        return -1;
    }

    // A mismatched checksum means the file was edited or is corrupt: treat it as
    // absent rather than acting on garbage offsets.
    if (layout_tag(tag, buf, (size_t)len) != check) {
        free(buf);
        return -1;
    }

    layout_scramble(buf, (size_t)len, tag, salt);
    memcpy(out, buf, (size_t)len);
    out[len] = 0;
    free(buf);
    return 0;
}

#endif  // MLESP_LAYOUTCRYPTO_H