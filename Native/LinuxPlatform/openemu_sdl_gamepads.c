// Copyright (c) 2026 OpenLator contributors
// SPDX-License-Identifier: BSD-3-Clause

#include "openemu_sdl_gamepads.h"

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

typedef struct oe_sdl_gamepad_entry {
    SDL_Gamepad *handle;
    SDL_JoystickID instance_id;
    int32_t player_index;
    uint16_t vendor_id;
    uint16_t product_id;
    uint16_t product_version;
    char *name;
    int32_t mapping_source;
    uint32_t capabilities;
    char guid[33];
} oe_sdl_gamepad_entry;

/* A layout this manager gave SDL, so a reconnect reports the same source. */
typedef struct oe_sdl_gamepad_known {
    char guid[33];
    int32_t source;
} oe_sdl_gamepad_known;

/* instance_id 0 marks a free entry; SDL borrows each entry as rumble user data. */
typedef struct oe_sdl_gamepad_virtual {
    SDL_JoystickID instance_id;
    SDL_Joystick *joystick;
    uint16_t rumble_low;
    uint16_t rumble_high;
} oe_sdl_gamepad_virtual;

#define OE_SDL_GAMEPAD_KNOWN_LIMIT 64
#define OE_SDL_GAMEPAD_VIRTUAL_LIMIT 8
#define OE_SDL_GAMEPAD_DATABASE_LIMIT (2 * 1024 * 1024)

struct oe_sdl_gamepads {
    oe_sdl_gamepad_callbacks callbacks;
    void *user_data;
    oe_sdl_gamepad_entry *entries;
    size_t count;
    size_t capacity;
    bool sdl_initialized;
    char *database;
    oe_sdl_gamepad_known known[OE_SDL_GAMEPAD_KNOWN_LIMIT];
    size_t known_count;
    oe_sdl_gamepad_virtual virtuals[OE_SDL_GAMEPAD_VIRTUAL_LIMIT];
    char last_error[256];
};

static void oe_copy_error(char *destination, size_t capacity, const char *message)
{
    if (destination == NULL || capacity == 0) {
        return;
    }
    if (message == NULL || message[0] == '\0') {
        message = "unknown error";
    }
    (void)snprintf(destination, capacity, "%s", message);
}

static void oe_set_last_error(oe_sdl_gamepads *gamepads, const char *message)
{
    oe_copy_error(gamepads->last_error, sizeof(gamepads->last_error), message);
}

static char *oe_copy_string(const char *source)
{
    size_t length;
    char *copy;

    if (source == NULL || source[0] == '\0') {
        source = "Unknown gamepad";
    }

    length = strlen(source);
    if (length == SIZE_MAX) {
        return NULL;
    }
    copy = malloc(length + 1);
    if (copy != NULL) {
        memcpy(copy, source, length + 1);
    }
    return copy;
}

static ptrdiff_t oe_find_entry(
    const oe_sdl_gamepads *gamepads,
    SDL_JoystickID instance_id)
{
    size_t index;

    for (index = 0; index < gamepads->count; index++) {
        if (gamepads->entries[index].instance_id == instance_id) {
            return (ptrdiff_t)index;
        }
    }
    return -1;
}

static bool oe_player_is_used(
    const oe_sdl_gamepads *gamepads,
    int32_t player_index,
    SDL_JoystickID except_instance_id)
{
    size_t index;

    if (player_index < 0) {
        return false;
    }

    for (index = 0; index < gamepads->count; index++) {
        const oe_sdl_gamepad_entry *entry = &gamepads->entries[index];
        if (entry->instance_id != except_instance_id &&
            entry->player_index == player_index) {
            return true;
        }
    }
    return false;
}

static int32_t oe_first_available_player(const oe_sdl_gamepads *gamepads)
{
    int32_t player_index = 0;

    while (player_index < INT32_MAX &&
        oe_player_is_used(gamepads, player_index, 0)) {
        player_index++;
    }
    return player_index;
}

static bool oe_reserve_entries(oe_sdl_gamepads *gamepads, size_t required)
{
    oe_sdl_gamepad_entry *new_entries;
    size_t new_capacity;

    if (required <= gamepads->capacity) {
        return true;
    }

    new_capacity = gamepads->capacity == 0 ? 4 : gamepads->capacity;
    while (new_capacity < required) {
        if (new_capacity > SIZE_MAX / 2) {
            oe_set_last_error(gamepads, "too many gamepads");
            return false;
        }
        new_capacity *= 2;
    }
    if (new_capacity > SIZE_MAX / sizeof(*new_entries)) {
        oe_set_last_error(gamepads, "too many gamepads");
        return false;
    }

    new_entries = realloc(
        gamepads->entries,
        new_capacity * sizeof(*new_entries));
    if (new_entries == NULL) {
        oe_set_last_error(gamepads, "out of memory");
        return false;
    }

    gamepads->entries = new_entries;
    gamepads->capacity = new_capacity;
    return true;
}

static void oe_fill_device_info(
    const oe_sdl_gamepad_entry *entry,
    oe_sdl_gamepad_device_info *device)
{
    device->instance_id = (uint32_t)entry->instance_id;
    device->player_index = entry->player_index;
    device->vendor_id = entry->vendor_id;
    device->product_id = entry->product_id;
    device->product_version = entry->product_version;
    device->name = entry->name != NULL ? entry->name : "Unknown gamepad";
    device->mapping_source = entry->mapping_source;
    device->capabilities = entry->capabilities;
    device->guid = entry->guid;
}

static int32_t oe_known_source(const oe_sdl_gamepads *gamepads, const char *guid)
{
    size_t index;
    for (index = 0; index < gamepads->known_count; index++) {
        if (strcmp(gamepads->known[index].guid, guid) == 0) {
            return gamepads->known[index].source;
        }
    }
    return OE_SDL_GAMEPAD_MAPPING_SDL;
}

static void oe_remember_source(oe_sdl_gamepads *gamepads, const char *guid, int32_t source)
{
    size_t index;
    for (index = 0; index < gamepads->known_count; index++) {
        if (strcmp(gamepads->known[index].guid, guid) == 0) {
            gamepads->known[index].source = source;
            return;
        }
    }
    if (gamepads->known_count == OE_SDL_GAMEPAD_KNOWN_LIMIT) {
        /* Oldest first out; a forgotten pad only reports SDL as its source. */
        memmove(&gamepads->known[0], &gamepads->known[1],
            (OE_SDL_GAMEPAD_KNOWN_LIMIT - 1) * sizeof(gamepads->known[0]));
        gamepads->known_count--;
    }
    (void)snprintf(gamepads->known[gamepads->known_count].guid,
        sizeof(gamepads->known[0].guid), "%s", guid);
    gamepads->known[gamepads->known_count].source = source;
    gamepads->known_count++;
}

static uint32_t oe_capabilities(SDL_Gamepad *handle)
{
    SDL_PropertiesID properties = SDL_GetGamepadProperties(handle);
    uint32_t capabilities = 0;
    if (properties != 0) {
        if (SDL_GetBooleanProperty(properties, SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false)) {
            capabilities |= OE_SDL_GAMEPAD_CAN_RUMBLE;
        }
        if (SDL_GetBooleanProperty(properties, SDL_PROP_GAMEPAD_CAP_PLAYER_LED_BOOLEAN, false)) {
            capabilities |= OE_SDL_GAMEPAD_HAS_PLAYER_LEDS;
        }
        if (SDL_GetBooleanProperty(properties, SDL_PROP_GAMEPAD_CAP_RGB_LED_BOOLEAN, false)) {
            capabilities |= OE_SDL_GAMEPAD_HAS_LIGHT;
        }
    }
    if (SDL_GamepadHasButton(handle, SDL_GAMEPAD_BUTTON_GUIDE)) {
        capabilities |= OE_SDL_GAMEPAD_HAS_GUIDE;
    }
    return capabilities;
}

static void oe_emit_device_event(
    oe_sdl_gamepads *gamepads,
    oe_sdl_gamepad_device_event event,
    const oe_sdl_gamepad_entry *entry)
{
    oe_sdl_gamepad_device_info device;

    if (gamepads->callbacks.device == NULL) {
        return;
    }

    oe_fill_device_info(entry, &device);
    gamepads->callbacks.device(gamepads->user_data, event, &device);
}

static bool oe_open_gamepad(
    oe_sdl_gamepads *gamepads,
    SDL_JoystickID instance_id)
{
    SDL_Gamepad *handle;
    oe_sdl_gamepad_entry *entry;
    const char *name;
    int sdl_player;
    int32_t player_index;

    if (oe_find_entry(gamepads, instance_id) >= 0) {
        return true;
    }

    handle = SDL_OpenGamepad(instance_id);
    if (handle == NULL) {
        oe_set_last_error(gamepads, SDL_GetError());
        return false;
    }

    if (!oe_reserve_entries(gamepads, gamepads->count + 1)) {
        SDL_CloseGamepad(handle);
        return false;
    }

    name = SDL_GetGamepadName(handle);
    entry = &gamepads->entries[gamepads->count];
    memset(entry, 0, sizeof(*entry));
    entry->name = oe_copy_string(name);
    if (entry->name == NULL) {
        oe_set_last_error(gamepads, "out of memory");
        SDL_CloseGamepad(handle);
        return false;
    }

    sdl_player = SDL_GetGamepadPlayerIndex(handle);
    if (sdl_player >= 0 && sdl_player <= INT32_MAX &&
        !oe_player_is_used(gamepads, (int32_t)sdl_player, instance_id)) {
        player_index = (int32_t)sdl_player;
    } else {
        player_index = oe_first_available_player(gamepads);
    }

    entry->handle = handle;
    entry->instance_id = instance_id;
    entry->player_index = player_index;
    entry->vendor_id = SDL_GetGamepadVendor(handle);
    entry->product_id = SDL_GetGamepadProduct(handle);
    entry->product_version = SDL_GetGamepadProductVersion(handle);
    SDL_GUIDToString(SDL_GetGamepadGUIDForID(instance_id), entry->guid, sizeof(entry->guid));
    entry->mapping_source = oe_known_source(gamepads, entry->guid);
    entry->capabilities = oe_capabilities(handle);
    gamepads->count++;

    /* Player metadata/LED behavior is helpful but not adapter state. */
    (void)SDL_SetGamepadPlayerIndex(handle, player_index);
    oe_emit_device_event(gamepads, OE_SDL_GAMEPAD_DEVICE_CONNECTED, entry);
    return true;
}

/*
 * A joystick SDL has no layout for: the bundled database's layout, or else a
 * generated standard one. Wheels, flight sticks and throttles are left alone.
 */
static bool oe_open_unmapped(oe_sdl_gamepads *gamepads, SDL_JoystickID instance_id)
{
    SDL_Joystick *joystick;
    SDL_JoystickType type;
    char guid[33];
    char mapping[4096];
    size_t length = 0;
    int32_t source = OE_SDL_GAMEPAD_MAPPING_BUNDLED;
    bool opened = false;
    if (oe_find_entry(gamepads, instance_id) >= 0) {
        return true;
    }
    if (SDL_IsGamepad(instance_id)) {
        return oe_open_gamepad(gamepads, instance_id);
    }
    type = SDL_GetJoystickTypeForID(instance_id);
    if (type == SDL_JOYSTICK_TYPE_WHEEL || type == SDL_JOYSTICK_TYPE_FLIGHT_STICK ||
        type == SDL_JOYSTICK_TYPE_THROTTLE || type == SDL_JOYSTICK_TYPE_GUITAR ||
        type == SDL_JOYSTICK_TYPE_DRUM_KIT) {
        return true;
    }
    joystick = SDL_OpenJoystick(instance_id);
    if (joystick == NULL) {
        oe_set_last_error(gamepads, SDL_GetError());
        return false;
    }
    SDL_GUIDToString(SDL_GetJoystickGUID(joystick), guid, sizeof(guid));
    if (gamepads->database != NULL) {
        length = oe_sdl_gamepads_find_mapping(gamepads->database, guid, mapping, sizeof(mapping));
    }
    if (length == 0) {
        source = OE_SDL_GAMEPAD_MAPPING_GENERATED;
        length = oe_sdl_gamepads_default_mapping(guid, SDL_GetJoystickName(joystick),
            SDL_GetNumJoystickButtons(joystick), SDL_GetNumJoystickAxes(joystick),
            SDL_GetNumJoystickHats(joystick), mapping, sizeof(mapping));
    }
    if (length == 0) {
        /* Fewer than four buttons: not a pad this app can play with. */
        SDL_CloseJoystick(joystick);
        return true;
    }
    oe_remember_source(gamepads, guid, source);
    if (!SDL_SetGamepadMapping(instance_id, mapping)) {
        oe_set_last_error(gamepads, SDL_GetError());
    } else {
        opened = oe_open_gamepad(gamepads, instance_id);
    }
    SDL_CloseJoystick(joystick);
    return opened;
}

static void oe_remove_gamepad(
    oe_sdl_gamepads *gamepads,
    SDL_JoystickID instance_id)
{
    ptrdiff_t found = oe_find_entry(gamepads, instance_id);
    size_t index;
    oe_sdl_gamepad_entry *entry;

    if (found < 0) {
        return;
    }

    index = (size_t)found;
    entry = &gamepads->entries[index];
    oe_emit_device_event(gamepads, OE_SDL_GAMEPAD_DEVICE_DISCONNECTED, entry);
    SDL_CloseGamepad(entry->handle);
    free(entry->name);

    if (index + 1 < gamepads->count) {
        memmove(
            &gamepads->entries[index],
            &gamepads->entries[index + 1],
            (gamepads->count - index - 1) * sizeof(*entry));
    }
    gamepads->count--;
}

static oe_sdl_gamepad_button oe_map_button(Uint8 button)
{
    switch ((SDL_GamepadButton)button) {
    case SDL_GAMEPAD_BUTTON_SOUTH:
        return OE_SDL_GAMEPAD_BUTTON_SOUTH;
    case SDL_GAMEPAD_BUTTON_EAST:
        return OE_SDL_GAMEPAD_BUTTON_EAST;
    case SDL_GAMEPAD_BUTTON_WEST:
        return OE_SDL_GAMEPAD_BUTTON_WEST;
    case SDL_GAMEPAD_BUTTON_NORTH:
        return OE_SDL_GAMEPAD_BUTTON_NORTH;
    case SDL_GAMEPAD_BUTTON_BACK:
        return OE_SDL_GAMEPAD_BUTTON_BACK;
    case SDL_GAMEPAD_BUTTON_GUIDE:
        return OE_SDL_GAMEPAD_BUTTON_GUIDE;
    case SDL_GAMEPAD_BUTTON_START:
        return OE_SDL_GAMEPAD_BUTTON_START;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK:
        return OE_SDL_GAMEPAD_BUTTON_LEFT_STICK;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK:
        return OE_SDL_GAMEPAD_BUTTON_RIGHT_STICK;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
        return OE_SDL_GAMEPAD_BUTTON_LEFT_SHOULDER;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
        return OE_SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER;
    case SDL_GAMEPAD_BUTTON_DPAD_UP:
        return OE_SDL_GAMEPAD_BUTTON_DPAD_UP;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
        return OE_SDL_GAMEPAD_BUTTON_DPAD_DOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
        return OE_SDL_GAMEPAD_BUTTON_DPAD_LEFT;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
        return OE_SDL_GAMEPAD_BUTTON_DPAD_RIGHT;
    case SDL_GAMEPAD_BUTTON_MISC1:
        return OE_SDL_GAMEPAD_BUTTON_MISC1;
    case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1:
        return OE_SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1;
    case SDL_GAMEPAD_BUTTON_LEFT_PADDLE1:
        return OE_SDL_GAMEPAD_BUTTON_LEFT_PADDLE1;
    case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2:
        return OE_SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2;
    case SDL_GAMEPAD_BUTTON_LEFT_PADDLE2:
        return OE_SDL_GAMEPAD_BUTTON_LEFT_PADDLE2;
    case SDL_GAMEPAD_BUTTON_TOUCHPAD:
        return OE_SDL_GAMEPAD_BUTTON_TOUCHPAD;
    case SDL_GAMEPAD_BUTTON_MISC2:
        return OE_SDL_GAMEPAD_BUTTON_MISC2;
    case SDL_GAMEPAD_BUTTON_MISC3:
        return OE_SDL_GAMEPAD_BUTTON_MISC3;
    case SDL_GAMEPAD_BUTTON_MISC4:
        return OE_SDL_GAMEPAD_BUTTON_MISC4;
    case SDL_GAMEPAD_BUTTON_MISC5:
        return OE_SDL_GAMEPAD_BUTTON_MISC5;
    case SDL_GAMEPAD_BUTTON_MISC6:
        return OE_SDL_GAMEPAD_BUTTON_MISC6;
    case SDL_GAMEPAD_BUTTON_INVALID:
    case SDL_GAMEPAD_BUTTON_COUNT:
    default:
        return OE_SDL_GAMEPAD_BUTTON_UNKNOWN;
    }
}

static oe_sdl_gamepad_axis oe_map_axis(Uint8 axis)
{
    switch ((SDL_GamepadAxis)axis) {
    case SDL_GAMEPAD_AXIS_LEFTX:
        return OE_SDL_GAMEPAD_AXIS_LEFT_X;
    case SDL_GAMEPAD_AXIS_LEFTY:
        return OE_SDL_GAMEPAD_AXIS_LEFT_Y;
    case SDL_GAMEPAD_AXIS_RIGHTX:
        return OE_SDL_GAMEPAD_AXIS_RIGHT_X;
    case SDL_GAMEPAD_AXIS_RIGHTY:
        return OE_SDL_GAMEPAD_AXIS_RIGHT_Y;
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
        return OE_SDL_GAMEPAD_AXIS_LEFT_TRIGGER;
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
        return OE_SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
    case SDL_GAMEPAD_AXIS_INVALID:
    case SDL_GAMEPAD_AXIS_COUNT:
    default:
        return OE_SDL_GAMEPAD_AXIS_UNKNOWN;
    }
}

static bool oe_ensure_event_device(
    oe_sdl_gamepads *gamepads,
    SDL_JoystickID instance_id,
    ptrdiff_t *index)
{
    *index = oe_find_entry(gamepads, instance_id);
    if (*index >= 0) {
        return true;
    }

    if (!oe_open_gamepad(gamepads, instance_id)) {
        return false;
    }
    *index = oe_find_entry(gamepads, instance_id);
    return *index >= 0;
}

static bool oe_dispatch_event(oe_sdl_gamepads *gamepads, const SDL_Event *event)
{
    ptrdiff_t found;
    oe_sdl_gamepad_entry *entry;

    switch (event->type) {
    case SDL_EVENT_JOYSTICK_ADDED:
        /* Mapped joysticks also arrive as GAMEPAD_ADDED; opening is idempotent. */
        return oe_open_unmapped(gamepads, event->jdevice.which);
    case SDL_EVENT_GAMEPAD_ADDED:
        return oe_open_gamepad(gamepads, event->gdevice.which);

    case SDL_EVENT_GAMEPAD_REMOVED:
        oe_remove_gamepad(gamepads, event->gdevice.which);
        return true;

    case SDL_EVENT_GAMEPAD_REMAPPED:
        found = oe_find_entry(gamepads, event->gdevice.which);
        if (found >= 0) {
            oe_emit_device_event(
                gamepads,
                OE_SDL_GAMEPAD_DEVICE_REMAPPED,
                &gamepads->entries[found]);
        }
        return true;

    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        if (!oe_ensure_event_device(gamepads, event->gbutton.which, &found)) {
            return false;
        }
        entry = &gamepads->entries[found];
        if (gamepads->callbacks.button != NULL) {
            gamepads->callbacks.button(
                gamepads->user_data,
                (uint32_t)entry->instance_id,
                entry->player_index,
                oe_map_button(event->gbutton.button),
                event->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN,
                event->gbutton.timestamp);
        }
        return true;

    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (!oe_ensure_event_device(gamepads, event->gaxis.which, &found)) {
            return false;
        }
        entry = &gamepads->entries[found];
        if (gamepads->callbacks.axis != NULL) {
            gamepads->callbacks.axis(
                gamepads->user_data,
                (uint32_t)entry->instance_id,
                entry->player_index,
                oe_map_axis(event->gaxis.axis),
                event->gaxis.value,
                event->gaxis.timestamp);
        }
        return true;

    default:
        /* Touchpad, sensor, capsense, and update-complete stay higher-level. */
        return true;
    }
}

static char *oe_read_database(const char *path)
{
    SDL_IOStream *stream;
    Sint64 size;
    char *text;
    size_t read;
    if (path == NULL || path[0] == '\0') {
        return NULL;
    }
    stream = SDL_IOFromFile(path, "rb");
    if (stream == NULL) {
        return NULL;
    }
    size = SDL_GetIOSize(stream);
    if (size <= 0 || size > OE_SDL_GAMEPAD_DATABASE_LIMIT) {
        SDL_CloseIO(stream);
        return NULL;
    }
    text = malloc((size_t)size + 1);
    if (text == NULL) {
        SDL_CloseIO(stream);
        return NULL;
    }
    read = SDL_ReadIO(stream, text, (size_t)size);
    SDL_CloseIO(stream);
    text[read] = '\0';
    return text;
}

oe_sdl_gamepads *oe_sdl_gamepads_create(
    const oe_sdl_gamepad_callbacks *callbacks,
    void *user_data,
    const char *mapping_database_path,
    char *error_message,
    size_t error_message_capacity)
{
    oe_sdl_gamepads *gamepads;
    SDL_JoystickID *instance_ids;
    int count = 0;
    int index;

    if (error_message != NULL && error_message_capacity != 0) {
        error_message[0] = '\0';
    }

    gamepads = calloc(1, sizeof(*gamepads));
    if (gamepads == NULL) {
        oe_copy_error(error_message, error_message_capacity, "out of memory");
        return NULL;
    }

    if (callbacks != NULL) {
        gamepads->callbacks = *callbacks;
    }
    gamepads->user_data = user_data;
    gamepads->database = oe_read_database(mapping_database_path);
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        oe_copy_error(error_message, error_message_capacity, SDL_GetError());
        free(gamepads->database);
        free(gamepads);
        return NULL;
    }
    gamepads->sdl_initialized = true;
    SDL_SetGamepadEventsEnabled(true);
    SDL_SetJoystickEventsEnabled(true);
    instance_ids = SDL_GetJoysticks(&count);
    if (count > 0 && instance_ids == NULL) {
        oe_copy_error(error_message, error_message_capacity, SDL_GetError());
        oe_sdl_gamepads_destroy(gamepads);
        return NULL;
    }

    for (index = 0; index < count; index++) {
        /* A device can disappear between enumeration and open; keep the manager. */
        (void)oe_open_unmapped(gamepads, instance_ids[index]);
    }
    SDL_free(instance_ids);
    return gamepads;
}

void oe_sdl_gamepads_destroy(oe_sdl_gamepads *gamepads)
{
    size_t index;

    if (gamepads == NULL) {
        return;
    }

    for (index = 0; index < gamepads->count; index++) {
        SDL_CloseGamepad(gamepads->entries[index].handle);
        free(gamepads->entries[index].name);
    }
    free(gamepads->entries);
    for (index = 0; index < OE_SDL_GAMEPAD_VIRTUAL_LIMIT; index++) {
        if (gamepads->virtuals[index].instance_id != 0) {
            SDL_CloseJoystick(gamepads->virtuals[index].joystick);
            (void)SDL_DetachVirtualJoystick(gamepads->virtuals[index].instance_id);
        }
    }
    free(gamepads->database);

    if (gamepads->sdl_initialized) {
        SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    }
    free(gamepads);
}

bool oe_sdl_gamepads_poll(
    oe_sdl_gamepads *gamepads,
    size_t *processed_events)
{
    SDL_Event events[32];
    size_t processed = 0;
    bool succeeded = true;
    int received;
    int index;

    if (processed_events != NULL) {
        *processed_events = 0;
    }
    if (gamepads == NULL) {
        return false;
    }

    gamepads->last_error[0] = '\0';
    SDL_PumpEvents();
    /* Joystick events precede their gamepad events; only ADDED matters here
     * (unmapped pads). The rest are dropped so they cannot fill SDL's queue. */
    do {
        received = SDL_PeepEvents(
            events,
            (int)(sizeof(events) / sizeof(events[0])),
            SDL_GETEVENT,
            SDL_EVENT_JOYSTICK_AXIS_MOTION,
            SDL_EVENT_GAMEPAD_AXIS_MOTION - 1);
        if (received < 0) {
            oe_set_last_error(gamepads, SDL_GetError());
            succeeded = false;
            break;
        }
        for (index = 0; index < received; index++) {
            processed++;
            if (events[index].type == SDL_EVENT_JOYSTICK_ADDED &&
                !oe_dispatch_event(gamepads, &events[index])) {
                succeeded = false;
            }
        }
    } while (received == (int)(sizeof(events) / sizeof(events[0])));
    do {
        received = SDL_PeepEvents(
            events,
            (int)(sizeof(events) / sizeof(events[0])),
            SDL_GETEVENT,
            SDL_EVENT_GAMEPAD_AXIS_MOTION,
            SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED);
        if (received < 0) {
            oe_set_last_error(gamepads, SDL_GetError());
            succeeded = false;
            break;
        }

        for (index = 0; index < received; index++) {
            processed++;
            if (!oe_dispatch_event(gamepads, &events[index])) {
                succeeded = false;
            }
        }
    } while (received == (int)(sizeof(events) / sizeof(events[0])));

    if (processed_events != NULL) {
        *processed_events = processed;
    }
    return succeeded;
}

size_t oe_sdl_gamepads_count(const oe_sdl_gamepads *gamepads)
{
    return gamepads != NULL ? gamepads->count : 0;
}

bool oe_sdl_gamepads_device_at(
    const oe_sdl_gamepads *gamepads,
    size_t index,
    oe_sdl_gamepad_device_info *device)
{
    if (gamepads == NULL || device == NULL || index >= gamepads->count) {
        return false;
    }

    oe_fill_device_info(&gamepads->entries[index], device);
    return true;
}

bool oe_sdl_gamepads_assign_player(
    oe_sdl_gamepads *gamepads,
    uint32_t instance_id,
    int32_t player_index)
{
    ptrdiff_t found;
    oe_sdl_gamepad_entry *entry;

    if (gamepads == NULL || player_index < -1) {
        return false;
    }

    gamepads->last_error[0] = '\0';
    found = oe_find_entry(gamepads, (SDL_JoystickID)instance_id);
    if (found < 0) {
        oe_set_last_error(gamepads, "gamepad instance is not connected");
        return false;
    }
    if (oe_player_is_used(
            gamepads,
            player_index,
            (SDL_JoystickID)instance_id)) {
        oe_set_last_error(gamepads, "player index is already assigned");
        return false;
    }

    entry = &gamepads->entries[found];
    if (entry->player_index == player_index) {
        return true;
    }

    entry->player_index = player_index;
    (void)SDL_SetGamepadPlayerIndex(entry->handle, player_index);
    oe_emit_device_event(
        gamepads,
        OE_SDL_GAMEPAD_DEVICE_PLAYER_CHANGED,
        entry);
    return true;
}

const char *oe_sdl_gamepads_last_error(const oe_sdl_gamepads *gamepads)
{
    return gamepads != NULL ? gamepads->last_error : "gamepad manager is NULL";
}

bool oe_sdl_gamepads_rumble(
    oe_sdl_gamepads *gamepads,
    uint32_t instance_id,
    uint16_t low_frequency,
    uint16_t high_frequency,
    uint32_t duration_ms)
{
    ptrdiff_t found;
    if (gamepads == NULL) {
        return false;
    }
    gamepads->last_error[0] = '\0';
    found = oe_find_entry(gamepads, (SDL_JoystickID)instance_id);
    if (found < 0) {
        oe_set_last_error(gamepads, "gamepad instance is not connected");
        return false;
    }
    if (!SDL_RumbleGamepad(gamepads->entries[found].handle, low_frequency, high_frequency, duration_ms)) {
        oe_set_last_error(gamepads, SDL_GetError());
        return false;
    }
    return true;
}

static bool oe_is_guid(const char *text)
{
    size_t index;
    for (index = 0; index < 32; index++) {
        if (!isxdigit((unsigned char)text[index])) {
            return false;
        }
    }
    return true;
}

static void oe_guid_variant(const char *source, char *destination, bool crc, bool version)
{
    size_t index;
    for (index = 0; index < 32; index++) {
        destination[index] = (char)tolower((unsigned char)source[index]);
    }
    destination[32] = '\0';
    if (crc) {
        memset(destination + 4, '0', 4);
    }
    if (version) {
        memset(destination + 24, '0', 4);
    }
}

size_t oe_sdl_gamepads_find_mapping(
    const char *database,
    const char *guid,
    char *mapping,
    size_t mapping_capacity)
{
    int pass;
    if (database == NULL || guid == NULL || mapping == NULL || mapping_capacity == 0 ||
        !oe_is_guid(guid) || guid[32] != '\0') {
        return 0;
    }
    mapping[0] = '\0';
    /* Exact first; then entries recorded without SDL's name CRC, then also
     * without the product version, as SDL itself matches them. */
    for (pass = 0; pass < 3; pass++) {
        char wanted[33];
        const char *line = database;
        oe_guid_variant(guid, wanted, pass >= 1, pass >= 2);
        while (*line != '\0') {
            const char *end = strchr(line, '\n');
            size_t length = end != NULL ? (size_t)(end - line) : strlen(line);
            while (length > 0 && (line[length - 1] == '\r' || line[length - 1] == ' ')) {
                length--;
            }
            if (length > 33 && line[0] != '#' && line[32] == ',' && oe_is_guid(line)) {
                char candidate[33];
                const char *platform = NULL;
                const char *cursor;
                oe_guid_variant(line, candidate, pass >= 1, pass >= 2);
                for (cursor = line; cursor + 9 <= line + length; cursor++) {
                    if (strncmp(cursor, "platform:", 9) == 0) {
                        platform = cursor + 9;
                        break;
                    }
                }
                if (strcmp(candidate, wanted) == 0 &&
                    (platform == NULL || strncmp(platform, "Linux", 5) == 0) &&
                    length < mapping_capacity) {
                    memcpy(mapping, line, length);
                    mapping[length] = '\0';
                    return length;
                }
            }
            if (end == NULL) {
                break;
            }
            line = end + 1;
        }
    }
    return 0;
}

size_t oe_sdl_gamepads_default_mapping(
    const char *guid,
    const char *name,
    int32_t buttons,
    int32_t axes,
    int32_t hats,
    char *mapping,
    size_t mapping_capacity)
{
    char clean[128];
    size_t used = 0;
    size_t index;
    int written;
    if (guid == NULL || mapping == NULL || mapping_capacity == 0 ||
        !oe_is_guid(guid) || guid[32] != '\0' || buttons < 4) {
        return 0;
    }
    if (name == NULL || name[0] == '\0') {
        name = "Controller";
    }
    for (index = 0; name[index] != '\0' && index + 1 < sizeof(clean); index++) {
        /* Commas separate mapping fields. */
        clean[index] = name[index] == ',' || (unsigned char)name[index] < 0x20 ? ' ' : name[index];
    }
    clean[index] = '\0';
#define OE_APPEND(...) do { \
        written = snprintf(mapping + used, mapping_capacity - used, __VA_ARGS__); \
        if (written < 0 || (size_t)written >= mapping_capacity - used) { mapping[0] = '\0'; return 0; } \
        used += (size_t)written; \
    } while (0)
    /* The common generic-HID order: face buttons, shoulders, then either
     * trigger buttons or Select/Start, then stick clicks. */
    OE_APPEND("%s,%s,a:b0,b:b1,x:b2,y:b3,", guid, clean);
    if (buttons >= 6) {
        OE_APPEND("leftshoulder:b4,rightshoulder:b5,");
    }
    if (buttons >= 10) {
        OE_APPEND("lefttrigger:b6,righttrigger:b7,back:b8,start:b9,");
        if (buttons >= 12) {
            OE_APPEND("leftstick:b10,rightstick:b11,");
        }
        if (buttons >= 13) {
            OE_APPEND("guide:b12,");
        }
    } else if (buttons >= 8) {
        OE_APPEND("back:b6,start:b7,");
        if (buttons >= 9) {
            OE_APPEND("guide:b8,");
        }
    } else if (buttons >= 5) {
        OE_APPEND("start:b%d,", (int)buttons - 1);
    }
    if (axes >= 2) {
        OE_APPEND("leftx:a0,lefty:a1,");
    }
    if (axes >= 4) {
        OE_APPEND("rightx:a2,righty:a3,");
    }
    if (axes >= 6 && buttons < 10) {
        OE_APPEND("lefttrigger:a4,righttrigger:a5,");
    }
    if (hats >= 1) {
        OE_APPEND("dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8,");
    } else if (axes >= 2) {
        /* Retro pads often report their cross as the first two axes. */
        OE_APPEND("dpup:-a1,dpdown:+a1,dpleft:-a0,dpright:+a0,");
    }
#undef OE_APPEND
    return used;
}

static oe_sdl_gamepad_virtual *oe_find_virtual(oe_sdl_gamepads *gamepads, uint32_t instance_id)
{
    size_t index;
    if (instance_id == 0) {
        return NULL;
    }
    for (index = 0; index < OE_SDL_GAMEPAD_VIRTUAL_LIMIT; index++) {
        if (gamepads->virtuals[index].instance_id == (SDL_JoystickID)instance_id) {
            return &gamepads->virtuals[index];
        }
    }
    return NULL;
}

static bool SDLCALL oe_virtual_rumble(void *user_data, Uint16 low, Uint16 high)
{
    oe_sdl_gamepad_virtual *device = user_data;
    device->rumble_low = low;
    device->rumble_high = high;
    return true;
}

uint32_t oe_sdl_gamepads_attach_virtual(
    oe_sdl_gamepads *gamepads,
    const char *name,
    uint16_t vendor_id,
    uint16_t product_id,
    bool mapped)
{
    SDL_VirtualJoystickDesc description;
    oe_sdl_gamepad_virtual *device = NULL;
    SDL_JoystickID instance_id;
    size_t index;
    if (gamepads == NULL) {
        return 0;
    }
    for (index = 0; index < OE_SDL_GAMEPAD_VIRTUAL_LIMIT && device == NULL; index++) {
        if (gamepads->virtuals[index].instance_id == 0) {
            device = &gamepads->virtuals[index];
        }
    }
    if (device == NULL) {
        oe_set_last_error(gamepads, "too many virtual gamepads");
        return 0;
    }
    memset(device, 0, sizeof(*device));
    SDL_INIT_INTERFACE(&description);
    description.name = name != NULL ? name : "Virtual controller";
    description.vendor_id = vendor_id;
    description.product_id = product_id;
    description.userdata = device;
    description.Rumble = oe_virtual_rumble;
    if (mapped) {
        /* The standard buttons and every axis, in SDL gamepad order. */
        description.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        description.nbuttons = SDL_GAMEPAD_BUTTON_DPAD_RIGHT + 1;
        description.naxes = SDL_GAMEPAD_AXIS_COUNT;
    } else {
        description.type = SDL_JOYSTICK_TYPE_UNKNOWN;
        description.nbuttons = 12;
        description.naxes = 4;
        description.nhats = 1;
    }
    instance_id = SDL_AttachVirtualJoystick(&description);
    if (instance_id == 0) {
        oe_set_last_error(gamepads, SDL_GetError());
        return 0;
    }
    device->joystick = SDL_OpenJoystick(instance_id);
    if (device->joystick == NULL) {
        oe_set_last_error(gamepads, SDL_GetError());
        (void)SDL_DetachVirtualJoystick(instance_id);
        return 0;
    }
    device->instance_id = instance_id;
    return (uint32_t)instance_id;
}

bool oe_sdl_gamepads_detach_virtual(oe_sdl_gamepads *gamepads, uint32_t instance_id)
{
    oe_sdl_gamepad_virtual *device;
    if (gamepads == NULL || (device = oe_find_virtual(gamepads, instance_id)) == NULL) {
        return false;
    }
    SDL_CloseJoystick(device->joystick);
    (void)SDL_DetachVirtualJoystick(device->instance_id);
    memset(device, 0, sizeof(*device));
    return true;
}

bool oe_sdl_gamepads_set_virtual_button(
    oe_sdl_gamepads *gamepads,
    uint32_t instance_id,
    int32_t button,
    bool pressed)
{
    oe_sdl_gamepad_virtual *device;
    if (gamepads == NULL || (device = oe_find_virtual(gamepads, instance_id)) == NULL) {
        return false;
    }
    return SDL_SetJoystickVirtualButton(device->joystick, button, pressed);
}

bool oe_sdl_gamepads_virtual_rumble(
    oe_sdl_gamepads *gamepads,
    uint32_t instance_id,
    uint16_t *low_frequency,
    uint16_t *high_frequency)
{
    oe_sdl_gamepad_virtual *device;
    if (gamepads == NULL || low_frequency == NULL || high_frequency == NULL ||
        (device = oe_find_virtual(gamepads, instance_id)) == NULL) {
        return false;
    }
    *low_frequency = device->rumble_low;
    *high_frequency = device->rumble_high;
    return true;
}
