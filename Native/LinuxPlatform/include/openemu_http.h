// SPDX-License-Identifier: BSD-3-Clause
#ifndef OPENEMU_HTTP_H
#define OPENEMU_HTTP_H
#include <stddef.h>
#include <stdint.h>
typedef int (*OEHTTPIsCancelled)(void *context);
/* HTTPS only, including redirects; TLS verification always enabled. Writes a
 * borrowed descriptor without closing it. Optional CA path augments testing or
 * explicitly configured trust, never disables certificate/hostname checks. */
int oe_http_get(const char *url, int descriptor, uint64_t maximum_bytes, uint32_t timeout_milliseconds,
    const char *certificate_authorities, OEHTTPIsCancelled is_cancelled,
    void *context, char *error_message, size_t error_message_capacity);
#endif
