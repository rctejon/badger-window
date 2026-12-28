/* Window protocol, version 1, as written in ../PROTOCOL.md. Pure: no SDL, no sockets, no clock. */
#ifndef BADGER_PROTOCOL_H
#define BADGER_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BP_HEADER_SIZE 32u
#define BP_CODE_SIZE 16u
#define BP_INPUT_SIZE 16u
#define BP_MAX_SIDE 4096u
#define BP_MAX_PAYLOAD (4096u * 4096u * 4u)
#define BP_MAX_SMALL (BP_HEADER_SIZE + 16u) /* the largest message the host sends */

enum bp_type { BP_HELLO = 1, BP_FRAME = 2, BP_INPUT = 3, BP_SHOWN = 4, BP_BYE = 5 };
enum bp_kind { BP_KEY = 1, BP_BUTTON = 2, BP_AXIS = 3, BP_GAMEPAD = 4 };

typedef enum bp_bad {
    BP_OK = 0,
    BP_BAD_MAGIC,
    BP_BAD_VERSION,
    BP_BAD_TYPE,
    BP_BAD_DIRECTION, /* a real type, but one this side never receives */
    BP_BAD_SIZE,      /* width or height */
    BP_BAD_LENGTH,
    BP_BAD_FRAME_NUMBER,
    BP_BAD_RESERVED,
    BP_BAD_HASH,
    BP_CUT_OFF,
    BP_NO_MEMORY
} bp_bad;

typedef struct bp_header {
    uint16_t type;
    uint32_t length;
    uint32_t frame;
    uint16_t width;
    uint16_t height;
    uint64_t hash;
} bp_header;

const char *bp_bad_name(bp_bad bad);

uint64_t bp_hash_start(void);
uint64_t bp_hash_more(uint64_t hash, const uint8_t *bytes, size_t count);

/* Checks every header rule that does not need the payload. */
bp_bad bp_decode_header(const uint8_t in[BP_HEADER_SIZE], bp_header *out);
void bp_encode_header(const bp_header *in, uint8_t out[BP_HEADER_SIZE]);

/* Whole messages the host sends. Each returns the number of bytes written. */
size_t bp_encode_hello(const uint8_t code[BP_CODE_SIZE], uint8_t out[BP_MAX_SMALL]);
size_t bp_encode_shown(uint32_t frame, uint8_t out[BP_MAX_SMALL]);
size_t bp_encode_bye(uint8_t out[BP_MAX_SMALL]);
size_t bp_encode_input(uint32_t frame, uint16_t kind, uint16_t code, int32_t value, uint32_t sequence,
                       uint8_t out[BP_MAX_SMALL]);

/* Collects bytes, in any split, until a whole checked message is there. */
typedef struct bp_parser {
    unsigned accepted; /* bit (1 << type) for every type this side may receive */
    uint8_t head[BP_HEADER_SIZE];
    size_t head_have;
    bp_header header;
    uint8_t *payload;
    size_t payload_capacity;
    size_t payload_have;
    uint64_t hash;
    bp_bad bad; /* once set, nothing more is accepted */
} bp_parser;

typedef enum bp_result { BP_NEED_MORE, BP_MESSAGE, BP_BAD } bp_result;

void bp_parser_init(bp_parser *p, unsigned accepted);
void bp_parser_reset(bp_parser *p); /* new connection; keeps the buffer */
void bp_parser_free(bp_parser *p);

/* Takes bytes up to the end of one message and sets *used. After BP_MESSAGE, p->header and
 * p->payload hold the message until the next call. After BP_BAD, p->bad says why. */
bp_result bp_feed(bp_parser *p, const uint8_t *bytes, size_t count, size_t *used);

/* The other side closed: BP_OK between two messages, BP_CUT_OFF inside one, or the earlier error. */
bp_bad bp_end(const bp_parser *p);

#endif
