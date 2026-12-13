/*
 Copyright (c) 2016, Jeffrey Pfau
 Copyright (c) 2026 OpenLator contributors

 Redistribution and use in source and binary forms, with or without
 modification, are permitted provided that the following conditions are met:
     * Redistributions of source code must retain the above copyright
       notice, this list of conditions and the following disclaimer.
     * Redistributions in binary form must reproduce the above copyright
       notice, this list of conditions and the following disclaimer in the
       documentation and/or other materials provided with the distribution.

 THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
 LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 POSSIBILITY OF SUCH DAMAGE.
 */
/* SPDX-License-Identifier: BSD-2-Clause */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "openemu_mgba_core.h"
#include "openlator_core_log.h"

/* Installed mGBA builds use this generated header to publish build flags. */
#if defined(__has_include)
#if __has_include(<mgba/flags.h>)
#include <mgba/flags.h>
#endif
#endif

#include <mgba/core/blip_buf.h>
#include <mgba/core/core.h>
#include <mgba/core/log.h>
#include <mgba/core/serialize.h>
#include <mgba/gba/core.h>
#include <mgba/internal/gba/input.h>
#include <mgba-util/vfs.h>

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef OE_MGBA_ENGINE_VERSION
#define OE_MGBA_ENGINE_VERSION "unknown"
#endif

#define OE_MGBA_AUDIO_SAMPLE_RATE 32768.0
#define OE_MGBA_AUDIO_BUFFER_FRAMES 1024u
#define OE_MGBA_CHANNEL_COUNT 2u

struct OECoreHandle {
    OECoreHostCallbacks callbacks;
    struct mCore *engine;
    color_t *engine_pixels;
    uint8_t *rgba_pixels;
    int16_t *audio_s16;
    float *audio_f32;
    size_t pixel_count;
    size_t audio_capacity;
    unsigned width;
    unsigned height;
    uint64_t sequence;
    double rate;
    uint8_t config_initialized;
    uint8_t engine_initialized;
    uint8_t loaded;
    uint8_t running;
    uint8_t paused;
    /* The cartridge save (SRAM, flash or EEPROM, plus mGBA's RTC trailer), held in
     * memory; the host owns the file. mGBA owns the VFile once given it (it closes
     * the one it replaces and the last one on unload), so this pointer is borrowed. */
    struct VFile *save;
    uint8_t save_attached;
};

typedef struct GBAControl {
    const char *name;
    enum GBAKey key;
} GBAControl;

static const GBAControl gba_controls[] = {
    {"OEGBAButtonUp", GBA_KEY_UP},
    {"OEGBAButtonDown", GBA_KEY_DOWN},
    {"OEGBAButtonLeft", GBA_KEY_LEFT},
    {"OEGBAButtonRight", GBA_KEY_RIGHT},
    {"OEGBAButtonA", GBA_KEY_A},
    {"OEGBAButtonB", GBA_KEY_B},
    {"OEGBAButtonL", GBA_KEY_L},
    {"OEGBAButtonR", GBA_KEY_R},
    {"OEGBAButtonStart", GBA_KEY_START},
    {"OEGBAButtonSelect", GBA_KEY_SELECT},
};

static void clear_error(char *error, size_t size) {
    if (error != NULL && size > 0) error[0] = '\0';
}

static void set_error(char *error, size_t size, const char *message) {
    if (error != NULL && size > 0) snprintf(error, size, "%s", message);
}

#ifdef COLOR_16_BIT
static uint8_t expand_5_to_8(uint16_t component) {
    return (uint8_t)((component << 3) | (component >> 2));
}

#ifdef COLOR_5_6_5
static uint8_t expand_6_to_8(uint16_t component) {
    return (uint8_t)((component << 2) | (component >> 4));
}
#endif
#endif

static void convert_video_to_rgba(OECoreHandle *core) {
    size_t i;
    for (i = 0; i < core->pixel_count; ++i) {
        const color_t source = core->engine_pixels[i];
        uint8_t *destination = &core->rgba_pixels[i * 4u];
#ifdef COLOR_16_BIT
        destination[0] = expand_5_to_8((uint16_t)(source & 0x1Fu));
#ifdef COLOR_5_6_5
        destination[1] = expand_6_to_8((uint16_t)((source >> 5) & 0x3Fu));
        destination[2] = expand_5_to_8((uint16_t)((source >> 11) & 0x1Fu));
#else
        destination[1] = expand_5_to_8((uint16_t)((source >> 5) & 0x1Fu));
        destination[2] = expand_5_to_8((uint16_t)((source >> 10) & 0x1Fu));
#endif
#else
        destination[0] = (uint8_t)(source & 0xFFu);
        destination[1] = (uint8_t)((source >> 8) & 0xFFu);
        destination[2] = (uint8_t)((source >> 16) & 0xFFu);
#endif
        destination[3] = 0xFFu;
    }
}

static OEVideoDescriptor video_descriptor_value(const OECoreHandle *core) {
    OEVideoDescriptor descriptor;
    memset(&descriptor, 0, sizeof(descriptor));
    descriptor.struct_size = sizeof(descriptor);
    descriptor.render_mode = OE_RENDER_BITMAP;
    descriptor.buffer_size = (OEIntSize){(int32_t)core->width, (int32_t)core->height};
    descriptor.visible_rect = (OEIntRect){0, 0, (int32_t)core->width, (int32_t)core->height};
    descriptor.aspect_size = (OEIntSize){3, 2};
    descriptor.pixel_format = OE_PIXEL_RGBA8888;
    descriptor.bytes_per_row = core->width * 4u;
    return descriptor;
}

static OEAudioDescriptor audio_descriptor_value(void) {
    OEAudioDescriptor descriptor;
    memset(&descriptor, 0, sizeof(descriptor));
    descriptor.struct_size = sizeof(descriptor);
    descriptor.sample_rate = OE_MGBA_AUDIO_SAMPLE_RATE;
    descriptor.channel_count = OE_MGBA_CHANNEL_COUNT;
    descriptor.sample_format = OE_AUDIO_FLOAT32_INTERLEAVED;
    return descriptor;
}

static void configure_audio(OECoreHandle *core) {
    const double clock_rate = (double)core->engine->frequency(core->engine);
    blip_set_rates(core->engine->getAudioChannel(core->engine, 0), clock_rate, OE_MGBA_AUDIO_SAMPLE_RATE);
    blip_set_rates(core->engine->getAudioChannel(core->engine, 1), clock_rate, OE_MGBA_AUDIO_SAMPLE_RATE);
}

static int ensure_audio_capacity(OECoreHandle *core, size_t frame_count) {
    int16_t *new_s16;
    float *new_f32;
    size_t sample_count;

    if (frame_count <= core->audio_capacity) return 1;
    if (frame_count > SIZE_MAX / OE_MGBA_CHANNEL_COUNT) return 0;
    sample_count = frame_count * OE_MGBA_CHANNEL_COUNT;
    if (sample_count > SIZE_MAX / sizeof(*new_s16) || sample_count > SIZE_MAX / sizeof(*new_f32)) return 0;

    new_s16 = malloc(sample_count * sizeof(*new_s16));
    new_f32 = malloc(sample_count * sizeof(*new_f32));
    if (new_s16 == NULL || new_f32 == NULL) {
        free(new_s16);
        free(new_f32);
        return 0;
    }

    free(core->audio_s16);
    free(core->audio_f32);
    core->audio_s16 = new_s16;
    core->audio_f32 = new_f32;
    core->audio_capacity = frame_count;
    return 1;
}

static void destroy_handle(OECoreHandle *core) {
    if (core == NULL) return;
    if (core->engine != NULL) {
        if (core->config_initialized) mCoreConfigDeinit(&core->engine->config);
        if (core->engine_initialized) core->engine->deinit(core->engine);
        else free(core->engine);
    }
    free(core->engine_pixels);
    free(core->rgba_pixels);
    free(core->audio_s16);
    free(core->audio_f32);
    free(core);
}

/* mGBA logs every category at debug level by default (DMA and BIOS traces at
 * thousands of lines a minute). Only warnings and errors pass unless
 * OPENLATOR_CORE_LOG=debug, rate-limited and never blocking (openlator_core_log.h). */
static OECoreLogState mgba_log_state = OE_CORE_LOG_STATE_INIT;
static void mgba_log(struct mLogger *logger, int category, enum mLogLevel level, const char *format, va_list arguments) {
    (void)logger;
    /* GAME_ERROR is the game doing something odd ("Invalid DMA source address",
     * "Invalid video register"), often dozens at once: debug detail, not a warning. */
    const int severity = (level & (mLOG_FATAL | mLOG_ERROR)) ? OE_CORE_LOG_ERROR
                       : (level & mLOG_WARN) ? OE_CORE_LOG_WARN
                       : (level & mLOG_INFO) ? OE_CORE_LOG_INFO : OE_CORE_LOG_DEBUG;
    if (!oe_core_log_wanted(&mgba_log_state, severity)) return;
    if (severity == OE_CORE_LOG_WARN && !oe_core_log_verbose(&mgba_log_state)) {
        /* Warnings: at most a few a minute from each category (the core thread logs). */
        static unsigned in_window[64];
        static time_t window;
        const time_t now = time(NULL);
        if (now - window >= 60) {memset(in_window, 0, sizeof(in_window)); window = now;}
        if (in_window[(unsigned)category % 64]++ >= 3) return;
    }
    char tag[64];
    const char *name = mLogCategoryName(category);
    snprintf(tag, sizeof(tag), "mGBA %s", name != NULL ? name : "core");
    oe_core_log_vemit(&mgba_log_state, tag, severity, format, arguments);
}
static struct mLogger mgba_logger = {.log = mgba_log, .filter = NULL};

static OECoreResult mgba_create(
    const OECoreHostCallbacks *callbacks,
    OECoreHandle **out_core,
    char *error,
    size_t error_size
) {
    OECoreHandle *core;
    struct mCoreOptions options;
    size_t pixel_count;

    clear_error(error, error_size);
    if (out_core != NULL) *out_core = NULL;
    if (callbacks == NULL || out_core == NULL || callbacks->struct_size < OE_CORE_HOST_CALLBACKS_V1_SIZE) {
        set_error(error, error_size, "Invalid mGBA host callbacks");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }

    core = calloc(1, sizeof(*core));
    if (core == NULL) {
        set_error(error, error_size, "Could not allocate the mGBA adapter");
        return OE_CORE_ERROR_INTERNAL;
    }
    /* An older host passes the shorter v1 table; never read past it. */
    memcpy(&core->callbacks, callbacks, callbacks->struct_size < sizeof(core->callbacks) ? callbacks->struct_size : sizeof(core->callbacks));
    core->rate = 1.0;

    mLogSetDefaultLogger(&mgba_logger);
    core->engine = GBACoreCreate();
    if (core->engine == NULL) {
        set_error(error, error_size, "mGBA could not create a GBA engine");
        destroy_handle(core);
        return OE_CORE_ERROR_INTERNAL;
    }

    mCoreInitConfig(core->engine, NULL);
    core->config_initialized = 1;
    memset(&options, 0, sizeof(options));
    options.useBios = true;
    options.sampleRate = (unsigned)OE_MGBA_AUDIO_SAMPLE_RATE;
    options.audioBuffers = OE_MGBA_AUDIO_BUFFER_FRAMES;
    mCoreConfigLoadDefaults(&core->engine->config, &options);

    if (!core->engine->init(core->engine)) {
        set_error(error, error_size, "mGBA could not initialize its GBA engine");
        destroy_handle(core);
        return OE_CORE_ERROR_INTERNAL;
    }
    core->engine_initialized = 1;

    core->engine->desiredVideoDimensions(core->engine, &core->width, &core->height);
    if (core->width == 0 || core->height == 0 || core->width > INT32_MAX || core->height > INT32_MAX ||
        core->width > UINT32_MAX / 4u || core->width > SIZE_MAX / core->height) {
        set_error(error, error_size, "mGBA reported invalid video dimensions");
        destroy_handle(core);
        return OE_CORE_ERROR_INTERNAL;
    }
    pixel_count = (size_t)core->width * core->height;
    if (pixel_count > SIZE_MAX / sizeof(*core->engine_pixels) || pixel_count > SIZE_MAX / 4u) {
        set_error(error, error_size, "mGBA video dimensions overflow the host address space");
        destroy_handle(core);
        return OE_CORE_ERROR_INTERNAL;
    }

    core->pixel_count = pixel_count;
    core->engine_pixels = calloc(pixel_count, sizeof(*core->engine_pixels));
    core->rgba_pixels = calloc(pixel_count, 4u);
    if (core->engine_pixels == NULL || core->rgba_pixels == NULL ||
        !ensure_audio_capacity(core, OE_MGBA_AUDIO_BUFFER_FRAMES)) {
        set_error(error, error_size, "Could not allocate mGBA video or audio buffers");
        destroy_handle(core);
        return OE_CORE_ERROR_INTERNAL;
    }

    core->engine->setVideoBuffer(core->engine, core->engine_pixels, core->width);
    core->engine->setAudioBufferSize(core->engine, OE_MGBA_AUDIO_BUFFER_FRAMES);
    configure_audio(core);

    *out_core = core;
    return OE_CORE_OK;
}

static void mgba_destroy(OECoreHandle *core) {
    destroy_handle(core);
}

static OECoreResult mgba_load_rom(OECoreHandle *core, const char *path, char *error, size_t error_size) {
    clear_error(error, error_size);
    if (core == NULL || path == NULL || path[0] == '\0') {
        set_error(error, error_size, "A non-empty ROM path is required");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    if (core->loaded) {
        set_error(error, error_size, "This mGBA instance already has a ROM loaded");
        return OE_CORE_ERROR_INVALID_STATE;
    }
    if (!mCoreLoadFile(core->engine, path)) {
        set_error(error, error_size, "mGBA could not open the ROM as a Game Boy Advance image");
        return OE_CORE_ERROR_IO;
    }

    /* No save is opened beside the ROM: the host supplies it (write_hardware_save)
     * before start, and start attaches an empty one otherwise. */
    core->engine->reset(core->engine);
    core->engine->setKeys(core->engine, 0);
    configure_audio(core);
    core->loaded = 1;
    core->sequence = 0;
    return OE_CORE_OK;
}

static OECoreResult mgba_start(OECoreHandle *core, char *error, size_t error_size) {
    clear_error(error, error_size);
    if (core == NULL) {
        set_error(error, error_size, "mGBA is not initialized");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    if (!core->loaded) {
        set_error(error, error_size, "Load a GBA ROM before starting mGBA");
        return OE_CORE_ERROR_INVALID_STATE;
    }
    if (!core->save_attached) {
        struct VFile *save = VFileMemChunk(NULL, 0);
        if (save == NULL || !core->engine->loadSave(core->engine, save)) {
            if (save != NULL) save->close(save);
            set_error(error, error_size, "mGBA could not prepare the game's save");
            return OE_CORE_ERROR_INTERNAL;
        }
        core->save = save;
        core->save_attached = 1;
        core->engine->reset(core->engine);
    }
    core->running = 1;
    core->paused = 0;
    return OE_CORE_OK;
}

static OECoreResult mgba_stop(OECoreHandle *core, char *error, size_t error_size) {
    clear_error(error, error_size);
    if (core == NULL) {
        set_error(error, error_size, "mGBA is not initialized");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    core->running = 0;
    return OE_CORE_OK;
}

static OECoreResult mgba_reset(OECoreHandle *core, char *error, size_t error_size) {
    clear_error(error, error_size);
    if (core == NULL) {
        set_error(error, error_size, "mGBA is not initialized");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    if (!core->loaded) {
        set_error(error, error_size, "mGBA cannot reset before loading a ROM");
        return OE_CORE_ERROR_INVALID_STATE;
    }
    core->engine->reset(core->engine);
    core->engine->setKeys(core->engine, 0);
    configure_audio(core);
    core->sequence = 0;
    return OE_CORE_OK;
}

static OECoreResult mgba_execute_frame(OECoreHandle *core, char *error, size_t error_size) {
    struct blip_t *left;
    struct blip_t *right;
    int left_available;
    int right_available;
    int left_read;
    int right_read;
    size_t frame_count;
    size_t sample_count;
    size_t i;

    clear_error(error, error_size);
    if (core == NULL || !core->running) {
        set_error(error, error_size, "mGBA is not running");
        return OE_CORE_ERROR_INVALID_STATE;
    }
    if (core->paused) return OE_CORE_OK;

    core->engine->runFrame(core->engine);
    left = core->engine->getAudioChannel(core->engine, 0);
    right = core->engine->getAudioChannel(core->engine, 1);
    left_available = blip_samples_avail(left);
    right_available = blip_samples_avail(right);
    if (left_available < 0 || right_available < 0) {
        set_error(error, error_size, "mGBA reported an invalid audio sample count");
        return OE_CORE_ERROR_INTERNAL;
    }
    frame_count = (size_t)(left_available > right_available ? left_available : right_available);
    if (!ensure_audio_capacity(core, frame_count)) {
        set_error(error, error_size, "Could not grow the mGBA audio callback buffer");
        return OE_CORE_ERROR_INTERNAL;
    }

    sample_count = frame_count * OE_MGBA_CHANNEL_COUNT;
    memset(core->audio_s16, 0, sample_count * sizeof(*core->audio_s16));
    left_read = blip_read_samples(left, core->audio_s16, left_available, 1);
    right_read = blip_read_samples(right, core->audio_s16 + 1, right_available, 1);
    if (left_read < 0 || right_read < 0) {
        set_error(error, error_size, "mGBA could not drain its audio channels");
        return OE_CORE_ERROR_INTERNAL;
    }
    frame_count = (size_t)(left_read > right_read ? left_read : right_read);
    sample_count = frame_count * OE_MGBA_CHANNEL_COUNT;
    for (i = 0; i < sample_count; ++i) core->audio_f32[i] = core->audio_s16[i] / 32768.0f;

    convert_video_to_rgba(core);
    if (core->callbacks.video != NULL) {
        OEVideoFrame frame;
        memset(&frame, 0, sizeof(frame));
        frame.struct_size = sizeof(frame);
        frame.pixels = core->rgba_pixels;
        frame.byte_count = core->pixel_count * 4u;
        frame.descriptor = video_descriptor_value(core);
        frame.sequence = core->sequence;
        core->callbacks.video(core->callbacks.context, &frame);
    }
    if (core->callbacks.audio != NULL && frame_count > 0) {
        OEAudioSamples samples;
        memset(&samples, 0, sizeof(samples));
        samples.struct_size = sizeof(samples);
        samples.samples = core->audio_f32;
        samples.frame_count = (uint32_t)frame_count;
        samples.descriptor = audio_descriptor_value();
        core->callbacks.audio(core->callbacks.context, &samples);
    }

    core->sequence += 1;
    return OE_CORE_OK;
}

static OECoreResult mgba_set_paused(OECoreHandle *core, uint8_t paused, char *error, size_t error_size) {
    clear_error(error, error_size);
    if (core == NULL) {
        set_error(error, error_size, "mGBA is not initialized");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    core->paused = paused != 0;
    return OE_CORE_OK;
}

static OECoreResult mgba_set_rate(OECoreHandle *core, double rate, char *error, size_t error_size) {
    clear_error(error, error_size);
    if (core == NULL || !isfinite(rate) || rate <= 0.0 || rate > 16.0) {
        set_error(error, error_size, "Emulation rate must be greater than zero and no more than 16x");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    core->rate = rate;
    return OE_CORE_OK;
}

static double mgba_frame_rate(const OECoreHandle *core) {
    double base_rate;
    if (core == NULL || core->engine == NULL) return 59.727500569606;
    base_rate = core->engine->frequency(core->engine) / (double)core->engine->frameCycles(core->engine);
    return base_rate * core->rate;
}

static OECoreResult mgba_video_descriptor(
    const OECoreHandle *core,
    OEVideoDescriptor *descriptor,
    char *error,
    size_t error_size
) {
    clear_error(error, error_size);
    if (core == NULL || descriptor == NULL) {
        set_error(error, error_size, "Invalid mGBA video descriptor destination");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    *descriptor = video_descriptor_value(core);
    return OE_CORE_OK;
}

static OECoreResult mgba_audio_descriptor(
    const OECoreHandle *core,
    OEAudioDescriptor *descriptor,
    char *error,
    size_t error_size
) {
    clear_error(error, error_size);
    if (core == NULL || descriptor == NULL) {
        set_error(error, error_size, "Invalid mGBA audio descriptor destination");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    *descriptor = audio_descriptor_value();
    return OE_CORE_OK;
}

static OECoreResult mgba_set_input(
    OECoreHandle *core,
    uint32_t player,
    const char *logical_control,
    float value,
    char *error,
    size_t error_size
) {
    size_t i;
    uint32_t key_mask = 0;

    clear_error(error, error_size);
    if (core == NULL || logical_control == NULL || !isfinite(value)) {
        set_error(error, error_size, "Invalid mGBA input event");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    /* OpenEmu data currently contains both zero- and one-based player indices. */
    if (player > 1) {
        set_error(error, error_size, "Game Boy Advance supports one local player");
        return OE_CORE_ERROR_UNSUPPORTED;
    }
    for (i = 0; i < sizeof(gba_controls) / sizeof(gba_controls[0]); ++i) {
        if (strcmp(logical_control, gba_controls[i].name) == 0) {
            key_mask = 1u << gba_controls[i].key;
            break;
        }
    }
    if (key_mask == 0) {
        set_error(error, error_size, "Unknown Game Boy Advance logical control");
        return OE_CORE_ERROR_UNSUPPORTED;
    }

    if (value > 0.5f) core->engine->addKeys(core->engine, key_mask);
    else core->engine->clearKeys(core->engine, key_mask);
    return OE_CORE_OK;
}

static OECoreResult mgba_serialize_state(
    OECoreHandle *core,
    void *buffer,
    size_t *in_out_size,
    char *error,
    size_t error_size
) {
    struct VFile *state_file;
    ssize_t signed_size;
    size_t required_size;
    void *mapped_state;

    clear_error(error, error_size);
    if (core == NULL || in_out_size == NULL) {
        set_error(error, error_size, "Invalid mGBA save-state buffer");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    if (!core->loaded) {
        set_error(error, error_size, "mGBA cannot save state before loading a ROM");
        return OE_CORE_ERROR_INVALID_STATE;
    }

    state_file = VFileMemChunk(NULL, 0);
    if (state_file == NULL || !mCoreSaveStateNamed(core->engine, state_file, SAVESTATE_SAVEDATA)) {
        if (state_file != NULL) state_file->close(state_file);
        set_error(error, error_size, "mGBA could not serialize the current state");
        return OE_CORE_ERROR_INTERNAL;
    }
    signed_size = state_file->size(state_file);
    if (signed_size <= 0) {
        state_file->close(state_file);
        set_error(error, error_size, "mGBA produced an empty save state");
        return OE_CORE_ERROR_INTERNAL;
    }
    required_size = (size_t)signed_size;
    if (buffer == NULL) {
        *in_out_size = required_size;
        state_file->close(state_file);
        return OE_CORE_OK;
    }
    if (*in_out_size < required_size) {
        *in_out_size = required_size;
        state_file->close(state_file);
        set_error(error, error_size, "The mGBA save-state buffer is too small");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }

    mapped_state = state_file->map(state_file, required_size, MAP_READ);
    if (mapped_state == NULL) {
        state_file->close(state_file);
        set_error(error, error_size, "mGBA could not map its in-memory save state");
        return OE_CORE_ERROR_INTERNAL;
    }
    memcpy(buffer, mapped_state, required_size);
    state_file->unmap(state_file, mapped_state, required_size);
    state_file->close(state_file);
    *in_out_size = required_size;
    return OE_CORE_OK;
}

static OECoreResult mgba_deserialize_state(
    OECoreHandle *core,
    const void *buffer,
    size_t size,
    char *error,
    size_t error_size
) {
    struct VFile *state_file;
    int loaded;

    clear_error(error, error_size);
    if (core == NULL || buffer == NULL || size == 0) {
        set_error(error, error_size, "Invalid mGBA save state");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    if (!core->loaded) {
        set_error(error, error_size, "mGBA cannot load state before loading a ROM");
        return OE_CORE_ERROR_INVALID_STATE;
    }

    state_file = VFileFromConstMemory(buffer, size);
    if (state_file == NULL) {
        set_error(error, error_size, "mGBA could not open the in-memory save state");
        return OE_CORE_ERROR_INTERNAL;
    }
    loaded = mCoreLoadStateNamed(core->engine, state_file, SAVESTATE_SAVEDATA);
    state_file->close(state_file);
    if (!loaded) {
        set_error(error, error_size, "The mGBA save state is invalid or incompatible with this ROM");
        return OE_CORE_ERROR_INCOMPATIBLE_ABI;
    }
    return OE_CORE_OK;
}

static OECoreResult mgba_read_hardware_save(
    OECoreHandle *core, void *buffer, size_t *in_out_size, char *error, size_t error_size
) {
    clear_error(error, error_size);
    if (core == NULL || in_out_size == NULL) return OE_CORE_ERROR_INVALID_ARGUMENT;
    if (!core->loaded) return OE_CORE_ERROR_INVALID_STATE;
    const ssize_t length = core->save != NULL ? core->save->size(core->save) : 0;
    const size_t size = length > 0 ? (size_t)length : 0u;
    if (buffer == NULL || size == 0) {
        *in_out_size = size;
        return OE_CORE_OK;
    }
    if (*in_out_size < size) {
        *in_out_size = size;
        set_error(error, error_size, "The save buffer is too small");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    /* The engine writes through its mapping; reading leaves its file position as it was. */
    const off_t position = core->save->seek(core->save, 0, SEEK_CUR);
    core->save->seek(core->save, 0, SEEK_SET);
    const ssize_t read = core->save->read(core->save, buffer, size);
    core->save->seek(core->save, position, SEEK_SET);
    if (read < 0 || (size_t)read != size) {
        set_error(error, error_size, "mGBA could not read the game's save");
        return OE_CORE_ERROR_IO;
    }
    *in_out_size = size;
    return OE_CORE_OK;
}

static OECoreResult mgba_write_hardware_save(
    OECoreHandle *core, const void *buffer, size_t size, char *error, size_t error_size
) {
    clear_error(error, error_size);
    if (core == NULL || (buffer == NULL && size > 0)) return OE_CORE_ERROR_INVALID_ARGUMENT;
    if (!core->loaded) return OE_CORE_ERROR_INVALID_STATE;
    if (core->running) {
        set_error(error, error_size, "Give mGBA the game's save before it starts");
        return OE_CORE_ERROR_INVALID_STATE;
    }
    struct VFile *save = VFileMemChunk(buffer, size);
    if (save == NULL || !core->engine->loadSave(core->engine, save)) {
        if (save != NULL) save->close(save);
        set_error(error, error_size, "mGBA could not load the game's save");
        return OE_CORE_ERROR_IO;
    }
    core->save = save;
    core->save_attached = 1;
    core->engine->reset(core->engine);
    return OE_CORE_OK;
}

static const OECoreAPI mgba_api = {
    .struct_size = sizeof(OECoreAPI),
    .abi_version = OE_LINUX_CORE_ABI_VERSION,
    .identifier = "org.openemu.mGBA",
    .display_name = "mGBA",
    .core_version = OE_MGBA_ENGINE_VERSION,
    .create = mgba_create,
    .destroy = mgba_destroy,
    .load_rom = mgba_load_rom,
    .start = mgba_start,
    .stop = mgba_stop,
    .reset = mgba_reset,
    .execute_frame = mgba_execute_frame,
    .set_paused = mgba_set_paused,
    .set_rate = mgba_set_rate,
    .frame_rate = mgba_frame_rate,
    .video_descriptor = mgba_video_descriptor,
    .audio_descriptor = mgba_audio_descriptor,
    .set_input = mgba_set_input,
    .serialize_state = mgba_serialize_state,
    .deserialize_state = mgba_deserialize_state,
    .read_hardware_save = mgba_read_hardware_save,
    .write_hardware_save = mgba_write_hardware_save,
};

const OECoreAPI *oe_mgba_core_get_api(uint32_t host_abi_version) {
    return host_abi_version == OE_LINUX_CORE_ABI_VERSION ? &mgba_api : NULL;
}

const OECoreAPI *oe_linux_core_get_api(uint32_t host_abi_version) {
    return oe_mgba_core_get_api(host_abi_version);
}
