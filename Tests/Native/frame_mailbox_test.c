// SPDX-License-Identifier: BSD-3-Clause
#include "openemu_frame_mailbox.h"
#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

static void test_ownership_and_reuse(void) {
    OEFrameMailbox *mailbox = oe_frame_mailbox_new();
    assert(mailbox != NULL);
    uint8_t source[32] = {1};
    OEFrameImage first = {0}, second = {0};
    int cleared;
    assert(oe_frame_mailbox_publish(mailbox, source, 2, 2, 8, 4.0 / 3.0));
    assert(oe_frame_mailbox_acquire(mailbox, &first, &cleared));
    assert(!cleared && first.width == 2 && first.height == 2);
    assert(first.aspect == 4.0 / 3.0 && first.pixels[0] == 1);
    source[0] = 2;
    assert(oe_frame_mailbox_publish(mailbox, source, 2, 2, 8, NAN));
    source[0] = 3;
    assert(oe_frame_mailbox_publish(mailbox, source, 2, 2, 8, INFINITY));
    assert(first.pixels[0] == 1); /* producer cannot mutate consumer's frame */
    oe_frame_mailbox_release(mailbox, &first);
    assert(oe_frame_mailbox_acquire(mailbox, &second, &cleared));
    assert(second.pixels[0] == 3 && second.aspect == 1.0); /* latest wins */
    oe_frame_mailbox_release(mailbox, &second);

    uint8_t *previous = NULL;
    for (int i = 0; i < 1000; i++) {
        assert(oe_frame_mailbox_publish(mailbox, source, 2, 2, 8, 1.0));
        assert(oe_frame_mailbox_acquire(mailbox, &first, &cleared));
        if (previous != NULL) assert(previous == first.pixels);
        previous = first.pixels;
        oe_frame_mailbox_release(mailbox, &first);
        assert(first.pixels == NULL);
    }
    oe_frame_mailbox_destroy(mailbox);
}

static void test_stride_bounds_and_clear(void) {
    OEFrameMailbox *mailbox = oe_frame_mailbox_new();
    assert(mailbox != NULL);
    const uint8_t padded[] = {1,2,3,4, 99,99,99,99, 5,6,7,8};
    OEFrameImage frame = {0};
    int cleared, pending;
    assert(oe_frame_mailbox_publish(mailbox, padded, 1, 2, 8, 0));
    assert(oe_frame_mailbox_acquire(mailbox, &frame, &cleared));
    assert(memcmp(frame.pixels, (uint8_t[]){1,2,3,4,5,6,7,8}, 8) == 0);
    assert(frame.aspect == 0.5);
    oe_frame_mailbox_release(mailbox, &frame);
    assert(!oe_frame_mailbox_publish(mailbox, padded, 0, 2, 8, 1));
    assert(!oe_frame_mailbox_publish(mailbox, padded, 1, 2, 3, 1));
    assert(!oe_frame_mailbox_publish(mailbox, padded, 1, 2, SIZE_MAX, 1));
    assert(!oe_frame_mailbox_publish(mailbox, padded, UINT32_MAX, 2, SIZE_MAX, 1));
    assert(!oe_frame_mailbox_publish(mailbox, padded, 1, UINT32_MAX, 4, 1));
    assert(!oe_frame_mailbox_publish(mailbox, NULL, 1, 1, 4, 1));
    assert(!oe_frame_mailbox_publish(NULL, padded, 1, 1, 4, 1));
    assert(!oe_frame_mailbox_acquire(mailbox, &frame, &cleared));
    assert(!cleared);
    assert(oe_frame_mailbox_publish(mailbox, padded, 1, 1, 4, 1));
    oe_frame_mailbox_clear(mailbox);
    oe_frame_mailbox_status(mailbox, &pending, &cleared);
    assert(!pending && cleared);
    assert(!oe_frame_mailbox_acquire(mailbox, &frame, &cleared));
    assert(cleared);
    assert(!oe_frame_mailbox_acquire(mailbox, &frame, &cleared));
    assert(!cleared); /* clear delivered once */
    assert(oe_frame_mailbox_publish(mailbox, padded, 1, 1, 4, 1));
    assert(oe_frame_mailbox_acquire(mailbox, &frame, &cleared));
    oe_frame_mailbox_clear(mailbox);
    assert(frame.pixels[0] == 1); /* a clear cannot free an acquired frame */
    oe_frame_mailbox_release(mailbox, &frame);
    oe_frame_mailbox_destroy(mailbox);
}

static void test_capture_after_render_and_clear(void) {
    OEFrameMailbox *mailbox = oe_frame_mailbox_new();
    uint8_t pixels[16] = {1,2,3,255}, copy[16];
    uint32_t width, height;
    double aspect;
    OEFrameImage frame = {0};
    int cleared;
    assert(oe_frame_mailbox_publish(mailbox, pixels, 2, 2, 8, 1));
    assert(oe_frame_mailbox_copy(mailbox, NULL, 0, &width, &height, &aspect) == 16);
    assert(width == 2 && height == 2 && aspect == 1);
    assert(oe_frame_mailbox_acquire(mailbox, &frame, &cleared));
    oe_frame_mailbox_release(mailbox, &frame);
    assert(oe_frame_mailbox_copy(mailbox, copy, sizeof(copy), &width, &height, &aspect) == 16);
    assert(memcmp(copy, pixels, 16) == 0);
    pixels[0] = 42;
    assert(oe_frame_mailbox_publish(mailbox, pixels, 2, 2, 8, 1));
    assert(oe_frame_mailbox_acquire(mailbox, &frame, &cleared));
    oe_frame_mailbox_release(mailbox, &frame);
    assert(oe_frame_mailbox_copy(mailbox, copy, sizeof(copy), &width, &height, &aspect) == 16);
    assert(copy[0] == 42); /* released capture is the newest frame, even at equal capacity */
    assert(oe_frame_mailbox_publish(mailbox, pixels, 2, 2, 8, 1));
    assert(oe_frame_mailbox_acquire(mailbox, &frame, &cleared));
    oe_frame_mailbox_clear(mailbox);
    oe_frame_mailbox_release(mailbox, &frame); /* cannot resurrect a cleared capture */
    assert(oe_frame_mailbox_copy(mailbox, copy, sizeof(copy), &width, &height, &aspect) == 0);
    assert(width == 0 && height == 0);
    oe_frame_mailbox_destroy(mailbox);
}

typedef struct StressContext {
    OEFrameMailbox *mailbox;
    atomic_int done;
} StressContext;

static void *produce(void *argument) {
    StressContext *context = argument;
    uint8_t pixels[256];
    for (int i = 1; i <= 10000; i++) {
        memset(pixels, i % 255, sizeof(pixels));
        assert(oe_frame_mailbox_publish(context->mailbox, pixels, 8, 8, 32, 1));
    }
    atomic_store(&context->done, 1);
    return NULL;
}

static void test_concurrent_exchange(void) {
    StressContext context = {.mailbox = oe_frame_mailbox_new()};
    atomic_init(&context.done, 0);
    assert(context.mailbox != NULL);
    pthread_t producer;
    assert(pthread_create(&producer, NULL, produce, &context) == 0);
    int consumed = 0;
    for (;;) {
        OEFrameImage frame = {0};
        int cleared;
        if (oe_frame_mailbox_acquire(context.mailbox, &frame, &cleared)) {
            for (size_t i = 0; i < 256; i++) assert(frame.pixels[i] == frame.pixels[0]);
            oe_frame_mailbox_release(context.mailbox, &frame);
            consumed++;
        } else if (atomic_load(&context.done)) {
            break;
        }
    }
    assert(pthread_join(producer, NULL) == 0);
    assert(consumed > 0);
    oe_frame_mailbox_destroy(context.mailbox);
}

int main(void) {
    test_capture_after_render_and_clear();
    test_ownership_and_reuse();
    test_stride_bounds_and_clear();
    test_concurrent_exchange();
    puts("frame mailbox: ownership, reuse, stride, bounds, clear and concurrent hand-over passed");
    return 0;
}
