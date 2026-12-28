#include "options.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SCANCODE 511 /* SDL_SCANCODE_COUNT - 1; main.c checks it */

void options_usage(void) {
    fputs("usage: badger-window --port N [--host 127.0.0.1] [--code-file PATH] [--log PATH]\n"
          "  --frames N               leave after N shown frames\n"
          "  --exit-after SECONDS     leave after this time (exit code 3 if --frames was not reached)\n"
          "  --window WxH             window size in points (default 1280x720)\n"
          "  --stall-ms N             close a connection whose message stops half way (default 5000)\n"
          "test hooks:\n"
          "  --synthetic-key SCANCODE@FRAME   down at FRAME, a repeat at +1, up at +2\n"
          "  --virtual-gamepad FRAME          connect, press, move and remove an SDL virtual gamepad\n"
          "  --close-at-frame FRAME           ask the window to close\n"
          "  --snapshot PATH@FRAME            save the drawn window as BMP\n"
          "  --check-readback                 read every drawn frame back and compare each pixel\n",
          stderr);
}

static bool parse_number(const char *text, unsigned long max, uint32_t *out) {
    char *end = NULL;
    if (text == NULL || text[0] < '0' || text[0] > '9') return false;
    unsigned long v = strtoul(text, &end, 10);
    if (*end != '\0' || v > max) return false;
    *out = (uint32_t)v;
    return true;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Exactly 32 hex characters, then at most one line end. The code is never printed. */
static bool read_code(const char *path, uint8_t code[BP_CODE_SIZE]) {
    char text[40];
    FILE *f = fopen(path, "rb");
    if (f == NULL) return false;
    size_t n = fread(text, 1, sizeof text, f);
    fclose(f);
    if (n > 0 && text[n - 1] == '\n') n--;
    bool good = n == 2 * BP_CODE_SIZE;
    for (size_t i = 0; good && i < BP_CODE_SIZE; i++) {
        int high = hex_digit(text[2 * i]), low = hex_digit(text[2 * i + 1]);
        good = high >= 0 && low >= 0;
        if (good) code[i] = (uint8_t)(high << 4 | low);
    }
    memset(text, 0, sizeof text);
    return good;
}

/* Splits "LEFT@FRAME" in place at the last '@'. */
static bool split_at(char *text, uint32_t *frame) {
    char *at = text == NULL ? NULL : strrchr(text, '@');
    if (at == NULL || at == text || !parse_number(at + 1, UINT32_MAX, frame)) return false;
    *at = '\0';
    return true;
}

bool options_parse(int argc, char **argv, options *o) {
    uint32_t v = 0;
    memset(o, 0, sizeof *o);
    o->net.host = "127.0.0.1";
    o->net.stall_ms = 5000;
    o->window_w = 1280;
    o->window_h = 720;
    for (int i = 1; i < argc; i++) {
        const char *name = argv[i];
        if (strcmp(name, "--check-readback") == 0) {
            o->check_readback = true;
            continue;
        }
        char *value = i + 1 < argc ? argv[++i] : NULL;
        bool good = value != NULL;
        if (!good) {
        } else if (strcmp(name, "--port") == 0) {
            good = parse_number(value, 65535, &v) && v > 0;
            o->net.port = (uint16_t)v;
        } else if (strcmp(name, "--host") == 0) {
            o->net.host = value;
        } else if (strcmp(name, "--code-file") == 0) {
            good = read_code(value, o->net.code);
        } else if (strcmp(name, "--log") == 0) {
            o->log_path = value;
        } else if (strcmp(name, "--frames") == 0) {
            good = parse_number(value, UINT32_MAX, &o->frames);
        } else if (strcmp(name, "--exit-after") == 0) {
            good = parse_number(value, 86400, &v) && v > 0;
            o->exit_after = v;
        } else if (strcmp(name, "--stall-ms") == 0) {
            good = parse_number(value, 600000, &v) && v > 0;
            o->net.stall_ms = (int)v;
        } else if (strcmp(name, "--window") == 0) {
            char tail = 0;
            good = sscanf(value, "%5dx%5d%c", &o->window_w, &o->window_h, &tail) == 2 && o->window_w > 0 &&
                   o->window_h > 0;
        } else if (strcmp(name, "--close-at-frame") == 0) {
            good = parse_number(value, UINT32_MAX, &o->close_frame);
            o->close_at = true;
        } else if (strcmp(name, "--virtual-gamepad") == 0) {
            good = parse_number(value, UINT32_MAX, &o->gamepad_frame);
            o->virtual_gamepad = true;
        } else if (strcmp(name, "--synthetic-key") == 0) {
            good = o->key_count < MAX_HOOKS && split_at(value, &o->keys[o->key_count].frame) &&
                   parse_number(value, MAX_SCANCODE, &v);
            if (good) o->keys[o->key_count++].scancode = (int)v;
        } else if (strcmp(name, "--snapshot") == 0) {
            good = o->snapshot_count < MAX_HOOKS && split_at(value, &o->snapshots[o->snapshot_count].frame);
            if (good) o->snapshots[o->snapshot_count++].path = value;
        } else {
            good = false;
        }
        if (!good) {
            fprintf(stderr, "badger-window: bad option or value: %s\n", name);
            return false;
        }
    }
    if (o->net.port == 0) fputs("badger-window: --port is needed\n", stderr);
    return o->net.port != 0;
}
