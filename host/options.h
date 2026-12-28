/* Command line of badger-window. No SDL, so the network tests can use it too. */
#ifndef BADGER_OPTIONS_H
#define BADGER_OPTIONS_H

#include <stdbool.h>
#include <stdint.h>

#include "net.h"

#define MAX_HOOKS 32

typedef struct hook {
    uint32_t frame;
    int scancode;     /* synthetic key */
    const char *path; /* snapshot */
} hook;

typedef struct options {
    net_config net;
    const char *log_path;
    uint32_t frames;   /* 0: no limit */
    double exit_after; /* seconds, 0: never */
    bool close_at, virtual_gamepad, check_readback;
    uint32_t close_frame, gamepad_frame;
    hook keys[MAX_HOOKS], snapshots[MAX_HOOKS];
    int key_count, snapshot_count;
    int window_w, window_h;
} options;

void options_usage(void);
bool options_parse(int argc, char **argv, options *o); /* explains a mistake on standard error */

#endif
