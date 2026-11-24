// Copyright (c) 2026 OpenLator contributors
// SPDX-License-Identifier: BSD-3-Clause

#ifndef OPENLATOR_UI_H
#define OPENLATOR_UI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Gtk and GLib types deliberately do not cross this boundary.  The facade is
 * suitable for foreign-function callers and keeps ownership of every string passed
 * to GTK inside the implementation.
 */
typedef struct OELinuxUI OELinuxUI;

typedef enum OELinuxUILibrarySelectionKind {
    OE_LINUX_UI_LIBRARY_ALL_GAMES = 0,
    OE_LINUX_UI_LIBRARY_SYSTEM = 1,
    OE_LINUX_UI_LIBRARY_COLLECTION = 2,
    OE_LINUX_UI_LIBRARY_RECENTLY_PLAYED = 3,
    OE_LINUX_UI_LIBRARY_FAVORITES = 4,
} OELinuxUILibrarySelectionKind;

typedef enum OELinuxUINavigation {
    OE_LINUX_UI_NAVIGATE_UP = 0,
    OE_LINUX_UI_NAVIGATE_DOWN = 1,
    OE_LINUX_UI_NAVIGATE_LEFT = 2,
    OE_LINUX_UI_NAVIGATE_RIGHT = 3,
    OE_LINUX_UI_NAVIGATE_ACTIVATE = 4,
    OE_LINUX_UI_NAVIGATE_BACK = 5,
    OE_LINUX_UI_NAVIGATE_MENU = 6,
} OELinuxUINavigation;

typedef enum OELinuxUIImportOrigin {
    OE_LINUX_UI_IMPORT_DIALOG = 0,
    OE_LINUX_UI_IMPORT_APPLICATION_OPEN = 1,
    OE_LINUX_UI_IMPORT_DRAG_DROP = 2,
} OELinuxUIImportOrigin;

typedef enum OELinuxUIGameActionKind {
    OE_LINUX_UI_GAME_PLAY = 0,
    OE_LINUX_UI_GAME_TOGGLE_FAVORITE = 1,
    OE_LINUX_UI_GAME_SET_RATING = 2,
    OE_LINUX_UI_GAME_REMOVE_FROM_LIBRARY = 3,
    OE_LINUX_UI_GAME_DOWNLOAD_ARTWORK = 4,
    /* Answers to oe_linux_ui_ask_quick_save: close without a quick save, quick save
     * then close, or keep playing. Identifier unused. The game's own save is
     * written on every close. */
    OE_LINUX_UI_GAME_CLOSE_WITHOUT_SAVING = 5,
    OE_LINUX_UI_GAME_SAVE_AND_CLOSE = 6,
    OE_LINUX_UI_GAME_CLOSE_CANCELLED = 7,
    /* Answers to oe_linux_ui_ask_continue; identifier is the game. */
    OE_LINUX_UI_GAME_CONTINUE_QUICK_SAVE = 8,
    OE_LINUX_UI_GAME_START_IN_GAME_SAVE = 9,
    /* Undo on the toast after a quick save replaced another; identifier unused. */
    OE_LINUX_UI_GAME_UNDO_QUICK_SAVE = 10,
} OELinuxUIGameActionKind;

typedef enum OELinuxUIInputDeviceKind {
    OE_LINUX_UI_INPUT_KEYBOARD = 0,
    OE_LINUX_UI_INPUT_GAMEPAD = 1,
} OELinuxUIInputDeviceKind;

typedef enum OELinuxUIPreferenceKind {
    OE_LINUX_UI_PREFERENCE_AUTOMATIC_SAVE_ON_CLOSE = 0,
    OE_LINUX_UI_PREFERENCE_PAUSE_WHEN_INACTIVE = 1,
    OE_LINUX_UI_PREFERENCE_HUD_AUTO_HIDE = 2,
    /* Player window shape: active = Free (any size), else the game's shape. */
    OE_LINUX_UI_PREFERENCE_FREE_WINDOW_SHAPE = 3,
} OELinuxUIPreferenceKind;

typedef struct OELinuxUISidebarItem {
    const char *identifier;
    const char *name;
    const char *icon_name;
    uint32_t game_count;
} OELinuxUISidebarItem;

typedef struct OELinuxUIGame {
    const char *identifier;
    const char *title;
    const char *system_name;
    /* A local filesystem path. Pass NULL when artwork is not available. */
    const char *artwork_path;
    uint32_t rating;
    int favorite;
    /* Human-readable metadata prepared by the application. */
    const char *last_played;
    /* Unix epoch seconds; zero means never played. Used for chronological sort. */
    double last_played_timestamp;
} OELinuxUIGame;

typedef struct OELinuxUISaveState {
    const char *identifier;
    const char *name;
    const char *timestamp;
} OELinuxUISaveState;

typedef struct OELinuxUISavedSession {
    const char *identifier;
    const char *title;
    const char *description;
    const char *preview_path;
} OELinuxUISavedSession;

/* A screenshot in the library's Screenshots view; path is a local PNG. */
typedef struct OELinuxUIScreenshot {
    const char *identifier;
    const char *path;
    const char *title;
    const char *description;
} OELinuxUIScreenshot;

typedef struct OELinuxUICore {
    const char *identifier;
    const char *name;
    const char *version;
    const char *systems;
} OELinuxUICore;

typedef struct OELinuxUISystemFile {
    const char *identifier;
    const char *description;
    const char *system_name;
    const char *file_name;
    const char *status;
    int installed;
} OELinuxUISystemFile;

typedef struct OELinuxUIControl {
    const char *system_identifier;
    const char *system_name;
    const char *control_identifier;
    const char *control_label;
    /* Optional absolute path to OpenEmu's credited 500x500 controller art. */
    const char *controller_image_path;
    const char *device_identifier;
    OELinuxUIInputDeviceKind device_kind;
    const char *binding_label;
    const char *default_binding_label;
    uint32_t player_count;
    uint32_t player;
    uint32_t keyval;
    uint32_t default_keyval;
    double position_x;
    double position_y;
} OELinuxUIControl;

typedef struct OELinuxUIInputDevice {
    const char *identifier;
    const char *name;
    OELinuxUIInputDeviceKind kind;
    uint32_t player;
    /* Nullable note shown above the device's buttons, e.g. a guessed layout. */
    const char *detail;
} OELinuxUIInputDevice;

/* Callback string pointers are borrowed and remain valid only for the call. */
typedef void (*OELinuxUILibrarySelectionCallback)(
    void *context,
    OELinuxUILibrarySelectionKind kind,
    const char *identifier
);
typedef void (*OELinuxUIGameSelectionCallback)(
    void *context,
    const char *identifier
);
typedef void (*OELinuxUISearchCallback)(void *context, const char *query);
typedef void (*OELinuxUIActionCallback)(void *context);
typedef void (*OELinuxUITextCallback)(void *context, const char *value);
typedef void (*OELinuxUIImportCallback)(
    void *context,
    const char *path,
    OELinuxUIImportOrigin origin
);
typedef void (*OELinuxUIPollCallback)(
    void *context,
    double monotonic_seconds
);
typedef void (*OELinuxUIKeyCallback)(
    void *context,
    uint32_t keyval,
    uint32_t hardware_keycode,
    uint32_t modifiers,
    int pressed
);
typedef void (*OELinuxUIGameActivationCallback)(
    void *context,
    const char *identifier
);
typedef void (*OELinuxUIGameActionCallback)(
    void *context,
    const char *identifier,
    OELinuxUIGameActionKind action,
    uint32_t value
);
typedef void (*OELinuxUISaveStateLoadCallback)(
    void *context,
    const char *identifier
);
typedef void (*OELinuxUIPreferenceCallback)(
    void *context,
    OELinuxUIPreferenceKind preference,
    int active
);
typedef void (*OELinuxUISystemFileInstallCallback)(
    void *context,
    const char *identifier,
    const char *path
);
typedef void (*OELinuxUIControlBindingCallback)(
    void *context,
    const char *system_identifier,
    uint32_t player,
    const char *device_identifier,
    const char *control_identifier,
    uint32_t keyval
);
typedef void (*OELinuxUIControlCaptureCallback)(
    void *context,
    const char *system_identifier,
    uint32_t player,
    const char *device_identifier,
    const char *control_identifier
);
/* Settings → Controls moved a controller to another player (zero-based). */
typedef void (*OELinuxUIControlPlayerCallback)(
    void *context,
    const char *device_identifier,
    uint32_t player
);
typedef void (*OELinuxUIControlResetCallback)(
    void *context,
    const char *system_identifier,
    uint32_t player,
    const char *device_identifier
);
typedef int (*OELinuxUIKeyQueryCallback)(void *context, uint32_t keyval);
typedef void (*OELinuxUIToggleCallback)(void *context, int active);
typedef void (*OELinuxUIValueCallback)(void *context, double value);

typedef void (*OELinuxUISortCallback)(void *context, uint32_t mode);

typedef void (*OELinuxUITouchCallback)(void *context,uint64_t generation,const char *control,int pressed);

typedef struct OELinuxUICallbacks {
    void *context;
    OELinuxUILibrarySelectionCallback library_selection_changed;
    OELinuxUIGameSelectionCallback game_selection_changed;
    OELinuxUISearchCallback search_changed;
    /* Invoked once per local path, with dialog/application-open provenance. */
    OELinuxUIImportCallback import_requested;
    OELinuxUITextCallback new_collection_requested;
    OELinuxUIActionCallback organize_library_requested;
    OELinuxUITextCallback export_library_requested;
    OELinuxUIGameActivationCallback game_activated;
    OELinuxUIGameActionCallback game_action_requested;
    /* Player-window commands are always backed by the active core session. */
    OELinuxUIActionCallback game_closed;
    OELinuxUIToggleCallback game_paused;
    OELinuxUIActionCallback game_reset;
    OELinuxUIActionCallback save_state_requested;
    OELinuxUIActionCallback screenshot_requested;
    OELinuxUISaveStateLoadCallback load_save_state_requested;
    OELinuxUIPreferenceCallback preference_changed;
    OELinuxUISystemFileInstallCallback system_file_install_requested;
    OELinuxUIControlBindingCallback control_binding_requested;
    OELinuxUIControlCaptureCallback control_capture_requested;
    OELinuxUIControlResetCallback control_reset_requested;
    OELinuxUIValueCallback volume_changed;
    /* Invoked when gameplay loses focus so held keyboard controls are reset. */
    OELinuxUIActionCallback input_reset;
    OELinuxUIActionCallback test_pattern_requested;
    /* Optional device/event poll on GTK's main context, independent of visibility. */
    OELinuxUIPollCallback poll;
    /* GDK keyval/keycode event; emitted while the gameplay page is visible. */
    OELinuxUIKeyCallback key_event;
    /* Event-driven worker completion; wake() coalesces calls and always defers. */
    OELinuxUIActionCallback dispatch;
    /* Optional exact active-binding query, on GTK's thread. */
    OELinuxUIKeyQueryCallback key_is_bound;
    /* Optional paged-model owner. Sort modes: title0,rating1,recent2,system3.
     * With sort_changed installed, the owner supplies globally sorted pages. */
    OELinuxUISortCallback sort_changed;
    /* Always deferred, one outstanding request until set_paging/set_games. */
    OELinuxUIActionCallback load_more;
    /* Owner may finish asynchronous saves before calling quit(). */
    OELinuxUIActionCallback quit_requested;
    OELinuxUIActionCallback control_capture_cancelled;
    OELinuxUITouchCallback touch_input;
    OELinuxUIActionCallback load_more_saves;
    OELinuxUIActionCallback load_more_screenshots;
    OELinuxUIControlPlayerCallback control_player_requested;
} OELinuxUICallbacks;

/*
 * Creates the GtkApplication, but does not create a window until run().
 * application_id may be NULL; invalid IDs fall back to OpenEmu's default.
 */
OELinuxUI *oe_linux_ui_create(const char *application_id);

/*
 * Claims the application's D-Bus identity after the caller has installed its
 * callbacks and initialized the state those callbacks consume. Returns one
 * only when this process is the primary instance. The same instance may
 * subsequently be passed to oe_linux_ui_run_with_arguments(). D-Bus calls may
 * be dispatched after registration even before a main loop is running.
 */
int oe_linux_ui_register(OELinuxUI *ui);

/* GTK-owner only. Before a running game closes, the player window's save sheet
 * asks "Quick save before closing?" (or quitting). detail is the sheet's body.
 * The answer is a game action: CLOSE_WITHOUT_SAVING, SAVE_AND_CLOSE or CLOSE_CANCELLED. */
void oe_linux_ui_ask_quick_save(OELinuxUI *ui, const char *title, const char *detail, int quitting);
/* GTK-owner only. When a game's quick save is newer than its own save, the
 * library window's sheet asks where to continue. preview_path may be NULL.
 * The answer is a game action on game_id: CONTINUE_QUICK_SAVE or START_IN_GAME_SAVE. */
void oe_linux_ui_ask_continue(OELinuxUI *ui, const char *game_id, const char *title,
                              const char *detail, const char *preview_path);
/* GTK-owner only. A "saved" toast with Undo over the window in front; Undo is the
 * game action UNDO_QUICK_SAVE. */
void oe_linux_ui_show_undo_toast(OELinuxUI *ui, const char *message);

/* GTK-owner only: route0 is inactive,1 is navigation,2 is gameplay. Never
 * capture controllers while another application owns focus. */
int oe_linux_ui_controller_route(OELinuxUI *ui);
/* Standard native focus/activation/back/menu, with visible keyboard focus. */
int oe_linux_ui_navigate(OELinuxUI *ui, OELinuxUINavigation command);
/* Current session's native touch surface, using its keyboard control metadata.
 * NULL clears the surface; generation rejects queued input from older sessions. */
void oe_linux_ui_set_touch_system(OELinuxUI *ui,const char *system,uint64_t generation);



/*
 * Waits for the lock-holding primary to own its D-Bus name, then forwards
 * activation or command-line files. Returns one only when forwarding reached
 * a remote instance; it never claims the name itself while waiting.
 */
int oe_linux_ui_forward_to_existing(
    const char *application_id,
    int argc,
    char **argv,
    uint32_t timeout_milliseconds
);

/* Activates an already-running application. Returns one when it was remote. */
int oe_linux_ui_activate_existing(const char *application_id);

/* Must be called after oe_linux_ui_run() returns, on the GTK/main thread. */
void oe_linux_ui_destroy(OELinuxUI *ui);

/* GTK-thread-only: 0 disables polling; positive intervals clamp to 4..1000ms. */
void oe_linux_ui_set_poll_interval(OELinuxUI *ui, uint32_t milliseconds);

/* The table is copied. The callback context remains owned by the caller. */
void oe_linux_ui_set_callbacks(
    OELinuxUI *ui,
    const OELinuxUICallbacks *callbacks
);

/*
 * These setters make deep copies of all supplied strings. Call them before
 * run(), or later from a callback/the GTK main thread.
 */
int oe_linux_ui_set_systems(
    OELinuxUI *ui,
    const OELinuxUISidebarItem *items,
    size_t count
);
int oe_linux_ui_set_collections(
    OELinuxUI *ui,
    const OELinuxUISidebarItem *items,
    size_t count
);
int oe_linux_ui_set_games(
    OELinuxUI *ui,
    const OELinuxUIGame *games,
    size_t count
);
/* Borrowed immutable GDK name; zero returns the unassigned label. */
const char *oe_linux_ui_key_name(uint32_t keyval);
/* GTK-thread-only incremental append. expected_count rejects stale pages. */
int oe_linux_ui_append_games(OELinuxUI *ui, const OELinuxUIGame *games, size_t count, size_t expected_count);
/* A completed page clears the pending request. On error, disable more until refresh. */
void oe_linux_ui_set_paging(OELinuxUI *ui, uint64_t total, int more_available);
/* Set the effective mode without invoking sort_changed. */
void oe_linux_ui_set_sort(OELinuxUI *ui, uint32_t mode);
int oe_linux_ui_set_save_states(
    OELinuxUI *ui,
    const OELinuxUISaveState *items,
    size_t count
);
int oe_linux_ui_set_cores(
    OELinuxUI *ui,
    const OELinuxUICore *items,
    size_t count
);
int oe_linux_ui_set_system_files(
    OELinuxUI *ui,
    const OELinuxUISystemFile *items,
    size_t count
);
int oe_linux_ui_set_controls(
    OELinuxUI *ui,
    const OELinuxUIControl *items,
    size_t count
);
int oe_linux_ui_set_input_devices(
    OELinuxUI *ui,
    const OELinuxUIInputDevice *items,
    size_t count
);
void oe_linux_ui_set_control_binding_label(
    OELinuxUI *ui,
    const char *system_identifier,
    const char *device_identifier,
    const char *control_identifier,
    const char *label
);
/* Folders shown in Settings → Library; strings are copied. Owner thread only. */
void oe_linux_ui_set_locations(OELinuxUI *ui, const char *library, const char *games,
                               const char *saves, const char *screenshots);
void oe_linux_ui_set_preference(
    OELinuxUI *ui,
    OELinuxUIPreferenceKind preference,
    int active
);

/* Runs the GtkApplication until its last window is closed. */
int oe_linux_ui_run(OELinuxUI *ui);
/* File/URI arguments are delivered to import_requested, including remotely. */
int oe_linux_ui_run_with_arguments(OELinuxUI *ui, int argc, char **argv);

/* Thread-safe; the operation is marshalled to GTK's main context. */
void oe_linux_ui_quit(OELinuxUI *ui);
/* Thread-safe, coalesced main-thread dispatch; never calls a delegate inline. */
void oe_linux_ui_wake(OELinuxUI *ui);
void oe_linux_ui_present(OELinuxUI *ui);
void oe_linux_ui_show_library(OELinuxUI *ui);
/* Select a system in the library sidebar (the destination of an import). */
void oe_linux_ui_select_system(OELinuxUI *ui, const char *identifier);
void oe_linux_ui_show_game(OELinuxUI *ui, const char *title);
void oe_linux_ui_set_game_subtitle(OELinuxUI *ui, const char *subtitle);
/* Main thread. A launch prompt over the library window: what stops a game and its one
 * fix. action 0: OK only; 1: the button opens a file chooser and passes the file to
 * system_file_install_requested(identifier, path), keeping the prompt up for the
 * answer; 2: the button calls game_activated(identifier); 3: the button opens
 * Settings → Controls with input device identifier selected. With present 0 a prompt
 * already up is updated and none is opened. problem (nullable) is the last attempt's
 * error, shown in red. */
int oe_linux_ui_show_launch_prompt(OELinuxUI *ui, const char *title, const char *message,
    const char *problem, const char *action_label, int action, const char *identifier, int present);
void oe_linux_ui_dismiss_launch_prompt(OELinuxUI *ui);
void oe_linux_ui_set_game_paused(OELinuxUI *ui, int paused);
/* Disables save-state UI for diagnostic sessions that have no persistent ROM. */
void oe_linux_ui_set_save_available(OELinuxUI *ui, int available);
/* The counts the design shows beside All Games, Recently Played and Favorites,
 * and in the status bar. Computed by the library, not by the shell. */
void oe_linux_ui_set_library_counts(
    OELinuxUI *ui,
    unsigned int all_games,
    unsigned int recently_played,
    unsigned int favorites
);

void oe_linux_ui_set_status(OELinuxUI *ui, const char *message, int busy);
void oe_linux_ui_set_error(OELinuxUI *ui, const char *message);

/*
 * Copies a top-to-bottom, tightly packed or padded RGBA8888 frame and queues
 * it for the GtkGLArea. Calls may come from an emulation thread. New frames
 * replace older frames that have not reached the display yet.
 *
 * display_aspect_ratio is width / height. Pass <= 0 to use pixel dimensions.
 * Returns zero for invalid dimensions/stride or allocation failure.
 */
int oe_linux_ui_present_rgba_frame(
    OELinuxUI *ui,
    const uint8_t *rgba,
    uint32_t width,
    uint32_t height,
    size_t row_stride,
    double display_aspect_ratio
);

/* Thread-safe. Clears both a queued frame and the currently displayed frame. */
void oe_linux_ui_clear_frame(OELinuxUI *ui);
/* Main-thread capture of the core image, independent of desktop/display scale.
 * Returns required packed RGBA bytes, zero when no game image is available. */
size_t oe_linux_ui_copy_frame(OELinuxUI *ui, uint8_t *destination, size_t capacity,
    uint32_t *width, uint32_t *height, double *aspect);


/* GTK-owner thread only; copies a bounded metadata page into the library. */
int oe_linux_ui_set_saved_sessions(OELinuxUI *ui, const OELinuxUISavedSession *items, size_t count, uint64_t offset, uint64_t total);
/* Pages of the Screenshots view, newest first; offset zero replaces what it shows. */
int oe_linux_ui_set_screenshots(OELinuxUI *ui, const OELinuxUIScreenshot *items, size_t count, uint64_t offset, uint64_t total);
/* Diagnostics: screenshots the view shows now. */
uint64_t oe_linux_ui_screenshot_count(OELinuxUI *ui);
/* Diagnostics: 1 when the PNG at path is one flat colour, 0 when it has an image, -1 when unreadable. */
int oe_linux_ui_png_is_flat(const char *path);

#ifdef __cplusplus
}
#endif

#endif /* OPENLATOR_UI_H */
