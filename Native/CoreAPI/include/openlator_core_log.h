// SPDX-License-Identifier: BSD-3-Clause
/* Core log lines that can never stall emulation or the UI.
 *
 * Emulators log a lot at debug level (mGBA's DMA and BIOS traces run at
 * thousands of lines a minute). stderr is often the journal's stream socket,
 * and when the journal throttles, a blocking write there stalls the emulation
 * thread and, through it, input and the UI. So:
 *   - only warnings and errors are written unless OPENLATOR_CORE_LOG=debug;
 *   - at most OE_CORE_LOG_PER_SECOND lines a second per core, then one
 *     "suppressed N lines" note;
 *   - a line is written only if stderr can take it now (a socket gets a
 *     non-blocking send, a pipe is polled first); otherwise it is dropped.
 * Header-only: each core module keeps its own small state, with no threads
 * that could outlive an unloaded module. */
#ifndef OPENLATOR_CORE_LOG_H
#define OPENLATOR_CORE_LOG_H
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define OE_CORE_LOG_PER_SECOND 20

enum {OE_CORE_LOG_DEBUG = 0, OE_CORE_LOG_INFO = 1, OE_CORE_LOG_WARN = 2, OE_CORE_LOG_ERROR = 3};

typedef struct OECoreLogState {
    pthread_mutex_t lock;
    time_t second;
    unsigned in_second;
    unsigned long suppressed;
    int verbose; /* -1 unknown, 0 warnings and errors, 1 everything */
} OECoreLogState;
#define OE_CORE_LOG_STATE_INIT {PTHREAD_MUTEX_INITIALIZER, 0, 0, 0, -1}

static inline bool oe_core_log_verbose(OECoreLogState *state) {
    if (state->verbose < 0) {
        const char *value = getenv("OPENLATOR_CORE_LOG");
        /* OE_LIBRETRO_LOG is the earlier name of the same switch. */
        state->verbose = (value != NULL && strcmp(value, "debug") == 0) || getenv("OE_LIBRETRO_LOG") != NULL;
    }
    return state->verbose == 1;
}
/* Writes one line to stderr only if that cannot block. */
static inline void oe_core_log_write_now(const char *text, size_t length) {
    struct pollfd ready = {STDERR_FILENO, POLLOUT, 0};
    if (poll(&ready, 1, 0) != 1 || !(ready.revents & POLLOUT)) return;
    struct stat info;
    if (fstat(STDERR_FILENO, &info) == 0 && S_ISSOCK(info.st_mode)) {
        (void)send(STDERR_FILENO, text, length, MSG_DONTWAIT | MSG_NOSIGNAL);
    } else {
        (void)!write(STDERR_FILENO, text, length);
    }
}
/* True when a message at this level should be formatted at all (cheap check). */
static inline bool oe_core_log_wanted(OECoreLogState *state, int level) {
    return level >= OE_CORE_LOG_WARN || oe_core_log_verbose(state);
}
static inline void oe_core_log_vemit(OECoreLogState *state, const char *tag, int level, const char *format, va_list arguments) {
    if (format == NULL || !oe_core_log_wanted(state, level)) return;
    char line[512];
    unsigned long suppressed = 0;
    pthread_mutex_lock(&state->lock);
    const time_t now = time(NULL);
    if (now != state->second) {
        suppressed = state->suppressed;
        state->suppressed = 0;
        state->second = now;
        state->in_second = 0;
    }
    const bool allowed = state->in_second < OE_CORE_LOG_PER_SECOND;
    if (allowed) state->in_second++;
    else state->suppressed++;
    pthread_mutex_unlock(&state->lock);
    if (suppressed > 0) {
        int n = snprintf(line, sizeof(line), "%s: suppressed %lu log lines\n", tag, suppressed);
        if (n > 0) oe_core_log_write_now(line, (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1);
    }
    if (!allowed) return;
    int prefix = snprintf(line, sizeof(line), "%s: ", tag);
    if (prefix < 0 || (size_t)prefix >= sizeof(line)) return;
    int body = vsnprintf(line + prefix, sizeof(line) - (size_t)prefix, format, arguments);
    if (body < 0) return;
    size_t length = (size_t)prefix + ((size_t)body < sizeof(line) - (size_t)prefix ? (size_t)body : sizeof(line) - (size_t)prefix - 1);
    while (length > 0 && (line[length - 1] == '\n' || line[length - 1] == ' ')) length--;
    if (length + 1 >= sizeof(line)) length = sizeof(line) - 2;
    line[length++] = '\n';
    oe_core_log_write_now(line, length);
}
static inline void oe_core_log_emit(OECoreLogState *state, const char *tag, int level, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    oe_core_log_vemit(state, tag, level, format, arguments);
    va_end(arguments);
}
#endif
