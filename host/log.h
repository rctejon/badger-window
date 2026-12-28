/* One line per event: `t=SECONDS event=NAME key=value ...`. Safe from any thread. */
#ifndef BADGER_LOG_H
#define BADGER_LOG_H

#include <stdbool.h>
#include <stdint.h>

bool log_open(const char *path); /* NULL: standard output */
void log_close(void);
uint64_t log_now_us(void); /* microseconds since log_open, never goes back */

#if defined(__GNUC__)
__attribute__((format(printf, 2, 3)))
#endif
void log_event(const char *name, const char *format, ...);

/* Text of a number; from 8 digits on it is split with '_' (4_294_967_295). */
typedef struct log_text {
    char s[32];
} log_text;
log_text log_number(uint64_t n);
log_text log_hash(uint64_t h); /* 16 hex characters as xxxxxx-xxxxxx-xxxx */

#endif
