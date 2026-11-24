// Copyright (c) 2026 OpenLator contributors
// SPDX-License-Identifier: BSD-3-Clause

#include "openemu_pipewire_output.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/utils/result.h>

struct oe_pipewire_output {
    struct pw_thread_loop *thread_loop;
    struct pw_stream *stream;
    float *ring;
    size_t capacity_frames;
    uint32_t sample_rate;
    uint32_t channels;
    size_t stride_bytes;
    bool pipewire_initialized;
    bool loop_started;

    /* Monotonic modulo-2^64 frame positions for the SPSC ring. */
    _Atomic uint64_t read_position;
    _Atomic uint64_t write_position;
    _Atomic uint64_t underrun_count;
    _Atomic uint64_t underrun_frames;
    _Atomic bool paused;
    _Atomic int state;
};

static void oe_set_error(
    char *destination,
    size_t capacity,
    const char *message)
{
    if (destination == NULL || capacity == 0) {
        return;
    }

    if (message == NULL) {
        message = "unknown error";
    }

    (void)snprintf(destination, capacity, "%s", message);
}

static oe_pipewire_output_state oe_map_stream_state(enum pw_stream_state state)
{
    switch (state) {
    case PW_STREAM_STATE_ERROR:
        return OE_PIPEWIRE_OUTPUT_STATE_ERROR;
    case PW_STREAM_STATE_CONNECTING:
        return OE_PIPEWIRE_OUTPUT_STATE_CONNECTING;
    case PW_STREAM_STATE_PAUSED:
        return OE_PIPEWIRE_OUTPUT_STATE_PAUSED;
    case PW_STREAM_STATE_STREAMING:
        return OE_PIPEWIRE_OUTPUT_STATE_STREAMING;
    case PW_STREAM_STATE_UNCONNECTED:
    default:
        return OE_PIPEWIRE_OUTPUT_STATE_UNCONNECTED;
    }
}

static void oe_on_stream_state_changed(
    void *user_data,
    enum pw_stream_state old_state,
    enum pw_stream_state state,
    const char *error)
{
    oe_pipewire_output *output = user_data;
    (void)old_state;
    (void)error;

    atomic_store_explicit(
        &output->state,
        (int)oe_map_stream_state(state),
        memory_order_release);
}

static void oe_ring_read(
    oe_pipewire_output *output,
    uint64_t read_position,
    float *destination,
    size_t frame_count)
{
    const size_t start = (size_t)(read_position % output->capacity_frames);
    size_t first_frames = output->capacity_frames - start;

    if (first_frames > frame_count) {
        first_frames = frame_count;
    }

    memcpy(
        destination,
        output->ring + (start * output->channels),
        first_frames * output->stride_bytes);

    if (first_frames < frame_count) {
        memcpy(
            destination + (first_frames * output->channels),
            output->ring,
            (frame_count - first_frames) * output->stride_bytes);
    }
}

static void oe_on_process(void *user_data)
{
    oe_pipewire_output *output = user_data;
    struct pw_buffer *pw_buffer = pw_stream_dequeue_buffer(output->stream);
    struct spa_buffer *buffer;
    struct spa_data *data;
    float *destination;
    size_t maximum_frames;
    size_t requested_frames;
    size_t frames_to_read = 0;
    uint64_t read_position;
    uint64_t write_position;

    if (pw_buffer == NULL) {
        return;
    }

    buffer = pw_buffer->buffer;
    if (buffer == NULL || buffer->n_datas == 0 || buffer->datas == NULL) {
        (void)pw_stream_return_buffer(output->stream, pw_buffer);
        return;
    }

    data = &buffer->datas[0];
    destination = data->data;
    if (destination == NULL || data->chunk == NULL) {
        (void)pw_stream_return_buffer(output->stream, pw_buffer);
        return;
    }

    maximum_frames = data->maxsize / output->stride_bytes;
    requested_frames = maximum_frames;
    if (pw_buffer->requested != 0 && pw_buffer->requested < requested_frames) {
        requested_frames = (size_t)pw_buffer->requested;
    }

    read_position = atomic_load_explicit(
        &output->read_position,
        memory_order_relaxed);
    write_position = atomic_load_explicit(
        &output->write_position,
        memory_order_acquire);

    if (atomic_load_explicit(&output->paused, memory_order_acquire)) {
        /* The real-time consumer owns read_position, so this is race-free. */
        atomic_store_explicit(
            &output->read_position,
            write_position,
            memory_order_release);
    } else {
        uint64_t available = write_position - read_position;

        if (available > output->capacity_frames) {
            /* Defensive recovery; valid SPSC use never reaches this branch. */
            read_position = write_position - output->capacity_frames;
            available = output->capacity_frames;
        }

        frames_to_read = requested_frames;
        if (available < frames_to_read) {
            frames_to_read = (size_t)available;
        }

        if (frames_to_read != 0) {
            oe_ring_read(
                output,
                read_position,
                destination,
                frames_to_read);
            atomic_store_explicit(
                &output->read_position,
                read_position + frames_to_read,
                memory_order_release);
        }

        if (frames_to_read < requested_frames) {
            atomic_fetch_add_explicit(
                &output->underrun_count,
                1,
                memory_order_relaxed);
            atomic_fetch_add_explicit(
                &output->underrun_frames,
                requested_frames - frames_to_read,
                memory_order_relaxed);
        }
    }

    if (frames_to_read < requested_frames) {
        memset(
            destination + (frames_to_read * output->channels),
            0,
            (requested_frames - frames_to_read) * output->stride_bytes);
    }

    data->chunk->offset = 0;
    data->chunk->stride = (int32_t)output->stride_bytes;
    data->chunk->size = (uint32_t)(requested_frames * output->stride_bytes);
    (void)pw_stream_queue_buffer(output->stream, pw_buffer);
}

static const struct pw_stream_events oe_stream_events = {
    PW_VERSION_STREAM_EVENTS,
    .state_changed = oe_on_stream_state_changed,
    .process = oe_on_process,
};

static void oe_pipewire_output_cleanup(oe_pipewire_output *output)
{
    if (output == NULL) {
        return;
    }

    if (output->stream != NULL) {
        if (output->loop_started) {
            pw_thread_loop_lock(output->thread_loop);
            pw_stream_destroy(output->stream);
            output->stream = NULL;
            pw_thread_loop_unlock(output->thread_loop);
        } else {
            pw_stream_destroy(output->stream);
            output->stream = NULL;
        }
    }

    if (output->loop_started) {
        pw_thread_loop_stop(output->thread_loop);
        output->loop_started = false;
    }

    if (output->thread_loop != NULL) {
        pw_thread_loop_destroy(output->thread_loop);
        output->thread_loop = NULL;
    }

    if (output->pipewire_initialized) {
        pw_deinit();
        output->pipewire_initialized = false;
    }

    free(output->ring);
    free(output);
}

oe_pipewire_output *oe_pipewire_output_create(
    const oe_pipewire_output_config *config,
    char *error_message,
    size_t error_message_capacity)
{
    oe_pipewire_output *output;
    struct pw_properties *properties;
    const struct spa_pod *parameters[1];
    uint8_t pod_buffer[1024];
    struct spa_pod_builder builder =
        SPA_POD_BUILDER_INIT(pod_buffer, sizeof(pod_buffer));
    struct spa_audio_info_raw format;
    const char *stream_name;
    int result;

    oe_set_error(error_message, error_message_capacity, "");

    if (config == NULL) {
        oe_set_error(error_message, error_message_capacity, "config is NULL");
        return NULL;
    }

    if (config->sample_rate == 0) {
        oe_set_error(error_message, error_message_capacity, "sample rate must be non-zero");
        return NULL;
    }

    if (config->channels == 0 || config->channels > SPA_AUDIO_MAX_CHANNELS) {
        oe_set_error(error_message, error_message_capacity, "invalid channel count");
        return NULL;
    }

    if (config->ring_capacity_frames == 0 ||
        config->ring_capacity_frames >
            SIZE_MAX / config->channels / sizeof(float)) {
        oe_set_error(error_message, error_message_capacity, "invalid ring capacity");
        return NULL;
    }

    output = calloc(1, sizeof(*output));
    if (output == NULL) {
        oe_set_error(error_message, error_message_capacity, "out of memory");
        return NULL;
    }

    output->sample_rate = config->sample_rate;
    output->channels = config->channels;
    output->capacity_frames = config->ring_capacity_frames;
    output->stride_bytes = sizeof(float) * config->channels;
    output->ring = calloc(
        config->ring_capacity_frames * config->channels,
        sizeof(float));
    if (output->ring == NULL) {
        oe_set_error(error_message, error_message_capacity, "out of memory");
        oe_pipewire_output_cleanup(output);
        return NULL;
    }

    atomic_init(&output->read_position, 0);
    atomic_init(&output->write_position, 0);
    atomic_init(&output->underrun_count, 0);
    atomic_init(&output->underrun_frames, 0);
    atomic_init(&output->paused, false);
    atomic_init(&output->state, OE_PIPEWIRE_OUTPUT_STATE_UNCONNECTED);

    if (!atomic_is_lock_free(&output->read_position) ||
        !atomic_is_lock_free(&output->write_position) ||
        !atomic_is_lock_free(&output->underrun_count) ||
        !atomic_is_lock_free(&output->underrun_frames) ||
        !atomic_is_lock_free(&output->paused) ||
        !atomic_is_lock_free(&output->state)) {
        oe_set_error(
            error_message,
            error_message_capacity,
            "platform does not provide the lock-free atomics required for real-time audio");
        oe_pipewire_output_cleanup(output);
        return NULL;
    }

    pw_init(NULL, NULL);
    output->pipewire_initialized = true;

    output->thread_loop = pw_thread_loop_new("openemu-audio", NULL);
    if (output->thread_loop == NULL) {
        oe_set_error(
            error_message,
            error_message_capacity,
            "failed to create the PipeWire thread loop");
        oe_pipewire_output_cleanup(output);
        return NULL;
    }

    stream_name = config->stream_name;
    if (stream_name == NULL || stream_name[0] == '\0') {
        stream_name = "OpenLator Game Audio";
    }

    pw_thread_loop_lock(output->thread_loop);
    result = pw_thread_loop_start(output->thread_loop);
    if (result < 0) {
        pw_thread_loop_unlock(output->thread_loop);
        oe_set_error(error_message, error_message_capacity, spa_strerror(result));
        oe_pipewire_output_cleanup(output);
        return NULL;
    }
    output->loop_started = true;

    properties = pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Audio",
        PW_KEY_MEDIA_CATEGORY, "Playback",
        PW_KEY_MEDIA_ROLE, "Game",
        PW_KEY_NODE_NAME, "io.github.nmcmil.OpenLator.audio",
        NULL);
    if (properties == NULL) {
        pw_thread_loop_unlock(output->thread_loop);
        oe_set_error(error_message, error_message_capacity, "out of memory");
        oe_pipewire_output_cleanup(output);
        return NULL;
    }

    output->stream = pw_stream_new_simple(
        pw_thread_loop_get_loop(output->thread_loop),
        stream_name,
        properties,
        &oe_stream_events,
        output);
    /* pw_stream_new_simple() takes ownership of properties, even on failure. */
    if (output->stream == NULL) {
        pw_thread_loop_unlock(output->thread_loop);
        oe_set_error(
            error_message,
            error_message_capacity,
            errno != 0 ? strerror(errno) : "failed to create the PipeWire stream");
        oe_pipewire_output_cleanup(output);
        return NULL;
    }

    format = SPA_AUDIO_INFO_RAW_INIT(
        .format = SPA_AUDIO_FORMAT_F32,
        .rate = config->sample_rate,
        .channels = config->channels);
    if (config->channels == 1) {
        format.position[0] = SPA_AUDIO_CHANNEL_MONO;
    } else if (config->channels == 2) {
        format.position[0] = SPA_AUDIO_CHANNEL_FL;
        format.position[1] = SPA_AUDIO_CHANNEL_FR;
    }
    parameters[0] = spa_format_audio_raw_build(
        &builder,
        SPA_PARAM_EnumFormat,
        &format);
    if (parameters[0] == NULL) {
        pw_thread_loop_unlock(output->thread_loop);
        oe_set_error(error_message, error_message_capacity, "failed to build the audio format");
        oe_pipewire_output_cleanup(output);
        return NULL;
    }

    result = pw_stream_connect(
        output->stream,
        PW_DIRECTION_OUTPUT,
        PW_ID_ANY,
        PW_STREAM_FLAG_AUTOCONNECT |
            PW_STREAM_FLAG_MAP_BUFFERS |
            PW_STREAM_FLAG_RT_PROCESS,
        parameters,
        1);
    pw_thread_loop_unlock(output->thread_loop);

    if (result < 0) {
        oe_set_error(error_message, error_message_capacity, spa_strerror(result));
        oe_pipewire_output_cleanup(output);
        return NULL;
    }

    return output;
}

void oe_pipewire_output_destroy(oe_pipewire_output *output)
{
    if (output != NULL) {
        atomic_store_explicit(&output->paused, true, memory_order_release);
    }
    oe_pipewire_output_cleanup(output);
}

size_t oe_pipewire_output_write(
    oe_pipewire_output *output,
    const float *samples,
    size_t frame_count)
{
    uint64_t write_position;
    uint64_t read_position;
    uint64_t used_frames;
    size_t frames_to_write;
    size_t start;
    size_t first_frames;

    if (output == NULL || samples == NULL || frame_count == 0 ||
        atomic_load_explicit(&output->paused, memory_order_acquire)) {
        return 0;
    }

    write_position = atomic_load_explicit(
        &output->write_position,
        memory_order_relaxed);
    read_position = atomic_load_explicit(
        &output->read_position,
        memory_order_acquire);
    used_frames = write_position - read_position;
    if (used_frames > output->capacity_frames) {
        return 0;
    }

    frames_to_write = output->capacity_frames - (size_t)used_frames;
    if (frames_to_write > frame_count) {
        frames_to_write = frame_count;
    }
    if (frames_to_write == 0) {
        return 0;
    }

    start = (size_t)(write_position % output->capacity_frames);
    first_frames = output->capacity_frames - start;
    if (first_frames > frames_to_write) {
        first_frames = frames_to_write;
    }

    memcpy(
        output->ring + (start * output->channels),
        samples,
        first_frames * output->stride_bytes);
    if (first_frames < frames_to_write) {
        memcpy(
            output->ring,
            samples + (first_frames * output->channels),
            (frames_to_write - first_frames) * output->stride_bytes);
    }

    atomic_store_explicit(
        &output->write_position,
        write_position + frames_to_write,
        memory_order_release);
    return frames_to_write;
}

void oe_pipewire_output_set_paused(oe_pipewire_output *output, bool paused)
{
    if (output != NULL) {
        atomic_store_explicit(&output->paused, paused, memory_order_release);
    }
}

bool oe_pipewire_output_is_paused(const oe_pipewire_output *output)
{
    return output == NULL ||
        atomic_load_explicit(&output->paused, memory_order_acquire);
}

oe_pipewire_output_state oe_pipewire_output_get_state(
    const oe_pipewire_output *output)
{
    if (output == NULL) {
        return OE_PIPEWIRE_OUTPUT_STATE_ERROR;
    }

    return (oe_pipewire_output_state)atomic_load_explicit(
        &output->state,
        memory_order_acquire);
}

size_t oe_pipewire_output_capacity_frames(const oe_pipewire_output *output)
{
    return output != NULL ? output->capacity_frames : 0;
}

void oe_pipewire_output_get_stats(
    const oe_pipewire_output *output,
    oe_pipewire_output_stats *stats)
{
    uint64_t read_position;
    uint64_t write_position;
    uint64_t queued_frames;

    if (stats == NULL) {
        return;
    }

    memset(stats, 0, sizeof(*stats));
    if (output == NULL) {
        return;
    }

    read_position = atomic_load_explicit(
        &output->read_position,
        memory_order_acquire);
    write_position = atomic_load_explicit(
        &output->write_position,
        memory_order_acquire);
    queued_frames = write_position - read_position;
    if (queued_frames > output->capacity_frames) {
        queued_frames = output->capacity_frames;
    }

    stats->queued_frames = (size_t)queued_frames;
    stats->underrun_count = atomic_load_explicit(
        &output->underrun_count,
        memory_order_relaxed);
    stats->underrun_frames = atomic_load_explicit(
        &output->underrun_frames,
        memory_order_relaxed);
}
