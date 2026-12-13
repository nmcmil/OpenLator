// Copyright (c) 2026 OpenLator contributors
// SPDX-License-Identifier: BSD-3-Clause

#include "openemu_test_pattern_core.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_WIDTH 320
#define TEST_HEIGHT 180
#define TEST_CHANNELS 2
#define TEST_SAMPLES_PER_FRAME 800
#define TEST_STATE_MAGIC 0x4F455450u

struct OECoreHandle {
    OECoreHostCallbacks callbacks;
    uint8_t *pixels;
    float audio[TEST_SAMPLES_PER_FRAME * TEST_CHANNELS];
    uint64_t frame;
    double phase;
    double rate;
    uint32_t buttons;
    uint8_t loaded;
    uint8_t running;
    uint8_t paused;
    /* A stand-in cartridge save: every input change is written into it. */
    uint8_t battery[64];
};

typedef struct TestState {
    uint32_t magic;
    uint32_t version;
    uint64_t frame;
    double phase;
    double rate;
    uint32_t buttons;
} TestState;

static void set_error(char *error, size_t size, const char *message) {
    if (error != NULL && size > 0) snprintf(error, size, "%s", message);
}

static OEVideoDescriptor video_descriptor_value(void) {
    OEVideoDescriptor descriptor;
    memset(&descriptor, 0, sizeof(descriptor));
    descriptor.struct_size = sizeof(descriptor);
    descriptor.render_mode = OE_RENDER_BITMAP;
    descriptor.buffer_size = (OEIntSize){TEST_WIDTH, TEST_HEIGHT};
    descriptor.visible_rect = (OEIntRect){0, 0, TEST_WIDTH, TEST_HEIGHT};
    descriptor.aspect_size = (OEIntSize){16, 9};
    descriptor.pixel_format = OE_PIXEL_RGBA8888;
    descriptor.bytes_per_row = TEST_WIDTH * 4;
    return descriptor;
}

static OEAudioDescriptor audio_descriptor_value(void) {
    OEAudioDescriptor descriptor;
    memset(&descriptor, 0, sizeof(descriptor));
    descriptor.struct_size = sizeof(descriptor);
    descriptor.sample_rate = 48000.0;
    descriptor.channel_count = TEST_CHANNELS;
    descriptor.sample_format = OE_AUDIO_FLOAT32_INTERLEAVED;
    return descriptor;
}

static OECoreResult test_create(const OECoreHostCallbacks *callbacks, OECoreHandle **out_core, char *error, size_t error_size) {
    if (callbacks == NULL || out_core == NULL || callbacks->struct_size < OE_CORE_HOST_CALLBACKS_V1_SIZE) {
        set_error(error, error_size, "Invalid TestPatternCore host callbacks");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    OECoreHandle *core = calloc(1, sizeof(OECoreHandle));
    if (core == NULL) {
        set_error(error, error_size, "Could not allocate TestPatternCore");
        return OE_CORE_ERROR_INTERNAL;
    }
    core->pixels = malloc(TEST_WIDTH * TEST_HEIGHT * 4);
    if (core->pixels == NULL) {
        free(core);
        set_error(error, error_size, "Could not allocate TestPatternCore framebuffer");
        return OE_CORE_ERROR_INTERNAL;
    }
    /* An older host passes the shorter v1 table; never read past it. */
    memcpy(&core->callbacks, callbacks, callbacks->struct_size < sizeof(core->callbacks) ? callbacks->struct_size : sizeof(core->callbacks));
    core->rate = 1.0;
    *out_core = core;
    return OE_CORE_OK;
}

static void test_destroy(OECoreHandle *core) {
    if (core == NULL) return;
    free(core->pixels);
    free(core);
}

static OECoreResult test_load_rom(OECoreHandle *core, const char *path, char *error, size_t error_size) {
    (void)path;
    if (core == NULL) {
        set_error(error, error_size, "TestPatternCore is not initialized");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    core->loaded = 1;
    return OE_CORE_OK;
}

static OECoreResult test_start(OECoreHandle *core, char *error, size_t error_size) {
    if (core == NULL || !core->loaded) {
        set_error(error, error_size, "TestPatternCore must load a source before starting");
        return OE_CORE_ERROR_INVALID_STATE;
    }
    core->running = 1;
    core->paused = 0;
    return OE_CORE_OK;
}

static OECoreResult test_stop(OECoreHandle *core, char *error, size_t error_size) {
    if (core == NULL) {
        set_error(error, error_size, "TestPatternCore is not initialized");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    core->running = 0;
    return OE_CORE_OK;
}

static OECoreResult test_reset(OECoreHandle *core, char *error, size_t error_size) {
    if (core == NULL) {
        set_error(error, error_size, "TestPatternCore is not initialized");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    core->frame = 0;
    core->phase = 0;
    core->buttons = 0;
    return OE_CORE_OK;
}

static void render_frame(OECoreHandle *core) {
    const uint32_t pulse = (uint32_t)(core->frame % 255);
    for (int y = 0; y < TEST_HEIGHT; y++) {
        for (int x = 0; x < TEST_WIDTH; x++) {
            size_t offset = (size_t)(y * TEST_WIDTH + x) * 4;
            const int checker = ((x / 24) + (y / 24)) & 1;
            core->pixels[offset + 0] = (uint8_t)((x + pulse) & 0xFF);
            core->pixels[offset + 1] = (uint8_t)((y * 2 + (checker ? 50 : 0)) & 0xFF);
            core->pixels[offset + 2] = (uint8_t)(checker ? 210 : 70);
            core->pixels[offset + 3] = 255;
        }
    }
    if (core->buttons != 0) {
        for (int y = 58; y < 122; y++) {
            for (int x = 128; x < 192; x++) {
                size_t offset = (size_t)(y * TEST_WIDTH + x) * 4;
                core->pixels[offset + 0] = 255;
                core->pixels[offset + 1] = 214;
                core->pixels[offset + 2] = 46;
                core->pixels[offset + 3] = 255;
            }
        }
    }
    /* The held buttons, readable from the frame: an 18-cell strip, white where set. */
    if (core->buttons != 0) {
        for (int bit = 0; bit < 18; bit++) {
            const uint8_t value = (core->buttons >> bit) & 1u ? 255 : 0;
            for (int y = 0; y < 4; y++) for (int x = bit * 4; x < bit * 4 + 4; x++) {
                size_t offset = (size_t)(y * TEST_WIDTH + x) * 4;
                core->pixels[offset + 0] = value; core->pixels[offset + 1] = value; core->pixels[offset + 2] = value;
            }
        }
    }
}

static void render_audio(OECoreHandle *core) {
    const double frequency = core->buttons != 0 ? 660.0 : 440.0;
    const double phase_step = (2.0 * 3.14159265358979323846 * frequency) / 48000.0;
    for (int frame = 0; frame < TEST_SAMPLES_PER_FRAME; frame++) {
        const float sample = (float)(sin(core->phase) * 0.08);
        core->audio[frame * 2] = sample;
        core->audio[frame * 2 + 1] = sample;
        core->phase += phase_step;
        if (core->phase >= 2.0 * 3.14159265358979323846) core->phase -= 2.0 * 3.14159265358979323846;
    }
}

static OECoreResult test_execute_frame(OECoreHandle *core, char *error, size_t error_size) {
    if (core == NULL || !core->running) {
        set_error(error, error_size, "TestPatternCore is not running");
        return OE_CORE_ERROR_INVALID_STATE;
    }
    if (core->paused) return OE_CORE_OK;
    render_frame(core);
    render_audio(core);

    if (core->callbacks.video != NULL) {
        OEVideoFrame frame;
        memset(&frame, 0, sizeof(frame));
        frame.struct_size = sizeof(frame);
        frame.pixels = core->pixels;
        frame.byte_count = TEST_WIDTH * TEST_HEIGHT * 4;
        frame.descriptor = video_descriptor_value();
        frame.sequence = core->frame;
        core->callbacks.video(core->callbacks.context, &frame);
    }
    if (core->callbacks.audio != NULL) {
        OEAudioSamples samples;
        memset(&samples, 0, sizeof(samples));
        samples.struct_size = sizeof(samples);
        samples.samples = core->audio;
        samples.frame_count = TEST_SAMPLES_PER_FRAME;
        samples.descriptor = audio_descriptor_value();
        core->callbacks.audio(core->callbacks.context, &samples);
    }
    core->frame += 1;
    return OE_CORE_OK;
}

static OECoreResult test_set_paused(OECoreHandle *core, uint8_t paused, char *error, size_t error_size) {
    if (core == NULL) {
        set_error(error, error_size, "TestPatternCore is not initialized");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    core->paused = paused != 0;
    return OE_CORE_OK;
}

static OECoreResult test_set_rate(OECoreHandle *core, double rate, char *error, size_t error_size) {
    if (core == NULL || rate <= 0.0 || rate > 16.0) {
        set_error(error, error_size, "Emulation rate must be greater than zero and no more than 16x");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    core->rate = rate;
    return OE_CORE_OK;
}

static double test_frame_rate(const OECoreHandle *core) {
    return core == NULL ? 60.0 : 60.0 * core->rate;
}

static OECoreResult test_video_descriptor(const OECoreHandle *core, OEVideoDescriptor *descriptor, char *error, size_t error_size) {
    if (core == NULL || descriptor == NULL) {
        set_error(error, error_size, "Invalid video descriptor destination");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    *descriptor = video_descriptor_value();
    return OE_CORE_OK;
}

static OECoreResult test_audio_descriptor(const OECoreHandle *core, OEAudioDescriptor *descriptor, char *error, size_t error_size) {
    if (core == NULL || descriptor == NULL) {
        set_error(error, error_size, "Invalid audio descriptor destination");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    *descriptor = audio_descriptor_value();
    return OE_CORE_OK;
}

static OECoreResult test_set_input(OECoreHandle *core, uint32_t player, const char *logical_control, float value, char *error, size_t error_size) {
    if (core == NULL || logical_control == NULL || player > 3) {
        set_error(error, error_size, "Invalid TestPatternCore input");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    uint32_t bit = 0;
    /* The synthetic fixture also answers to NES names, so touch skins can be driven
     * end to end; left and right are player one only (bits 16 and 17). */
    if (strcmp(logical_control, "TestButtonA") == 0 || strcmp(logical_control, "OENESButtonA") == 0) bit = 1u;
    else if (strcmp(logical_control, "TestButtonB") == 0 || strcmp(logical_control, "OENESButtonB") == 0) bit = 2u;
    else if (strcmp(logical_control, "TestUp") == 0 || strcmp(logical_control, "OENESButtonUp") == 0) bit = 4u;
    else if (strcmp(logical_control, "TestDown") == 0 || strcmp(logical_control, "OENESButtonDown") == 0) bit = 8u;
    else if (player == 0 && strcmp(logical_control, "OENESButtonLeft") == 0) bit = 1u << 16;
    else if (player == 0 && strcmp(logical_control, "OENESButtonRight") == 0) bit = 1u << 17;
    else return OE_CORE_OK;
    if (bit < (1u << 16)) bit <<= (player * 4);
    const uint32_t before = core->buttons;
    if (value > 0.5f) core->buttons |= bit;
    else core->buttons &= ~bit;
    if (core->buttons != before) {
        core->battery[0] = (uint8_t)core->buttons;
        core->battery[1]++;
    }
    return OE_CORE_OK;
}

static OECoreResult test_serialize_state(OECoreHandle *core, void *buffer, size_t *in_out_size, char *error, size_t error_size) {
    if (core == NULL || in_out_size == NULL) {
        set_error(error, error_size, "Invalid save-state buffer");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    if (buffer == NULL || *in_out_size < sizeof(TestState)) {
        *in_out_size = sizeof(TestState);
        return buffer == NULL ? OE_CORE_OK : OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    TestState state = {TEST_STATE_MAGIC, 1, core->frame, core->phase, core->rate, core->buttons};
    memcpy(buffer, &state, sizeof(state));
    *in_out_size = sizeof(state);
    return OE_CORE_OK;
}

static OECoreResult test_deserialize_state(OECoreHandle *core, const void *buffer, size_t size, char *error, size_t error_size) {
    if (core == NULL || buffer == NULL || size != sizeof(TestState)) {
        set_error(error, error_size, "Invalid TestPatternCore save state");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    TestState state;
    memcpy(&state, buffer, sizeof(state));
    if (state.magic != TEST_STATE_MAGIC || state.version != 1) {
        set_error(error, error_size, "Incompatible TestPatternCore save state");
        return OE_CORE_ERROR_INCOMPATIBLE_ABI;
    }
    core->frame = state.frame;
    core->phase = state.phase;
    core->rate = state.rate;
    core->buttons = state.buttons;
    return OE_CORE_OK;
}

static OECoreResult test_read_hardware_save(OECoreHandle *core, void *buffer, size_t *in_out_size, char *error, size_t error_size) {
    if (core == NULL || in_out_size == NULL) {
        set_error(error, error_size, "Invalid hardware save buffer");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    if (buffer == NULL) {
        *in_out_size = sizeof(core->battery);
        return OE_CORE_OK;
    }
    if (*in_out_size < sizeof(core->battery)) {
        *in_out_size = sizeof(core->battery);
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    memcpy(buffer, core->battery, sizeof(core->battery));
    *in_out_size = sizeof(core->battery);
    return OE_CORE_OK;
}

static OECoreResult test_write_hardware_save(OECoreHandle *core, const void *buffer, size_t size, char *error, size_t error_size) {
    if (core == NULL || (buffer == NULL && size > 0)) {
        set_error(error, error_size, "Invalid hardware save");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    memset(core->battery, 0, sizeof(core->battery));
    memcpy(core->battery, buffer, size < sizeof(core->battery) ? size : sizeof(core->battery));
    return OE_CORE_OK;
}

static const OECoreAPI test_api = {
    .struct_size = sizeof(OECoreAPI),
    .abi_version = OE_LINUX_CORE_ABI_VERSION,
    .identifier = "org.openemu.test-pattern",
    .display_name = "Test Pattern",
    .core_version = "1.0.0",
    .create = test_create,
    .destroy = test_destroy,
    .load_rom = test_load_rom,
    .start = test_start,
    .stop = test_stop,
    .reset = test_reset,
    .execute_frame = test_execute_frame,
    .set_paused = test_set_paused,
    .set_rate = test_set_rate,
    .frame_rate = test_frame_rate,
    .video_descriptor = test_video_descriptor,
    .audio_descriptor = test_audio_descriptor,
    .set_input = test_set_input,
    .serialize_state = test_serialize_state,
    .deserialize_state = test_deserialize_state,
    .read_hardware_save = test_read_hardware_save,
    .write_hardware_save = test_write_hardware_save,
};

const OECoreAPI *oe_test_pattern_core_get_api(uint32_t host_abi_version) {
    return host_abi_version == OE_LINUX_CORE_ABI_VERSION ? &test_api : NULL;
}
