// Copyright (c) 2026 OpenLator contributors
// SPDX-License-Identifier: BSD-3-Clause

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "openlator_core.h"
#include "openlator_core_log.h"
#include <stdarg.h>

#include <dlfcn.h>
#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef OE_BSNES_LIBRETRO_PATH
#define OE_BSNES_LIBRETRO_PATH "/usr/lib64/libretro/bsnes_mercury_performance_libretro.so"
#endif

#define RETRO_API_VERSION 1u
#define RETRO_DEVICE_JOYPAD 1u
#define RETRO_ENVIRONMENT_GET_CAN_DUPE 3u
#define RETRO_ENVIRONMENT_SET_PERFORMANCE_LEVEL 8u
#define RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY 9u
#define RETRO_ENVIRONMENT_SET_PIXEL_FORMAT 10u
#define RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS 11u
#define RETRO_ENVIRONMENT_GET_VARIABLE 15u
#define RETRO_ENVIRONMENT_SET_VARIABLES 16u
#define RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE 17u
#define RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY 31u
#define RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION 52u
#define RETRO_ENVIRONMENT_GET_LOG_INTERFACE 27u

enum retro_pixel_format {
    RETRO_PIXEL_FORMAT_0RGB1555 = 0,
    RETRO_PIXEL_FORMAT_XRGB8888 = 1,
    RETRO_PIXEL_FORMAT_RGB565 = 2
};

struct retro_system_info {
    const char *library_name;
    const char *library_version;
    const char *valid_extensions;
    bool need_fullpath;
    bool block_extract;
};

struct retro_game_geometry {
    unsigned base_width, base_height, max_width, max_height;
    float aspect_ratio;
};

struct retro_system_timing { double fps, sample_rate; };
struct retro_system_av_info {
    struct retro_game_geometry geometry;
    struct retro_system_timing timing;
};

struct retro_game_info {
    const char *path;
    const void *data;
    size_t size;
    const char *meta;
};

struct retro_variable { const char *key; const char *value; };
struct retro_option { char *key; char *value; };

typedef bool (*retro_environment_t)(unsigned, void *);
typedef void (*retro_video_refresh_t)(const void *, unsigned, unsigned, size_t);
typedef void (*retro_audio_sample_t)(int16_t, int16_t);
typedef size_t (*retro_audio_sample_batch_t)(const int16_t *, size_t);
typedef void (*retro_input_poll_t)(void);
typedef int16_t (*retro_input_state_t)(unsigned, unsigned, unsigned, unsigned);

struct OECoreHandle {
    OECoreHostCallbacks callbacks;
    void *library;
    uint8_t *rom;
    size_t rom_size;
    char *rom_path;
    uint8_t *rgba;
    size_t rgba_capacity;
    float *audio;
    size_t audio_capacity;
    enum retro_pixel_format pixel_format;
    struct retro_system_av_info av;
    uint64_t sequence;
    int16_t inputs[8][16];
    struct retro_option options[128];
    size_t option_count;
    bool initialized;
    bool loaded;
    bool running;
    bool paused;

    void (*set_environment)(retro_environment_t);
    void (*set_video_refresh)(retro_video_refresh_t);
    void (*set_audio_sample)(retro_audio_sample_t);
    void (*set_audio_sample_batch)(retro_audio_sample_batch_t);
    void (*set_input_poll)(retro_input_poll_t);
    void (*set_input_state)(retro_input_state_t);
    void (*init)(void);
    void (*deinit)(void);
    unsigned (*api_version)(void);
    void (*get_system_info)(struct retro_system_info *);
    void (*get_system_av_info)(struct retro_system_av_info *);
    void (*reset)(void);
    void (*run)(void);
    size_t (*serialize_size)(void);
    bool (*serialize)(void *, size_t);
    bool (*unserialize)(const void *, size_t);
    bool (*load_game)(const struct retro_game_info *);
    void (*unload_game)(void);
    void *(*get_memory_data)(unsigned);
    size_t (*get_memory_size)(unsigned);
};

static OECoreHandle *active_core;

static void clear_error(char *error, size_t size) {
    if (error != NULL && size > 0) error[0] = '\0';
}

static void set_error(char *error, size_t size, const char *message) {
    if (error != NULL && size > 0) snprintf(error, size, "%s", message);
}

static bool reserve(void **storage, size_t *capacity, size_t bytes) {
    if (bytes <= *capacity) return true;
    void *replacement = realloc(*storage, bytes);
    if (replacement == NULL) return false;
    *storage = replacement;
    *capacity = bytes;
    return true;
}

/* The engine's messages: warnings and errors only (OPENLATOR_CORE_LOG=debug for
 * all), rate-limited and never blocking. Without this interface the engine
 * prints straight to stderr. */
static OECoreLogState bsnes_log_state = OE_CORE_LOG_STATE_INIT;
static void bsnes_log(int level, const char *format, ...) {
    const int severity = level >= 3 ? OE_CORE_LOG_ERROR : level == 2 ? OE_CORE_LOG_WARN : level == 1 ? OE_CORE_LOG_INFO : OE_CORE_LOG_DEBUG;
    if (format == NULL || !oe_core_log_wanted(&bsnes_log_state, severity)) return;
    va_list arguments;
    va_start(arguments, format);
    oe_core_log_vemit(&bsnes_log_state, "bsnes", severity, format, arguments);
    va_end(arguments);
}
struct oe_bsnes_log_callback {void (*log)(int, const char *, ...);};
static bool environment_callback(unsigned command, void *data) {
    if (active_core == NULL) return false;
    switch (command) {
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        if (data == NULL) return false;
        ((struct oe_bsnes_log_callback *)data)->log = bsnes_log;
        return true;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE:
        if (data != NULL) *(bool *)data = true;
        return data != NULL;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        if (data == NULL) return false;
        active_core->pixel_format = *(const enum retro_pixel_format *)data;
        return active_core->pixel_format == RETRO_PIXEL_FORMAT_XRGB8888 ||
               active_core->pixel_format == RETRO_PIXEL_FORMAT_RGB565 ||
               active_core->pixel_format == RETRO_PIXEL_FORMAT_0RGB1555;
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
    case RETRO_ENVIRONMENT_SET_PERFORMANCE_LEVEL:
        return true;
    case RETRO_ENVIRONMENT_SET_VARIABLES: {
        const struct retro_variable *variables = data;
        if (variables == NULL) return false;
        for (size_t index = 0; index < active_core->option_count; index++) {
            free(active_core->options[index].key);
            free(active_core->options[index].value);
        }
        active_core->option_count = 0;
        while (variables->key != NULL && variables->value != NULL &&
               active_core->option_count < 128) {
            const char *choices = strchr(variables->value, ';');
            if (choices != NULL) {
                choices++;
                while (*choices == ' ') choices++;
                const char *end = strchr(choices, '|');
                size_t length = end != NULL ? (size_t)(end - choices) : strlen(choices);
                struct retro_option *option =
                    &active_core->options[active_core->option_count];
                option->key = strdup(variables->key);
                option->value = malloc(length + 1u);
                if (option->key != NULL && option->value != NULL) {
                    memcpy(option->value, choices, length);
                    option->value[length] = '\0';
                    active_core->option_count++;
                } else {
                    free(option->key);
                    free(option->value);
                    option->key = NULL;
                    option->value = NULL;
                }
            }
            variables++;
        }
        return true;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable *variable = data;
        if (variable == NULL || variable->key == NULL) return false;
        variable->value = NULL;
        for (size_t index = 0; index < active_core->option_count; index++) {
            if (strcmp(variable->key, active_core->options[index].key) == 0) {
                variable->value = active_core->options[index].value;
                return true;
            }
        }
        return false;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        if (data != NULL) *(bool *)data = false;
        return data != NULL;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: {
        const char *directory = getenv("OE_BSNES_SYSTEM_DIRECTORY");
        if (data == NULL || directory == NULL || directory[0] == '\0') return false;
        *(const char **)data = directory;
        return true;
    }
    case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
        if (data != NULL) *(unsigned *)data = 0;
        return data != NULL;
    default:
        return false;
    }
}

static void video_callback(const void *data, unsigned width, unsigned height, size_t pitch) {
    OECoreHandle *core = active_core;
    if (core == NULL || data == NULL || width == 0 || height == 0 ||
        width > 8192 || height > 8192 || width > SIZE_MAX / height) return;
    const size_t pixels = (size_t)width * height;
    if (pixels > SIZE_MAX / 4u || !reserve(
            (void **)&core->rgba, &core->rgba_capacity, pixels * 4u)) return;
    for (unsigned y = 0; y < height; y++) {
        const uint8_t *source = (const uint8_t *)data + (size_t)y * pitch;
        uint8_t *destination = core->rgba + (size_t)y * width * 4u;
        for (unsigned x = 0; x < width; x++) {
            uint8_t red, green, blue;
            if (core->pixel_format == RETRO_PIXEL_FORMAT_XRGB8888) {
                uint32_t pixel;
                memcpy(&pixel, source + (size_t)x * 4u, sizeof(pixel));
                red = (uint8_t)((pixel >> 16) & 0xffu);
                green = (uint8_t)((pixel >> 8) & 0xffu);
                blue = (uint8_t)(pixel & 0xffu);
            } else {
                uint16_t pixel;
                memcpy(&pixel, source + (size_t)x * 2u, sizeof(pixel));
                if (core->pixel_format == RETRO_PIXEL_FORMAT_RGB565) {
                    red = (uint8_t)((((pixel >> 11) & 31u) * 255u) / 31u);
                    green = (uint8_t)((((pixel >> 5) & 63u) * 255u) / 63u);
                    blue = (uint8_t)(((pixel & 31u) * 255u) / 31u);
                } else {
                    red = (uint8_t)((((pixel >> 10) & 31u) * 255u) / 31u);
                    green = (uint8_t)((((pixel >> 5) & 31u) * 255u) / 31u);
                    blue = (uint8_t)(((pixel & 31u) * 255u) / 31u);
                }
            }
            destination[(size_t)x * 4u] = red;
            destination[(size_t)x * 4u + 1u] = green;
            destination[(size_t)x * 4u + 2u] = blue;
            destination[(size_t)x * 4u + 3u] = 255u;
        }
    }
    core->av.geometry.base_width = width;
    core->av.geometry.base_height = height;
    if (core->callbacks.video != NULL) {
        OEVideoFrame frame = {0};
        frame.struct_size = sizeof(frame);
        frame.pixels = core->rgba;
        frame.byte_count = pixels * 4u;
        frame.sequence = core->sequence;
        frame.descriptor.struct_size = sizeof(frame.descriptor);
        frame.descriptor.render_mode = OE_RENDER_BITMAP;
        frame.descriptor.buffer_size = (OEIntSize){(int32_t)width, (int32_t)height};
        frame.descriptor.visible_rect = (OEIntRect){0, 0, (int32_t)width, (int32_t)height};
        frame.descriptor.aspect_size = (OEIntSize){4, 3};
        frame.descriptor.pixel_format = OE_PIXEL_RGBA8888;
        frame.descriptor.bytes_per_row = width * 4u;
        core->callbacks.video(core->callbacks.context, &frame);
    }
}

static size_t audio_batch_callback(const int16_t *data, size_t frames) {
    OECoreHandle *core = active_core;
    if (core == NULL || data == NULL || frames == 0 || frames > UINT32_MAX ||
        frames > SIZE_MAX / (2u * sizeof(float))) return 0;
    const size_t samples = frames * 2u;
    if (!reserve((void **)&core->audio, &core->audio_capacity,
                 samples * sizeof(float))) return 0;
    for (size_t index = 0; index < samples; index++)
        core->audio[index] = (float)data[index] / 32768.0f;
    if (core->callbacks.audio != NULL) {
        OEAudioSamples output = {0};
        output.struct_size = sizeof(output);
        output.samples = core->audio;
        output.frame_count = (uint32_t)frames;
        output.descriptor.struct_size = sizeof(output.descriptor);
        output.descriptor.sample_rate = core->av.timing.sample_rate;
        output.descriptor.channel_count = 2;
        output.descriptor.sample_format = OE_AUDIO_FLOAT32_INTERLEAVED;
        core->callbacks.audio(core->callbacks.context, &output);
    }
    return frames;
}

static void audio_sample_callback(int16_t left, int16_t right) {
    int16_t samples[2] = {left, right};
    (void)audio_batch_callback(samples, 1);
}

static void input_poll_callback(void) {}

static int16_t input_state_callback(
    unsigned port, unsigned device, unsigned index, unsigned id
) {
    (void)index;
    if (active_core == NULL || device != RETRO_DEVICE_JOYPAD ||
        port >= 8 || id >= 16) return 0;
    return active_core->inputs[port][id];
}

static bool symbol(void *library, const char *name, void *destination, size_t size) {
    void *address = dlsym(library, name);
    if (address == NULL || size != sizeof(address)) return false;
    memcpy(destination, &address, size);
    return true;
}

#define LOAD(core, member, name) \
    symbol((core)->library, (name), &(core)->member, sizeof((core)->member))

static void destroy_handle(OECoreHandle *core) {
    if (core == NULL) return;
    if (active_core == core) active_core = NULL;
    if (core->loaded) {
        active_core = core;
        core->unload_game();
        core->loaded = false;
        active_core = NULL;
    }
    if (core->initialized) core->deinit();
    if (core->library != NULL) dlclose(core->library);
    free(core->rom);
    free(core->rom_path);
    free(core->rgba);
    free(core->audio);
    for (size_t index = 0; index < core->option_count; index++) {
        free(core->options[index].key);
        free(core->options[index].value);
    }
    free(core);
}

static OECoreResult bsnes_create(
    const OECoreHostCallbacks *callbacks, OECoreHandle **out_core,
    char *error, size_t error_size
) {
    clear_error(error, error_size);
    if (callbacks == NULL || out_core == NULL ||
        callbacks->struct_size < OE_CORE_HOST_CALLBACKS_V1_SIZE) {
        set_error(error, error_size, "Invalid bsnes host callbacks");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    if (active_core != NULL) {
        set_error(error, error_size, "The libretro bsnes engine supports one active instance");
        return OE_CORE_ERROR_INVALID_STATE;
    }
    OECoreHandle *core = calloc(1, sizeof(*core));
    if (core == NULL) return OE_CORE_ERROR_INTERNAL;
    /* An older host passes the shorter v1 table; never read past it. */
    memcpy(&core->callbacks, callbacks, callbacks->struct_size < sizeof(core->callbacks) ? callbacks->struct_size : sizeof(core->callbacks));
    core->pixel_format = RETRO_PIXEL_FORMAT_0RGB1555;
    const char *path = getenv("OE_BSNES_LIBRETRO_PATH");
    if (path == NULL || path[0] == '\0') path = OE_BSNES_LIBRETRO_PATH;
    core->library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (core->library == NULL) {
        set_error(error, error_size, dlerror());
        destroy_handle(core);
        return OE_CORE_ERROR_IO;
    }
    if (!LOAD(core, set_environment, "retro_set_environment") ||
        !LOAD(core, set_video_refresh, "retro_set_video_refresh") ||
        !LOAD(core, set_audio_sample, "retro_set_audio_sample") ||
        !LOAD(core, set_audio_sample_batch, "retro_set_audio_sample_batch") ||
        !LOAD(core, set_input_poll, "retro_set_input_poll") ||
        !LOAD(core, set_input_state, "retro_set_input_state") ||
        !LOAD(core, init, "retro_init") || !LOAD(core, deinit, "retro_deinit") ||
        !LOAD(core, api_version, "retro_api_version") ||
        !LOAD(core, get_system_info, "retro_get_system_info") ||
        !LOAD(core, get_system_av_info, "retro_get_system_av_info") ||
        !LOAD(core, reset, "retro_reset") || !LOAD(core, run, "retro_run") ||
        !LOAD(core, serialize_size, "retro_serialize_size") ||
        !LOAD(core, serialize, "retro_serialize") ||
        !LOAD(core, unserialize, "retro_unserialize") ||
        !LOAD(core, load_game, "retro_load_game") ||
        !LOAD(core, unload_game, "retro_unload_game") ||
        !LOAD(core, get_memory_data, "retro_get_memory_data") ||
        !LOAD(core, get_memory_size, "retro_get_memory_size")) {
        set_error(error, error_size, "Fedora's bsnes libretro core is missing required symbols");
        destroy_handle(core);
        return OE_CORE_ERROR_INCOMPATIBLE_ABI;
    }
    if (core->api_version() != RETRO_API_VERSION) {
        set_error(error, error_size, "Unsupported libretro API version");
        destroy_handle(core);
        return OE_CORE_ERROR_INCOMPATIBLE_ABI;
    }
    active_core = core;
    core->set_environment(environment_callback);
    core->set_video_refresh(video_callback);
    core->set_audio_sample(audio_sample_callback);
    core->set_audio_sample_batch(audio_batch_callback);
    core->set_input_poll(input_poll_callback);
    core->set_input_state(input_state_callback);
    core->init();
    core->initialized = true;
    active_core = NULL;
    *out_core = core;
    return OE_CORE_OK;
}

static void bsnes_destroy(OECoreHandle *core) { destroy_handle(core); }

static OECoreResult bsnes_load_rom(
    OECoreHandle *core, const char *path, char *error, size_t error_size
) {
    clear_error(error, error_size);
    if (core == NULL || path == NULL || path[0] == '\0' || core->loaded) {
        set_error(error, error_size, "A new bsnes instance and readable ROM path are required");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    FILE *file = fopen(path, "rb");
    if (file == NULL || fseek(file, 0, SEEK_END) != 0) {
        if (file != NULL) fclose(file);
        set_error(error, error_size, "Could not open the SNES ROM");
        return OE_CORE_ERROR_IO;
    }
    long length = ftell(file);
    if (length <= 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        set_error(error, error_size, "The SNES ROM is empty or unreadable");
        return OE_CORE_ERROR_IO;
    }
    core->rom_size = (size_t)length;
    core->rom = malloc(core->rom_size);
    if (core->rom == NULL || fread(core->rom, 1, core->rom_size, file) != core->rom_size) {
        fclose(file);
        set_error(error, error_size, "Could not read the SNES ROM");
        return OE_CORE_ERROR_IO;
    }
    fclose(file);
    core->rom_path = strdup(path);
    struct retro_game_info game = {path, core->rom, core->rom_size, NULL};
    active_core = core;
    bool loaded = core->load_game(&game);
    if (loaded) core->get_system_av_info(&core->av);
    active_core = NULL;
    if (!loaded || !isfinite(core->av.timing.fps) || core->av.timing.fps <= 0 ||
        !isfinite(core->av.timing.sample_rate) || core->av.timing.sample_rate <= 0) {
        set_error(error, error_size, "bsnes rejected the ROM or reported invalid timing");
        return OE_CORE_ERROR_IO;
    }
    core->loaded = true;
    return OE_CORE_OK;
}

static OECoreResult bsnes_start(OECoreHandle *core, char *error, size_t size) {
    clear_error(error, size);
    if (core == NULL || !core->loaded) return OE_CORE_ERROR_INVALID_STATE;
    core->running = true;
    core->paused = false;
    return OE_CORE_OK;
}

static OECoreResult bsnes_stop(OECoreHandle *core, char *error, size_t size) {
    clear_error(error, size);
    if (core == NULL) return OE_CORE_ERROR_INVALID_ARGUMENT;
    core->running = false;
    return OE_CORE_OK;
}

static OECoreResult bsnes_reset(OECoreHandle *core, char *error, size_t size) {
    clear_error(error, size);
    if (core == NULL || !core->loaded) return OE_CORE_ERROR_INVALID_STATE;
    active_core = core;
    core->reset();
    active_core = NULL;
    core->sequence = 0;
    return OE_CORE_OK;
}

static OECoreResult bsnes_execute(OECoreHandle *core, char *error, size_t size) {
    clear_error(error, size);
    if (core == NULL || !core->running) return OE_CORE_ERROR_INVALID_STATE;
    if (core->paused) return OE_CORE_OK;
    active_core = core;
    core->run();
    active_core = NULL;
    core->sequence++;
    return OE_CORE_OK;
}

static OECoreResult bsnes_pause(OECoreHandle *core, uint8_t paused, char *error, size_t size) {
    clear_error(error, size);
    if (core == NULL) return OE_CORE_ERROR_INVALID_ARGUMENT;
    core->paused = paused != 0;
    return OE_CORE_OK;
}

static OECoreResult bsnes_rate(OECoreHandle *core, double rate, char *error, size_t size) {
    clear_error(error, size);
    if (core == NULL || !isfinite(rate) || fabs(rate - 1.0) > 0.0001) {
        set_error(error, size, "bsnes currently supports the normal emulation rate");
        return OE_CORE_ERROR_UNSUPPORTED;
    }
    return OE_CORE_OK;
}

static double bsnes_frame_rate(const OECoreHandle *core) {
    return core != NULL && core->av.timing.fps > 0 ? core->av.timing.fps : 60.0988;
}

static OECoreResult bsnes_video_descriptor(
    const OECoreHandle *core, OEVideoDescriptor *value, char *error, size_t size
) {
    clear_error(error, size);
    if (core == NULL || value == NULL) return OE_CORE_ERROR_INVALID_ARGUMENT;
    unsigned width = core->av.geometry.base_width != 0 ? core->av.geometry.base_width : 256;
    unsigned height = core->av.geometry.base_height != 0 ? core->av.geometry.base_height : 224;
    *value = (OEVideoDescriptor){0};
    value->struct_size = sizeof(*value);
    value->render_mode = OE_RENDER_BITMAP;
    value->buffer_size = (OEIntSize){(int32_t)width, (int32_t)height};
    value->visible_rect = (OEIntRect){0, 0, (int32_t)width, (int32_t)height};
    value->aspect_size = (OEIntSize){4, 3};
    value->pixel_format = OE_PIXEL_RGBA8888;
    value->bytes_per_row = width * 4u;
    return OE_CORE_OK;
}

static OECoreResult bsnes_audio_descriptor(
    const OECoreHandle *core, OEAudioDescriptor *value, char *error, size_t size
) {
    clear_error(error, size);
    if (core == NULL || value == NULL) return OE_CORE_ERROR_INVALID_ARGUMENT;
    *value = (OEAudioDescriptor){0};
    value->struct_size = sizeof(*value);
    value->sample_rate = core->av.timing.sample_rate > 0 ? core->av.timing.sample_rate : 48000;
    value->channel_count = 2;
    value->sample_format = OE_AUDIO_FLOAT32_INTERLEAVED;
    return OE_CORE_OK;
}

typedef struct SNESControl { const char *name; unsigned id; } SNESControl;
static const SNESControl snes_controls[] = {
    {"OESNESButtonB", 0}, {"OESNESButtonY", 1},
    {"OESNESButtonSelect", 2}, {"OESNESButtonStart", 3},
    {"OESNESButtonUp", 4}, {"OESNESButtonDown", 5},
    {"OESNESButtonLeft", 6}, {"OESNESButtonRight", 7},
    {"OESNESButtonA", 8}, {"OESNESButtonX", 9},
    {"OESNESButtonTriggerLeft", 10}, {"OESNESButtonTriggerRight", 11}
};

static OECoreResult bsnes_input(
    OECoreHandle *core, uint32_t player, const char *control, float value,
    char *error, size_t size
) {
    clear_error(error, size);
    if (core == NULL || control == NULL || !isfinite(value) || player >= 8)
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    for (size_t index = 0; index < sizeof(snes_controls) / sizeof(snes_controls[0]); index++) {
        if (strcmp(control, snes_controls[index].name) == 0) {
            core->inputs[player][snes_controls[index].id] = value > 0.5f ? 1 : 0;
            return OE_CORE_OK;
        }
    }
    set_error(error, size, "Unknown Super Nintendo logical control");
    return OE_CORE_ERROR_UNSUPPORTED;
}

static OECoreResult bsnes_serialize(
    OECoreHandle *core, void *buffer, size_t *in_out_size, char *error, size_t size
) {
    clear_error(error, size);
    if (core == NULL || !core->loaded || in_out_size == NULL)
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    size_t required = core->serialize_size();
    if (required == 0) return OE_CORE_ERROR_UNSUPPORTED;
    if (buffer == NULL || *in_out_size < required) {
        *in_out_size = required;
        return buffer == NULL ? OE_CORE_OK : OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    if (!core->serialize(buffer, required)) {
        set_error(error, size, "bsnes could not serialize the current state");
        return OE_CORE_ERROR_INTERNAL;
    }
    *in_out_size = required;
    return OE_CORE_OK;
}

static OECoreResult bsnes_unserialize(
    OECoreHandle *core, const void *buffer, size_t bytes, char *error, size_t size
) {
    clear_error(error, size);
    if (core == NULL || !core->loaded || buffer == NULL || bytes == 0)
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    if (!core->unserialize(buffer, bytes)) {
        set_error(error, size, "The bsnes save state is invalid or incompatible");
        return OE_CORE_ERROR_INCOMPATIBLE_ABI;
    }
    return OE_CORE_OK;
}

/* Cartridge SRAM is RETRO_MEMORY_SAVE_RAM. The host owns the file. */
static OECoreResult bsnes_read_hardware_save(
    OECoreHandle *core, void *buffer, size_t *in_out_size, char *error, size_t error_size
) {
    clear_error(error, error_size);
    if (core == NULL || in_out_size == NULL) return OE_CORE_ERROR_INVALID_ARGUMENT;
    if (!core->loaded) return OE_CORE_ERROR_INVALID_STATE;
    const size_t size = core->get_memory_size(0);
    const void *data = core->get_memory_data(0);
    if (size == 0 || data == NULL) {
        *in_out_size = 0;
        return OE_CORE_OK;
    }
    if (buffer == NULL) {
        *in_out_size = size;
        return OE_CORE_OK;
    }
    if (*in_out_size < size) {
        *in_out_size = size;
        set_error(error, error_size, "The save buffer is too small");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    memcpy(buffer, data, size);
    *in_out_size = size;
    return OE_CORE_OK;
}

static OECoreResult bsnes_write_hardware_save(
    OECoreHandle *core, const void *buffer, size_t length, char *error, size_t error_size
) {
    clear_error(error, error_size);
    if (core == NULL || (buffer == NULL && length > 0)) return OE_CORE_ERROR_INVALID_ARGUMENT;
    if (!core->loaded) return OE_CORE_ERROR_INVALID_STATE;
    const size_t size = core->get_memory_size(0);
    void *data = core->get_memory_data(0);
    if (size == 0 || data == NULL) return OE_CORE_OK;
    memcpy(data, buffer, length < size ? length : size);
    return OE_CORE_OK;
}

static const OECoreAPI api = {
    .struct_size = sizeof(OECoreAPI), .abi_version = OE_LINUX_CORE_ABI_VERSION,
    .identifier = "org.openemu.BSNES", .display_name = "bsnes Mercury",
    .core_version = "20240513git60c204c", .create = bsnes_create,
    .destroy = bsnes_destroy, .load_rom = bsnes_load_rom, .start = bsnes_start,
    .stop = bsnes_stop, .reset = bsnes_reset, .execute_frame = bsnes_execute,
    .set_paused = bsnes_pause, .set_rate = bsnes_rate,
    .frame_rate = bsnes_frame_rate, .video_descriptor = bsnes_video_descriptor,
    .audio_descriptor = bsnes_audio_descriptor, .set_input = bsnes_input,
    .serialize_state = bsnes_serialize, .deserialize_state = bsnes_unserialize,
    .read_hardware_save = bsnes_read_hardware_save, .write_hardware_save = bsnes_write_hardware_save
};

const OECoreAPI *oe_linux_core_get_api(uint32_t host_abi_version) {
    return host_abi_version == OE_LINUX_CORE_ABI_VERSION ? &api : NULL;
}
