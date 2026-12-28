/* The connection to the game, on its own thread. No SDL. */
#ifndef BADGER_NET_H
#define BADGER_NET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "protocol.h"

typedef struct net net;

typedef struct net_config {
    const char *host;
    uint16_t port;
    uint8_t code[BP_CODE_SIZE];
    int stall_ms;           /* a message that stops half way for this long closes the connection */
    void (*wake)(void *);   /* called on the network thread when a frame is ready */
    void *wake_arg;
} net_config;

/* Start with all zeros. net_take_frame swaps buffers, so nothing is copied. */
typedef struct net_frame {
    uint8_t *pixels;
    size_t capacity;
    uint32_t connection; /* from 1 */
    uint32_t number;
    uint16_t width, height;
    uint64_t hash;
} net_frame;

net *net_start(const net_config *config);
bool net_take_frame(net *n, net_frame *frame);
void net_frame_shown(net *n, uint32_t connection, uint32_t number); /* sends SHOWN */
void net_frame_failed(net *n, uint32_t connection);                 /* could not be shown: closes */
/* Sends INPUT with the next sequence number. Dropped (and logged) if `connection` is not the live one. */
void net_send_input(net *n, uint32_t connection, uint32_t frame, uint16_t kind, uint16_t code, int32_t value);
void net_stop(net *n); /* sends BYE, waits a moment for it to leave, ends the thread */

#endif
