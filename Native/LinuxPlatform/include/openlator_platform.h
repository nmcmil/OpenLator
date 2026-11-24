// Copyright (c) 2026 OpenLator contributors
// SPDX-License-Identifier: BSD-3-Clause

#ifndef OPENLATOR_PLATFORM_H
#define OPENLATOR_PLATFORM_H

#include "openlator_ui.h"
#include "openemu_pipewire_output.h"
#include "openemu_sdl_gamepads.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int oe_linux_platform_available(void);

/* Opens/locks a regular profile lock owned by this user, without following
 * symlinks. Transfers a CLOEXEC descriptor >=0; -1 means busy, -2 means error
 * with errno preserved. Closing the descriptor releases the lock. */
int oe_linux_platform_lock_profile(const char *path);

/* Encodes a top-to-bottom RGBA8888 frame as PNG at a local filesystem path. */
int oe_linux_platform_write_rgba_png(
    const uint8_t *rgba,
    uint32_t width,
    uint32_t height,
    size_t row_stride,
    const char *path,
    char *error_message,
    size_t error_message_size
);

/* Writes PNG to a borrowed writable descriptor; never closes it. The owner
 * stages/fsyncs/publishes the file. Intended for background application IO. */
int oe_linux_platform_write_rgba_png_fd(const uint8_t *rgba, uint32_t width, uint32_t height,
    size_t row_stride, int descriptor, char *error_message, size_t error_message_size);

/* Worker-only file validation: bounded header dimensions then scaled decode.
 * Caller must cap source bytes before invoking this operation. */
int oe_linux_platform_validate_artwork(const char *path);

#ifdef __cplusplus
}
#endif

#endif
