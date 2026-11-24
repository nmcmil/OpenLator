// SPDX-License-Identifier: BSD-3-Clause
// Minimal OpenGL libretro engine for the bridge's hardware-render test. It asks for the
// context named by OE_GLTEST_CONTEXT (core, gl, es2, es3; default core), then each frame
// clears the frontend's framebuffer red and its top half green. With a bottom-left GL
// origin, a correct bridge delivers green rows first. Teardown must call context_destroy
// before retro_unload_game, as RetroArch does.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RETRO_ENVIRONMENT_SET_HW_RENDER 14u
#define RETRO_HW_FRAME_BUFFER_VALID ((void *)-1)
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_SCISSOR_TEST 0x0C11
#define GL_FRAMEBUFFER 0x8D40

typedef void (*retro_proc_address_t)(void);
struct retro_hw_render_callback {
    int context_type;
    void (*context_reset)(void);
    uintptr_t (*get_current_framebuffer)(void);
    retro_proc_address_t (*get_proc_address)(const char *);
    bool depth, stencil, bottom_left_origin;
    unsigned version_major, version_minor;
    bool cache_context;
    void (*context_destroy)(void);
    bool debug_context;
};
struct retro_system_info {
    const char *library_name, *library_version, *valid_extensions;
    bool need_fullpath, block_extract;
};
struct retro_system_av_info {
    struct { unsigned base_width, base_height, max_width, max_height; float aspect_ratio; } geometry;
    struct { double fps, sample_rate; } timing;
};
struct retro_game_info { const char *path; const void *data; size_t size; const char *meta; };

static bool (*environment)(unsigned, void *);
static void (*video)(const void *, unsigned, unsigned, size_t);
static size_t (*audio_batch)(const int16_t *, size_t);
static struct retro_hw_render_callback render;
static bool reset_called, destroy_called;
static uint32_t frames;
static void (*clear_color)(float, float, float, float);
static void (*clear)(unsigned);
static void (*enable)(unsigned);
static void (*disable)(unsigned);
static void (*scissor)(int, int, int, int);
static void (*viewport)(int, int, int, int);
static void (*bind_framebuffer)(unsigned, unsigned);

#define PROC(target, name) do { \
        retro_proc_address_t f = render.get_proc_address(name); \
        memcpy(&(target), &f, sizeof(target)); \
        if ((target) == NULL) { fprintf(stderr, "gltest: missing %s\n", name); abort(); } \
    } while (0)

static void context_reset(void) {
    PROC(clear_color, "glClearColor");
    PROC(clear, "glClear");
    PROC(enable, "glEnable");
    PROC(disable, "glDisable");
    PROC(scissor, "glScissor");
    PROC(viewport, "glViewport");
    PROC(bind_framebuffer, "glBindFramebuffer");
    reset_called = true;
}
static void context_destroy(void) { destroy_called = true; }

void retro_set_environment(bool (*callback)(unsigned, void *)) { environment = callback; }
void retro_set_video_refresh(void (*callback)(const void *, unsigned, unsigned, size_t)) { video = callback; }
void retro_set_audio_sample(void (*callback)(int16_t, int16_t)) { (void)callback; }
void retro_set_audio_sample_batch(size_t (*callback)(const int16_t *, size_t)) { audio_batch = callback; }
void retro_set_input_poll(void (*callback)(void)) { (void)callback; }
void retro_set_input_state(int16_t (*callback)(unsigned, unsigned, unsigned, unsigned)) { (void)callback; }
void retro_init(void) {}
void retro_deinit(void) {}
unsigned retro_api_version(void) { return 1; }
void retro_get_system_info(struct retro_system_info *info) {
    memset(info, 0, sizeof(*info));
    info->library_name = "GL test";
    info->library_version = "1";
    info->valid_extensions = "gltest";
}
void retro_get_system_av_info(struct retro_system_av_info *info) {
    memset(info, 0, sizeof(*info));
    info->geometry.base_width = 320;
    info->geometry.base_height = 240;
    info->geometry.max_width = 640;
    info->geometry.max_height = 480;
    info->geometry.aspect_ratio = 4.0f / 3.0f;
    info->timing.fps = 60.0;
    info->timing.sample_rate = 48000.0;
}
bool retro_load_game(const struct retro_game_info *game) {
    (void)game;
    const char *kind = getenv("OE_GLTEST_CONTEXT");
    memset(&render, 0, sizeof(render));
    render.context_type = 3; /* OpenGL core */
    render.version_major = 3;
    render.version_minor = 3;
    if (kind != NULL && strcmp(kind, "gl") == 0) render.context_type = 1, render.version_major = 0;
    if (kind != NULL && strcmp(kind, "es2") == 0) render.context_type = 2;
    if (kind != NULL && strcmp(kind, "es3") == 0) render.context_type = 4;
    render.context_reset = context_reset;
    render.context_destroy = context_destroy;
    render.depth = true;
    render.stencil = true;
    render.bottom_left_origin = true;
    return environment(RETRO_ENVIRONMENT_SET_HW_RENDER, &render);
}
void retro_unload_game(void) {
    if (!destroy_called) {
        fprintf(stderr, "gltest: unload before context_destroy\n");
        abort();
    }
}
void retro_run(void) {
    static int16_t silence[2 * 800];
    if (!reset_called) {
        fprintf(stderr, "gltest: run before context_reset\n");
        abort();
    }
    bind_framebuffer(GL_FRAMEBUFFER, (unsigned)render.get_current_framebuffer());
    viewport(0, 0, 320, 240);
    disable(GL_SCISSOR_TEST);
    clear_color(1.0f, 0.0f, 0.0f, 1.0f);
    clear(GL_COLOR_BUFFER_BIT);
    enable(GL_SCISSOR_TEST);
    scissor(0, 120, 320, 120);
    clear_color(0.0f, 1.0f, 0.0f, 1.0f);
    clear(GL_COLOR_BUFFER_BIT);
    disable(GL_SCISSOR_TEST);
    video(RETRO_HW_FRAME_BUFFER_VALID, 320, 240, 0);
    audio_batch(silence, 800);
    frames++;
}
void retro_reset(void) { frames = 0; }
size_t retro_serialize_size(void) { return sizeof(frames); }
bool retro_serialize(void *data, size_t size) {
    if (size < sizeof(frames)) return false;
    memcpy(data, &frames, sizeof(frames));
    return true;
}
bool retro_unserialize(const void *data, size_t size) {
    if (size < sizeof(frames)) return false;
    memcpy(&frames, data, sizeof(frames));
    return true;
}
void *retro_get_memory_data(unsigned id) { (void)id; return NULL; }
size_t retro_get_memory_size(unsigned id) { (void)id; return 0; }
