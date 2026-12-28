/* Unit tests of the pure parser, encoder and fit(). Prints FAIL lines and exits 1, or prints a count. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../fit.h"
#include "../protocol.h"

static int checks, failures;
#define CHECK(name, condition)                                 \
    do {                                                       \
        checks++;                                              \
        if (!(condition)) {                                    \
            failures++;                                        \
            printf("FAIL %s (line %d)\n", (name), __LINE__); \
        }                                                      \
    } while (0)

#define FROM_GAME (1u << BP_FRAME | 1u << BP_BYE)
#define ALL_TYPES (FROM_GAME | 1u << BP_HELLO | 1u << BP_INPUT | 1u << BP_SHOWN)

typedef struct bytes {
    uint8_t *b;
    size_t n;
} bytes;

static bytes frame(uint32_t number, uint16_t w, uint16_t h) {
    bytes m = {NULL, BP_HEADER_SIZE + (size_t)w * h * 4u};
    m.b = malloc(m.n);
    for (size_t i = BP_HEADER_SIZE; i < m.n; i++) m.b[i] = (uint8_t)(i * 7u + number);
    bp_header header = {.type = BP_FRAME, .length = (uint32_t)(m.n - BP_HEADER_SIZE), .frame = number, .width = w,
                        .height = h, .hash = bp_hash_more(bp_hash_start(), m.b + BP_HEADER_SIZE, m.n - BP_HEADER_SIZE)};
    bp_encode_header(&header, m.b);
    return m;
}

/* Feeds in pieces; returns how many messages came out. */
static int feed(bp_parser *p, const uint8_t *b, size_t n, size_t piece) {
    int messages = 0;
    for (size_t at = 0; at < n;) {
        /* an exact copy on the heap lets ASan see any read past the piece */
        size_t k = n - at < piece ? n - at : piece;
        uint8_t *copy = malloc(k);
        memcpy(copy, b + at, k);
        size_t done = 0;
        bp_result r = BP_NEED_MORE;
        while (done < k) {
            size_t used = 0;
            r = bp_feed(p, copy + done, k - done, &used);
            done += used;
            if (r == BP_MESSAGE) messages++;
            if (r == BP_BAD) break;
        }
        free(copy);
        at += k;
        if (r == BP_BAD) break;
    }
    return messages;
}

static void expect_bad(const char *name, const uint8_t *b, size_t n, unsigned accepted, bp_bad want) {
    static const size_t pieces[] = {1, 7, 31, 32, 33, 1u << 20};
    for (size_t i = 0; i < sizeof pieces / sizeof pieces[0]; i++) {
        bp_parser p;
        bp_parser_init(&p, accepted);
        int got = feed(&p, b, n, pieces[i]);
        bp_bad bad = bp_end(&p);
        CHECK(name, got == 0);
        CHECK(name, bad == want);
        size_t used = 99;
        if (bad != BP_OK && bad != BP_CUT_OFF) { /* stays closed */
            CHECK(name, bp_feed(&p, b, n, &used) == BP_BAD && used == 0);
        }
        bp_parser_free(&p);
    }
}

static void put(uint8_t *b, size_t at, uint32_t v, size_t width) {
    for (size_t i = 0; i < width; i++) b[at + i] = (uint8_t)(v >> (8 * i));
}

static void test_bad_headers(void) {
    static const struct {
        const char *name;
        size_t at;
        uint32_t value;
        size_t width;
        bp_bad want;
    } cases[] = {
        {"magic", 0, 'X', 1, BP_BAD_MAGIC},
        {"magic last byte", 3, 'r', 1, BP_BAD_MAGIC},
        {"version 0", 4, 0, 2, BP_BAD_VERSION},
        {"version 2", 4, 2, 2, BP_BAD_VERSION},
        {"version high byte", 5, 1, 1, BP_BAD_VERSION},
        {"type 0", 6, 0, 2, BP_BAD_TYPE},
        {"type 6", 6, 6, 2, BP_BAD_TYPE},
        {"type max", 6, 0xffff, 2, BP_BAD_TYPE},
        {"length 0", 8, 0, 4, BP_BAD_LENGTH},
        {"length one less", 8, 6 * 4 * 4 - 1, 4, BP_BAD_LENGTH},
        {"length one more", 8, 6 * 4 * 4 + 1, 4, BP_BAD_LENGTH},
        {"length max", 8, UINT32_MAX, 4, BP_BAD_LENGTH},
        {"width 0", 16, 0, 2, BP_BAD_SIZE},
        {"width too big", 16, 4097, 2, BP_BAD_SIZE},
        {"width max", 16, 0xffff, 2, BP_BAD_SIZE},
        {"height 0", 18, 0, 2, BP_BAD_SIZE},
        {"height too big", 18, 4097, 2, BP_BAD_SIZE},
        {"width other", 16, 5, 2, BP_BAD_LENGTH},
        {"reserved", 28, 1, 4, BP_BAD_RESERVED},
        {"reserved top bit", 31, 0x80, 1, BP_BAD_RESERVED},
        {"hash first byte", 20, 0, 0, BP_BAD_HASH}, /* flipped below */
        {"hash last byte", 27, 0, 0, BP_BAD_HASH},
        {"payload first byte", 32, 0, 0, BP_BAD_HASH},
        {"payload last byte", 32 + 6 * 4 * 4 - 1, 0, 0, BP_BAD_HASH},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        bytes m = frame(3, 6, 4);
        if (cases[i].width == 0) m.b[cases[i].at] ^= 1;
        put(m.b, cases[i].at, cases[i].value, cases[i].width);
        expect_bad(cases[i].name, m.b, m.n, FROM_GAME, cases[i].want);
        free(m.b);
    }
}

static void test_bad_small(void) {
    uint8_t m[BP_MAX_SMALL];
    const uint8_t code[BP_CODE_SIZE] = {1, 2, 3};
    size_t n = bp_encode_bye(m);
    put(m, 12, 1, 4);
    expect_bad("bye with frame number", m, n, FROM_GAME, BP_BAD_FRAME_NUMBER);
    bp_encode_bye(m);
    put(m, 8, 1, 4);
    expect_bad("bye with length", m, n, FROM_GAME, BP_BAD_LENGTH);
    bp_encode_bye(m);
    put(m, 16, 1, 2);
    expect_bad("bye with width", m, n, FROM_GAME, BP_BAD_SIZE);
    bp_encode_bye(m);
    m[20] ^= 1;
    expect_bad("bye with wrong hash", m, n, FROM_GAME, BP_BAD_HASH);
    n = bp_encode_hello(code, m);
    expect_bad("hello from the game", m, n, FROM_GAME, BP_BAD_DIRECTION);
    n = bp_encode_shown(1, m);
    expect_bad("shown from the game", m, n, FROM_GAME, BP_BAD_DIRECTION);
    n = bp_encode_input(1, BP_KEY, 4, 1, 0, m);
    expect_bad("input from the game", m, n, FROM_GAME, BP_BAD_DIRECTION);
}

static void test_cut(void) {
    bytes m = frame(9, 5, 3);
    for (size_t n = 1; n < m.n; n++) expect_bad("cut off", m.b, n, FROM_GAME, BP_CUT_OFF);
    expect_bad("nothing at all", m.b, 0, FROM_GAME, BP_OK);
    free(m.b);
}

static void test_splits(void) {
    bytes a = frame(0, 8, 5), b = frame(1, 3, 9);
    uint8_t bye[BP_MAX_SMALL];
    size_t bye_n = bp_encode_bye(bye), n = a.n + b.n + bye_n;
    uint8_t *all = malloc(n);
    memcpy(all, a.b, a.n);
    memcpy(all + a.n, b.b, b.n);
    memcpy(all + a.n + b.n, bye, bye_n);
    for (size_t piece = 1; piece <= n; piece++) {
        bp_parser p;
        bp_parser_init(&p, FROM_GAME);
        CHECK("any split", feed(&p, all, n, piece) == 3);
        CHECK("any split ends clean", bp_end(&p) == BP_OK);
        bp_parser_free(&p);
    }
    bp_parser p;
    size_t used = 0;
    bp_parser_init(&p, FROM_GAME);
    CHECK("first message", bp_feed(&p, all, n, &used) == BP_MESSAGE && used == a.n);
    CHECK("payload", memcmp(p.payload, a.b + BP_HEADER_SIZE, a.n - BP_HEADER_SIZE) == 0);
    CHECK("header", p.header.frame == 0 && p.header.width == 8 && p.header.height == 5);
    all[a.n] = 'X';
    CHECK("good then bad", bp_feed(&p, all + used, n - used, &used) == BP_BAD && p.bad == BP_BAD_MAGIC);
    bp_parser_reset(&p);
    CHECK("works after reset", feed(&p, b.b, b.n, 11) == 1);
    bp_parser_free(&p);
    free(all);
    free(a.b);
    free(b.b);
}

static void test_largest(void) {
    bytes m = frame(UINT32_MAX, 4096, 4096);
    CHECK("largest length", m.n == BP_HEADER_SIZE + (size_t)BP_MAX_PAYLOAD);
    bp_parser p;
    bp_parser_init(&p, FROM_GAME);
    CHECK("largest frame", feed(&p, m.b, m.n, 1u << 18) == 1 && p.header.frame == UINT32_MAX);
    bp_parser_free(&p);
    free(m.b);
}

static void test_encoders(void) {
    uint8_t m[BP_MAX_SMALL];
    bp_header h;
    const uint8_t code[BP_CODE_SIZE] = {0xaa, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 0xff};
    bp_parser p;
    bp_parser_init(&p, ALL_TYPES);
    CHECK("hello", feed(&p, m, bp_encode_hello(code, m), 5) == 1 && memcmp(p.payload, code, 16) == 0);
    CHECK("shown", feed(&p, m, bp_encode_shown(UINT32_MAX, m), 5) == 1 && p.header.frame == UINT32_MAX);
    CHECK("input", feed(&p, m, bp_encode_input(77, BP_AXIS, 3, -2, 258, m), 5) == 1 && p.header.frame == 77);
    static const uint8_t want[16] = {3, 0, 3, 0, 0xfe, 0xff, 0xff, 0xff, 2, 1, 0, 0, 0, 0, 0, 0};
    CHECK("input bytes", memcmp(p.payload, want, 16) == 0);
    CHECK("bye", feed(&p, m, bp_encode_bye(m), 5) == 1 && p.header.type == BP_BYE);
    bp_parser_free(&p);
    static const uint8_t empty_hash[8] = {0x25, 0x23, 0x22, 0x84, 0xe4, 0x9c, 0xf2, 0xcb};
    CHECK("hash of nothing, little-endian", memcmp(m + 20, empty_hash, 8) == 0);
    /* published FNV-1a test value for "foobar" */
    uint64_t foobar = UINT64_C(0x8594) << 48 | UINT64_C(0x4171) << 32 | UINT64_C(0xf739) << 16 | UINT64_C(0x67e8);
    CHECK("hash of foobar", bp_hash_more(bp_hash_start(), (const uint8_t *)"foobar", 6) == foobar);
    CHECK("decode header", bp_decode_header(m, &h) == BP_OK && h.type == BP_BYE);
}

static bool same(fit_rect r, int x, int y, int w, int h, int scale) {
    return r.x == x && r.y == y && r.w == w && r.h == h && r.scale == scale;
}

static void test_fit(void) {
    CHECK("exact 4x", same(fit(2560, 1440, 640, 360), 0, 0, 2560, 1440, 4));
    CHECK("bars at the sides", same(fit(3000, 1440, 640, 360), 220, 0, 2560, 1440, 4));
    CHECK("bars all round", same(fit(2559, 1500, 640, 360), 319, 210, 1920, 1080, 3));
    CHECK("too small", same(fit(320, 1000, 640, 360), 0, 410, 320, 180, 0));
    CHECK("no window", fit(0, 0, 640, 360).w == 0);
    for (int w = 1; w < 60; w++) {
        for (int h = 1; h < 60; h++) {
            fit_rect r = fit(w, h, 16, 9);
            CHECK("inside", r.x >= 0 && r.y >= 0 && r.w > 0 && r.h > 0 && r.x + r.w <= w && r.y + r.h <= h);
        }
    }
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    test_encoders();
    test_fit();
    test_splits();
    test_cut();
    test_bad_small();
    test_largest();
    test_bad_headers();
    printf("%s: %d checks, %d failures\n", failures == 0 ? "ok" : "FAILED", checks, failures);
    return failures == 0 ? 0 : 1;
}
