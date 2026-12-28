/* Quick fuzz loop: fuzz_protocol SECONDS [SEED]. Builds streams of good messages, damages them, and feeds
 * each one twice, in random pieces and at once. Both runs must agree, and every message that comes out must
 * pass a second, separately written check of the raw bytes. Meant to run under ASan and UBSan. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../protocol.h"

static uint64_t state;
static uint32_t rnd(uint32_t below) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (uint32_t)(state >> 32) % below;
}

static void stop(const char *why) {
    printf("FAIL fuzz: %s\n", why);
    exit(1);
}

static uint64_t le(const uint8_t *b, int n) {
    uint64_t v = 0;
    while (n-- > 0) v = v * 256u + b[n];
    return v;
}

/* The rules of PROTOCOL.md on raw bytes: size of the good message at b, or 0. */
static size_t reference(const uint8_t *b, size_t n) {
    if (n < 32 || b[0] != 'B' || b[1] != 'D' || b[2] != 'G' || b[3] != 'R' || le(b + 4, 2) != 1) return 0;
    uint64_t type = le(b + 6, 2), length = le(b + 8, 4), number = le(b + 12, 4), w = le(b + 16, 2), h = le(b + 18, 2);
    if (le(b + 28, 4) != 0) return 0;
    if (type == 2) {
        if (w == 0 || h == 0 || w > 4096 || h > 4096 || length != w * h * 4) return 0;
    } else if (type == 5) {
        if (w != 0 || h != 0 || length != 0 || number != 0) return 0;
    } else {
        return 0; /* never sent by the game */
    }
    if (n - 32 < length) return 0;
    uint64_t hash = bp_hash_more(bp_hash_start(), b + 32, (size_t)length);
    return hash == le(b + 20, 8) ? (size_t)(32 + length) : 0;
}

#define ROOM 20000u

static size_t good_message(uint8_t *b) {
    if (rnd(6) == 0) return bp_encode_bye(b);
    bp_header h = {.type = BP_FRAME, .frame = rnd(1000), .width = (uint16_t)(1 + rnd(12)), .height = (uint16_t)(1 + rnd(12))};
    h.length = (uint32_t)h.width * h.height * 4u;
    for (uint32_t i = 0; i < h.length; i++) b[32 + i] = (uint8_t)rnd(256);
    h.hash = bp_hash_more(bp_hash_start(), b + 32, h.length);
    bp_encode_header(&h, b);
    return 32 + h.length;
}

typedef struct result {
    size_t messages, bytes;
    bp_bad bad;
} result;

static result run(const uint8_t *b, size_t n, int split) {
    bp_parser p;
    bp_parser_init(&p, 1u << BP_FRAME | 1u << BP_BYE);
    result r = {0, 0, BP_OK};
    size_t at = 0;
    while (at < n && p.bad == BP_OK) {
        size_t k = split ? 1 + rnd(rnd(4) == 0 ? 400 : 8) : n;
        if (k > n - at) k = n - at;
        uint8_t *piece = malloc(k); /* exact size, so ASan sees any read past it */
        memcpy(piece, b + at, k);
        size_t done = 0;
        while (done < k) {
            size_t used = 0;
            bp_result got = bp_feed(&p, piece + done, k - done, &used);
            if (used > k - done) stop("used more than it was given");
            done += used;
            if (got == BP_BAD) break;
            if (got == BP_NEED_MORE && done != k) stop("stopped early");
            if (got == BP_MESSAGE) {
                size_t size = reference(b + r.bytes, n - r.bytes);
                if (size == 0) stop("accepted a message the reference rejects");
                if (r.bytes + size != at + done) stop("message ends in the wrong place");
                if (size > 32 && memcmp(p.payload, b + r.bytes + 32, size - 32) != 0) stop("payload differs");
                r.bytes += size;
                r.messages++;
            }
        }
        free(piece);
        at += k;
    }
    r.bad = bp_end(&p);
    if (reference(b + r.bytes, n - r.bytes) != 0) stop("missed a message the reference accepts");
    bp_parser_free(&p);
    return r;
}

int main(int argc, char **argv) {
    double seconds = argc > 1 ? atof(argv[1]) : 30;
    state = argc > 2 ? strtoull(argv[2], NULL, 10) : 12345;
    static uint8_t b[ROOM];
    unsigned long rounds = 0, messages = 0, clean = 0, reasons[16] = {0};
    time_t end = time(NULL) + (time_t)seconds;
    while (time(NULL) < end) {
        for (int batch = 0; batch < 200; batch++) {
            size_t n = 0;
            for (uint32_t i = 1 + rnd(5); i > 0; i--) n += good_message(b + n);
            for (uint32_t i = rnd(4); i > 0; i--) {
                size_t at = rnd((uint32_t)n);
                if (rnd(2) == 0) at -= at % 4 < n ? at % 4 : 0;
                switch (rnd(6)) {
                case 0: b[at] ^= (uint8_t)(1u << rnd(8)); break;
                case 1: b[at] = (uint8_t)rnd(256); break;
                case 2: b[rnd(n < 32 ? (uint32_t)n : 32)] = (uint8_t)(rnd(2) == 0 ? 0xff : rnd(8)); break;
                case 3: n = at + 1; break; /* cut */
                case 4: /* drop some bytes */
                    memmove(b + at, b + at + (n - at) / 2, n - at - (n - at) / 2);
                    n -= (n - at) / 2;
                    break;
                default: /* repeat some bytes */
                    if (n + 40 < ROOM && at + 40 < n) {
                        memmove(b + at + 40, b + at, n - at);
                        n += 40;
                    }
                }
            }
            result whole = run(b, n, 0), pieces = run(b, n, 1);
            if (whole.messages != pieces.messages || whole.bytes != pieces.bytes || whole.bad != pieces.bad) {
                stop("the split changed the result");
            }
            rounds++;
            messages += whole.messages;
            clean += whole.bad == BP_OK;
            reasons[whole.bad]++;
        }
    }
    printf("ok: fuzz %.0f s, %lu thousand streams, %lu thousand messages accepted, %lu thousand streams clean\n", seconds,
           rounds / 1000, messages / 1000, clean / 1000);
    for (int i = 1; i <= BP_NO_MEMORY; i++) printf("  %s %lu\n", bp_bad_name((bp_bad)i), reasons[i]);
    return 0;
}
