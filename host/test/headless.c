/* The host without a window: net.c, protocol.c and options.c with a main loop that only reads the pixels.
 * It takes the same options and writes the same log lines as badger-window, so socket_tests.py can drive it
 * under ASan and TSan on a machine without SDL. Keys go straight to net.c. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "../log.h"
#include "../net.h"
#include "../options.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ready = PTHREAD_COND_INITIALIZER;
static bool awake;

static void wake(void *arg) {
    (void)arg;
    pthread_mutex_lock(&lock);
    awake = true;
    pthread_cond_signal(&ready);
    pthread_mutex_unlock(&lock);
}

static void wait_awake(void) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_nsec += 100 * 1000 * 1000;
    if (t.tv_nsec >= 1000 * 1000 * 1000) {
        t.tv_nsec -= 1000 * 1000 * 1000;
        t.tv_sec++;
    }
    pthread_mutex_lock(&lock);
    if (!awake) pthread_cond_timedwait(&ready, &lock, &t);
    awake = false;
    pthread_mutex_unlock(&lock);
}

int main(int argc, char **argv) {
    static options o;
    if (!options_parse(argc, argv, &o)) {
        options_usage();
        return 2;
    }
    if (!log_open(o.log_path)) return 2;
    o.net.wake = wake;
    net *n = net_start(&o.net);
    if (n == NULL) return 1;
    net_frame f = {0};
    uint32_t shown = 0, last_connection = 0;
    int code = 0;
    for (bool running = true; running;) {
        wait_awake();
        if (net_take_frame(n, &f)) {
            uint64_t hash = bp_hash_more(bp_hash_start(), f.pixels, (size_t)f.width * f.height * 4u);
            net_frame_shown(n, f.connection, f.number);
            shown++;
            last_connection = f.connection;
            log_event("frame_shown", "conn=%u frame=%s size=%ux%u hash=%s hash_ok=%d readback=off present_us=0",
                      f.connection, log_number(f.number).s, f.width, f.height, log_hash(f.hash).s, hash == f.hash);
            for (int i = 0; i < o.key_count; i++) {
                uint16_t key = (uint16_t)o.keys[i].scancode;
                if (f.number == o.keys[i].frame) net_send_input(n, last_connection, f.number, BP_KEY, key, 1);
                if (f.number == o.keys[i].frame + 2u) net_send_input(n, last_connection, f.number, BP_KEY, key, 0);
            }
            if ((o.close_at && f.number == o.close_frame) || (o.frames != 0 && shown >= o.frames)) running = false;
        }
        if (running && o.exit_after > 0 && (double)log_now_us() / 1e6 >= o.exit_after) {
            running = false;
            if (o.frames != 0) code = 3;
        }
    }
    net_stop(n);
    log_event("exit", "code=%d frames=%s", code, log_number(shown).s);
    free(f.pixels);
    log_close();
    return code;
}
