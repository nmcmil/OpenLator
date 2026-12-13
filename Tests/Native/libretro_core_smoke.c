// SPDX-License-Identifier: BSD-3-Clause
// Smoke test for one bundled libretro core through the OpenLator bridge:
//   libretro_core_smoke BUNDLE_DIR ROM CONTROL
// Loads the bundle's bridge, plays 90 frames with CONTROL held, and checks video,
// audio, pause and a save-state round trip. Optional environment:
//   OE_SMOKE_EXPECT_TOP / OE_SMOKE_EXPECT_BOTTOM="r,g,b"  centre pixel of the last
//       frame's second and second-to-last rows must match (within 8)
//   OE_SMOKE_PPM=PATH  write the last frame as a binary PPM
//   OE_SMOKE_FRAMES=N  frames to run (default 90); OE_SMOKE_SILENT  no audio expected
#define _POSIX_C_SOURCE 200809L
#include "openlator_core.h"
#include <dlfcn.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static unsigned video_frames, audio_callbacks, bad;
static uint8_t *last;
static size_t last_capacity;
static unsigned last_width, last_height;

static void on_video(void *context, const OEVideoFrame *frame) {
    (void)context;
    if (frame == NULL || frame->pixels == NULL || frame->descriptor.buffer_size.width <= 0 ||
        frame->descriptor.aspect_size.width <= 0 || frame->descriptor.aspect_size.height <= 0) {
        bad++;
    } else if (frame->descriptor.pixel_format == OE_PIXEL_RGBA8888) {
        const unsigned width = (unsigned)frame->descriptor.buffer_size.width;
        const unsigned height = (unsigned)frame->descriptor.buffer_size.height;
        const size_t bytes = (size_t)width * height * 4u;
        if (bytes > last_capacity) {
            free(last);
            last = malloc(bytes);
            last_capacity = last != NULL ? bytes : 0;
        }
        if (last != NULL) {
            for (unsigned y = 0; y < height; y++)
                memcpy(last + (size_t)y * width * 4u,
                       (const uint8_t *)frame->pixels + (size_t)y * frame->descriptor.bytes_per_row,
                       (size_t)width * 4u);
            last_width = width;
            last_height = height;
        }
    }
    video_frames++;
}

/* Centre pixel of row y against "r,g,b" from the environment. */
static bool pixel_matches(const char *variable, unsigned y) {
    const char *expected = getenv(variable);
    if (expected == NULL) return true;
    unsigned r, g, b;
    if (last == NULL || y >= last_height || sscanf(expected, "%u,%u,%u", &r, &g, &b) != 3) return false;
    const uint8_t *pixel = last + ((size_t)y * last_width + last_width / 2u) * 4u;
    printf("%s row %u: %u,%u,%u\n", variable, y, pixel[0], pixel[1], pixel[2]);
    return abs((int)pixel[0] - (int)r) <= 8 && abs((int)pixel[1] - (int)g) <= 8 &&
           abs((int)pixel[2] - (int)b) <= 8;
}

/* Share of pixels that are not black, in percent. */
static unsigned lit_percent(void) {
    if (last == NULL || last_width == 0) return 0;
    size_t lit = 0, count = (size_t)last_width * last_height;
    for (size_t i = 0; i < count; i++)
        if (last[i * 4u] > 16 || last[i * 4u + 1u] > 16 || last[i * 4u + 2u] > 16) lit++;
    return (unsigned)(lit * 100u / count);
}
static void on_audio(void *context, const OEAudioSamples *samples) {
    (void)context;
    if (samples == NULL || samples->samples == NULL || samples->descriptor.channel_count != 2) bad++;
    audio_callbacks++;
}
static int fail(const char *step, const char *error) {
    fprintf(stderr, "FAIL %s: %s\n", step, error != NULL && error[0] ? error : "failed");
    return 1;
}

int main(int argc, char **argv) {
    if (argc != 4) return fail("usage", "libretro_core_smoke BUNDLE_DIR ROM CONTROL");
    char module_path[4096];
    snprintf(module_path, sizeof(module_path), "%s/openemu_libretro_core.so", argv[1]);
    void *module = dlopen(module_path, RTLD_NOW | RTLD_LOCAL);
    if (module == NULL) return fail("dlopen", dlerror());
    const OECoreAPI *(*get)(uint32_t) = (const OECoreAPI *(*)(uint32_t))dlsym(module, "oe_linux_core_get_api");
    const OECoreAPI *api = get != NULL ? get(OE_LINUX_CORE_ABI_VERSION) : NULL;
    if (api == NULL) return fail("api", "missing oe_linux_core_get_api");
    OECoreHostCallbacks callbacks = {0};
    callbacks.struct_size = sizeof(callbacks);
    callbacks.video = on_video;
    callbacks.audio = on_audio;
    char error[512] = {0};
    OECoreHandle *core = NULL;
    if (api->create(&callbacks, &core, error, sizeof(error)) != OE_CORE_OK) return fail("create", error);
    if (api->load_rom(core, argv[2], error, sizeof(error)) != OE_CORE_OK) return fail("load", error);
    /* The game's own save: the host writes it before start and reads it back. */
    size_t battery = 0;
    if (api->struct_size < offsetof(OECoreAPI, write_hardware_save) + sizeof(api->write_hardware_save) ||
        api->read_hardware_save == NULL || api->write_hardware_save == NULL)
        return fail("hardware save", "the bridge does not expose the game's save");
    if (api->read_hardware_save(core, NULL, &battery, error, sizeof(error)) != OE_CORE_OK) return fail("hardware save", error);
    if (battery > 0) {
        unsigned char *written = malloc(battery), *read = malloc(battery);
        if (written == NULL || read == NULL) return fail("hardware save", "out of memory");
        for (size_t index = 0; index < battery; index++) written[index] = (unsigned char)(index * 7u + 3u);
        size_t length = battery;
        if (api->write_hardware_save(core, written, battery, error, sizeof(error)) != OE_CORE_OK ||
            api->read_hardware_save(core, read, &length, error, sizeof(error)) != OE_CORE_OK) return fail("hardware save", error);
        if (length != battery || memcmp(written, read, battery) != 0) return fail("hardware save", "read back differs");
        free(written);
        free(read);
    }
    printf("hardware save %zu bytes\n", battery);
    if (api->start(core, error, sizeof(error)) != OE_CORE_OK) return fail("start", error);
    const double rate = api->frame_rate(core);
    if (!isfinite(rate) || rate <= 0) return fail("frame rate", "invalid");
    if (api->set_input(core, 0, argv[3], 1.0f, error, sizeof(error)) != OE_CORE_OK) return fail("input", error);
    const char *frames_text = getenv("OE_SMOKE_FRAMES");
    const unsigned frame_count = frames_text != NULL && atoi(frames_text) > 0 ? (unsigned)atoi(frames_text) : 90u;
    /* The engine and bridge must stay quiet by default: a few lines at most while
     * playing (OPENLATOR_CORE_LOG=debug turns the engine's debug messages on). */
    char capture_path[] = "/tmp/openemu-libretro-log-XXXXXX";
    const int capture = mkstemp(capture_path);
    if (capture < 0) return fail("log capture", "mkstemp");
    fflush(stdout);
    fflush(stderr);
    const int saved_out = dup(1), saved_err = dup(2);
    dup2(capture, 1);
    dup2(capture, 2);
    int frame_failed = 0;
    for (unsigned frame = 0; frame < frame_count && !frame_failed; frame++)
        frame_failed = api->execute_frame(core, error, sizeof(error)) != OE_CORE_OK;
    fflush(stdout);
    fflush(stderr);
    dup2(saved_out, 1);
    dup2(saved_err, 2);
    close(saved_out);
    close(saved_err);
    unsigned log_lines = 0;
    FILE *log = fopen(capture_path, "r");
    for (int c; log != NULL && (c = fgetc(log)) != EOF;) log_lines += c == '\n';
    if (log != NULL) fclose(log);
    close(capture);
    unlink(capture_path);
    if (frame_failed) return fail("frame", error);
    const char *verbose = getenv("OPENLATOR_CORE_LOG");
    if ((verbose == NULL || strcmp(verbose, "debug") != 0) && log_lines > 4) {
        snprintf(error, sizeof(error), "%u log lines in %u frames", log_lines, frame_count);
        return fail("log volume", error);
    }
    printf("log volume: %u lines in %u frames\n", log_lines, frame_count);
    (void)api->set_input(core, 0, argv[3], 0.0f, error, sizeof(error));
    /* OE_SMOKE_SILENT: the test program makes no sound (N64 audio exists only when a
     * game sends it). */
    if (video_frames == 0 || (audio_callbacks == 0 && getenv("OE_SMOKE_SILENT") == NULL) || bad != 0) {
        snprintf(error, sizeof(error), "video %u audio %u bad %u", video_frames, audio_callbacks, bad);
        return fail("callbacks", error);
    }
    const unsigned before = video_frames;
    if (api->set_paused(core, 1, error, sizeof(error)) != OE_CORE_OK ||
        api->execute_frame(core, error, sizeof(error)) != OE_CORE_OK || video_frames != before ||
        api->set_paused(core, 0, error, sizeof(error)) != OE_CORE_OK) return fail("pause", error);
    size_t size = 0;
    if (api->serialize_state(core, NULL, &size, error, sizeof(error)) != OE_CORE_OK || size == 0)
        return fail("state size", error);
    void *state = malloc(size);
    if (state == NULL || api->serialize_state(core, state, &size, error, sizeof(error)) != OE_CORE_OK ||
        api->deserialize_state(core, state, size, error, sizeof(error)) != OE_CORE_OK) return fail("state", error);
    free(state);
    OEVideoDescriptor video = {0};
    (void)api->video_descriptor(core, &video, error, sizeof(error));
    if (!pixel_matches("OE_SMOKE_EXPECT_TOP", 1) ||
        !pixel_matches("OE_SMOKE_EXPECT_BOTTOM", last_height > 1 ? last_height - 2u : 0))
        return fail("pixels", "the last frame does not show the expected colours");
    const char *ppm = getenv("OE_SMOKE_PPM");
    if (ppm != NULL && last != NULL) {
        FILE *out = fopen(ppm, "wb");
        if (out != NULL) {
            fprintf(out, "P6\n%u %u\n255\n", last_width, last_height);
            for (size_t i = 0; i < (size_t)last_width * last_height; i++) fwrite(last + i * 4u, 1, 3, out);
            fclose(out);
        }
    }
    printf("PASS %s %s: %u frames %ux%u aspect %d:%d, %.2f fps, state %zu bytes, %u%% lit\n", api->display_name,
           argv[3], video_frames, video.buffer_size.width, video.buffer_size.height, video.aspect_size.width,
           video.aspect_size.height, rate, size, lit_percent());
    api->stop(core, error, sizeof(error));
    api->destroy(core);
    return 0;
}
