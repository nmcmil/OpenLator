// Copyright (c) 2026 OpenLator contributors
// SPDX-License-Identifier: BSD-3-Clause

#ifndef OPENEMU_SDL_GAMEPADS_H
#define OPENEMU_SDL_GAMEPADS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * SDL3 Gamepad adapter.
 *
 * This layer reports SDL's normalized physical controls (south/east face
 * positions, stick axes, triggers, and so on). It intentionally performs no
 * dead-zone filtering and no mapping to emulated-system controls.
 *
 * The manager is main-thread confined: create, poll, query, assignment, and
 * destroy must all run on the same main thread. Callbacks run synchronously
 * inside create(), poll(), or assign_player() and must not destroy or re-enter
 * the manager.
 */

typedef struct oe_sdl_gamepads oe_sdl_gamepads;

typedef enum oe_sdl_gamepad_button {
    OE_SDL_GAMEPAD_BUTTON_UNKNOWN = -1,
    OE_SDL_GAMEPAD_BUTTON_SOUTH = 0,
    OE_SDL_GAMEPAD_BUTTON_EAST = 1,
    OE_SDL_GAMEPAD_BUTTON_WEST = 2,
    OE_SDL_GAMEPAD_BUTTON_NORTH = 3,
    OE_SDL_GAMEPAD_BUTTON_BACK = 4,
    OE_SDL_GAMEPAD_BUTTON_GUIDE = 5,
    OE_SDL_GAMEPAD_BUTTON_START = 6,
    OE_SDL_GAMEPAD_BUTTON_LEFT_STICK = 7,
    OE_SDL_GAMEPAD_BUTTON_RIGHT_STICK = 8,
    OE_SDL_GAMEPAD_BUTTON_LEFT_SHOULDER = 9,
    OE_SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER = 10,
    OE_SDL_GAMEPAD_BUTTON_DPAD_UP = 11,
    OE_SDL_GAMEPAD_BUTTON_DPAD_DOWN = 12,
    OE_SDL_GAMEPAD_BUTTON_DPAD_LEFT = 13,
    OE_SDL_GAMEPAD_BUTTON_DPAD_RIGHT = 14,
    OE_SDL_GAMEPAD_BUTTON_MISC1 = 15,
    OE_SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1 = 16,
    OE_SDL_GAMEPAD_BUTTON_LEFT_PADDLE1 = 17,
    OE_SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2 = 18,
    OE_SDL_GAMEPAD_BUTTON_LEFT_PADDLE2 = 19,
    OE_SDL_GAMEPAD_BUTTON_TOUCHPAD = 20,
    OE_SDL_GAMEPAD_BUTTON_MISC2 = 21,
    OE_SDL_GAMEPAD_BUTTON_MISC3 = 22,
    OE_SDL_GAMEPAD_BUTTON_MISC4 = 23,
    OE_SDL_GAMEPAD_BUTTON_MISC5 = 24,
    OE_SDL_GAMEPAD_BUTTON_MISC6 = 25,
} oe_sdl_gamepad_button;

typedef enum oe_sdl_gamepad_axis {
    OE_SDL_GAMEPAD_AXIS_UNKNOWN = -1,
    OE_SDL_GAMEPAD_AXIS_LEFT_X = 0,
    OE_SDL_GAMEPAD_AXIS_LEFT_Y = 1,
    OE_SDL_GAMEPAD_AXIS_RIGHT_X = 2,
    OE_SDL_GAMEPAD_AXIS_RIGHT_Y = 3,
    OE_SDL_GAMEPAD_AXIS_LEFT_TRIGGER = 4,
    OE_SDL_GAMEPAD_AXIS_RIGHT_TRIGGER = 5,
} oe_sdl_gamepad_axis;

typedef enum oe_sdl_gamepad_device_event {
    OE_SDL_GAMEPAD_DEVICE_CONNECTED = 1,
    OE_SDL_GAMEPAD_DEVICE_DISCONNECTED = 2,
    OE_SDL_GAMEPAD_DEVICE_REMAPPED = 3,
    OE_SDL_GAMEPAD_DEVICE_PLAYER_CHANGED = 4,
} oe_sdl_gamepad_device_event;

/* Where a connected pad's button layout came from. */
typedef enum oe_sdl_gamepad_mapping_source {
    /* SDL's own controller drivers and built-in database. */
    OE_SDL_GAMEPAD_MAPPING_SDL = 0,
    /* The app's bundled community database (SDL_GameControllerDB). */
    OE_SDL_GAMEPAD_MAPPING_BUNDLED = 1,
    /* Unknown pad: a standard layout guessed from its buttons, axes and hats. */
    OE_SDL_GAMEPAD_MAPPING_GENERATED = 2,
} oe_sdl_gamepad_mapping_source;

/* Capability bits reported in oe_sdl_gamepad_device_info.capabilities. */
typedef enum oe_sdl_gamepad_capability {
    OE_SDL_GAMEPAD_CAN_RUMBLE = 1,
    /* Player number lights (DualSense, Switch) that follow the assignment. */
    OE_SDL_GAMEPAD_HAS_PLAYER_LEDS = 2,
    /* A colour light (DualShock 4, DualSense) that follows the assignment. */
    OE_SDL_GAMEPAD_HAS_LIGHT = 4,
    OE_SDL_GAMEPAD_HAS_GUIDE = 8,
} oe_sdl_gamepad_capability;

typedef struct oe_sdl_gamepad_device_info {
    /* SDL joystick instance IDs remain stable for one physical connection. */
    uint32_t instance_id;

    /* Zero-based adapter assignment, or -1 when explicitly unassigned. */
    int32_t player_index;

    uint16_t vendor_id;
    uint16_t product_id;
    uint16_t product_version;

    /*
     * Owned by the manager. In a callback it is valid until that callback
     * returns. From device_at() it is valid until the next manager call.
     */
    const char *name;

    /* oe_sdl_gamepad_mapping_source. */
    int32_t mapping_source;
    /* oe_sdl_gamepad_capability bits. */
    uint32_t capabilities;
    /* SDL's 32-hex-digit joystick GUID; same lifetime as name. */
    const char *guid;
} oe_sdl_gamepad_device_info;

typedef void (*oe_sdl_gamepad_device_callback)(
    void *user_data,
    oe_sdl_gamepad_device_event event,
    const oe_sdl_gamepad_device_info *device);

typedef void (*oe_sdl_gamepad_button_callback)(
    void *user_data,
    uint32_t instance_id,
    int32_t player_index,
    oe_sdl_gamepad_button button,
    bool pressed,
    uint64_t timestamp_ns);

typedef void (*oe_sdl_gamepad_axis_callback)(
    void *user_data,
    uint32_t instance_id,
    int32_t player_index,
    oe_sdl_gamepad_axis axis,
    int16_t value,
    uint64_t timestamp_ns);

typedef struct oe_sdl_gamepad_callbacks {
    oe_sdl_gamepad_device_callback device;
    oe_sdl_gamepad_button_callback button;
    oe_sdl_gamepad_axis_callback axis;
} oe_sdl_gamepad_callbacks;

/*
 * Initializes a ref-counted SDL_INIT_GAMEPAD subsystem reference, opens all
 * currently present gamepads, and reports them through device callbacks
 * before returning. A joystick SDL cannot map is given a layout from the
 * mapping database at mapping_database_path (an SDL_GameControllerDB text
 * file; may be NULL), or else a generated standard layout, and opened too.
 * SDL's own mappings always take precedence over the database. callbacks and user_data are borrowed only logically: the
 * callback table is copied, while user_data must remain valid through destroy.
 *
 * On failure NULL is returned and error_message, when supplied, receives a
 * NUL-terminated diagnostic. A successful manager must be destroyed.
 */
oe_sdl_gamepads *oe_sdl_gamepads_create(
    const oe_sdl_gamepad_callbacks *callbacks,
    void *user_data,
    const char *mapping_database_path,
    char *error_message,
    size_t error_message_capacity);

/* Closes handles and releases this manager's SDL subsystem reference. */
void oe_sdl_gamepads_destroy(oe_sdl_gamepads *gamepads);

/*
 * Pumps SDL and removes only SDL's contiguous gamepad event range, leaving
 * keyboard/window/other SDL events in the queue. processed_events receives the
 * number of raw gamepad events consumed. Returns false on an SDL or allocation
 * error; already-dispatched callbacks are not rolled back.
 */
bool oe_sdl_gamepads_poll(
    oe_sdl_gamepads *gamepads,
    size_t *processed_events);

size_t oe_sdl_gamepads_count(const oe_sdl_gamepads *gamepads);

bool oe_sdl_gamepads_device_at(
    const oe_sdl_gamepads *gamepads,
    size_t index,
    oe_sdl_gamepad_device_info *device);

/*
 * Changes the stable adapter assignment. player_index may be -1 to unassign;
 * non-negative assignments must be unique among connected devices. The SDL
 * player metadata is updated on a best-effort basis, while the adapter's value
 * remains authoritative for callbacks.
 */
bool oe_sdl_gamepads_assign_player(
    oe_sdl_gamepads *gamepads,
    uint32_t instance_id,
    int32_t player_index);

/*
 * Starts, replaces or (both zero) stops rumble on one pad. Intensities are
 * 0..65535 for the low- and high-frequency motors; the effect ends after
 * duration_ms unless renewed. False when the pad cannot rumble.
 */
bool oe_sdl_gamepads_rumble(
    oe_sdl_gamepads *gamepads,
    uint32_t instance_id,
    uint16_t low_frequency,
    uint16_t high_frequency,
    uint32_t duration_ms);

/* Owned by the manager and valid until the next non-const manager call. */
const char *oe_sdl_gamepads_last_error(const oe_sdl_gamepads *gamepads);

/*
 * Pure helpers, exported for tests. Each writes a NUL-terminated SDL mapping
 * string ("GUID,name,a:b0,...") and returns its length, or 0 when nothing
 * fits or matches. find_mapping looks a GUID up in database text, also
 * accepting entries recorded without a CRC or product version.
 */
size_t oe_sdl_gamepads_find_mapping(
    const char *database,
    const char *guid,
    char *mapping,
    size_t mapping_capacity);
size_t oe_sdl_gamepads_default_mapping(
    const char *guid,
    const char *name,
    int32_t buttons,
    int32_t axes,
    int32_t hats,
    char *mapping,
    size_t mapping_capacity);

/*
 * Diagnostics and tests: SDL virtual devices, no kernel device involved.
 * mapped true attaches a standard gamepad SDL maps itself; false attaches a
 * 12-button, 4-axis, 1-hat joystick SDL does not know. Returns the instance
 * ID, or 0. Button indexes are SDL gamepad buttons for a mapped device and
 * raw joystick buttons otherwise. virtual_rumble reports the last rumble
 * a virtual device received.
 */
uint32_t oe_sdl_gamepads_attach_virtual(
    oe_sdl_gamepads *gamepads,
    const char *name,
    uint16_t vendor_id,
    uint16_t product_id,
    bool mapped);
bool oe_sdl_gamepads_detach_virtual(oe_sdl_gamepads *gamepads, uint32_t instance_id);
bool oe_sdl_gamepads_set_virtual_button(
    oe_sdl_gamepads *gamepads,
    uint32_t instance_id,
    int32_t button,
    bool pressed);
bool oe_sdl_gamepads_virtual_rumble(
    oe_sdl_gamepads *gamepads,
    uint32_t instance_id,
    uint16_t *low_frequency,
    uint16_t *high_frequency);

#ifdef __cplusplus
}
#endif

#endif
