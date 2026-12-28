#include "log.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static FILE *out;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t start_us;

static uint64_t clock_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u * 1000u + (uint64_t)t.tv_nsec / 1000u;
}

uint64_t log_now_us(void) { return clock_us() - start_us; }

bool log_open(const char *path) {
    start_us = clock_us();
    out = path == NULL ? stdout : fopen(path, "w");
    if (out == NULL) return false;
    setvbuf(out, NULL, _IOLBF, 0);
    return true;
}

void log_close(void) {
    if (out != NULL && out != stdout) fclose(out);
    out = NULL;
}

void log_event(const char *name, const char *format, ...) {
    uint64_t now = log_now_us();
    va_list args;
    pthread_mutex_lock(&lock);
    if (out != NULL) {
        fprintf(out, "t=%u.%06u event=%s", (unsigned)(now / (1000u * 1000u)), (unsigned)(now % (1000u * 1000u)), name);
        if (format[0] != '\0') fputc(' ', out);
        va_start(args, format);
        vfprintf(out, format, args);
        va_end(args);
        fputc('\n', out);
    }
    pthread_mutex_unlock(&lock);
}

log_text log_number(uint64_t n) {
    log_text plain, split;
    int len = snprintf(plain.s, sizeof plain.s, "%llu", (unsigned long long)n);
    if (len < 8) return plain;
    int k = 0;
    for (int i = 0; i < len; i++) {
        if (i > 0 && (len - i) % 3 == 0) split.s[k++] = '_';
        split.s[k++] = plain.s[i];
    }
    split.s[k] = '\0';
    return split;
}

log_text log_hash(uint64_t h) {
    log_text t;
    snprintf(t.s, sizeof t.s, "%06x-%06x-%04x", (unsigned)(h >> 40), (unsigned)(h >> 16 & 0xffffffu),
             (unsigned)(h & 0xffffu));
    return t;
}
