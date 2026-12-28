#include "net.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "log.h"

#define QUEUE_SIZE 512u
#define READ_SIZE (256u * 1024u)
#define RETRY_FIRST_MS 50
#define RETRY_MAX_MS 1000

typedef struct message {
    uint8_t bytes[BP_MAX_SMALL];
    size_t length;
    uint16_t type;
    /* only for the log line of an INPUT */
    uint32_t frame, sequence;
    uint16_t kind, code;
    int32_t value;
} message;

enum slot { SLOT_EMPTY, SLOT_READY, SLOT_TAKEN }; /* one frame in flight */

struct net {
    net_config config;
    char host[256];
    pthread_t thread;
    int wake_pipe[2];

    /* only the network thread */
    bp_parser parser;
    uint8_t *read_buffer;
    size_t sent; /* bytes already sent of the first message in the queue */
    bool have_number;
    uint32_t last_number;
    uint32_t frames_here;

    pthread_mutex_t lock; /* everything below */
    bool quit;
    bool live;
    bool overflow;
    bool failed;
    uint32_t connection;
    uint32_t next_sequence;
    enum slot slot;
    net_frame ready;
    message queue[QUEUE_SIZE];
    unsigned queue_first, queue_count;
};

static void poke(net *n) {
    ssize_t ignored = write(n->wake_pipe[1], "", 1); /* a full pipe already wakes the thread */
    (void)ignored;
}

static void drain_pokes(net *n) {
    char sink[64];
    while (read(n->wake_pipe[0], sink, sizeof sink) > 0) {
    }
}

static bool wants_quit(net *n) {
    pthread_mutex_lock(&n->lock);
    bool quit = n->quit;
    pthread_mutex_unlock(&n->lock);
    return quit;
}

/* Call with the lock held. */
static message *push(net *n) {
    if (n->queue_count == QUEUE_SIZE) {
        n->overflow = true;
        return NULL;
    }
    message *m = &n->queue[(n->queue_first + n->queue_count) % QUEUE_SIZE];
    memset(m, 0, sizeof *m);
    n->queue_count++;
    return m;
}

static bool set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0 && fcntl(fd, F_SETFD, FD_CLOEXEC) == 0;
}

/* Waits until time is up or the program ends. */
static void pause_ms(net *n, int ms) {
    uint64_t end = log_now_us() + (uint64_t)ms * 1000u;
    while (!wants_quit(n)) {
        uint64_t now = log_now_us();
        if (now >= end) return;
        struct pollfd p = {.fd = n->wake_pipe[0], .events = POLLIN};
        poll(&p, 1, (int)((end - now) / 1000u) + 1);
        drain_pokes(n);
    }
}

/* Returns a connected non-blocking socket, or -1 with *error set. */
static int dial(net *n, int *error) {
    char port[8];
    struct addrinfo hints, *list = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(port, sizeof port, "%u", (unsigned)n->config.port);
    *error = EADDRNOTAVAIL;
    if (getaddrinfo(n->host, port, &hints, &list) != 0) return -1;
    int fd = -1;
    for (struct addrinfo *a = list; a != NULL && fd < 0; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) {
            *error = errno;
            continue;
        }
        int failure = 0;
        if (!set_nonblocking(fd)) {
            failure = errno;
        } else if (connect(fd, a->ai_addr, a->ai_addrlen) != 0) {
            failure = errno;
            if (failure == EINPROGRESS) {
                struct pollfd p = {.fd = fd, .events = POLLOUT};
                socklen_t size = sizeof failure;
                if (poll(&p, 1, 1000) <= 0) {
                    failure = ETIMEDOUT;
                } else if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &failure, &size) != 0) {
                    failure = errno;
                }
            }
        }
        if (failure != 0) {
            *error = failure;
            close(fd);
            fd = -1;
        }
    }
    freeaddrinfo(list);
    if (fd >= 0) {
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
#ifdef SO_NOSIGPIPE
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    }
    return fd;
}

/* Sends what the socket takes now. False when the connection is gone. */
static bool send_queue(net *n, int fd) {
    for (;;) {
        pthread_mutex_lock(&n->lock);
        bool any = n->queue_count > 0;
        message m;
        if (any) m = n->queue[n->queue_first];
        pthread_mutex_unlock(&n->lock);
        if (!any) return true;
#ifdef MSG_NOSIGNAL
        ssize_t k = send(fd, m.bytes + n->sent, m.length - n->sent, MSG_NOSIGNAL);
#else
        ssize_t k = send(fd, m.bytes + n->sent, m.length - n->sent, 0);
#endif
        if (k < 0) return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
        n->sent += (size_t)k;
        if (n->sent < m.length) continue;
        n->sent = 0;
        pthread_mutex_lock(&n->lock);
        n->queue_first = (n->queue_first + 1) % QUEUE_SIZE;
        n->queue_count--;
        uint32_t connection = n->connection;
        pthread_mutex_unlock(&n->lock);
        if (m.type == BP_INPUT) {
            static const char *const kinds[] = {"?", "key", "button", "axis", "gamepad"};
            log_event("input_sent", "conn=%u seq=%s frame=%s kind=%s code=%u value=%d", connection,
                      log_number(m.sequence).s, log_number(m.frame).s, kinds[m.kind], m.code, (int)m.value);
        }
    }
}

/* A whole good message. Returns the reason to close, or NULL. */
static const char *take_message(net *n) {
    const bp_header *h = &n->parser.header;
    if (h->type == BP_BYE) return "bye_received";
    if (n->have_number && h->frame != n->last_number + 1u) return "wrong_frame_order";
    pthread_mutex_lock(&n->lock);
    bool early = n->slot != SLOT_EMPTY;
    if (!early) {
        net_frame *f = &n->ready;
        uint8_t *pixels = f->pixels;
        size_t capacity = f->capacity;
        f->pixels = n->parser.payload;
        f->capacity = n->parser.payload_capacity;
        n->parser.payload = pixels;
        n->parser.payload_capacity = capacity;
        f->connection = n->connection;
        f->number = h->frame;
        f->width = h->width;
        f->height = h->height;
        f->hash = h->hash;
        n->slot = SLOT_READY;
    }
    pthread_mutex_unlock(&n->lock);
    if (early) return "frame_before_shown";
    n->have_number = true;
    n->last_number = h->frame;
    n->frames_here++;
    n->config.wake(n->config.wake_arg);
    return NULL;
}

static bool is_bad(const char *reason) {
    return strcmp(reason, "wrong_frame_order") == 0 || strcmp(reason, "frame_before_shown") == 0;
}

/* Sends what is queued plus BYE, then reads to the end so that closing does not discard it. */
static void say_bye(net *n, int fd) {
    pthread_mutex_lock(&n->lock);
    message *m = push(n);
    if (m != NULL) {
        m->type = BP_BYE;
        m->length = bp_encode_bye(m->bytes);
    }
    pthread_mutex_unlock(&n->lock);
    uint64_t end = log_now_us() + 500u * 1000u;
    bool closed = false;
    while (log_now_us() < end) {
        if (!send_queue(n, fd)) return;
        pthread_mutex_lock(&n->lock);
        bool empty = n->queue_count == 0;
        pthread_mutex_unlock(&n->lock);
        if (empty && !closed) {
            shutdown(fd, SHUT_WR);
            closed = true;
        }
        struct pollfd p = {.fd = fd, .events = (short)(POLLIN | (empty ? 0 : POLLOUT))};
        if (poll(&p, 1, 50) > 0 && (p.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            ssize_t k = recv(fd, n->read_buffer, READ_SIZE, 0);
            if (k == 0 || (k < 0 && errno != EAGAIN && errno != EINTR)) return;
        }
    }
}

/* Runs one connection until it ends; returns why. */
static const char *serve(net *n, int fd, uint32_t connection) {
    uint64_t last_byte = log_now_us();
    for (;;) {
        pthread_mutex_lock(&n->lock);
        bool quit = n->quit, overflow = n->overflow, failed = n->failed, sending = n->queue_count > 0;
        pthread_mutex_unlock(&n->lock);
        if (quit) {
            say_bye(n, fd);
            return "window_closed";
        }
        if (overflow) return "send_queue_full";
        if (failed) return "cannot_show";

        int timeout = -1;
        if (bp_end(&n->parser) == BP_CUT_OFF) {
            uint64_t idle_ms = (log_now_us() - last_byte) / 1000u;
            if (idle_ms >= (uint64_t)n->config.stall_ms) {
                log_event("bad_message", "conn=%u reason=stalled", connection);
                return "bad_message";
            }
            timeout = n->config.stall_ms - (int)idle_ms;
        }
        struct pollfd p[2] = {
            {.fd = fd, .events = (short)(POLLIN | (sending ? POLLOUT : 0))},
            {.fd = n->wake_pipe[0], .events = POLLIN},
        };
        if (poll(p, 2, timeout) < 0 && errno != EINTR) return "poll_error";
        if (p[1].revents != 0) drain_pokes(n);
        if (!send_queue(n, fd)) return "connection_lost";
        if ((p[0].revents & (POLLIN | POLLHUP | POLLERR)) == 0) continue;

        ssize_t k = recv(fd, n->read_buffer, READ_SIZE, 0);
        if (k < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
            return "connection_lost";
        }
        if (k == 0) {
            if (bp_end(&n->parser) == BP_OK) return "game_closed";
            log_event("bad_message", "conn=%u reason=%s", connection, bp_bad_name(bp_end(&n->parser)));
            return "bad_message";
        }
        last_byte = log_now_us();
        for (size_t at = 0; at < (size_t)k;) {
            size_t used = 0;
            bp_result r = bp_feed(&n->parser, n->read_buffer + at, (size_t)k - at, &used);
            at += used;
            if (r == BP_NEED_MORE) break;
            const char *reason = r == BP_BAD ? bp_bad_name(n->parser.bad) : take_message(n);
            if (r == BP_BAD || (reason != NULL && is_bad(reason))) {
                log_event("bad_message", "conn=%u reason=%s", connection, reason);
                return "bad_message";
            }
            if (reason != NULL) return reason;
        }
    }
}

static void *run(void *arg) {
    net *n = arg;
    int retry_ms = RETRY_FIRST_MS;
    int last_error = 0;
    while (!wants_quit(n)) {
        int error = 0;
        int fd = dial(n, &error);
        if (fd < 0) {
            if (error != last_error) {
                log_event("connect_failed", "errno=%d retrying=1 note=repeats_are_not_logged", error);
            }
            last_error = error;
            pause_ms(n, retry_ms);
            retry_ms = retry_ms * 2 > RETRY_MAX_MS ? RETRY_MAX_MS : retry_ms * 2;
            continue;
        }
        last_error = 0;
        bp_parser_reset(&n->parser);
        n->sent = 0;
        n->have_number = false;
        n->frames_here = 0;
        pthread_mutex_lock(&n->lock);
        uint32_t connection = ++n->connection;
        n->live = true;
        n->overflow = false;
        n->failed = false;
        n->next_sequence = 0;
        n->slot = SLOT_EMPTY;
        n->queue_first = 0;
        n->queue_count = 0;
        message *m = push(n);
        m->type = BP_HELLO;
        m->length = bp_encode_hello(n->config.code, m->bytes);
        pthread_mutex_unlock(&n->lock);
        log_event("connection_open", "conn=%u", connection);

        const char *reason = serve(n, fd, connection);

        pthread_mutex_lock(&n->lock);
        n->live = false;
        n->slot = SLOT_EMPTY; /* a frame nobody took yet is not shown any more */
        unsigned unsent = n->queue_count;
        pthread_mutex_unlock(&n->lock);
        close(fd);
        log_event("connection_closed", "conn=%u reason=%s frames=%s unsent=%u", connection, reason,
                  log_number(n->frames_here).s, unsent);
        if (n->frames_here > 0) retry_ms = RETRY_FIRST_MS;
        pause_ms(n, retry_ms);
        retry_ms = retry_ms * 2 > RETRY_MAX_MS ? RETRY_MAX_MS : retry_ms * 2;
    }
    return NULL;
}

net *net_start(const net_config *config) {
    net *n = calloc(1, sizeof *n);
    if (n == NULL) return NULL;
    n->config = *config;
    snprintf(n->host, sizeof n->host, "%s", config->host);
    n->read_buffer = malloc(READ_SIZE);
    if (n->read_buffer == NULL || pipe(n->wake_pipe) != 0) {
        free(n->read_buffer);
        free(n);
        return NULL;
    }
    bp_parser_init(&n->parser, 1u << BP_FRAME | 1u << BP_BYE);
    pthread_mutex_init(&n->lock, NULL);
    if (!set_nonblocking(n->wake_pipe[0]) || !set_nonblocking(n->wake_pipe[1]) ||
        pthread_create(&n->thread, NULL, run, n) != 0) {
        close(n->wake_pipe[0]);
        close(n->wake_pipe[1]);
        free(n->read_buffer);
        free(n);
        return NULL;
    }
    return n;
}

bool net_take_frame(net *n, net_frame *frame) {
    pthread_mutex_lock(&n->lock);
    bool got = n->slot == SLOT_READY;
    if (got) {
        net_frame old = *frame;
        *frame = n->ready;
        n->ready = old;
        n->slot = SLOT_TAKEN;
    }
    pthread_mutex_unlock(&n->lock);
    return got;
}

void net_frame_shown(net *n, uint32_t connection, uint32_t number) {
    pthread_mutex_lock(&n->lock);
    if (n->live && n->connection == connection) {
        message *m = push(n);
        if (m != NULL) {
            m->type = BP_SHOWN;
            m->length = bp_encode_shown(number, m->bytes);
        }
        n->slot = SLOT_EMPTY;
    }
    pthread_mutex_unlock(&n->lock);
    poke(n);
}

void net_frame_failed(net *n, uint32_t connection) {
    pthread_mutex_lock(&n->lock);
    if (n->connection == connection) n->failed = true;
    pthread_mutex_unlock(&n->lock);
    poke(n);
}

void net_send_input(net *n, uint32_t connection, uint32_t frame, uint16_t kind, uint16_t code, int32_t value) {
    pthread_mutex_lock(&n->lock);
    bool live = n->live && connection != 0 && n->connection == connection;
    message *m = live ? push(n) : NULL;
    if (m != NULL) {
        m->type = BP_INPUT;
        m->frame = frame;
        m->kind = kind;
        m->code = code;
        m->value = value;
        m->sequence = n->next_sequence++;
        m->length = bp_encode_input(frame, kind, code, value, m->sequence, m->bytes);
    }
    pthread_mutex_unlock(&n->lock);
    if (m == NULL) {
        log_event("input_dropped", "reason=%s kind=%u code=%u value=%d", live ? "send_queue_full" : "no_frame_on_this_connection",
                  kind, code, (int)value);
    }
    poke(n);
}

void net_stop(net *n) {
    pthread_mutex_lock(&n->lock);
    n->quit = true;
    pthread_mutex_unlock(&n->lock);
    poke(n);
    pthread_join(n->thread, NULL);
    close(n->wake_pipe[0]);
    close(n->wake_pipe[1]);
    pthread_mutex_destroy(&n->lock);
    bp_parser_free(&n->parser);
    free(n->ready.pixels);
    free(n->read_buffer);
    free(n);
}
