/* badger-window: shows the frames of one game and sends keys and the first gamepad back.
 * The main thread owns the window and never waits for the network; net.c owns the socket. */
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fit.h"
#include "log.h"
#include "net.h"
#include "options.h"

#define HISTORY 8

_Static_assert(SDL_SCANCODE_COUNT == 512, "options.c allows scancodes up to 511");

typedef struct shown {
    uint32_t connection, number;
    Uint64 at_ns;
} shown;

typedef struct app {
    options opt;
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture;
    int texture_w, texture_h;
    net *net;
    net_frame frame;       /* pixels of the frame in the texture */
    shown history[HISTORY]; /* newest first */
    uint32_t shown_count;
    SDL_Gamepad *gamepad;
    SDL_JoystickID gamepad_id;
    Sint16 axis_sent[SDL_GAMEPAD_AXIS_COUNT]; /* since the game last heard "connected" */
    SDL_JoystickID virtual_id;
    SDL_Joystick *virtual_stick;
    Uint32 wake_event;
    SDL_ThreadID main_thread;
    bool running;
    int exit_code;
} app;

/* ---- input ---- */

/* The frame that was on screen when an event happened, not when we got round to reading it. */
static shown frame_at(const app *a, Uint64 when_ns) {
    int i = 0;
    while (i + 1 < HISTORY && a->history[i].at_ns > when_ns &&
           a->history[i + 1].connection == a->history[0].connection) {
        i++;
    }
    return a->history[i];
}

static void send_input(app *a, Uint64 when_ns, uint16_t kind, uint16_t code, int32_t value) {
    shown s = frame_at(a, when_ns);
    net_send_input(a->net, s.connection, s.number, kind, code, value);
}

/* From here on the game takes every axis as 0. */
static void send_connected(app *a, Uint64 when_ns) {
    SDL_zeroa(a->axis_sent);
    send_input(a, when_ns, BP_GAMEPAD, 0, 1);
}

static void open_first_gamepad(app *a, Uint64 when_ns) {
    int count = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&count);
    for (int i = 0; ids != NULL && i < count && a->gamepad == NULL; i++) {
        a->gamepad = SDL_OpenGamepad(ids[i]);
        if (a->gamepad != NULL) a->gamepad_id = ids[i];
    }
    SDL_free(ids);
    if (a->gamepad != NULL) send_connected(a, when_ns);
}

static void push_key(app *a, int scancode, bool down, bool repeat) {
    SDL_Event e;
    SDL_zero(e);
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.timestamp = SDL_GetTicksNS();
    e.key.windowID = SDL_GetWindowID(a->window);
    e.key.scancode = (SDL_Scancode)scancode;
    e.key.key = SDL_GetKeyFromScancode((SDL_Scancode)scancode, SDL_KMOD_NONE, true);
    e.key.down = down;
    e.key.repeat = repeat;
    SDL_PushEvent(&e);
}

static void step_virtual_gamepad(app *a, uint32_t step) {
    if (step == 0) {
        SDL_VirtualJoystickDesc d;
        SDL_INIT_INTERFACE(&d);
        d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        d.naxes = SDL_GAMEPAD_AXIS_COUNT;
        d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        d.name = "badger test pad";
        a->virtual_id = SDL_AttachVirtualJoystick(&d);
        a->virtual_stick = SDL_OpenJoystick(a->virtual_id);
        log_event("virtual_gamepad", "attached=%d", a->virtual_stick != NULL);
    } else if (a->virtual_stick == NULL) {
        return;
    } else if (step == 4) {
        SDL_SetJoystickVirtualButton(a->virtual_stick, SDL_GAMEPAD_BUTTON_EAST, true);
    } else if (step == 6) {
        SDL_SetJoystickVirtualButton(a->virtual_stick, SDL_GAMEPAD_BUTTON_EAST, false);
    } else if (step == 8) {
        SDL_SetJoystickVirtualAxis(a->virtual_stick, SDL_GAMEPAD_AXIS_LEFTY, -12345);
    } else if (step == 12) {
        SDL_CloseJoystick(a->virtual_stick);
        a->virtual_stick = NULL;
        SDL_DetachVirtualJoystick(a->virtual_id);
    }
}

/* ---- drawing ---- */

/* Compares what was drawn with the frame: every source pixel must be one even block, the rest black. */
static bool readback_matches(const app *a, SDL_Surface *s, fit_rect r) {
    const net_frame *f = &a->frame;
    if (r.scale < 1) return false;
    for (int y = 0; y < s->h; y++) {
        const uint8_t *row = (const uint8_t *)s->pixels + (size_t)y * (size_t)s->pitch;
        for (int x = 0; x < s->w; x++) {
            static const uint8_t black[3] = {0, 0, 0};
            const uint8_t *want = black;
            if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
                size_t sx = (size_t)((x - r.x) / r.scale), sy = (size_t)((y - r.y) / r.scale);
                want = f->pixels + (sy * f->width + sx) * 4u;
            }
            if (memcmp(row + (size_t)x * 4u, want, 3) != 0) return false;
        }
    }
    return true;
}

static bool draw(app *a) {
    int w = 0, h = 0;
    SDL_Renderer *r = a->renderer;
    if (!SDL_GetRenderOutputSize(r, &w, &h)) return false;
    bool ok = SDL_SetRenderDrawColor(r, 0, 0, 0, 255) && SDL_RenderClear(r);
    if (a->texture != NULL) {
        fit_rect f = fit(w, h, a->texture_w, a->texture_h);
        SDL_FRect to = {(float)f.x, (float)f.y, (float)f.w, (float)f.h};
        ok = ok && SDL_RenderTexture(r, a->texture, NULL, &to);
    }
    return ok;
}

static bool upload(app *a) {
    const net_frame *f = &a->frame;
    if (a->texture == NULL || a->texture_w != f->width || a->texture_h != f->height) {
        SDL_DestroyTexture(a->texture);
        a->texture = SDL_CreateTexture(a->renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, f->width,
                                       f->height);
        if (a->texture == NULL) return false;
        a->texture_w = f->width;
        a->texture_h = f->height;
        if (!SDL_SetTextureScaleMode(a->texture, SDL_SCALEMODE_NEAREST) ||
            !SDL_SetTextureBlendMode(a->texture, SDL_BLENDMODE_NONE)) {
            return false;
        }
    }
    return SDL_UpdateTexture(a->texture, NULL, f->pixels, f->width * 4);
}

/* Reads the drawn window back before it is presented. Returns "off", "ok" or "differs". */
static const char *read_back(app *a) {
    const char *path = NULL;
    for (int i = 0; i < a->opt.snapshot_count; i++) {
        if (a->opt.snapshots[i].frame == a->frame.number) path = a->opt.snapshots[i].path;
    }
    if (path == NULL && !a->opt.check_readback) return "off";
    const char *result = "failed";
    SDL_Surface *raw = SDL_RenderReadPixels(a->renderer, NULL);
    SDL_Surface *s = raw == NULL ? NULL : SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32);
    if (s != NULL) {
        fit_rect r = fit(s->w, s->h, a->texture_w, a->texture_h);
        result = readback_matches(a, s, r) ? "ok" : "differs";
        if (path != NULL) {
            SDL_Surface *rgb = SDL_ConvertSurface(s, SDL_PIXELFORMAT_BGR24);
            bool saved = rgb != NULL && SDL_SaveBMP(rgb, path);
            SDL_DestroySurface(rgb);
            log_event("snapshot", "frame=%s saved=%d size=%dx%d image=%d,%d,%dx%d scale=%d", log_number(a->frame.number).s,
                      saved, s->w, s->h, r.x, r.y, r.w, r.h, r.scale);
        }
    }
    SDL_DestroySurface(s);
    SDL_DestroySurface(raw);
    return result;
}

static void run_hooks(app *a) {
    uint32_t n = a->frame.number;
    for (int i = 0; i < a->opt.key_count; i++) {
        hook k = a->opt.keys[i];
        if (n == k.frame) push_key(a, k.scancode, true, false);
        if (n == k.frame + 1u) push_key(a, k.scancode, true, true);
        if (n == k.frame + 2u) push_key(a, k.scancode, false, false);
    }
    if (a->opt.virtual_gamepad && n >= a->opt.gamepad_frame) step_virtual_gamepad(a, n - a->opt.gamepad_frame);
    if (a->opt.close_at && n == a->opt.close_frame) {
        SDL_Event e;
        SDL_zero(e);
        e.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
        e.window.windowID = SDL_GetWindowID(a->window);
        SDL_PushEvent(&e);
    }
}

/* Shows the waiting frame, if there is one. */
static void show_next(app *a) {
    if (!net_take_frame(a->net, &a->frame)) return;
    const net_frame *f = &a->frame;
    bool ok = upload(a) && draw(a);
    const char *readback = ok ? read_back(a) : "off";
    Uint64 before = SDL_GetTicksNS();
    ok = ok && SDL_RenderPresent(a->renderer);
    Uint64 after = SDL_GetTicksNS();
    if (!ok) {
        log_event("show_failed", "conn=%u frame=%s error=\"%s\"", f->connection, log_number(f->number).s, SDL_GetError());
        net_frame_failed(a->net, f->connection);
        return;
    }
    bool first = a->history[0].connection != f->connection;
    memmove(a->history + 1, a->history, sizeof a->history - sizeof a->history[0]);
    a->history[0] = (shown){f->connection, f->number, after};
    a->shown_count++;
    net_frame_shown(a->net, f->connection, f->number);
    log_event("frame_shown", "conn=%u frame=%s size=%ux%u hash=%s hash_ok=1 readback=%s present_us=%u", f->connection,
              log_number(f->number).s, f->width, f->height, log_hash(f->hash).s, readback,
              (unsigned)((after - before) / 1000u));
    if (first && a->gamepad != NULL) send_connected(a, after);
    run_hooks(a);
    if (a->opt.frames != 0 && a->shown_count >= a->opt.frames) a->running = false;
}

/* ---- events ---- */

static void SDLCALL wake_main(void *arg) {
    app *a = arg;
    SDL_Event e;
    SDL_zero(e);
    e.type = a->wake_event;
    SDL_PushEvent(&e);
}

/* While the user drags or resizes, macOS keeps the main loop inside the system; SDL still calls this. */
static bool SDLCALL on_expose(void *arg, SDL_Event *e) {
    app *a = arg;
    if (e->type == SDL_EVENT_WINDOW_EXPOSED && SDL_GetCurrentThreadID() == a->main_thread && a->net != NULL) {
        if (draw(a)) SDL_RenderPresent(a->renderer);
        show_next(a);
    }
    return true;
}

static void handle(app *a, const SDL_Event *e) {
    switch (e->type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        log_event("window_close", "asked=1");
        a->running = false;
        break;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        if (!e->key.repeat) send_input(a, e->key.timestamp, BP_KEY, (uint16_t)e->key.scancode, e->key.down);
        break;
    case SDL_EVENT_GAMEPAD_ADDED:
        if (a->gamepad == NULL) open_first_gamepad(a, e->gdevice.timestamp);
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        if (a->gamepad != NULL && e->gdevice.which == a->gamepad_id) {
            SDL_CloseGamepad(a->gamepad);
            a->gamepad = NULL;
            send_input(a, e->gdevice.timestamp, BP_GAMEPAD, 0, 0);
            open_first_gamepad(a, e->gdevice.timestamp);
        }
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        if (a->gamepad != NULL && e->gbutton.which == a->gamepad_id) {
            send_input(a, e->gbutton.timestamp, BP_BUTTON, e->gbutton.button, e->gbutton.down);
        }
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        /* SDL repeats values, for example of all axes when the first one moves. */
        if (a->gamepad != NULL && e->gaxis.which == a->gamepad_id && e->gaxis.axis < SDL_GAMEPAD_AXIS_COUNT &&
            a->axis_sent[e->gaxis.axis] != e->gaxis.value) {
            a->axis_sent[e->gaxis.axis] = e->gaxis.value;
            send_input(a, e->gaxis.timestamp, BP_AXIS, e->gaxis.axis, e->gaxis.value);
        }
        break;
    default: break;
    }
}

static bool open_window(app *a) {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) return false;
    a->main_thread = SDL_GetCurrentThreadID();
    a->wake_event = SDL_RegisterEvents(1);
    a->window = SDL_CreateWindow("Badger", a->opt.window_w, a->opt.window_h,
                                 SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (a->window == NULL) return false;
    a->renderer = SDL_CreateRenderer(a->window, NULL);
    if (a->renderer == NULL) return false;
    bool vsync = SDL_SetRenderVSync(a->renderer, 1);
    int w = 0, h = 0;
    SDL_GetRenderOutputSize(a->renderer, &w, &h);
    const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(a->window));
    int v = SDL_GetVersion();
    log_event("window_open", "sdl=%d.%d.%d video=%s renderer=%s vsync=%d output=%dx%d refresh_hz=%.2f",
              SDL_VERSIONNUM_MAJOR(v), SDL_VERSIONNUM_MINOR(v), SDL_VERSIONNUM_MICRO(v), SDL_GetCurrentVideoDriver(),
              SDL_GetRendererName(a->renderer), vsync, w, h, mode == NULL ? 0.0 : (double)mode->refresh_rate);
    return draw(a) && SDL_RenderPresent(a->renderer);
}

int main(int argc, char **argv) {
    static app a; /* zeroed */
    if (!options_parse(argc, argv, &a.opt)) {
        options_usage();
        return 2;
    }
    if (!log_open(a.opt.log_path)) {
        fputs("badger-window: cannot write the log\n", stderr);
        return 2;
    }
    if (!open_window(&a)) {
        fprintf(stderr, "badger-window: no window: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    a.opt.net.wake = wake_main;
    a.opt.net.wake_arg = &a;
    a.net = net_start(&a.opt.net);
    if (a.net == NULL) {
        fputs("badger-window: cannot start the network thread\n", stderr);
        SDL_Quit();
        return 1;
    }
    SDL_AddEventWatch(on_expose, &a);

    a.running = true;
    Uint64 deadline = (Uint64)(a.opt.exit_after * 1000.0);
    while (a.running) {
        SDL_Event e;
        if (SDL_WaitEventTimeout(&e, 100)) {
            do {
                handle(&a, &e);
            } while (a.running && SDL_PollEvent(&e));
        }
        if (a.running) show_next(&a);
        if (a.running && deadline != 0 && SDL_GetTicks() >= deadline) {
            log_event("time_is_up", "frames=%s", log_number(a.shown_count).s);
            a.running = false;
            if (a.opt.frames != 0) a.exit_code = 3;
        }
    }
    SDL_RemoveEventWatch(on_expose, &a);
    net_stop(a.net);
    log_event("exit", "code=%d frames=%s", a.exit_code, log_number(a.shown_count).s);
    if (a.gamepad != NULL) SDL_CloseGamepad(a.gamepad);
    SDL_DestroyTexture(a.texture);
    SDL_DestroyRenderer(a.renderer);
    SDL_DestroyWindow(a.window);
    SDL_Quit();
    free(a.frame.pixels);
    log_close();
    return a.exit_code;
}
