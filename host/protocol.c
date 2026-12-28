#include "protocol.h"

#include <stdlib.h>
#include <string.h>

static uint16_t get16(const uint8_t *b) { return (uint16_t)(b[0] | (unsigned)b[1] << 8); }
static uint32_t get32(const uint8_t *b) { return (uint32_t)get16(b) | (uint32_t)get16(b + 2) << 16; }
static uint64_t get64(const uint8_t *b) { return (uint64_t)get32(b) | (uint64_t)get32(b + 4) << 32; }

static void put16(uint8_t *b, uint16_t v) {
    b[0] = (uint8_t)(v & 0xffu);
    b[1] = (uint8_t)(v >> 8);
}
static void put32(uint8_t *b, uint32_t v) {
    put16(b, (uint16_t)(v & 0xffffu));
    put16(b + 2, (uint16_t)(v >> 16));
}
static void put64(uint8_t *b, uint64_t v) {
    put32(b, (uint32_t)(v & UINT32_MAX));
    put32(b + 4, (uint32_t)(v >> 32));
}

const char *bp_bad_name(bp_bad bad) {
    switch (bad) {
    case BP_OK: return "ok";
    case BP_BAD_MAGIC: return "bad_magic";
    case BP_BAD_VERSION: return "bad_version";
    case BP_BAD_TYPE: return "bad_type";
    case BP_BAD_DIRECTION: return "bad_direction";
    case BP_BAD_SIZE: return "bad_size";
    case BP_BAD_LENGTH: return "bad_length";
    case BP_BAD_FRAME_NUMBER: return "bad_frame_number";
    case BP_BAD_RESERVED: return "bad_reserved";
    case BP_BAD_HASH: return "bad_hash";
    case BP_CUT_OFF: return "cut_off";
    case BP_NO_MEMORY: return "no_memory";
    }
    return "unknown";
}

/* FNV-1a, 64 bits. The constants are built from 16-bit parts to keep digit runs short. */
uint64_t bp_hash_start(void) {
    return UINT64_C(0xcbf2) << 48 | UINT64_C(0x9ce4) << 32 | UINT64_C(0x8422) << 16 | UINT64_C(0x2325);
}

uint64_t bp_hash_more(uint64_t hash, const uint8_t *bytes, size_t count) {
    const uint64_t prime = UINT64_C(1) << 40 | UINT64_C(0x1b3);
    for (size_t i = 0; i < count; i++) {
        hash = (hash ^ bytes[i]) * prime;
    }
    return hash;
}

static uint32_t length_for(const bp_header *h) {
    switch (h->type) {
    case BP_HELLO: return BP_CODE_SIZE;
    case BP_FRAME: return (uint32_t)h->width * h->height * 4u; /* at most BP_MAX_PAYLOAD: sides are checked first */
    case BP_INPUT: return BP_INPUT_SIZE;
    default: return 0;
    }
}

bp_bad bp_decode_header(const uint8_t in[BP_HEADER_SIZE], bp_header *out) {
    if (memcmp(in, "BDGR", 4) != 0) return BP_BAD_MAGIC;
    if (get16(in + 4) != 1) return BP_BAD_VERSION;
    bp_header h = {
        .type = get16(in + 6),
        .length = get32(in + 8),
        .frame = get32(in + 12),
        .width = get16(in + 16),
        .height = get16(in + 18),
        .hash = get64(in + 20),
    };
    if (h.type < BP_HELLO || h.type > BP_BYE) return BP_BAD_TYPE;
    if (h.type == BP_FRAME) {
        if (h.width < 1 || h.width > BP_MAX_SIDE || h.height < 1 || h.height > BP_MAX_SIDE) return BP_BAD_SIZE;
    } else if (h.width != 0 || h.height != 0) {
        return BP_BAD_SIZE;
    }
    if (h.length != length_for(&h)) return BP_BAD_LENGTH; /* CHECK length: removed by a negative control */
    if ((h.type == BP_HELLO || h.type == BP_BYE) && h.frame != 0) return BP_BAD_FRAME_NUMBER;
    if (get32(in + 28) != 0) return BP_BAD_RESERVED;
    *out = h;
    return BP_OK;
}

void bp_encode_header(const bp_header *in, uint8_t out[BP_HEADER_SIZE]) {
    memcpy(out, "BDGR", 4);
    put16(out + 4, 1);
    put16(out + 6, in->type);
    put32(out + 8, in->length);
    put32(out + 12, in->frame);
    put16(out + 16, in->width);
    put16(out + 18, in->height);
    put64(out + 20, in->hash);
    put32(out + 28, 0);
}

static size_t encode_small(uint16_t type, uint32_t frame, const uint8_t *payload, uint32_t length,
                           uint8_t out[BP_MAX_SMALL]) {
    bp_header h = {.type = type, .length = length, .frame = frame, .hash = bp_hash_start()};
    if (length > 0) {
        h.hash = bp_hash_more(h.hash, payload, length);
        memcpy(out + BP_HEADER_SIZE, payload, length);
    }
    bp_encode_header(&h, out);
    return BP_HEADER_SIZE + length;
}

size_t bp_encode_hello(const uint8_t code[BP_CODE_SIZE], uint8_t out[BP_MAX_SMALL]) {
    return encode_small(BP_HELLO, 0, code, BP_CODE_SIZE, out);
}
size_t bp_encode_shown(uint32_t frame, uint8_t out[BP_MAX_SMALL]) {
    return encode_small(BP_SHOWN, frame, NULL, 0, out);
}
size_t bp_encode_bye(uint8_t out[BP_MAX_SMALL]) { return encode_small(BP_BYE, 0, NULL, 0, out); }

size_t bp_encode_input(uint32_t frame, uint16_t kind, uint16_t code, int32_t value, uint32_t sequence,
                       uint8_t out[BP_MAX_SMALL]) {
    uint8_t payload[BP_INPUT_SIZE] = {0};
    put16(payload, kind);
    put16(payload + 2, code);
    put32(payload + 4, (uint32_t)value);
    put32(payload + 8, sequence);
    return encode_small(BP_INPUT, frame, payload, BP_INPUT_SIZE, out);
}

void bp_parser_init(bp_parser *p, unsigned accepted) {
    memset(p, 0, sizeof *p);
    p->accepted = accepted;
}

void bp_parser_reset(bp_parser *p) {
    p->head_have = 0;
    p->payload_have = 0;
    p->bad = BP_OK;
}

void bp_parser_free(bp_parser *p) {
    free(p->payload);
    memset(p, 0, sizeof *p);
}

static bp_result fail(bp_parser *p, bp_bad bad) {
    p->bad = bad;
    return BP_BAD;
}

static bp_bad start_payload(bp_parser *p) {
    bp_bad bad = bp_decode_header(p->head, &p->header);
    if (bad != BP_OK) return bad;
    if ((p->accepted & 1u << p->header.type) == 0) return BP_BAD_DIRECTION;
    p->payload_have = 0;
    p->hash = bp_hash_start();
    if (p->header.length > p->payload_capacity) {
        free(p->payload);
        p->payload = malloc(p->header.length);
        p->payload_capacity = p->payload == NULL ? 0 : p->header.length;
        if (p->payload == NULL) return BP_NO_MEMORY;
    }
    return BP_OK;
}

bp_result bp_feed(bp_parser *p, const uint8_t *bytes, size_t count, size_t *used) {
    size_t at = 0;
    *used = 0;
    if (p->bad != BP_OK) return BP_BAD;
    if (p->head_have < BP_HEADER_SIZE) {
        size_t take = BP_HEADER_SIZE - p->head_have;
        if (take > count) take = count;
        if (take > 0) memcpy(p->head + p->head_have, bytes, take);
        p->head_have += take;
        at = take;
        *used = at;
        if (p->head_have < BP_HEADER_SIZE) return BP_NEED_MORE;
        bp_bad bad = start_payload(p);
        if (bad != BP_OK) return fail(p, bad);
    }
    size_t take = p->header.length - p->payload_have;
    if (take > count - at) take = count - at;
    if (take > 0) {
        memcpy(p->payload + p->payload_have, bytes + at, take);
        p->hash = bp_hash_more(p->hash, bytes + at, take);
        p->payload_have += take;
    }
    *used = at + take;
    if (p->payload_have < p->header.length) return BP_NEED_MORE;
    if (p->hash != p->header.hash) return fail(p, BP_BAD_HASH); /* CHECK hash: removed by a negative control */
    p->head_have = 0;
    return BP_MESSAGE;
}

bp_bad bp_end(const bp_parser *p) {
    if (p->bad != BP_OK) return p->bad;
    return p->head_have == 0 ? BP_OK : BP_CUT_OFF;
}
