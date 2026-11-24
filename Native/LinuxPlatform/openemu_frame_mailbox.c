// SPDX-License-Identifier: BSD-3-Clause
#include "openemu_frame_mailbox.h"

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

/* A corrupt core must not turn a descriptor into an unbounded allocation.
 * This allows a full 4096x4096 RGBA image; normal console frames are far smaller. */
#define OE_MAX_FRAME_BYTES ((size_t)64 * 1024 * 1024)

struct OEFrameMailbox {
    pthread_mutex_t mutex;
    OEFrameImage pending;
    OEFrameImage spare;
    int cleared;
    int has_pending;
    uint64_t generation;
};

OEFrameMailbox *oe_frame_mailbox_new(void) {
    OEFrameMailbox *mailbox = calloc(1, sizeof(*mailbox));
    if (mailbox != NULL && pthread_mutex_init(&mailbox->mutex, NULL) != 0) {
        free(mailbox);
        return NULL;
    }
    return mailbox;
}

void oe_frame_mailbox_destroy(OEFrameMailbox *mailbox) {
    if (mailbox == NULL) return;
    free(mailbox->pending.pixels);
    free(mailbox->spare.pixels);
    pthread_mutex_destroy(&mailbox->mutex);
    free(mailbox);
}

int oe_frame_mailbox_publish(OEFrameMailbox *mailbox, const uint8_t *pixels,
    uint32_t width, uint32_t height, size_t stride, double aspect) {
    if (mailbox == NULL || pixels == NULL || width == 0 || height == 0 ||
        width > OE_MAX_FRAME_BYTES / 4) return 0;
    const size_t packed_stride = (size_t)width * 4;
    if (height > OE_MAX_FRAME_BYTES / packed_stride || stride < packed_stride ||
        (height > 1 && stride > (SIZE_MAX - packed_stride) / (height - 1))) return 0;
    const size_t required = packed_stride * height;

    pthread_mutex_lock(&mailbox->mutex);
    /* Overwrite an unconsumed frame instead of queuing latency. An acquired
     * frame has already left pending and cannot be modified here. */
    OEFrameImage *image = &mailbox->pending;
    if (image->pixels == NULL && mailbox->spare.pixels != NULL) {
        *image = mailbox->spare;
        mailbox->spare = (OEFrameImage){0};
    }
    if (image->capacity < required) {
        uint8_t *grown = realloc(image->pixels, required);
        if (grown == NULL) {
            pthread_mutex_unlock(&mailbox->mutex);
            return 0;
        }
        image->pixels = grown;
        image->capacity = required;
    }
    if (stride == packed_stride) {
        memcpy(image->pixels, pixels, required);
    } else {
        for (uint32_t row = 0; row < height; row++)
            memcpy(image->pixels + row * packed_stride, pixels + row * stride, packed_stride);
    }
    image->generation = mailbox->generation;
    image->width = width;
    image->height = height;
    image->aspect = isfinite(aspect) && aspect > 0.01 && aspect < 100.0
        ? aspect : (double)width / height;
    mailbox->cleared = 0;
    mailbox->has_pending = 1;
    pthread_mutex_unlock(&mailbox->mutex);
    return 1;
}

int oe_frame_mailbox_acquire(OEFrameMailbox *mailbox, OEFrameImage *image,
    int *cleared) {
    if (mailbox == NULL || image == NULL || cleared == NULL) return 0;
    pthread_mutex_lock(&mailbox->mutex);
    *image = (OEFrameImage){0};
    if (mailbox->has_pending) {
        *image = mailbox->pending;
        mailbox->pending = (OEFrameImage){0};
        mailbox->has_pending = 0;
    }
    *cleared = mailbox->cleared;
    mailbox->cleared = 0;
    pthread_mutex_unlock(&mailbox->mutex);
    return image->pixels != NULL;
}

void oe_frame_mailbox_release(OEFrameMailbox *mailbox, OEFrameImage *image) {
    if (mailbox == NULL || image == NULL || image->pixels == NULL) return;
    pthread_mutex_lock(&mailbox->mutex);
    if (image->generation == mailbox->generation) {
        OEFrameImage previous = mailbox->spare;
        mailbox->spare = *image;
        *image = previous;
    }
    pthread_mutex_unlock(&mailbox->mutex);
    free(image->pixels);
    *image = (OEFrameImage){0};
}

void oe_frame_mailbox_clear(OEFrameMailbox *mailbox) {
    if (mailbox == NULL) return;
    pthread_mutex_lock(&mailbox->mutex);
    free(mailbox->pending.pixels);
    mailbox->pending = (OEFrameImage){0};
    free(mailbox->spare.pixels);
    mailbox->spare = (OEFrameImage){0};
    mailbox->generation++;
    mailbox->cleared = 1;
    mailbox->has_pending = 0;
    pthread_mutex_unlock(&mailbox->mutex);
}

void oe_frame_mailbox_status(OEFrameMailbox *mailbox, int *pending, int *cleared) {
    if (mailbox == NULL || pending == NULL || cleared == NULL) return;
    pthread_mutex_lock(&mailbox->mutex);
    *pending = mailbox->has_pending;
    *cleared = mailbox->cleared;
    pthread_mutex_unlock(&mailbox->mutex);
}

size_t oe_frame_mailbox_copy(OEFrameMailbox *mailbox, uint8_t *destination,
    size_t capacity, uint32_t *width, uint32_t *height, double *aspect) {
    if (mailbox == NULL || width == NULL || height == NULL || aspect == NULL) return 0;
    pthread_mutex_lock(&mailbox->mutex);
    const OEFrameImage *image = mailbox->has_pending ? &mailbox->pending : &mailbox->spare;
    const size_t size = image->pixels != NULL ? (size_t)image->width * image->height * 4 : 0;
    *width = size != 0 ? image->width : 0;
    *height = size != 0 ? image->height : 0;
    *aspect = size != 0 ? image->aspect : 0;
    if (destination != NULL && capacity >= size && size != 0) memcpy(destination, image->pixels, size);
    pthread_mutex_unlock(&mailbox->mutex);
    return size;
}
