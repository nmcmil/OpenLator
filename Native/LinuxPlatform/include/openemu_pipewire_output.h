// Copyright (c) 2026 OpenLator contributors
// SPDX-License-Identifier: BSD-3-Clause

#ifndef OPENEMU_PIPEWIRE_OUTPUT_H
#define OPENEMU_PIPEWIRE_OUTPUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Native PipeWire playback for interleaved IEEE-754 float samples.
 *
 * An output owns its PipeWire stream, PipeWire thread loop, and a bounded
 * single-producer/single-consumer ring. The caller is the sole producer and
 * PipeWire's real-time process callback is the sole consumer. There are no
 * allocations, mutexes, logging calls, or other blocking operations in the
 * process callback.
 */

typedef struct oe_pipewire_output oe_pipewire_output;

typedef struct oe_pipewire_output_config {
    uint32_t sample_rate;
    uint32_t channels;
    size_t ring_capacity_frames;

    /* Borrowed for oe_pipewire_output_create() only. NULL selects a default. */
    const char *stream_name;
} oe_pipewire_output_config;

typedef enum oe_pipewire_output_state {
    OE_PIPEWIRE_OUTPUT_STATE_UNCONNECTED = 0,
    OE_PIPEWIRE_OUTPUT_STATE_CONNECTING = 1,
    OE_PIPEWIRE_OUTPUT_STATE_PAUSED = 2,
    OE_PIPEWIRE_OUTPUT_STATE_STREAMING = 3,
    OE_PIPEWIRE_OUTPUT_STATE_ERROR = 4,
} oe_pipewire_output_state;

typedef struct oe_pipewire_output_stats {
    size_t queued_frames;
    uint64_t underrun_count;
    uint64_t underrun_frames;
} oe_pipewire_output_stats;

/*
 * Creates and asynchronously connects a playback stream.
 *
 * A non-NULL return value owns all resources and must be destroyed with
 * oe_pipewire_output_destroy(). It does not guarantee that a server-side sink
 * has already reached STREAMING; use oe_pipewire_output_get_state() for that.
 *
 * On synchronous failure, NULL is returned and error_message (when non-NULL
 * with non-zero capacity) receives a NUL-terminated diagnostic. PipeWire
 * initialization is internally balanced during destruction/failure cleanup.
 */
oe_pipewire_output *oe_pipewire_output_create(
    const oe_pipewire_output_config *config,
    char *error_message,
    size_t error_message_capacity);

/*
 * Stops callbacks and releases every resource owned by output. The producer
 * must have stopped calling oe_pipewire_output_write() before this call.
 * Passing NULL is allowed.
 */
void oe_pipewire_output_destroy(oe_pipewire_output *output);

/*
 * Enqueues up to frame_count frames without waiting. samples contains
 * frame_count * channels interleaved floats and is borrowed only for the call.
 * The return value is the number of complete frames accepted. A short write
 * means the bounded ring is full; zero is also returned while paused.
 *
 * Exactly one producer thread may call this function. It is lock-free and
 * allocation-free, but it is not a multi-producer queue.
 */
size_t oe_pipewire_output_write(
    oe_pipewire_output *output,
    const float *samples,
    size_t frame_count);

/*
 * Pausing is non-blocking. The process callback emits silence and discards
 * queued audio while paused so stale emulator audio is not played on resume.
 * The PipeWire stream remains connected, avoiding reconnect latency.
 */
void oe_pipewire_output_set_paused(oe_pipewire_output *output, bool paused);
bool oe_pipewire_output_is_paused(const oe_pipewire_output *output);

oe_pipewire_output_state oe_pipewire_output_get_state(
    const oe_pipewire_output *output);

size_t oe_pipewire_output_capacity_frames(
    const oe_pipewire_output *output);

void oe_pipewire_output_get_stats(
    const oe_pipewire_output *output,
    oe_pipewire_output_stats *stats);

#ifdef __cplusplus
}
#endif

#endif
