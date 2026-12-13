// Copyright (c) 2026 OpenLator contributors
// SPDX-License-Identifier: BSD-3-Clause

/* One libretro bridge for every bundled core: the engine sits beside this module in
 * its core bundle, and the identity comes from the build (Scripts/build-libretro-cores.sh). */
#define _GNU_SOURCE
#include "openlator_core.h"
#include "openemu_libretro_controls.h"
#include "openlator_core_log.h"

#include <dirent.h>
#include <dlfcn.h>
#include <libgen.h>
#include <sys/stat.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef OE_LR_ID
#error "Define OE_LR_ID, OE_LR_NAME, OE_LR_VERSION and OE_LR_LIBRARY"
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
#define RETRO_ENVIRONMENT_SET_ROTATION 1u
#define RETRO_ENVIRONMENT_GET_OVERSCAN 2u
#define RETRO_ENVIRONMENT_SET_MESSAGE 6u
#define RETRO_ENVIRONMENT_SET_HW_RENDER 14u
#define RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME 18u
#define RETRO_ENVIRONMENT_GET_LOG_INTERFACE 27u
#define RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO 32u
#define RETRO_ENVIRONMENT_SET_SUBSYSTEM_INFO 34u
#define RETRO_ENVIRONMENT_SET_CONTROLLER_INFO 35u
#define RETRO_ENVIRONMENT_SET_MEMORY_MAPS 36u
#define RETRO_ENVIRONMENT_SET_GEOMETRY 37u
#define RETRO_ENVIRONMENT_GET_LANGUAGE 39u
#define RETRO_ENVIRONMENT_SET_SERIALIZATION_QUIRKS 44u
#define RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE 47u
#define RETRO_ENVIRONMENT_GET_INPUT_BITMASKS 51u
#define RETRO_ENVIRONMENT_GET_RUMBLE_INTERFACE 23u
#define RETRO_DEVICE_ID_JOYPAD_MASK 256u
#define RETRO_DEVICE_ANALOG 5u
#define RETRO_DEVICE_INDEX_ANALOG_BUTTON 2u
#define RETRO_ENVIRONMENT_EXPERIMENTAL 0x10000u
#define RETRO_ENVIRONMENT_SET_HW_SHARED_CONTEXT (44u | RETRO_ENVIRONMENT_EXPERIMENTAL)
#define RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE 41u
#define RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER 56u
#define RETRO_HW_FRAME_BUFFER_VALID ((void *)-1)

enum retro_hw_context_type {
    RETRO_HW_CONTEXT_NONE = 0,
    RETRO_HW_CONTEXT_OPENGL = 1,
    RETRO_HW_CONTEXT_OPENGLES2 = 2,
    RETRO_HW_CONTEXT_OPENGL_CORE = 3,
    RETRO_HW_CONTEXT_OPENGLES3 = 4,
    RETRO_HW_CONTEXT_OPENGLES_VERSION = 5
};

typedef void (*retro_hw_context_reset_t)(void);
typedef uintptr_t (*retro_hw_get_current_framebuffer_t)(void);
typedef void (*retro_proc_address_t)(void);
typedef retro_proc_address_t (*retro_hw_get_proc_address_t)(const char *);
struct retro_hw_render_callback {
    enum retro_hw_context_type context_type;
    retro_hw_context_reset_t context_reset;
    retro_hw_get_current_framebuffer_t get_current_framebuffer;
    retro_hw_get_proc_address_t get_proc_address;
    bool depth;
    bool stencil;
    bool bottom_left_origin;
    unsigned version_major;
    unsigned version_minor;
    bool cache_context;
    retro_hw_context_reset_t context_destroy;
    bool debug_context;
};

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
typedef void (*retro_log_printf_t)(int, const char *, ...);
struct retro_log_callback { retro_log_printf_t log; };
enum retro_rumble_effect { RETRO_RUMBLE_STRONG = 0, RETRO_RUMBLE_WEAK = 1 };
typedef bool (*retro_set_rumble_state_t)(unsigned, enum retro_rumble_effect, uint16_t);
struct retro_rumble_interface { retro_set_rumble_state_t set_rumble_state; };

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
    /* Stick half-axes: [port][stick][axis][0 = positive, 1 = negative], 0..1. */
    float sticks[8][2][2][2];
    /* Last rumble sent to the host: [port][strong, weak]. */
    uint16_t rumble[8][2];
    /* OpenGL cores draw into an offscreen framebuffer read back each frame. */
    bool hardware;
    struct retro_hw_render_callback render;
    void *egl_display;
    void *egl_context;
    unsigned framebuffer, color, depth_stencil;
    unsigned framebuffer_width, framebuffer_height;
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
const OECoreAPI *oe_linux_core_get_api(uint32_t host_abi_version);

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

/* The engine's last warning or error, to explain a game it refuses. */
static char last_problem[200];

/* Engine messages: warnings and errors, rate-limited and never blocking; debug and
 * info only with OPENLATOR_CORE_LOG=debug (openlator_core_log.h). */
static OECoreLogState libretro_log_state = OE_CORE_LOG_STATE_INIT;
static void log_callback(int level, const char *format, ...) {
    if (format == NULL) return;
    va_list arguments;
    if (level >= 2) { /* RETRO_LOG_WARN, RETRO_LOG_ERROR */
        va_start(arguments, format);
        vsnprintf(last_problem, sizeof(last_problem), format, arguments);
        va_end(arguments);
        size_t length = strlen(last_problem);
        while (length > 0 && (last_problem[length - 1] == '\n' || last_problem[length - 1] == ' '))
            last_problem[--length] = '\0';
    }
    const int severity = level >= 3 ? OE_CORE_LOG_ERROR : level == 2 ? OE_CORE_LOG_WARN : level == 1 ? OE_CORE_LOG_INFO : OE_CORE_LOG_DEBUG;
    if (!oe_core_log_wanted(&libretro_log_state, severity)) return;
    va_start(arguments, format);
    oe_core_log_vemit(&libretro_log_state, OE_LR_NAME, severity, format, arguments);
    va_end(arguments);
}

/* "<core> could not start this game", with the engine's own reason when it gave one. */
static void set_rejected(char *error, size_t error_size) {
    if (last_problem[0] != '\0')
        snprintf(error, error_size, "%s could not start this game: %s", OE_LR_NAME, last_problem);
    else
        snprintf(error, error_size, "%s could not start this game", OE_LR_NAME);
}

static char system_directory[4096];
static char bundle_directory[4096];
static char save_directory[4096];

/* BIOS and battery folders inside the app's data directory (src/paths.rs). */
static void prepare_directories(void) {
    if (system_directory[0] != '\0') return;
    const char *override = getenv("OE_LIBRETRO_SYSTEM_DIRECTORY");
    const char *data = getenv("XDG_DATA_HOME");
    const char *home = getenv("HOME");
    char base[3500];
    if (data != NULL && data[0] == '/') snprintf(base, sizeof(base), "%s/openlator", data);
    else snprintf(base, sizeof(base), "%s/.local/share/openlator", home != NULL ? home : "/tmp");
    if (override != NULL && override[0] == '/') snprintf(system_directory, sizeof(system_directory), "%s", override);
    else snprintf(system_directory, sizeof(system_directory), "%s/BIOS", base);
    snprintf(save_directory, sizeof(save_directory), "%s/Battery Saves", base);
    (void)mkdir(base, 0700);
    (void)mkdir(system_directory, 0700);
    (void)mkdir(save_directory, 0700);
}

/* The app installs system files as BIOS/<system id>/<file> (src/state.rs); libretro
 * engines look for <file> directly in the system directory. Link each installed file
 * there unless a file of that name is already present (a file dropped there by hand). */
static void link_installed_system_files(void) {
    DIR *top = opendir(system_directory);
    if (top == NULL) return;
    struct dirent *system;
    while ((system = readdir(top)) != NULL) {
        if (system->d_name[0] == '.') continue;
        char folder[4096];
        if (snprintf(folder, sizeof(folder), "%s/%s", system_directory, system->d_name) >= (int)sizeof(folder))
            continue;
        DIR *files = opendir(folder);
        if (files == NULL) continue;
        struct dirent *file;
        while ((file = readdir(files)) != NULL) {
            if (file->d_name[0] == '.') continue;
            char target[600], link_path[4400];
            if (snprintf(target, sizeof(target), "%s/%s", system->d_name, file->d_name) >= (int)sizeof(target) ||
                snprintf(link_path, sizeof(link_path), "%s/%s", system_directory, file->d_name) >=
                    (int)sizeof(link_path))
                continue;
            struct stat existing;
            /* An installed file replaces a free stand-in from the bundle (an absolute link). */
            char current[8];
            if (lstat(link_path, &existing) == 0 && S_ISLNK(existing.st_mode) &&
                readlink(link_path, current, sizeof(current)) > 0 && current[0] == '/')
                (void)unlink(link_path);
            if (lstat(link_path, &existing) != 0) (void)symlink(target, link_path);
            /* OpenEmu names the Sega CD BIOS BIOS_CD_?.bin; Genesis Plus GX opens bios_CD_?.bin. */
            if (strncmp(file->d_name, "BIOS_CD_", 8) == 0) {
                if (snprintf(link_path, sizeof(link_path), "%s/bios%s", system_directory, file->d_name + 4) <
                        (int)sizeof(link_path) && lstat(link_path, &existing) != 0)
                    (void)symlink(target, link_path);
            }
        }
        closedir(files);
    }
    closedir(top);
    /* Support files an engine ships in its bundle (PPSSPP's fonts and dialog art) go
     * in the system folder by name, following the bundle when the app moves it. */
    char shipped[4200];
    DIR *support = bundle_directory[0] != '\0' &&
                   snprintf(shipped, sizeof(shipped), "%s/system", bundle_directory) < (int)sizeof(shipped)
                       ? opendir(shipped) : NULL;
    if (support == NULL) return;
    struct dirent *item;
    while ((item = readdir(support)) != NULL) {
        if (item->d_name[0] == '.') continue;
        char target[4400], link_path[4400], current[4400];
        if (snprintf(target, sizeof(target), "%s/%s", shipped, item->d_name) >= (int)sizeof(target) ||
            snprintf(link_path, sizeof(link_path), "%s/%s", system_directory, item->d_name) >= (int)sizeof(link_path))
            continue;
        struct stat existing;
        if (lstat(link_path, &existing) == 0) {
            if (!S_ISLNK(existing.st_mode)) continue;
            const ssize_t length = readlink(link_path, current, sizeof(current) - 1u);
            /* A relative link is a file the person installed: it wins over the bundle's. */
            if (length > 0 && current[0] != '/') continue;
            if (length >= 0 && (size_t)length == strlen(target) && memcmp(current, target, (size_t)length) == 0)
                continue;
            (void)unlink(link_path);
        }
        (void)symlink(target, link_path);
    }
    closedir(support);
}

/* ---- OpenGL hardware rendering -------------------------------------------------
 * The engine draws into a framebuffer object in a private, surfaceless EGL context on
 * the game's worker thread; each frame is read back into the same RGBA buffer
 * software cores fill, so the host's frame contract does not change. EGL and GL are
 * loaded at run time: software cores never touch them. */
typedef int32_t EGLint;
typedef unsigned EGLBoolean;
typedef unsigned EGLenum;
#define EGL_NONE 0x3038
#define EGL_EXTENSIONS 0x3055
#define EGL_SURFACE_TYPE 0x3033
#define EGL_RENDERABLE_TYPE 0x3040
#define EGL_OPENGL_BIT 0x0008
#define EGL_OPENGL_ES2_BIT 0x0004
#define EGL_OPENGL_ES3_BIT 0x0040
#define EGL_OPENGL_API 0x30A2
#define EGL_OPENGL_ES_API 0x30A0
#define EGL_CONTEXT_MAJOR_VERSION 0x3098
#define EGL_CONTEXT_MINOR_VERSION 0x30FB
#define EGL_CONTEXT_OPENGL_PROFILE_MASK 0x30FD
#define EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT 0x1
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD

#define GL_FRAMEBUFFER 0x8D40
#define GL_RENDERBUFFER 0x8D41
#define GL_TEXTURE_2D 0x0DE1
#define GL_RGBA 0x1908
#define GL_RGBA8 0x8058
#define GL_UNSIGNED_BYTE 0x1401
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_NEAREST 0x2600
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
#define GL_DEPTH24_STENCIL8 0x88F0
#define GL_DEPTH_COMPONENT16 0x81A5
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_PACK_ALIGNMENT 0x0D05
#define GL_PIXEL_PACK_BUFFER 0x88EB

static struct {
    bool tried, ready;
    void *library;
    void *(*get_proc_address)(const char *);
    const char *(*query_string)(void *, EGLint);
    void *(*get_display)(void *);
    void *(*get_platform_display)(EGLenum, void *, const intptr_t *);
    EGLBoolean (*initialize)(void *, EGLint *, EGLint *);
    EGLBoolean (*bind_api)(EGLenum);
    EGLBoolean (*choose_config)(void *, const EGLint *, void **, EGLint, EGLint *);
    void *(*create_context)(void *, void *, void *, const EGLint *);
    EGLBoolean (*destroy_context)(void *, void *);
    EGLBoolean (*make_current)(void *, void *, void *, void *);
    void (*gen_framebuffers)(int, unsigned *);
    void (*bind_framebuffer)(unsigned, unsigned);
    void (*framebuffer_texture_2d)(unsigned, unsigned, unsigned, unsigned, int);
    void (*framebuffer_renderbuffer)(unsigned, unsigned, unsigned, unsigned);
    unsigned (*check_framebuffer_status)(unsigned);
    void (*delete_framebuffers)(int, const unsigned *);
    void (*gen_textures)(int, unsigned *);
    void (*bind_texture)(unsigned, unsigned);
    void (*tex_image_2d)(unsigned, int, int, int, int, int, unsigned, unsigned, const void *);
    void (*tex_parameteri)(unsigned, unsigned, int);
    void (*delete_textures)(int, const unsigned *);
    void (*gen_renderbuffers)(int, unsigned *);
    void (*bind_renderbuffer)(unsigned, unsigned);
    void (*renderbuffer_storage)(unsigned, unsigned, int, int);
    void (*delete_renderbuffers)(int, const unsigned *);
    void (*pixel_storei)(unsigned, int);
    void (*bind_buffer)(unsigned, unsigned);
    void (*read_pixels)(int, int, int, int, unsigned, unsigned, void *);
} egl;

static bool egl_symbol(const char *name, void *destination, size_t size) {
    void *address = dlsym(egl.library, name);
    if (address == NULL && egl.get_proc_address != NULL) address = egl.get_proc_address(name);
    if (address == NULL || size != sizeof(address)) return false;
    memcpy(destination, &address, size);
    return true;
}
#define EGL_LOAD(member, name) egl_symbol((name), &egl.member, sizeof(egl.member))

static bool egl_load(void) {
    if (egl.tried) return egl.ready;
    egl.tried = true;
    egl.library = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
    if (egl.library == NULL) return false;
    if (!EGL_LOAD(get_proc_address, "eglGetProcAddress") ||
        !EGL_LOAD(query_string, "eglQueryString") || !EGL_LOAD(get_display, "eglGetDisplay") ||
        !EGL_LOAD(initialize, "eglInitialize") || !EGL_LOAD(bind_api, "eglBindAPI") ||
        !EGL_LOAD(choose_config, "eglChooseConfig") || !EGL_LOAD(create_context, "eglCreateContext") ||
        !EGL_LOAD(destroy_context, "eglDestroyContext") || !EGL_LOAD(make_current, "eglMakeCurrent"))
        return false;
    if (!EGL_LOAD(get_platform_display, "eglGetPlatformDisplay"))
        (void)EGL_LOAD(get_platform_display, "eglGetPlatformDisplayEXT");
    egl.ready = true;
    return true;
}

static bool gl_load(void) {
    return EGL_LOAD(gen_framebuffers, "glGenFramebuffers") &&
           EGL_LOAD(bind_framebuffer, "glBindFramebuffer") &&
           EGL_LOAD(framebuffer_texture_2d, "glFramebufferTexture2D") &&
           EGL_LOAD(framebuffer_renderbuffer, "glFramebufferRenderbuffer") &&
           EGL_LOAD(check_framebuffer_status, "glCheckFramebufferStatus") &&
           EGL_LOAD(delete_framebuffers, "glDeleteFramebuffers") &&
           EGL_LOAD(gen_textures, "glGenTextures") && EGL_LOAD(bind_texture, "glBindTexture") &&
           EGL_LOAD(tex_image_2d, "glTexImage2D") && EGL_LOAD(tex_parameteri, "glTexParameteri") &&
           EGL_LOAD(delete_textures, "glDeleteTextures") &&
           EGL_LOAD(gen_renderbuffers, "glGenRenderbuffers") &&
           EGL_LOAD(bind_renderbuffer, "glBindRenderbuffer") &&
           EGL_LOAD(renderbuffer_storage, "glRenderbufferStorage") &&
           EGL_LOAD(delete_renderbuffers, "glDeleteRenderbuffers") &&
           EGL_LOAD(pixel_storei, "glPixelStorei") && EGL_LOAD(read_pixels, "glReadPixels");
}

static bool gl_es(const OECoreHandle *core) {
    return core->render.context_type == RETRO_HW_CONTEXT_OPENGLES2 ||
           core->render.context_type == RETRO_HW_CONTEXT_OPENGLES3 ||
           core->render.context_type == RETRO_HW_CONTEXT_OPENGLES_VERSION;
}

static bool gl_current(OECoreHandle *core) {
    return core->egl_context != NULL &&
           egl.make_current(core->egl_display, NULL, NULL, core->egl_context) != 0;
}

/* Colour texture plus depth/stencil sized to the engine's largest frame. Keeps the
 * framebuffer name: engines cache what get_current_framebuffer returned. */
static bool gl_size_framebuffer(OECoreHandle *core, unsigned width, unsigned height) {
    if (width == 0 || height == 0 || width > 8192 || height > 8192) return false;
    if (core->framebuffer != 0 && width <= core->framebuffer_width && height <= core->framebuffer_height)
        return true;
    if (core->framebuffer == 0) {
        egl.gen_framebuffers(1, &core->framebuffer);
        egl.gen_textures(1, &core->color);
        egl.gen_renderbuffers(1, &core->depth_stencil);
    }
    const bool es2 = core->render.context_type == RETRO_HW_CONTEXT_OPENGLES2;
    egl.bind_texture(GL_TEXTURE_2D, core->color);
    egl.tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    egl.tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    egl.tex_image_2d(GL_TEXTURE_2D, 0, es2 ? GL_RGBA : GL_RGBA8, (int)width, (int)height, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    egl.bind_texture(GL_TEXTURE_2D, 0);
    egl.bind_framebuffer(GL_FRAMEBUFFER, core->framebuffer);
    egl.framebuffer_texture_2d(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, core->color, 0);
    if (core->render.depth || core->render.stencil) {
        egl.bind_renderbuffer(GL_RENDERBUFFER, core->depth_stencil);
        if (es2 && !core->render.stencil) {
            egl.renderbuffer_storage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, (int)width, (int)height);
            egl.framebuffer_renderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, core->depth_stencil);
        } else {
            egl.renderbuffer_storage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, (int)width, (int)height);
            egl.framebuffer_renderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER,
                                         core->depth_stencil);
        }
        egl.bind_renderbuffer(GL_RENDERBUFFER, 0);
    }
    const bool complete = egl.check_framebuffer_status(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    core->framebuffer_width = width;
    core->framebuffer_height = height;
    return complete;
}

static uintptr_t gl_current_framebuffer(void) {
    return active_core != NULL ? active_core->framebuffer : 0;
}

static retro_proc_address_t gl_proc_address(const char *name) {
    void *address = egl.get_proc_address != NULL ? egl.get_proc_address(name) : NULL;
    retro_proc_address_t function = NULL;
    memcpy(&function, &address, sizeof(function));
    return function;
}

static void *gl_display(void) {
    const char *client = egl.query_string(NULL, EGL_EXTENSIONS);
    /* Surfaceless Mesa renders on the GPU's render node with no window system. */
    if (egl.get_platform_display != NULL && client != NULL &&
        strstr(client, "EGL_MESA_platform_surfaceless") != NULL) {
        void *display = egl.get_platform_display(EGL_PLATFORM_SURFACELESS_MESA, NULL, NULL);
        if (display != NULL && egl.initialize(display, NULL, NULL)) return display;
    }
    void *display = egl.get_display(NULL);
    return display != NULL && egl.initialize(display, NULL, NULL) ? display : NULL;
}

/* After the game loads: context, framebuffer, then the engine's context_reset. */
static bool gl_start(OECoreHandle *core, char *error, size_t error_size) {
    if (!egl_load()) {
        set_error(error, error_size, "This emulator needs OpenGL, and libEGL could not be loaded");
        return false;
    }
    core->egl_display = gl_display();
    const bool es = gl_es(core);
    unsigned major = core->render.version_major, minor = core->render.version_minor;
    if (core->render.context_type == RETRO_HW_CONTEXT_OPENGLES2) major = 2, minor = 0;
    if (core->render.context_type == RETRO_HW_CONTEXT_OPENGLES3) major = 3, minor = 0;
    const EGLint renderable = !es ? EGL_OPENGL_BIT : major >= 3 ? EGL_OPENGL_ES3_BIT : EGL_OPENGL_ES2_BIT;
    const EGLint config_attributes[] = {EGL_SURFACE_TYPE, 0, EGL_RENDERABLE_TYPE, renderable, EGL_NONE};
    void *config = NULL;
    EGLint configs = 0;
    if (core->egl_display == NULL || !egl.bind_api(es ? EGL_OPENGL_ES_API : EGL_OPENGL_API) ||
        !egl.choose_config(core->egl_display, config_attributes, &config, 1, &configs) || configs < 1) {
        set_error(error, error_size, "No OpenGL display is available for this emulator");
        return false;
    }
    EGLint context_attributes[8] = {EGL_NONE};
    size_t used = 0;
    if (es || core->render.context_type == RETRO_HW_CONTEXT_OPENGL_CORE) {
        context_attributes[used++] = EGL_CONTEXT_MAJOR_VERSION;
        context_attributes[used++] = (EGLint)(major != 0 ? major : es ? 2 : 3);
        context_attributes[used++] = EGL_CONTEXT_MINOR_VERSION;
        context_attributes[used++] = (EGLint)(major != 0 ? minor : es ? 0 : 3);
        if (!es) {
            context_attributes[used++] = EGL_CONTEXT_OPENGL_PROFILE_MASK;
            context_attributes[used++] = EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT;
        }
    }
    context_attributes[used] = EGL_NONE;
    core->egl_context = egl.create_context(core->egl_display, config, NULL, context_attributes);
    if (core->egl_context == NULL || !gl_current(core) || !gl_load()) {
        set_error(error, error_size, "Could not create the OpenGL context this emulator needs");
        return false;
    }
    if (!gl_size_framebuffer(core, core->av.geometry.max_width, core->av.geometry.max_height)) {
        set_error(error, error_size, "Could not create the emulator's OpenGL framebuffer");
        return false;
    }
    if (core->render.context_reset != NULL) core->render.context_reset();
    return true;
}

/* Called after the engine's context_destroy, unload and deinit (RetroArch's order). */
static void gl_stop(OECoreHandle *core) {
    if (core->egl_context == NULL) return;
    if (gl_current(core)) {
        if (core->framebuffer != 0) {
            egl.delete_framebuffers(1, &core->framebuffer);
            egl.delete_textures(1, &core->color);
            egl.delete_renderbuffers(1, &core->depth_stencil);
        }
        (void)egl.make_current(core->egl_display, NULL, NULL, NULL);
    }
    (void)egl.destroy_context(core->egl_display, core->egl_context);
    core->egl_context = NULL;
    core->framebuffer = 0;
}

/* Read the frame the engine just drew; GL rows start at the bottom unless it says not. */
static const void *gl_read_frame(OECoreHandle *core, unsigned width, unsigned height, size_t *pitch) {
    if (width > core->framebuffer_width || height > core->framebuffer_height) return NULL;
    const size_t row = (size_t)width * 4u;
    if (!reserve((void **)&core->rgba, &core->rgba_capacity, row * height * 2u)) return NULL;
    uint8_t *raw = core->rgba + row * height;
    egl.bind_framebuffer(GL_FRAMEBUFFER, core->framebuffer);
    if (!gl_es(core) || core->render.context_type != RETRO_HW_CONTEXT_OPENGLES2) {
        if (egl.bind_buffer != NULL || EGL_LOAD(bind_buffer, "glBindBuffer"))
            egl.bind_buffer(GL_PIXEL_PACK_BUFFER, 0);
    }
    egl.pixel_storei(GL_PACK_ALIGNMENT, 4);
    egl.read_pixels(0, 0, (int)width, (int)height, GL_RGBA, GL_UNSIGNED_BYTE, raw);
    for (unsigned y = 0; y < height; y++) {
        const unsigned source = core->render.bottom_left_origin ? height - 1u - y : y;
        uint8_t *line = core->rgba + (size_t)y * row;
        memcpy(line, raw + (size_t)source * row, row);
        for (unsigned x = 0; x < width; x++) line[(size_t)x * 4u + 3u] = 255u;
    }
    *pitch = row;
    return core->rgba;
}

#ifndef OE_LR_OPTIONS
#define OE_LR_OPTIONS ""
#endif

/* Packaging/libretro-cores.json "options": "key=value;key=value" defaults that differ
 * from the engine's own (the catalog says why). */
static bool option_override(const char *key, const char **value, size_t *length) {
    const size_t key_length = strlen(key);
    for (const char *entry = OE_LR_OPTIONS; *entry != '\0';) {
        const char *end = strchr(entry, ';');
        if (end == NULL) end = entry + strlen(entry);
        if ((size_t)(end - entry) > key_length && strncmp(entry, key, key_length) == 0 &&
            entry[key_length] == '=') {
            *value = entry + key_length + 1;
            *length = (size_t)(end - *value);
            return true;
        }
        entry = *end == ';' ? end + 1 : end;
    }
    return false;
}

/* Forwards a motor change for one port; unchanged values are not resent. */
static bool rumble_callback(unsigned port, enum retro_rumble_effect effect, uint16_t strength) {
    if (active_core == NULL || port >= 8 || (effect != RETRO_RUMBLE_STRONG && effect != RETRO_RUMBLE_WEAK) ||
        !OE_CORE_HOST_HAS_RUMBLE(&active_core->callbacks))
        return false;
    if (active_core->rumble[port][effect] == strength) return true;
    active_core->rumble[port][effect] = strength;
    active_core->callbacks.rumble(active_core->callbacks.context, port,
        active_core->rumble[port][RETRO_RUMBLE_STRONG], active_core->rumble[port][RETRO_RUMBLE_WEAK]);
    return true;
}

static bool environment_callback(unsigned raw_command, void *data) {
    if (active_core == NULL) return false;
    if (raw_command == RETRO_ENVIRONMENT_SET_HW_SHARED_CONTEXT) return true;
    const unsigned command = raw_command & 0xffffu;
    switch (command) {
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
    case RETRO_ENVIRONMENT_SET_MESSAGE:
    case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
    case RETRO_ENVIRONMENT_SET_SUBSYSTEM_INFO:
    case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
    case RETRO_ENVIRONMENT_SET_MEMORY_MAPS:
    case RETRO_ENVIRONMENT_SET_SERIALIZATION_QUIRKS:
        return true;
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        if (data == NULL) return false;
        ((struct retro_log_callback *)data)->log = log_callback;
        return true;
    case RETRO_ENVIRONMENT_GET_LANGUAGE:
        if (data != NULL) *(unsigned *)data = 0;
        return data != NULL;
    case RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE:
        if (data != NULL) *(int *)data = 3;
        return data != NULL;
    case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS:
        return true;
    case RETRO_ENVIRONMENT_GET_RUMBLE_INTERFACE:
        /* Offered only to hosts that take rumble; the engine then skips it. */
        if (data == NULL || !OE_CORE_HOST_HAS_RUMBLE(&active_core->callbacks)) return false;
        ((struct retro_rumble_interface *)data)->set_rumble_state = rumble_callback;
        return true;
    case RETRO_ENVIRONMENT_GET_OVERSCAN:
        if (data != NULL) *(bool *)data = false;
        return data != NULL;
    case RETRO_ENVIRONMENT_SET_GEOMETRY:
        if (data == NULL) return false;
        active_core->av.geometry = *(const struct retro_game_geometry *)data;
        return true;
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
        if (data == NULL) return false;
        active_core->av = *(const struct retro_system_av_info *)data;
        if (active_core->egl_context != NULL)
            (void)gl_size_framebuffer(active_core, active_core->av.geometry.max_width,
                                      active_core->av.geometry.max_height);
        return true;
    case RETRO_ENVIRONMENT_SET_ROTATION:
        return false;
    case RETRO_ENVIRONMENT_SET_HW_RENDER: {
        /* OpenGL and OpenGL ES through EGL; anything else (Vulkan, Direct3D) is refused
         * so the engine falls back to a renderer it has. */
        struct retro_hw_render_callback *render = data;
        if (render == NULL || active_core->loaded ||
            render->context_type < RETRO_HW_CONTEXT_OPENGL ||
            render->context_type > RETRO_HW_CONTEXT_OPENGLES_VERSION || !egl_load()) return false;
        render->get_current_framebuffer = gl_current_framebuffer;
        render->get_proc_address = gl_proc_address;
        active_core->render = *render;
        active_core->hardware = true;
        return true;
    }
    case RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER:
        if (data != NULL) *(unsigned *)data = RETRO_HW_CONTEXT_OPENGL;
        return data != NULL;
    case RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE:
        return false;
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
                (void)option_override(variables->key, &choices, &length);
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
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
        if (data == NULL) return false;
        prepare_directories();
        if (command == RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY && getenv("OE_LIBRETRO_SYSTEM_DIRECTORY") == NULL)
            link_installed_system_files();
        *(const char **)data = command == RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY ? system_directory : save_directory;
        return true;
    case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
        if (data != NULL) *(unsigned *)data = 0;
        return data != NULL;
    default:
        return false;
    }
}

/* The core's display aspect, else the frame's own shape. */
static OEIntSize aspect_of(const OECoreHandle *core, unsigned width, unsigned height) {
    double ratio = core->av.geometry.aspect_ratio;
    if (!isfinite(ratio) || ratio <= 0.0) ratio = height != 0 ? (double)width / (double)height : 4.0 / 3.0;
    return (OEIntSize){(int32_t)lround(ratio * 1000.0), 1000};
}

static void video_callback(const void *data, unsigned width, unsigned height, size_t pitch) {
    OECoreHandle *core = active_core;
    if (core == NULL || data == NULL || width == 0 || height == 0 ||
        width > 8192 || height > 8192 || width > SIZE_MAX / height) return;
    if (data == RETRO_HW_FRAME_BUFFER_VALID) {
        if (!core->hardware || (data = gl_read_frame(core, width, height, &pitch)) == NULL) return;
        core->av.geometry.base_width = width;
        core->av.geometry.base_height = height;
        if (core->callbacks.video != NULL) {
            OEVideoFrame frame = {0};
            frame.struct_size = sizeof(frame);
            frame.pixels = data;
            frame.byte_count = pitch * height;
            frame.sequence = core->sequence;
            frame.descriptor.struct_size = sizeof(frame.descriptor);
            frame.descriptor.render_mode = OE_RENDER_BITMAP;
            frame.descriptor.buffer_size = (OEIntSize){(int32_t)width, (int32_t)height};
            frame.descriptor.visible_rect = (OEIntRect){0, 0, (int32_t)width, (int32_t)height};
            frame.descriptor.aspect_size = aspect_of(core, width, height);
            frame.descriptor.pixel_format = OE_PIXEL_RGBA8888;
            frame.descriptor.bytes_per_row = (uint32_t)pitch;
            core->callbacks.video(core->callbacks.context, &frame);
        }
        return;
    }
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
        frame.descriptor.aspect_size = aspect_of(core, width, height);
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
    device &= 0xffu;
    if (active_core == NULL || port >= 8) return 0;
    if (device == RETRO_DEVICE_ANALOG) {
        if (index == RETRO_DEVICE_INDEX_ANALOG_BUTTON) return id < 16 && active_core->inputs[port][id] ? 0x7fff : 0;
        if (index > 1 || id > 1) return 0;
        const float *half = active_core->sticks[port][index][id];
        const float value = half[0] - half[1];
        return (int16_t)lroundf((value < -1.0f ? -1.0f : value > 1.0f ? 1.0f : value) * 32767.0f);
    }
    if (device != RETRO_DEVICE_JOYPAD) return 0;
    if (id == RETRO_DEVICE_ID_JOYPAD_MASK) {
        int16_t mask = 0;
        for (unsigned button = 0; button < 16; button++)
            if (active_core->inputs[port][button]) mask |= (int16_t)(1 << button);
        return mask;
    }
    return id < 16 ? active_core->inputs[port][id] : 0;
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
    if (gl_current(core) && core->render.context_destroy != NULL) {
        active_core = core;
        core->render.context_destroy();
        active_core = NULL;
    }
    if (core->loaded) {
        active_core = core;
        core->unload_game();
        core->loaded = false;
        active_core = NULL;
    }
    if (core->initialized) core->deinit();
    gl_stop(core);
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

static OECoreResult bridge_create(
    const OECoreHostCallbacks *callbacks, OECoreHandle **out_core,
    char *error, size_t error_size
) {
    clear_error(error, error_size);
    if (callbacks == NULL || out_core == NULL ||
        callbacks->struct_size < OE_CORE_HOST_CALLBACKS_V1_SIZE) {
        set_error(error, error_size, "Invalid emulator host callbacks");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    if (active_core != NULL) {
        set_error(error, error_size, "This emulator supports one active game at a time");
        return OE_CORE_ERROR_INVALID_STATE;
    }
    OECoreHandle *core = calloc(1, sizeof(*core));
    if (core == NULL) return OE_CORE_ERROR_INTERNAL;
    /* An older host passes the shorter v1 table; never read past it. */
    memcpy(&core->callbacks, callbacks, callbacks->struct_size < sizeof(core->callbacks) ? callbacks->struct_size : sizeof(core->callbacks));
    core->pixel_format = RETRO_PIXEL_FORMAT_0RGB1555;
    /* The engine lives in this bundle, beside the bridge module. */
    char path[4096] = "";
    const char *override = getenv("OE_LIBRETRO_PATH");
    Dl_info self;
    if (override != NULL && override[0] != '\0') {
        snprintf(path, sizeof(path), "%s", override);
    } else if (dladdr((void *)oe_linux_core_get_api, &self) != 0 && self.dli_fname != NULL) {
        char module[4096];
        snprintf(module, sizeof(module), "%s", self.dli_fname);
        snprintf(bundle_directory, sizeof(bundle_directory), "%s", dirname(module));
        if (snprintf(path, sizeof(path), "%s/%s", bundle_directory, OE_LR_LIBRARY) >= (int)sizeof(path))
            path[0] = '\0';
    }
    core->library = path[0] != '\0' ? dlopen(path, RTLD_NOW | RTLD_LOCAL) : NULL;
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
        set_error(error, error_size, "The bundled emulator is missing required libretro symbols");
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

static void bridge_destroy(OECoreHandle *core) { destroy_handle(core); }

static OECoreResult bridge_load_rom(
    OECoreHandle *core, const char *path, char *error, size_t error_size
) {
    clear_error(error, error_size);
    if (core == NULL || path == NULL || path[0] == '\0' || core->loaded) {
        set_error(error, error_size, "A new emulator instance and readable game path are required");
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    struct retro_system_info info = {0};
    core->get_system_info(&info);
    if (info.need_fullpath) {
        /* Disc images: the engine opens the file itself. */
        core->rom_path = strdup(path);
        struct retro_game_info game = {path, NULL, 0, NULL};
        active_core = core;
        last_problem[0] = '\0';
        bool loaded = core->load_game(&game);
        if (loaded) core->get_system_av_info(&core->av);
        active_core = NULL;
        if (!loaded || !isfinite(core->av.timing.fps) || core->av.timing.fps <= 0) {
            set_rejected(error, error_size);
            return OE_CORE_ERROR_IO;
        }
        core->loaded = true;
        if (core->hardware) {
            active_core = core;
            const bool started = gl_start(core, error, error_size);
            active_core = NULL;
            if (!started) return OE_CORE_ERROR_UNSUPPORTED;
        }
        return OE_CORE_OK;
    }
    FILE *file = fopen(path, "rb");
    if (file == NULL || fseek(file, 0, SEEK_END) != 0) {
        if (file != NULL) fclose(file);
        set_error(error, error_size, "Could not open the game file");
        return OE_CORE_ERROR_IO;
    }
    long length = ftell(file);
    if (length <= 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        set_error(error, error_size, "The game file is empty or unreadable");
        return OE_CORE_ERROR_IO;
    }
    core->rom_size = (size_t)length;
    core->rom = malloc(core->rom_size);
    if (core->rom == NULL || fread(core->rom, 1, core->rom_size, file) != core->rom_size) {
        fclose(file);
        set_error(error, error_size, "Could not read the game file");
        return OE_CORE_ERROR_IO;
    }
    fclose(file);
    core->rom_path = strdup(path);
    struct retro_game_info game = {path, core->rom, core->rom_size, NULL};
    active_core = core;
    last_problem[0] = '\0';
    bool loaded = core->load_game(&game);
    if (loaded) core->get_system_av_info(&core->av);
    active_core = NULL;
    if (!loaded || !isfinite(core->av.timing.fps) || core->av.timing.fps <= 0 ||
        !isfinite(core->av.timing.sample_rate) || core->av.timing.sample_rate <= 0) {
        set_rejected(error, error_size);
        return OE_CORE_ERROR_IO;
    }
    core->loaded = true;
    if (core->hardware) {
        active_core = core;
        const bool started = gl_start(core, error, error_size);
        active_core = NULL;
        if (!started) return OE_CORE_ERROR_UNSUPPORTED;
    }
    return OE_CORE_OK;
}

static OECoreResult bridge_start(OECoreHandle *core, char *error, size_t size) {
    clear_error(error, size);
    if (core == NULL || !core->loaded) return OE_CORE_ERROR_INVALID_STATE;
    core->running = true;
    core->paused = false;
    return OE_CORE_OK;
}

static OECoreResult bridge_stop(OECoreHandle *core, char *error, size_t size) {
    clear_error(error, size);
    if (core == NULL) return OE_CORE_ERROR_INVALID_ARGUMENT;
    core->running = false;
    return OE_CORE_OK;
}

static OECoreResult bridge_reset(OECoreHandle *core, char *error, size_t size) {
    clear_error(error, size);
    if (core == NULL || !core->loaded) return OE_CORE_ERROR_INVALID_STATE;
    active_core = core;
    (void)gl_current(core);
    core->reset();
    active_core = NULL;
    core->sequence = 0;
    return OE_CORE_OK;
}

static OECoreResult bridge_execute(OECoreHandle *core, char *error, size_t size) {
    clear_error(error, size);
    if (core == NULL || !core->running) return OE_CORE_ERROR_INVALID_STATE;
    if (core->paused) return OE_CORE_OK;
    active_core = core;
    if (core->hardware && !gl_current(core)) {
        active_core = NULL;
        set_error(error, size, "Lost the emulator's OpenGL context");
        return OE_CORE_ERROR_INTERNAL;
    }
    core->run();
    active_core = NULL;
    core->sequence++;
    return OE_CORE_OK;
}

static OECoreResult bridge_pause(OECoreHandle *core, uint8_t paused, char *error, size_t size) {
    clear_error(error, size);
    if (core == NULL) return OE_CORE_ERROR_INVALID_ARGUMENT;
    core->paused = paused != 0;
    return OE_CORE_OK;
}

static OECoreResult bridge_rate(OECoreHandle *core, double rate, char *error, size_t size) {
    clear_error(error, size);
    if (core == NULL || !isfinite(rate) || fabs(rate - 1.0) > 0.0001) {
        set_error(error, size, "This emulator runs at the normal rate");
        return OE_CORE_ERROR_UNSUPPORTED;
    }
    return OE_CORE_OK;
}

static double bridge_frame_rate(const OECoreHandle *core) {
    return core != NULL && core->av.timing.fps > 0 ? core->av.timing.fps : 60.0;
}

static OECoreResult bridge_video_descriptor(
    const OECoreHandle *core, OEVideoDescriptor *value, char *error, size_t size
) {
    clear_error(error, size);
    if (core == NULL || value == NULL) return OE_CORE_ERROR_INVALID_ARGUMENT;
    unsigned width = core->av.geometry.base_width != 0 ? core->av.geometry.base_width : 320;
    unsigned height = core->av.geometry.base_height != 0 ? core->av.geometry.base_height : 240;
    *value = (OEVideoDescriptor){0};
    value->struct_size = sizeof(*value);
    value->render_mode = OE_RENDER_BITMAP;
    value->buffer_size = (OEIntSize){(int32_t)width, (int32_t)height};
    value->visible_rect = (OEIntRect){0, 0, (int32_t)width, (int32_t)height};
    value->aspect_size = aspect_of(core, width, height);
    value->pixel_format = OE_PIXEL_RGBA8888;
    value->bytes_per_row = width * 4u;
    return OE_CORE_OK;
}

static OECoreResult bridge_audio_descriptor(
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


static OECoreResult bridge_input(
    OECoreHandle *core, uint32_t player, const char *control, float value,
    char *error, size_t size
) {
    clear_error(error, size);
    if (core == NULL || control == NULL || !isfinite(value) || player >= 8)
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    for (size_t index = 0; index < sizeof(oe_libretro_controls) / sizeof(oe_libretro_controls[0]); index++) {
        const OELibretroControl *entry = &oe_libretro_controls[index];
        if (strcmp(control, entry->name) != 0) continue;
        if (entry->stick >= 0) {
            /* A stick direction: the pad's deflection, 0..1, on one half-axis. */
            core->sticks[player][entry->stick][entry->axis][entry->negative] =
                value < 0.0f ? 0.0f : value > 1.0f ? 1.0f : value;
        } else {
            core->inputs[player][entry->id] = value > 0.5f ? 1 : 0;
        }
        return OE_CORE_OK;
    }
    set_error(error, size, "This control has no button on the emulator's pad");
    return OE_CORE_ERROR_UNSUPPORTED;
}

static OECoreResult bridge_serialize(
    OECoreHandle *core, void *buffer, size_t *in_out_size, char *error, size_t size
) {
    clear_error(error, size);
    if (core == NULL || !core->loaded || in_out_size == NULL)
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    (void)gl_current(core);
    active_core = core;
    size_t required = core->serialize_size();
    active_core = NULL;
    if (required == 0) return OE_CORE_ERROR_UNSUPPORTED;
    if (buffer == NULL || *in_out_size < required) {
        *in_out_size = required;
        return buffer == NULL ? OE_CORE_OK : OE_CORE_ERROR_INVALID_ARGUMENT;
    }
    active_core = core;
    const bool saved = core->serialize(buffer, required);
    active_core = NULL;
    if (!saved) {
        set_error(error, size, "The emulator could not save its state");
        return OE_CORE_ERROR_INTERNAL;
    }
    *in_out_size = required;
    return OE_CORE_OK;
}

static OECoreResult bridge_unserialize(
    OECoreHandle *core, const void *buffer, size_t bytes, char *error, size_t size
) {
    clear_error(error, size);
    if (core == NULL || !core->loaded || buffer == NULL || bytes == 0)
        return OE_CORE_ERROR_INVALID_ARGUMENT;
    (void)gl_current(core);
    active_core = core;
    const bool restored = core->unserialize(buffer, bytes);
    active_core = NULL;
    if (!restored) {
        set_error(error, size, "This save state does not match the emulator");
        return OE_CORE_ERROR_INCOMPATIBLE_ABI;
    }
    return OE_CORE_OK;
}

/* The game's own save is RETRO_MEMORY_SAVE_RAM: cartridge SRAM/EEPROM/flash, or
 * the memory card for engines that expose it there (PlayStation, Nintendo 64).
 * The host reads and writes the file; the engine only holds the bytes. */
static OECoreResult bridge_read_hardware_save(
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

static OECoreResult bridge_write_hardware_save(
    OECoreHandle *core, const void *buffer, size_t length, char *error, size_t error_size
) {
    clear_error(error, error_size);
    if (core == NULL || (buffer == NULL && length > 0)) return OE_CORE_ERROR_INVALID_ARGUMENT;
    if (!core->loaded) return OE_CORE_ERROR_INVALID_STATE;
    const size_t size = core->get_memory_size(0);
    void *data = core->get_memory_data(0);
    if (size == 0 || data == NULL) return OE_CORE_OK;
    /* A shorter file (an older dump) fills the start; the rest keeps the engine's
     * power-on contents, as RetroArch does. */
    memcpy(data, buffer, length < size ? length : size);
    return OE_CORE_OK;
}

static const OECoreAPI api = {
    .struct_size = sizeof(OECoreAPI), .abi_version = OE_LINUX_CORE_ABI_VERSION,
    .identifier = OE_LR_ID, .display_name = OE_LR_NAME,
    .core_version = OE_LR_VERSION, .create = bridge_create,
    .destroy = bridge_destroy, .load_rom = bridge_load_rom, .start = bridge_start,
    .stop = bridge_stop, .reset = bridge_reset, .execute_frame = bridge_execute,
    .set_paused = bridge_pause, .set_rate = bridge_rate,
    .frame_rate = bridge_frame_rate, .video_descriptor = bridge_video_descriptor,
    .audio_descriptor = bridge_audio_descriptor, .set_input = bridge_input,
    .serialize_state = bridge_serialize, .deserialize_state = bridge_unserialize,
    .read_hardware_save = bridge_read_hardware_save, .write_hardware_save = bridge_write_hardware_save
};

const OECoreAPI *oe_linux_core_get_api(uint32_t host_abi_version) {
    return host_abi_version == OE_LINUX_CORE_ABI_VERSION ? &api : NULL;
}
