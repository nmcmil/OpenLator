// SPDX-License-Identifier: BSD-3-Clause
#ifndef OPENEMU_FRAME_MAILBOX_H
#define OPENEMU_FRAME_MAILBOX_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One producer, one consumer, newest-frame delivery. Never retains a core's
 * borrowed pixels. Consumers own an acquired image until release; publishing
 * cannot change it. Release an image before acquiring the next. Allocation is bounded to three images and reused once warm.
 * The owner must stop both threads before destroying the mailbox. */
typedef struct OEFrameMailbox OEFrameMailbox;
typedef struct OEFrameImage {
    uint8_t *pixels;
    size_t capacity;
    uint32_t width;
    uint32_t height;
    double aspect;
    uint64_t generation; /* internal clear/ownership epoch */
} OEFrameImage;

OEFrameMailbox *oe_frame_mailbox_new(void);
void oe_frame_mailbox_destroy(OEFrameMailbox *mailbox);
int oe_frame_mailbox_publish(OEFrameMailbox *mailbox, const uint8_t *pixels,
    uint32_t width, uint32_t height, size_t stride, double aspect);
int oe_frame_mailbox_acquire(OEFrameMailbox *mailbox, OEFrameImage *image,
    int *cleared);
void oe_frame_mailbox_release(OEFrameMailbox *mailbox, OEFrameImage *image);
void oe_frame_mailbox_clear(OEFrameMailbox *mailbox);
/* Copy only on explicit capture. Returns required packed size (zero if no frame).
 * A NULL/short destination is a size query; metadata always describes that size. */
size_t oe_frame_mailbox_copy(OEFrameMailbox *mailbox, uint8_t *destination,
    size_t capacity, uint32_t *width, uint32_t *height, double *aspect);
void oe_frame_mailbox_status(OEFrameMailbox *mailbox, int *pending, int *cleared);

#ifdef __cplusplus
}
#endif

#endif
