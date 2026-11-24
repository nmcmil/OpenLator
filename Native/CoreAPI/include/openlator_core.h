// Copyright (c) 2026 OpenLator contributors
// SPDX-License-Identifier: BSD-3-Clause

#ifndef OPENLATOR_CORE_H
#define OPENLATOR_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OE_LINUX_CORE_ABI_VERSION 1u
#define OE_LINUX_CORE_ENTRY_POINT "oe_linux_core_get_api"

typedef struct OECoreHandle OECoreHandle;

typedef enum OECoreResult {
    OE_CORE_OK = 0,
    OE_CORE_ERROR_INVALID_ARGUMENT = 1,
    OE_CORE_ERROR_INCOMPATIBLE_ABI = 2,
    OE_CORE_ERROR_INVALID_STATE = 3,
    OE_CORE_ERROR_IO = 4,
    OE_CORE_ERROR_UNSUPPORTED = 5,
    OE_CORE_ERROR_INTERNAL = 6
} OECoreResult;

typedef enum OERenderMode {
    OE_RENDER_BITMAP = 1,
    OE_RENDER_OPENGL = 2
} OERenderMode;

typedef enum OEPixelFormat {
    OE_PIXEL_RGBA8888 = 1,
    OE_PIXEL_BGRA8888 = 2,
    OE_PIXEL_RGB565 = 3
} OEPixelFormat;

typedef enum OEAudioSampleFormat {
    OE_AUDIO_FLOAT32_INTERLEAVED = 1,
    OE_AUDIO_SIGNED_16_INTERLEAVED = 2
} OEAudioSampleFormat;

typedef struct OEIntSize {
    int32_t width;
    int32_t height;
} OEIntSize;

typedef struct OEIntRect {
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
} OEIntRect;

typedef struct OEVideoDescriptor {
    uint32_t struct_size;
    OERenderMode render_mode;
    OEIntSize buffer_size;
    OEIntRect visible_rect;
    OEIntSize aspect_size;
    OEPixelFormat pixel_format;
    uint32_t bytes_per_row;
} OEVideoDescriptor;

typedef struct OEVideoFrame {
    uint32_t struct_size;
    const void *pixels;
    size_t byte_count;
    OEVideoDescriptor descriptor;
    uint64_t sequence;
} OEVideoFrame;

typedef struct OEAudioDescriptor {
    uint32_t struct_size;
    double sample_rate;
    uint32_t channel_count;
    OEAudioSampleFormat sample_format;
} OEAudioDescriptor;

typedef struct OEAudioSamples {
    uint32_t struct_size;
    const void *samples;
    uint32_t frame_count;
    OEAudioDescriptor descriptor;
} OEAudioSamples;

typedef void (*OECoreVideoCallback)(void *context, const OEVideoFrame *frame);
typedef void (*OECoreAudioCallback)(void *context, const OEAudioSamples *samples);
typedef void (*OECoreLogCallback)(void *context, uint32_t level, const char *category, const char *message);

/* Rumble motor intensities for one player port, 0..65535; both zero stops it.
 * Called on the emulation thread whenever the game changes either motor. */
typedef void (*OECoreRumbleCallback)(void *context, uint32_t port, uint16_t strong, uint16_t weak);

typedef struct OECoreHostCallbacks {
    uint32_t struct_size;
    void *context;
    OECoreVideoCallback video;
    OECoreAudioCallback audio;
    OECoreLogCallback log;
    /* Optional; present when struct_size reaches it, and may be NULL. */
    OECoreRumbleCallback rumble;
} OECoreHostCallbacks;

/* The v1 callback table without the optional rumble member. Cores accept any
 * table at least this large and read rumble only when struct_size covers it. */
#define OE_CORE_HOST_CALLBACKS_V1_SIZE offsetof(OECoreHostCallbacks, rumble)
#define OE_CORE_HOST_HAS_RUMBLE(callbacks) \
    ((callbacks)->struct_size >= offsetof(OECoreHostCallbacks, rumble) + sizeof(OECoreRumbleCallback) && \
     (callbacks)->rumble != NULL)

typedef struct OECoreAPI {
    uint32_t struct_size;
    uint32_t abi_version;
    const char *identifier;
    const char *display_name;
    const char *core_version;

    OECoreResult (*create)(const OECoreHostCallbacks *callbacks, OECoreHandle **out_core, char *error, size_t error_size);
    void (*destroy)(OECoreHandle *core);
    OECoreResult (*load_rom)(OECoreHandle *core, const char *path, char *error, size_t error_size);
    OECoreResult (*start)(OECoreHandle *core, char *error, size_t error_size);
    OECoreResult (*stop)(OECoreHandle *core, char *error, size_t error_size);
    OECoreResult (*reset)(OECoreHandle *core, char *error, size_t error_size);
    OECoreResult (*execute_frame)(OECoreHandle *core, char *error, size_t error_size);
    OECoreResult (*set_paused)(OECoreHandle *core, uint8_t paused, char *error, size_t error_size);
    OECoreResult (*set_rate)(OECoreHandle *core, double rate, char *error, size_t error_size);
    double (*frame_rate)(const OECoreHandle *core);
    OECoreResult (*video_descriptor)(const OECoreHandle *core, OEVideoDescriptor *descriptor, char *error, size_t error_size);
    OECoreResult (*audio_descriptor)(const OECoreHandle *core, OEAudioDescriptor *descriptor, char *error, size_t error_size);
    OECoreResult (*set_input)(OECoreHandle *core, uint32_t player, const char *logical_control, float value, char *error, size_t error_size);
    OECoreResult (*serialize_state)(OECoreHandle *core, void *buffer, size_t *in_out_size, char *error, size_t error_size);
    OECoreResult (*deserialize_state)(OECoreHandle *core, const void *buffer, size_t size, char *error, size_t error_size);

    /* Optional; present when struct_size reaches them. The game's own save (cartridge
     * SRAM, EEPROM or flash, or the system's memory card) as the core holds it. The host
     * owns the file: it writes the bytes after load_rom and before start, and reads them
     * back to persist them. The core never writes that save to disk itself.
     * read_hardware_save with a NULL buffer reports the size; 0 means the game has none. */
    OECoreResult (*read_hardware_save)(OECoreHandle *core, void *buffer, size_t *in_out_size, char *error, size_t error_size);
    OECoreResult (*write_hardware_save)(OECoreHandle *core, const void *buffer, size_t size, char *error, size_t error_size);
} OECoreAPI;

/* The v1 table without the optional hardware save members. */
#define OE_CORE_API_V1_SIZE offsetof(OECoreAPI, read_hardware_save)

typedef const OECoreAPI *(*OECoreEntryPoint)(uint32_t host_abi_version);

OECoreResult oe_core_api_validate(const OECoreAPI *api, char *error, size_t error_size);
OECoreResult oe_core_api_create(const OECoreAPI *api, const OECoreHostCallbacks *callbacks, OECoreHandle **out_core, char *error, size_t error_size);
void oe_core_api_destroy(const OECoreAPI *api, OECoreHandle *core);
OECoreResult oe_core_api_load_rom(const OECoreAPI *api, OECoreHandle *core, const char *path, char *error, size_t error_size);
OECoreResult oe_core_api_start(const OECoreAPI *api, OECoreHandle *core, char *error, size_t error_size);
OECoreResult oe_core_api_stop(const OECoreAPI *api, OECoreHandle *core, char *error, size_t error_size);
OECoreResult oe_core_api_reset(const OECoreAPI *api, OECoreHandle *core, char *error, size_t error_size);
OECoreResult oe_core_api_execute_frame(const OECoreAPI *api, OECoreHandle *core, char *error, size_t error_size);
OECoreResult oe_core_api_set_paused(const OECoreAPI *api, OECoreHandle *core, uint8_t paused, char *error, size_t error_size);
OECoreResult oe_core_api_set_rate(const OECoreAPI *api, OECoreHandle *core, double rate, char *error, size_t error_size);
double oe_core_api_frame_rate(const OECoreAPI *api, const OECoreHandle *core);
OECoreResult oe_core_api_video_descriptor(const OECoreAPI *api, const OECoreHandle *core, OEVideoDescriptor *descriptor, char *error, size_t error_size);
OECoreResult oe_core_api_audio_descriptor(const OECoreAPI *api, const OECoreHandle *core, OEAudioDescriptor *descriptor, char *error, size_t error_size);
OECoreResult oe_core_api_set_input(const OECoreAPI *api, OECoreHandle *core, uint32_t player, const char *logical_control, float value, char *error, size_t error_size);
OECoreResult oe_core_api_serialize_state(const OECoreAPI *api, OECoreHandle *core, void *buffer, size_t *in_out_size, char *error, size_t error_size);
OECoreResult oe_core_api_deserialize_state(const OECoreAPI *api, OECoreHandle *core, const void *buffer, size_t size, char *error, size_t error_size);
/* OE_CORE_ERROR_UNSUPPORTED when the core does not expose its hardware save. */
OECoreResult oe_core_api_read_hardware_save(const OECoreAPI *api, OECoreHandle *core, void *buffer, size_t *in_out_size, char *error, size_t error_size);
OECoreResult oe_core_api_write_hardware_save(const OECoreAPI *api, OECoreHandle *core, const void *buffer, size_t size, char *error, size_t error_size);

#ifdef __cplusplus
}
#endif

#endif
