/* Copyright (c) 2026 OpenLator contributors */
/* SPDX-License-Identifier: BSD-2-Clause */

#define _POSIX_C_SOURCE 200809L
#include "openlator_core.h"

#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct SmokeState {
    unsigned video_frames;
    unsigned audio_callbacks;
    int invalid_video;
    int invalid_audio;
} SmokeState;

static int video_descriptor_is_valid(const OEVideoDescriptor *descriptor) {
    if (
        descriptor == NULL ||
        descriptor->struct_size < sizeof(*descriptor) ||
        descriptor->render_mode != OE_RENDER_BITMAP ||
        descriptor->pixel_format != OE_PIXEL_RGBA8888 ||
        descriptor->buffer_size.width <= 0 ||
        descriptor->buffer_size.height <= 0 ||
        descriptor->visible_rect.x < 0 ||
        descriptor->visible_rect.y < 0 ||
        descriptor->visible_rect.width <= 0 ||
        descriptor->visible_rect.height <= 0 ||
        descriptor->aspect_size.width <= 0 ||
        descriptor->aspect_size.height <= 0
    ) {
        return 0;
    }
    int64_t visible_right =
        (int64_t)descriptor->visible_rect.x + descriptor->visible_rect.width;
    int64_t visible_bottom =
        (int64_t)descriptor->visible_rect.y + descriptor->visible_rect.height;
    uint64_t minimum_stride = (uint64_t)descriptor->buffer_size.width * 4u;
    return
        visible_right <= descriptor->buffer_size.width &&
        visible_bottom <= descriptor->buffer_size.height &&
        descriptor->bytes_per_row >= minimum_stride;
}

static int audio_descriptor_is_valid(const OEAudioDescriptor *descriptor) {
    return
        descriptor != NULL &&
        descriptor->struct_size >= sizeof(*descriptor) &&
        isfinite(descriptor->sample_rate) &&
        descriptor->sample_rate > 0.0 &&
        descriptor->channel_count == 2 &&
        descriptor->sample_format == OE_AUDIO_FLOAT32_INTERLEAVED;
}

static void video_callback(void *context, const OEVideoFrame *frame) {
    SmokeState *state = context;
    if (
        frame == NULL ||
        frame->struct_size < sizeof(*frame) ||
        frame->pixels == NULL ||
        !video_descriptor_is_valid(&frame->descriptor)
    ) {
        state->invalid_video = 1;
        return;
    }
    uint64_t minimum_bytes =
        (uint64_t)frame->descriptor.bytes_per_row *
        (uint64_t)frame->descriptor.buffer_size.height;
    if ((uint64_t)frame->byte_count < minimum_bytes) {
        state->invalid_video = 1;
        return;
    }
    state->video_frames++;
}

static void audio_callback(void *context, const OEAudioSamples *samples) {
    SmokeState *state = context;
    if (
        samples == NULL ||
        samples->struct_size < sizeof(*samples) ||
        samples->samples == NULL ||
        samples->frame_count == 0 ||
        !audio_descriptor_is_valid(&samples->descriptor)
    ) {
        state->invalid_audio = 1;
        return;
    }
    state->audio_callbacks++;
}

static int fail(
    const char *operation,
    const char *error,
    const OECoreAPI *api,
    OECoreHandle *core,
    void *module
) {
    fprintf(stderr, "%s: %s\n", operation, error != NULL ? error : "failed");
    if (api != NULL && core != NULL) {
        api->destroy(core);
    }
    if (module != NULL) {
        dlclose(module);
    }
    return 1;
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: openemu_core_smoke CORE_MODULE LEGAL_TEST_ROM\n");
        return 64;
    }

    void *module = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (module == NULL) {
        return fail("dlopen", dlerror(), NULL, NULL, NULL);
    }
    dlerror();
    void *entry_symbol = dlsym(
        module,
        OE_LINUX_CORE_ENTRY_POINT
    );
    const char *entry_error = dlerror();
    if (entry_error != NULL) {
        return fail("entry point", entry_error, NULL, NULL, module);
    }
    OECoreEntryPoint entry = NULL;
    _Static_assert(
        sizeof(entry) == sizeof(entry_symbol),
        "POSIX loader function pointers must fit in a dlsym result"
    );
    memcpy(&entry, &entry_symbol, sizeof(entry));
    if (entry == NULL) {
        return fail("entry point", "symbol resolved to NULL", NULL, NULL, module);
    }
    const OECoreAPI *api = entry(OE_LINUX_CORE_ABI_VERSION);
    if (api == NULL || api->abi_version != OE_LINUX_CORE_ABI_VERSION) {
        return fail("ABI negotiation", "incompatible API", NULL, NULL, module);
    }
    const char *test_control = strstr(api->identifier, "BSNES") != NULL
        ? "OESNESButtonA" : "OEGBAButtonA";
    char core_name[128] = {0};
    snprintf(core_name, sizeof(core_name), "%s", api->display_name);

    SmokeState state = {0};
    OECoreHostCallbacks callbacks = {
        .struct_size = sizeof(callbacks),
        .context = &state,
        .video = video_callback,
        .audio = audio_callback,
        .log = NULL,
    };
    char error[512] = {0};
    OECoreHandle *core = NULL;
    if (api->create(&callbacks, &core, error, sizeof(error)) != OE_CORE_OK) {
        return fail("create", error, api, core, module);
    }
    if (api->load_rom(core, argv[2], error, sizeof(error)) != OE_CORE_OK) {
        return fail("load ROM", error, api, core, module);
    }
    /* The cartridge save comes from the host before start and reads back unchanged. */
    static unsigned char battery[32768], readback[65536];
    for (size_t index = 0; index < sizeof(battery); index++) battery[index] = (unsigned char)(index * 13u + 1u);
    size_t battery_size = 0;
    if (api->read_hardware_save == NULL || api->write_hardware_save == NULL ||
        api->read_hardware_save(core, NULL, &battery_size, error, sizeof(error)) != OE_CORE_OK || battery_size != 0 ||
        api->write_hardware_save(core, battery, sizeof(battery), error, sizeof(error)) != OE_CORE_OK) {
        return fail("hardware save", error, api, core, module);
    }
    if (api->start(core, error, sizeof(error)) != OE_CORE_OK) {
        return fail("start", error, api, core, module);
    }
    battery_size = sizeof(readback);
    if (api->read_hardware_save(core, readback, &battery_size, error, sizeof(error)) != OE_CORE_OK ||
        battery_size < sizeof(battery) || memcmp(battery, readback, sizeof(battery)) != 0) {
        return fail("hardware save", "the save did not survive start", api, core, module);
    }
    if (!isfinite(api->frame_rate(core)) || api->frame_rate(core) <= 0.0) {
        return fail("frame rate", "invalid value", api, core, module);
    }
    OEVideoDescriptor video_descriptor = {0};
    if (
        api->video_descriptor(
            core,
            &video_descriptor,
            error,
            sizeof(error)
        ) != OE_CORE_OK ||
        !video_descriptor_is_valid(&video_descriptor)
    ) {
        return fail("video descriptor", error, api, core, module);
    }
    OEAudioDescriptor audio_descriptor = {0};
    if (
        api->audio_descriptor(
            core,
            &audio_descriptor,
            error,
            sizeof(error)
        ) != OE_CORE_OK ||
        !audio_descriptor_is_valid(&audio_descriptor)
    ) {
        return fail("audio descriptor", error, api, core, module);
    }
    if (api->set_input(
            core,
            0,
            test_control,
            1.0f,
            error,
            sizeof(error)
        ) != OE_CORE_OK) {
        return fail("input", error, api, core, module);
    }

    for (unsigned frame = 0; frame < 4; frame++) {
        if (api->execute_frame(core, error, sizeof(error)) != OE_CORE_OK) {
            return fail("execute frame", error, api, core, module);
        }
    }
    if (api->set_input(
            core,
            0,
            test_control,
            0.0f,
            error,
            sizeof(error)
        ) != OE_CORE_OK) {
        return fail("release input", error, api, core, module);
    }

    if (
        state.invalid_video ||
        state.invalid_audio ||
        state.video_frames != 4 ||
        state.audio_callbacks == 0
    ) {
        return fail("frame callbacks", "invalid RGBA video or Float32 stereo audio", api, core, module);
    }

    const unsigned before_pause_video = state.video_frames;
    const unsigned before_pause_audio = state.audio_callbacks;
    if (api->set_paused(core, 1, error, sizeof(error)) != OE_CORE_OK ||
        api->execute_frame(core, error, sizeof(error)) != OE_CORE_OK ||
        state.video_frames != before_pause_video ||
        state.audio_callbacks != before_pause_audio ||
        api->set_paused(core, 0, error, sizeof(error)) != OE_CORE_OK) {
        return fail("pause", error, api, core, module);
    }

    size_t state_size = 0;
    if (api->serialize_state(
            core,
            NULL,
            &state_size,
            error,
            sizeof(error)
        ) != OE_CORE_OK || state_size == 0) {
        return fail("state size", error, api, core, module);
    }
    void *serialized = malloc(state_size);
    if (serialized == NULL) {
        return fail("state allocation", "out of memory", api, core, module);
    }
    if (api->serialize_state(
            core,
            serialized,
            &state_size,
            error,
            sizeof(error)
        ) != OE_CORE_OK || api->deserialize_state(
            core,
            serialized,
            state_size,
            error,
            sizeof(error)
        ) != OE_CORE_OK) {
        free(serialized);
        return fail("state round trip", error, api, core, module);
    }
    free(serialized);

    /* Quiet by default: ten seconds of play write at most a few log lines (mGBA's
     * debug traces once flooded the journal and stalled the player). */
    {
        char path[] = "/tmp/openemu-mgba-log-XXXXXX";
        const int capture = mkstemp(path);
        if (capture < 0) return fail("log capture", "mkstemp", api, core, module);
        fflush(stdout);
        fflush(stderr);
        const int saved_out = dup(1), saved_err = dup(2);
        dup2(capture, 1);
        dup2(capture, 2);
        const char *verbose = getenv("OPENLATOR_CORE_LOG");
        unsigned lines = 0;
        int run_failed = 0;
        for (unsigned frame = 0; frame < 600 && !run_failed; frame++)
            run_failed = api->execute_frame(core, error, sizeof(error)) != OE_CORE_OK;
        fflush(stdout);
        fflush(stderr);
        dup2(saved_out, 1);
        dup2(saved_err, 2);
        close(saved_out);
        close(saved_err);
        FILE *log = fopen(path, "r");
        for (int c; log != NULL && (c = fgetc(log)) != EOF;) lines += c == '\n';
        if (log != NULL) fclose(log);
        close(capture);
        unlink(path);
        if (run_failed) return fail("execute frame", error, api, core, module);
        if ((verbose == NULL || strcmp(verbose, "debug") != 0) && lines > 4) {
            fprintf(stderr, "the core wrote %u log lines in 600 frames\n", lines);
            return fail("log volume", "more than 4 lines", api, core, module);
        }
        printf("log volume: %u lines in 600 frames\n", lines);
    }
    if (api->reset(core, error, sizeof(error)) != OE_CORE_OK ||
        api->stop(core, error, sizeof(error)) != OE_CORE_OK) {
        return fail("reset/stop", error, api, core, module);
    }
    api->destroy(core);
    dlclose(module);

    printf(
        "%s ABI smoke passed: video=%u audio=%u state=%zu\n",
        core_name,
        state.video_frames,
        state.audio_callbacks,
        state_size
    );
    return 0;
}
