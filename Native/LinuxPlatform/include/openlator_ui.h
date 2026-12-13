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
    /* A controller's shoulders: the previous and next console in a TV library. */
    OE_LINUX_UI_NAVIGATE_PREVIOUS = 7,
    OE_LINUX_UI_NAVIGATE_NEXT = 8,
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
    /* A new snapshot (save state) beside the others; identifier unused. */
    OE_LINUX_UI_GAME_NEW_SNAPSHOT = 11,
    /* The Continue sheet was dismissed: start nothing; identifier is the game. */
    OE_LINUX_UI_GAME_CONTINUE_CANCELLED = 12,
} OELinuxUIGameActionKind;

/* Skin commands (skin_command). Paths come from the file chooser portal. */
typedef enum OELinuxUISkinCommand {
    OE_LINUX_UI_SKIN_IMPORT = 0,        /* text: .olskin.json path */
    OE_LINUX_UI_SKIN_EXPORT = 1,        /* text: destination path */
    OE_LINUX_UI_SKIN_RESET = 2,
    OE_LINUX_UI_SKIN_EXPORT_CSS = 3,    /* text: destination path */
    OE_LINUX_UI_SKIN_COPY_CSS = 4,
    OE_LINUX_UI_SKIN_IMPORT_CSS = 5,    /* text: source path */
    OE_LINUX_UI_SKIN_EDIT = 6,          /* target: skin id, or NULL for the running game's */
    OE_LINUX_UI_SKIN_EDIT_CLOSE = 7,
    OE_LINUX_UI_SKIN_EDIT_ORIENTATION = 8, /* x: 1 landscape */
    OE_LINUX_UI_SKIN_EDIT_SELECT = 9,   /* target: part */
    OE_LINUX_UI_SKIN_EDIT_DRAG = 10,    /* target: part; x, y: proposed anchor (design pt), live */
    OE_LINUX_UI_SKIN_EDIT_DROP = 11,    /* target: part; x, y: anchor (design pt) */
    OE_LINUX_UI_SKIN_EDIT_FIELD = 12,   /* target: part; key: field; x: value */
    OE_LINUX_UI_SKIN_EDIT_PART_MATERIAL = 13, /* target: part; text: material */
    OE_LINUX_UI_SKIN_EDIT_MATERIAL = 14, /* key: material; text: colour or finish */
    OE_LINUX_UI_SKIN_EDIT_PRINT = 15,   /* text: colour */
    OE_LINUX_UI_SKIN_EDIT_HOUSE = 16,   /* target: profile; key: field; x: value */
    OE_LINUX_UI_SKIN_EDIT_RESET_PART = 17,
    OE_LINUX_UI_SKIN_EDIT_RESET_SKIN = 18,
    OE_LINUX_UI_SKIN_EDIT_RESET_HOUSE = 19,
    OE_LINUX_UI_SKIN_EDIT_UNDO = 20,
    OE_LINUX_UI_SKIN_EDIT_REDO = 21,
} OELinuxUISkinCommand;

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
/* Phone skins: a touch on a skin screen that takes input (the DS bottom screen),
 * in that screen's 0..1 coordinates. */
typedef void (*OELinuxUISkinPointerCallback)(void *context, uint64_t generation, uint32_t screen, double x, double y, int pressed);
/* Skin menu and editor commands (OE_LINUX_UI_SKIN_*); target, key and text are
 * borrowed and nullable, x and y are command values. */
/* A proportional stick: x, y in -1..1 (right and down positive) within its gate;
 * active 0 when the finger lifts. */
typedef void (*OELinuxUISkinStickCallback)(void *context, uint64_t generation, const char *part, double x, double y, int active);
typedef void (*OELinuxUISkinCommandCallback)(void *context, uint32_t command, const char *target, const char *key, const char *text, double x, double y);

/* A console skin for the phone player (docs/skin-format.md). Geometry is in the
 * skin's design points; the UI fits the frame uniformly to its window. */
typedef struct OELinuxUISkinLcd {
    uint32_t screen;
    double x;
    double y;
    double width;
    double height;
    int has_led;
    double led_x;
    double led_y;
} OELinuxUISkinLcd;
/* kind: 0 round button, 1 key (rounded rectangle, rotated), 2 pad (radial, dead
 * zone). Buttons send control; pads send up/down/left/right. NULL controls are
 * drawn but send nothing; the part named "menu" opens the in-game menu. */
typedef struct OELinuxUISkinHit {
    const char *identifier;
    uint32_t kind;
    double x;
    double y;
    double width;
    double height;
    double rotation;
    double radius;
    const char *control;
    const char *up;
    const char *down;
    const char *left;
    const char *right;
    /* Pads with a gate radius (design points) are analog sticks: skin_stick gets the
     * position; up/down/left/right are not pressed. */
    double gate;
} OELinuxUISkinHit;
/* kind: 0 text, 1 brand (text plus the model word in detail), 2 on-key letter,
 * 3 vertical (reads upward from x, y), 4 shape glyph. anchor: 0 left, 0.5 centre,
 * 1 right edge at x; text is vertically centred on y. color is 0xRRGGBB. */
typedef struct OELinuxUISkinPrint {
    uint32_t kind;
    const char *text;
    const char *detail;
    double x;
    double y;
    double anchor;
    double rotation;
    double size;
    uint32_t weight;
    int italic;
    double tracking;
    uint32_t color;
} OELinuxUISkinPrint;
typedef struct OELinuxUISkinLayout {
    double width;
    double height;
    const OELinuxUISkinLcd *lcds;
    size_t lcd_count;
    const OELinuxUISkinHit *hits;
    size_t hit_count;
    const OELinuxUISkinPrint *prints;
    size_t print_count;
    uint32_t shell_color;
} OELinuxUISkinLayout;
/* One rendered image: the base (part NULL) or a part's pressed state (state 0
 * down, 1..9 the direction (dx+1)*3+(dy+1)+1), at device pixel x, y. */
typedef struct OELinuxUISkinImage {
    const uint8_t *pixels;
    uint32_t width;
    uint32_t height;
    int32_t x;
    int32_t y;
    const char *part;
    uint32_t state;
} OELinuxUISkinImage;
typedef struct OELinuxUISkinRendering {
    const OELinuxUISkinImage *images;
    size_t count;
    double milliseconds;
    void *owner;
} OELinuxUISkinRendering;
/* Called on a worker thread: render (or fetch from cache) the skin for a window
 * of width x height device pixels at scale device pixels per point. pressed 0
 * asks for the base alone (shown at once); 1 also renders every pressed state.
 * Returns 1 and fills rendering, which stays valid until release. Never called
 * on the UI thread, so input never waits for a render. */
typedef int (*OELinuxUISkinRenderCallback)(void *renderer, int landscape, uint32_t width, uint32_t height, double scale, int pressed, OELinuxUISkinRendering *rendering);
typedef void (*OELinuxUISkinReleaseCallback)(void *renderer, OELinuxUISkinRendering *rendering);
typedef void (*OELinuxUISkinDestroyCallback)(void *renderer);
typedef struct OELinuxUISkin {
    const char *identifier;
    const char *name;
    const char *font;
    OELinuxUISkinLayout portrait;
    OELinuxUISkinLayout landscape;
    int lcd_dots;
    double dead_zone;
    double diagonal;
    double model_size;
    uint32_t model_weight;
    double model_tracking;
    double model_gap;
    double model_rise;
    double model_alpha;
    double led_diameter;
    void *renderer;
    OELinuxUISkinRenderCallback render;
    OELinuxUISkinReleaseCallback release;
    OELinuxUISkinDestroyCallback destroy;
} OELinuxUISkin;
/* A row of the skin editor. kind: 0 number, 1 slider, 2 colour (text #rrggbb),
 * 3 choice (text current, choices newline-separated), 4 part (key id, label).
 * group: "part", "materials", "house" or "parts". */
typedef struct OELinuxUISkinField {
    uint32_t kind;
    const char *group;
    const char *key;
    const char *label;
    double value;
    double minimum;
    double maximum;
    double step;
    const char *text;
    const char *choices;
} OELinuxUISkinField;
typedef struct OELinuxUISkinEditor {
    int open;
    int landscape;
    const char *skin_name;
    const char *selected;
    const OELinuxUISkinField *fields;
    size_t field_count;
    const double *guides;
    const int *guide_vertical;
    size_t guide_count;
    int can_undo;
    int can_redo;
    /* The preview, as edited so far; NULL keeps the current one. */
    const OELinuxUISkin *skin;
} OELinuxUISkinEditor;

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
    OELinuxUISkinPointerCallback skin_pointer;
    OELinuxUISkinCommandCallback skin_command;
    OELinuxUISkinStickCallback skin_stick;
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
/* The running game's console skin; NULL clears. Deep-copied; the renderer is
 * owned by the UI from here and released through skin->destroy. On a phone
 * (fullscreen-mobile) a game with a skin plays in the library window: the cover
 * morphs into the skin's screen. Elsewhere it is unused. */
void oe_linux_ui_set_skin(OELinuxUI *ui, const OELinuxUISkin *skin, uint64_t generation);
/* Skin editor state (rows, selection, guides, undo); open 0 closes the editor. */
void oe_linux_ui_set_skin_editor(OELinuxUI *ui, const OELinuxUISkinEditor *editor);
/* GTK-owner only: puts text on the clipboard (CSS tokens). */
void oe_linux_ui_copy_text(OELinuxUI *ui, const char *text);
/* Diagnostics for the phone-skin tests: the stage's state, one synthetic finger
 * (window coordinates; phase 0 begin, 1 move, 2 end, 3 cancel), a PNG of the skin
 * view, a window resize, and an editor drag in design points. Return 0 when
 * there is no skin stage. */
typedef struct OELinuxUISkinState {
    int active;
    int landscape;
    int rendered;
    double progress;
    double render_ms;
    uint32_t renders;
    uint32_t pressed;
    int width;
    int height;
    double lcd_x;
    double lcd_y;
    double lcd_width;
    double lcd_height;
    int editor_open;
    uint32_t touch_events;
    double event_delay_ms;
} OELinuxUISkinState;
int oe_linux_ui_skin_state(OELinuxUI *ui, OELinuxUISkinState *state);
int oe_linux_ui_skin_touch(OELinuxUI *ui, uint32_t finger, double x, double y, int phase);
int oe_linux_ui_skin_save_png(OELinuxUI *ui, const char *path);
/* The compositor asks the main window to close (a phone's app switcher). */
int oe_linux_ui_close_for_test(OELinuxUI *ui);
/* Answers an open save sheet: 0 dismiss (Cancel), 1 the primary, 2 Start Over, 3 discard. */
int oe_linux_ui_answer_sheet_for_test(OELinuxUI *ui, int answer);
/* -1 x -1: fullscreen (the whole screen, as a phone shell gives it). */
int oe_linux_ui_resize_for_test(OELinuxUI *ui, int width, int height);
int oe_linux_ui_skin_editor_drag(OELinuxUI *ui, const char *part, double x, double y);
/* Diagnostics: the library's minimum width and the window content's size, and a
 * PNG of the library window at its device scale. */
int oe_linux_ui_library_layout(OELinuxUI *ui, int *minimum, int *width, int *height);
int oe_linux_ui_save_window_png(OELinuxUI *ui, const char *path);
/* Diagnostics for the Luma phone rules: where the showing action bar sits in the
 * window, its labels (and how many are cut short), how many view controls are
 * on screen, and whether the in-game bar is up or tucked into its handle. */
typedef struct OELinuxUIPhoneBar {
    double bar_x;
    double bar_width;
    double window_width;
    int labels;
    int truncated_labels;
    int view_controls;
    int hud_shown;
    int hud_handle;
    int grown;        /* a panel of the showing bar is open */
    int section;      /* 0 Library, 1 Save states, 2 Screenshots, 3 Homebrew */
    int view;         /* 0 grid, 1 Cover Flow, 2 list */
    int notice;       /* the in-game bar is showing a notice ("Saved") */
    int paused;
} OELinuxUIPhoneBar;
int oe_linux_ui_phone_bar(OELinuxUI *ui, OELinuxUIPhoneBar *bar);
/* The centre of the first game's cover in the library, in window coordinates. */
int oe_linux_ui_first_game_point(OELinuxUI *ui, double *x, double *y);
/* The centre of the control on screen whose tooltip or words are @text. */
int oe_linux_ui_widget_point(OELinuxUI *ui, const char *text, double *x, double *y);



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
