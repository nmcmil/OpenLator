// SPDX-License-Identifier: BSD-3-Clause
#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* RTLD_DEFAULT */
#endif

#include "openlator_ui.h"
#include "openlator_tv.h"
#include "openemu_touch_controls.h"
#include "openemu_frame_mailbox.h"
#include "openemu_artwork.h"
#include "openemu_cover_flow.h"
#include "openemu_window_shape.h"
#include "openemu_scroll_fade.h"
#include "openemu_skin_view.h"
#include "openemu_skin_editor.h"

#include <adwaita.h>
#include <glib-unix.h>
#include <epoxy/gl.h>
#include <gtk/gtk.h>
#include <luma-ui.h>

#include <dlfcn.h>
#include <limits.h>
#include <math.h>
#include <string.h>

/* Filled Lucide transport glyphs shipped with the app (docs/source-register.md). */
#define OE_PLAY_GLYPH "openemu-play-filled-symbolic"
#define OE_PAUSE_GLYPH "openemu-pause-filled-symbolic"
#define OE_FULLSCREEN_GLYPH "openemu-fullscreen-symbolic"
#define OE_FULLSCREEN_EXIT_GLYPH "openemu-fullscreen-exit-symbolic"

typedef struct OESidebarItemCopy {
    char *identifier;
    char *name;
    char *icon_name;
    uint32_t game_count;
} OESidebarItemCopy;

typedef struct OEGameCopy {
    char *identifier;
    char *title;
    char *system_name;
    char *artwork_path;
    uint32_t rating;
    gboolean favorite;
    char *last_played;
    double last_played_timestamp;
} OEGameCopy;

typedef struct OESaveStateCopy {
    char *identifier;
    char *name;
    char *timestamp;
} OESaveStateCopy;

typedef struct OECoreCopy {
    char *identifier;
    char *name;
    char *version;
    char *systems;
} OECoreCopy;

typedef struct OESystemFileCopy {
    char *identifier;
    char *description;
    char *system_name;
    char *file_name;
    char *status;
    gboolean installed;
} OESystemFileCopy;

typedef struct OEControlCopy {
    char *system_identifier;
    char *system_name;
    char *control_identifier;
    char *control_label;
    char *controller_image_path;
    char *device_identifier;
    OELinuxUIInputDeviceKind device_kind;
    char *binding_label;
    char *default_binding_label;
    uint32_t player_count;
    uint32_t player;
    uint32_t keyval;
    uint32_t default_keyval;
    double position_x;
    double position_y;
} OEControlCopy;

typedef struct OEInputDeviceCopy {
    char *identifier;
    char *name;
    OELinuxUIInputDeviceKind kind;
    uint32_t player;
    char *detail;
} OEInputDeviceCopy;

typedef struct OEControlsPreferencesContext OEControlsPreferencesContext;

#define OE_APPLICATION_ID "io.github.nmcmil.OpenLator"

struct OELinuxUI {
    gint reference_count;
    gint destroying;
    GThread *owner_thread;
    GMutex dispatch_lock;
    GSource *dispatch_source;
    GQueue commands;
    guint pending_notifications;
    gint running;
    GMainContext *main_context;
    GtkApplication *application;
    /* The app icon: OpenLator's own ID, or its main ID for diagnostics. */
    const char *icon_name;
    GtkWindow *settings_window;
    GWeakRef settings_pages;
    /* The launch prompt (a sheet from the library window's title bar). */
    GtkWidget *prompt;
    GtkWidget *prompt_title;
    GtkWidget *prompt_body;
    GtkWidget *prompt_problem;
    GtkWidget *prompt_primary;
    GtkWidget *prompt_cancel;
    char *prompt_identifier;
    int prompt_action;
    GWeakRef preference_rows[3];
    gulong activate_handler;
    gulong open_handler;
    OELinuxUICallbacks callbacks;

    GPtrArray *systems;
    GPtrArray *collections;
    GPtrArray *games;
    /* Any game rated: cards then carry a stars line (outlined when unrated), so a
     * row's titles share a line; with none rated, cards end at their titles. */
    gboolean any_rated;
    GPtrArray *save_states;
    GPtrArray *cores;
    GPtrArray *system_files;
    GPtrArray *controls;
    GPtrArray *input_devices;
    OEControlsPreferencesContext *controls_context;
    GtkStringList *systems_model;
    GtkStringList *collections_model;
    GtkStringList *games_model;

    GtkApplicationWindow *window;
    LumaApplicationWindow *luma_window;
    LumaApplicationWindow *player_window;
    LumaNavigationSidebar *navigation;
    LumaActionCenter *library_actions;
    /* What the library bar shows now; it is rebuilt only when that changes. */
    char *library_bar_key;
    LumaBarItem *library_modes_item;
    LumaSidebarFoot *sidebar_foot;
    LumaSidebarToggle *sidebar_toggle;
    LumaModeSwitch *section_modes;
    LumaModeSwitch *view_modes;
    /* Phone: the one view control (top right) and its chooser. */
    gboolean library_phone_tier;
    guint library_bar_refresh_id;
    /* Save: the request waits for the new list of states; then "Saved" shows in
     * the bar with the snapshot's picture for a moment. */
    gboolean save_pending;
    GdkTexture *save_thumbnail;
    guint save_feedback_id;
    /* Phone player: the in-game bar tucks into a handle while playing. */
    GtkWidget *hud_handle;
    GtkEventController *stage_claimer; /* weak: owned by the stage page */
    uintptr_t edge_swipe_sequence;
    double edge_swipe_y;
    gboolean edge_swipe_active;
    /* The phone shell closed the window (the app switcher): save and quit, no question. */
    gboolean shell_closing;
    GHashTable *navigation_rows; /* keys owned; rows borrowed from the sidebar */
    char *navigation_signature;
    OELinuxUILibrarySelectionKind library_selection_kind;
    gboolean fullscreen_mobile;
    OETouchControls *touch_controls;
    char *touch_system;
    guint64 touch_generation;
    gboolean touch_mode;
    /* Phone skins: the skin view (ours, ref'd) inside the game page's surface; on a
     * phone the game page itself is the stage over the library window's content. */
    GtkWidget *skin_view;
    GtkWidget *game_overlay;
    GtkWidget *game_viewport;
    GtkWidget *stage_overlay;
    GtkWidget *stage;
    gboolean stage_shown;
    gboolean play_fullscreened; /* the game window went full screen for play and leaves it after */
    gboolean skin_set;
    gboolean skin_clear_pending;
    guint64 skin_generation;
    graphene_rect_t morph_source;
    gboolean morph_has_source;
    GdkTexture *morph_cover;
    LumaBarItem *bar_items[7];
    GtkWidget *player_skin_panel;
    GtkWidget *skin_editor_window;
    GtkWidget *skin_editor;
    guint sort_mode;
    GtkAdjustment *page_adjustments[3];
    gboolean more_available;
    gboolean more_pending;
    guint64 game_total;
    GSource *poll_source;
    guint poll_interval_ms;
    GtkCssProvider *css_provider;
    GdkDisplay *css_display;
    GtkStack *page_stack;
    GtkStack *games_content_stack;
    GtkStack *view_stack;
    /* All Games in the grid view: one titled section per console (GtkGridView has no
     * section headers). */
    GtkWidget *sections_box;
    GtkAdjustment *sections_adjustment;
    gboolean syncing_sections;
    gboolean sections_dirty;
    GtkLabel *header_title;
    LumaNavigationTrailBar *library_meta;
    GtkWidget *back_button;
    GtkWidget *search_entry;
    GtkWidget *grid_button;
    GtkWidget *list_button;
    GtkWidget *flow_button;
    GtkWidget *zoom_scale;
    GtkWidget *import_button;
    GtkWidget *test_pattern_button;
    GtkWidget *library_section_button;
    GtkStack *library_section_stack;
    GtkWidget *all_games_button;
    GtkLabel *all_games_count_label;
    GtkLabel *recent_games_count_label;
    GtkLabel *favorite_games_count_label;
    GtkLabel *footer_count_label;
    unsigned int count_all_games;
    unsigned int count_recently_played;
    unsigned int count_favorites;
    GtkWidget *recent_games_button;
    GtkWidget *favorite_games_button;
    GtkListItemFactory *systems_factory;
    GtkListItemFactory *collections_factory;
    GtkSingleSelection *systems_selection;
    GtkSingleSelection *collections_selection;
    /* One multi-selection shared by the grid and the list (borrowed; the views own it). */
    GtkSelectionModel *grid_selection;
    GtkSelectionModel *list_selection;
    GtkSingleSelection *flow_selection;
    GtkGridView *grid_view;
    GtkListView *list_view;
    GtkWidget *flow_view;
    GtkGLArea *gl_area;
    GtkAspectFrame *video_aspect;
    gboolean player_fit_pending;
    /* Holds the game island at the picture's display aspect (windowed). */
    GtkWidget *player_fit;
    guint player_snap_source_id;
    /* Window shape: Free (any size, the game centred) or the game's shape. The window
     * size before the current resize, the last size seen and when, and the size last
     * asked for, so a snap follows the dimension the person changed. */
    gboolean shape_free;
    OEShapeSize shape_before;
    OEShapeSize shape_seen;
    gint64 shape_seen_at;
    OEShapeSize shape_asked;
    /* Default size minus the window's own size: a non-composited frame's resize
     * border (GTK's solid-csd); none with a compositor. */
    OEShapeSize shape_offset;
    guint shape_refused;
    /* The ratio Luma's compositor holds for the player (window-shape protocol), and
     * whether it does; 0:0 when none is set. */
    int shape_lock_width;
    int shape_lock_height;
    gboolean shape_locked;
    guint shape_relayout_source_id;
    GWeakRef shape_row;
    GtkStack *saved_sessions_stack;
    GtkListBox *saved_sessions_list;
    GtkWidget *saved_more;
    uint64_t saved_count;
    GtkStack *screenshots_stack;
    GtkFlowBox *screenshots_box;
    GtkWidget *screenshots_more;
    uint64_t screenshots_count;
    GtkWidget *frame_placeholder;
    GtkRevealer *error_revealer;
    GtkLabel *error_label;
    GtkRevealer *status_revealer;
    GtkLabel *status_label;
    GtkSpinner *status_spinner;
    GtkWidget *toast_overlay;
    GtkWidget *player_toast_overlay;
    GWeakRef busy_toast;
    guint busy_toast_source;
    GtkWidget *player_hud;
    LumaActionCenter *player_actions;
    GtkWidget *player_pause_button;
    GtkWidget *player_mute_button;
    GtkWidget *player_fullscreen_button;
    LumaBarItem *player_save_item;
    LumaFloatingMenu *player_save_menu;
    GtkWidget *player_options_panel; /* Owned, retained across native bar folds. */
    GtkWidget *player_audio_panel;
    GtkWidget *player_screenshot_button;
    GtkRange *player_volume_scale;
    GtkWidget *player_save_menu_box;
    guint player_hud_hide_source_id;
    gboolean player_pointer_over_controls;
    GtkEventController *player_hud_motion; /* borrowed: the HUD owns it */
    /* Where the pointer last was over the game: a crossing GTK reports without a move is not one. */
    double player_pointer_x, player_pointer_y;
    double player_last_volume;
    gboolean changing_sidebar_selection;
    gboolean changing_game_selection;
    char *selected_system_id;
    char *selected_collection_id;
    char *selected_game_id;
    int grid_item_width;
    /* Cover size keeps one game where it was on screen while the cells resize. */
    guint size_anchor;
    double size_anchor_y;
    gboolean size_anchor_pending;
    gulong size_anchor_handler;
    guint size_anchor_session;

    char *status_message;
    char *error_message;
    char *game_title;
    char *game_subtitle;
    gboolean status_busy;
    gboolean showing_game;
    gboolean game_paused;
    gboolean game_muted;
    gboolean save_available;
    gboolean pause_when_inactive;
    /* Paused by Pause When Inactive, so coming back resumes it; a pause the person
     * made stays. */
    gboolean auto_paused;
    gboolean hud_auto_hide;
    /* Library, Games, Save States, Screenshots folders, shown in Settings. */
    char *locations[4];

    OEFrameMailbox *frames;

    /* TV posture: the TV stage (openlator_tv.c), the window's context it follows, the overlay it
     * lies in, and the game picture's look from its Shader row. */
    OETv *tv;
    LumaContext *tv_context;
    GtkWidget *tv_overlay;
    int tv_look;

    GLuint gl_program;
    GLuint gl_vertex_array;
    GLuint gl_vertex_buffer;
    GLuint gl_texture;
    uint32_t texture_width;
    uint32_t texture_height;
    double texture_aspect;
    gboolean texture_has_frame;
};

static void oe_tv_sync_systems(OELinuxUI *ui);
static void oe_tv_sync_games(OELinuxUI *ui);
static void oe_tv_sync_controls(OELinuxUI *ui);
static void oe_linux_ui_request_more(OELinuxUI *ui);

typedef enum OEUICommandKind {
    OE_UI_COMMAND_PRESENT,
    OE_UI_COMMAND_QUIT,
    OE_UI_COMMAND_SHOW_LIBRARY,
    OE_UI_COMMAND_SELECT_SYSTEM,
    OE_UI_COMMAND_SHOW_GAME,
    OE_UI_COMMAND_GAME_SUBTITLE,
    OE_UI_COMMAND_GAME_PAUSED,
    OE_UI_COMMAND_STATUS,
    OE_UI_COMMAND_ERROR,
} OEUICommandKind;

typedef struct OEUICommand {
    OELinuxUI *ui;
    OEUICommandKind kind;
    char *text;
    gboolean flag;
} OEUICommand;

/* One sleeping source per UI: publishing a frame never allocates a source and
 * never runs GTK inline on a producer, even before/after the application loop. */
typedef struct OEUIDispatchSource { GSource source; OELinuxUI *ui; } OEUIDispatchSource;
enum { OE_UI_NOTIFY_FRAME = 1, OE_UI_NOTIFY_WAKE = 2, OE_UI_NOTIFY_MORE = 4 };
static gboolean oe_linux_ui_dispatch_source(GSource *, GSourceFunc, gpointer);
static GSourceFuncs oe_ui_source_funcs = { .dispatch = oe_linux_ui_dispatch_source };
static void oe_linux_ui_command_free(gpointer);
static void oe_linux_ui_notify(OELinuxUI *ui, guint flags) {
    g_mutex_lock(&ui->dispatch_lock);
    if (!g_atomic_int_get(&ui->destroying) && ui->dispatch_source != NULL) {
        ui->pending_notifications |= flags;
        g_source_set_ready_time(ui->dispatch_source, 0);
        g_main_context_wakeup(ui->main_context);
    }
    g_mutex_unlock(&ui->dispatch_lock);
}
static void oe_linux_ui_stop_dispatch(OELinuxUI *ui) {
    GQueue pending = G_QUEUE_INIT;
    g_mutex_lock(&ui->dispatch_lock);
    if (ui->dispatch_source != NULL) {
        g_source_destroy(ui->dispatch_source);
        g_source_unref(ui->dispatch_source);
        ui->dispatch_source = NULL;
    }
    pending = ui->commands;
    g_queue_init(&ui->commands);
    ui->pending_notifications = 0;
    g_mutex_unlock(&ui->dispatch_lock);
    while (!g_queue_is_empty(&pending)) oe_linux_ui_command_free(g_queue_pop_head(&pending));
}

static void oe_linux_ui_activate(GtkApplication *application, gpointer user_data);
static void oe_linux_ui_open(
    GApplication *application,
    GFile **files,
    gint file_count,
    const gchar *hint,
    gpointer user_data
);
static gboolean oe_linux_ui_close_requested(
    GtkWindow *window,
    gpointer user_data
);
static void oe_linux_ui_adapt_sidebar(GObject *watch, GParamSpec *property, gpointer data) {
    (void)property;
    OELinuxUI *ui = data;
    LumaTier tier = luma_width_watch_get_tier(LUMA_WIDTH_WATCH(watch));
    luma_sidebar_toggle_set_control_visible(ui->sidebar_toggle, tier != LUMA_TIER_REGULAR);
    luma_mode_switch_set_icon_only(ui->section_modes, tier == LUMA_TIER_PHONE);
}

static void oe_linux_ui_build_window(OELinuxUI *ui);
static gint oe_linux_ui_compare_games(gconstpointer, gconstpointer, gpointer);
static void oe_linux_ui_sort_action(GSimpleAction *, GVariant *, gpointer);
static void oe_linux_ui_refresh_controls(OELinuxUI *ui);
static void oe_linux_ui_refresh_touch(OELinuxUI *ui);
static const char *oe_view_icon(const char *key);
static GtkWidget *oe_library_view_panel(LumaBarItem *item, gpointer data);
static GtkWidget *oe_library_browse_panel(LumaBarItem *item, gpointer data);
static void oe_action_view(GSimpleAction *action, GVariant *parameter, gpointer data);
static void oe_library_size_step(GtkButton *button,gpointer data);
/* Phones and touch input open a game with one tap. */
static gboolean oe_single_tap(OELinuxUI *ui) {return ui->touch_mode || ui->fullscreen_mobile;}
/* The phone layout of the Luma rules: a short action bar, view choices off it. */
static gboolean oe_phone_layout(OELinuxUI *ui) {return ui->fullscreen_mobile || ui->library_phone_tier;}
static gboolean oe_skin_active(OELinuxUI *ui);
static void oe_game_take_focus(OELinuxUI *ui);
static void oe_game_pressed(GtkGestureClick *gesture, int presses, double x, double y, gpointer data);
static void oe_player_show_bar(OELinuxUI *ui);
static void oe_player_saved_feedback(OELinuxUI *ui, const char *name);
static void oe_player_bar_notice(OELinuxUI *ui, const char *icon, const char *text, const char *emphasis, GdkTexture *picture);
static void oe_player_hud_shown(OELinuxUI *ui, gboolean shown);
static void oe_linux_ui_player_reveal_hud(OELinuxUI *ui);
static gboolean oe_same_save_states(GPtrArray *a, GPtrArray *b) {
    if (a->len != b->len) return FALSE;
    for (guint i = 0; i < a->len; i++)
        if (g_strcmp0(((OESaveStateCopy *)g_ptr_array_index(a, i))->identifier, ((OESaveStateCopy *)g_ptr_array_index(b, i))->identifier) != 0) return FALSE;
    return TRUE;
}
static GtkWidget *oe_find_labelled(GtkWidget *widget, const char *text);
static void oe_skin_apply_mode(OELinuxUI *ui);
static GtkWidget *oe_skin_ensure_view(OELinuxUI *ui);
static void oe_player_skin_row(GtkButton *row, gpointer data);
static GtkWidget *oe_player_skin_panel(LumaBarItem *item, gpointer data);
static GtkWidget *oe_player_host(OELinuxUI *ui);
static gboolean oe_is_player_window(OELinuxUI *ui, GtkWindow *window);
static void oe_stage_show(OELinuxUI *ui);
static void oe_stage_hide(OELinuxUI *ui);
static void oe_play_posture_changed(GObject *context, GParamSpec *property, gpointer data);

static void oe_linux_ui_refresh_settings_page(OELinuxUI *ui,const char *name);
static void oe_linux_ui_preference_changed(GObject *,GParamSpec *,gpointer);
static void oe_player_set_shape_free(OELinuxUI *ui, gboolean free_shape);
static void oe_linux_ui_sync_systems(OELinuxUI *ui);
static void oe_linux_ui_rebuild_navigation(OELinuxUI *ui);
static void oe_linux_ui_sync_collections(OELinuxUI *ui);
static void oe_linux_ui_sync_games(OELinuxUI *ui);
static void oe_linux_ui_update_game_count(OELinuxUI *ui);
static void oe_linux_ui_request_more(OELinuxUI *ui);
static void oe_linux_ui_more_changed(gpointer object, gpointer data) {
    (void)object;
    oe_linux_ui_notify(data, OE_UI_NOTIFY_MORE);
}
static void oe_linux_ui_sync_library_counts(OELinuxUI *ui);
static void oe_artwork_stack_bind(
    GtkWidget *stack,
    const char *path,
    const char *title,
    const char *system_name
);
static void oe_artwork_stack_apply_width(GtkWidget *stack, int width);
static void oe_linux_ui_update_flow_stage(OELinuxUI *ui, guint position);
static void oe_linux_ui_apply_view(OELinuxUI *ui);
static void oe_sections_follow_selection(OELinuxUI *ui);
static GtkWidget *oe_linux_ui_build_header(OELinuxUI *ui);
static void oe_linux_ui_player_stop(GtkButton *button, gpointer user_data);
static void oe_linux_ui_player_mute(GtkButton *button, gpointer user_data);
static void oe_linux_ui_player_reveal_hud(OELinuxUI *ui);
static void oe_player_hud_shown(OELinuxUI *ui, gboolean shown);
static void oe_linux_ui_rebuild_save_menu(OELinuxUI *ui);
static void oe_library_actions(OELinuxUI *ui,gboolean library);
static void oe_linux_ui_import_clicked(GtkButton *button, gpointer user_data);
static gboolean oe_linux_ui_drop_files(
    GtkDropTarget *target,
    const GValue *value,
    double x,
    double y,
    gpointer user_data
);
static void oe_linux_ui_action_add_games(GSimpleAction *action, GVariant *parameter, gpointer user_data);
static void oe_linux_ui_action_add_folder(GSimpleAction *action, GVariant *parameter, gpointer user_data);
static void oe_linux_ui_action_new_collection(GSimpleAction *action, GVariant *parameter, gpointer user_data);
static void oe_linux_ui_action_settings(GSimpleAction *action, GVariant *parameter, gpointer user_data);
static void oe_linux_ui_action_organize(GSimpleAction *action, GVariant *parameter, gpointer user_data);
static void oe_linux_ui_action_export(GSimpleAction *action, GVariant *parameter, gpointer user_data);
static void oe_linux_ui_action_about(GSimpleAction *action, GVariant *parameter, gpointer user_data);
static void oe_linux_ui_action_quit(GSimpleAction *action, GVariant *parameter, gpointer user_data);
static void oe_linux_ui_action_test_pattern(GSimpleAction *action, GVariant *parameter, gpointer user_data);
static void oe_linux_ui_action_game(GSimpleAction *action, GVariant *parameter, gpointer user_data);
static void oe_linux_ui_action_game_details(GSimpleAction *action, GVariant *parameter, gpointer user_data);
static void oe_linux_ui_apply_page(OELinuxUI *ui, gboolean game, const char *title);
static void oe_linux_ui_apply_status(OELinuxUI *ui, const char *message, gboolean busy);
static void oe_bar_grown_changed(LumaActionCenter *bar, const char *key, gpointer data);
static void oe_linux_ui_apply_error(OELinuxUI *ui, const char *message);
static gboolean oe_linux_ui_queue_render(gpointer user_data);
static void oe_linux_ui_update_poll_callback(OELinuxUI *ui);

static OELinuxUI *oe_linux_ui_ref(OELinuxUI *ui) {
    if (ui != NULL) {
        g_atomic_int_inc(&ui->reference_count);
    }
    return ui;
}

static gboolean oe_linux_ui_player_close_requested(GtkWindow *window,
                                                    gpointer user_data) {
    OELinuxUI *ui = user_data;
    (void)window;
    oe_linux_ui_player_stop(NULL, ui);
    return TRUE;
}

static GMenuModel *oe_linux_ui_application_menu(OELinuxUI *ui) {
    (void)ui;
    GMenu *menu = g_menu_new();
    GMenu *library = g_menu_new();
    g_menu_append(library, "Add Games…", "app.openemu-add-games");
    g_menu_append(library, "Scan Folder…", "app.openemu-add-folder");
    g_menu_append(library, "New Collection…", "app.openemu-new-collection");
    g_menu_append(library, "Settings", "app.openemu-settings");
    g_menu_append_section(menu, NULL, G_MENU_MODEL(library));
    GMenu *sort = g_menu_new();
    g_menu_append(sort, "Title", "app.openemu-sort::title");
    g_menu_append(sort, "Rating", "app.openemu-sort::rating");
    g_menu_append(sort, "Last played", "app.openemu-sort::recent");
    g_menu_append(sort, "System", "app.openemu-sort::system");
    g_menu_append_submenu(menu, "Sort games", G_MENU_MODEL(sort));
    g_object_unref(sort);
    GMenu *management = g_menu_new();
    g_menu_append(management, "Organize Library…", "app.openemu-organize");
    g_menu_append(management, "Export Library…", "app.openemu-export");
    g_menu_append_section(menu, NULL, G_MENU_MODEL(management));
    GMenu *application = g_menu_new();
    g_menu_append(application, "About OpenLator", "app.openemu-about");
    g_menu_append(application, "Quit OpenLator", "app.quit");
    g_menu_append_section(menu, NULL, G_MENU_MODEL(application));
    g_object_unref(library);
    g_object_unref(management);
    g_object_unref(application);
    return G_MENU_MODEL(menu);
}

static void oe_sidebar_item_free(gpointer data) {
    OESidebarItemCopy *item = data;
    if (item == NULL) {
        return;
    }
    g_free(item->identifier);
    g_free(item->name);
    g_free(item->icon_name);
    g_free(item);
}

static void oe_game_free(gpointer data) {
    OEGameCopy *game = data;
    if (game == NULL) {
        return;
    }
    g_free(game->identifier);
    g_free(game->title);
    g_free(game->system_name);
    g_free(game->artwork_path);
    g_free(game->last_played);
    g_free(game);
}

static void oe_save_state_free(gpointer data) {
    OESaveStateCopy *state = data;
    if (state == NULL) return;
    g_free(state->identifier);
    g_free(state->name);
    g_free(state->timestamp);
    g_free(state);
}

static void oe_core_free(gpointer data) {
    OECoreCopy *core = data;
    if (core == NULL) return;
    g_free(core->identifier);
    g_free(core->name);
    g_free(core->version);
    g_free(core->systems);
    g_free(core);
}

static void oe_system_file_free(gpointer data) {
    OESystemFileCopy *file = data;
    if (file == NULL) return;
    g_free(file->identifier);
    g_free(file->description);
    g_free(file->system_name);
    g_free(file->file_name);
    g_free(file->status);
    g_free(file);
}

static void oe_control_free(gpointer data) {
    OEControlCopy *control = data;
    if (control == NULL) return;
    g_free(control->system_identifier);
    g_free(control->system_name);
    g_free(control->control_identifier);
    g_free(control->control_label);
    g_free(control->controller_image_path);
    g_free(control->device_identifier);
    g_free(control->binding_label);
    g_free(control->default_binding_label);
    g_free(control);
}

static void oe_input_device_free(gpointer data) {
    OEInputDeviceCopy *device = data;
    if (device == NULL) return;
    g_free(device->identifier);
    g_free(device->name);
    g_free(device->detail);
    g_free(device);
}

static void oe_linux_ui_clear_widget_pointers(OELinuxUI *ui) {
    ui->window = NULL;
    ui->luma_window = NULL;
    ui->navigation = NULL;
    ui->sidebar_foot = NULL;
    ui->sidebar_toggle = NULL;
    g_clear_object(&ui->section_modes);
    g_clear_object(&ui->view_modes);
    g_clear_object(&ui->library_modes_item);
    g_hash_table_remove_all(ui->navigation_rows);
    g_clear_pointer(&ui->navigation_signature, g_free);
    ui->page_stack = NULL;
    ui->games_content_stack = NULL;
    ui->view_stack = NULL;
    ui->sections_box = NULL;
    ui->sections_adjustment = NULL;
    memset(ui->page_adjustments, 0, sizeof(ui->page_adjustments));
    ui->header_title = NULL;
    ui->library_meta = NULL;
    ui->back_button = NULL;
    ui->search_entry = NULL;
    ui->grid_button = NULL;
    ui->list_button = NULL;
    ui->flow_button = NULL;
    g_clear_object(&ui->zoom_scale);
    ui->import_button = NULL;
    ui->test_pattern_button = NULL;
    ui->library_section_button = NULL;
    ui->library_section_stack = NULL;
    ui->all_games_button = NULL;
    ui->recent_games_button = NULL;
    ui->favorite_games_button = NULL;
    ui->systems_factory = NULL;
    ui->collections_factory = NULL;
    ui->systems_selection = NULL;
    ui->collections_selection = NULL;
    ui->grid_selection = NULL;
    ui->list_selection = NULL;
    ui->flow_selection = NULL;
    ui->grid_view = NULL;
    ui->list_view = NULL;
    ui->flow_view = NULL;
    ui->gl_area = NULL;
    ui->video_aspect = NULL;
    ui->saved_sessions_stack=NULL;ui->saved_sessions_list=NULL;ui->saved_more=NULL;ui->saved_count=0;
    ui->screenshots_stack=NULL;ui->screenshots_box=NULL;ui->screenshots_more=NULL;ui->screenshots_count=0;
    ui->frame_placeholder = NULL;
    ui->error_revealer = NULL;
    ui->error_label = NULL;
    ui->status_revealer = NULL;
    ui->status_label = NULL;
    ui->status_spinner = NULL;
    ui->toast_overlay = NULL;
    ui->player_toast_overlay = NULL;
    ui->player_save_item = NULL;

    ui->player_screenshot_button = NULL;
    ui->touch_controls = NULL;
    ui->game_overlay = NULL;
    ui->game_viewport = NULL;
    ui->stage_overlay = NULL;
    ui->stage = NULL;
    ui->stage_shown = FALSE;
}

static void oe_linux_ui_window_finalized(gpointer data, GObject *former_window) {
    OELinuxUI *ui = data;
    (void)former_window;
    oe_linux_ui_clear_widget_pointers(ui);
    /* The frame clock went with the window, and its handler with it. */
    ui->size_anchor_handler = 0;
    ui->size_anchor_pending = FALSE;
}

static void oe_linux_ui_finalize(OELinuxUI *ui) {
    oe_linux_ui_stop_dispatch(ui);
    g_clear_pointer(&ui->tv, oe_tv_free);
    g_clear_object(&ui->tv_context);
    g_clear_handle_id(&ui->size_anchor_session, g_source_remove);
    if (ui->poll_source != NULL) {
        g_source_destroy(ui->poll_source);
        g_source_unref(ui->poll_source);
        ui->poll_source = NULL;
    }
    if (ui->player_hud_hide_source_id != 0) {
        g_source_remove(ui->player_hud_hide_source_id);
        ui->player_hud_hide_source_id = 0;
    }
    g_clear_handle_id(&ui->library_bar_refresh_id, g_source_remove);
    g_clear_handle_id(&ui->save_feedback_id, g_source_remove);
    g_clear_handle_id(&ui->busy_toast_source, g_source_remove);
    g_clear_object(&ui->save_thumbnail);
    if (ui->settings_window != NULL) {
        gtk_window_destroy(ui->settings_window);
        ui->settings_window = NULL;
    }
    if (ui->player_save_menu) luma_floating_menu_close(ui->player_save_menu);
    g_clear_object(&ui->player_save_menu);
    if (ui->player_snap_source_id != 0) {
        g_source_remove(ui->player_snap_source_id);
        ui->player_snap_source_id = 0;
    }
    g_clear_handle_id(&ui->shape_relayout_source_id, g_source_remove);
    g_clear_object(&ui->prompt);
    g_clear_pointer(&ui->prompt_identifier, g_free);
    if (ui->player_window != NULL) {
        ui->player_fit = NULL;
        gtk_window_destroy(GTK_WINDOW(ui->player_window));
        ui->player_window = NULL;
    }
    if (ui->window != NULL) {
        g_object_weak_unref(
            G_OBJECT(ui->window),
            oe_linux_ui_window_finalized,
            ui
        );
        gtk_window_destroy(GTK_WINDOW(ui->window));
        oe_linux_ui_clear_widget_pointers(ui);
    }

    if (ui->css_provider != NULL && ui->css_display != NULL) {
        gtk_style_context_remove_provider_for_display(
            ui->css_display,
            GTK_STYLE_PROVIDER(ui->css_provider)
        );
    }
    g_clear_object(&ui->css_provider);

    if (ui->activate_handler != 0 && ui->application != NULL) {
        g_signal_handler_disconnect(ui->application, ui->activate_handler);
    }
    if (ui->open_handler != 0 && ui->application != NULL) {
        g_signal_handler_disconnect(ui->application, ui->open_handler);
    }
    g_clear_object(&ui->player_options_panel);
    g_clear_object(&ui->player_audio_panel);
    g_clear_object(&ui->player_skin_panel);
    for (guint i = 0; i < G_N_ELEMENTS(ui->bar_items); i++) g_clear_object(&ui->bar_items[i]);
    if (ui->skin_editor_window != NULL) gtk_window_destroy(GTK_WINDOW(ui->skin_editor_window));
    ui->skin_editor_window = NULL;
    ui->skin_editor = NULL;
    if (ui->skin_view != NULL) {
        oe_skin_view_set_callbacks(OE_SKIN_VIEW(ui->skin_view), NULL);
        oe_skin_view_set_skin(OE_SKIN_VIEW(ui->skin_view), NULL, 0);
    }
    g_clear_object(&ui->skin_view);
    g_clear_object(&ui->morph_cover);
    g_clear_object(&ui->application);
    g_clear_object(&ui->systems_model);
    g_clear_object(&ui->collections_model);
    g_clear_object(&ui->games_model);
    g_clear_pointer(&ui->systems, g_ptr_array_unref);
    g_clear_pointer(&ui->collections, g_ptr_array_unref);
    g_clear_pointer(&ui->games, g_ptr_array_unref);
    g_clear_pointer(&ui->save_states, g_ptr_array_unref);
    g_clear_pointer(&ui->cores, g_ptr_array_unref);
    g_clear_pointer(&ui->system_files, g_ptr_array_unref);
    g_clear_pointer(&ui->controls, g_ptr_array_unref);
    g_clear_pointer(&ui->input_devices, g_ptr_array_unref);
    g_clear_pointer(&ui->navigation_rows, g_hash_table_unref);
    g_free(ui->navigation_signature);
    g_free(ui->touch_system);

    oe_frame_mailbox_destroy(ui->frames);
    oe_artwork_client_unref();

    g_free(ui->status_message);
    for (guint i = 0; i < G_N_ELEMENTS(ui->locations); i++) g_free(ui->locations[i]);
    g_free(ui->error_message);
    g_free(ui->game_title);
    g_free(ui->game_subtitle);
    g_free(ui->selected_system_id);
    g_free(ui->selected_collection_id);
    g_clear_pointer(&ui->library_bar_key, g_free);
    g_free(ui->selected_game_id);
    g_main_context_unref(ui->main_context);
    g_weak_ref_clear(&ui->settings_pages);
    g_weak_ref_clear(&ui->shape_row);
    g_weak_ref_clear(&ui->busy_toast);
    for (guint i=0;i<G_N_ELEMENTS(ui->preference_rows);i++) g_weak_ref_clear(&ui->preference_rows[i]);
    g_mutex_clear(&ui->dispatch_lock);
    g_free(ui);
}

static void oe_linux_ui_unref(gpointer data) {
    OELinuxUI *ui = data;
    if (ui != NULL && g_atomic_int_dec_and_test(&ui->reference_count)) {
        oe_linux_ui_finalize(ui);
    }
}

OELinuxUI *oe_linux_ui_create(const char *application_id) {
    static const char *default_application_id = OE_APPLICATION_ID;
    const char *resolved_id = application_id;

    if (resolved_id == NULL || !g_application_id_is_valid(resolved_id)) {
        resolved_id = default_application_id;
    }

    OELinuxUI *ui = g_new0(OELinuxUI, 1);
    g_mutex_init(&ui->dispatch_lock);
    g_weak_ref_init(&ui->settings_pages,NULL);
    g_weak_ref_init(&ui->shape_row,NULL);
    g_weak_ref_init(&ui->busy_toast,NULL);
    for (guint i=0;i<G_N_ELEMENTS(ui->preference_rows);i++) g_weak_ref_init(&ui->preference_rows[i],NULL);
    g_queue_init(&ui->commands);
    ui->owner_thread = g_thread_self();
    oe_artwork_client_ref();
    ui->poll_interval_ms = 16;
    ui->reference_count = 1;
    ui->main_context = g_main_context_ref(g_main_context_default());
    g_set_application_name("OpenLator");
    /* The app and its preview build each have their own icon; any other ID (a
     * diagnostic) shows the app's. */
    ui->icon_name = g_str_equal(resolved_id, OE_APPLICATION_ID ".Preview") ? resolved_id : OE_APPLICATION_ID;
    gtk_window_set_default_icon_name(ui->icon_name);
    ui->application = gtk_application_new(resolved_id, G_APPLICATION_HANDLES_OPEN);
    ui->systems = g_ptr_array_new_with_free_func(oe_sidebar_item_free);
    ui->collections = g_ptr_array_new_with_free_func(oe_sidebar_item_free);
    ui->games = g_ptr_array_new_with_free_func(oe_game_free);
    ui->save_states = g_ptr_array_new_with_free_func(oe_save_state_free);
    ui->cores = g_ptr_array_new_with_free_func(oe_core_free);
    ui->system_files = g_ptr_array_new_with_free_func(oe_system_file_free);
    ui->controls = g_ptr_array_new_with_free_func(oe_control_free);
    ui->input_devices = g_ptr_array_new_with_free_func(oe_input_device_free);
    ui->systems_model = gtk_string_list_new(NULL);
    ui->collections_model = gtk_string_list_new(NULL);
    ui->games_model = gtk_string_list_new(NULL);
    ui->navigation_rows = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    ui->grid_item_width = 132;
    ui->texture_aspect = 4.0 / 3.0;
    ui->player_last_volume = 1.0;
    ui->pause_when_inactive = TRUE;
    ui->hud_auto_hide = TRUE;
    ui->frames = oe_frame_mailbox_new();
    if (ui->frames == NULL) {
        oe_linux_ui_unref(ui);
        return NULL;
    }
    ui->dispatch_source = g_source_new(&oe_ui_source_funcs, sizeof(OEUIDispatchSource));
    ((OEUIDispatchSource *)ui->dispatch_source)->ui = ui;
    g_source_set_name(ui->dispatch_source, "openemu-ui-dispatch");
    g_source_set_ready_time(ui->dispatch_source, -1);
    g_source_attach(ui->dispatch_source, ui->main_context);
    ui->activate_handler = g_signal_connect(
        ui->application,
        "activate",
        G_CALLBACK(oe_linux_ui_activate),
        ui
    );
    ui->open_handler = g_signal_connect(
        ui->application,
        "open",
        G_CALLBACK(oe_linux_ui_open),
        ui
    );
    static const GActionEntry actions[] = {
        { "openemu-sort", oe_linux_ui_sort_action, "s", "'title'", NULL },
        {"openemu-add-games", oe_linux_ui_action_add_games, NULL, NULL, NULL},
        {"openemu-add-folder", oe_linux_ui_action_add_folder, NULL, NULL, NULL},
        {"openemu-new-collection", oe_linux_ui_action_new_collection, NULL, NULL, NULL},
        {"openemu-settings", oe_linux_ui_action_settings, NULL, NULL, NULL},
        {"openemu-organize", oe_linux_ui_action_organize, NULL, NULL, NULL},
        {"openemu-export", oe_linux_ui_action_export, NULL, NULL, NULL},
        {"openemu-about", oe_linux_ui_action_about, NULL, NULL, NULL},
        {"openemu-test-pattern", oe_linux_ui_action_test_pattern, NULL, NULL, NULL},
        {"openemu-game-action", oe_linux_ui_action_game, "(suu)", NULL, NULL},
        {"openemu-game-details", oe_linux_ui_action_game_details, "s", NULL, NULL},
        {"quit", oe_linux_ui_action_quit, NULL, NULL, NULL},
    };
    g_action_map_add_action_entries(
        G_ACTION_MAP(ui->application), actions, G_N_ELEMENTS(actions), ui
    );
    return ui;
}

/* A session ending or `systemctl stop` sends SIGTERM: leave the main loop so the
 * application stops the running game normally, which writes the game's own save.
 * Nothing is asked; there is nobody to answer. */
static gboolean oe_linux_ui_terminate(gpointer user_data) {
    OELinuxUI *ui = user_data;
    g_application_quit(G_APPLICATION(ui->application));
    return G_SOURCE_REMOVE;
}

int oe_linux_ui_register(OELinuxUI *ui) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) {
        return 0;
    }
    GError *error = NULL;
    gboolean registered = g_application_register(
        G_APPLICATION(ui->application),
        NULL,
        &error
    );
    g_clear_error(&error);
    if (!registered) {
        return 0;
    }
    /* Registration also succeeds for a remote GApplication. The lock-holding
     * process must still confirm that it is the primary before entering the
     * GTK main loop. */
    if (g_application_get_is_remote(G_APPLICATION(ui->application))) return 0;
    g_unix_signal_add(SIGTERM, oe_linux_ui_terminate, ui);
    g_unix_signal_add(SIGINT, oe_linux_ui_terminate, ui);
    g_unix_signal_add(SIGHUP, oe_linux_ui_terminate, ui);
    return 1;
}

static gboolean oe_linux_ui_name_has_owner(
    GDBusConnection *connection,
    const char *application_id
) {
    GError *error = NULL;
    GVariant *reply = g_dbus_connection_call_sync(
        connection,
        "org.freedesktop.DBus",
        "/org/freedesktop/DBus",
        "org.freedesktop.DBus",
        "NameHasOwner",
        g_variant_new("(s)", application_id),
        G_VARIANT_TYPE("(b)"),
        G_DBUS_CALL_FLAGS_NONE,
        500,
        NULL,
        &error
    );
    if (reply == NULL) {
        g_clear_error(&error);
        return FALSE;
    }
    gboolean has_owner = FALSE;
    g_variant_get(reply, "(b)", &has_owner);
    g_variant_unref(reply);
    return has_owner;
}

int oe_linux_ui_forward_to_existing(
    const char *application_id,
    int argc,
    char **argv,
    uint32_t timeout_milliseconds
) {
    static const char *default_application_id = OE_APPLICATION_ID;
    const char *resolved_id = application_id;
    if (resolved_id == NULL || !g_application_id_is_valid(resolved_id)) {
        resolved_id = default_application_id;
    }

    GError *error = NULL;
    GDBusConnection *connection = g_bus_get_sync(
        G_BUS_TYPE_SESSION,
        NULL,
        &error
    );
    if (connection == NULL) {
        g_clear_error(&error);
        return 0;
    }

    gint64 deadline = g_get_monotonic_time() +
        ((gint64)timeout_milliseconds * G_TIME_SPAN_MILLISECOND);
    gboolean has_owner = oe_linux_ui_name_has_owner(connection, resolved_id);
    while (!has_owner && g_get_monotonic_time() < deadline) {
        g_usleep(25 * 1000);
        has_owner = oe_linux_ui_name_has_owner(connection, resolved_id);
    }
    g_object_unref(connection);
    if (!has_owner) {
        return 0;
    }

    GtkApplication *application = gtk_application_new(
        resolved_id,
        G_APPLICATION_HANDLES_OPEN | G_APPLICATION_IS_LAUNCHER
    );
    gboolean registered = g_application_register(
        G_APPLICATION(application),
        NULL,
        &error
    );
    if (!registered) {
        g_clear_error(&error);
        g_object_unref(application);
        return 0;
    }
    /* g_application_run() unregisters before returning, so cache the remote
     * state while the launcher is registered. Querying it afterwards triggers
     * a GLib critical and incorrectly reports a forwarding failure. */
    gboolean remote = g_application_get_is_remote(G_APPLICATION(application));
    if (!remote) {
        g_object_unref(application);
        return 0;
    }
    char program_name[] = "openlator";
    char *default_argv[] = { program_name, NULL };
    int run_argc = argc > 0 && argv != NULL ? argc : 1;
    char **run_argv = argc > 0 && argv != NULL ? argv : default_argv;
    int status = g_application_run(
        G_APPLICATION(application),
        run_argc,
        run_argv
    );
    g_object_unref(application);
    return status == 0 ? 1 : 0;
}

int oe_linux_ui_activate_existing(const char *application_id) {
    char program_name[] = "openlator";
    char *argv[] = { program_name, NULL };
    return oe_linux_ui_forward_to_existing(
        application_id,
        1,
        argv,
        10000
    );
}

static void oe_linux_ui_open(
    GApplication *application,
    GFile **files,
    gint file_count,
    const gchar *hint,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)application;
    (void)hint;

    if (ui->window == NULL) {
        oe_linux_ui_build_window(ui);
    }
    gtk_window_present(GTK_WINDOW(ui->window));

    gboolean rejected_nonlocal = FALSE;
    for (gint index = 0; index < file_count; index++) {
        char *path = g_file_get_path(files[index]);
        if (path == NULL) {
            rejected_nonlocal = TRUE;
            continue;
        }
        if (ui->callbacks.import_requested != NULL) {
            ui->callbacks.import_requested(
                ui->callbacks.context,
                path,
                OE_LINUX_UI_IMPORT_APPLICATION_OPEN
            );
        }
        g_free(path);
    }
    if (rejected_nonlocal) {
        oe_linux_ui_apply_error(
            ui,
            "Only local ROM files can be imported from the command line."
        );
    }
}

void oe_linux_ui_destroy(OELinuxUI *ui) {
    if (ui == NULL || !g_atomic_int_compare_and_exchange(&ui->destroying, 0, 1)) {
        return;
    }
    oe_linux_ui_stop_dispatch(ui);
    oe_linux_ui_update_poll_callback(ui);
    if (ui->settings_window != NULL) gtk_window_destroy(ui->settings_window);
    if (ui->application != NULL) {
        g_application_quit(G_APPLICATION(ui->application));
    }
    oe_linux_ui_unref(ui);
}

void oe_linux_ui_set_callbacks(
    OELinuxUI *ui,
    const OELinuxUICallbacks *callbacks
) {
    if (ui == NULL) {
        return;
    }
    if (callbacks == NULL) {
        memset(&ui->callbacks, 0, sizeof(ui->callbacks));
    } else {
        ui->callbacks = *callbacks;
    }
    oe_linux_ui_update_poll_callback(ui);
}

static OESidebarItemCopy *oe_sidebar_item_copy(
    const OELinuxUISidebarItem *source
) {
    OESidebarItemCopy *copy = g_new0(OESidebarItemCopy, 1);
    copy->identifier = g_strdup(source->identifier != NULL ? source->identifier : "");
    copy->name = g_strdup(source->name != NULL ? source->name : "Untitled");
    copy->icon_name = g_strdup(source->icon_name);
    copy->game_count = source->game_count;
    return copy;
}

static OEGameCopy *oe_game_copy(const OELinuxUIGame *source) {
    OEGameCopy *copy = g_new0(OEGameCopy, 1);
    copy->identifier = g_strdup(source->identifier != NULL ? source->identifier : "");
    copy->title = g_strdup(source->title != NULL ? source->title : "Untitled Game");
    copy->system_name = g_strdup(source->system_name != NULL ? source->system_name : "");
    copy->artwork_path = g_strdup(source->artwork_path);
    copy->rating = MIN(source->rating, 5u);
    copy->favorite = source->favorite != 0;
    copy->last_played = g_strdup(source->last_played);
    copy->last_played_timestamp = isfinite(source->last_played_timestamp) ? source->last_played_timestamp : 0;
    return copy;
}

static GPtrArray *oe_copy_sidebar_items(
    const OELinuxUISidebarItem *items,
    size_t count
) {
    if ((count > 0 && items == NULL) || count > G_MAXUINT) {
        return NULL;
    }
    GPtrArray *copies = g_ptr_array_new_with_free_func(oe_sidebar_item_free);
    g_ptr_array_set_size(copies, 0);
    for (size_t index = 0; index < count; index++) {
        g_ptr_array_add(copies, oe_sidebar_item_copy(&items[index]));
    }
    return copies;
}

static GPtrArray *oe_copy_games(const OELinuxUIGame *games, size_t count) {
    if ((count > 0 && games == NULL) || count > G_MAXUINT) {
        return NULL;
    }
    GPtrArray *copies = g_ptr_array_new_with_free_func(oe_game_free);
    g_ptr_array_set_size(copies, 0);
    for (size_t index = 0; index < count; index++) {
        g_ptr_array_add(copies, oe_game_copy(&games[index]));
    }
    return copies;
}

static GPtrArray *oe_copy_save_states(
    const OELinuxUISaveState *items,
    size_t count
) {
    if ((count > 0 && items == NULL) || count > G_MAXUINT) return NULL;
    GPtrArray *copies = g_ptr_array_new_with_free_func(oe_save_state_free);
    for (size_t index = 0; index < count; index++) {
        OESaveStateCopy *copy = g_new0(OESaveStateCopy, 1);
        copy->identifier = g_strdup(
            items[index].identifier != NULL ? items[index].identifier : ""
        );
        copy->name = g_strdup(
            items[index].name != NULL ? items[index].name : "Manual Save"
        );
        copy->timestamp = g_strdup(items[index].timestamp);
        g_ptr_array_add(copies, copy);
    }
    return copies;
}

static GPtrArray *oe_copy_cores(const OELinuxUICore *items, size_t count) {
    if ((count > 0 && items == NULL) || count > G_MAXUINT) return NULL;
    GPtrArray *copies = g_ptr_array_new_with_free_func(oe_core_free);
    for (size_t index = 0; index < count; index++) {
        OECoreCopy *copy = g_new0(OECoreCopy, 1);
        copy->identifier = g_strdup(items[index].identifier);
        copy->name = g_strdup(items[index].name != NULL ? items[index].name : "Unknown Core");
        copy->version = g_strdup(items[index].version);
        copy->systems = g_strdup(items[index].systems);
        g_ptr_array_add(copies, copy);
    }
    return copies;
}

static GPtrArray *oe_copy_system_files(
    const OELinuxUISystemFile *items,
    size_t count
) {
    if ((count > 0 && items == NULL) || count > G_MAXUINT) return NULL;
    GPtrArray *copies = g_ptr_array_new_with_free_func(oe_system_file_free);
    for (size_t index = 0; index < count; index++) {
        OESystemFileCopy *copy = g_new0(OESystemFileCopy, 1);
        copy->identifier = g_strdup(items[index].identifier);
        copy->description = g_strdup(
            items[index].description != NULL ? items[index].description : "System File"
        );
        copy->system_name = g_strdup(items[index].system_name);
        copy->file_name = g_strdup(items[index].file_name);
        copy->status = g_strdup(items[index].status);
        copy->installed = items[index].installed != 0;
        g_ptr_array_add(copies, copy);
    }
    return copies;
}

static GPtrArray *oe_copy_controls(
    const OELinuxUIControl *items,
    size_t count
) {
    if ((count > 0 && items == NULL) || count > G_MAXUINT) return NULL;
    GPtrArray *copies = g_ptr_array_new_with_free_func(oe_control_free);
    for (size_t index = 0; index < count; index++) {
        OEControlCopy *copy = g_new0(OEControlCopy, 1);
        copy->system_identifier = g_strdup(items[index].system_identifier);
        copy->system_name = g_strdup(items[index].system_name);
        copy->control_identifier = g_strdup(items[index].control_identifier);
        copy->control_label = g_strdup(items[index].control_label);
        copy->controller_image_path = g_strdup(items[index].controller_image_path);
        copy->device_identifier = g_strdup(items[index].device_identifier);
        copy->device_kind = items[index].device_kind;
        copy->binding_label = g_strdup(items[index].binding_label);
        copy->default_binding_label = g_strdup(items[index].default_binding_label);
        copy->player_count = items[index].player_count;
        copy->player = items[index].player;
        copy->keyval = items[index].keyval;
        copy->default_keyval = items[index].default_keyval;
        copy->position_x = items[index].position_x;
        copy->position_y = items[index].position_y;
        g_ptr_array_add(copies, copy);
    }
    return copies;
}

static GPtrArray *oe_copy_input_devices(
    const OELinuxUIInputDevice *items,
    size_t count
) {
    if ((count > 0 && items == NULL) || count > G_MAXUINT) return NULL;
    GPtrArray *copies = g_ptr_array_new_with_free_func(oe_input_device_free);
    for (size_t index = 0; index < count; index++) {
        OEInputDeviceCopy *copy = g_new0(OEInputDeviceCopy, 1);
        copy->identifier = g_strdup(items[index].identifier);
        copy->name = g_strdup(items[index].name);
        copy->kind = items[index].kind;
        copy->player = items[index].player;
        copy->detail = g_strdup(items[index].detail);
        g_ptr_array_add(copies, copy);
    }
    return copies;
}

int oe_linux_ui_set_systems(
    OELinuxUI *ui,
    const OELinuxUISidebarItem *items,
    size_t count
) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) {
        return 0;
    }
    GPtrArray *copies = oe_copy_sidebar_items(items, count);
    if (copies == NULL) {
        return 0;
    }
    GPtrArray *previous = ui->systems;
    ui->systems = copies;
    oe_linux_ui_sync_systems(ui);
    g_ptr_array_unref(previous);
    return 1;
}

int oe_linux_ui_set_collections(
    OELinuxUI *ui,
    const OELinuxUISidebarItem *items,
    size_t count
) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) {
        return 0;
    }
    GPtrArray *copies = oe_copy_sidebar_items(items, count);
    if (copies == NULL) {
        return 0;
    }
    GPtrArray *previous = ui->collections;
    ui->collections = copies;
    oe_linux_ui_sync_collections(ui);
    g_ptr_array_unref(previous);
    return 1;
}

static gboolean oe_games_any_rated(GPtrArray *games) {
    for (guint i = 0; i < games->len; i++)
        if (((OEGameCopy *)g_ptr_array_index(games, i))->rating > 0) return TRUE;
    return FALSE;
}
/* The first rated game arrived with a later page: cards already made gain their line. */
static void oe_cards_show_ratings(GtkWidget *widget) {
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *rating = gtk_widget_has_css_class(child, "game-card") ? g_object_get_data(G_OBJECT(child), "oe-rating") : NULL;
        if (rating) gtk_widget_set_visible(rating, TRUE);
        else oe_cards_show_ratings(child);
    }
}
int oe_linux_ui_set_games(
    OELinuxUI *ui,
    const OELinuxUIGame *games,
    size_t count
) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) {
        return 0;
    }
    GPtrArray *copies = oe_copy_games(games, count);
    if (copies == NULL) {
        return 0;
    }
    GPtrArray *previous = ui->games;
    ui->games = copies;
    ui->any_rated = oe_games_any_rated(copies);
    ui->more_available = FALSE;
    ui->more_pending = FALSE;
    ui->game_total = count;
    if (ui->callbacks.sort_changed == NULL)
        g_ptr_array_sort_with_data(ui->games, oe_linux_ui_compare_games, GUINT_TO_POINTER(ui->sort_mode));
    oe_linux_ui_sync_games(ui);
    g_ptr_array_unref(previous);
    oe_tv_sync_games(ui);
    return 1;
}

int oe_linux_ui_append_games(OELinuxUI *ui, const OELinuxUIGame *games, size_t count, size_t expected_count) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying) || expected_count != ui->games->len) return 0;
    GPtrArray *copies = oe_copy_games(games, count);
    if (copies == NULL) return 0;
    char **identifiers = g_new0(char *, count + 1);
    for (guint i = 0; i < copies->len; i++) identifiers[i] = ((OEGameCopy *)g_ptr_array_index(copies,i))->title;
    if (!ui->any_rated && oe_games_any_rated(copies)) {
        ui->any_rated = TRUE;
        if (ui->grid_view) oe_cards_show_ratings(GTK_WIDGET(ui->grid_view));
        if (ui->sections_box) oe_cards_show_ratings(ui->sections_box);
    }
    g_ptr_array_extend_and_steal(ui->games, copies);
    ui->changing_game_selection = TRUE;
    gtk_string_list_splice(ui->games_model, expected_count, 0, (const char * const *)identifiers);
    ui->changing_game_selection = FALSE;
    g_free(identifiers);
    ui->more_pending = FALSE;
    oe_linux_ui_update_game_count(ui);
    oe_tv_sync_games(ui);
    return 1;
}
void oe_linux_ui_set_paging(OELinuxUI *ui, uint64_t total, int more_available) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) return;
    ui->game_total = total;
    ui->more_available = more_available != 0;
    ui->more_pending = FALSE;
    oe_linux_ui_update_game_count(ui);
    oe_tv_sync_games(ui);
    oe_linux_ui_notify(ui, OE_UI_NOTIFY_MORE);
}
void oe_linux_ui_set_sort(OELinuxUI *ui, uint32_t mode) {
    if (ui != NULL && ui->tv != NULL) oe_tv_set_sort(ui->tv, mode);
    if (ui == NULL || mode > 3 || g_atomic_int_get(&ui->destroying)) return;
    const char *keys[] = {"title","rating","recent","system"};
    ui->sort_mode = mode;
    GAction *action = g_action_map_lookup_action(G_ACTION_MAP(ui->application), "openemu-sort");
    if (action != NULL) g_simple_action_set_state(G_SIMPLE_ACTION(action),g_variant_new_string(keys[mode]));
}

int oe_linux_ui_set_save_states(
    OELinuxUI *ui,
    const OELinuxUISaveState *items,
    size_t count
) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) return 0;
    GPtrArray *copies = oe_copy_save_states(items, count);
    if (copies == NULL) return 0;
    GPtrArray *previous = ui->save_states;
    ui->save_states = copies;
    oe_tv_set_save_states(ui->tv, items, (guint)count);
    oe_linux_ui_rebuild_save_menu(ui);
    /* A save the player asked for has landed: the newest state names it. */
    if (ui->save_pending && copies->len > 0 && (previous == NULL || !oe_same_save_states(previous, copies))) {
        ui->save_pending = FALSE;
        OESaveStateCopy *newest = g_ptr_array_index(copies, 0);
        for (guint i = 0; i < copies->len; i++) {
            OESaveStateCopy *c = g_ptr_array_index(copies, i);
            gboolean known = FALSE;
            for (guint j = 0; previous != NULL && j < previous->len; j++)
                if (g_strcmp0(((OESaveStateCopy *)g_ptr_array_index(previous, j))->identifier, c->identifier) == 0) known = TRUE;
            if (!known) {newest = c; break;}
        }
        oe_player_saved_feedback(ui, newest->name);
    }
    if (previous != NULL) g_ptr_array_unref(previous);
    return 1;
}

int oe_linux_ui_set_cores(
    OELinuxUI *ui,
    const OELinuxUICore *items,
    size_t count
) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) return 0;
    GPtrArray *copies = oe_copy_cores(items, count);
    if (copies == NULL) return 0;
    GPtrArray *previous = ui->cores;
    ui->cores = copies;
    oe_linux_ui_refresh_settings_page(ui,"Cores");
    g_ptr_array_unref(previous);
    return 1;
}

int oe_linux_ui_set_system_files(
    OELinuxUI *ui,
    const OELinuxUISystemFile *items,
    size_t count
) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) return 0;
    GPtrArray *copies = oe_copy_system_files(items, count);
    if (copies == NULL) return 0;
    GPtrArray *previous = ui->system_files;
    ui->system_files = copies;
    oe_linux_ui_refresh_settings_page(ui,"System Files");
    g_ptr_array_unref(previous);
    return 1;
}

int oe_linux_ui_set_controls(
    OELinuxUI *ui,
    const OELinuxUIControl *items,
    size_t count
) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) return 0;
    GPtrArray *copies = oe_copy_controls(items, count);
    if (copies == NULL) return 0;
    GPtrArray *previous = ui->controls;
    ui->controls = copies;
    oe_linux_ui_refresh_controls(ui);
    oe_linux_ui_refresh_touch(ui);
    g_ptr_array_unref(previous);
    oe_tv_sync_controls(ui);
    return 1;
}

int oe_linux_ui_set_input_devices(
    OELinuxUI *ui,
    const OELinuxUIInputDevice *items,
    size_t count
) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) return 0;
    GPtrArray *copies = oe_copy_input_devices(items, count);
    if (copies == NULL) return 0;
    GPtrArray *previous = ui->input_devices;
    ui->input_devices = copies;
    oe_linux_ui_refresh_controls(ui);
    oe_linux_ui_refresh_touch(ui);
    g_ptr_array_unref(previous);
    return 1;
}

void oe_linux_ui_set_locations(OELinuxUI *ui, const char *library, const char *games,
                               const char *saves, const char *screenshots) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) return;
    g_assert(g_thread_self() == ui->owner_thread);
    const char *values[] = {library, games, saves, screenshots};
    for (guint i = 0; i < G_N_ELEMENTS(values); i++) {
        g_free(ui->locations[i]);
        ui->locations[i] = g_strdup(values[i]);
    }
}

void oe_linux_ui_set_preference(
    OELinuxUI *ui,
    OELinuxUIPreferenceKind preference,
    int active
) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) return;
    const gboolean value = active != 0;
    if ((guint)preference<G_N_ELEMENTS(ui->preference_rows)) {
        AdwSwitchRow *row=g_weak_ref_get(&ui->preference_rows[preference]);
        if (row!=NULL) {
            g_signal_handlers_block_matched(row,G_SIGNAL_MATCH_DATA,0,0,NULL,NULL,ui);
            adw_switch_row_set_active(row,value);
            g_signal_handlers_unblock_matched(row,G_SIGNAL_MATCH_DATA,0,0,NULL,NULL,ui);
            g_object_unref(row);
        }
    }
    if (preference == OE_LINUX_UI_PREFERENCE_FREE_WINDOW_SHAPE) {
        AdwComboRow *row = g_weak_ref_get(&ui->shape_row);
        if (row != NULL) {
            g_signal_handlers_block_matched(row, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, ui);
            adw_combo_row_set_selected(row, value ? 1 : 0);
            g_signal_handlers_unblock_matched(row, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, ui);
            g_object_unref(row);
        }
    }
    switch (preference) {
        case OE_LINUX_UI_PREFERENCE_FREE_WINDOW_SHAPE:
            oe_player_set_shape_free(ui, value);
            break;
        case OE_LINUX_UI_PREFERENCE_AUTOMATIC_SAVE_ON_CLOSE:
            /* Replaced by the quick save question on close. */
            break;
        case OE_LINUX_UI_PREFERENCE_PAUSE_WHEN_INACTIVE:
            ui->pause_when_inactive = value;
            break;
        case OE_LINUX_UI_PREFERENCE_HUD_AUTO_HIDE:
            ui->hud_auto_hide = value;
            if (!value && ui->player_actions != NULL && !oe_skin_active(ui)) {
                if (ui->player_hud_hide_source_id != 0) {
                    g_source_remove(ui->player_hud_hide_source_id);
                    ui->player_hud_hide_source_id = 0;
                }
                oe_player_hud_shown(ui, TRUE);
            }
            break;
    }
}

static void oe_string_list_replace(
    GtkStringList *model,
    GPtrArray *items,
    gboolean games
) {
    const char **strings = g_new0(const char *, (gsize)items->len + 1);
    for (guint index = 0; index < items->len; index++) {
        if (games) {
            strings[index] = ((OEGameCopy *)g_ptr_array_index(items, index))->title;
        } else {
            strings[index] = ((OESidebarItemCopy *)g_ptr_array_index(items, index))->name;
        }
    }
    gtk_string_list_splice(
        model,
        0,
        g_list_model_get_n_items(G_LIST_MODEL(model)),
        strings
    );
    g_free(strings);
}

static void oe_linux_ui_sync_systems(OELinuxUI *ui) {
    oe_linux_ui_rebuild_navigation(ui);
    oe_tv_sync_systems(ui);
}

static void oe_linux_ui_sync_collections(OELinuxUI *ui) {
    oe_linux_ui_rebuild_navigation(ui);
}

/* The focused game of a multi-selection: the remembered one while it stays selected,
 * otherwise the first selected position. */
static guint oe_selection_primary(OELinuxUI *ui, GtkSelectionModel *model) {
    if (model == NULL) return GTK_INVALID_LIST_POSITION;
    GtkBitset *set = gtk_selection_model_get_selection(model);
    guint position = gtk_bitset_is_empty(set) ? GTK_INVALID_LIST_POSITION : gtk_bitset_get_minimum(set);
    for (guint i = 0; ui->selected_game_id != NULL && i < ui->games->len; i++) {
        OEGameCopy *game = g_ptr_array_index(ui->games, i);
        if (g_strcmp0(game->identifier, ui->selected_game_id) == 0) {
            if (gtk_bitset_contains(set, i)) position = i;
            break;
        }
    }
    gtk_bitset_unref(set);
    return position;
}
static guint oe_selection_count(GtkSelectionModel *model) {
    if (model == NULL) return 0;
    GtkBitset *set = gtk_selection_model_get_selection(model);
    guint64 count = gtk_bitset_get_size(set);
    gtk_bitset_unref(set);
    return (guint)MIN(count, (guint64)G_MAXUINT);
}
static void oe_selection_only(GtkSelectionModel *model, guint position) {
    if (model == NULL) return;
    if (position == GTK_INVALID_LIST_POSITION) gtk_selection_model_unselect_all(model);
    else gtk_selection_model_select_item(model, position, TRUE);
}
static void oe_library_actions(OELinuxUI *ui, gboolean library);

static void oe_linux_ui_sync_games(OELinuxUI *ui) {
    ui->changing_game_selection = TRUE;
    oe_string_list_replace(ui->games_model, ui->games, TRUE);
    guint selected = GTK_INVALID_LIST_POSITION;
    for (guint index = 0; index < ui->games->len; index++) {
        OEGameCopy *game = g_ptr_array_index(ui->games, index);
        if (
            ui->selected_game_id != NULL &&
            g_strcmp0(game->identifier, ui->selected_game_id) == 0
        ) {
            selected = index;
            break;
        }
    }
    oe_selection_only(ui->grid_selection, selected);
    if (ui->flow_selection != NULL) {
        gtk_single_selection_set_selected(ui->flow_selection, selected);
    }
    ui->changing_game_selection = FALSE;

    if (ui->games_content_stack != NULL) {
        gtk_stack_set_visible_child_name(
            ui->games_content_stack,
            ui->games->len == 0 ? "empty" : "views"
        );
    }
    oe_linux_ui_update_game_count(ui);
    oe_linux_ui_update_flow_stage(ui,selected);
    ui->sections_dirty = TRUE;
    oe_linux_ui_apply_view(ui);
}
static void oe_linux_ui_update_game_count(OELinuxUI *ui) {
    if (ui->library_meta == NULL) return;
    char count[80];
    if (ui->more_available && ui->game_total > ui->games->len)
        g_snprintf(count,sizeof(count),"%u of %" G_GUINT64_FORMAT " games",ui->games->len,ui->game_total);
    else g_snprintf(count,sizeof(count),"%u %s",ui->games->len,ui->games->len==1 ? "game" : "games");
    luma_navigation_trail_bar_clear_meta(ui->library_meta);
    luma_navigation_trail_bar_add_meta(ui->library_meta,count,NULL);

}



static OEGameCopy *oe_game_at(OELinuxUI *ui, guint position) {
    if (position >= ui->games->len) {
        return NULL;
    }
    return g_ptr_array_index(ui->games, position);
}







static void oe_linux_ui_game_selection_apply(OELinuxUI *ui, GObject *source, guint position) {
    ui->changing_game_selection = TRUE;
    if ((GObject *)ui->grid_selection != source) oe_selection_only(ui->grid_selection, position);
    if (ui->flow_selection != NULL && (GObject *)ui->flow_selection != source)
        gtk_single_selection_set_selected(ui->flow_selection, position);
    ui->changing_game_selection = FALSE;
    /* Several games selected: the bar offers what applies to all of them. */
    if (ui->library_actions != NULL) oe_library_actions(ui, TRUE);
    oe_sections_follow_selection(ui);

    OEGameCopy *game = position == GTK_INVALID_LIST_POSITION
        ? NULL
        : oe_game_at(ui, position);
    oe_linux_ui_update_flow_stage(ui, position);
    g_free(ui->selected_game_id);
    ui->selected_game_id = game != NULL ? g_strdup(game->identifier) : NULL;
    if (ui->callbacks.game_selection_changed != NULL) {
        ui->callbacks.game_selection_changed(
            ui->callbacks.context,
            game != NULL ? game->identifier : NULL
        );
    }
}

static void oe_linux_ui_game_selection_changed(GObject *selection, GParamSpec *parameter, gpointer user_data) {
    OELinuxUI *ui = user_data;
    (void)parameter;
    if (ui->changing_game_selection) return;
    oe_linux_ui_game_selection_apply(ui, selection, gtk_single_selection_get_selected(GTK_SINGLE_SELECTION(selection)));
}
static void oe_linux_ui_games_selection_changed(GtkSelectionModel *model, guint position, guint count, gpointer user_data) {
    OELinuxUI *ui = user_data;
    (void)position; (void)count;
    if (ui->changing_game_selection) return;
    oe_linux_ui_game_selection_apply(ui, G_OBJECT(model), oe_selection_primary(ui, model));
}

static GtkWidget *oe_find_artwork(GtkWidget *widget, int depth) {
    if (widget == NULL || depth > 6) return NULL;
    GtkWidget *artwork = g_object_get_data(G_OBJECT(widget), "oe-artwork-stack");
    if (artwork != NULL) return artwork;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = oe_find_artwork(child, depth + 1);
        if (found) return found;
    }
    return NULL;
}
/* Remember where the activated cover is, so the skin can grow out of it. */
static void oe_capture_cover(OELinuxUI *ui) {
    ui->morph_has_source = FALSE;
    g_clear_object(&ui->morph_cover);
    if (ui->stage_overlay == NULL || ui->window == NULL) return;
    GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(ui->window)), *artwork = NULL;
    for (GtkWidget *w = focus; w && !artwork; w = gtk_widget_get_parent(w)) artwork = oe_find_artwork(w, 4);
    graphene_rect_t bounds;
    if (artwork == NULL || !gtk_widget_get_mapped(artwork) || !gtk_widget_compute_bounds(artwork, ui->stage_overlay, &bounds)) return;
    ui->morph_source = bounds;
    ui->morph_has_source = TRUE;
    GdkPaintable *paintable = gtk_widget_paintable_new(artwork);
    GtkSnapshot *snapshot = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, snapshot, bounds.size.width, bounds.size.height);
    GskRenderNode *node = gtk_snapshot_free_to_node(snapshot);
    GtkNative *native = gtk_widget_get_native(artwork);
    if (node != NULL && native != NULL)
        ui->morph_cover = gsk_renderer_render_texture(gtk_native_get_renderer(native), node, &GRAPHENE_RECT_INIT(0, 0, bounds.size.width, bounds.size.height));
    if (node) gsk_render_node_unref(node);
    g_object_unref(paintable);
}
static void oe_linux_ui_game_activated_at(OELinuxUI *ui, guint position) {
    oe_capture_cover(ui);
    OEGameCopy *game = oe_game_at(ui, position);
    if (game != NULL && ui->callbacks.game_activated != NULL) {
        ui->callbacks.game_activated(ui->callbacks.context, game->identifier);
    }
}

static void oe_linux_ui_grid_activated(
    GtkGridView *view,
    guint position,
    gpointer user_data
) {
    (void)view;
    oe_linux_ui_game_activated_at(user_data, position);
}

static void oe_linux_ui_list_activated(
    GtkListView *view,
    guint position,
    gpointer user_data
) {
    (void)view;
    oe_linux_ui_game_activated_at(user_data, position);
}

static void oe_linux_ui_search_changed(GtkSearchEntry *entry, gpointer user_data) {
    OELinuxUI *ui = user_data;
    if (ui->callbacks.search_changed != NULL) {
        ui->callbacks.search_changed(
            ui->callbacks.context,
            gtk_editable_get_text(GTK_EDITABLE(entry))
        );
    }
}

static void oe_linux_ui_import_dialog_finished(
    GObject *source_object,
    GAsyncResult *result,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    GError *error = NULL;
    GListModel *files = gtk_file_dialog_open_multiple_finish(
        GTK_FILE_DIALOG(source_object),
        result,
        &error
    );

    if (files == NULL) {
        if (
            error != NULL &&
            !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED) &&
            !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED)
        ) {
            oe_linux_ui_apply_error(ui, error->message);
        }
        g_clear_error(&error);
        oe_linux_ui_unref(ui);
        return;
    }

    if (ui->callbacks.import_requested != NULL) {
        guint count = g_list_model_get_n_items(files);
        for (guint index = 0; index < count; index++) {
            GFile *file = g_list_model_get_item(files, index);
            char *path = g_file_get_path(file);
            if (path != NULL) {
                ui->callbacks.import_requested(
                    ui->callbacks.context,
                    path,
                    OE_LINUX_UI_IMPORT_DIALOG
                );
            }
            g_free(path);
            g_object_unref(file);
        }
    }
    g_object_unref(files);
    oe_linux_ui_unref(ui);
}

static void oe_linux_ui_import_clicked(GtkButton *button, gpointer user_data) {
    OELinuxUI *ui = user_data;
    (void)button;
    if (ui->window == NULL) {
        return;
    }

    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "Import Games");
    gtk_file_dialog_set_modal(dialog, TRUE);
    gtk_file_dialog_open_multiple(
        dialog,
        GTK_WINDOW(ui->window),
        NULL,
        oe_linux_ui_import_dialog_finished,
        oe_linux_ui_ref(ui)
    );
    g_object_unref(dialog);
}

static void oe_linux_ui_action_add_games(
    GSimpleAction *action,
    GVariant *parameter,
    gpointer user_data
) {
    (void)action;
    (void)parameter;
    oe_linux_ui_import_clicked(NULL, user_data);
}

static void oe_linux_ui_import_folder_finished(
    GObject *source_object,
    GAsyncResult *result,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    GError *error = NULL;
    GFile *folder = gtk_file_dialog_select_folder_finish(
        GTK_FILE_DIALOG(source_object), result, &error
    );
    if (folder != NULL) {
        char *path = g_file_get_path(folder);
        if (path != NULL && ui->callbacks.import_requested != NULL) {
            ui->callbacks.import_requested(
                ui->callbacks.context, path, OE_LINUX_UI_IMPORT_DIALOG
            );
        }
        g_free(path);
        g_object_unref(folder);
    } else if (error != NULL &&
               !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
               !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        oe_linux_ui_apply_error(ui, error->message);
    }
    g_clear_error(&error);
    oe_linux_ui_unref(ui);
}

static void oe_linux_ui_action_add_folder(
    GSimpleAction *action,
    GVariant *parameter,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)action;
    (void)parameter;
    if (ui->window == NULL) return;
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "Scan Folder for Games");
    gtk_file_dialog_select_folder(
        dialog, GTK_WINDOW(ui->window), NULL,
        oe_linux_ui_import_folder_finished, oe_linux_ui_ref(ui)
    );
    g_object_unref(dialog);
}

static GdkDragAction oe_linux_ui_drop_enter(
    GtkDropTarget *target,
    double x,
    double y,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)target;
    (void)x;
    (void)y;
    if (ui->games_content_stack != NULL)
        gtk_widget_add_css_class(GTK_WIDGET(ui->games_content_stack), "drop-active");
    return GDK_ACTION_COPY;
}

static void oe_linux_ui_drop_leave(GtkDropTarget *target, gpointer user_data) {
    OELinuxUI *ui = user_data;
    (void)target;
    if (ui->games_content_stack != NULL)
        gtk_widget_remove_css_class(GTK_WIDGET(ui->games_content_stack), "drop-active");
}

static gboolean oe_linux_ui_drop_files(
    GtkDropTarget *target,
    const GValue *value,
    double x,
    double y,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)target;
    (void)x;
    (void)y;
    if (ui->games_content_stack != NULL)
        gtk_widget_remove_css_class(GTK_WIDGET(ui->games_content_stack), "drop-active");
    if (!G_VALUE_HOLDS(value, GDK_TYPE_FILE_LIST) ||
        ui->callbacks.import_requested == NULL) return FALSE;
    gboolean accepted = FALSE;
    for (GSList *item = gdk_file_list_get_files(g_value_get_boxed(value));
         item != NULL;
         item = item->next) {
        char *path = g_file_get_path(G_FILE(item->data));
        if (path == NULL) continue;
        ui->callbacks.import_requested(
            ui->callbacks.context, path, OE_LINUX_UI_IMPORT_DRAG_DROP
        );
        accepted = TRUE;
        g_free(path);
    }
    return accepted;
}

static void oe_linux_ui_new_collection_response(
    AdwAlertDialog *dialog,
    const char *response,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    if (g_strcmp0(response, "create") != 0 ||
        ui->callbacks.new_collection_requested == NULL) {
        return;
    }
    GtkEntry *entry = GTK_ENTRY(g_object_get_data(G_OBJECT(dialog), "oe-entry"));
    ui->callbacks.new_collection_requested(
        ui->callbacks.context,
        gtk_editable_get_text(GTK_EDITABLE(entry))
    );
}

static void oe_linux_ui_action_new_collection(
    GSimpleAction *action,
    GVariant *parameter,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)action;
    (void)parameter;
    if (ui->window == NULL) return;
    AdwAlertDialog *dialog = ADW_ALERT_DIALOG(adw_alert_dialog_new(
        "New Collection",
        "Create a collection for organizing games in your library."
    ));
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "Collection name");
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    adw_alert_dialog_set_extra_child(dialog, entry);
    adw_alert_dialog_add_responses(
        dialog, "cancel", "Cancel", "create", "Create", NULL
    );
    adw_alert_dialog_set_default_response(dialog, "create");
    adw_alert_dialog_set_close_response(dialog, "cancel");
    adw_alert_dialog_set_response_appearance(
        dialog, "create", ADW_RESPONSE_SUGGESTED
    );
    g_object_set_data(G_OBJECT(dialog), "oe-entry", entry);
    g_signal_connect(
        dialog, "response", G_CALLBACK(oe_linux_ui_new_collection_response), ui
    );
    adw_dialog_present(ADW_DIALOG(dialog), GTK_WIDGET(ui->window));
}

static void oe_linux_ui_add_settings_page(GtkStack *pages, AdwPreferencesPage *page) {
    const char *title = adw_preferences_page_get_title(page);
    gtk_stack_add_titled(pages, GTK_WIDGET(page), title, title);
}

static void oe_linux_ui_preference_changed(
    GObject *object,
    GParamSpec *parameter,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)parameter;
    OELinuxUIPreferenceKind preference = (OELinuxUIPreferenceKind)GPOINTER_TO_INT(
        g_object_get_data(object, "oe-preference")
    );
    const gboolean active = adw_switch_row_get_active(ADW_SWITCH_ROW(object));
    oe_linux_ui_set_preference(ui, preference, active);
    if (ui->callbacks.preference_changed != NULL)
        ui->callbacks.preference_changed(ui->callbacks.context, preference, active);
}

static void oe_linux_ui_shape_selected(GObject *object, GParamSpec *parameter, gpointer user_data) {
    OELinuxUI *ui = user_data;
    (void)parameter;
    const gboolean free_shape = adw_combo_row_get_selected(ADW_COMBO_ROW(object)) == 1;
    oe_linux_ui_set_preference(ui, OE_LINUX_UI_PREFERENCE_FREE_WINDOW_SHAPE, free_shape);
    if (ui->callbacks.preference_changed != NULL)
        ui->callbacks.preference_changed(ui->callbacks.context, OE_LINUX_UI_PREFERENCE_FREE_WINDOW_SHAPE, free_shape);
}

/* Window shape: the game's shape (the window follows the picture) or Free. */
static void oe_linux_ui_add_shape_row(AdwPreferencesGroup *group, OELinuxUI *ui) {
    const char *const choices[] = {"Keep game shape", "Free", NULL};
    GtkStringList *model = gtk_string_list_new(choices);
    AdwComboRow *row = ADW_COMBO_ROW(adw_combo_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), "Window Shape");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row),
        "Keep the player window the shape of the game, or size it freely with the game centred.");
    adw_combo_row_set_model(row, G_LIST_MODEL(model));
    g_object_unref(model);
    adw_combo_row_set_selected(row, ui->shape_free ? 1 : 0);
    g_weak_ref_set(&ui->shape_row, row);
    g_signal_connect(row, "notify::selected", G_CALLBACK(oe_linux_ui_shape_selected), ui);
    adw_preferences_group_add(group, GTK_WIDGET(row));
}

static void oe_linux_ui_add_switch_row(
    AdwPreferencesGroup *group,
    const char *title,
    const char *subtitle,
    gboolean active,
    OELinuxUIPreferenceKind preference,
    OELinuxUI *ui
) {
    AdwSwitchRow *row = ADW_SWITCH_ROW(adw_switch_row_new());
    if ((guint)preference<G_N_ELEMENTS(ui->preference_rows)) g_weak_ref_set(&ui->preference_rows[preference],row);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
    adw_switch_row_set_active(row, active);
    g_object_set_data(
        G_OBJECT(row), "oe-preference", GINT_TO_POINTER(preference)
    );
    g_signal_connect(
        row, "notify::active", G_CALLBACK(oe_linux_ui_preference_changed), ui
    );
    adw_preferences_group_add(group, GTK_WIDGET(row));
}

typedef struct OESystemFileDialogContext {
    OELinuxUI *ui;
    char *identifier;
} OESystemFileDialogContext;

static void oe_linux_ui_system_file_dialog_context_free(
    OESystemFileDialogContext *context
) {
    if (context == NULL) return;
    oe_linux_ui_unref(context->ui);
    g_free(context->identifier);
    g_free(context);
}

static void oe_linux_ui_system_file_chosen(
    GObject *source_object,
    GAsyncResult *result,
    gpointer user_data
) {
    OESystemFileDialogContext *context = user_data;
    GError *error = NULL;
    GFile *file = gtk_file_dialog_open_finish(
        GTK_FILE_DIALOG(source_object), result, &error
    );
    if (file != NULL) {
        char *path = g_file_get_path(file);
        if (path != NULL && context->ui->callbacks.system_file_install_requested != NULL) {
            context->ui->callbacks.system_file_install_requested(
                context->ui->callbacks.context, context->identifier, path
            );
        }
        g_free(path);
        g_object_unref(file);
    } else if (error != NULL &&
               !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
               !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        oe_linux_ui_apply_error(context->ui, error->message);
    }
    g_clear_error(&error);
    oe_linux_ui_system_file_dialog_context_free(context);
}

static void oe_linux_ui_system_file_clicked(
    GtkButton *button,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    const char *identifier = g_object_get_data(G_OBJECT(button), "oe-system-file-id");
    if (identifier == NULL || ui->window == NULL) return;
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "Choose System File");
    gtk_file_dialog_set_modal(dialog, TRUE);
    OESystemFileDialogContext *context = g_new0(OESystemFileDialogContext, 1);
    context->ui = oe_linux_ui_ref(ui);
    context->identifier = g_strdup(identifier);
    gtk_file_dialog_open(
        dialog, GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(button))), NULL,
        oe_linux_ui_system_file_chosen, context
    );
    g_object_unref(dialog);
}

static void oe_linux_ui_add_cores_page(
    GtkStack *pages,
    OELinuxUI *ui
) {
    AdwPreferencesPage *page = ADW_PREFERENCES_PAGE(adw_preferences_page_new());
    AdwPreferencesGroup *group = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    adw_preferences_page_set_title(page, "Cores");
    adw_preferences_page_set_icon_name(page, "lumaui-cpu-symbolic");
    adw_preferences_group_set_title(group, "Installed Cores");
    adw_preferences_group_set_description(
        group, "Every core is built into OpenLator."
    );
    if (ui->cores->len == 0) {
        AdwActionRow *row = ADW_ACTION_ROW(adw_action_row_new());
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), "No Cores Installed");
        adw_action_row_set_subtitle(
            row, "OpenLator's built-in cores are missing. Reinstall OpenLator to restore them."
        );
        adw_preferences_group_add(group, GTK_WIDGET(row));
    }
    for (guint index = 0; index < ui->cores->len; index++) {
        OECoreCopy *core = g_ptr_array_index(ui->cores, index);
        AdwActionRow *row = ADW_ACTION_ROW(adw_action_row_new());
        char *subtitle = g_strdup_printf(
            "Version %s%s%s", core->version != NULL ? core->version : "Unknown",
            core->systems != NULL && core->systems[0] != '\0' ? " · " : "",
            core->systems != NULL ? core->systems : ""
        );
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), core->name);
        adw_action_row_set_subtitle(row, subtitle);
        GtkWidget *status = luma_ui_icon_new("check");
        gtk_widget_set_tooltip_text(status, "Installed");
        adw_action_row_add_suffix(row, status);
        adw_preferences_group_add(group, GTK_WIDGET(row));
        g_free(subtitle);
    }
    adw_preferences_page_add(page, group);
    oe_linux_ui_add_settings_page(pages, page);
}

static void oe_linux_ui_add_system_files_page(
    GtkStack *pages,
    OELinuxUI *ui
) {
    AdwPreferencesPage *page = ADW_PREFERENCES_PAGE(adw_preferences_page_new());
    AdwPreferencesGroup *group = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    adw_preferences_page_set_title(page, "System Files");
    adw_preferences_page_set_icon_name(page, "lumaui-hard-drive-symbolic");
    adw_preferences_group_set_title(group, "BIOS and Firmware");
    adw_preferences_group_set_description(
        group, "OpenLator validates files you provide; it never downloads proprietary firmware."
    );
    if (ui->system_files->len == 0) {
        AdwActionRow *row = ADW_ACTION_ROW(adw_action_row_new());
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), "No System Files Required");
        adw_action_row_set_subtitle(
            row, "None of the installed core manifests require external firmware."
        );
        adw_preferences_group_add(group, GTK_WIDGET(row));
    }
    for (guint index = 0; index < ui->system_files->len; index++) {
        OESystemFileCopy *file = g_ptr_array_index(ui->system_files, index);
        AdwActionRow *row = ADW_ACTION_ROW(adw_action_row_new());
        char *subtitle = g_strdup_printf(
            "%s · %s · %s", file->system_name != NULL ? file->system_name : "System",
            file->file_name != NULL ? file->file_name : "Required file",
            file->status != NULL ? file->status : "Missing"
        );
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), file->description);
        adw_action_row_set_subtitle(row, subtitle);
        GtkWidget *button = gtk_button_new_with_label(file->installed ? "Replace…" : "Choose File…");
        gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
        g_object_set_data_full(
            G_OBJECT(button), "oe-system-file-id",
            g_strdup(file->identifier), g_free
        );
        g_signal_connect(
            button, "clicked", G_CALLBACK(oe_linux_ui_system_file_clicked), ui
        );
        adw_action_row_add_suffix(row, button);
        adw_action_row_set_activatable_widget(row, button);
        adw_preferences_group_add(group, GTK_WIDGET(row));
        g_free(subtitle);
    }
    adw_preferences_page_add(page, group);
    oe_linux_ui_add_settings_page(pages, page);
}

static void oe_linux_ui_refresh_settings_page(OELinuxUI *ui,const char *name) {
    GtkStack *pages=g_weak_ref_get(&ui->settings_pages);
    if (pages==NULL) return;
    GtkWidget *old=gtk_stack_get_child_by_name(pages,name);
    if (old==NULL) {g_object_unref(pages);return;}
    char *visible=g_strdup(gtk_stack_get_visible_child_name(pages));
    gtk_stack_remove(pages,old);
    if (g_str_equal(name,"Cores")) oe_linux_ui_add_cores_page(pages,ui);
    else oe_linux_ui_add_system_files_page(pages,ui);
    if (visible!=NULL) gtk_stack_set_visible_child_name(pages,visible);
    g_free(visible);g_object_unref(pages);
}

struct OEControlsPreferencesContext {
    OELinuxUI *ui;
    AdwComboRow *system_dropdown;
    AdwComboRow *device_dropdown;
    /* Shown instead of device_dropdown when the keyboard is the only input. */
    AdwActionRow *device_info;
    AdwComboRow *player_dropdown;
    GtkPicture *controller_picture;
    GtkWidget *controller_artwork;
    GtkFixed *hotspot_layer;
    AdwPreferencesGroup *bindings_group;
    GtkWidget *capture_button;
    OEControlCopy *capture_control;
    GPtrArray *system_ids;
    GPtrArray *device_ids;
    GPtrArray *controls;
    GPtrArray *binding_rows;
    GPtrArray *hotspots;
    GHashTable *binding_buttons;
};

static void oe_linux_ui_controls_context_free(gpointer data) {
    OEControlsPreferencesContext *context = data;
    if (context == NULL) return;
    if (context->capture_control != NULL && context->capture_control->device_kind == OE_LINUX_UI_INPUT_GAMEPAD && context->ui->callbacks.control_capture_cancelled != NULL)
        context->ui->callbacks.control_capture_cancelled(context->ui->callbacks.context);
    if (context->ui->controls_context == context)
        context->ui->controls_context = NULL;
    g_clear_pointer(&context->system_ids, g_ptr_array_unref);
    g_clear_pointer(&context->device_ids, g_ptr_array_unref);
    g_clear_pointer(&context->controls, g_ptr_array_unref);
    g_clear_pointer(&context->binding_rows, g_ptr_array_unref);
    g_clear_pointer(&context->hotspots, g_ptr_array_unref);
    g_clear_pointer(&context->binding_buttons, g_hash_table_unref);
    oe_linux_ui_unref(context->ui);
    g_free(context);
}

static const char *oe_linux_ui_key_label(uint32_t keyval) {
    if (keyval == 0) return "Not Assigned";
    const char *name = gdk_keyval_name(keyval);
    return name != NULL ? name : "Unknown Key";
}

static void oe_linux_ui_controls_arm(
    OEControlsPreferencesContext *context,
    OEControlCopy *control,
    GtkWidget *button
) {
    if (context->capture_button != NULL) {
        gtk_widget_remove_css_class(context->capture_button, "capturing-input");
        gtk_button_set_label(GTK_BUTTON(context->capture_button),context->capture_control->binding_label);
    }
    if (context->capture_control != NULL && context->capture_control->device_kind == OE_LINUX_UI_INPUT_GAMEPAD && context->ui->callbacks.control_capture_cancelled != NULL)
        context->ui->callbacks.control_capture_cancelled(context->ui->callbacks.context);
    context->capture_control = control;
    context->capture_button = button;
    if (button != NULL) {
        gtk_button_set_label(
            GTK_BUTTON(button),
            control->device_kind == OE_LINUX_UI_INPUT_GAMEPAD
                ? "Press a controller button…"
                : "Press a key…"
        );
        gtk_widget_add_css_class(button, "capturing-input");
        gtk_widget_grab_focus(button);
    }
}

static void oe_linux_ui_control_button_clicked(
    GtkButton *button,
    gpointer user_data
) {
    OEControlsPreferencesContext *context = user_data;
    OEControlCopy *control = g_object_get_data(
        G_OBJECT(button), "oe-control"
    );
    GtkWidget *binding_button = g_hash_table_lookup(
        context->binding_buttons, control->control_identifier
    );
    oe_linux_ui_controls_arm(
        context, control,
        binding_button != NULL ? binding_button : GTK_WIDGET(button)
    );
    if (control->device_kind == OE_LINUX_UI_INPUT_GAMEPAD &&
        context->ui->callbacks.control_capture_requested != NULL) {
        context->ui->callbacks.control_capture_requested(
            context->ui->callbacks.context,
            control->system_identifier,
            control->player,
            control->device_identifier,
            control->control_identifier
        );
    }
}

static gboolean oe_linux_ui_controls_key_pressed(
    GtkEventControllerKey *controller,
    guint keyval,
    guint keycode,
    GdkModifierType state,
    gpointer user_data
) {
    OEControlsPreferencesContext *context = user_data;
    (void)controller;
    (void)keycode;
    (void)state;
    if (context->capture_control != NULL && context->capture_control->device_kind == OE_LINUX_UI_INPUT_GAMEPAD && keyval == GDK_KEY_Escape) {
        gtk_button_set_label(GTK_BUTTON(context->capture_button),context->capture_control->binding_label);
        gtk_widget_remove_css_class(context->capture_button,"capturing-input");
        context->capture_button = NULL;
        context->capture_control = NULL;
        if (context->ui->callbacks.control_capture_cancelled != NULL)
            context->ui->callbacks.control_capture_cancelled(context->ui->callbacks.context);
        return TRUE;
    }
    if (context->capture_control == NULL ||
        context->capture_control->device_kind != OE_LINUX_UI_INPUT_KEYBOARD)
        return FALSE;
    if (keyval == GDK_KEY_Escape) {
        gtk_button_set_label(
            GTK_BUTTON(context->capture_button),
            context->capture_control->binding_label
        );
    } else {
        const guint resolved = keyval == GDK_KEY_BackSpace || keyval == GDK_KEY_Delete
            ? 0 : gdk_keyval_to_lower(keyval);
        g_free(context->capture_control->binding_label);
        context->capture_control->binding_label = g_strdup(
            oe_linux_ui_key_label(resolved)
        );
        context->capture_control->keyval = resolved;
        gtk_button_set_label(
            GTK_BUTTON(context->capture_button),
            context->capture_control->binding_label
        );
        if (context->ui->callbacks.control_binding_requested != NULL) {
            context->ui->callbacks.control_binding_requested(
                context->ui->callbacks.context,
                context->capture_control->system_identifier,
                context->capture_control->player,
                context->capture_control->device_identifier,
                context->capture_control->control_identifier,
                resolved
            );
        }
    }
    gtk_widget_remove_css_class(context->capture_button, "capturing-input");
    context->capture_button = NULL;
    context->capture_control = NULL;
    return TRUE;
}

static void oe_linux_ui_controls_clear_rows(
    OEControlsPreferencesContext *context
) {
    if (context->capture_control != NULL && context->capture_control->device_kind == OE_LINUX_UI_INPUT_GAMEPAD && context->ui->callbacks.control_capture_cancelled != NULL)
        context->ui->callbacks.control_capture_cancelled(context->ui->callbacks.context);
    for (guint index = 0; index < context->binding_rows->len; index++) {
        adw_preferences_group_remove(
            context->bindings_group,
            g_ptr_array_index(context->binding_rows, index)
        );
    }
    for (guint index = 0; index < context->hotspots->len; index++) {
        gtk_fixed_remove(
            context->hotspot_layer,
            g_ptr_array_index(context->hotspots, index)
        );
    }
    g_ptr_array_set_size(context->binding_rows, 0);
    g_ptr_array_set_size(context->hotspots, 0);
    g_hash_table_remove_all(context->binding_buttons);
    context->capture_button = NULL;
    context->capture_control = NULL;
}

/*
 * OpenEmu's diagrams are 500px squares with the controller low in the frame and
 * its cable running to the top edge, so the page showed mostly an empty frame
 * and a cable. Show only the controller's own band (rows wider than the cable),
 * and move the hotspots with it.
 */
static void oe_controller_diagram_crop(GtkPicture *picture, GParamSpec *parameter, gpointer data) {
    (void)parameter;
    GtkWidget *overlay = data;
    GdkPaintable *paintable = gtk_picture_get_paintable(picture);
    if (paintable == NULL || !GDK_IS_TEXTURE(paintable) ||
        g_object_get_data(G_OBJECT(paintable), "oe-diagram-crop") != NULL) return;
    GdkTexture *texture = GDK_TEXTURE(paintable);
    const int width = gdk_texture_get_width(texture), height = gdk_texture_get_height(texture);
    if (width < 32 || height < 32 || width > 2048 || height > 2048) return;
    const gsize stride = (gsize)width * 4;
    guchar *pixels = g_malloc(stride * (gsize)height);
    gdk_texture_download(texture, pixels, stride);
    int top = -1, bottom = -1;
    const int body = MAX(8, width / 12);
    for (int y = 0; y < height; y++) {
        int opaque = 0;
        for (int x = 0; x < width; x++) opaque += pixels[(gsize)y * stride + (gsize)x * 4 + 3] > 24;
        if (opaque >= body) {
            if (top < 0) top = y;
            bottom = y;
        }
    }
    if (top < 0) {g_free(pixels); return;}
    /* A margin round the controller, in texture pixels. */
    const int margin = height / 20;
    top = MAX(0, top - margin);
    bottom = MIN(height - 1, bottom + margin);
    const int rows = bottom - top + 1;
    GBytes *bytes = g_bytes_new(pixels + (gsize)top * stride, stride * (gsize)rows);
    g_free(pixels);
    GdkTexture *cropped = gdk_memory_texture_new(width, rows, GDK_MEMORY_DEFAULT, bytes, stride);
    g_bytes_unref(bytes);
    g_object_set_data(G_OBJECT(cropped), "oe-diagram-crop", GINT_TO_POINTER(1));
    /* Display coordinates are the diagram's 500px square. */
    const int display_top = (int)(top * 500.0 / height + .5);
    const int display_rows = MAX(1, (int)(rows * 500.0 / height + .5));
    GtkWidget *fixed = g_object_get_data(G_OBJECT(overlay), "oe-hotspot-layer");
    gtk_widget_set_size_request(overlay, 500, display_rows);
    if (fixed != NULL) {
        gtk_widget_set_size_request(fixed, 500, display_rows);
        g_object_set_data(G_OBJECT(fixed), "oe-crop-top", GINT_TO_POINTER(display_top));
        for (GtkWidget *child = gtk_widget_get_first_child(fixed); child; child = gtk_widget_get_next_sibling(child)) {
            double x = 0, y = 0;
            gtk_fixed_get_child_position(GTK_FIXED(fixed), child, &x, &y);
            gtk_fixed_move(GTK_FIXED(fixed), child, x,
                GPOINTER_TO_INT(g_object_get_data(G_OBJECT(child), "oe-hotspot-y")) - display_top);
        }
    }
    gtk_picture_set_paintable(picture, GDK_PAINTABLE(cropped));
    g_object_unref(cropped);
}

static void oe_controller_artwork_mapped(GtkWidget *stack, gpointer data) {
    (void)data;
    const char *path = g_object_get_data(G_OBJECT(stack), "oe-controller-image-path");
    if (path != NULL) oe_artwork_load(stack, path, 500);
}

static OEInputDeviceCopy *oe_controls_device(OEControlsPreferencesContext *context, const char *identifier) {
    for (guint i = 0; i < context->ui->input_devices->len; i++) {
        OEInputDeviceCopy *device = g_ptr_array_index(context->ui->input_devices, i);
        if (g_strcmp0(device->identifier, identifier) == 0) return device;
    }
    return NULL;
}

/* The Player row and the buttons' note follow the selected input. */
static void oe_linux_ui_controls_sync_device(OEControlsPreferencesContext *context, const char *identifier) {
    OEInputDeviceCopy *device = oe_controls_device(context, identifier);
    const gboolean pad = device != NULL && device->kind == OE_LINUX_UI_INPUT_GAMEPAD;
    g_signal_handlers_block_matched(context->player_dropdown, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, context);
    if (pad) {
        /* Four players, or one more than this pad's when it sits higher. */
        const guint count = MAX(4u, MIN(device->player + 2u, 8u));
        GtkStringList *players = gtk_string_list_new(NULL);
        for (guint i = 0; i < count; i++) {
            char *label = g_strdup_printf("Player %u", i + 1);
            gtk_string_list_append(players, label);
            g_free(label);
        }
        adw_combo_row_set_model(context->player_dropdown, G_LIST_MODEL(players));
        g_object_unref(players);
        adw_combo_row_set_selected(context->player_dropdown, MIN(device->player, count - 1));
    }
    gtk_widget_set_visible(GTK_WIDGET(context->player_dropdown), pad);
    g_signal_handlers_unblock_matched(context->player_dropdown, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, context);
    adw_preferences_group_set_description(context->bindings_group,
        device != NULL && device->detail != NULL && device->detail[0] != '\0' ? device->detail : NULL);
}

static void oe_linux_ui_controls_player_changed(GObject *object, GParamSpec *parameter, gpointer user_data) {
    OEControlsPreferencesContext *context = user_data;
    (void)object;
    (void)parameter;
    guint device = adw_combo_row_get_selected(context->device_dropdown);
    guint player = adw_combo_row_get_selected(context->player_dropdown);
    if (device >= context->device_ids->len || player == GTK_INVALID_LIST_POSITION) return;
    const char *identifier = g_ptr_array_index(context->device_ids, device);
    OEInputDeviceCopy *copy = oe_controls_device(context, identifier);
    if (copy == NULL || copy->kind != OE_LINUX_UI_INPUT_GAMEPAD || copy->player == player) return;
    if (context->ui->callbacks.control_player_requested != NULL)
        context->ui->callbacks.control_player_requested(context->ui->callbacks.context, identifier, player);
}

static void oe_linux_ui_controls_show_system(
    OEControlsPreferencesContext *context,
    const char *system_identifier
) {
    oe_linux_ui_controls_clear_rows(context);
    guint device_position = adw_combo_row_get_selected(context->device_dropdown);
    if (device_position >= context->device_ids->len) return;
    const char *device_identifier = g_ptr_array_index(
        context->device_ids, device_position
    );
    oe_linux_ui_controls_sync_device(context, device_identifier);
    const char *image_path = NULL;
    for (guint index = 0; index < context->controls->len; index++) {
        OEControlCopy *control = g_ptr_array_index(context->controls, index);
        if (g_strcmp0(control->system_identifier, system_identifier) != 0)
            continue;
        if (g_strcmp0(control->device_identifier, device_identifier) != 0)
            continue;
        if (image_path == NULL) image_path = control->controller_image_path;

        AdwActionRow *row = ADW_ACTION_ROW(adw_action_row_new());
        adw_preferences_row_set_title(
            ADW_PREFERENCES_ROW(row), control->control_label
        );
        GtkWidget *button = luma_text_button_new(control->binding_label, NULL, "raised");
        gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
        gtk_widget_add_css_class(button, "control-binding-button");
        gtk_widget_set_tooltip_text(
            button,
            control->device_kind == OE_LINUX_UI_INPUT_GAMEPAD
                ? "Click, then press the controller button or move the stick you want to assign."
                : "Click, then press the keyboard key you want to assign."
        );
        g_object_set_data(G_OBJECT(button), "oe-control", control);
        g_signal_connect(
            button, "clicked", G_CALLBACK(oe_linux_ui_control_button_clicked), context
        );
        adw_action_row_add_suffix(row, button);
        adw_action_row_set_activatable_widget(row, button);
        adw_preferences_group_add(context->bindings_group, GTK_WIDGET(row));
        g_ptr_array_add(context->binding_rows, row);
        g_hash_table_insert(
            context->binding_buttons, control->control_identifier, button
        );

        if (control->position_x > 0 && control->position_y > 0) {
            GtkWidget *hotspot = luma_text_button_new("", NULL, "plain");
            luma_text_button_set_size(GTK_BUTTON(hotspot), "touch");
            gtk_widget_set_size_request(hotspot, 46, 46);
            gtk_widget_add_css_class(hotspot, "controller-hotspot");
            gtk_widget_set_tooltip_text(hotspot, control->control_label);
            gtk_accessible_update_property(
                GTK_ACCESSIBLE(hotspot),
                GTK_ACCESSIBLE_PROPERTY_LABEL, control->control_label,
                -1
            );
            g_object_set_data(G_OBJECT(hotspot), "oe-control", control);
            g_signal_connect(
                hotspot, "clicked", G_CALLBACK(oe_linux_ui_control_button_clicked), context
            );
            /* Diagram coordinates; oe_controller_diagram_crop shifts them. */
            g_object_set_data(G_OBJECT(hotspot), "oe-hotspot-y",
                GINT_TO_POINTER((int)(500.0 - control->position_y - 23.0)));
            gtk_fixed_put(
                context->hotspot_layer, hotspot,
                control->position_x - 23.0,
                500.0 - control->position_y - 23.0 -
                    GPOINTER_TO_INT(g_object_get_data(G_OBJECT(context->hotspot_layer), "oe-crop-top"))
            );
            g_ptr_array_add(context->hotspots, hotspot);
        }
    }
    oe_artwork_cancel(context->controller_artwork);
    gtk_picture_set_paintable(context->controller_picture, NULL);
    gtk_stack_set_visible_child_name(GTK_STACK(context->controller_artwork), "placeholder");
    g_object_set_data_full(G_OBJECT(context->controller_artwork), "oe-controller-image-path",
        image_path != NULL && image_path[0] != '\0' ? g_strdup(image_path) : NULL, g_free);
    if (gtk_widget_get_mapped(context->controller_artwork))
        oe_controller_artwork_mapped(context->controller_artwork, NULL);
}

static void oe_linux_ui_controls_device_changed(
    GObject *object,
    GParamSpec *parameter,
    gpointer user_data
) {
    OEControlsPreferencesContext *context = user_data;
    (void)object;
    (void)parameter;
    guint selected = adw_combo_row_get_selected(context->system_dropdown);
    if (selected >= context->system_ids->len) return;
    oe_linux_ui_controls_show_system(
        context, g_ptr_array_index(context->system_ids, selected)
    );
}

static void oe_linux_ui_controls_system_changed(
    GObject *object,
    GParamSpec *parameter,
    gpointer user_data
) {
    OEControlsPreferencesContext *context = user_data;
    (void)object;
    (void)parameter;
    guint selected = adw_combo_row_get_selected(context->system_dropdown);
    if (selected >= context->system_ids->len) return;
    oe_linux_ui_controls_show_system(
        context, g_ptr_array_index(context->system_ids, selected)
    );
}

static guint oe_controls_index(GPtrArray *identifiers,const char *wanted) {
    for (guint i=0;i<identifiers->len;i++) if (g_strcmp0(g_ptr_array_index(identifiers,i),wanted)==0) return i;
    return identifiers->len>0 ? 0 : GTK_INVALID_LIST_POSITION;
}
/* A controller's identifier ends in its player; moving it to another player
 * keeps it selected. */
static guint oe_controls_device_index(GPtrArray *identifiers,const char *wanted) {
    guint exact=oe_controls_index(identifiers,wanted);
    if (wanted==NULL || (exact<identifiers->len && g_strcmp0(g_ptr_array_index(identifiers,exact),wanted)==0)) return exact;
    const char *suffix=g_strrstr(wanted,":player-");
    if (suffix==NULL) return exact;
    const size_t base=(size_t)(suffix-wanted)+8;
    for (guint i=0;i<identifiers->len;i++) {
        const char *candidate=g_ptr_array_index(identifiers,i);
        if (strncmp(candidate,wanted,base)==0 && g_strrstr(candidate,":player-")==candidate+base-8) return i;
    }
    return exact;
}
static void oe_linux_ui_refresh_controls(OELinuxUI *ui) {
    OEControlsPreferencesContext *context=ui->controls_context;
    if (context==NULL) return;
    guint system=adw_combo_row_get_selected(context->system_dropdown);
    guint device=adw_combo_row_get_selected(context->device_dropdown);
    char *system_id=system<context->system_ids->len ? g_strdup(g_ptr_array_index(context->system_ids,system)) : NULL;
    char *device_id=device<context->device_ids->len ? g_strdup(g_ptr_array_index(context->device_ids,device)) : NULL;
    g_signal_handlers_block_matched(context->system_dropdown,G_SIGNAL_MATCH_DATA,0,0,NULL,NULL,context);
    g_signal_handlers_block_matched(context->device_dropdown,G_SIGNAL_MATCH_DATA,0,0,NULL,NULL,context);
    oe_linux_ui_controls_clear_rows(context);
    g_ptr_array_unref(context->controls);context->controls=g_ptr_array_ref(ui->controls);
    g_ptr_array_set_size(context->system_ids,0);g_ptr_array_set_size(context->device_ids,0);
    GtkStringList *systems=gtk_string_list_new(NULL),*devices=gtk_string_list_new(NULL);
    const char *last=NULL;
    for (guint i=0;i<context->controls->len;i++) {
        OEControlCopy *control=g_ptr_array_index(context->controls,i);
        if (g_strcmp0(last,control->system_identifier)==0) continue;
        gtk_string_list_append(systems,control->system_name);
        g_ptr_array_add(context->system_ids,g_strdup(control->system_identifier));last=control->system_identifier;
    }
    for (guint i=0;i<ui->input_devices->len;i++) {
        OEInputDeviceCopy *input=g_ptr_array_index(ui->input_devices,i);
        char *label=input->kind==OE_LINUX_UI_INPUT_GAMEPAD ? g_strdup_printf("%s · Player %u",input->name,input->player+1) : g_strdup(input->name);
        gtk_string_list_append(devices,label);g_free(label);
        g_ptr_array_add(context->device_ids,g_strdup(input->identifier));
    }
    adw_combo_row_set_model(context->system_dropdown,G_LIST_MODEL(systems));
    adw_combo_row_set_model(context->device_dropdown,G_LIST_MODEL(devices));
    adw_combo_row_set_selected(context->system_dropdown,oe_controls_index(context->system_ids,system_id));
    adw_combo_row_set_selected(context->device_dropdown,oe_controls_device_index(context->device_ids,device_id));
    /* With the keyboard alone there is nothing to choose: say so, never a dead control. */
    const gboolean choice=context->device_ids->len>1;
    gtk_widget_set_visible(GTK_WIDGET(context->device_dropdown),choice);
    gtk_widget_set_visible(GTK_WIDGET(context->device_info),!choice);
    if (!choice) {
        OEInputDeviceCopy *only=ui->input_devices->len>0 ? g_ptr_array_index(ui->input_devices,0) : NULL;
        char *subtitle=g_strdup_printf("%s · Connect a USB or Bluetooth controller to set it up here.",
            only!=NULL ? only->name : "Keyboard");
        adw_action_row_set_subtitle(context->device_info,subtitle);
        g_free(subtitle);
    }
    g_object_unref(systems);g_object_unref(devices);g_free(system_id);g_free(device_id);
    g_signal_handlers_unblock_matched(context->system_dropdown,G_SIGNAL_MATCH_DATA,0,0,NULL,NULL,context);
    g_signal_handlers_unblock_matched(context->device_dropdown,G_SIGNAL_MATCH_DATA,0,0,NULL,NULL,context);
    system=adw_combo_row_get_selected(context->system_dropdown);
    if (system<context->system_ids->len) oe_linux_ui_controls_show_system(context,g_ptr_array_index(context->system_ids,system));
    else {
        oe_artwork_cancel(context->controller_artwork);
        gtk_picture_set_paintable(context->controller_picture,NULL);
        gtk_stack_set_visible_child_name(GTK_STACK(context->controller_artwork),"placeholder");
    }
}

static void oe_linux_ui_controls_reset_clicked(
    GtkButton *button,
    gpointer user_data
) {
    OEControlsPreferencesContext *context = user_data;
    (void)button;
    guint selected = adw_combo_row_get_selected(context->system_dropdown);
    if (selected >= context->system_ids->len) return;
    const char *system_identifier = g_ptr_array_index(context->system_ids, selected);
    guint device_position = adw_combo_row_get_selected(context->device_dropdown);
    if (device_position >= context->device_ids->len) return;
    const char *device_identifier = g_ptr_array_index(
        context->device_ids, device_position
    );
    uint32_t player = 0;
    for (guint index = 0; index < context->controls->len; index++) {
        OEControlCopy *control = g_ptr_array_index(context->controls, index);
        if (g_strcmp0(control->system_identifier, system_identifier) == 0 &&
            g_strcmp0(control->device_identifier, device_identifier) == 0) {
            player = control->player;
            break;
        }
    }
    if (context->ui->callbacks.control_reset_requested != NULL) {
        context->ui->callbacks.control_reset_requested(
            context->ui->callbacks.context, system_identifier,
            player,
            device_identifier
        );
    }
    for (guint index = 0; index < context->controls->len; index++) {
        OEControlCopy *control = g_ptr_array_index(context->controls, index);
        if (g_strcmp0(control->system_identifier, system_identifier) == 0 &&
            g_strcmp0(control->device_identifier, device_identifier) == 0) {
            control->keyval = control->default_keyval;
            g_free(control->binding_label);
            control->binding_label = g_strdup(
                control->default_binding_label != NULL
                    ? control->default_binding_label
                    : oe_linux_ui_key_label(control->default_keyval)
            );
            GtkWidget *binding_button = g_hash_table_lookup(
                context->binding_buttons, control->control_identifier
            );
            if (binding_button != NULL)
                gtk_button_set_label(
                    GTK_BUTTON(binding_button), control->binding_label
                );
        }
    }
}

void oe_linux_ui_set_control_binding_label(
    OELinuxUI *ui,
    const char *system_identifier,
    const char *device_identifier,
    const char *control_identifier,
    const char *label
) {
    if (ui == NULL || system_identifier == NULL || device_identifier == NULL ||
        control_identifier == NULL || label == NULL ||
        g_atomic_int_get(&ui->destroying)) return;
    for (guint index = 0; index < ui->controls->len; index++) {
        OEControlCopy *control = g_ptr_array_index(ui->controls, index);
        if (g_strcmp0(control->system_identifier, system_identifier) == 0 &&
            g_strcmp0(control->device_identifier, device_identifier) == 0 &&
            g_strcmp0(control->control_identifier, control_identifier) == 0) {
            g_free(control->binding_label);
            control->binding_label = g_strdup(label);
        }
    }
    OEControlsPreferencesContext *context = ui->controls_context;
    if (context == NULL) return;
    for (guint index = 0; index < context->controls->len; index++) {
        OEControlCopy *control = g_ptr_array_index(context->controls, index);
        if (g_strcmp0(control->system_identifier, system_identifier) == 0 &&
            g_strcmp0(control->device_identifier, device_identifier) == 0 &&
            g_strcmp0(control->control_identifier, control_identifier) == 0) {
            g_free(control->binding_label);
            control->binding_label = g_strdup(label);
        }
    }
    if (context->capture_control == NULL ||
        g_strcmp0(context->capture_control->system_identifier, system_identifier) != 0 ||
        g_strcmp0(context->capture_control->device_identifier, device_identifier) != 0 ||
        g_strcmp0(context->capture_control->control_identifier, control_identifier) != 0)
        return;
    g_free(context->capture_control->binding_label);
    context->capture_control->binding_label = g_strdup(label);
    if (context->capture_button != NULL) {
        gtk_button_set_label(GTK_BUTTON(context->capture_button), label);
        gtk_widget_remove_css_class(context->capture_button, "capturing-input");
    }
    context->capture_button = NULL;
    context->capture_control = NULL;
}

static void oe_skin_command(OELinuxUI *ui, guint command, const char *target, const char *key, const char *text, double x, double y);
static void oe_settings_edit_skins(OELinuxUI *ui) {oe_skin_command(ui, OE_LINUX_UI_SKIN_EDIT, NULL, NULL, NULL, 0, 0);}
static void oe_linux_ui_add_controls_page(
    GtkStack *pages,
    OELinuxUI *ui
) {
    AdwPreferencesPage *page = ADW_PREFERENCES_PAGE(adw_preferences_page_new());
    adw_preferences_page_set_title(page, "Controls");
    adw_preferences_page_set_icon_name(page, "lumaui-keyboard-symbolic");

    OEControlsPreferencesContext *context = g_new0(
        OEControlsPreferencesContext, 1
    );
    context->ui = oe_linux_ui_ref(ui);
    ui->controls_context = context;
    context->system_ids = g_ptr_array_new_with_free_func(g_free);
    context->device_ids = g_ptr_array_new_with_free_func(g_free);
    context->controls = g_ptr_array_ref(ui->controls);
    context->binding_rows = g_ptr_array_new();
    context->hotspots = g_ptr_array_new();
    context->binding_buttons = g_hash_table_new(g_str_hash, g_str_equal);

    GtkStringList *systems = gtk_string_list_new(NULL);
    const char *last_system = NULL;
    for (guint index = 0; index < context->controls->len; index++) {
        OEControlCopy *control = g_ptr_array_index(context->controls, index);
        if (g_strcmp0(last_system, control->system_identifier) == 0) continue;
        gtk_string_list_append(systems, control->system_name);
        g_ptr_array_add(context->system_ids, g_strdup(control->system_identifier));
        last_system = control->system_identifier;
    }

    AdwPreferencesGroup *selection = ADW_PREFERENCES_GROUP(
        adw_preferences_group_new()
    );
    adw_preferences_group_set_title(selection, "Controller Setup");
    adw_preferences_group_set_description(
        selection,
        "Choose a device, then select a gameplay button to remap it."
    );
    AdwComboRow *system_row = ADW_COMBO_ROW(adw_combo_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(system_row), "System");
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(system_row), FALSE);
    adw_combo_row_set_model(system_row, G_LIST_MODEL(systems));
    adw_combo_row_set_enable_search(system_row, TRUE);
    adw_combo_row_set_use_subtitle(system_row, TRUE);
    g_object_unref(systems);
    context->system_dropdown = system_row;
    GtkWidget *dropdown = GTK_WIDGET(system_row);
    adw_preferences_group_add(selection, GTK_WIDGET(system_row));
    AdwComboRow *device_row = ADW_COMBO_ROW(adw_combo_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(device_row), "Input");
    GtkWidget *device_dropdown = GTK_WIDGET(device_row);
    context->device_dropdown = device_row;
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(device_row), FALSE);
    adw_combo_row_set_use_subtitle(device_row, TRUE);
    adw_preferences_group_add(selection, GTK_WIDGET(device_row));
    /* Read-only stand-in while the keyboard is the only input. */
    AdwActionRow *device_info = ADW_ACTION_ROW(adw_action_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(device_info), "Input");
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(device_info), FALSE);
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(device_info), FALSE);
    gtk_widget_set_focusable(GTK_WIDGET(device_info), FALSE);
    context->device_info = device_info;
    adw_preferences_group_add(selection, GTK_WIDGET(device_info));
    AdwComboRow *player_row = ADW_COMBO_ROW(adw_combo_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(player_row), "Player");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(player_row), "Swaps with the controller already there");
    gtk_widget_set_visible(GTK_WIDGET(player_row), FALSE);
    context->player_dropdown = player_row;
    adw_preferences_group_add(selection, GTK_WIDGET(player_row));
    adw_preferences_page_add(page, selection);

    AdwPreferencesGroup *skins_group = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    adw_preferences_group_set_title(skins_group, "Touch Skins");
    adw_preferences_group_set_description(skins_group, "The phone player's console skins. Your changes are kept apart from the built-in skins.");
    AdwActionRow *skins_row = ADW_ACTION_ROW(adw_action_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(skins_row), "Skin Editor");
    adw_action_row_set_subtitle(skins_row, "Move parts, change materials and the house style");
    GtkWidget *skins_button = luma_text_button_new("Edit…", "square-pen", "plain");
    gtk_widget_set_valign(skins_button, GTK_ALIGN_CENTER);
    g_signal_connect_swapped(skins_button, "clicked", G_CALLBACK(oe_settings_edit_skins), ui);
    adw_action_row_add_suffix(skins_row, skins_button);
    adw_action_row_set_activatable_widget(skins_row, skins_button);
    adw_preferences_group_add(skins_group, GTK_WIDGET(skins_row));
    adw_preferences_page_add(page, skins_group);

    AdwPreferencesGroup *controller_group = ADW_PREFERENCES_GROUP(
        adw_preferences_group_new()
    );
    adw_preferences_group_set_title(controller_group, "Controller");
    GtkWidget *frame = gtk_frame_new(NULL);
    gtk_widget_add_css_class(frame, "controller-art-frame");
    GtkWidget *overlay = gtk_overlay_new();
    gtk_widget_set_size_request(overlay, 500, 500);
    gtk_widget_set_halign(overlay, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(overlay, FALSE);
    GtkWidget *picture = gtk_picture_new();
    context->controller_picture = GTK_PICTURE(picture);
    gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_CONTAIN);
    gtk_picture_set_can_shrink(GTK_PICTURE(picture), TRUE);
    GtkWidget *artwork = gtk_stack_new();
    context->controller_artwork = artwork;
    gtk_stack_add_named(GTK_STACK(artwork), gtk_label_new("No controller diagram"), "placeholder");
    gtk_stack_add_named(GTK_STACK(artwork), picture, "artwork");
    gtk_stack_set_visible_child_name(GTK_STACK(artwork), "placeholder");
    g_object_set_data(G_OBJECT(artwork), "oe-picture", picture);
    g_object_set_data(G_OBJECT(artwork), "oe-artwork-fixed-geometry", GINT_TO_POINTER(1));
    g_signal_connect(artwork, "map", G_CALLBACK(oe_controller_artwork_mapped), NULL);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), artwork);
    GtkWidget *fixed = gtk_fixed_new();
    context->hotspot_layer = GTK_FIXED(fixed);
    gtk_widget_set_size_request(fixed, 500, 500);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), fixed);
    g_object_set_data(G_OBJECT(overlay), "oe-hotspot-layer", fixed);
    g_signal_connect_object(picture, "notify::paintable", G_CALLBACK(oe_controller_diagram_crop), overlay, 0);
    gtk_frame_set_child(GTK_FRAME(frame), overlay);
    adw_preferences_group_add(controller_group, frame);
    adw_preferences_page_add(page, controller_group);
    /* The credited 500px controller diagram is optional; every binding remains
     * in the native list when a narrow window cannot fit its coordinate map. */
    AdwBreakpoint *narrow = adw_breakpoint_new(adw_breakpoint_condition_parse("max-width: 600px"));
    adw_breakpoint_add_setters(narrow, G_OBJECT(controller_group), "visible", FALSE, NULL);
    adw_application_window_add_breakpoint(ADW_APPLICATION_WINDOW(ui->settings_window), narrow);

    AdwPreferencesGroup *bindings = ADW_PREFERENCES_GROUP(
        adw_preferences_group_new()
    );
    context->bindings_group = bindings;
    adw_preferences_group_set_title(bindings, "Gameplay Buttons");
    GtkWidget *reset = luma_text_button_new("Reset", "rotate-ccw", "plain");
    gtk_widget_set_tooltip_text(reset, "Restore default bindings for this system and device");
    gtk_widget_set_halign(reset, GTK_ALIGN_END);
    g_signal_connect(
        reset, "clicked", G_CALLBACK(oe_linux_ui_controls_reset_clicked), context
    );
    adw_preferences_group_set_header_suffix(bindings, reset);
    adw_preferences_page_add(page, bindings);

    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(
        keys, "key-pressed", G_CALLBACK(oe_linux_ui_controls_key_pressed), context
    );
    gtk_widget_add_controller(GTK_WIDGET(page), keys);
    g_signal_connect(
        dropdown, "notify::selected",
        G_CALLBACK(oe_linux_ui_controls_system_changed), context
    );
    g_signal_connect(
        device_dropdown, "notify::selected",
        G_CALLBACK(oe_linux_ui_controls_device_changed), context
    );
    g_signal_connect(
        player_row, "notify::selected",
        G_CALLBACK(oe_linux_ui_controls_player_changed), context
    );
    g_object_set_data_full(
        G_OBJECT(page), "oe-controls-context", context,
        oe_linux_ui_controls_context_free
    );

    /* Models, the read-only input row and the Player row come from the live lists. */
    oe_linux_ui_refresh_controls(ui);
    guint preferred = 0;
    for (guint index = 0; index < context->system_ids->len; index++) {
        const char *identifier = g_ptr_array_index(context->system_ids, index);
        if (g_strcmp0(identifier, ui->selected_system_id) == 0 ||
            (ui->selected_system_id == NULL &&
             g_strcmp0(identifier, "openemu.system.snes") == 0)) {
            preferred = index;
            break;
        }
    }
    if (context->system_ids->len > 0) {
        adw_combo_row_set_selected(context->system_dropdown, preferred);
        oe_linux_ui_controls_show_system(context, g_ptr_array_index(context->system_ids, preferred));
    }

    oe_linux_ui_add_settings_page(pages, page);
    /* Combo rows retain their models; local references were released above. */
}

static void oe_settings_window_finalized(gpointer data, GObject *window) {
    OELinuxUI *ui = data;
    if ((GObject *)ui->settings_window == window) ui->settings_window = NULL;
}
static void oe_settings_selected(GtkListBox *list, GtkListBoxRow *row, gpointer pages) {
    (void)list;
    if (row == NULL) return;
    const char *name = g_object_get_data(G_OBJECT(row), "oe-settings-page");
    if (name != NULL) gtk_stack_set_visible_child_name(GTK_STACK(pages), name);
}
static void oe_settings_show_folder(GtkButton *button, gpointer unused) {
    (void)unused;
    const char *folder = g_object_get_data(G_OBJECT(button), "oe-folder");
    if (folder == NULL) return;
    g_mkdir_with_parents(folder, 0700);
    GFile *file = g_file_new_for_path(folder);
    GtkFileLauncher *launcher = gtk_file_launcher_new(file);
    gtk_file_launcher_launch(launcher, GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(button))), NULL, NULL, NULL);
    g_object_unref(launcher);
    g_object_unref(file);
}
static void oe_settings_add_action_row(AdwPreferencesGroup *group,const char *title,const char *subtitle,
                                       const char *button_label,const char *action) {
    AdwActionRow *row=ADW_ACTION_ROW(adw_action_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row),title);
    adw_action_row_set_subtitle(row,subtitle);
    GtkWidget *button=gtk_button_new_with_label(button_label);
    gtk_widget_set_valign(button,GTK_ALIGN_CENTER);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(button),action);
    adw_action_row_add_suffix(row,button);
    adw_preferences_group_add(group,GTK_WIDGET(row));
}
static void oe_settings_adapt(GObject *watch,GParamSpec *property,gpointer toggle) {
    (void)property;
    luma_sidebar_toggle_set_control_visible(LUMA_SIDEBAR_TOGGLE(toggle),
        luma_width_watch_get_tier(LUMA_WIDTH_WATCH(watch))!=LUMA_TIER_REGULAR);
}
static void oe_settings_title_changed(GObject *pages,GParamSpec *property,gpointer label) {
    (void)property;
    gtk_label_set_text(GTK_LABEL(label),gtk_stack_get_visible_child_name(GTK_STACK(pages)));
}

/* LumaUI 1.luma.132 adds a window's identity (the corner menu button) in
 * constructed(), when GtkWindow:application, a plain property, is not set
 * yet. Luma's libadwaita builds the identity once the application arrives;
 * a stock libadwaita (GNOME runtimes) never does, so the window had no menu.
 * Until the kit adds it on notify::application, build the same parts here
 * when no identity exists. Kit classes, so the kit's sheet styles it. */
static GtkWidget *oe_find_css_class(GtkWidget *widget, const char *name) {
    if (gtk_widget_has_css_class(widget, name)) return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = oe_find_css_class(child, name);
        if (found != NULL) return found;
    }
    return NULL;
}

static void oe_window_ensure_identity(GtkWidget *window, GtkApplication *application) {
    if (oe_find_css_class(window, "luma-identity-button") != NULL ||
        oe_find_css_class(window, "luma-identity-icon") != NULL) return;
    GtkWidget *titlebar = oe_find_css_class(window, "luma-titlebar");
    if (titlebar == NULL || !ADW_IS_HEADER_BAR(titlebar)) return;
    const char *id = g_application_get_application_id(G_APPLICATION(application));
    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9);
    gtk_widget_add_css_class(content, "luma-identity-content");
    gtk_widget_set_valign(content, GTK_ALIGN_CENTER);
    GtkWidget *tile = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(tile, "luma-identity-icon");
    gtk_widget_set_name(tile, "lumaui-identity-icon");
    gtk_widget_set_overflow(tile, GTK_OVERFLOW_HIDDEN);
    gtk_widget_set_valign(tile, GTK_ALIGN_CENTER);
    gtk_widget_set_size_request(tile, 22, 22);
    GtkWidget *icon = gtk_image_new_from_icon_name(id != NULL ? id : "application-x-executable");
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 22);
    gtk_box_append(GTK_BOX(tile), icon);
    gtk_box_append(GTK_BOX(content), tile);
    GtkWidget *label = gtk_label_new("OpenLator");
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 24);
    gtk_widget_add_css_class(label, "luma-identity-label");
    gtk_box_append(GTK_BOX(content), label);
    GtkWidget *chevron = gtk_image_new_from_icon_name("lumaui-chevron-down-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(chevron), 14);
    gtk_widget_add_css_class(chevron, "luma-identity-chevron");
    gtk_box_append(GTK_BOX(content), chevron);
    GtkWidget *button = gtk_menu_button_new();
    gtk_widget_add_css_class(button, "luma-identity-button");
    gtk_widget_add_css_class(button, "luma-automatic-identity");
    gtk_widget_set_name(button, "lumaui-identity");
    gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(button, "OpenLator");
    gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, "OpenLator menu", -1);
    gtk_menu_button_set_child(GTK_MENU_BUTTON(button), content);
    /* The kit keeps one menu model on the application and refills it from
     * luma_application_window_set_menu_model(), so later menus arrive here too. */
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(button), gtk_application_get_menubar(application));
    adw_header_bar_pack_start(ADW_HEADER_BAR(titlebar), button);
}

static GtkWidget *oe_application_window_new(GtkApplication *application, LumaContext *context) {
    GtkWidget *window = luma_application_window_new(application, context);
    oe_window_ensure_identity(window, application);
    return window;
}

static void oe_linux_ui_action_settings(GSimpleAction *action, GVariant *parameter, gpointer data) {
    (void)action; (void)parameter;
    OELinuxUI *ui = data;
    if (ui->window == NULL) return;
    if (ui->settings_window != NULL) {gtk_window_present(ui->settings_window);return;}
    LumaContext *context = luma_context_new_from_environment();
    GtkWidget *settings = oe_application_window_new(ui->application, context);
    g_object_unref(context);
    ui->settings_window = GTK_WINDOW(settings);
    g_object_weak_ref(G_OBJECT(settings), oe_settings_window_finalized, ui);
    g_object_set_data_full(G_OBJECT(settings), "oe-ui-owner", oe_linux_ui_ref(ui), oe_linux_ui_unref);
    gtk_window_set_title(GTK_WINDOW(settings), "OpenLator Settings");
    /* Wide enough that the page list stands beside the page, as the library's does. */
    gtk_window_set_default_size(GTK_WINDOW(settings), 940, 640);
    gtk_widget_set_size_request(settings, 360, 294);
    GtkWindow *parent = ui->showing_game && ui->player_window != NULL ? GTK_WINDOW(ui->player_window) : GTK_WINDOW(ui->window);
    gtk_window_set_transient_for(GTK_WINDOW(settings), parent);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(settings), TRUE);
    luma_application_window_set_identity(LUMA_APPLICATION_WINDOW(settings), "OpenLator", "Settings", ui->icon_name);
    GtkStack *pages = GTK_STACK(gtk_stack_new());
    g_weak_ref_set(&ui->settings_pages,pages);
    gtk_stack_set_hhomogeneous(pages, FALSE);
    gtk_stack_set_vhomogeneous(pages, FALSE);
    gtk_widget_set_vexpand(GTK_WIDGET(pages), TRUE);
    AdwPreferencesPage *library = ADW_PREFERENCES_PAGE(adw_preferences_page_new());
    adw_preferences_page_set_title(library, "Library");
    AdwPreferencesGroup *adding = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    adw_preferences_group_set_title(adding, "Games");
    oe_settings_add_action_row(adding, "Add games", "Copy game files into your library.", "Import…", "app.openemu-add-games");
    oe_settings_add_action_row(adding, "Scan a folder", "Find every supported game in a folder.", "Choose…", "app.openemu-add-folder");
    adw_preferences_page_add(library, adding);
    AdwPreferencesGroup *upkeep = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    adw_preferences_group_set_title(upkeep, "Library file");
    oe_settings_add_action_row(upkeep, "Optimize library", "Compact the library database. Games and saves are unchanged.", "Optimize", "app.openemu-organize");
    oe_settings_add_action_row(upkeep, "Export library", "Save a copy of your library list.", "Export…", "app.openemu-export");
    adw_preferences_page_add(library, upkeep);
    /* Where everything is, plainly: each folder with a way to open it. */
    AdwPreferencesGroup *where = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    adw_preferences_group_set_title(where, "Where your library lives");
    adw_preferences_group_set_description(where, "Games you import are copied here. Saves and screenshots stay with your library.");
    const char *place_titles[] = {"Library", "Games", "Save states", "Screenshots"};
    for (guint i = 0; i < G_N_ELEMENTS(place_titles); i++) {
        if (ui->locations[i] == NULL) continue;
        AdwActionRow *row = ADW_ACTION_ROW(adw_action_row_new());
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), place_titles[i]);
        adw_action_row_set_subtitle(row, ui->locations[i]);
        adw_action_row_set_subtitle_selectable(row, TRUE);
        GtkWidget *open = gtk_button_new_with_label("Show");
        gtk_widget_set_valign(open, GTK_ALIGN_CENTER);
        gtk_widget_set_tooltip_text(open, "Open this folder in Files");
        g_object_set_data_full(G_OBJECT(open), "oe-folder", g_strdup(ui->locations[i]), g_free);
        g_signal_connect(open, "clicked", G_CALLBACK(oe_settings_show_folder), NULL);
        adw_action_row_add_suffix(row, open);
        adw_preferences_group_add(where, GTK_WIDGET(row));
    }
    if (ui->locations[0] != NULL) adw_preferences_page_add(library, where);
    oe_linux_ui_add_settings_page(pages, library);
    AdwPreferencesPage *gameplay = ADW_PREFERENCES_PAGE(adw_preferences_page_new());
    AdwPreferencesGroup *behavior = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    adw_preferences_page_set_title(gameplay, "Gameplay");
    adw_preferences_page_set_icon_name(gameplay, "lumaui-gamepad-2-symbolic");
    adw_preferences_group_set_title(behavior, "While playing");
    oe_linux_ui_add_switch_row(
        behavior, "Pause When Inactive",
        "Pause the game and its sound while you use another window or the player is minimised.",
        ui->pause_when_inactive,
        OE_LINUX_UI_PREFERENCE_PAUSE_WHEN_INACTIVE, ui
    );
    oe_linux_ui_add_switch_row(
        behavior, "Hide Player Controls When Idle",
        "Reveal the HUD on pointer movement or keyboard focus, then fade it after inactivity.",
        ui->hud_auto_hide,
        OE_LINUX_UI_PREFERENCE_HUD_AUTO_HIDE, ui
    );
    adw_preferences_page_add(gameplay, behavior);
    AdwPreferencesGroup *window_group = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    adw_preferences_group_set_title(window_group, "Player window");
    oe_linux_ui_add_shape_row(window_group, ui);
    adw_preferences_page_add(gameplay, window_group);
    oe_linux_ui_add_settings_page(pages, gameplay);
    oe_linux_ui_add_controls_page(pages, ui);
    oe_linux_ui_add_cores_page(pages, ui);
    oe_linux_ui_add_system_files_page(pages, ui);
    GtkWidget *island=luma_island_new(GTK_ORIENTATION_VERTICAL);
    /* Settings' own shape: its pages in a Settings sidebar beside one island. */
    GtkWidget *sidebar=luma_navigation_sidebar_new("settings",NULL);
    gtk_widget_add_css_class(sidebar,"openemu-sidebar");
    GtkListBox *page_list=luma_navigation_sidebar_get_list(LUMA_NAVIGATION_SIDEBAR(sidebar));
    const char *names[]={"Library","Gameplay","Controls","Cores","System Files"};
    const char *icons[]={"library","gamepad-2","keyboard","cpu","hard-drive"};
    for(guint i=0;i<G_N_ELEMENTS(names);i++) {
        GtkWidget *row=luma_navigation_row_new(names[i],NULL);
        luma_navigation_row_set_lead(LUMA_NAVIGATION_ROW(row),luma_ui_icon_new(icons[i]));
        g_object_set_data_full(G_OBJECT(row),"oe-settings-page",g_strdup(names[i]),g_free);
        luma_navigation_sidebar_append_row(LUMA_NAVIGATION_SIDEBAR(sidebar),GTK_LIST_BOX_ROW(row));
    }
    g_signal_connect_object(page_list,"row-selected",G_CALLBACK(oe_settings_selected),pages,0);
    g_object_set_data(G_OBJECT(settings),"oe-settings-list",page_list);
    luma_application_window_set_frame(LUMA_APPLICATION_WINDOW(settings),sidebar,island);
    GtkWidget *toggle=luma_sidebar_toggle_new(sidebar,TRUE);
    luma_sidebar_toggle_set_drawer_below(LUMA_SIDEBAR_TOGGLE(toggle),901);
    luma_application_window_set_leading(LUMA_APPLICATION_WINDOW(settings),toggle);
    LumaWidthWatch *settings_watch=luma_width_watch_get(settings);
    g_signal_connect_object(settings_watch,"notify::tier",G_CALLBACK(oe_settings_adapt),toggle,0);
    oe_settings_adapt(G_OBJECT(settings_watch),NULL,toggle);
    gtk_list_box_select_row(page_list,gtk_list_box_get_row_at_index(page_list,0));
    GtkWidget *title=gtk_label_new(gtk_stack_get_visible_child_name(pages));
    luma_ui_apply_type(title,"title-1");gtk_label_set_xalign(GTK_LABEL(title),0);
    /* On the preference groups' own inset inside the shared clamp. */
    gtk_widget_set_margin_start(title,20);gtk_widget_set_margin_end(title,20);
    gtk_widget_set_margin_top(title,24);gtk_widget_set_margin_bottom(title,8);
    g_signal_connect_object(pages,"notify::visible-child-name",G_CALLBACK(oe_settings_title_changed),title,0);
    GtkWidget *heading_clamp=adw_clamp_new();
    adw_clamp_set_maximum_size(ADW_CLAMP(heading_clamp),600);
    adw_clamp_set_tightening_threshold(ADW_CLAMP(heading_clamp),600);
    adw_clamp_set_child(ADW_CLAMP(heading_clamp),title);
    gtk_box_append(GTK_BOX(island),heading_clamp);
    gtk_box_append(GTK_BOX(island),GTK_WIDGET(pages));
    gtk_window_present(GTK_WINDOW(settings));
}

static void oe_linux_ui_action_organize(
    GSimpleAction *action,
    GVariant *parameter,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)action;
    (void)parameter;
    if (ui->callbacks.organize_library_requested != NULL) {
        ui->callbacks.organize_library_requested(ui->callbacks.context);
    }
}

static void oe_linux_ui_export_finished(
    GObject *source_object,
    GAsyncResult *result,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    GError *error = NULL;
    GFile *file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source_object), result, &error);
    if (file != NULL) {
        char *path = g_file_get_path(file);
        if (path != NULL && ui->callbacks.export_library_requested != NULL) {
            ui->callbacks.export_library_requested(ui->callbacks.context, path);
        }
        g_free(path);
        g_object_unref(file);
    } else if (error != NULL &&
               !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
               !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        oe_linux_ui_apply_error(ui, error->message);
    }
    g_clear_error(&error);
    oe_linux_ui_unref(ui);
}

static void oe_linux_ui_action_export(
    GSimpleAction *action,
    GVariant *parameter,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)action;
    (void)parameter;
    if (ui->window == NULL) return;
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "Export Library");
    gtk_file_dialog_set_initial_name(dialog, "OpenLator Library.json");
    gtk_file_dialog_save(dialog, GTK_WINDOW(ui->window), NULL,
                         oe_linux_ui_export_finished, oe_linux_ui_ref(ui));
    g_object_unref(dialog);
}

static void oe_linux_ui_action_about(
    GSimpleAction *action,
    GVariant *parameter,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)action;
    (void)parameter;
    if (ui->window == NULL) return;
    AdwAboutDialog *dialog = ADW_ABOUT_DIALOG(adw_about_dialog_new());
    adw_about_dialog_set_application_name(dialog, "OpenLator");
    adw_about_dialog_set_application_icon(dialog, ui->icon_name);
    adw_about_dialog_set_version(dialog, "0.1.0");
    adw_about_dialog_set_developer_name(dialog, "The OpenLator authors");
    adw_about_dialog_set_comments(dialog,
        "A fork and spiritual successor of OpenEmu. "
        "Not affiliated with or endorsed by the OpenEmu project.");
    adw_about_dialog_set_copyright(dialog, "© The OpenLator authors");
    adw_about_dialog_set_license_type(dialog, GTK_LICENSE_BSD_3);
    adw_about_dialog_set_website(dialog, "https://github.com/nmcmil/OpenLator");
    /* The tribute and the per-system controller illustrators (CREDITS.md). */
    static const char *openemu[] = {
        "OpenLator is a fork and spiritual successor of OpenEmu https://github.com/OpenEmu/OpenEmu",
        "All original work — code, illustrations, designs and artwork from the OpenEmu project — "
        "belongs to its original developers, artists and designers.",
        "OpenLator is not affiliated with or endorsed by the OpenEmu project.",
        NULL,
    };
    static const char *illustrators[] = {
        "Craig Erskine", "David Everly", "David McLeod", "Kate Schroeder", "Ricky Romero", "Salvo Zummo", NULL,
    };
    adw_about_dialog_add_credit_section(dialog, "OpenEmu", openemu);
    adw_about_dialog_add_credit_section(dialog, "Controller Illustrations", illustrators);
    adw_about_dialog_add_legal_section(dialog, "OpenEmu", "Copyright © 2016, OpenEmu Team",
                                       GTK_LICENSE_BSD_3, NULL);
    adw_dialog_present(ADW_DIALOG(dialog), GTK_WIDGET(ui->window));
}

static void oe_linux_ui_action_quit(
    GSimpleAction *action,
    GVariant *parameter,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)action;
    (void)parameter;
    if (ui->callbacks.quit_requested != NULL) ui->callbacks.quit_requested(ui->callbacks.context);
    else g_application_quit(G_APPLICATION(ui->application));
}

static void oe_linux_ui_action_test_pattern(
    GSimpleAction *action,
    GVariant *parameter,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)action;
    (void)parameter;
    if (ui->callbacks.test_pattern_requested != NULL)
        ui->callbacks.test_pattern_requested(ui->callbacks.context);
}

static void oe_linux_ui_test_pattern_clicked(GtkButton *button, gpointer user_data) {
    OELinuxUI *ui = user_data;
    (void)button;
    if (ui->callbacks.test_pattern_requested != NULL) {
        ui->callbacks.test_pattern_requested(ui->callbacks.context);
    }
}

static void oe_linux_ui_back_clicked(GtkButton *button, gpointer user_data) {
    OELinuxUI *ui = user_data;
    (void)button;
    oe_linux_ui_apply_page(ui, FALSE, NULL);
    if (ui->callbacks.input_reset != NULL) {
        ui->callbacks.input_reset(ui->callbacks.context);
    }
    if (ui->callbacks.game_closed != NULL) {
        ui->callbacks.game_closed(ui->callbacks.context);
    }
}

static void oe_linux_ui_error_dismissed(GtkButton *button, gpointer user_data) {
    (void)button;
    oe_linux_ui_apply_error(user_data, NULL);
}

static gboolean oe_library_bar_refresh(gpointer data) {
    OELinuxUI *ui = data;
    ui->library_bar_refresh_id = 0;
    const char *section = ui->section_modes ? luma_mode_switch_get_current(ui->section_modes) : NULL;
    if (ui->library_actions != NULL) oe_library_actions(ui, section == NULL || g_strcmp0(section, "library") == 0);
    return G_SOURCE_REMOVE;
}
static void oe_linux_ui_view_changed(LumaModeSwitch *modes, const char *key, gpointer data) {
    (void)modes;
    OELinuxUI *ui = data;
    oe_linux_ui_apply_view(ui);
    /* The phone bar's View button shows the view: rebuilt once the picked tile has folded the bar. */
    if (oe_phone_layout(ui) && ui->library_bar_refresh_id == 0)
        ui->library_bar_refresh_id = g_idle_add(oe_library_bar_refresh, ui);
    (void)key;
    oe_linux_ui_notify(ui, OE_UI_NOTIFY_MORE);
}

static void oe_linux_ui_section_changed(LumaModeSwitch *modes, const char *key, gpointer data) {
    (void)modes;
    OELinuxUI *ui = data;
    if (ui->library_section_stack != NULL) gtk_stack_set_visible_child_name(ui->library_section_stack, key);
    const gboolean library=g_str_equal(key,"library");
    const char *title=g_str_equal(key,"states") ? "Save states" : g_str_equal(key,"screenshots") ? "Screenshots" : "Homebrew";
    if(library) {
        GtkListBoxRow *row=ui->navigation ? gtk_list_box_get_selected_row(luma_navigation_sidebar_get_list(ui->navigation)) : NULL;
        title=row ? g_object_get_data(G_OBJECT(row),"oe-title") : "All Games";
    }
    if(ui->header_title)gtk_label_set_text(ui->header_title,title ? title : "All Games");
    if(ui->library_meta)gtk_widget_set_visible(GTK_WIDGET(ui->library_meta),library);
    if(ui->library_actions)oe_library_actions(ui,library);
}

static gint oe_linux_ui_compare_games(gconstpointer left, gconstpointer right,
                                      gpointer user_data) {
    const OEGameCopy *a = *(OEGameCopy * const *)left;
    const OEGameCopy *b = *(OEGameCopy * const *)right;
    guint mode = GPOINTER_TO_UINT(user_data);
    gint order = 0;
    if (mode == 1) order = (a->rating < b->rating) - (a->rating > b->rating);
    else if (mode == 2) order = (a->last_played_timestamp < b->last_played_timestamp) - (a->last_played_timestamp > b->last_played_timestamp);
    else if (mode == 3) order = g_utf8_collate(a->system_name, b->system_name);
    if (order == 0) order = g_utf8_collate(a->title, b->title);
    return order;
}

static void oe_linux_ui_sort_action(GSimpleAction *action, GVariant *value, gpointer data) {
    OELinuxUI *ui = data;
    const char *key = g_variant_get_string(value, NULL);
    const char *keys[] = {"title", "rating", "recent", "system"};
    for (guint i = 0; i < G_N_ELEMENTS(keys); i++) {
        if (!g_str_equal(key, keys[i])) continue;
        ui->sort_mode = i;
        g_simple_action_set_state(action, value);
        if (ui->callbacks.sort_changed != NULL) {
            ui->more_available = FALSE;
            ui->more_pending = FALSE;
            ui->callbacks.sort_changed(ui->callbacks.context,i);
        } else {
            g_ptr_array_sort_with_data(ui->games, oe_linux_ui_compare_games, GUINT_TO_POINTER(i));
            oe_linux_ui_sync_games(ui);
        }
        return;
    }
}

/* List rows scale their thumbnails with Cover size: 38 px at the grid's default. */
int oe_linux_ui_list_thumbnail_size(int grid_budget) {
    return CLAMP((int)(grid_budget * 38.0 / 132.0 + .5), 28, 72);
}
/* Resize the cover cells that exist now, found in the view's own widget tree. A cached
 * list of cells outlived cells GTK had already destroyed, and the size slider crashed
 * reading one. */
static void oe_linux_ui_resize_cells(GtkWidget *widget, int width) {
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child)) {
        if (gtk_widget_has_css_class(child, "game-card")) {
            gtk_widget_set_size_request(child, width, -1);
            GtkWidget *well = g_object_get_data(G_OBJECT(child), "oe-art-well");
            if (well != NULL) gtk_widget_set_size_request(well, width, -1);
            GtkWidget *artwork = g_object_get_data(G_OBJECT(child), "oe-artwork-stack");
            if (artwork != NULL) oe_artwork_stack_apply_width(artwork, width);
        } else if (gtk_widget_has_css_class(child, "game-list-row")) {
            const int thumb = oe_linux_ui_list_thumbnail_size(width);
            GtkWidget *well = g_object_get_data(G_OBJECT(child), "oe-art-well");
            if (well != NULL) gtk_widget_set_size_request(well, thumb, thumb);
            GtkWidget *artwork = g_object_get_data(G_OBJECT(child), "oe-artwork-stack");
            if (artwork != NULL) oe_artwork_stack_apply_width(artwork, thumb);
        } else {
            oe_linux_ui_resize_cells(child, width);
        }
    }
}
static guint oe_card_position(GtkWidget *card);
/* The game a card shows: grid cells carry their list item, section cells a position. */
static guint oe_card_game(GtkWidget *card) {
    GtkListItem *item = g_object_get_data(G_OBJECT(card), "oe-list-item");
    if (item != NULL) return gtk_list_item_get_position(item);
    const guint position = oe_card_position(card);
    return position > 0 ? position - 1 : GTK_INVALID_LIST_POSITION;
}
static GtkWidget *oe_card_for_game(GtkWidget *widget, guint game) {
    if (!gtk_widget_get_mapped(widget)) return NULL;
    if (gtk_widget_has_css_class(widget, "game-card")) return oe_card_game(widget) == game ? widget : NULL;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = oe_card_for_game(child, game);
        if (found != NULL) return found;
    }
    return NULL;
}
static GtkWidget *oe_size_anchor_view(OELinuxUI *ui) {
    const char *view = ui->view_stack ? gtk_stack_get_visible_child_name(ui->view_stack) : NULL;
    if (g_strcmp0(view, "sections") == 0) return ui->sections_box;
    if (g_strcmp0(view, "grid") == 0) return GTK_WIDGET(ui->grid_view);
    return NULL;
}
static double oe_card_offset(GtkWidget *card) {
    GtkWidget *scroller = gtk_widget_get_ancestor(card, GTK_TYPE_SCROLLED_WINDOW);
    graphene_rect_t bounds;
    if (scroller == NULL || !gtk_widget_compute_bounds(card, scroller, &bounds)) return NAN;
    return bounds.origin.y;
}
/* After GTK lays out the resized cells, scroll so the anchored game is back where it
 * was, in the same frame: no drift while the slider moves, no late snap. */
static void oe_size_anchor_layout(GdkFrameClock *clock, gpointer data) {
    OELinuxUI *ui = data;
    g_clear_signal_handler(&ui->size_anchor_handler, clock);
    if (!ui->size_anchor_pending) return;
    ui->size_anchor_pending = FALSE;
    GtkWidget *view = oe_size_anchor_view(ui);
    GtkWidget *card = view ? oe_card_for_game(view, ui->size_anchor) : NULL;
    if (card == NULL) return;
    GtkWidget *scroller = gtk_widget_get_ancestor(card, GTK_TYPE_SCROLLED_WINDOW);
    const double offset = oe_card_offset(card);
    if (scroller == NULL || isnan(offset)) return;
    GtkAdjustment *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller));
    const double shift = offset - ui->size_anchor_y;
    if (fabs(shift) >= .5) gtk_adjustment_set_value(adjustment, gtk_adjustment_get_value(adjustment) + shift);
}
static gboolean oe_size_anchor_session_end(gpointer data) {
    OELinuxUI *ui = data;
    ui->size_anchor_session = 0;
    return G_SOURCE_REMOVE;
}
/* The anchor is the selected game when it is on screen, else the first whole card.
 * It is chosen once per adjustment (until the slider rests), so its place never
 * drifts with rounding from step to step. */
static void oe_size_anchor_capture(OELinuxUI *ui) {
    GtkWidget *view = oe_size_anchor_view(ui);
    if (view == NULL || ui->window == NULL) return;
    const gboolean fresh = ui->size_anchor_session == 0;
    if (ui->size_anchor_session) g_source_remove(ui->size_anchor_session);
    ui->size_anchor_session = g_timeout_add(600, oe_size_anchor_session_end, ui);
    if (!fresh) ui->size_anchor_pending = TRUE;
    if (fresh) {
        GtkWidget *card = NULL;
        const guint selected = oe_selection_primary(ui, ui->grid_selection);
        if (selected != GTK_INVALID_LIST_POSITION) card = oe_card_for_game(view, selected);
        GtkWidget *scroller = gtk_widget_get_ancestor(view, GTK_TYPE_SCROLLED_WINDOW);
        const double page = scroller ? gtk_widget_get_height(scroller) : 0;
        double offset = card ? oe_card_offset(card) : NAN;
        if (card == NULL || isnan(offset) || offset < 0 || offset > page - 24) {
            card = NULL;
            double best = G_MAXDOUBLE;
            GPtrArray *stack = g_ptr_array_new();
            g_ptr_array_add(stack, view);
            while (stack->len > 0) {
                GtkWidget *widget = g_ptr_array_steal_index(stack, stack->len - 1);
                if (!gtk_widget_get_mapped(widget)) continue;
                if (gtk_widget_has_css_class(widget, "game-card")) {
                    const double y = oe_card_offset(widget);
                    if (!isnan(y) && y >= 0 && y < best) { best = y; card = widget; }
                    continue;
                }
                for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
                    g_ptr_array_add(stack, child);
            }
            g_ptr_array_unref(stack);
            offset = best;
        }
        if (card == NULL) return;
        ui->size_anchor = oe_card_game(card);
        ui->size_anchor_y = offset;
        ui->size_anchor_pending = TRUE;
    }
    GdkFrameClock *clock = gtk_widget_get_frame_clock(GTK_WIDGET(ui->window));
    if (clock != NULL && ui->size_anchor_handler == 0)
        ui->size_anchor_handler = g_signal_connect_after(clock, "layout", G_CALLBACK(oe_size_anchor_layout), ui);
}
static void oe_linux_ui_zoom_changed(GtkRange *range, gpointer user_data) {
    OELinuxUI *ui = user_data;
    ui->grid_item_width = (int)(gtk_range_get_value(range) + 0.5);
    oe_size_anchor_capture(ui);
    if (ui->grid_view != NULL) oe_linux_ui_resize_cells(GTK_WIDGET(ui->grid_view), ui->grid_item_width);
    if (ui->sections_box != NULL) oe_linux_ui_resize_cells(ui->sections_box, ui->grid_item_width);
    if (ui->list_view != NULL) oe_linux_ui_resize_cells(GTK_WIDGET(ui->list_view), ui->grid_item_width);
    if (ui->flow_view != NULL) oe_cover_flow_set_size(OE_COVER_FLOW(ui->flow_view), ui->grid_item_width);
}

// The geometry belongs to the box, never the decoded texture's natural size.
// Height over width of each system's retail box, so a missing cover keeps the
// shape the real one will have.
static double oe_box_height_ratio(const char *system) {
    static const struct { const char *name; double ratio; } boxes[] = {
        {"Nintendo 64",0.72},{"Super Nintendo",0.72},{"Nintendo DS",0.9},{"Game Boy",1.0},
        {"PlayStation Portable",1.6},{"PlayStation",1.0},{"Sega CD",1.0},{"Mega-CD",1.0},{"Saturn",1.0},
        {"Dreamcast",1.0},{"3DO",1.0},{"PC-FX",1.0},{"Pokémon mini",1.0},{"Neo Geo Pocket",1.0},
        {"GameCube",1.4},{"Game Gear",1.3},{"Lynx",1.3},
    };
    for (guint i = 0; system != NULL && i < G_N_ELEMENTS(boxes); i++)
        if (strstr(system, boxes[i].name)) return boxes[i].ratio;
    return 1.4;
}
static void oe_artwork_stack_layout(GtkWidget *stack, int width) {
    GtkPicture *picture=g_object_get_data(G_OBJECT(stack),"oe-picture");
    GtkLabel *system=g_object_get_data(G_OBJECT(stack),"oe-placeholder-system");
    double ratio=oe_box_height_ratio(system ? gtk_label_get_text(system) : NULL);
    if(g_object_get_data(G_OBJECT(stack),"oe-saved-preview"))ratio=2.0/3.0;
    GdkPaintable *paintable=picture ? gtk_picture_get_paintable(picture) : NULL;
    if (paintable && gdk_paintable_get_intrinsic_width(paintable)>0)
        ratio=(double)gdk_paintable_get_intrinsic_height(paintable)/gdk_paintable_get_intrinsic_width(paintable);
    /* `width` is a square budget: portrait boxes take its height, landscape ones
     * its width, so every shape sits on one baseline at one visual scale. */
    ratio=CLAMP(ratio,0.5,1.6);
    const int budget=width;
    const int height=MAX(1,ratio>=1 ? budget : (int)(budget*ratio+.5));
    width=MAX(1,ratio>=1 ? (int)(budget/ratio+.5) : budget);
    GtkWidget *sizes[]={g_object_get_data(G_OBJECT(stack),"oe-placeholder-size"),g_object_get_data(G_OBJECT(stack),"oe-picture-size")};
    for (guint i=0;i<G_N_ELEMENTS(sizes);i++) if(sizes[i]) {
        gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(sizes[i]),width);
        gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(sizes[i]),height);
    }
    GtkWidget *placeholder=g_object_get_data(G_OBJECT(stack),"oe-placeholder-widget");
    GtkWidget *mark=g_object_get_data(G_OBJECT(stack),"oe-placeholder-mark");
    if(system) gtk_widget_set_visible(GTK_WIDGET(system),width>=80 && !g_object_get_data(G_OBJECT(stack),"oe-saved-preview"));
    if(placeholder) {
        if(width<80) gtk_widget_add_css_class(placeholder,"thumbnail");
        else gtk_widget_remove_css_class(placeholder,"thumbnail");
    }
    if(mark) gtk_image_set_pixel_size(GTK_IMAGE(mark),width<80 ? 16 : 32);
    gtk_widget_set_size_request(stack,width,height);
    g_object_set_data(G_OBJECT(stack),"oe-budget",GINT_TO_POINTER(budget));
}
static void oe_artwork_picture_changed(GObject *picture,GParamSpec *property,gpointer data) {
    (void)property;
    GtkWidget *stack=data;
    /* A cover sits on the surface with a small soft shadow (cards; see CSS). */
    if(gtk_picture_get_paintable(GTK_PICTURE(picture))) gtk_widget_add_css_class(stack,"has-art");
    else gtk_widget_remove_css_class(stack,"has-art");
    GtkWidget *sheen=g_object_get_data(G_OBJECT(stack),"oe-sheen");
    if(sheen) gtk_widget_queue_draw(sheen);
    if(!gtk_widget_get_mapped(stack)) return;
    oe_artwork_stack_layout(stack,MAX(1,GPOINTER_TO_INT(g_object_get_data(G_OBJECT(stack),"oe-budget"))));
}
static void oe_artwork_stack_apply_width(GtkWidget *stack, int width) {
    oe_artwork_stack_layout(stack,width);
    const char *path=g_object_get_data(G_OBJECT(stack),"oe-artwork-path");
    if (path && path[0]) oe_artwork_load(stack,path,width);
}
static void oe_artwork_stack_mapped(GtkWidget *stack, gpointer data) {
    (void)data;
    int width = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(stack), "oe-budget"));
    oe_artwork_stack_apply_width(stack, width > 0 ? width : 132);
}
static void oe_artwork_stack_scale(GObject *stack, GParamSpec *property, gpointer data) {
    (void)property;
    oe_artwork_stack_mapped(GTK_WIDGET(stack), data);
}

/* A card's cover sits in shrink-wrap: a faint diagonal sheen whose angle and strength
 * vary a little per game (seeded from its id, so it never changes), and a hair of
 * shade at the edges. Only over a cover, never over the placeholder. */
static void oe_art_sheen_draw(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data) {
    GtkWidget *stack = data;
    (void)area;
    if (g_strcmp0(gtk_stack_get_visible_child_name(GTK_STACK(stack)), "artwork") != 0 ||
        g_object_get_data(G_OBJECT(stack), "oe-sheen-off") != NULL || width < 8 || height < 8) return;
    const guint seed = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(stack), "oe-sheen-seed"));
    const double angle = (-52 + (double)(seed % 23)) * G_PI / 180; /* -52°..-30°: light from the upper left */
    const double strength = 0.05 + (double)((seed >> 8) % 5) * 0.008;
    const double along = 0.30 + (double)((seed >> 16) % 7) * 0.03;
    const double cx = width / 2.0, cy = height / 2.0, r = hypot(width, height) / 2;
    cairo_pattern_t *sheen = cairo_pattern_create_linear(cx - cos(angle) * r, cy + sin(angle) * r,
                                                         cx + cos(angle) * r, cy - sin(angle) * r);
    cairo_pattern_add_color_stop_rgba(sheen, 0, 1, 1, 1, 0);
    cairo_pattern_add_color_stop_rgba(sheen, along - 0.12, 1, 1, 1, 0);
    cairo_pattern_add_color_stop_rgba(sheen, along, 1, 1, 1, strength);
    cairo_pattern_add_color_stop_rgba(sheen, along + 0.2, 1, 1, 1, strength * 0.25);
    cairo_pattern_add_color_stop_rgba(sheen, along + 0.34, 1, 1, 1, 0);
    cairo_pattern_add_color_stop_rgba(sheen, 1, 1, 1, 1, 0);
    cairo_set_source(cr, sheen);
    cairo_paint(cr);
    cairo_pattern_destroy(sheen);
    /* Edges a hair darker, as a wrapped box turns away at its rim. */
    cairo_set_line_width(cr, 1);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.16);
    cairo_rectangle(cr, 0.5, 0.5, width - 1, height - 1);
    cairo_stroke(cr);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.06);
    cairo_rectangle(cr, 1.5, 1.5, width - 3, height - 3);
    cairo_stroke(cr);
}
static void oe_art_sheen_seed(GtkWidget *stack, const char *identifier) {
    g_object_set_data(G_OBJECT(stack), "oe-sheen-seed", GUINT_TO_POINTER(identifier ? g_str_hash(identifier) : 0));
    GtkWidget *sheen = g_object_get_data(G_OBJECT(stack), "oe-sheen");
    if (sheen) gtk_widget_queue_draw(sheen);
}

static GtkWidget *oe_artwork_stack_new(
    int width,
    int height,
    GtkWidget **picture_out
) {
    GtkWidget *stack = gtk_stack_new();
    GtkWidget *placeholder = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *system = gtk_label_new(NULL);
    GtkWidget *initial = gtk_label_new("•");
    GtkWidget *mark = luma_ui_icon_new("gamepad-2");
    GtkWidget *picture = gtk_picture_new();

    gtk_widget_add_css_class(stack, "game-art");
    gtk_widget_add_css_class(placeholder, "game-art-placeholder");
    gtk_widget_add_css_class(system, "game-art-placeholder-system");
    gtk_widget_add_css_class(initial, "game-art-placeholder-initial");
    gtk_widget_add_css_class(mark, "game-art-placeholder-mark");
    gtk_image_set_pixel_size(GTK_IMAGE(mark), width > 80 ? 48 : 24);
    gtk_widget_set_tooltip_text(placeholder, "No cover art yet");
    gtk_widget_set_visible(initial, FALSE);
    gtk_widget_set_hexpand(placeholder, TRUE);
    gtk_widget_set_vexpand(placeholder, TRUE);
    gtk_widget_set_halign(system, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(initial, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(mark, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(mark, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand(mark, TRUE);
    gtk_widget_set_vexpand(initial, TRUE);
    gtk_widget_set_valign(initial, GTK_ALIGN_CENTER);
    gtk_label_set_ellipsize(GTK_LABEL(system), PANGO_ELLIPSIZE_END);
    gtk_label_set_wrap(GTK_LABEL(system), TRUE);
    gtk_label_set_lines(GTK_LABEL(system), 2);
    gtk_label_set_justify(GTK_LABEL(system), GTK_JUSTIFY_CENTER);
    gtk_label_set_max_width_chars(GTK_LABEL(system), 1);
    gtk_box_append(GTK_BOX(placeholder), mark);
    gtk_box_append(GTK_BOX(placeholder), system);
    gtk_box_append(GTK_BOX(placeholder), initial);
    gtk_picture_set_can_shrink(GTK_PICTURE(picture), TRUE);
    gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_CONTAIN);
    gtk_widget_set_valign(picture, GTK_ALIGN_FILL);
    gtk_widget_set_valign(placeholder, GTK_ALIGN_FILL);
    gtk_widget_set_size_request(stack, width, height);
    /* The stack sizes itself from the box (oe_artwork_stack_layout); the loader must
     * never pin the picture to the size it was decoded at, or shrinking crops it. */
    g_object_set_data(G_OBJECT(stack), "oe-artwork-fixed-geometry", GINT_TO_POINTER(1));
    gtk_widget_set_overflow(stack, GTK_OVERFLOW_HIDDEN);
    gtk_widget_set_hexpand(stack,FALSE);
    gtk_widget_set_vexpand(stack,FALSE);
    gtk_widget_set_halign(stack,GTK_ALIGN_START);
    gtk_widget_set_valign(stack,GTK_ALIGN_START);
    gtk_stack_set_hhomogeneous(GTK_STACK(stack),FALSE);
    gtk_stack_set_vhomogeneous(GTK_STACK(stack),FALSE);
    GtkWidget *placeholder_page=gtk_overlay_new(),*picture_page=gtk_overlay_new();
    GtkWidget *placeholder_size=gtk_drawing_area_new(),*picture_size=gtk_drawing_area_new();
    gtk_overlay_set_child(GTK_OVERLAY(placeholder_page),placeholder_size);
    gtk_overlay_set_child(GTK_OVERLAY(picture_page),picture_size);
    gtk_overlay_add_overlay(GTK_OVERLAY(placeholder_page),placeholder);
    gtk_overlay_add_overlay(GTK_OVERLAY(picture_page),picture);
    /* The shrink-wrap: a faint sheen and a hair of edge shade over the cover. */
    GtkWidget *sheen=gtk_drawing_area_new();
    gtk_widget_add_css_class(sheen,"game-art-sheen");
    gtk_widget_set_can_target(sheen,FALSE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(sheen),oe_art_sheen_draw,stack,NULL);
    gtk_overlay_add_overlay(GTK_OVERLAY(picture_page),sheen);
    gtk_overlay_set_clip_overlay(GTK_OVERLAY(picture_page),sheen,TRUE);
    g_object_set_data(G_OBJECT(stack),"oe-sheen",sheen);
    gtk_overlay_set_measure_overlay(GTK_OVERLAY(placeholder_page),placeholder,FALSE);
    gtk_overlay_set_measure_overlay(GTK_OVERLAY(picture_page),picture,FALSE);
    gtk_overlay_set_clip_overlay(GTK_OVERLAY(placeholder_page),placeholder,TRUE);
    gtk_overlay_set_clip_overlay(GTK_OVERLAY(picture_page),picture,TRUE);
    g_object_set_data(G_OBJECT(stack),"oe-placeholder-size",placeholder_size);
    g_object_set_data(G_OBJECT(stack),"oe-picture-size",picture_size);
    gtk_stack_add_named(GTK_STACK(stack),placeholder_page,"placeholder");
    gtk_stack_add_named(GTK_STACK(stack),picture_page,"artwork");
    gtk_stack_set_visible_child_name(GTK_STACK(stack), "placeholder");

    g_object_set_data(G_OBJECT(stack), "oe-picture", picture);
    g_object_set_data(G_OBJECT(stack),"oe-placeholder-widget",placeholder);
    g_object_set_data(G_OBJECT(stack),"oe-placeholder-mark",mark);
    g_object_set_data(G_OBJECT(stack), "oe-placeholder-system", system);
    g_object_set_data(G_OBJECT(stack), "oe-placeholder-initial", initial);
    luma_ui_apply_type(system, "caption");
    luma_ui_apply_type(initial, "title-1");
    g_signal_connect(stack, "map", G_CALLBACK(oe_artwork_stack_mapped), NULL);
    g_signal_connect(stack, "notify::scale-factor", G_CALLBACK(oe_artwork_stack_scale), NULL);
    g_signal_connect_object(picture,"notify::paintable",G_CALLBACK(oe_artwork_picture_changed),stack,0);
    oe_artwork_stack_layout(stack,width);
    *picture_out = picture;
    return stack;
}

static void oe_artwork_stack_bind(
    GtkWidget *stack,
    const char *path,
    const char *title,
    const char *system_name
) {
    GtkPicture *picture = g_object_get_data(G_OBJECT(stack), "oe-picture");
    int width = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(stack), "oe-budget"));
    const char *previous = g_object_get_data(G_OBJECT(stack), "oe-artwork-path");
    if (g_strcmp0(previous, path) != 0 || path == NULL || path[0] == '\0') {
        oe_artwork_cancel(stack);
        gtk_picture_set_paintable(picture, NULL);
        gtk_stack_set_visible_child_name(GTK_STACK(stack), "placeholder");
    }
    char *copy = path != NULL && path[0] != '\0' ? g_strdup(path) : NULL;
    g_object_set_data_full(G_OBJECT(stack), "oe-artwork-path", copy, g_free);
    GtkLabel *system = g_object_get_data(G_OBJECT(stack), "oe-placeholder-system");
    GtkLabel *initial = g_object_get_data(G_OBJECT(stack), "oe-placeholder-initial");
    char *first = title != NULL && title[0] != '\0' ? g_utf8_substring(title, 0, 1) : g_strdup("•");
    char *system_text = g_strdup(system_name != NULL ? system_name : "Game");
    gtk_label_set_text(initial, first);
    gtk_label_set_text(system, system_text);
    g_free(first);
    g_free(system_text);
    oe_artwork_stack_apply_width(stack, width > 0 ? width : 132);
}

/* Cover Flow's caption: the game's name, then its system and rating. */
static void oe_linux_ui_update_flow_stage(OELinuxUI *ui, guint position) {
    if (ui->flow_view == NULL) return;
    if (position == GTK_INVALID_LIST_POSITION && ui->games->len > 0) position = 0;
    OEGameCopy *selected = position == GTK_INVALID_LIST_POSITION ? NULL : oe_game_at(ui, position);
    GString *detail = g_string_new(selected && selected->system_name ? selected->system_name : NULL);
    if (selected != NULL && selected->rating > 0) {
        if (detail->len) g_string_append(detail, " · ");
        for (guint index = 0; index < 5; index++) g_string_append(detail, index < selected->rating ? "★" : "☆");
    }
    oe_cover_flow_set_caption(OE_COVER_FLOW(ui->flow_view), selected ? selected->title : NULL, detail->str);
    g_string_free(detail, TRUE);
}





static void oe_linux_ui_game_remove_response(
    AdwAlertDialog *dialog,
    const char *response,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    if (g_strcmp0(response, "remove") != 0 ||
        ui->callbacks.game_action_requested == NULL) {
        return;
    }
    const char *identifier = g_object_get_data(G_OBJECT(dialog), "oe-game-id");
    ui->callbacks.game_action_requested(
        ui->callbacks.context,
        identifier,
        OE_LINUX_UI_GAME_REMOVE_FROM_LIBRARY,
        0
    );
}

static void oe_linux_ui_dispatch_game_action(
    OELinuxUI *ui,
    const char *identifier,
    OELinuxUIGameActionKind action,
    guint value
) {
    if (identifier == NULL) return;
    if (action == OE_LINUX_UI_GAME_REMOVE_FROM_LIBRARY) {
        AdwAlertDialog *dialog = ADW_ALERT_DIALOG(adw_alert_dialog_new(
            "Remove from Library?",
            "The game will be removed from OpenLator. Its ROM file will remain on disk."
        ));
        adw_alert_dialog_add_responses(
            dialog, "cancel", "Cancel", "remove", "Remove", NULL
        );
        adw_alert_dialog_set_close_response(dialog, "cancel");
        adw_alert_dialog_set_response_appearance(
            dialog, "remove", ADW_RESPONSE_DESTRUCTIVE
        );
        g_object_set_data_full(
            G_OBJECT(dialog), "oe-game-id", g_strdup(identifier), g_free
        );
        g_signal_connect(
            dialog, "response", G_CALLBACK(oe_linux_ui_game_remove_response), ui
        );
        adw_dialog_present(ADW_DIALOG(dialog), GTK_WIDGET(ui->window));
    } else if (ui->callbacks.game_action_requested != NULL) {
        ui->callbacks.game_action_requested(
            ui->callbacks.context, identifier, action, value
        );
    }
}

static void oe_linux_ui_action_game(
    GSimpleAction *action,
    GVariant *parameter,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    const char *identifier = NULL;
    guint32 kind = 0;
    guint32 value = 0;
    (void)action;
    if (parameter == NULL) return;
    g_variant_get(parameter, "(&suu)", &identifier, &kind, &value);
    oe_linux_ui_dispatch_game_action(
        ui, identifier, (OELinuxUIGameActionKind)kind, value
    );
}

static OEGameCopy *oe_linux_ui_game_with_identifier(
    OELinuxUI *ui,
    const char *identifier
) {
    for (guint index = 0; index < ui->games->len; index++) {
        OEGameCopy *game = oe_game_at(ui, index);
        if (game != NULL && g_strcmp0(game->identifier, identifier) == 0)
            return game;
    }
    return NULL;
}

static void oe_linux_ui_action_game_details(
    GSimpleAction *action,
    GVariant *parameter,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)action;
    if (parameter == NULL) return;
    const char *identifier = g_variant_get_string(parameter, NULL);
    OEGameCopy *game = oe_linux_ui_game_with_identifier(ui, identifier);
    if (game == NULL) return;
    char *detail = g_strdup_printf(
        "%s\nRating: %u of 5\nLast played: %s%s",
        game->system_name,
        game->rating,
        game->last_played != NULL ? game->last_played : "Never",
        game->favorite ? "\nFavorite" : ""
    );
    AdwAlertDialog *dialog = ADW_ALERT_DIALOG(adw_alert_dialog_new(game->title, detail));
    adw_alert_dialog_add_response(dialog, "close", "Close");
    adw_alert_dialog_set_close_response(dialog, "close");
    g_free(detail);
    adw_dialog_present(ADW_DIALOG(dialog), GTK_WIDGET(ui->window));
}

static gboolean oe_linux_ui_context_release(gpointer popover) {
    if (gtk_widget_get_parent(popover) != NULL) gtk_widget_unparent(popover);
    g_object_unref(popover);
    return G_SOURCE_REMOVE;
}
/* GTK runs a menu item's action after the menu closes; unparenting on "closed" cut
 * the item off from the window's actions, so Remove from Library (and every other
 * item) silently did nothing. Release it once the activation has run. */
static void oe_linux_ui_context_closed(GtkPopover *popover, gpointer user_data) {
    (void)user_data;
    g_idle_add(oe_linux_ui_context_release, g_object_ref(popover));
}

static void oe_linux_ui_game_menu(OELinuxUI *ui, GtkWidget *widget, guint position, double x, double y) {
    OEGameCopy *game = oe_game_at(ui, position);
    if (game == NULL) return;
    if (ui->grid_selection != NULL && oe_selection_count(ui->grid_selection) > 1 &&
        gtk_selection_model_is_selected(ui->grid_selection, position)) {
        /* Right-click inside a multi-selection acts on the whole selection. */
        GMenu *several = g_menu_new();
        char *label = g_strdup_printf("Remove %u Games from Library…", oe_selection_count(ui->grid_selection));
        g_menu_append(several, label, "app.openemu-remove-selected");
        g_free(label);
        GtkWidget *popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(several));
        g_object_unref(several);
        gtk_widget_set_parent(popover, widget);
        g_signal_connect(popover, "closed", G_CALLBACK(oe_linux_ui_context_closed), NULL);
        gtk_popover_set_pointing_to(GTK_POPOVER(popover), &(GdkRectangle){(int)x, (int)y, 1, 1});
        gtk_popover_popup(GTK_POPOVER(popover));
        return;
    }
    GMenu *menu = g_menu_new();
    GMenu *primary = g_menu_new();
    GMenu *metadata = g_menu_new();
    GMenu *rating = g_menu_new();
    GMenu *danger = g_menu_new();
    GMenuItem *item = g_menu_item_new("Play Game", NULL);
    g_menu_item_set_action_and_target_value(
        item, "app.openemu-game-action",
        g_variant_new("(suu)", game->identifier, OE_LINUX_UI_GAME_PLAY, 0)
    );
    g_menu_append_item(primary, item);
    g_object_unref(item);
    item = g_menu_item_new(
        game->favorite ? "Remove from Favorites" : "Add to Favorites", NULL
    );
    g_menu_item_set_action_and_target_value(
        item, "app.openemu-game-action",
        g_variant_new("(suu)", game->identifier, OE_LINUX_UI_GAME_TOGGLE_FAVORITE, 0)
    );
    g_menu_append_item(primary, item);
    g_object_unref(item);
    item = g_menu_item_new("Details", NULL);
    g_menu_item_set_action_and_target_value(
        item, "app.openemu-game-details", g_variant_new_string(game->identifier)
    );
    g_menu_append_item(primary, item);
    g_object_unref(item);
    item = g_menu_item_new("Download Cover Art", NULL);
    g_menu_item_set_action_and_target_value(
        item, "app.openemu-game-action",
        g_variant_new("(suu)", game->identifier, OE_LINUX_UI_GAME_DOWNLOAD_ARTWORK, 0)
    );
    g_menu_append_item(metadata, item);
    g_object_unref(item);
    for (guint value = 0; value <= 5; value++) {
        char label[24];
        if (value == 0)
            g_strlcpy(label, "No Rating", sizeof(label));
        else
            g_snprintf(label, sizeof(label), "%u Star%s",
                       value, value == 1 ? "" : "s");
        item = g_menu_item_new(label, NULL);
        g_menu_item_set_action_and_target_value(
            item, "app.openemu-game-action",
            g_variant_new("(suu)", game->identifier, OE_LINUX_UI_GAME_SET_RATING, value)
        );
        g_menu_append_item(rating, item);
        g_object_unref(item);
    }
    item = g_menu_item_new_submenu("Rating", G_MENU_MODEL(rating));
    g_menu_append_item(metadata, item);
    g_object_unref(item);
    item = g_menu_item_new("Remove from Library…", NULL);
    g_menu_item_set_action_and_target_value(
        item, "app.openemu-game-action",
        g_variant_new("(suu)", game->identifier, OE_LINUX_UI_GAME_REMOVE_FROM_LIBRARY, 0)
    );
    g_menu_append_item(danger, item);
    g_object_unref(item);
    g_menu_append_section(menu, NULL, G_MENU_MODEL(primary));
    g_menu_append_section(menu, NULL, G_MENU_MODEL(metadata));
    g_menu_append_section(menu, NULL, G_MENU_MODEL(danger));
    if (luma_ui_get_tier(widget) == LUMA_TIER_PHONE) {
        luma_menu_drawer_present_model(widget, G_MENU_MODEL(menu), game->title);
        g_object_unref(primary);
        g_object_unref(metadata);
        g_object_unref(rating);
        g_object_unref(danger);
        g_object_unref(menu);
        return;
    }
    GtkWidget *popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
    g_object_unref(primary);
    g_object_unref(metadata);
    g_object_unref(rating);
    g_object_unref(danger);
    g_object_unref(menu);
    gtk_widget_set_parent(popover, widget);
    g_signal_connect(
        popover, "closed", G_CALLBACK(oe_linux_ui_context_closed), NULL
    );
    GdkRectangle point = {(int)x, (int)y, 1, 1};
    gtk_popover_set_pointing_to(GTK_POPOVER(popover), &point);
    gtk_popover_popup(GTK_POPOVER(popover));
}

static void oe_linux_ui_context_pressed(GtkGestureClick *gesture, gint count, double x, double y, gpointer data) {
    if (count != 1) return;
    GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
    GtkListItem *item = g_object_get_data(G_OBJECT(widget), "oe-list-item");
    guint section_position = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(widget), "oe-position"));
    if (item != NULL) oe_linux_ui_game_menu(data, widget, gtk_list_item_get_position(item), x, y);
    else if (section_position > 0) oe_linux_ui_game_menu(data, widget, section_position - 1, x, y);
}

static void oe_linux_ui_context_long_pressed(GtkGestureLongPress *gesture, double x, double y, gpointer data) {
    GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
    GtkListItem *item = g_object_get_data(G_OBJECT(widget), "oe-list-item");
    guint section_position = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(widget), "oe-position"));
    if (item == NULL && section_position == 0) return;
    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
    oe_linux_ui_game_menu(data, widget, item != NULL ? gtk_list_item_get_position(item) : section_position - 1, x, y);
}

static gboolean oe_linux_ui_context_key(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType modifiers, gpointer data) {
    (void)code;
    if (key != GDK_KEY_Menu && !(key == GDK_KEY_F10 && (modifiers & GDK_SHIFT_MASK))) return FALSE;
    OELinuxUI *ui = data;
    GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
    guint selected = oe_selection_primary(ui, ui->grid_selection);
    if (selected == GTK_INVALID_LIST_POSITION) return FALSE;
    oe_linux_ui_game_menu(ui, widget, selected, gtk_widget_get_width(widget)/2.0, 0);
    return TRUE;
}

static void oe_linux_ui_add_long_press(GtkWidget *widget, OELinuxUI *ui) {
    GtkGesture *gesture = gtk_gesture_long_press_new();
    gtk_gesture_single_set_touch_only(GTK_GESTURE_SINGLE(gesture), TRUE);
    g_signal_connect(gesture, "pressed", G_CALLBACK(oe_linux_ui_context_long_pressed), ui);
    gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(gesture));
}

static GtkWidget *oe_game_card_new(OELinuxUI *ui) {
    GtkWidget *cell = gtk_box_new(GTK_ORIENTATION_VERTICAL, 7);
    GtkWidget *picture;
    GtkWidget *artwork = oe_artwork_stack_new(
        ui->grid_item_width,
        (ui->grid_item_width * 7) / 5,
        &picture
    );
    GtkWidget *title = gtk_label_new(NULL);
    GtkWidget *rating = gtk_label_new(NULL);

    gtk_widget_add_css_class(cell, "game-card");
    g_object_set_data(G_OBJECT(cell), "oe-ui", ui);
    GtkGesture *context = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(context), GDK_BUTTON_SECONDARY);
    g_signal_connect(context, "pressed", G_CALLBACK(oe_linux_ui_context_pressed), ui);
    gtk_widget_add_controller(cell, GTK_EVENT_CONTROLLER(context));
    oe_linux_ui_add_long_press(cell, ui);
    gtk_widget_set_size_request(cell, ui->grid_item_width, -1);
    gtk_widget_set_halign(cell, GTK_ALIGN_START);
    gtk_widget_set_valign(cell, GTK_ALIGN_END);
    gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_END);
    /* Ellipsize within the artwork allocation; text must not set card width. */
    gtk_label_set_max_width_chars(GTK_LABEL(title), 1);
    luma_ui_apply_type(title, "body");
    gtk_label_set_xalign(GTK_LABEL(title), 0.5f);
    gtk_widget_set_halign(title, GTK_ALIGN_FILL);
    luma_ui_apply_type(rating, "caption");
    gtk_widget_set_halign(rating, GTK_ALIGN_CENTER);
    /* A well as wide as the column and as tall as its own box: no empty band over a
     * wide (SNES, N64) cover. Cells stand on their grid row's floor (see bind), so
     * titles still share a line. */
    GtkWidget *well = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(well, "game-art-well");
    gtk_widget_set_size_request(well, ui->grid_item_width, -1);
    gtk_widget_set_halign(artwork, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(artwork, GTK_ALIGN_END);
    gtk_widget_set_vexpand(artwork, TRUE);
    gtk_box_append(GTK_BOX(well), artwork);
    gtk_box_append(GTK_BOX(cell), well);
    gtk_box_append(GTK_BOX(cell), title);
    gtk_box_append(GTK_BOX(cell), rating);

    g_object_set_data(G_OBJECT(cell), "oe-art-well", well);
    g_object_set_data(G_OBJECT(cell), "oe-artwork-stack", artwork);
    g_object_set_data(G_OBJECT(cell), "oe-title", title);
    g_object_set_data(G_OBJECT(cell), "oe-rating", rating);
    return cell;
}
static void oe_game_card_fill(GtkWidget *cell, OEGameCopy *game) {
    GtkWidget *artwork = g_object_get_data(G_OBJECT(cell), "oe-artwork-stack");
    GtkLabel *title = GTK_LABEL(g_object_get_data(G_OBJECT(cell), "oe-title"));
    GtkWidget *rating = g_object_get_data(G_OBJECT(cell), "oe-rating");
    oe_artwork_stack_bind(artwork, game->artwork_path, game->title, game->system_name);
    gtk_label_set_text(title, game->title);
    gtk_widget_set_tooltip_text(GTK_WIDGET(title), game->title);
    GString *stars = g_string_new(NULL);
    for (guint index = 0; index < game->rating; index++) g_string_append(stars, "★");
    for (guint index = game->rating; index < 5; index++) g_string_append(stars, "☆");
    gtk_label_set_text(GTK_LABEL(rating), stars->str);
    /* No empty line under a title: with no game rated, cards end at their titles; once
     * any is, every card shows its stars (outlined, dimmed, when unrated) so a row's
     * titles still share a line. */
    OELinuxUI *ui = g_object_get_data(G_OBJECT(cell), "oe-ui");
    gtk_widget_set_visible(rating, ui != NULL && ui->any_rated);
    gtk_widget_set_opacity(rating, game->rating > 0 ? 1 : 0.45);
    gtk_accessible_update_property(GTK_ACCESSIBLE(cell), GTK_ACCESSIBLE_PROPERTY_LABEL, game->title, -1);
    oe_art_sheen_seed(artwork, game->identifier);
    g_string_free(stars, TRUE);
}

static guint oe_card_position(GtkWidget *card) {
    return GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(card), "oe-position"));
}
/* Section selections feed the one shared selection model, so the bar, removal and
 * the context menu treat All Games like the grid. A plain click starts afresh;
 * Ctrl or Shift extends across consoles. */
static void oe_sections_selection_changed(GtkFlowBox *changed, gpointer data) {
    OELinuxUI *ui = data;
    if (ui->syncing_sections || ui->grid_selection == NULL || ui->sections_box == NULL) return;
    GdkDevice *keyboard = gdk_seat_get_keyboard(gdk_display_get_default_seat(gtk_widget_get_display(GTK_WIDGET(changed))));
    const gboolean extend = keyboard != NULL &&
        (gdk_device_get_modifier_state(keyboard) & (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) != 0;
    GtkBitset *set = gtk_bitset_new_empty();
    ui->syncing_sections = TRUE;
    for (GtkWidget *box = gtk_widget_get_first_child(ui->sections_box); box != NULL; box = gtk_widget_get_next_sibling(box)) {
        if (!GTK_IS_FLOW_BOX(box)) continue;
        if (!extend && box != GTK_WIDGET(changed)) {gtk_flow_box_unselect_all(GTK_FLOW_BOX(box)); continue;}
        GList *chosen = gtk_flow_box_get_selected_children(GTK_FLOW_BOX(box));
        for (GList *i = chosen; i != NULL; i = i->next) {
            guint position = oe_card_position(gtk_flow_box_child_get_child(i->data));
            if (position > 0) gtk_bitset_add(set, position - 1);
        }
        g_list_free(chosen);
    }
    GtkBitset *mask = gtk_bitset_new_range(0, g_list_model_get_n_items(G_LIST_MODEL(ui->grid_selection)));
    gtk_selection_model_set_selection(ui->grid_selection, set, mask);
    gtk_bitset_unref(mask);
    gtk_bitset_unref(set);
    ui->syncing_sections = FALSE;
}
static void oe_sections_follow_selection(OELinuxUI *ui) {
    if (ui->sections_box == NULL || ui->syncing_sections || ui->grid_selection == NULL) return;
    GtkBitset *set = gtk_selection_model_get_selection(ui->grid_selection);
    ui->syncing_sections = TRUE;
    for (GtkWidget *box = gtk_widget_get_first_child(ui->sections_box); box != NULL; box = gtk_widget_get_next_sibling(box)) {
        if (!GTK_IS_FLOW_BOX(box)) continue;
        for (GtkWidget *child = gtk_widget_get_first_child(box); child != NULL; child = gtk_widget_get_next_sibling(child)) {
            if (!GTK_IS_FLOW_BOX_CHILD(child)) continue;
            guint position = oe_card_position(gtk_flow_box_child_get_child(GTK_FLOW_BOX_CHILD(child)));
            const gboolean want = position > 0 && gtk_bitset_contains(set, position - 1);
            if (want != gtk_flow_box_child_is_selected(GTK_FLOW_BOX_CHILD(child))) {
                if (want) gtk_flow_box_select_child(GTK_FLOW_BOX(box), GTK_FLOW_BOX_CHILD(child));
                else gtk_flow_box_unselect_child(GTK_FLOW_BOX(box), GTK_FLOW_BOX_CHILD(child));
            }
        }
    }
    ui->syncing_sections = FALSE;
    gtk_bitset_unref(set);
}
static void oe_sections_activated(GtkFlowBox *box, GtkFlowBoxChild *child, gpointer data) {
    (void)box;
    guint position = oe_card_position(gtk_flow_box_child_get_child(child));
    if (position > 0) oe_linux_ui_game_activated_at(data, position - 1);
}
static int oe_compare_names(gconstpointer left, gconstpointer right) {
    return g_utf8_collate(*(const char *const *)left, *(const char *const *)right);
}
/* All Games, one titled section per console (Photos' day sections), in name order. */
static void oe_linux_ui_rebuild_sections(OELinuxUI *ui) {
    if (ui->sections_box == NULL) return;
    ui->sections_dirty = FALSE;
    for (GtkWidget *child = gtk_widget_get_first_child(ui->sections_box); child != NULL; ) {
        GtkWidget *next = gtk_widget_get_next_sibling(child);
        gtk_box_remove(GTK_BOX(ui->sections_box), child);
        child = next;
    }
    GHashTable *groups = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, (GDestroyNotify)g_array_unref);
    GPtrArray *names = g_ptr_array_new();
    for (guint i = 0; i < ui->games->len; i++) {
        OEGameCopy *game = oe_game_at(ui, i);
        const char *name = game->system_name != NULL && game->system_name[0] ? game->system_name : "Other";
        GArray *positions = g_hash_table_lookup(groups, name);
        if (positions == NULL) {
            positions = g_array_new(FALSE, FALSE, sizeof(guint));
            g_hash_table_insert(groups, (gpointer)name, positions);
            g_ptr_array_add(names, (gpointer)name);
        }
        g_array_append_val(positions, i);
    }
    g_ptr_array_sort(names, oe_compare_names);
    for (guint n = 0; n < names->len; n++) {
        const char *name = g_ptr_array_index(names, n);
        GArray *positions = g_hash_table_lookup(groups, name);
        GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        GtkWidget *title = gtk_label_new(name), *meta = gtk_label_new(NULL);
        luma_ui_apply_type(title, "section-day");
        luma_ui_apply_type_full(meta, "body", TRUE);
        char count[32];
        g_snprintf(count, sizeof(count), positions->len == 1 ? "%u game" : "%u games", positions->len);
        gtk_label_set_text(GTK_LABEL(meta), count);
        gtk_label_set_xalign(GTK_LABEL(title), 0);
        gtk_widget_set_valign(meta, GTK_ALIGN_BASELINE_FILL);
        gtk_widget_set_valign(title, GTK_ALIGN_BASELINE_FILL);
        gtk_box_append(GTK_BOX(header), title);
        gtk_box_append(GTK_BOX(header), meta);
        gtk_widget_add_css_class(header, "game-section-header");
        gtk_widget_set_margin_top(header, n == 0 ? 4 : 28);
        gtk_widget_set_margin_bottom(header, 10);
        GtkWidget *flow = gtk_flow_box_new();
        gtk_widget_add_css_class(flow, "game-sections-grid");
        gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_MULTIPLE);
        gtk_flow_box_set_activate_on_single_click(GTK_FLOW_BOX(flow), oe_single_tap(ui));
        gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(flow), FALSE);
        gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(flow), 1);
        gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(flow), 40);
        gtk_widget_set_valign(flow, GTK_ALIGN_START);
        for (guint i = 0; i < positions->len; i++) {
            guint position = g_array_index(positions, guint, i);
            GtkWidget *card = oe_game_card_new(ui);
            g_object_set_data(G_OBJECT(card), "oe-position", GUINT_TO_POINTER(position + 1));
            oe_game_card_fill(card, oe_game_at(ui, position));
            gtk_flow_box_append(GTK_FLOW_BOX(flow), card);
            /* Slots keep the card's width so covers sit at the grid's spacing. */
            gtk_widget_set_halign(gtk_widget_get_parent(card), GTK_ALIGN_START);
        }
        g_signal_connect(flow, "selected-children-changed", G_CALLBACK(oe_sections_selection_changed), ui);
        g_signal_connect(flow, "child-activated", G_CALLBACK(oe_sections_activated), ui);
        gtk_box_append(GTK_BOX(ui->sections_box), header);
        gtk_box_append(GTK_BOX(ui->sections_box), flow);
    }
    g_ptr_array_free(names, TRUE);
    g_hash_table_destroy(groups);
    oe_sections_follow_selection(ui);
}
static void oe_linux_ui_apply_view(OELinuxUI *ui) {
    if (ui->view_stack == NULL || ui->view_modes == NULL) return;
    const char *key = luma_mode_switch_get_current(ui->view_modes);
    const gboolean grouped = ui->sections_box != NULL && g_strcmp0(key, "grid") == 0 &&
        ui->library_selection_kind == OE_LINUX_UI_LIBRARY_ALL_GAMES;
    if (grouped && ui->sections_dirty) oe_linux_ui_rebuild_sections(ui);
    gtk_stack_set_visible_child_name(ui->view_stack, grouped ? "sections" : key);
}

static void oe_grid_factory_setup(
    GtkSignalListItemFactory *factory,
    GtkListItem *list_item,
    gpointer user_data
) {
    (void)factory;
    GtkWidget *cell = oe_game_card_new(user_data);
    g_object_set_data(G_OBJECT(cell), "oe-list-item", list_item);
    g_object_set_data(G_OBJECT(list_item), "oe-artwork-stack", g_object_get_data(G_OBJECT(cell), "oe-artwork-stack"));
    g_object_set_data(G_OBJECT(list_item), "oe-title", g_object_get_data(G_OBJECT(cell), "oe-title"));
    g_object_set_data(G_OBJECT(list_item), "oe-rating", g_object_get_data(G_OBJECT(cell), "oe-rating"));
    gtk_list_item_set_child(list_item, cell);
}

static void oe_grid_factory_bind(
    GtkSignalListItemFactory *factory,
    GtkListItem *list_item,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)factory;
    OEGameCopy *game = oe_game_at(ui, gtk_list_item_get_position(list_item));
    if (game == NULL) {
        return;
    }
    GtkWidget *cell=gtk_list_item_get_child(list_item);
    GtkWidget *host=cell ? gtk_widget_get_parent(cell) : NULL;
    if(host) {gtk_widget_set_halign(host,GTK_ALIGN_START);gtk_widget_set_valign(host,GTK_ALIGN_END);}
    if (cell != NULL) oe_game_card_fill(cell, game);
}

static void oe_grid_factory_unbind(
    GtkSignalListItemFactory *factory,
    GtkListItem *list_item,
    gpointer user_data
) {
    (void)factory;
    (void)user_data;
    GtkWidget *artwork = g_object_get_data(G_OBJECT(list_item), "oe-artwork-stack");
    oe_artwork_stack_bind(artwork, NULL, NULL, NULL);
    gtk_label_set_text(
        GTK_LABEL(g_object_get_data(G_OBJECT(list_item), "oe-title")),
        ""
    );
    gtk_label_set_text(
        GTK_LABEL(g_object_get_data(G_OBJECT(list_item), "oe-rating")),
        ""
    );
}

static void oe_list_factory_setup(
    GtkSignalListItemFactory *factory,
    GtkListItem *list_item,
    gpointer user_data
) {
    (void)factory;
    OELinuxUI *ui = user_data;
    const int thumb = oe_linux_ui_list_thumbnail_size(ui->grid_item_width);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget *picture;
    GtkWidget *artwork = oe_artwork_stack_new(thumb, thumb, &picture);
    GtkWidget *title = gtk_label_new(NULL);
    GtkWidget *rating = gtk_label_new(NULL);
    GtkWidget *system = gtk_label_new(NULL);
    GtkWidget *last_played = gtk_label_new(NULL);

    gtk_widget_add_css_class(row, "game-list-row");
    g_object_set_data(G_OBJECT(row), "oe-list-item", list_item);
    GtkGesture *context = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(context), GDK_BUTTON_SECONDARY);
    g_signal_connect(context, "pressed", G_CALLBACK(oe_linux_ui_context_pressed), user_data);
    gtk_widget_add_controller(row, GTK_EVENT_CONTROLLER(context));
    oe_linux_ui_add_long_press(row, user_data);
    gtk_widget_set_hexpand(title, TRUE);
    gtk_widget_set_valign(title, GTK_ALIGN_CENTER);
    gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_END);
    luma_ui_apply_type(title, "row-title");

    gtk_label_set_xalign(GTK_LABEL(rating), 0.0f);
    luma_ui_apply_type(rating, "row-subtitle");
    gtk_widget_set_valign(rating, GTK_ALIGN_CENTER);

    gtk_label_set_xalign(GTK_LABEL(system), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(system), PANGO_ELLIPSIZE_END);
    luma_ui_apply_type(system, "row-subtitle");

    gtk_label_set_xalign(GTK_LABEL(last_played), 0.0f);
    luma_ui_apply_type(last_played, "row-subtitle");
    GtkWidget *well = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_size_request(well, thumb, thumb);
    g_object_set_data(G_OBJECT(row), "oe-art-well", well);
    g_object_set_data(G_OBJECT(row), "oe-artwork-stack", artwork);
    gtk_widget_set_valign(well, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(artwork, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(artwork, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand(artwork, TRUE);
    gtk_box_append(GTK_BOX(well), artwork);
    gtk_box_append(GTK_BOX(row), well);
    gtk_widget_set_hexpand(artwork,FALSE);
    GtkWidget *details = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_valign(details, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(details, TRUE);
    gtk_box_append(GTK_BOX(details), title);
    gtk_box_append(GTK_BOX(details), system);
    gtk_box_append(GTK_BOX(details), last_played);
    gtk_label_set_ellipsize(GTK_LABEL(last_played), PANGO_ELLIPSIZE_END);
    gtk_box_append(GTK_BOX(row), details);
    gtk_box_append(GTK_BOX(row), rating);

    g_object_set_data(G_OBJECT(list_item), "oe-artwork-stack", artwork);
    g_object_set_data(G_OBJECT(list_item), "oe-title", title);
    g_object_set_data(G_OBJECT(list_item), "oe-rating", rating);
    g_object_set_data(G_OBJECT(list_item), "oe-system", system);
    g_object_set_data(G_OBJECT(list_item), "oe-last-played", last_played);
    gtk_list_item_set_child(list_item, row);
}

static void oe_list_factory_bind(
    GtkSignalListItemFactory *factory,
    GtkListItem *list_item,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)factory;
    OEGameCopy *game = oe_game_at(ui, gtk_list_item_get_position(list_item));
    if (game == NULL) {
        return;
    }
    oe_artwork_stack_bind(
        g_object_get_data(G_OBJECT(list_item), "oe-artwork-stack"),
        game->artwork_path,
        game->title,
        game->system_name
    );
    gtk_label_set_text(
        GTK_LABEL(g_object_get_data(G_OBJECT(list_item), "oe-title")),
        game->title
    );
    gtk_label_set_text(
        GTK_LABEL(g_object_get_data(G_OBJECT(list_item), "oe-system")),
        game->system_name
    );
    GString *stars = g_string_new(NULL);
    for (guint index = 0; index < game->rating; index++) g_string_append(stars, "★");
    for (guint index = game->rating; index < 5; index++) g_string_append(stars, "☆");
    gtk_label_set_text(
        GTK_LABEL(g_object_get_data(G_OBJECT(list_item), "oe-rating")),
        stars->str
    );
    gtk_widget_set_visible(g_object_get_data(G_OBJECT(list_item),"oe-rating"),game->rating>0);
    gtk_widget_set_visible(g_object_get_data(G_OBJECT(list_item),"oe-last-played"),
        game->last_played && game->last_played[0] && g_strcmp0(game->last_played,"Never")!=0);
    g_string_free(stars, TRUE);
    gtk_label_set_text(
        GTK_LABEL(g_object_get_data(G_OBJECT(list_item), "oe-last-played")),
        game->last_played != NULL ? game->last_played : "Never"
    );
}

static void oe_list_factory_unbind(
    GtkSignalListItemFactory *factory,
    GtkListItem *list_item,
    gpointer user_data
) {
    (void)factory;
    (void)user_data;
    oe_artwork_stack_bind(
        g_object_get_data(G_OBJECT(list_item), "oe-artwork-stack"),
        NULL, NULL, NULL
    );
    gtk_label_set_text(
        GTK_LABEL(g_object_get_data(G_OBJECT(list_item), "oe-title")),
        ""
    );
    gtk_label_set_text(
        GTK_LABEL(g_object_get_data(G_OBJECT(list_item), "oe-system")),
        ""
    );
    gtk_label_set_text(
        GTK_LABEL(g_object_get_data(G_OBJECT(list_item), "oe-rating")),
        ""
    );
    gtk_label_set_text(
        GTK_LABEL(g_object_get_data(G_OBJECT(list_item), "oe-last-played")),
        ""
    );
}

static GtkWidget *oe_linux_ui_build_list_header(void) {
    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget *artwork_spacer = gtk_label_new("");
    GtkWidget *name = gtk_label_new("NAME");
    GtkWidget *rating = gtk_label_new("RATING");
    GtkWidget *system = gtk_label_new("SYSTEM");
    GtkWidget *last_played = gtk_label_new("LAST PLAYED");
    gtk_widget_add_css_class(header, "game-list-header");
    gtk_widget_set_size_request(artwork_spacer, 38, -1);
    gtk_widget_set_hexpand(name, TRUE);
    gtk_widget_set_halign(name, GTK_ALIGN_START);

    gtk_widget_set_halign(rating, GTK_ALIGN_START);

    gtk_widget_set_halign(system, GTK_ALIGN_START);

    gtk_widget_set_halign(last_played, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(header), artwork_spacer);
    gtk_box_append(GTK_BOX(header), name);
    gtk_box_append(GTK_BOX(header), rating);
    gtk_box_append(GTK_BOX(header), system);
    gtk_box_append(GTK_BOX(header), last_played);
    return header;
}

static GLuint oe_gl_compile_shader(
    GLenum type,
    const char *version,
    const char *source,
    char **error_out
) {
    GLuint shader = glCreateShader(type);
    GLint compiled = GL_FALSE;
    const char *sources[] = {version, source};
    glShaderSource(shader, 2, sources, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_TRUE) {
        return shader;
    }

    GLint log_length = 0;
    glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &log_length);
    if (log_length > 1) {
        char *log = g_malloc0((gsize)log_length + 1);
        glGetShaderInfoLog(shader, log_length, NULL, log);
        *error_out = g_strdup_printf("OpenGL shader compilation failed: %s", log);
        g_free(log);
    } else {
        *error_out = g_strdup("OpenGL shader compilation failed.");
    }
    glDeleteShader(shader);
    return 0;
}

static void oe_gl_area_fail(OELinuxUI *ui, GtkGLArea *area, const char *message) {
    GError *error = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, message);
    gtk_gl_area_set_error(area, error);
    g_error_free(error);
    oe_linux_ui_apply_error(ui, message);
}

static gboolean oe_gl_create_program(OELinuxUI *ui, GtkGLArea *area) {
    static const char *vertex_source =
        "in vec2 position;\n"
        "in vec2 textureCoordinate;\n"
        "out vec2 texturePosition;\n"
        "void main() {\n"
        "    texturePosition = textureCoordinate;\n"
        "    gl_Position = vec4(position, 0.0, 1.0);\n"
        "}\n";
    static const char *fragment_source =
        "in vec2 texturePosition;\n"
        "out vec4 fragmentColor;\n"
        "uniform sampler2D frameTexture;\n"
        "uniform int look;\n"
        "uniform vec2 source;\n"
        "void main() {\n"
        "    vec4 color = texture(frameTexture, texturePosition);\n"
        "    if (look == 2) {\n"
        "        float line = mod(floor(texturePosition.y * source.y * 2.0), 2.0);\n"
        "        color.rgb *= mix(1.0, 0.62, line);\n"
        "        color.rgb *= 1.0 - 0.55 * smoothstep(0.3, 0.75, length(texturePosition - vec2(0.5)));\n"
        "    } else if (look == 3) {\n"
        "        vec2 cell = fract(texturePosition * source);\n"
        "        color.rgb *= (cell.x < 0.2 || cell.y < 0.2) ? 0.72 : 1.0;\n"
        "    }\n"
        "    fragmentColor = color;\n"
        "}\n";
    static const GLfloat vertices[] = {
        -1.0f, -1.0f, 0.0f, 1.0f,
         1.0f, -1.0f, 1.0f, 1.0f,
        -1.0f,  1.0f, 0.0f, 0.0f,
         1.0f,  1.0f, 1.0f, 0.0f,
    };

    const char *version = gtk_gl_area_get_api(area) == GDK_GL_API_GLES
        ? "#version 300 es\nprecision highp float;\n"
        : "#version 130\n";
    char *error = NULL;
    GLuint vertex_shader = oe_gl_compile_shader(GL_VERTEX_SHADER, version, vertex_source, &error);
    if (vertex_shader == 0) {
        oe_gl_area_fail(ui, area, error);
        g_free(error);
        return FALSE;
    }
    GLuint fragment_shader = oe_gl_compile_shader(
        GL_FRAGMENT_SHADER,
        version,
        fragment_source,
        &error
    );
    if (fragment_shader == 0) {
        glDeleteShader(vertex_shader);
        oe_gl_area_fail(ui, area, error);
        g_free(error);
        return FALSE;
    }

    ui->gl_program = glCreateProgram();
    glAttachShader(ui->gl_program, vertex_shader);
    glAttachShader(ui->gl_program, fragment_shader);
    glBindAttribLocation(ui->gl_program, 0, "position");
    glBindAttribLocation(ui->gl_program, 1, "textureCoordinate");
    glLinkProgram(ui->gl_program);
    glDeleteShader(vertex_shader);
    glDeleteShader(fragment_shader);

    GLint linked = GL_FALSE;
    glGetProgramiv(ui->gl_program, GL_LINK_STATUS, &linked);
    if (linked != GL_TRUE) {
        GLint log_length = 0;
        glGetProgramiv(ui->gl_program, GL_INFO_LOG_LENGTH, &log_length);
        char *log = g_malloc0((gsize)(log_length > 0 ? log_length : 1) + 1);
        if (log_length > 0) {
            glGetProgramInfoLog(ui->gl_program, log_length, NULL, log);
        }
        error = g_strdup_printf(
            "OpenGL shader link failed%s%s",
            log[0] != '\0' ? ": " : ".",
            log
        );
        g_free(log);
        glDeleteProgram(ui->gl_program);
        ui->gl_program = 0;
        oe_gl_area_fail(ui, area, error);
        g_free(error);
        return FALSE;
    }

    glGenVertexArrays(1, &ui->gl_vertex_array);
    glBindVertexArray(ui->gl_vertex_array);
    glGenBuffers(1, &ui->gl_vertex_buffer);
    glBindBuffer(GL_ARRAY_BUFFER, ui->gl_vertex_buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(
        0,
        2,
        GL_FLOAT,
        GL_FALSE,
        4 * (GLsizei)sizeof(GLfloat),
        (const void *)0
    );
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(
        1,
        2,
        GL_FLOAT,
        GL_FALSE,
        4 * (GLsizei)sizeof(GLfloat),
        (const void *)(2 * sizeof(GLfloat))
    );

    glGenTextures(1, &ui->gl_texture);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, ui->gl_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glUseProgram(ui->gl_program);
    GLint texture_uniform = glGetUniformLocation(ui->gl_program, "frameTexture");
    if (texture_uniform >= 0) {
        glUniform1i(texture_uniform, 0);
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    return TRUE;
}

static void oe_gl_area_realized(GtkGLArea *area, gpointer user_data) {
    OELinuxUI *ui = user_data;
    gtk_gl_area_make_current(area);
    const GError *context_error = gtk_gl_area_get_error(area);
    if (context_error != NULL) {
        oe_linux_ui_apply_error(ui, context_error->message);
        return;
    }
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    oe_gl_create_program(ui, area);
}

static void oe_gl_area_unrealized(GtkGLArea *area, gpointer user_data) {
    OELinuxUI *ui = user_data;
    gtk_gl_area_make_current(area);
    if (gtk_gl_area_get_error(area) == NULL) {
        if (ui->gl_texture != 0) {
            glDeleteTextures(1, &ui->gl_texture);
        }
        if (ui->gl_vertex_buffer != 0) {
            glDeleteBuffers(1, &ui->gl_vertex_buffer);
        }
        if (ui->gl_vertex_array != 0) {
            glDeleteVertexArrays(1, &ui->gl_vertex_array);
        }
        if (ui->gl_program != 0) {
            glDeleteProgram(ui->gl_program);
        }
    }
    ui->gl_texture = 0;
    ui->gl_vertex_buffer = 0;
    ui->gl_vertex_array = 0;
    ui->gl_program = 0;
    ui->texture_has_frame = FALSE;
    ui->texture_width = 0;
    ui->texture_height = 0;
}

/* Windowed, the game island takes the picture's display aspect and centres in the
 * window body, so no band ever shows inside it; fullscreen and touch layouts fill,
 * letterboxed on black, because touch controls sit beside the picture. */
static gboolean oe_player_island_fits(OELinuxUI *ui) {
    return ui->player_window!=NULL && !ui->fullscreen_mobile && !ui->touch_mode &&
           !gtk_widget_has_css_class(GTK_WIDGET(ui->player_window),"openemu-fullscreen");
}

static void oe_player_fit_measure(GtkWidget *widget, GtkOrientation orientation, int for_size,
                                  int *minimum, int *natural, int *minimum_baseline,
                                  int *natural_baseline) {
    GtkWidget *child = gtk_widget_get_first_child(widget);
    (void)for_size;
    *minimum = *natural = 0;
    *minimum_baseline = *natural_baseline = -1;
    if (child != NULL) gtk_widget_measure(child, orientation, -1, minimum, natural, NULL, NULL);
}

static void oe_player_shape_changed(OELinuxUI *ui);

static void oe_player_fit_allocate(GtkWidget *widget, int width, int height, int baseline) {
    GtkWidget *child = gtk_widget_get_first_child(widget);
    OELinuxUI *ui = g_object_get_data(G_OBJECT(widget), "oe-ui");
    if (child == NULL) return;
    OEShapeRect place = {0, 0, width, height};
    if (ui != NULL && oe_player_island_fits(ui)) {
        int min_w = 0, min_h = 0;
        gtk_widget_measure(child, GTK_ORIENTATION_HORIZONTAL, -1, &min_w, NULL, NULL, NULL);
        gtk_widget_measure(child, GTK_ORIENTATION_VERTICAL, -1, &min_h, NULL, NULL, NULL);
        place = oe_shape_place(ui->texture_aspect, (OEShapeSize){width, height}, (OEShapeSize){min_w, min_h});
    }
    graphene_point_t offset = GRAPHENE_POINT_INIT(place.x, place.y);
    gtk_widget_allocate(child, place.width, place.height, baseline, gsk_transform_translate(NULL, &offset));
    if (ui != NULL) oe_player_shape_changed(ui);
}

/* A window the compositor sizes (maximised, tiled, fullscreen) keeps its size; the
 * game centres in it on the window's own background. */
static gboolean oe_player_window_floating(OELinuxUI *ui) {
    GtkWindow *window = GTK_WINDOW(ui->player_window);
    if (gtk_window_is_maximized(window) || gtk_window_is_fullscreen(window)) return FALSE;
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
    if (surface == NULL || !GDK_IS_TOPLEVEL(surface)) return FALSE;
    const GdkToplevelState fixed = GDK_TOPLEVEL_STATE_MAXIMIZED | GDK_TOPLEVEL_STATE_FULLSCREEN |
        GDK_TOPLEVEL_STATE_TILED | GDK_TOPLEVEL_STATE_TOP_TILED | GDK_TOPLEVEL_STATE_RIGHT_TILED |
        GDK_TOPLEVEL_STATE_BOTTOM_TILED | GDK_TOPLEVEL_STATE_LEFT_TILED;
    return (gdk_toplevel_get_state(GDK_TOPLEVEL(surface)) & fixed) == 0;
}

/* The player's chrome (window minus island), the screen it is on and its minimum. */
static gboolean oe_player_shape_frame(OELinuxUI *ui, OEShapeSize *now, OEShapeSize *chrome,
                                      OEShapeSize *screen, OEShapeSize *minimum) {
    GtkWidget *window = GTK_WIDGET(ui->player_window);
    GtkWidget *island = ui->player_fit != NULL ? gtk_widget_get_first_child(ui->player_fit) : NULL;
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
    if (island == NULL || surface == NULL || gtk_widget_get_width(island) <= 0) return FALSE;
    *now = (OEShapeSize){gtk_widget_get_width(window), gtk_widget_get_height(window)};
    ui->shape_offset = gtk_widget_has_css_class(window, "solid-csd")
        ? (OEShapeSize){gdk_surface_get_width(surface) - now->width, gdk_surface_get_height(surface) - now->height}
        : (OEShapeSize){0, 0};
    /* The body's gutter is the same with any island size: measure it from the body. */
    *chrome = (OEShapeSize){now->width - gtk_widget_get_width(ui->player_fit) + 0,
                            now->height - gtk_widget_get_height(ui->player_fit)};
    GdkMonitor *monitor = gdk_display_get_monitor_at_surface(gtk_widget_get_display(window), surface);
    GdkRectangle bounds = {0, 0, 1280, 800};
    if (monitor != NULL) gdk_monitor_get_geometry(monitor, &bounds);
    *screen = (OEShapeSize){bounds.width, (int)(bounds.height * .95)};
    int min_w = 0, min_h = 0, content_w = 0, content_h = 0;
    gtk_widget_get_size_request(window, &min_w, &min_h);
    gtk_widget_measure(window, GTK_ORIENTATION_HORIZONTAL, -1, &content_w, NULL, NULL, NULL);
    gtk_widget_measure(window, GTK_ORIENTATION_VERTICAL, -1, &content_h, NULL, NULL, NULL);
    *minimum = (OEShapeSize){MAX(MAX(min_w, content_w), 1), MAX(MAX(min_h, content_h), 1)};
    return TRUE;
}

/* Ask for @size: it is the window's size whenever the compositor lets the player size
 * itself (now, or after a maximised or tiled window is restored). */
static void oe_player_shape_ask(OELinuxUI *ui, OEShapeSize size) {
    GtkWindow *window = GTK_WINDOW(ui->player_window);
    int dw = 0, dh = 0;
    ui->shape_asked = size;
    g_log("OpenEmuShape", G_LOG_LEVEL_DEBUG, "ask %dx%d (window %dx%d, before %dx%d)", size.width, size.height,
          gtk_widget_get_width(GTK_WIDGET(window)), gtk_widget_get_height(GTK_WIDGET(window)),
          ui->shape_before.width, ui->shape_before.height);
    size.width += ui->shape_offset.width;
    size.height += ui->shape_offset.height;
    gtk_window_get_default_size(window, &dw, &dh);
    if (abs(dw - size.width) > 1 || abs(dh - size.height) > 1) gtk_window_set_default_size(window, size.width, size.height);
    gtk_widget_queue_resize(GTK_WIDGET(window));
}

/* Luma's window-shape calls (LumaUI API level 10). They are looked up at run time,
 * not linked: an older installed platform simply lacks them, and the player then
 * keeps its own snap, exactly as on a compositor that does not hold the ratio. */
typedef gboolean (*OEWindowSetAspectRatio)(GtkWindow *window, int width, int height);
typedef void (*OEWindowSetAspectContent)(GtkWindow *window, GtkWidget *content);
static struct {
    gsize resolved;
    OEWindowSetAspectRatio set_ratio;
    OEWindowSetAspectContent set_content;
} oe_window_shape_api;

static void oe_window_shape_resolve(void) {
    if (!g_once_init_enter(&oe_window_shape_api.resolved)) return;
    void *ratio = dlsym(RTLD_DEFAULT, "luma_window_set_aspect_ratio");
    void *content = dlsym(RTLD_DEFAULT, "luma_window_set_aspect_content");
    /* Both or neither: the ratio is only right with its content set. */
    if (ratio != NULL && content != NULL) {
        memcpy(&oe_window_shape_api.set_ratio, &ratio, sizeof ratio);
        memcpy(&oe_window_shape_api.set_content, &content, sizeof content);
    }
    g_once_init_leave(&oe_window_shape_api.resolved, 1);
}

/* The game's display aspect as a small exact ratio where one exists (4:3, 8:7,
 * 39:32), else to 1/10000. */
static void oe_shape_ratio(double aspect, int *width, int *height) {
    for (int den = 1; den <= 1000; den++) {
        const long num = lround(aspect * den);
        if (num > 0 && fabs((double)num / den - aspect) < 1e-6) {
            *width = (int)num;
            *height = den;
            return;
        }
    }
    *width = (int)lround(aspect * 10000);
    *height = 10000;
}

/* Keep game shape with Luma's compositor: it holds the ratio itself, live on every
 * drag step and when maximising. Unset in Free, fullscreen and touch layouts. TRUE
 * while the compositor holds it; otherwise the snap below is the fallback. */
static gboolean oe_player_shape_lock(OELinuxUI *ui) {
    oe_window_shape_resolve();
    if (oe_window_shape_api.set_ratio == NULL) return FALSE;
    int width = 0, height = 0;
    if (ui->player_window != NULL && !ui->shape_free && oe_player_island_fits(ui) &&
        ui->texture_has_frame && oe_shape_aspect_valid(ui->texture_aspect))
        oe_shape_ratio(ui->texture_aspect, &width, &height);
    if (ui->player_window == NULL || (width == ui->shape_lock_width && height == ui->shape_lock_height))
        return ui->shape_locked;
    ui->shape_lock_width = width;
    ui->shape_lock_height = height;
    ui->shape_locked = oe_window_shape_api.set_ratio(GTK_WINDOW(ui->player_window), width, height);
    g_log("OpenEmuShape", G_LOG_LEVEL_DEBUG, "lock %d:%d enforced %d", width, height, ui->shape_locked);
    return ui->shape_locked;
}

/* Size the windowed player to the picture on a new game. FALSE until laid out. */
static gboolean oe_player_snap_initial(OELinuxUI *ui) {
    const double aspect = ui->texture_aspect;
    if (ui->player_fit == NULL || !oe_shape_aspect_valid(aspect)) return FALSE;
    if (ui->shape_free || !oe_player_island_fits(ui) || !oe_player_window_floating(ui)) return TRUE;
    OEShapeSize now, chrome, screen, minimum;
    if (!oe_player_shape_frame(ui, &now, &chrome, &screen, &minimum)) return FALSE;
    const OEShapeSize size = oe_shape_initial(aspect, chrome, screen, minimum);
    (void)oe_player_shape_lock(ui);
    /* Until it lands, the size the window has is no resize of the person's. */
    ui->shape_before = size;
    ui->shape_seen = now;
    ui->shape_seen_at = g_get_monotonic_time();
    oe_player_shape_ask(ui, size);
    return TRUE;
}

/* The game's shape changed mid-session (another core or system). */
static void oe_player_reshape(OELinuxUI *ui) {
    if (ui->player_fit == NULL || ui->shape_free || ui->player_fit_pending || !oe_player_island_fits(ui)) return;
    OEShapeSize now, chrome, screen, minimum;
    if (!oe_player_shape_frame(ui, &now, &chrome, &screen, &minimum)) return;
    if (!oe_player_window_floating(ui)) {
        /* Compositor-sized: only the size it returns to changes. */
        gtk_window_get_default_size(GTK_WINDOW(ui->player_window), &now.width, &now.height);
        if (now.width <= 0 || now.height <= 0) return;
        now.width -= ui->shape_offset.width;
        now.height -= ui->shape_offset.height;
    }
    const OEShapeSize size = oe_shape_reshape(ui->texture_aspect, chrome, now, screen, minimum);
    (void)oe_player_shape_lock(ui);
    ui->shape_before = size;
    if (oe_player_window_floating(ui)) {
        ui->shape_seen = now;
        ui->shape_seen_at = g_get_monotonic_time();
    }
    oe_player_shape_ask(ui, size);
}

static gboolean oe_player_snap_now(gpointer data) {
    OELinuxUI *ui = data;
    ui->player_snap_source_id = 0;
    if (ui->player_window != NULL && !ui->player_fit_pending) (void)oe_player_shape_lock(ui);
    if (ui->player_window == NULL || ui->player_fit_pending || !ui->texture_has_frame || !oe_player_island_fits(ui))
        return G_SOURCE_REMOVE;
    OEShapeSize now, chrome, screen, minimum;
    if (!oe_player_shape_frame(ui, &now, &chrome, &screen, &minimum)) return G_SOURCE_REMOVE;
    if (oe_player_shape_lock(ui)) {
        /* The compositor keeps the shape on every step: nothing to snap. */
        ui->shape_before = ui->shape_seen = now;
        ui->shape_seen_at = g_get_monotonic_time();
        return G_SOURCE_REMOVE;
    }
    if (!oe_player_window_floating(ui) || ui->shape_free) {
        g_log("OpenEmuShape", G_LOG_LEVEL_DEBUG, "not floating (%dx%d)", now.width, now.height);
        ui->shape_before = ui->shape_seen = (OEShapeSize){0, 0};
        return G_SOURCE_REMOVE;
    }
    const gint64 time = g_get_monotonic_time();
    /* Our size was replaced: by someone else's request (take it as the person's size)
     * or by GTK recording the window's own size (ask again). */
    int dw = 0, dh = 0;
    gtk_window_get_default_size(GTK_WINDOW(ui->player_window), &dw, &dh);
    const OEShapeSize wanted = {dw - ui->shape_offset.width, dh - ui->shape_offset.height};
    const gboolean replaced = dw > 0 && dh > 0 && ui->shape_asked.width > 0 &&
        (abs(wanted.width - ui->shape_asked.width) > 1 || abs(wanted.height - ui->shape_asked.height) > 1);
    if (replaced && (abs(wanted.width - now.width) > 1 || abs(wanted.height - now.height) > 1)) {
        ui->shape_before = ui->shape_seen = now;
        ui->shape_seen_at = time;
        oe_player_shape_ask(ui, oe_shape_snap(ui->texture_aspect, chrome, now, wanted, screen, minimum));
        return G_SOURCE_REMOVE;
    }
    if (abs(now.width - ui->shape_asked.width) <= 1 && abs(now.height - ui->shape_asked.height) <= 1) {
        /* Our own size landed. */
        ui->shape_before = ui->shape_seen = now;
        ui->shape_seen_at = time;
        return G_SOURCE_REMOVE;
    }
    const gboolean moved = now.width != ui->shape_seen.width || now.height != ui->shape_seen.height;
    if (!moved && !replaced) return G_SOURCE_REMOVE;
    if (moved) {
        g_log("OpenEmuShape", G_LOG_LEVEL_DEBUG, "size %dx%d (seen %dx%d %" G_GINT64_FORMAT " ms ago)", now.width,
              now.height, ui->shape_seen.width, ui->shape_seen.height, (time - ui->shape_seen_at) / 1000);
        /* A pause of half a second starts a new resize: its "before" is the size it left. */
        if (ui->shape_seen.width <= 0 || time - ui->shape_seen_at > 500 * G_TIME_SPAN_MILLISECOND)
            ui->shape_before = ui->shape_seen.width > 0 ? ui->shape_seen : now;
        ui->shape_seen = now;
        ui->shape_seen_at = time;
    }
    if (ui->shape_before.width <= 0) ui->shape_before = now;
    /* While the person drags, the compositor holds the size it sends (GTK commits only
     * that), so asking now cannot fight the drag: the window takes the shape when the
     * compositor hands sizing back. */
    const OEShapeSize size = oe_shape_snap(ui->texture_aspect, chrome, ui->shape_before, now, screen, minimum);
    /* The same size refused again without a resize between: stop asking. */
    if (!moved && size.width == ui->shape_asked.width && size.height == ui->shape_asked.height &&
        ui->shape_refused++ > 0) return G_SOURCE_REMOVE;
    if (moved) ui->shape_refused = 0;
    oe_player_shape_ask(ui, size);
    return G_SOURCE_REMOVE;
}

/* The body changed size: look again once layout is done. */
static void oe_player_shape_changed(OELinuxUI *ui) {
    if (ui->player_snap_source_id == 0 && ui->player_window != NULL)
        ui->player_snap_source_id = g_idle_add_full(G_PRIORITY_DEFAULT, oe_player_snap_now, ui, NULL);
}

static gboolean oe_player_shape_relayout(gpointer data) {
    OELinuxUI *ui = data;
    ui->shape_relayout_source_id = 0;
    if (ui->player_window != NULL && !ui->shape_free && ui->shape_asked.width > 0 && oe_player_window_floating(ui) &&
        (abs(gtk_widget_get_width(GTK_WIDGET(ui->player_window)) - ui->shape_asked.width) > 1 ||
         abs(gtk_widget_get_height(GTK_WIDGET(ui->player_window)) - ui->shape_asked.height) > 1))
        gtk_widget_queue_resize(GTK_WIDGET(ui->player_window));
    return G_SOURCE_REMOVE;
}

/* Maximised, tiled, restored or refocused: re-check. A size the compositor held
 * back (it sends sizes while a resize is under way; mutter's last one still says so)
 * applies once it is free: lay out again after GTK has taken this configure. */
static void oe_player_state_changed(GObject *surface, GParamSpec *property, gpointer data) {
    OELinuxUI *ui = data;
    (void)property;
    if (ui->player_window == NULL || ui->shape_free) return;
    g_log("OpenEmuShape", G_LOG_LEVEL_DEBUG, "state 0x%x", gdk_toplevel_get_state(GDK_TOPLEVEL(surface)));
    if (ui->shape_relayout_source_id == 0)
        ui->shape_relayout_source_id = g_timeout_add(80, oe_player_shape_relayout, ui);
    oe_player_shape_changed(ui);
}

static void oe_player_realized(GtkWidget *window, gpointer data) {
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
    if (surface != NULL)
        g_signal_connect(surface, "notify::state", G_CALLBACK(oe_player_state_changed), data);
}

/* Free or the game's shape: Free leaves the size alone (the game stays centred). */
static void oe_player_set_shape_free(OELinuxUI *ui, gboolean free_shape) {
    if (ui->shape_free == free_shape) return;
    ui->shape_free = free_shape;
    ui->shape_before = ui->shape_seen = ui->shape_asked = (OEShapeSize){0, 0};
    (void)oe_player_shape_lock(ui);
    if (free_shape || ui->player_window == NULL || !ui->texture_has_frame) return;
    OEShapeSize now, chrome, screen, minimum;
    if (!oe_player_window_floating(ui) || !oe_player_shape_frame(ui, &now, &chrome, &screen, &minimum)) return;
    oe_player_shape_ask(ui, oe_shape_snap(ui->texture_aspect, chrome, now, now, screen, minimum));
}

static gboolean oe_gl_area_rendered(
    GtkGLArea *area,
    GdkGLContext *context,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)context;

    if (gtk_gl_area_get_error(area) != NULL || ui->gl_program == 0) {
        return TRUE;
    }

    OEFrameImage frame = {0};
    int clear_requested = 0;
    const int has_frame = oe_frame_mailbox_acquire(ui->frames, &frame, &clear_requested);

    if (clear_requested) {
        ui->texture_has_frame = FALSE;
    }
    if (has_frame) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, ui->gl_texture);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        /* Allocate storage only on a resolution change. In the steady state
         * only the pixels change; do not ask the driver to reallocate at 60 Hz. */
        if (ui->texture_width != frame.width || ui->texture_height != frame.height) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8,
                (GLsizei)frame.width, (GLsizei)frame.height,
                0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        }
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0,
            (GLsizei)frame.width, (GLsizei)frame.height,
            GL_RGBA, GL_UNSIGNED_BYTE, frame.pixels);
        glBindTexture(GL_TEXTURE_2D, 0);
        ui->texture_width = frame.width;
        ui->texture_height = frame.height;
        const gboolean aspect_changed=fabs(ui->texture_aspect-frame.aspect)>.0005;
        ui->texture_aspect = frame.aspect;
        if(aspect_changed && ui->player_fit) gtk_widget_queue_allocate(ui->player_fit);
        if(ui->player_fit_pending && ui->player_window && oe_shape_aspect_valid(frame.aspect))
            ui->player_fit_pending=!oe_player_snap_initial(ui);
        else if(aspect_changed && ui->texture_has_frame && ui->player_window) oe_player_reshape(ui);
        if(ui->video_aspect && fabs(gtk_aspect_frame_get_ratio(ui->video_aspect)-frame.aspect)>.001)
            gtk_aspect_frame_set_ratio(ui->video_aspect,(float)frame.aspect);
        ui->texture_has_frame = TRUE;
        oe_frame_mailbox_release(ui->frames, &frame);
    }

    int scale = gtk_widget_get_scale_factor(GTK_WIDGET(area));
    int surface_width = gtk_widget_get_width(GTK_WIDGET(area)) * scale;
    int surface_height = gtk_widget_get_height(GTK_WIDGET(area)) * scale;
    if (surface_width < 1 || surface_height < 1) {
        return TRUE;
    }

    glViewport(0, 0, surface_width, surface_height);
    glClearColor(0.012f, 0.014f, 0.018f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (!ui->texture_has_frame) {
        return TRUE;
    }

    double aspect = ui->texture_aspect;
    if (!(aspect > 0.01 && aspect < 100.0)) {
        aspect = (double)ui->texture_width / (double)ui->texture_height;
    }
    double surface_aspect = (double)surface_width / (double)surface_height;
    int viewport_x = 0;
    int viewport_y = 0;
    int viewport_width = surface_width;
    int viewport_height = surface_height;
    if (surface_aspect > aspect) {
        viewport_width = (int)((double)surface_height * aspect + 0.5);
        viewport_x = (surface_width - viewport_width) / 2;
    } else {
        viewport_height = (int)((double)surface_width / aspect + 0.5);
        viewport_y = (surface_height - viewport_height) / 2;
    }

    glViewport(viewport_x, viewport_y, viewport_width, viewport_height);
    glUseProgram(ui->gl_program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, ui->gl_texture);
    {
        /* the TV's Shader row: original pixels, smoothed, CRT lines, a handheld's LCD grid */
        const GLint look = glGetUniformLocation(ui->gl_program, "look");
        const GLint source = glGetUniformLocation(ui->gl_program, "source");
        const GLint filter = ui->tv_look == OE_TV_LOOK_SMOOTH ? GL_LINEAR : GL_NEAREST;
        if (look >= 0) glUniform1i(look, ui->tv_look);
        if (source >= 0) glUniform2f(source, (GLfloat)ui->texture_width, (GLfloat)ui->texture_height);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    }
    glBindVertexArray(ui->gl_vertex_array);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    return TRUE;
}

static gboolean oe_linux_ui_queue_render(gpointer user_data) {
    OELinuxUI *ui = user_data;
    g_assert(g_thread_self() == ui->owner_thread);
    if (g_atomic_int_get(&ui->destroying)) {
        return G_SOURCE_REMOVE;
    }

    int has_pending = 0;
    int clear_requested = 0;
    oe_frame_mailbox_status(ui->frames, &has_pending, &clear_requested);

    if (ui->frame_placeholder != NULL) {
        if (has_pending) {
            gtk_widget_set_visible(ui->frame_placeholder, FALSE);
        } else if (clear_requested) {
            gtk_widget_set_visible(ui->frame_placeholder, TRUE);
        }
    }
    if (oe_skin_active(ui) && ui->stage_shown) {
        /* The skin draws the frame inside its screens; the GL area is hidden. */
        OEFrameImage frame = {0};
        int cleared = 0;
        if (oe_frame_mailbox_acquire(ui->frames, &frame, &cleared)) {
            oe_skin_view_set_frame(OE_SKIN_VIEW(ui->skin_view), frame.pixels, frame.width, frame.height, (size_t)frame.width * 4);
            oe_frame_mailbox_release(ui->frames, &frame);
        } else if (cleared) oe_skin_view_set_frame(OE_SKIN_VIEW(ui->skin_view), NULL, 0, 0, 0);
        return G_SOURCE_REMOVE;
    }
    if (ui->gl_area != NULL) {
        gtk_gl_area_queue_render(ui->gl_area);
    }
    return G_SOURCE_REMOVE;
}

static void oe_linux_ui_schedule_render(OELinuxUI *ui) {
    oe_linux_ui_notify(ui, OE_UI_NOTIFY_FRAME);
}

int oe_linux_ui_present_rgba_frame(
    OELinuxUI *ui,
    const uint8_t *rgba,
    uint32_t width,
    uint32_t height,
    size_t row_stride,
    double display_aspect_ratio
) {
    if (
        ui == NULL ||
        rgba == NULL ||
        width == 0 ||
        height == 0 ||
        width > INT_MAX ||
        height > INT_MAX ||
        g_atomic_int_get(&ui->destroying)
    ) {
        return 0;
    }
    if (!oe_frame_mailbox_publish(ui->frames, rgba, width, height,
            row_stride, display_aspect_ratio)) return 0;
    oe_linux_ui_schedule_render(ui);
    return 1;
}

void oe_linux_ui_clear_frame(OELinuxUI *ui) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) {
        return;
    }
    oe_frame_mailbox_clear(ui->frames);
    oe_linux_ui_schedule_render(ui);
}

/* Only game-content geometry belongs here; native parts own chrome and type. */
static const char *oe_linux_ui_css =
    ".game-grid { padding: 0 24px 110px; }\n"
    /* The quick save's picture in the continue sheet, at the kit's 12px control radius. */
    ".luma-save-sheet .openemu-continue-shot { margin-top: 2px; border-radius: 12px; }\n"
    /* A missing cover is a quiet well of the box's shape: visible on light and dark islands. */
    ".game-art-placeholder { padding: 12px 8px; background: @luma_control_fill; border-radius: 6px; color: @luma_muted; }\n"
    ".game-art-placeholder.thumbnail { padding: 4px; }\n"
    /* LumaUI's overlay slider is 4px wide with no border; stock Adwaita still gives it
     * a 1px outline set 7px inside, which goes negative (and pixman logs an invalid
     * rectangle on every frame it changes). The kit's slider is background only. */
    "scrollbar > range > trough > slider { outline: none; }\n"
    ".game-card { padding: 8px; }\n"
    ".game-art picture { border-radius: 3px; }\n"
    /* Covers on cards sit on the surface: a small, soft shadow just under them. */
    ".game-card .game-art.has-art { border-radius: 3px; box-shadow: 0 1px 2px alpha(black, .28), 0 3px 8px -2px alpha(black, .26); }\n"
    /* Grid selection is the same neutral rounded fill as LumaUI's inset list rows. */
    /* The selection hugs the card (cover + title), not the column slot, which takes
     * a row's leftover width. */
    "gridview.game-grid > child, flowbox.game-sections-grid > flowboxchild { border-radius: 10px; padding: 0; background: none; }\n"
    ".game-card { border-radius: 10px; }\n"
    "gridview.game-grid > child:selected > .game-card, flowbox.game-sections-grid > flowboxchild:selected > .game-card {"
    " background-color: color-mix(in srgb, currentColor 10%, transparent); }\n"
    "gridview.game-grid > child:selected:hover > .game-card, flowbox.game-sections-grid > flowboxchild:selected:hover > .game-card {"
    " background-color: color-mix(in srgb, currentColor 13%, transparent); }\n"
    "listview.game-list { padding: 0 4px 110px; background: none; }\n"
    /* GtkListView rows take the shared inset-row metrics the kit gives list rows. */
    "listview.game-list.navigation-sidebar > row { padding: 7px 11px; margin: 1px 10px; border-radius: 8px; }\n"
    ".game-list-row { min-height: 40px; }\n"
    ".game-surface { background: black; }\n"
    /* Phone skins: the stage is the whole window; the skin goes edge to edge. */
    ".oe-stage { background: transparent; }\n"
    ".luma-island.oe-skin-active { border-radius: 0; border: none; box-shadow: none; margin: 0; padding: 0; background: transparent; }\n"
    ".luma-island.oe-skin-active .game-surface { background: transparent; }\n"
    ".oe-skin-drawer { border-radius: 16px 16px 0 0; box-shadow: 0 -1px 0 alpha(currentColor, .08), 0 -8px 24px -12px alpha(black, .35); }\n"
    ".oe-hud { transition: opacity 160ms ease-out; }\n"
    ".oe-hud.oe-hud-hidden { opacity: 0; }\n"
    /* Over a skin the bar slides down and shrinks into the handle (the kit's short
     * 160 ms fade, a 32 px travel); reduced motion keeps only the fade. */
    ".oe-hud.oe-hud-tuck { transition: opacity 160ms ease-out, transform 160ms ease-out; }\n"
    ".oe-hud.oe-hud-tuck.oe-hud-hidden { transform: translateY(32px) scale(0.9); }\n"
    ".oe-hud.oe-hud-tuck.oe-reduced-motion { transition: opacity 120ms linear; }\n"
    ".oe-hud.oe-hud-tuck.oe-reduced-motion.oe-hud-hidden { transform: none; }\n"
    ".oe-hud-handle { min-width: 72px; min-height: 22px; padding: 0; background: none; box-shadow: none; border: none; }\n"
    ".oe-save-thumb { border-radius: 8px; margin: 4px; }\n"
    ".oe-hud-handle > * { min-width: 40px; min-height: 5px; border-radius: 3px; background: alpha(currentColor, .45); }\n"
    /* Fullscreen: the game edge to edge on black, no gutter or island corners. */
    "window.openemu-player.openemu-fullscreen, window.openemu-player.openemu-fullscreen .luma-window-body {"
    " padding: 0; margin: 0; background: black; border-radius: 0; }\n"
    "window.openemu-player.openemu-fullscreen .luma-island { margin: 0; border-radius: 0; border: none; box-shadow: none; }\n"
    /* Windowed, the game island floats: a soft outer shadow that ends inside the 8 px
     * window gutter (offset + blur - spread <= 8 below, 2 above), none over the picture. */
    "window.openemu-player:not(.openemu-fullscreen) .luma-island.openemu-game-island {"
    " box-shadow: 0 1px 2px alpha(@luma_island_shadow_near, .45),"
    " 0 3px 8px -3px alpha(@luma_island_shadow_far, .4); }\n"
    /* Toolkit gap: the C kit does not load luma-appkit.css, whose .luma-sidebar-surface
     * rules give every Python app its sidebar padding and heading type. These are the
     * same public classes and shared tokens; drop them once the C kit carries the rules.
     * Destination rows give back the frame box's 8 px gutter on their right (see
     * oe_linux_ui_build_sidebar); the Settings variant's frame has none while it shows. */
    ".openemu-sidebar.lumaui-sidebar-destinations .luma-navigation-list > row.lumaui-row,"
    " .openemu-sidebar.lumaui-sidebar-destinations > box.luma-navigation-footer {"
    " margin-right: calc(var(--lumaui-sidebar-edge) - var(--lumaui-window-gutter)); }\n"
    ".openemu-sidebar.lumaui-sidebar-destinations .luma-navigation-list > row.luma-navigation-section {"
    " margin-right: calc(2 * var(--lumaui-sidebar-edge) - var(--lumaui-window-gutter)); }\n"
    ".openemu-sidebar.lumaui-sidebar-settings.luma-sidebar-surface { padding: var(--lumaui-sidebar-padding-top)"
    " var(--lumaui-sidebar-edge) var(--lumaui-sidebar-edge); }\n"
    ".openemu-sidebar.luma-sidebar-surface .luma-navigation-list > row.luma-navigation-section {"
    " min-height: 0; padding: 0; background: none; box-shadow: none; }\n"
    ".openemu-sidebar.luma-sidebar-surface .luma-navigation-heading {"
    " font-size: var(--lumaui-sidebar-heading-size); font-weight: var(--lumaui-sidebar-heading-weight); }\n"
    ;

static GtkWidget *oe_icon_button(const char *icon_name, const char *tooltip) {
    GtkWidget *button = gtk_button_new_from_icon_name(icon_name);
    gtk_widget_set_tooltip_text(button, tooltip);
    return button;
}



static void oe_navigation_icon_load(GtkWidget *overlay, gpointer unused) {
    (void)unused;
    GtkWidget *fallback = gtk_overlay_get_child(GTK_OVERLAY(overlay));
    int natural = 0;
    gtk_widget_measure(fallback, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &natural, NULL, NULL);
    oe_artwork_load(overlay, g_object_get_data(G_OBJECT(overlay), "oe-icon-path"), MAX(1, natural));
}
static void oe_navigation_icon_scale(GtkWidget *overlay, GParamSpec *property, gpointer unused) {
    (void)property;
    if (gtk_widget_get_mapped(overlay)) oe_navigation_icon_load(overlay, unused);
}
static GtkWidget *oe_navigation_icon(const char *icon) {
    if (icon == NULL || icon[0] != '/') return luma_ui_icon_new(icon != NULL ? icon : "gamepad-2");
    GtkWidget *overlay = gtk_overlay_new();
    /* The shared icon controls geometry; decoding never changes sidebar layout. */
    gtk_overlay_set_child(GTK_OVERLAY(overlay), luma_ui_icon_new("gamepad-2"));
    GtkWidget *picture = gtk_picture_new();
    gtk_picture_set_can_shrink(GTK_PICTURE(picture), TRUE);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), picture);
    gtk_overlay_set_measure_overlay(GTK_OVERLAY(overlay), picture, FALSE);
    gtk_overlay_set_clip_overlay(GTK_OVERLAY(overlay), picture, TRUE);
    gtk_widget_set_can_target(picture, FALSE);
    g_object_set_data(G_OBJECT(overlay), "oe-picture", picture);
    g_object_set_data(G_OBJECT(overlay), "oe-artwork-fixed-geometry", GINT_TO_POINTER(1));
    g_object_set_data_full(G_OBJECT(overlay), "oe-icon-path", g_strdup(icon), g_free);
    g_signal_connect(overlay, "map", G_CALLBACK(oe_navigation_icon_load), NULL);
    g_signal_connect(overlay, "notify::scale-factor", G_CALLBACK(oe_navigation_icon_scale), NULL);
    return overlay;
}

/* Systems keep OpenEmu's own console art; a system without
 * art falls back to a Lucide glyph for its family of machine. */
static const char *oe_system_glyph(const char *name) {
    static const char *const handheld[] = {"Game Boy", "Game Gear", "Lynx", "Neo Geo Pocket", "NeoGeo Pocket",
        "Nintendo DS", "PSP", "PlayStation Portable", "Pokémon mini", "Virtual Boy", "Supervision", "WonderSwan", NULL};
    static const char *const cd[] = {"PlayStation", "Saturn", "Sega CD", "Mega-CD", "3DO", "PC-FX", "Dreamcast",
        "GameCube", "CD", NULL};
    static const char *const computer[] = {"Commodore", "MSX", "Atari 8-bit", "Amiga", NULL};
    if (name == NULL) return "gamepad-2";
    for (guint i = 0; handheld[i]; i++) if (strstr(name, handheld[i])) return "smartphone";
    for (guint i = 0; cd[i]; i++) if (strstr(name, cd[i])) return "disc-3";
    for (guint i = 0; computer[i]; i++) if (strstr(name, computer[i])) return "keyboard";
    return "gamepad-2";
}

static GtkListBoxRow *oe_navigation_row(
    OELinuxUI *ui, OELinuxUILibrarySelectionKind kind, const char *identifier,
    const char *title, const char *icon, guint count
) {
    char *key = g_strdup_printf("%u:%s", kind, identifier != NULL ? identifier : "");
    LumaNavigationRow *row = g_hash_table_lookup(ui->navigation_rows, key);
    if (row == NULL) {
        row = LUMA_NAVIGATION_ROW(luma_navigation_row_new(title, NULL));
        gtk_widget_add_css_class(GTK_WIDGET(row),"lead-icon");
        GtkWidget *lead = oe_navigation_icon(icon);
        luma_navigation_row_set_lead(row, lead);
        /* Notes and Photos count with the shared badge, and say nothing for none. */
        GtkWidget *badge = luma_count_badge_new((int)MIN(count, (guint)G_MAXINT), FALSE);
        luma_navigation_row_set_trail(row, badge);
        g_object_set_data(G_OBJECT(row), "oe-badge", badge);
        g_object_set_data(G_OBJECT(row), "oe-navigation-kind", GUINT_TO_POINTER(kind));
        g_object_set_data_full(G_OBJECT(row), "oe-navigation-id", g_strdup(identifier), g_free);
        luma_navigation_sidebar_append_row(ui->navigation, GTK_LIST_BOX_ROW(row));
        g_hash_table_insert(ui->navigation_rows, key, row);
    } else {
        g_free(key);
        /* Stable labels do not needlessly invalidate row geometry. */
        if (g_strcmp0(g_object_get_data(G_OBJECT(row), "oe-title"), title) != 0)
            luma_navigation_row_set_title(row, title);
    }
    GtkWidget *badge = g_object_get_data(G_OBJECT(row), "oe-badge");
    if (luma_count_badge_get_count(LUMA_COUNT_BADGE(badge)) != (int)MIN(count, (guint)G_MAXINT))
        luma_count_badge_set_count(LUMA_COUNT_BADGE(badge), (int)MIN(count, (guint)G_MAXINT));
    gtk_widget_set_visible(badge, count != 0);
    g_object_set_data_full(G_OBJECT(row), "oe-title", g_strdup(title), g_free);
    return GTK_LIST_BOX_ROW(row);
}

static void oe_linux_ui_rebuild_navigation(OELinuxUI *ui) {
    if (ui->navigation == NULL) return;
    GString *signature = g_string_new("");
    for (guint i = 0; i < ui->systems->len; i++) {
        OESidebarItemCopy *item = g_ptr_array_index(ui->systems, i);
        g_string_append_printf(signature, "s:%s\n", item->identifier);
    }
    for (guint i = 0; i < ui->collections->len; i++) {
        OESidebarItemCopy *item = g_ptr_array_index(ui->collections, i);
        g_string_append_printf(signature, "c:%s\n", item->identifier);
    }
    gboolean structural = g_strcmp0(signature->str, ui->navigation_signature) != 0;
    ui->changing_sidebar_selection = TRUE;
    if (structural) {
        g_hash_table_remove_all(ui->navigation_rows);
        luma_navigation_sidebar_clear(ui->navigation);
        g_free(ui->navigation_signature);
        ui->navigation_signature = g_strdup(signature->str);
        luma_navigation_sidebar_append_section(ui->navigation, "Library");
    }
    oe_navigation_row(ui, OE_LINUX_UI_LIBRARY_ALL_GAMES, NULL, "All Games", "library", ui->count_all_games);
    oe_navigation_row(ui, OE_LINUX_UI_LIBRARY_RECENTLY_PLAYED, NULL, "Recently Played", "history", ui->count_recently_played);
    oe_navigation_row(ui, OE_LINUX_UI_LIBRARY_FAVORITES, NULL, "Favorites", "heart", ui->count_favorites);
    if (structural) luma_navigation_sidebar_append_section(ui->navigation, "Systems");
    for (guint i = 0; i < ui->systems->len; i++) {
        OESidebarItemCopy *item = g_ptr_array_index(ui->systems, i);
        oe_navigation_row(ui, OE_LINUX_UI_LIBRARY_SYSTEM, item->identifier, item->name,
            item->icon_name != NULL && item->icon_name[0] == '/' ? item->icon_name : oe_system_glyph(item->name),
            item->game_count);
    }
    if (structural && ui->collections->len != 0) luma_navigation_sidebar_append_section(ui->navigation, "Collections");
    for (guint i = 0; i < ui->collections->len; i++) {
        OESidebarItemCopy *item = g_ptr_array_index(ui->collections, i);
        oe_navigation_row(ui, OE_LINUX_UI_LIBRARY_COLLECTION, item->identifier, item->name, "folder", item->game_count);
    }
    const char *identifier = ui->selected_system_id != NULL ? ui->selected_system_id : ui->selected_collection_id;
    char *selected = g_strdup_printf("%u:%s", ui->library_selection_kind, identifier != NULL ? identifier : "");
    GtkListBoxRow *row = g_hash_table_lookup(ui->navigation_rows, selected);
    if (row == NULL) row = g_hash_table_lookup(ui->navigation_rows, "0:");
    GtkListBox *list = luma_navigation_sidebar_get_list(ui->navigation);
    if (gtk_list_box_get_selected_row(list) != row) gtk_list_box_select_row(list, row);
    ui->changing_sidebar_selection = FALSE;
    g_free(selected);
    g_string_free(signature, TRUE);
}

static void oe_navigation_selected(GtkListBox *list, GtkListBoxRow *row, gpointer data) {
    OELinuxUI *ui = data;
    (void)list;
    if (row == NULL || ui->changing_sidebar_selection) return;
    OELinuxUILibrarySelectionKind kind = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(row), "oe-navigation-kind"));
    char *identifier = g_strdup(g_object_get_data(G_OBJECT(row), "oe-navigation-id"));
    ui->library_selection_kind = kind;
    g_free(ui->selected_system_id);
    g_free(ui->selected_collection_id);
    ui->selected_system_id = kind == OE_LINUX_UI_LIBRARY_SYSTEM ? g_strdup(identifier) : NULL;
    ui->selected_collection_id = kind == OE_LINUX_UI_LIBRARY_COLLECTION ? g_strdup(identifier) : NULL;
    const char *title = kind == OE_LINUX_UI_LIBRARY_RECENTLY_PLAYED ? "Recently Played" :
        kind == OE_LINUX_UI_LIBRARY_FAVORITES ? "Favorites" : "All Games";
    GPtrArray *items = kind == OE_LINUX_UI_LIBRARY_SYSTEM ? ui->systems : ui->collections;
    for (guint i = 0; identifier != NULL && i < items->len; i++) {
        OESidebarItemCopy *item = g_ptr_array_index(items, i);
        if (g_strcmp0(item->identifier, identifier) == 0) { title = item->name; break; }
    }
    if (ui->header_title != NULL) gtk_label_set_text(ui->header_title, title);
    oe_linux_ui_apply_view(ui);
    if (ui->section_modes != NULL) luma_mode_switch_set_current(ui->section_modes, "library");
    oe_linux_ui_section_changed(ui->section_modes,"library",ui);
    if (ui->sidebar_toggle != NULL && luma_ui_get_tier(GTK_WIDGET(ui->window)) != LUMA_TIER_REGULAR)
        luma_sidebar_toggle_set_shown(ui->sidebar_toggle, FALSE);
    if (ui->callbacks.library_selection_changed != NULL)
        ui->callbacks.library_selection_changed(ui->callbacks.context, kind, identifier);
    g_free(identifier);
}

static void oe_navigation_activated(GtkListBox *list, GtkListBoxRow *row, gpointer data) {
    (void)list; (void)row;
    OELinuxUI *ui = data;
    /* Pointer activation/Enter commits a destination; arrows can keep browsing
     * in the sidebar. Returning from a menu must restore focus in the content,
     * rather than scroll an old off-screen navigation row into view. */
    if (ui->games_content_stack != NULL)
        gtk_widget_child_focus(GTK_WIDGET(ui->games_content_stack), GTK_DIR_TAB_FORWARD);
}

static void oe_navigation_search(LumaSidebarFoot *foot, const char *text, gpointer data) {
    OELinuxUI *ui = data;
    (void)foot;
    if (ui->callbacks.search_changed != NULL) ui->callbacks.search_changed(ui->callbacks.context, text);
}

static GtkWidget *oe_linux_ui_build_sidebar(OELinuxUI *ui) {
    /* Icon destinations (All Games, Favorites, each system) are Photos' sidebar profile:
     * headings on the icons' edge, a 16 px glyph, 10 px to a 13/500 title. Notes' tree
     * profile is for nested pages. 284 wide like Notes; the frame box adds its 8 px
     * gutter before the island, so rows give it back on their right (see CSS). */
    GtkWidget *sidebar = luma_navigation_sidebar_new("destinations", NULL);
    gtk_widget_add_css_class(sidebar, "openemu-sidebar");
    gtk_widget_set_size_request(sidebar,276,-1);

    ui->navigation = LUMA_NAVIGATION_SIDEBAR(sidebar);
    GtkWidget *list=GTK_WIDGET(luma_navigation_sidebar_get_list(ui->navigation));
    GtkWidget *scroll=gtk_widget_get_ancestor(list,GTK_TYPE_SCROLLED_WINDOW);
    if (scroll) {
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),GTK_POLICY_NEVER,GTK_POLICY_EXTERNAL);
        gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(scroll),TRUE);
        GtkWidget *viewport=gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(scroll));
        if(GTK_IS_VIEWPORT(viewport)) gtk_viewport_set_scroll_to_focus(GTK_VIEWPORT(viewport),FALSE);
    }
    GtkWidget *foot = luma_sidebar_foot_new("Search games");
    ui->sidebar_foot = LUMA_SIDEBAR_FOOT(foot);
    ui->search_entry = luma_sidebar_foot_get_entry(ui->sidebar_foot);
    luma_sidebar_foot_set_add(ui->sidebar_foot, "New collection", "folder-plus", "app.openemu-new-collection");
    luma_navigation_sidebar_append_footer(ui->navigation, foot);
    g_signal_connect(foot, "search-changed", G_CALLBACK(oe_navigation_search), ui);
    g_signal_connect(luma_navigation_sidebar_get_list(ui->navigation), "row-selected", G_CALLBACK(oe_navigation_selected), ui);
    g_signal_connect(luma_navigation_sidebar_get_list(ui->navigation), "row-activated", G_CALLBACK(oe_navigation_activated), ui);
    oe_linux_ui_rebuild_navigation(ui);
    return sidebar;
}

static GtkWidget *oe_linux_ui_build_empty_library(OELinuxUI *ui) {
    (void)ui;
    GtkWidget *page = adw_status_page_new();
    adw_status_page_set_icon_name(ADW_STATUS_PAGE(page), "lumaui-gamepad-2-symbolic");
    adw_status_page_set_title(ADW_STATUS_PAGE(page), "No games here yet");
    adw_status_page_set_description(ADW_STATUS_PAGE(page), "Add game files, or choose another library view.");
    luma_empty_state_configure(ADW_STATUS_PAGE(page), FALSE);
    gtk_widget_set_margin_bottom(page, 96);
    GtkWidget *import = luma_text_button_new("Import", "plus", "key");
    gtk_actionable_set_action_name(GTK_ACTIONABLE(import), "app.openemu-add-games");
    gtk_widget_set_halign(import, GTK_ALIGN_CENTER);
    adw_status_page_set_child(ADW_STATUS_PAGE(page), import);
    return page;
}

static GtkWidget *oe_linux_ui_build_section_empty(const char *icon, const char *title, const char *detail) {
    GtkWidget *page = adw_status_page_new();
    adw_status_page_set_icon_name(ADW_STATUS_PAGE(page), icon);
    adw_status_page_set_title(ADW_STATUS_PAGE(page), title);
    adw_status_page_set_description(ADW_STATUS_PAGE(page), detail);
    luma_empty_state_configure(ADW_STATUS_PAGE(page), FALSE);
    gtk_widget_set_margin_bottom(page, 96);
    return page;
}

static void oe_linux_ui_adapt_library(GObject *watch, GParamSpec *property, gpointer data) {
    (void)property;
    OELinuxUI *ui = data;
    LumaTier tier = luma_width_watch_get_tier(LUMA_WIDTH_WATCH(watch));
    const gboolean phone = tier == LUMA_TIER_PHONE;
    if (phone != ui->library_phone_tier) {
        ui->library_phone_tier = phone;
        if (ui->library_actions != NULL) {
            g_clear_pointer(&ui->library_bar_key, g_free);
            const char *section = ui->section_modes ? luma_mode_switch_get_current(ui->section_modes) : NULL;
            oe_library_actions(ui, section == NULL || g_strcmp0(section, "library") == 0);
        }
    }
    oe_linux_ui_update_flow_stage(ui,ui->flow_selection ? gtk_single_selection_get_selected(ui->flow_selection) : GTK_INVALID_LIST_POSITION);
}

#define OE_SCREENSHOT_TILE 240
static void oe_saved_labels(GtkWidget *widget) {
    if(GTK_IS_LABEL(widget)) {
        gtk_label_set_ellipsize(GTK_LABEL(widget),PANGO_ELLIPSIZE_END);gtk_label_set_max_width_chars(GTK_LABEL(widget),1);
        if(gtk_widget_has_css_class(widget,"lumaui-row-subtitle"))luma_ui_apply_type_full(widget,"caption",TRUE);
    }
    for(GtkWidget *child=gtk_widget_get_first_child(widget);child;child=gtk_widget_get_next_sibling(child))oe_saved_labels(child);
}
static void oe_saved_session_activated(GtkListBox *list,GtkListBoxRow *row,gpointer data) {
    (void)list; OELinuxUI *ui=data;
    const char *id=g_object_get_data(G_OBJECT(row),"oe-save-id");
    if(id && ui->callbacks.load_save_state_requested)ui->callbacks.load_save_state_requested(ui->callbacks.context,id);
}
static void oe_saved_more(GtkButton *button,gpointer data) {
    OELinuxUI *ui=data;gtk_widget_set_sensitive(GTK_WIDGET(button),FALSE);
    if(ui->callbacks.load_more_saves)ui->callbacks.load_more_saves(ui->callbacks.context);
}
static GtkWidget *oe_build_saved_sessions(OELinuxUI *ui) {
    GtkWidget *stack=gtk_stack_new();ui->saved_sessions_stack=GTK_STACK(stack);gtk_widget_set_vexpand(stack,TRUE);
    gtk_stack_add_named(GTK_STACK(stack),oe_linux_ui_build_section_empty("openemu-save-symbolic","No saved games yet","Save a game from the player. Automatic saves appear here too."),"empty");
    GtkWidget *body=gtk_box_new(GTK_ORIENTATION_VERTICAL,16);gtk_widget_set_margin_start(body,24);gtk_widget_set_margin_end(body,24);
    GtkWidget *list=gtk_list_box_new();ui->saved_sessions_list=GTK_LIST_BOX(list);
    gtk_widget_add_css_class(list,"boxed-list");gtk_widget_add_css_class(list,"lumaui-content-list");gtk_list_box_set_selection_mode(GTK_LIST_BOX(list),GTK_SELECTION_NONE);
    g_signal_connect(list,"row-activated",G_CALLBACK(oe_saved_session_activated),ui);gtk_box_append(GTK_BOX(body),list);
    GtkWidget *more=luma_text_button_new("Load more saved games","chevron-down","plain");ui->saved_more=more;
    gtk_widget_set_halign(more,GTK_ALIGN_CENTER);gtk_widget_set_visible(more,FALSE);g_signal_connect(more,"clicked",G_CALLBACK(oe_saved_more),ui);gtk_box_append(GTK_BOX(body),more);
    GtkWidget *scroll=gtk_scrolled_window_new();gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll),body);g_object_set_data(G_OBJECT(stack),"oe-saved-scroll",scroll);gtk_stack_add_named(GTK_STACK(stack),oe_scroll_fade_new(scroll),"saved");return stack;
}
int oe_linux_ui_set_saved_sessions(OELinuxUI *ui,const OELinuxUISavedSession *items,size_t count,uint64_t offset,uint64_t total) {
    if(!ui || g_atomic_int_get(&ui->destroying) || !ui->saved_sessions_list || count>256 || (count && !items) || (offset && offset!=ui->saved_count) || offset>total || count>total-offset)return 0;
    for(size_t i=0;i<count;i++)if(!items[i].identifier || !items[i].title || !items[i].description || !g_utf8_validate(items[i].identifier,-1,NULL) || !g_utf8_validate(items[i].title,-1,NULL) || !g_utf8_validate(items[i].description,-1,NULL))return 0;
    if(offset==0) {GtkWidget *child;while((child=gtk_widget_get_first_child(GTK_WIDGET(ui->saved_sessions_list))))gtk_list_box_remove(ui->saved_sessions_list,child);}
    for(size_t i=0;i<count;i++) {
        GtkWidget *row=luma_navigation_row_new(items[i].title,items[i].description);gtk_widget_set_tooltip_text(row,"Open this saved session");gtk_widget_add_css_class(row,"saved-session-row");oe_saved_labels(row);
        GtkWidget *picture;GtkWidget *art=oe_artwork_stack_new(96,64,&picture);g_object_set_data(G_OBJECT(art),"oe-saved-preview",GINT_TO_POINTER(1));g_object_set_data(G_OBJECT(art),"oe-sheen-off",GINT_TO_POINTER(1));oe_artwork_stack_bind(art,items[i].preview_path,items[i].title,NULL);luma_navigation_row_set_lead(LUMA_NAVIGATION_ROW(row),art);
        g_object_set_data_full(G_OBJECT(row),"oe-save-id",g_strdup(items[i].identifier),g_free);gtk_list_box_append(ui->saved_sessions_list,row);
    }
    oe_tv_set_saved_sessions(ui->tv,items,(guint)count,offset>0,total);
    ui->saved_count=offset+count;gtk_widget_set_visible(ui->saved_more,ui->saved_count<total);gtk_widget_set_sensitive(ui->saved_more,TRUE);gtk_stack_set_visible_child_name(ui->saved_sessions_stack,ui->saved_count ? "saved" : "empty");return 1;
}

/* ── Screenshots ────────────────────────────────────────────────────────────
 * Captures from the player, newest first: a grid of frames with the game and the
 * date under each. Activating one opens it in the image viewer. */
static void oe_screenshot_opened(GObject *source,GAsyncResult *result,gpointer data) {
    OELinuxUI *ui=data;GError *error=NULL;
    if(!gtk_file_launcher_launch_finish(GTK_FILE_LAUNCHER(source),result,&error)) {
        if(!g_error_matches(error,GTK_DIALOG_ERROR,GTK_DIALOG_ERROR_DISMISSED) && ui->toast_overlay)
            luma_toast_show(ui->toast_overlay,"Could not open the screenshot","error");
        g_clear_error(&error);
    }
    oe_linux_ui_unref(ui);
}
static void oe_screenshot_activated(GtkFlowBox *box,GtkFlowBoxChild *child,gpointer data) {
    (void)box;OELinuxUI *ui=data;
    const char *path=g_object_get_data(G_OBJECT(child),"oe-screenshot-path");
    if(!path)return;
    GFile *file=g_file_new_for_path(path);GtkFileLauncher *launcher=gtk_file_launcher_new(file);
    gtk_file_launcher_launch(launcher,GTK_WINDOW(ui->window),NULL,oe_screenshot_opened,oe_linux_ui_ref(ui));
    g_object_unref(launcher);g_object_unref(file);
}
static void oe_screenshots_more(GtkButton *button,gpointer data) {
    OELinuxUI *ui=data;gtk_widget_set_sensitive(GTK_WIDGET(button),FALSE);
    if(ui->callbacks.load_more_screenshots)ui->callbacks.load_more_screenshots(ui->callbacks.context);
}
static GtkWidget *oe_build_screenshots(OELinuxUI *ui) {
    GtkWidget *stack=gtk_stack_new();ui->screenshots_stack=GTK_STACK(stack);gtk_widget_set_vexpand(stack,TRUE);
    gtk_stack_add_named(GTK_STACK(stack),oe_linux_ui_build_section_empty("lumaui-camera-symbolic","Screenshots",
        "Capture images from the player. They are stored in your OpenLator Screenshots folder."),"empty");
    GtkWidget *body=gtk_box_new(GTK_ORIENTATION_VERTICAL,16);
    gtk_widget_set_margin_start(body,24);gtk_widget_set_margin_end(body,24);gtk_widget_set_margin_bottom(body,96);
    GtkWidget *box=gtk_flow_box_new();ui->screenshots_box=GTK_FLOW_BOX(box);
    gtk_widget_add_css_class(box,"screenshot-grid");
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(box),GTK_SELECTION_NONE);
    gtk_flow_box_set_activate_on_single_click(GTK_FLOW_BOX(box),TRUE);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(box),TRUE);
    gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(box),1);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(box),12);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(box),12);gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(box),12);
    gtk_widget_set_valign(box,GTK_ALIGN_START);
    g_signal_connect(box,"child-activated",G_CALLBACK(oe_screenshot_activated),ui);gtk_box_append(GTK_BOX(body),box);
    GtkWidget *more=luma_text_button_new("Load more screenshots","chevron-down","plain");ui->screenshots_more=more;
    gtk_widget_set_halign(more,GTK_ALIGN_CENTER);gtk_widget_set_visible(more,FALSE);
    g_signal_connect(more,"clicked",G_CALLBACK(oe_screenshots_more),ui);gtk_box_append(GTK_BOX(body),more);
    GtkWidget *scroll=gtk_scrolled_window_new();gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll),body);g_object_set_data(G_OBJECT(stack),"oe-screenshots-scroll",scroll);
    gtk_stack_add_named(GTK_STACK(stack),oe_scroll_fade_new(scroll),"shots");
    return stack;
}
static GtkWidget *oe_screenshot_tile(const OELinuxUIScreenshot *item) {
    GtkWidget *tile=gtk_box_new(GTK_ORIENTATION_VERTICAL,6);gtk_widget_add_css_class(tile,"screenshot-tile");
    GtkWidget *picture;GtkWidget *art=oe_artwork_stack_new(OE_SCREENSHOT_TILE,OE_SCREENSHOT_TILE*3/4,&picture);
    g_object_set_data(G_OBJECT(art),"oe-saved-preview",GINT_TO_POINTER(1));g_object_set_data(G_OBJECT(art),"oe-sheen-off",GINT_TO_POINTER(1));
    /* Frames stand on one line and captions share one, whatever each frame's shape. */
    GtkWidget *well=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);gtk_widget_set_vexpand(well,TRUE);
    gtk_widget_set_halign(art,GTK_ALIGN_CENTER);gtk_widget_set_valign(art,GTK_ALIGN_END);gtk_widget_set_vexpand(art,TRUE);
    gtk_box_append(GTK_BOX(well),art);
    oe_artwork_stack_bind(art,item->path,item->title,NULL);
    GtkWidget *title=gtk_label_new(item->title),*detail=gtk_label_new(item->description);
    luma_ui_apply_type(title,"body");luma_ui_apply_type_full(detail,"caption",TRUE);
    GtkWidget *labels[]={title,detail};
    for(guint i=0;i<G_N_ELEMENTS(labels);i++) {
        gtk_label_set_ellipsize(GTK_LABEL(labels[i]),PANGO_ELLIPSIZE_END);gtk_label_set_max_width_chars(GTK_LABEL(labels[i]),1);
        gtk_label_set_xalign(GTK_LABEL(labels[i]),0.5f);gtk_widget_set_hexpand(labels[i],TRUE);
    }
    gtk_widget_set_size_request(tile,OE_SCREENSHOT_TILE,-1);
    gtk_box_append(GTK_BOX(tile),well);gtk_box_append(GTK_BOX(tile),title);gtk_box_append(GTK_BOX(tile),detail);
    return tile;
}
int oe_linux_ui_set_screenshots(OELinuxUI *ui,const OELinuxUIScreenshot *items,size_t count,uint64_t offset,uint64_t total) {
    if(!ui || g_atomic_int_get(&ui->destroying) || !ui->screenshots_box || count>256 || (count && !items) ||
       (offset && offset!=ui->screenshots_count) || offset>total || count>total-offset)return 0;
    for(size_t i=0;i<count;i++)
        if(!items[i].identifier || !items[i].path || !items[i].title || !items[i].description ||
           !g_utf8_validate(items[i].identifier,-1,NULL) || !g_utf8_validate(items[i].title,-1,NULL) ||
           !g_utf8_validate(items[i].description,-1,NULL))return 0;
    if(offset==0)gtk_flow_box_remove_all(ui->screenshots_box);
    oe_tv_set_screenshots(ui->tv,items,(guint)count,offset>0,total);
    for(size_t i=0;i<count;i++) {
        GtkWidget *child=gtk_flow_box_child_new();
        gtk_flow_box_child_set_child(GTK_FLOW_BOX_CHILD(child),oe_screenshot_tile(&items[i]));
        g_object_set_data_full(G_OBJECT(child),"oe-screenshot-path",g_strdup(items[i].path),g_free);
        g_object_set_data_full(G_OBJECT(child),"oe-screenshot-id",g_strdup(items[i].identifier),g_free);
        gtk_widget_set_tooltip_text(child,"Open screenshot");
        char *name=g_strdup_printf("Screenshot of %s, %s",items[i].title,items[i].description);
        gtk_accessible_update_property(GTK_ACCESSIBLE(child),GTK_ACCESSIBLE_PROPERTY_LABEL,name,-1);g_free(name);
        gtk_flow_box_append(ui->screenshots_box,child);
    }
    ui->screenshots_count=offset+count;
    gtk_widget_set_visible(ui->screenshots_more,ui->screenshots_count<total);gtk_widget_set_sensitive(ui->screenshots_more,TRUE);
    gtk_stack_set_visible_child_name(ui->screenshots_stack,ui->screenshots_count ? "shots" : "empty");
    return 1;
}
uint64_t oe_linux_ui_screenshot_count(OELinuxUI *ui) {
    return ui && !g_atomic_int_get(&ui->destroying) && ui->screenshots_stack &&
        g_strcmp0(gtk_stack_get_visible_child_name(ui->screenshots_stack),"shots")==0 ? ui->screenshots_count : 0;
}
int oe_linux_ui_png_is_flat(const char *path) {
    if(!path)return -1;
    GdkTexture *texture=gdk_texture_new_from_filename(path,NULL);
    if(!texture)return -1;
    const int width=gdk_texture_get_width(texture),height=gdk_texture_get_height(texture);
    const gsize stride=(gsize)width*4;guint8 *pixels=g_malloc(stride*(gsize)height);
    GdkTextureDownloader *downloader=gdk_texture_downloader_new(texture);
    gdk_texture_downloader_set_format(downloader,GDK_MEMORY_R8G8B8A8);
    gdk_texture_downloader_download_into(downloader,pixels,stride);gdk_texture_downloader_free(downloader);
    int flat=1;
    for(gsize i=4;i<stride*(gsize)height && flat;i+=4)if(memcmp(pixels+i,pixels,4)!=0)flat=0;
    g_free(pixels);g_object_unref(texture);
    return flat;
}

static GtkWidget *oe_flow_create_art(gpointer data) {
    (void)data;
    GtkWidget *picture;
    GtkWidget *art = oe_artwork_stack_new(264, 264, &picture);
    gtk_widget_add_css_class(art, "cover-flow-art");
    return art;
}
/* How deep a system's box is, as permille of its height (real boxes: SNES and N64
 * cartons are deep, Famicom and Disk System cases thin, CD cases thinner still). */
static int oe_box_depth(const char *system) {
    static const struct { const char *name; int permille; } boxes[] = {
        {"Famicom Disk", 70}, {"Nintendo 64", 290}, {"Super Nintendo", 250}, {"SNES", 250},
        {"Super Famicom", 230}, {"Famicom", 200}, {"NES", 210}, {"Game Boy Advance", 250},
        {"Game Boy", 240}, {"Virtual Boy", 250}, {"Nintendo DS", 90}, {"GameCube", 110},
        {"Game Gear", 230}, {"Master System", 110}, {"Genesis", 95}, {"Mega Drive", 95},
        {"Sega CD", 80}, {"Saturn", 90}, {"Dreamcast", 90}, {"32X", 95}, {"PlayStation", 80},
        {"PSP", 110}, {"TurboGrafx", 85}, {"PC Engine", 85}, {"Atari 2600", 280}, {"Atari", 260},
        {"Neo Geo Pocket", 230}, {"Neo Geo", 200}, {"WonderSwan", 220}, {"Lynx", 230},
    };
    for (guint i = 0; system != NULL && i < G_N_ELEMENTS(boxes); i++)
        if (strstr(system, boxes[i].name)) return boxes[i].permille;
    return 140;
}
static GdkTexture *oe_flow_art_texture(GtkWidget *art, gpointer data) {
    (void)data;
    GtkPicture *picture = g_object_get_data(G_OBJECT(art), "oe-picture");
    const char *page = gtk_stack_get_visible_child_name(GTK_STACK(art));
    GdkPaintable *paintable = picture ? gtk_picture_get_paintable(picture) : NULL;
    return g_strcmp0(page, "artwork") == 0 && GDK_IS_TEXTURE(paintable) ? GDK_TEXTURE(paintable) : NULL;
}
static void oe_flow_bind_art(GtkWidget *art, guint position, int budget, gpointer data) {
    OELinuxUI *ui = data;
    OEGameCopy *game = position == G_MAXUINT ? NULL : oe_game_at(ui, position);
    g_object_set_data(G_OBJECT(art), "oe-budget", GINT_TO_POINTER(MAX(1, budget)));
    g_object_set_data(G_OBJECT(art), "oe-box-depth", GINT_TO_POINTER(oe_box_depth(game ? game->system_name : NULL)));
    g_object_set_data(G_OBJECT(art), "oe-flow-rendered", NULL); /* a placeholder drawn for another game */
    oe_artwork_stack_bind(art, game ? game->artwork_path : NULL, game ? game->title : NULL, game ? game->system_name : NULL);
}
static void oe_flow_resize_art(GtkWidget *art, int budget, gpointer data) {
    (void)data;
    oe_artwork_stack_apply_width(art, MAX(1, budget));
}
static void oe_flow_activate(guint position, gpointer data) {
    oe_linux_ui_game_activated_at(data, position);
}
static void oe_flow_context(guint position, GtkWidget *flow, double x, double y, gpointer data) {
    oe_linux_ui_game_menu(data, flow, position, x, y);
}

static GtkWidget *oe_linux_ui_build_library(OELinuxUI *ui) {
    GtkWidget *content = gtk_stack_new();
    GtkWidget *views = gtk_stack_new();

    gtk_widget_add_css_class(content, "library-surface");
    gtk_stack_set_transition_type(GTK_STACK(views), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_set_transition_duration(GTK_STACK(views), 120);
    ui->view_stack = GTK_STACK(views);
    gtk_stack_set_hhomogeneous(GTK_STACK(views), FALSE);
    gtk_stack_set_vhomogeneous(GTK_STACK(views), FALSE);
    gtk_stack_set_hhomogeneous(GTK_STACK(content), FALSE);
    gtk_stack_set_vhomogeneous(GTK_STACK(content), FALSE);

    GtkListItemFactory *grid_factory = gtk_signal_list_item_factory_new();
    g_signal_connect(grid_factory, "setup", G_CALLBACK(oe_grid_factory_setup), ui);
    g_signal_connect(grid_factory, "bind", G_CALLBACK(oe_grid_factory_bind), ui);
    g_signal_connect(grid_factory, "unbind", G_CALLBACK(oe_grid_factory_unbind), ui);
    /* Grid and list share one multi-selection: Ctrl/Shift-click, rubber band, Ctrl+A. */
    ui->grid_selection = GTK_SELECTION_MODEL(gtk_multi_selection_new(
        G_LIST_MODEL(g_object_ref(ui->games_model))
    ));
    ui->list_selection = ui->grid_selection;
    g_signal_connect(
        ui->grid_selection,
        "selection-changed",
        G_CALLBACK(oe_linux_ui_games_selection_changed),
        ui
    );
    GtkWidget *grid = gtk_grid_view_new(ui->grid_selection, grid_factory);
    ui->grid_view = GTK_GRID_VIEW(grid);
    gtk_widget_add_css_class(grid, "game-grid");
    gtk_grid_view_set_enable_rubberband(ui->grid_view, TRUE);
    gtk_grid_view_set_min_columns(ui->grid_view, 1);
    gtk_grid_view_set_max_columns(ui->grid_view, 14);
    /* Touch: a tap opens the game; long-press keeps the context menu. A mouse
     * selects, then double-clicks. */
    gtk_grid_view_set_single_click_activate(ui->grid_view, oe_single_tap(ui));
    g_signal_connect(grid, "activate", G_CALLBACK(oe_linux_ui_grid_activated), ui);
    GtkWidget *grid_scroller = gtk_scrolled_window_new();
    ui->page_adjustments[0] = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(grid_scroller));
    g_signal_connect(ui->page_adjustments[0], "changed", G_CALLBACK(oe_linux_ui_more_changed), ui);
    g_signal_connect(ui->page_adjustments[0], "value-changed", G_CALLBACK(oe_linux_ui_more_changed), ui);
    gtk_scrolled_window_set_policy(
        GTK_SCROLLED_WINDOW(grid_scroller),
        GTK_POLICY_NEVER,
        GTK_POLICY_AUTOMATIC
    );
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(grid_scroller), grid);
    gtk_stack_add_named(GTK_STACK(views), oe_scroll_fade_new(grid_scroller), "grid");
    GtkWidget *sections_scroller = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sections_scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    GtkWidget *console_sections = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(console_sections, 24);gtk_widget_set_margin_end(console_sections, 24);
    gtk_widget_set_margin_bottom(console_sections, 110);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sections_scroller), console_sections);
    ui->sections_box = console_sections;
    ui->sections_adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sections_scroller));
    g_signal_connect(ui->sections_adjustment, "changed", G_CALLBACK(oe_linux_ui_more_changed), ui);
    g_signal_connect(ui->sections_adjustment, "value-changed", G_CALLBACK(oe_linux_ui_more_changed), ui);
    gtk_stack_add_named(GTK_STACK(views), oe_scroll_fade_new(sections_scroller), "sections");
    ui->sections_dirty = TRUE;

    ui->flow_selection = gtk_single_selection_new(
        G_LIST_MODEL(g_object_ref(ui->games_model))
    );
    gtk_single_selection_set_can_unselect(ui->flow_selection, TRUE);
    g_signal_connect(ui->flow_selection, "notify::selected",
                     G_CALLBACK(oe_linux_ui_game_selection_changed), ui);
    static const OECoverFlowCallbacks flow_callbacks = {
        oe_flow_create_art, oe_flow_bind_art, oe_flow_resize_art, oe_flow_activate, oe_flow_context,
        oe_flow_art_texture,
    };
    GtkWidget *flow = oe_cover_flow_new(ui->flow_selection, &flow_callbacks, ui);
    oe_cover_flow_set_size(OE_COVER_FLOW(flow), ui->grid_item_width);
    oe_cover_flow_set_single_tap(OE_COVER_FLOW(flow), oe_single_tap(ui));
    ui->page_adjustments[2] = oe_cover_flow_get_adjustment(OE_COVER_FLOW(flow));
    g_signal_connect(ui->page_adjustments[2], "changed", G_CALLBACK(oe_linux_ui_more_changed), ui);
    g_signal_connect(ui->page_adjustments[2], "value-changed", G_CALLBACK(oe_linux_ui_more_changed), ui);
    ui->flow_view = flow;
    gtk_stack_add_named(GTK_STACK(views), flow, "flow");

    GtkListItemFactory *list_factory = gtk_signal_list_item_factory_new();
    g_signal_connect(list_factory, "setup", G_CALLBACK(oe_list_factory_setup), ui);
    g_signal_connect(list_factory, "bind", G_CALLBACK(oe_list_factory_bind), ui);
    g_signal_connect(list_factory, "unbind", G_CALLBACK(oe_list_factory_unbind), ui);
    GtkWidget *list = gtk_list_view_new(g_object_ref(ui->list_selection), list_factory);
    gtk_list_view_set_enable_rubberband(GTK_LIST_VIEW(list), TRUE);
    ui->list_view = GTK_LIST_VIEW(list);
    gtk_widget_add_css_class(list, "game-list");
    /* The shared inset list: rounded rows and the kit's neutral selection. */
    gtk_widget_add_css_class(list, "navigation-sidebar");
    gtk_list_view_set_show_separators(ui->list_view, FALSE);
    gtk_list_view_set_single_click_activate(ui->list_view, oe_single_tap(ui));
    g_signal_connect(list, "activate", G_CALLBACK(oe_linux_ui_list_activated), ui);
    GtkWidget *list_scroller = gtk_scrolled_window_new();
    ui->page_adjustments[1] = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(list_scroller));
    g_signal_connect(ui->page_adjustments[1], "changed", G_CALLBACK(oe_linux_ui_more_changed), ui);
    g_signal_connect(ui->page_adjustments[1], "value-changed", G_CALLBACK(oe_linux_ui_more_changed), ui);
    gtk_scrolled_window_set_policy(
        GTK_SCROLLED_WINDOW(list_scroller),
        GTK_POLICY_NEVER,
        GTK_POLICY_AUTOMATIC
    );
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(list_scroller), list);
    GtkWidget *list_page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    gtk_box_append(GTK_BOX(list_page), oe_scroll_fade_new(list_scroller));
    gtk_stack_add_named(GTK_STACK(views), list_page, "list");
    gtk_stack_set_visible_child_name(GTK_STACK(views), "grid");

    gtk_stack_add_named(GTK_STACK(content), views, "views");
    gtk_stack_add_named(
        GTK_STACK(content),
        oe_linux_ui_build_empty_library(ui),
        "empty"
    );
    gtk_stack_set_visible_child_name(
        GTK_STACK(content),
        ui->games->len == 0 ? "empty" : "views"
    );
    ui->games_content_stack = GTK_STACK(content);
    GtkDropTarget *drop_target = gtk_drop_target_new(
        GDK_TYPE_FILE_LIST, GDK_ACTION_COPY
    );
    g_signal_connect(
        drop_target, "enter", G_CALLBACK(oe_linux_ui_drop_enter), ui
    );
    g_signal_connect(
        drop_target, "leave", G_CALLBACK(oe_linux_ui_drop_leave), ui
    );
    g_signal_connect(
        drop_target, "drop", G_CALLBACK(oe_linux_ui_drop_files), ui
    );
    gtk_widget_add_controller(content, GTK_EVENT_CONTROLLER(drop_target));
    GtkEventController *menu_keys = gtk_event_controller_key_new();
    g_signal_connect(menu_keys, "key-pressed", G_CALLBACK(oe_linux_ui_context_key), ui);
    gtk_widget_add_controller(content, menu_keys);

    GtkWidget *zoom=gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL,82,240,1);
    ui->zoom_scale=g_object_ref_sink(zoom);
    gtk_range_set_value(GTK_RANGE(zoom),ui->grid_item_width);
    g_signal_connect(zoom,"value-changed",G_CALLBACK(oe_linux_ui_zoom_changed),ui);

    GtkWidget *library_page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    gtk_box_append(GTK_BOX(library_page), content);

    gtk_widget_set_vexpand(content, TRUE);

    GtkWidget *sections = gtk_stack_new();
    ui->library_section_stack = GTK_STACK(sections);
    gtk_stack_set_transition_type(GTK_STACK(sections), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_add_named(GTK_STACK(sections), library_page, "library");
    gtk_stack_add_named(GTK_STACK(sections),oe_build_saved_sessions(ui),"states");
    gtk_stack_add_named(GTK_STACK(sections), oe_build_screenshots(ui), "screenshots");
    gtk_stack_add_named(GTK_STACK(sections), oe_linux_ui_build_section_empty(
        "lumaui-package-symbolic", "Homebrew catalog unavailable",
        "Configure a trusted homebrew catalog before downloading games."), "homebrew");

    GtkWidget *main_content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(main_content), oe_linux_ui_build_header(ui));
    gtk_box_append(GTK_BOX(main_content), sections);
    gtk_widget_set_vexpand(sections, TRUE);
    gtk_stack_set_hhomogeneous(GTK_STACK(sections), FALSE);
    gtk_stack_set_vhomogeneous(GTK_STACK(sections), FALSE);
    LumaWidthWatch *watch = luma_width_watch_get(main_content);
    g_signal_connect(watch, "notify::tier", G_CALLBACK(oe_linux_ui_adapt_library), ui);
    oe_linux_ui_adapt_library(G_OBJECT(watch), NULL, ui);

    if (ui->games->len > 0) oe_selection_only(ui->grid_selection, 0);
    GtkWidget *host = luma_layer_host_new(main_content);
    luma_action_center_attach(ui->library_actions, host);
    return host;
}

/* ---------- Phone: one view control ---------- */
/* One View button in the bar; pressing it grows the bar in place into the three
 * views (the kit's tiles, the chosen one raised) and the cover-size slider. */
static const char *oe_view_icon(const char *key) {
    return g_strcmp0(key, "list") == 0 ? "list" : g_strcmp0(key, "flow") == 0 ? "openemu-cover-flow-symbolic" : "grid-2x2";
}
static void oe_action_view(GSimpleAction *action, GVariant *parameter, gpointer data) {
    (void)action;
    OELinuxUI *ui = data;
    const char *key = g_variant_get_string(parameter, NULL);
    if (ui->view_modes == NULL || g_strcmp0(key, luma_mode_switch_get_current(ui->view_modes)) == 0) return;
    luma_mode_switch_set_current(ui->view_modes, key);
    g_signal_emit_by_name(ui->view_modes, "changed", key);
}
static GtkWidget *oe_library_view_panel(LumaBarItem *item, gpointer data) {
    (void)item;
    OELinuxUI *ui = data;
    const char *current = ui->view_modes ? luma_mode_switch_get_current(ui->view_modes) : "grid";
    GtkWidget *panel = luma_bar_panel_new("View");
    GtkWidget *tiles = luma_bar_tiles_new(3, TRUE, FALSE);
    const char *keys[] = {"grid", "flow", "list"}, *labels[] = {"Grid", "Cover Flow", "List"};
    for (guint i = 0; i < G_N_ELEMENTS(keys); i++) {
        char *action = g_strdup_printf("app.openemu-view::%s", keys[i]);
        luma_bar_tiles_add(tiles, oe_view_icon(keys[i]), labels[i], action, g_strcmp0(current, keys[i]) == 0, FALSE);
        g_free(action);
    }
    gtk_box_append(GTK_BOX(panel), tiles);
    GtkWidget *size = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget *smaller = luma_icon_button_new("zoom-out", "Smaller covers"), *larger = luma_icon_button_new("zoom-in", "Larger covers");
    g_object_set_data(G_OBJECT(smaller), "oe-step", GINT_TO_POINTER(-24));
    g_object_set_data(G_OBJECT(larger), "oe-step", GINT_TO_POINTER(24));
    g_signal_connect(smaller, "clicked", G_CALLBACK(oe_library_size_step), ui);
    g_signal_connect(larger, "clicked", G_CALLBACK(oe_library_size_step), ui);
    GtkWidget *scale = gtk_scale_new(GTK_ORIENTATION_HORIZONTAL, gtk_range_get_adjustment(GTK_RANGE(ui->zoom_scale)));
    gtk_scale_set_draw_value(GTK_SCALE(scale), FALSE);
    gtk_widget_set_hexpand(scale, TRUE);
    gtk_accessible_update_property(GTK_ACCESSIBLE(scale), GTK_ACCESSIBLE_PROPERTY_LABEL, "Cover size", -1);
    gtk_widget_set_margin_start(size, 12); gtk_widget_set_margin_end(size, 12);
    gtk_widget_set_margin_top(size, 8); gtk_widget_set_margin_bottom(size, 12);
    gtk_box_append(GTK_BOX(size), smaller); gtk_box_append(GTK_BOX(size), scale); gtk_box_append(GTK_BOX(size), larger);
    gtk_box_append(GTK_BOX(panel), size);
    return panel;
}
/* The Library picker as the bar growing in place (a floating menu did nothing
 * under touch on the phone). */
static GtkWidget *oe_library_browse_panel(LumaBarItem *item, gpointer data) {
    (void)item;
    OELinuxUI *ui = data;
    const char *keys[] = {"library", "states", "screenshots", "homebrew"};
    const char *names[] = {"Library", "Save states", "Screenshots", "Homebrew"};
    const char *icons[] = {"library", "openemu-save-symbolic", "camera", "package"};
    const char *current = ui->section_modes ? luma_mode_switch_get_current(ui->section_modes) : "library";
    GtkWidget *panel = luma_bar_panel_new("Browse");
    for (guint i = 0; i < G_N_ELEMENTS(keys); i++) {
        char *action = g_strdup_printf("app.openemu-section::%s", keys[i]);
        GtkWidget *row = luma_bar_panel_add_row(panel, icons[i], names[i], action, FALSE);
        luma_bar_panel_row_set_state(row, FALSE, g_strcmp0(current, keys[i]) == 0);
        g_free(action);
    }
    return panel;
}

static void oe_linux_ui_player_stop_now(OELinuxUI *ui) {
    if (!ui->showing_game) return;
    if (ui->callbacks.game_closed != NULL)
        ui->callbacks.game_closed(ui->callbacks.context);
    if (ui->player_window != NULL)
        gtk_widget_set_visible(GTK_WIDGET(ui->player_window), FALSE);
    oe_stage_hide(ui);
    ui->showing_game = FALSE;
}

static void oe_linux_ui_player_stop(GtkButton *button, gpointer user_data) {
    OELinuxUI *ui = user_data;
    (void)button;
    if (!ui->showing_game || oe_player_host(ui) == NULL) return;
    /* The application decides whether to ask first (oe_linux_ui_ask_quick_save). */
    if (ui->callbacks.game_closed != NULL)
        ui->callbacks.game_closed(ui->callbacks.context);
}

static void oe_linux_ui_game_action(OELinuxUI *ui, const char *id, OELinuxUIGameActionKind kind) {
    if (ui->callbacks.game_action_requested != NULL)
        ui->callbacks.game_action_requested(ui->callbacks.context, id != NULL ? id : "", kind, 0);
}

/* The kit's save sheet sizes its words for its own sentences; these keep the
 * same balanced wrapping for ours. */
static void oe_sheet_words(GtkLabel *label, const char *text, int limit) {
    gtk_label_set_label(label, text);
    const glong length = g_utf8_strlen(text, -1);
    const glong lines = MAX(1, (length + limit - 1) / limit);
    gtk_label_set_max_width_chars(label, (int)MIN(limit, (length + lines - 1) / lines + 2));
}

/* In tablet and phone presentation the window runs under the shell's status bar
 * and has no title row: a sheet that hangs from the top of the window (the kit's
 * desktop posture, which it picks from the window's width) starts below the status
 * inset instead of under the clock. A sheet in the bar's place is unchanged: its
 * margins wrap it and it is placed from the bottom. */
static void oe_sheet_clear_status(GtkWidget *sheet, GtkWindow *window) {
    const int inset = LUMA_IS_APPLICATION_WINDOW(window)
        ? luma_application_window_get_status_inset(LUMA_APPLICATION_WINDOW(window)) : 0;
    gtk_widget_set_margin_top(sheet, MAX(0, inset));
}

static void oe_linux_ui_quick_save_answered(LumaSaveSheet *sheet, LumaSaveChoice choice,
                                            LumaSaveDocument *document, GFile *destination,
                                            gpointer user_data) {
    OELinuxUI *ui = user_data;
    (void)document;
    (void)destination;
    if (choice == LUMA_SAVE_CHOICE_CANCEL) {
        oe_linux_ui_game_action(ui, NULL, OE_LINUX_UI_GAME_CLOSE_CANCELLED);
        return;
    }
    const gboolean save = choice == LUMA_SAVE_CHOICE_SAVE;
    /* The quick save is written after the window goes; the sheet closes with it. */
    if (save) luma_save_sheet_finish_save(sheet, NULL);
    oe_linux_ui_game_action(ui, NULL, save ? OE_LINUX_UI_GAME_SAVE_AND_CLOSE
                                           : OE_LINUX_UI_GAME_CLOSE_WITHOUT_SAVING);
    if (ui->player_window != NULL)
        gtk_widget_set_visible(GTK_WIDGET(ui->player_window), FALSE);
    oe_stage_hide(ui);
    ui->showing_game = FALSE;
}

void oe_linux_ui_ask_quick_save(OELinuxUI *ui, const char *title, const char *detail, int quitting) {
    if (ui != NULL && oe_tv_get_active(ui->tv)) { /* a TV quits with a quick save, which Resume continues */
        if (ui->callbacks.game_action_requested != NULL)
            ui->callbacks.game_action_requested(ui->callbacks.context, "", OE_LINUX_UI_GAME_SAVE_AND_CLOSE, 0);
        return;
    }
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) return;
    if (ui->shell_closing && quitting) {
        /* The shell closed the window: the answer is "save", at once. */
        oe_linux_ui_game_action(ui, NULL, OE_LINUX_UI_GAME_SAVE_AND_CLOSE);
        if (ui->player_window != NULL) gtk_widget_set_visible(GTK_WIDGET(ui->player_window), FALSE);
        oe_stage_hide(ui);
        ui->showing_game = FALSE;
        return;
    }
    GtkWindow *window = ui->showing_game && ui->player_window != NULL ? GTK_WINDOW(ui->player_window)
                                                                     : GTK_WINDOW(ui->window);
    if (window == NULL) return;
    /* One question at a time: a second close request while it is up changes nothing. */
    if (luma_save_sheet_get_for_window(window) != NULL) return;
    LumaSaveDocument *game = luma_save_document_new(title != NULL && title[0] ? title : "This game");
    LumaSaveSheet *sheet = luma_save_sheet_new(&game, 1, quitting != 0);
    g_object_unref(game);
    oe_sheet_words(luma_save_sheet_get_title_label(sheet),
                   quitting ? "Quick save before quitting?" : "Quick save before closing?", 42);
    if (detail != NULL && detail[0]) {
        oe_sheet_words(luma_save_sheet_get_body_label(sheet), detail, 34);
        gtk_accessible_update_property(GTK_ACCESSIBLE(luma_save_sheet_get_card(sheet)),
                                       GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, detail, -1);
    }
    g_signal_connect(sheet, "response", G_CALLBACK(oe_linux_ui_quick_save_answered), ui);
    oe_sheet_clear_status(GTK_WIDGET(sheet), window);
    luma_save_sheet_present(sheet, window);
    g_object_unref(sheet);
}

static void oe_linux_ui_continue_answered(LumaSaveSheet *sheet, LumaSaveChoice choice,
                                          LumaSaveDocument *document, GFile *destination,
                                          gpointer user_data) {
    OELinuxUI *ui = user_data;
    (void)document;
    (void)destination;
    const char *game = g_object_get_data(G_OBJECT(sheet), "oe-game");
    /* Continue resumes the quick save; Start Over (the kit's extra choice, or the
     * older kit's second button) starts from the game's own save; Cancel, a swipe
     * down or a tap outside starts nothing. */
    /* LUMA_SAVE_CHOICE_OTHER (4) is the newer kit's extra choice; DISCARD is the
     * older kit's second button relabelled. Anything else is Cancel. */
    const int other = 4;
    if (choice != LUMA_SAVE_CHOICE_SAVE && choice != LUMA_SAVE_CHOICE_DISCARD && (int)choice != other) {
        oe_linux_ui_game_action(ui, game, OE_LINUX_UI_GAME_CONTINUE_CANCELLED);
        return;
    }
    const gboolean quick = choice == LUMA_SAVE_CHOICE_SAVE;
    if (quick) luma_save_sheet_finish_save(sheet, NULL);
    oe_linux_ui_game_action(ui, game, quick ? OE_LINUX_UI_GAME_CONTINUE_QUICK_SAVE
                                            : OE_LINUX_UI_GAME_START_IN_GAME_SAVE);
}

void oe_linux_ui_ask_continue(OELinuxUI *ui, const char *game_id, const char *title,
                              const char *detail, const char *preview_path) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying) || ui->window == NULL || game_id == NULL) return;
    if (oe_tv_get_active(ui->tv)) { /* a TV asks nothing: Play starts, Resume continues */
        if (ui->callbacks.game_action_requested != NULL)
            ui->callbacks.game_action_requested(ui->callbacks.context, game_id, oe_tv_continue_answer(ui->tv), 0);
        return;
    }
    GtkWindow *window = GTK_WINDOW(ui->window);
    if (luma_save_sheet_get_for_window(window) != NULL) return;
    LumaSaveDocument *game = luma_save_document_new(title != NULL && title[0] ? title : "This game");
    LumaSaveSheet *sheet = luma_save_sheet_new(&game, 1, FALSE);
    g_object_unref(game);
    g_object_set_data_full(G_OBJECT(sheet), "oe-game", g_strdup(game_id), g_free);
    oe_sheet_words(luma_save_sheet_get_title_label(sheet), "Continue from your quick save?", 42);
    if (detail != NULL && detail[0]) {
        oe_sheet_words(luma_save_sheet_get_body_label(sheet), detail, 40);
        gtk_accessible_update_property(GTK_ACCESSIBLE(luma_save_sheet_get_card(sheet)),
                                       GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, detail, -1);
    }
    gtk_button_set_label(luma_save_sheet_get_primary_button(sheet), "Continue");
    /* Cancel stays Cancel: dismissing the sheet must never pick a way to start. Start
     * Over is a choice of its own: the kit's extra choice where it has one (newer
     * kits, found at run time: the app also runs on older platforms), else the
     * sheet's second button relabelled (it answers DISCARD; no save is discarded). */
    /* The newer kit's declaration (luma-save-sheet.h): the button it adds, transfer
     * none; called once, before the sheet is presented. */
    GtkButton *(*add_choice)(LumaSaveSheet *, const char *) =
        (GtkButton *(*)(LumaSaveSheet *, const char *))dlsym(RTLD_DEFAULT, "luma_save_sheet_add_choice");
    GtkButton *discard = luma_save_sheet_get_discard_button(sheet);
    if (add_choice != NULL && add_choice(sheet, "Start Over") != NULL) {
        gtk_widget_set_visible(GTK_WIDGET(discard), FALSE);
    } else {
        gtk_button_set_label(discard, "Start Over");
        gtk_widget_remove_css_class(GTK_WIDGET(discard), "destructive-action");
        gtk_widget_remove_css_class(GTK_WIDGET(discard), "danger");
        gtk_widget_set_visible(GTK_WIDGET(discard), TRUE);
    }
    GtkWidget *card = luma_save_sheet_get_card(sheet);
    GtkWidget *mark = gtk_widget_get_first_child(card);
    if (preview_path != NULL && preview_path[0] && g_file_test(preview_path, G_FILE_TEST_IS_REGULAR)) {
        /* The quick save's own picture stands where the sheet shows its document. */
        GtkWidget *picture = gtk_picture_new_for_filename(preview_path);
        gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_CONTAIN);
        gtk_picture_set_can_shrink(GTK_PICTURE(picture), TRUE);
        gtk_widget_set_overflow(picture, GTK_OVERFLOW_HIDDEN);
        gtk_widget_add_css_class(picture, "openemu-continue-shot");
        gtk_accessible_update_property(GTK_ACCESSIBLE(picture), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                       "Quick save picture", -1);
        /* As wide as a handheld screen at twice its size; the picture keeps its shape. */
        GtkWidget *frame = adw_clamp_new();
        adw_clamp_set_maximum_size(ADW_CLAMP(frame), 240);
        adw_clamp_set_tightening_threshold(ADW_CLAMP(frame), 240);
        adw_clamp_set_child(ADW_CLAMP(frame), picture);
        gtk_box_insert_child_after(GTK_BOX(card), frame, mark);
        if (mark != NULL) gtk_widget_set_visible(mark, FALSE);
    }
    g_signal_connect(sheet, "response", G_CALLBACK(oe_linux_ui_continue_answered), ui);
    oe_sheet_clear_status(GTK_WIDGET(sheet), window);
    luma_save_sheet_present(sheet, window);
    g_object_unref(sheet);
}

static void oe_linux_ui_undo_pressed(LumaToast *toast, gpointer user_data) {
    (void)toast;
    oe_linux_ui_game_action(user_data, NULL, OE_LINUX_UI_GAME_UNDO_QUICK_SAVE);
}

void oe_linux_ui_show_undo_toast(OELinuxUI *ui, const char *message) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying) || message == NULL) return;
    GtkWidget *where = ui->showing_game ? ui->player_toast_overlay : ui->toast_overlay;
    if (where == NULL) return;
    LumaToast *toast = luma_toast_show_with_undo(where, message, "saved");
    if (toast != NULL) g_signal_connect(toast, "undo", G_CALLBACK(oe_linux_ui_undo_pressed), ui);
}

static void oe_linux_ui_player_pause(GtkButton *button, gpointer user_data) {
    OELinuxUI *ui = user_data;
    ui->auto_paused = FALSE;
    ui->game_paused = !ui->game_paused;
    luma_icon_button_set_active(GTK_BUTTON(button),ui->game_paused);
    gtk_button_set_child(GTK_BUTTON(button),luma_ui_icon_new(ui->game_paused ? OE_PLAY_GLYPH : OE_PAUSE_GLYPH));
    if (ui->callbacks.game_paused != NULL)
        ui->callbacks.game_paused(ui->callbacks.context, ui->game_paused);
}

static void oe_linux_ui_player_reset_response(
    AdwAlertDialog *dialog,
    const char *response,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)dialog;
    if (g_strcmp0(response, "restart") == 0 && ui->callbacks.game_reset != NULL)
        ui->callbacks.game_reset(ui->callbacks.context);
}

static void oe_linux_ui_player_reset(GtkButton *button, gpointer user_data) {
    OELinuxUI *ui = user_data;
    (void)button;
    if (!ui->showing_game || oe_player_host(ui) == NULL) return;
    AdwAlertDialog *dialog = ADW_ALERT_DIALOG(adw_alert_dialog_new(
        "Restart This Game?",
        "Unsaved progress since the last save state will be lost."
    ));
    adw_alert_dialog_add_responses(
        dialog, "cancel", "Cancel", "restart", "Restart", NULL
    );
    adw_alert_dialog_set_close_response(dialog, "cancel");
    adw_alert_dialog_set_response_appearance(
        dialog, "restart", ADW_RESPONSE_DESTRUCTIVE
    );
    g_signal_connect(
        dialog, "response", G_CALLBACK(oe_linux_ui_player_reset_response), ui
    );
    adw_dialog_present(ADW_DIALOG(dialog), oe_player_host(ui));
}

static void oe_save_requested(OELinuxUI *ui) {
    ui->save_pending = TRUE;
    g_clear_object(&ui->save_thumbnail);
    if (ui->skin_view != NULL && oe_skin_active(ui)) ui->save_thumbnail = oe_skin_view_get_frame(OE_SKIN_VIEW(ui->skin_view));
}
/* Replace the quick save (the one the close prompt and Continue use). */
static void oe_linux_ui_player_save(GtkButton *button, gpointer user_data) {
    OELinuxUI *ui = user_data;
    (void)button;
    if (ui->callbacks.save_state_requested == NULL) return;
    oe_save_requested(ui);
    ui->callbacks.save_state_requested(ui->callbacks.context);
}
/* A new snapshot beside the others. */
static void oe_linux_ui_player_snapshot(OELinuxUI *ui) {
    if (ui->callbacks.game_action_requested == NULL) return;
    oe_save_requested(ui);
    ui->callbacks.game_action_requested(ui->callbacks.context, "", OE_LINUX_UI_GAME_NEW_SNAPSHOT, 0);
}

static void oe_linux_ui_player_load_save(GtkButton *button, gpointer user_data) {
    OELinuxUI *ui = user_data;
    const char *identifier = g_object_get_data(G_OBJECT(button), "oe-save-id");
    char *identifier_copy = g_strdup(identifier);
    GtkWidget *popover = gtk_widget_get_ancestor(
        GTK_WIDGET(button), GTK_TYPE_POPOVER
    );
    if (identifier_copy != NULL &&
        ui->callbacks.load_save_state_requested != NULL) {
        ui->callbacks.load_save_state_requested(
            ui->callbacks.context, identifier_copy
        );
    }
    if (popover != NULL) {
        gtk_popover_popdown(GTK_POPOVER(popover));
    }
    g_free(identifier_copy);
    oe_linux_ui_player_reveal_hud(ui);
}

static void oe_linux_ui_rebuild_save_menu(OELinuxUI *ui) {
    if(ui->player_save_menu)luma_floating_menu_close(ui->player_save_menu);
}
static void oe_action_save_now(GSimpleAction *action,GVariant *parameter,gpointer data) {
    (void)action;(void)parameter;oe_linux_ui_player_save(NULL,data);
}
static void oe_action_load_saved(GSimpleAction *action,GVariant *parameter,gpointer data) {
    (void)action;OELinuxUI *ui=data;
    if(ui->callbacks.load_save_state_requested)ui->callbacks.load_save_state_requested(ui->callbacks.context,g_variant_get_string(parameter,NULL));
}
static void oe_action_snapshot(GSimpleAction *action,GVariant *parameter,gpointer data) {
    (void)action;(void)parameter;oe_linux_ui_player_snapshot(data);
}
/* Save grows the bar in place: a new snapshot, the quick save, and the snapshots
 * to go back to. The game's own (battery) save needs nothing: it writes itself. */
static GtkWidget *oe_player_save_panel(LumaBarItem *item,gpointer data) {
    (void)item;OELinuxUI *ui=data;
    GtkWidget *panel=luma_bar_panel_new("Save");
    luma_bar_panel_add_row(panel,"camera","New snapshot","app.openemu-snapshot",FALSE);
    gboolean quick=FALSE;
    for(guint i=0;i<ui->save_states->len;i++){OESaveStateCopy *saved=g_ptr_array_index(ui->save_states,i);if(g_strcmp0(saved->name,"Quick save")==0)quick=TRUE;}
    luma_bar_panel_add_row(panel,"openemu-save-symbolic",quick?"Replace quick save":"Quick save","app.openemu-save-now",FALSE);
    if(ui->save_states->len)luma_bar_panel_add_heading(panel,"Go back to");
    for(guint i=0;i<ui->save_states->len && i<6;i++) {
        OESaveStateCopy *saved=g_ptr_array_index(ui->save_states,i);
        GVariant *target=g_variant_ref_sink(g_variant_new_string(saved->identifier));
        char *action=g_action_print_detailed_name("app.openemu-load-saved",target);g_variant_unref(target);
        char *label=g_strdup_printf("%s · %s",saved->name,saved->timestamp);
        luma_bar_panel_add_row(panel,"history",label,action,FALSE);g_free(label);g_free(action);
    }
    luma_bar_panel_add_heading(panel,"Your in-game save is kept as the game writes it.");
    return panel;
}

static void oe_linux_ui_player_volume(GtkRange *range, gpointer user_data) {
    OELinuxUI *ui = user_data;
    const double volume=gtk_range_get_value(range);
    ui->game_muted = volume <= 0.001;
    if (!ui->game_muted) ui->player_last_volume = volume;
    if (ui->player_mute_button != NULL) {
        g_signal_handlers_block_by_func(
            ui->player_mute_button, oe_linux_ui_player_mute, ui
        );
        luma_icon_button_set_active(GTK_BUTTON(ui->player_mute_button),ui->game_muted);
        gtk_button_set_child(GTK_BUTTON(ui->player_mute_button),luma_ui_icon_new(ui->game_muted ? "volume-x" : "volume-2"));
        g_signal_handlers_unblock_by_func(
            ui->player_mute_button, oe_linux_ui_player_mute, ui
        );
    }
    if (ui->callbacks.volume_changed != NULL)
        ui->callbacks.volume_changed(ui->callbacks.context, volume);
}

static void oe_linux_ui_player_mute(GtkButton *button, gpointer user_data) {
    OELinuxUI *ui = user_data;
    (void)button;
    if (ui->player_volume_scale == NULL) return;
    gtk_range_set_value(
        ui->player_volume_scale,
        ui->game_muted ? MAX(ui->player_last_volume,0.20) : 0.0
    );
}

static void oe_linux_ui_player_options(GtkButton *button, gpointer user_data) {
    OELinuxUI *ui = user_data;
    (void)button;
    g_action_group_activate_action(
        G_ACTION_GROUP(ui->application), "openemu-settings", NULL
    );
}

static void oe_linux_ui_player_screenshot(GtkButton *button, gpointer user_data) {
    OELinuxUI *ui = user_data;
    (void)button;
    if (ui->callbacks.screenshot_requested != NULL)
        ui->callbacks.screenshot_requested(ui->callbacks.context);
}

static gboolean oe_linux_ui_player_hide_hud(gpointer user_data) {
    OELinuxUI *ui = user_data;
    const gboolean save_open = ui->player_save_menu != NULL && luma_floating_menu_get_is_open(ui->player_save_menu);
    const gboolean options_open = ui->player_actions != NULL &&
        luma_action_center_get_grown(ui->player_actions) != NULL;
    /* Ask where the pointer is: a leave GTK never delivered (the pointer went
     * straight off the window) left the remembered flag set and the HUD up. */
    /* A touch leaves the emulated pointer where it lifted: over a skin on a touch
     * screen that says nothing about a hand on the bar. */
    const gboolean touch_skin = oe_skin_active(ui) && (ui->fullscreen_mobile || ui->touch_mode);
    const gboolean over = !touch_skin && ui->player_hud_motion != NULL &&
        gtk_event_controller_motion_contains_pointer(GTK_EVENT_CONTROLLER_MOTION(ui->player_hud_motion));
    ui->player_pointer_over_controls = over;
    if (over || save_open || options_open) {
        return G_SOURCE_CONTINUE;
    }
    ui->player_hud_hide_source_id = 0;
    if (ui->player_actions != NULL && ui->showing_game)
        oe_player_hud_shown(ui, FALSE);
    return G_SOURCE_REMOVE;
}

static void oe_linux_ui_player_controls_enter(
    GtkEventControllerMotion *controller,
    double x,
    double y,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)controller;
    (void)x;
    (void)y;
    ui->player_pointer_over_controls = TRUE;
    oe_linux_ui_player_reveal_hud(ui);
}

static void oe_linux_ui_player_controls_leave(
    GtkEventControllerMotion *controller,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)controller;
    ui->player_pointer_over_controls = FALSE;
    oe_linux_ui_player_reveal_hud(ui);
}

/* The HUD fades instead of leaving the layout: hiding it under a still pointer
 * made GTK report a crossing that revealed it again, so it flickered. Hidden, it
 * takes no pointer events. */
static void oe_player_hud_shown(OELinuxUI *ui, gboolean shown) {
    GtkWidget *hud = GTK_WIDGET(ui->player_actions);
    gtk_widget_set_visible(hud, TRUE);
    gtk_widget_set_can_target(hud, shown);
    if (shown) gtk_widget_remove_css_class(hud, "oe-hud-hidden");
    else gtk_widget_add_css_class(hud, "oe-hud-hidden");
    /* Over a skin the bar tucks down into a small handle while you play, so it
     * never sits on the controls; the handle, Menu or a swipe up brings it back. */
    const gboolean tuck = oe_skin_active(ui);
    if (tuck) gtk_widget_add_css_class(hud, "oe-hud-tuck");
    else gtk_widget_remove_css_class(hud, "oe-hud-tuck");
    if (luma_ui_reduced_motion()) gtk_widget_add_css_class(hud, "oe-reduced-motion");
    else gtk_widget_remove_css_class(hud, "oe-reduced-motion");
    if (ui->hud_handle != NULL) gtk_widget_set_visible(ui->hud_handle, tuck && !shown && ui->stage_shown);
}
static void oe_hud_handle_clicked(GtkButton *button, gpointer data) {
    (void)button;
    oe_linux_ui_player_reveal_hud(data);
}

/* Any press inside the in-game bar starts its tuck-away time again: it never
 * goes while a hand is using it (and an open panel holds it, see hide_hud). */
static gboolean oe_player_hud_touched(GtkEventControllerLegacy *controller, GdkEvent *event, gpointer data) {
    (void)controller;
    OELinuxUI *ui = data;
    const GdkEventType type = gdk_event_get_event_type(event);
    if (type != GDK_TOUCH_BEGIN && type != GDK_TOUCH_END && type != GDK_BUTTON_PRESS && type != GDK_BUTTON_RELEASE) return FALSE;
    if (ui->player_hud_hide_source_id != 0 && ui->save_feedback_id == 0) oe_linux_ui_player_reveal_hud(ui);
    return FALSE;
}
static void oe_linux_ui_player_reveal_hud(OELinuxUI *ui) {
    if (ui->player_actions == NULL) return;
    if (oe_tv_get_active(ui->tv)) { oe_player_hud_shown(ui, FALSE); return; } /* the TV's in-game menu instead */
    if (ui->player_hud_hide_source_id != 0)
        g_source_remove(ui->player_hud_hide_source_id);
    oe_player_hud_shown(ui, TRUE);
    /* Over a skin the bar always tucks away again: it must not sit on the controls. */
    ui->player_hud_hide_source_id = ui->hud_auto_hide || oe_skin_active(ui)
        ? g_timeout_add(oe_skin_active(ui) ? 3000 : 1800, oe_linux_ui_player_hide_hud, ui)
        : 0;
}

/* The pointer left the game: the HUD goes soon, not after the full delay. */
static void oe_linux_ui_player_pointer_left(OELinuxUI *ui) {
    if (ui->player_actions == NULL || !ui->hud_auto_hide) return;
    if (ui->player_hud_hide_source_id != 0) g_source_remove(ui->player_hud_hide_source_id);
    ui->player_hud_hide_source_id = g_timeout_add(300, oe_linux_ui_player_hide_hud, ui);
}

static void oe_linux_ui_player_motion(
    GtkEventControllerMotion *controller,
    double x,
    double y,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)controller;
    /* A skin is touched to play; only its Menu brings the bar up. */
    if (oe_skin_active(ui)) return;
    if (fabs(x - ui->player_pointer_x) + fabs(y - ui->player_pointer_y) < 3) return;
    ui->player_pointer_x = x;
    ui->player_pointer_y = y;
    oe_linux_ui_player_reveal_hud(ui);
}

/* Tablet and phone play full screen. The posture is read live: in a sandbox the
 * shell's answer arrives through the Settings portal after start-up, and a tablet
 * can turn into a laptop while a game runs. */
static gboolean oe_handheld_posture(OELinuxUI *ui) {
    if (ui->fullscreen_mobile) return TRUE;
    const char *experience = ui->tv_context != NULL ? luma_context_get_experience(ui->tv_context) : NULL;
    return g_strcmp0(experience, "tablet") == 0 || g_strcmp0(experience, "mobile") == 0;
}
/* Full screen, the window drops the kit's tablet frame (top band, gutter, island
 * corners) and the phone status inset: the picture runs to the screen edges. */
static void oe_window_drop_frame(GtkWidget *window, gboolean full) {
    if (!LUMA_IS_APPLICATION_WINDOW(window)) return;
    luma_application_window_set_edge_to_edge(LUMA_APPLICATION_WINDOW(window), full);
    luma_application_window_set_phone_bleed(LUMA_APPLICATION_WINDOW(window), full);
}
/* Full screen for play. A runtime with set_immersive (LumaUI C level 21) also hides
 * the shell's status and home bars; older ones take plain full screen, which the
 * shell already gives the whole output. Looked up at run time, like the shape lock. */
static void oe_window_set_play_full(GtkWindow *window, gboolean full) {
    static void (*immersive)(LumaApplicationWindow *, gboolean) = NULL;
    static gsize resolved = 0;
    if (g_once_init_enter(&resolved)) {
        immersive = (void (*)(LumaApplicationWindow *, gboolean))dlsym(RTLD_DEFAULT, "luma_application_window_set_immersive");
        g_once_init_leave(&resolved, 1);
    }
    if (immersive != NULL && LUMA_IS_APPLICATION_WINDOW(window)) immersive(LUMA_APPLICATION_WINDOW(window), full);
    else if (full) gtk_window_fullscreen(window);
    else gtk_window_unfullscreen(window);
}
/* The window that shows the game: the player window, or on a phone the library
 * window under its stage. A TV keeps its own full screen. */
static void oe_play_fullscreen_sync(OELinuxUI *ui) {
    GtkWindow *window = ui->player_window != NULL ? GTK_WINDOW(ui->player_window)
                      : ui->stage != NULL && ui->window != NULL ? GTK_WINDOW(ui->window) : NULL;
    if (window == NULL || oe_tv_get_active(ui->tv)) return;
    const gboolean want = ui->showing_game && oe_handheld_posture(ui);
    if (want && !gtk_window_is_fullscreen(window)) {
        ui->play_fullscreened = TRUE;
        oe_window_set_play_full(window, TRUE);
    } else if (!want && ui->play_fullscreened) {
        ui->play_fullscreened = FALSE;
        oe_window_set_play_full(window, FALSE);
    }
}
static void oe_play_posture_changed(GObject *context, GParamSpec *property, gpointer data) {
    (void)context;
    (void)property;
    oe_play_fullscreen_sync(data);
}
static void oe_linux_ui_player_fullscreen(GtkButton *button, gpointer user_data) {
    OELinuxUI *ui = user_data;
    (void)button;
    if (ui->player_window == NULL) return;
    if (gtk_window_is_fullscreen(GTK_WINDOW(ui->player_window))) gtk_window_unfullscreen(GTK_WINDOW(ui->player_window));
    else gtk_window_fullscreen(GTK_WINDOW(ui->player_window));
}
/* Fullscreen is the game alone: no title bar, no frame gutter, no island corners
 * (a TV, a projector). Follows the window state, however it was entered. */
static void oe_linux_ui_player_fullscreen_changed(GObject *window, GParamSpec *property, gpointer user_data) {
    OELinuxUI *ui = user_data;
    (void)property;
    const gboolean full = gtk_window_is_fullscreen(GTK_WINDOW(window));
    GtkWidget *bar = luma_application_window_get_title_bar(LUMA_APPLICATION_WINDOW(window));
    GtkWidget *toolbar = bar != NULL ? gtk_widget_get_ancestor(bar, ADW_TYPE_TOOLBAR_VIEW) : NULL;
    if (toolbar != NULL) adw_toolbar_view_set_reveal_top_bars(ADW_TOOLBAR_VIEW(toolbar), !full);
    if (full) gtk_widget_add_css_class(GTK_WIDGET(window), "openemu-fullscreen");
    else gtk_widget_remove_css_class(GTK_WIDGET(window), "openemu-fullscreen");
    oe_window_drop_frame(GTK_WIDGET(window), full);
    if (!full) ui->play_fullscreened = FALSE;
    if (ui->player_fit != NULL) gtk_widget_queue_resize(ui->player_fit);
    if (ui->player_fullscreen_button != NULL) {
        gtk_button_set_child(GTK_BUTTON(ui->player_fullscreen_button), luma_ui_icon_new(full ? OE_FULLSCREEN_EXIT_GLYPH : OE_FULLSCREEN_GLYPH));
        gtk_widget_set_tooltip_text(ui->player_fullscreen_button, full ? "Exit Full Screen" : "Enter Full Screen");
    }
}

static void oe_touch_input(void *context,uint64_t generation,const char *control,int pressed) {
    OELinuxUI *ui=context;
    if (!g_atomic_int_get(&ui->destroying) && ui->callbacks.touch_input!=NULL)
        ui->callbacks.touch_input(ui->callbacks.context,generation,control,pressed);
}
static void oe_linux_ui_refresh_touch(OELinuxUI *ui) {
    if (ui->touch_controls==NULL) return;
    OETouchControl *items=g_new0(OETouchControl,ui->controls->len);
    size_t count=0;
    for (guint i=0;i<ui->controls->len;i++) {
        OEControlCopy *control=g_ptr_array_index(ui->controls,i);
        if (g_strcmp0(control->system_identifier,ui->touch_system)==0 && control->device_kind==OE_LINUX_UI_INPUT_KEYBOARD && control->player==0)
            items[count++]=(OETouchControl){control->control_identifier,control->control_label};
    }
    oe_touch_controls_set_model(ui->touch_controls,items,count,ui->touch_generation);g_free(items);
    gboolean pad=FALSE;
    for (guint i=0;i<ui->input_devices->len;i++) {
        OEInputDeviceCopy *device=g_ptr_array_index(ui->input_devices,i);
        if (device->kind==OE_LINUX_UI_INPUT_GAMEPAD && device->player==0) pad=TRUE;
    }
    oe_touch_controls_set_available(ui->touch_controls,!pad && ui->touch_system!=NULL && !oe_skin_active(ui));
}
void oe_linux_ui_set_touch_system(OELinuxUI *ui,const char *system,uint64_t generation) {
    if (ui==NULL || g_atomic_int_get(&ui->destroying)) return;
    g_assert(g_thread_self()==ui->owner_thread);
    char *copy=g_strdup(system);g_free(ui->touch_system);ui->touch_system=copy;ui->touch_generation=generation;
    oe_linux_ui_refresh_touch(ui);
    oe_tv_sync_controls(ui);
}
static GtkWidget *oe_player_panel(LumaBarItem *item, gpointer data) {
    OELinuxUI *ui=data;
    (void)item;
    return ui->player_options_panel;
}
static GtkWidget *oe_player_audio_panel(LumaBarItem *item, gpointer data) {
    OELinuxUI *ui=data;
    (void)item;
    return ui->player_audio_panel;
}
static void oe_player_volume_label(GtkRange *range, gpointer data) {
    char percent[16];
    g_snprintf(percent,sizeof(percent),"%.0f%%",100*gtk_range_get_value(range));
    gtk_label_set_text(GTK_LABEL(data),percent);
}

/* ---------- Phone skins ---------- */
static gboolean oe_skin_active(OELinuxUI *ui) {
    return ui->skin_set && ui->stage_overlay != NULL && ui->skin_view != NULL && oe_skin_view_has_skin(OE_SKIN_VIEW(ui->skin_view));
}
static void oe_player_bar_notice(OELinuxUI *ui, const char *icon, const char *text, const char *emphasis, GdkTexture *picture);
/* A short line in the in-game bar ("Saved", with the snapshot's picture): the bar
 * comes up, says it, and goes back to its actions. */
static gboolean oe_player_notice_done(gpointer data) {
    OELinuxUI *ui = data;
    ui->save_feedback_id = 0;
    oe_player_show_bar(ui);
    if (ui->showing_game) oe_linux_ui_player_reveal_hud(ui);
    return G_SOURCE_REMOVE;
}
static void oe_player_bar_notice(OELinuxUI *ui, const char *icon, const char *text, const char *emphasis, GdkTexture *picture) {
    if (ui->player_actions == NULL || !ui->showing_game) return;
    g_clear_handle_id(&ui->player_hud_hide_source_id, g_source_remove);
    g_clear_handle_id(&ui->save_feedback_id, g_source_remove);
    oe_player_hud_shown(ui, TRUE);
    LumaBarItem *item;
    if (picture != NULL) {
        /* A small picture of the moment saved, the size of a bar glyph's well. */
        GtkWidget *thumb = gtk_image_new_from_paintable(GDK_PAINTABLE(picture));
        gtk_image_set_pixel_size(GTK_IMAGE(thumb), 40);
        gtk_widget_set_halign(thumb, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(thumb, GTK_ALIGN_CENTER);
        gtk_widget_set_overflow(thumb, GTK_OVERFLOW_HIDDEN);
        gtk_widget_add_css_class(thumb, "oe-save-thumb");
        gtk_accessible_update_property(GTK_ACCESSIBLE(thumb), GTK_ACCESSIBLE_PROPERTY_LABEL, "Snapshot picture", -1);
        item = luma_bar_item_new_widget(thumb);
    } else item = luma_bar_item_new_action(icon, NULL, NULL);
    LumaBarItem *context = luma_bar_item_new_context(icon, text, emphasis, FALSE);
    LumaBarItem *items[] = {item};
    luma_action_center_show_bar(ui->player_actions, items, 1, context);
    g_object_unref(item);
    g_object_unref(context);
    ui->save_feedback_id = g_timeout_add(2200, oe_player_notice_done, ui);
}
static void oe_player_saved_feedback(OELinuxUI *ui, const char *name) {
    oe_player_bar_notice(ui, "check", "Saved {}", name, ui->save_thumbnail);
    g_clear_object(&ui->save_thumbnail);
}
static void oe_player_show_bar(OELinuxUI *ui) {
    if (ui->player_actions == NULL || ui->bar_items[0] == NULL) return;
    if (ui->save_feedback_id != 0) return; /* the notice gives the bar back when it is done */
    /* The phone player has no window to make full screen; a skinned game adds Skin. */
    LumaBarItem *items[G_N_ELEMENTS(ui->bar_items)];
    guint n = 0;
    for (guint i = 0; i < 5; i++) items[n++] = ui->bar_items[i];
    if (ui->stage_overlay == NULL) items[n++] = ui->bar_items[5];
    if (oe_skin_active(ui)) items[n++] = ui->bar_items[6];
    luma_action_center_show_bar(ui->player_actions, items, n, NULL);
}
static GtkWidget *oe_player_skin_panel(LumaBarItem *item, gpointer data) {
    (void)item;
    return ((OELinuxUI *)data)->player_skin_panel;
}
static void oe_skin_command(OELinuxUI *ui, guint command, const char *target, const char *key, const char *text, double x, double y) {
    if (!g_atomic_int_get(&ui->destroying) && ui->callbacks.skin_command != NULL)
        ui->callbacks.skin_command(ui->callbacks.context, command, target, key, text, x, y);
}
typedef struct OESkinFileRequest {OELinuxUI *ui; guint command;} OESkinFileRequest;
static void oe_skin_file_chosen(GObject *source, GAsyncResult *result, gpointer data) {
    OESkinFileRequest *request = data;
    gboolean save = request->command == OE_LINUX_UI_SKIN_EXPORT || request->command == OE_LINUX_UI_SKIN_EXPORT_CSS;
    GFile *file = save ? gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, NULL)
                       : gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, NULL);
    if (file != NULL) {
        char *path = g_file_get_path(file);
        if (path != NULL) oe_skin_command(request->ui, request->command, NULL, NULL, path, 0, 0);
        g_free(path);
        g_object_unref(file);
    }
    oe_linux_ui_unref(request->ui);
    g_free(request);
}
static void oe_player_skin_row(GtkButton *row, gpointer data) {
    OELinuxUI *ui = data;
    guint command = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(row), "oe-skin-action"));
    if (command != OE_LINUX_UI_SKIN_IMPORT && command != OE_LINUX_UI_SKIN_EXPORT &&
        command != OE_LINUX_UI_SKIN_EXPORT_CSS && command != OE_LINUX_UI_SKIN_IMPORT_CSS) {
        oe_skin_command(ui, command, NULL, NULL, NULL, 0, 0);
        return;
    }
    gboolean css = command == OE_LINUX_UI_SKIN_EXPORT_CSS || command == OE_LINUX_UI_SKIN_IMPORT_CSS;
    GtkFileDialog *dialog = gtk_file_dialog_new();
    GtkFileFilter *filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, css ? "Skin tokens (CSS)" : "OpenLator skins");
    gtk_file_filter_add_pattern(filter, css ? "*.css" : "*.olskin.json");
    GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
    g_list_store_append(filters, filter);
    gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
    g_object_unref(filters);
    g_object_unref(filter);
    gtk_file_dialog_set_modal(dialog, TRUE);
    OESkinFileRequest *request = g_new0(OESkinFileRequest, 1);
    request->ui = oe_linux_ui_ref(ui);
    request->command = command;
    GtkWindow *parent = GTK_WINDOW(ui->player_window != NULL ? GTK_WIDGET(ui->player_window) : GTK_WIDGET(ui->window));
    if (command == OE_LINUX_UI_SKIN_EXPORT || command == OE_LINUX_UI_SKIN_EXPORT_CSS) {
        gtk_file_dialog_set_title(dialog, css ? "Export Skin Tokens" : "Export Skin");
        gtk_file_dialog_set_initial_name(dialog, css ? "skin-tokens.css" : "skin.olskin.json");
        gtk_file_dialog_save(dialog, parent, NULL, oe_skin_file_chosen, request);
    } else {
        gtk_file_dialog_set_title(dialog, css ? "Import Skin Tokens" : "Import Skin");
        gtk_file_dialog_open(dialog, parent, NULL, oe_skin_file_chosen, request);
    }
    g_object_unref(dialog);
}
static void oe_skin_input(void *context, uint64_t generation, const char *control, int pressed) {
    OELinuxUI *ui = context;
    if (!g_atomic_int_get(&ui->destroying) && ui->callbacks.touch_input != NULL)
        ui->callbacks.touch_input(ui->callbacks.context, generation, control, pressed);
}
static void oe_skin_pointer(void *context, uint64_t generation, uint32_t screen, double x, double y, int pressed) {
    OELinuxUI *ui = context;
    if (!g_atomic_int_get(&ui->destroying) && ui->callbacks.skin_pointer != NULL)
        ui->callbacks.skin_pointer(ui->callbacks.context, generation, screen, x, y, pressed);
}
static void oe_skin_stick(void *context, uint64_t generation, const char *part, double x, double y, int active) {
    OELinuxUI *ui = context;
    if (!g_atomic_int_get(&ui->destroying) && ui->callbacks.skin_stick != NULL)
        ui->callbacks.skin_stick(ui->callbacks.context, generation, part, x, y, active);
}
static void oe_skin_menu(void *context) {
    OELinuxUI *ui = context;
    /* Menu brings up the player's action bar: the in-game menu. */
    oe_linux_ui_player_reveal_hud(ui);
}
static GtkWidget *oe_skin_ensure_view(OELinuxUI *ui) {
    if (ui->skin_view == NULL) {
        ui->skin_view = g_object_ref_sink(oe_skin_view_new());
        gtk_widget_set_visible(ui->skin_view, FALSE);
        OESkinViewCallbacks callbacks = {.context = ui, .input = oe_skin_input, .pointer = oe_skin_pointer, .menu = oe_skin_menu, .stick = oe_skin_stick};
        oe_skin_view_set_callbacks(OE_SKIN_VIEW(ui->skin_view), &callbacks);
    }
    return ui->skin_view;
}
/* The skin replaces the plain picture and touch buttons only on the phone stage. */
static void oe_skin_apply_mode(OELinuxUI *ui) {
    gboolean active = oe_skin_active(ui);
    if (ui->skin_view != NULL) gtk_widget_set_visible(ui->skin_view, active);
    if (ui->video_aspect != NULL) gtk_widget_set_visible(GTK_WIDGET(ui->video_aspect), !active);
    if (ui->frame_placeholder != NULL && active) gtk_widget_set_visible(ui->frame_placeholder, FALSE);
    if (ui->game_viewport != NULL) {
        if (active) gtk_widget_add_css_class(ui->game_viewport, "oe-skin-active");
        else gtk_widget_remove_css_class(ui->game_viewport, "oe-skin-active");
        /* The skin underneath draws the picture; the empty game surface stays clear of it. */
        gtk_widget_set_opacity(ui->game_viewport, active ? 0 : 1);
    }
    oe_player_show_bar(ui);
}

static GtkWidget *oe_linux_ui_build_game_page(OELinuxUI *ui) {
    GtkWidget *overlay = gtk_overlay_new();
    GtkWidget *viewport=luma_island_new(GTK_ORIENTATION_VERTICAL);
    gtk_widget_set_overflow(viewport,GTK_OVERFLOW_HIDDEN);
    gtk_widget_add_css_class(viewport,"embedded");
    gtk_box_append(GTK_BOX(viewport),overlay);
    GtkWidget *toast = luma_layer_host_new(viewport);
    GtkWidget *gl_area = gtk_gl_area_new();
    GtkWidget *placeholder = gtk_label_new("Waiting for video…");
    gtk_label_set_ellipsize(GTK_LABEL(placeholder),PANGO_ELLIPSIZE_END);

    gtk_widget_add_css_class(overlay, "game-surface");
    gtk_widget_set_hexpand(gl_area, TRUE);
    gtk_widget_set_vexpand(gl_area, TRUE);
    gtk_gl_area_set_required_version(GTK_GL_AREA(gl_area), 3, 0);
    gtk_gl_area_set_allowed_apis(GTK_GL_AREA(gl_area), GDK_GL_API_GL | GDK_GL_API_GLES);
    gtk_gl_area_set_has_depth_buffer(GTK_GL_AREA(gl_area), FALSE);
    gtk_gl_area_set_has_stencil_buffer(GTK_GL_AREA(gl_area), FALSE);
    gtk_gl_area_set_auto_render(GTK_GL_AREA(gl_area), FALSE);
    gtk_widget_set_focusable(gl_area, TRUE);
    gtk_accessible_update_property(GTK_ACCESSIBLE(gl_area), GTK_ACCESSIBLE_PROPERTY_LABEL, "Game", -1);
    g_signal_connect(gl_area, "realize", G_CALLBACK(oe_gl_area_realized), ui);
    g_signal_connect(gl_area, "unrealize", G_CALLBACK(oe_gl_area_unrealized), ui);
    g_signal_connect(gl_area, "render", G_CALLBACK(oe_gl_area_rendered), ui);
    gtk_widget_add_css_class(placeholder, "frame-placeholder");
    gtk_widget_set_halign(placeholder, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(placeholder, GTK_ALIGN_CENTER);
    GtkWidget *video_clip=luma_island_new(GTK_ORIENTATION_VERTICAL);
    gtk_widget_set_overflow(video_clip,GTK_OVERFLOW_HIDDEN);
    gtk_widget_add_css_class(video_clip,"embedded");
    gtk_box_append(GTK_BOX(video_clip),gl_area);
    GtkWidget *aspect=gtk_aspect_frame_new(.5,.5,(float)ui->texture_aspect,FALSE);
    ui->video_aspect=GTK_ASPECT_FRAME(aspect);
    gtk_aspect_frame_set_child(ui->video_aspect,video_clip);
    gtk_overlay_set_child(GTK_OVERLAY(overlay),aspect);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), placeholder);

    GSimpleAction *save_action=g_simple_action_new("openemu-save-now",NULL);
    g_signal_connect(save_action,"activate",G_CALLBACK(oe_action_save_now),ui);g_action_map_add_action(G_ACTION_MAP(ui->application),G_ACTION(save_action));g_object_unref(save_action);
    GSimpleAction *load_action=g_simple_action_new("openemu-load-saved",G_VARIANT_TYPE_STRING);
    g_signal_connect(load_action,"activate",G_CALLBACK(oe_action_load_saved),ui);g_action_map_add_action(G_ACTION_MAP(ui->application),G_ACTION(load_action));g_object_unref(load_action);
    GSimpleAction *snapshot_action=g_simple_action_new("openemu-snapshot",NULL);
    g_signal_connect(snapshot_action,"activate",G_CALLBACK(oe_action_snapshot),ui);g_action_map_add_action(G_ACTION_MAP(ui->application),G_ACTION(snapshot_action));g_object_unref(snapshot_action);
    GtkWidget *hud = luma_action_center_new(NULL);
    gtk_widget_add_css_class(hud, "oe-hud");
    /* OpenEmu's own HUD quits a game with a power glyph; Luma's shared media transport
     * fills play and pause (Lucide geometry, see docs/source-register.md). */
    GtkWidget *stop = luma_icon_button_new("power", "Quit Game");
    GtkWidget *pause = luma_icon_button_new(OE_PAUSE_GLYPH,"Pause Game");
    GtkWidget *options_panel = luma_bar_panel_new(NULL);
    GtkWidget *reset = luma_bar_panel_add_row(options_panel,"rotate-ccw","Restart game",NULL,FALSE);
    LumaBarItem *save=luma_bar_item_new_action("openemu-save-symbolic",NULL,NULL);
    luma_bar_item_set_tooltip(save,"Save game");
    luma_bar_item_set_panel(save,"game-save",oe_player_save_panel,ui,NULL);
    GtkWidget *screenshot = luma_bar_panel_add_row(options_panel,"camera","Take screenshot",NULL,FALSE);
    GtkWidget *mute = luma_icon_button_new("volume-2","Mute Audio");
    GtkWidget *volume = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL,0,1,.01);
    gtk_accessible_update_property(GTK_ACCESSIBLE(volume),GTK_ACCESSIBLE_PROPERTY_LABEL,"Volume",-1);
    GtkWidget *fullscreen = luma_icon_button_new(OE_FULLSCREEN_GLYPH,"Full Screen");
    GtkWidget *settings = luma_bar_panel_add_row(options_panel,"settings-2","Settings",NULL,FALSE);


    gtk_widget_set_tooltip_text(mute, "Mute Audio");

    gtk_widget_set_tooltip_text(fullscreen, "Enter Full Screen");
    gtk_widget_add_css_class(hud, "player-hud");
    gtk_widget_set_halign(hud, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(hud, GTK_ALIGN_END);

    gtk_range_set_value(GTK_RANGE(volume),1);
    gtk_scale_set_draw_value(GTK_SCALE(volume), FALSE);
    gtk_widget_set_size_request(volume, 92, -1);
    GtkWidget *audio_panel=luma_bar_panel_new("Volume");
    GtkWidget *audio_row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,12);
    GtkWidget *percent=gtk_label_new("100%");
    luma_ui_apply_type(percent,"caption");
    gtk_label_set_width_chars(GTK_LABEL(percent),4);
    gtk_widget_set_hexpand(volume,TRUE);
    gtk_widget_set_margin_start(audio_row,12);
    gtk_widget_set_margin_end(audio_row,12);
    gtk_widget_set_margin_top(audio_row,8);
    gtk_widget_set_margin_bottom(audio_row,12);
    gtk_box_append(GTK_BOX(audio_row),mute);
    gtk_box_append(GTK_BOX(audio_row),volume);
    gtk_box_append(GTK_BOX(audio_row),percent);
    gtk_box_append(GTK_BOX(audio_panel),audio_row);
    g_signal_connect(volume,"value-changed",G_CALLBACK(oe_player_volume_label),percent);
    ui->player_options_panel=g_object_ref_sink(options_panel);
    ui->player_audio_panel=g_object_ref_sink(audio_panel);
    LumaBarItem *more=luma_bar_item_new_action("ellipsis",NULL,NULL);
    luma_bar_item_set_tooltip(more,"Game options");
    luma_bar_item_set_panel(more,"game-options",oe_player_panel,ui,NULL);
    LumaBarItem *audio=luma_bar_item_new_action("volume-2",NULL,NULL);
    luma_bar_item_set_tooltip(audio,"Volume");
    luma_bar_item_set_panel(audio,"game-audio",oe_player_audio_panel,ui,NULL);
    /* Skin…: the running skin's own menu (phone player only). */
    GtkWidget *skin_panel=luma_bar_panel_new("Skin");
    struct {const char *icon,*label;guint action;} skin_rows[]={
        {"square-pen","Edit Layout",OE_LINUX_UI_SKIN_EDIT},
        {"download","Import Skin…",OE_LINUX_UI_SKIN_IMPORT},
        {"upload","Export Skin…",OE_LINUX_UI_SKIN_EXPORT},
        {"copy","Copy Skin Tokens",OE_LINUX_UI_SKIN_COPY_CSS},
        {"upload","Export Skin Tokens…",OE_LINUX_UI_SKIN_EXPORT_CSS},
        {"download","Import Skin Tokens…",OE_LINUX_UI_SKIN_IMPORT_CSS},
        {"rotate-ccw","Reset to Default",OE_LINUX_UI_SKIN_RESET}};
    for(guint i=0;i<G_N_ELEMENTS(skin_rows);i++){
        GtkWidget *row=luma_bar_panel_add_row(skin_panel,skin_rows[i].icon,skin_rows[i].label,NULL,FALSE);
        g_object_set_data(G_OBJECT(row),"oe-skin-action",GUINT_TO_POINTER(skin_rows[i].action));
        g_signal_connect(row,"clicked",G_CALLBACK(oe_player_skin_row),ui);
    }
    ui->player_skin_panel=g_object_ref_sink(skin_panel);
    LumaBarItem *skin=luma_bar_item_new_action("palette",NULL,NULL);
    luma_bar_item_set_tooltip(skin,"Skin");
    luma_bar_item_set_panel(skin,"game-skin",oe_player_skin_panel,ui,NULL);
    LumaBarItem *items[]={luma_bar_item_new_widget(stop),luma_bar_item_new_widget(pause),
        save,audio,more,luma_bar_item_new_widget(fullscreen),skin};
    for(guint i=0;i<G_N_ELEMENTS(items);i++){g_clear_object(&ui->bar_items[i]);ui->bar_items[i]=items[i];}
    ui->player_actions = LUMA_ACTION_CENTER(hud);
    g_signal_connect(hud, "grown-changed", G_CALLBACK(oe_bar_grown_changed), ui);
    oe_player_show_bar(ui);
    luma_action_center_attach(LUMA_ACTION_CENTER(hud),toast);
    g_signal_connect(stop, "clicked", G_CALLBACK(oe_linux_ui_player_stop), ui);
    g_signal_connect(pause, "clicked", G_CALLBACK(oe_linux_ui_player_pause), ui);
    g_signal_connect(reset, "clicked", G_CALLBACK(oe_linux_ui_player_reset), ui);
    g_signal_connect(settings, "clicked", G_CALLBACK(oe_linux_ui_player_options), ui);
    g_signal_connect(screenshot, "clicked", G_CALLBACK(oe_linux_ui_player_screenshot), ui);
    g_signal_connect(mute, "clicked", G_CALLBACK(oe_linux_ui_player_mute), ui);
    g_signal_connect(volume, "value-changed", G_CALLBACK(oe_linux_ui_player_volume), ui);
    g_signal_connect(fullscreen, "clicked", G_CALLBACK(oe_linux_ui_player_fullscreen), ui);
    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "motion", G_CALLBACK(oe_linux_ui_player_motion), ui);
    g_signal_connect_swapped(motion, "leave", G_CALLBACK(oe_linux_ui_player_pointer_left), ui);
    gtk_widget_add_controller(overlay, motion);
    GtkGesture *game_press = gtk_gesture_click_new();
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(game_press), GTK_PHASE_CAPTURE);
    g_signal_connect(game_press, "pressed", G_CALLBACK(oe_game_pressed), ui);
    gtk_widget_add_controller(gl_area, GTK_EVENT_CONTROLLER(game_press));
    GtkEventController *controls_motion = gtk_event_controller_motion_new();
    g_signal_connect(
        controls_motion, "enter",
        G_CALLBACK(oe_linux_ui_player_controls_enter), ui
    );
    g_signal_connect(
        controls_motion, "leave",
        G_CALLBACK(oe_linux_ui_player_controls_leave), ui
    );
    gtk_widget_add_controller(hud, controls_motion);
    GtkEventController *hud_presses = gtk_event_controller_legacy_new();
    gtk_event_controller_set_propagation_phase(hud_presses, GTK_PHASE_CAPTURE);
    g_signal_connect(hud_presses, "event", G_CALLBACK(oe_player_hud_touched), ui);
    gtk_widget_add_controller(hud, hud_presses);
    ui->player_hud_motion = controls_motion;
    ui->player_hud = hud;
    ui->player_actions = LUMA_ACTION_CENTER(hud);
    ui->player_pause_button = pause;
    ui->player_mute_button = mute;
    ui->player_fullscreen_button = fullscreen;
    ui->player_volume_scale = GTK_RANGE(volume);
    ui->player_save_item = save;
    ui->player_screenshot_button = screenshot;
    luma_bar_item_set_sensitive(save, ui->save_available);
    gtk_widget_set_sensitive(screenshot, ui->save_available);
    oe_linux_ui_rebuild_save_menu(ui);
    ui->gl_area = GTK_GL_AREA(gl_area);
    ui->frame_placeholder = placeholder;
    ui->player_toast_overlay = toast;
    ui->game_overlay = overlay;
    ui->game_viewport = viewport;
    /* With the picture hidden under a skin the overlay has no main child to expand
     * it; the game area still takes all the room it is given. */
    gtk_widget_set_hexpand(overlay, TRUE);
    gtk_widget_set_vexpand(overlay, TRUE);
    ui->touch_controls=oe_touch_controls_new(toast,ui->touch_mode,oe_touch_input,ui);
    oe_skin_apply_mode(ui);
    oe_linux_ui_refresh_touch(ui);
    return oe_touch_controls_widget(ui->touch_controls);
}

static void oe_library_section_picked(GtkButton *button,gpointer data) {
    OELinuxUI *ui=data;
    const char *key=g_object_get_data(G_OBJECT(button),"oe-section");
    luma_mode_switch_set_current(ui->section_modes,key);
    oe_linux_ui_section_changed(ui->section_modes,key,ui);
}
static void oe_action_section(GSimpleAction *action,GVariant *parameter,gpointer data) {
    (void)action;OELinuxUI *ui=data;const char *key=g_variant_get_string(parameter,NULL);
    luma_mode_switch_set_current(ui->section_modes,key);oe_linux_ui_section_changed(ui->section_modes,key,ui);
}
static void oe_remove_selected_response(AdwAlertDialog *dialog,const char *response,gpointer data) {
    OELinuxUI *ui=data;
    if(g_strcmp0(response,"remove")!=0 || ui->callbacks.game_action_requested==NULL) return;
    char **ids=g_object_get_data(G_OBJECT(dialog),"oe-game-ids");
    for(guint i=0;ids && ids[i];i++)
        ui->callbacks.game_action_requested(ui->callbacks.context,ids[i],OE_LINUX_UI_GAME_REMOVE_FROM_LIBRARY,0);
    oe_selection_only(ui->grid_selection,GTK_INVALID_LIST_POSITION);
}
static void oe_action_remove_selected(GSimpleAction *action,GVariant *parameter,gpointer data) {
    (void)action;(void)parameter;OELinuxUI *ui=data;
    if(ui->grid_selection==NULL || ui->window==NULL) return;
    GtkBitset *set=gtk_selection_model_get_selection(ui->grid_selection);
    GPtrArray *ids=g_ptr_array_new();
    GtkBitsetIter iter;guint position;
    for(gboolean more=gtk_bitset_iter_init_first(&iter,set,&position);more;more=gtk_bitset_iter_next(&iter,&position)) {
        OEGameCopy *game=oe_game_at(ui,position);
        if(game) g_ptr_array_add(ids,g_strdup(game->identifier));
    }
    gtk_bitset_unref(set);
    if(ids->len==0){g_ptr_array_free(ids,TRUE);return;}
    g_ptr_array_add(ids,NULL);
    const guint count=ids->len-1;
    char *heading=g_strdup_printf(count==1 ? "Remove %u game from Library?" : "Remove %u games from Library?",count);
    AdwAlertDialog *dialog=ADW_ALERT_DIALOG(adw_alert_dialog_new(heading,"They will be removed from OpenLator. Their ROM files stay on disk."));
    g_free(heading);
    adw_alert_dialog_add_responses(dialog,"cancel","Cancel","remove","Remove",NULL);
    adw_alert_dialog_set_close_response(dialog,"cancel");
    adw_alert_dialog_set_response_appearance(dialog,"remove",ADW_RESPONSE_DESTRUCTIVE);
    g_object_set_data_full(G_OBJECT(dialog),"oe-game-ids",g_ptr_array_free(ids,FALSE),(GDestroyNotify)g_strfreev);
    g_signal_connect(dialog,"response",G_CALLBACK(oe_remove_selected_response),ui);
    adw_dialog_present(ADW_DIALOG(dialog),GTK_WIDGET(ui->window));
}
static void oe_action_select_none(GSimpleAction *action,GVariant *parameter,gpointer data) {
    (void)action;(void)parameter;OELinuxUI *ui=data;
    guint keep=oe_selection_primary(ui,ui->grid_selection);
    oe_selection_only(ui->grid_selection,keep);
}
static void oe_library_browse(LumaBarItem *item,gpointer data) {
    OELinuxUI *ui=data;LumaFloatingMenu *menu=LUMA_FLOATING_MENU(luma_floating_menu_new("Browse"));
    const char *keys[]={"library","states","screenshots","homebrew"};
    const char *names[]={"Library","Save states","Screenshots","Homebrew"};
    const char *icons[]={"library","openemu-save-symbolic","camera","package"};
    for(guint i=0;i<G_N_ELEMENTS(keys);i++) {
        char *action=g_strdup_printf("app.openemu-section::%s",keys[i]);
        luma_floating_menu_add_item(menu,names[i],icons[i],NULL,NULL,action,g_strcmp0(luma_mode_switch_get_current(ui->section_modes),keys[i])==0);g_free(action);
    }
    luma_floating_menu_set_picker(menu,TRUE);luma_floating_menu_set_align(menu,LUMA_FLOAT_ALIGN_START);
    luma_floating_menu_popup(menu,luma_bar_item_get_active_control(item));
}
static void oe_library_size_step(GtkButton *button,gpointer data) {
    OELinuxUI *ui=data;
    GtkRange *range=GTK_RANGE(ui->zoom_scale);
    gtk_range_set_value(range,gtk_range_get_value(range)+GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button),"oe-step")));
}
/* The action center's row of actions (the bar at rest). */
static GtkWidget *oe_action_bar_row(GtkWidget *center) {
    for(GtkWidget *bar=gtk_widget_get_first_child(center);bar;bar=gtk_widget_get_next_sibling(bar))
        for(GtkWidget *c=gtk_widget_get_first_child(bar);c;c=gtk_widget_get_next_sibling(c))
            if(gtk_widget_has_css_class(c,"lumaui-ac-row"))return c;
    return NULL;
}
/* Photos sizes its grid with a slider between zoom glyphs; the panel is built once
 * and kept, like the player's volume panel. */
static GtkWidget *oe_library_size_panel(LumaBarItem *item,gpointer data) {
    (void)item;OELinuxUI *ui=data;
    GtkWidget *panel=g_object_get_data(G_OBJECT(ui->library_actions),"oe-size-panel");
    /* A grown bar keeps its closed width: the panel asks for exactly the closed row's
     * width less the panel slot's padding (4 a side, as the row's), so the bar neither
     * widens nor narrows (kits up to 1.luma.149 grow bars to a fixed 380 or more). */
    GtkWidget *bar_row=oe_action_bar_row(GTK_WIDGET(ui->library_actions));
    const int panel_width=bar_row!=NULL && gtk_widget_get_width(bar_row)>0 ? gtk_widget_get_width(bar_row)-8 : -1;
    if(panel){gtk_widget_set_size_request(panel,panel_width,-1);return panel;}
    panel=luma_bar_panel_new("Cover size");
    gtk_widget_set_size_request(panel,panel_width,-1);
    GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,12);
    GtkWidget *smaller=luma_icon_button_new("zoom-out","Smaller covers"),*larger=luma_icon_button_new("zoom-in","Larger covers");
    g_object_set_data(G_OBJECT(smaller),"oe-step",GINT_TO_POINTER(-24));
    g_object_set_data(G_OBJECT(larger),"oe-step",GINT_TO_POINTER(24));
    g_signal_connect(smaller,"clicked",G_CALLBACK(oe_library_size_step),ui);
    g_signal_connect(larger,"clicked",G_CALLBACK(oe_library_size_step),ui);
    gtk_scale_set_draw_value(GTK_SCALE(ui->zoom_scale),FALSE);
    gtk_widget_set_hexpand(ui->zoom_scale,TRUE);
    gtk_widget_set_size_request(ui->zoom_scale,160,-1);
    gtk_accessible_update_property(GTK_ACCESSIBLE(ui->zoom_scale),GTK_ACCESSIBLE_PROPERTY_LABEL,"Cover size",-1);
    gtk_widget_set_margin_start(row,12);gtk_widget_set_margin_end(row,12);
    gtk_widget_set_margin_top(row,8);gtk_widget_set_margin_bottom(row,12);
    gtk_box_append(GTK_BOX(row),smaller);gtk_box_append(GTK_BOX(row),ui->zoom_scale);gtk_box_append(GTK_BOX(row),larger);
    gtk_box_append(GTK_BOX(panel),row);
    g_object_set_data_full(G_OBJECT(ui->library_actions),"oe-size-panel",g_object_ref_sink(panel),g_object_unref);
    return panel;
}
static void oe_library_actions(OELinuxUI *ui,gboolean library) {
    /* A picker's button names what is showing (Notes' "Text ⌄"), so opening the
     * menu can never relabel it. */
    const char *keys[]={"library","states","screenshots","homebrew"};
    const char *names[]={"Library","Save states","Screenshots","Homebrew"};
    const char *icons[]={"library","openemu-save-symbolic","camera","package"};
    const char *current=ui->section_modes ? luma_mode_switch_get_current(ui->section_modes) : NULL;
    guint shown=0;
    for(guint i=0;i<G_N_ELEMENTS(keys);i++) if(g_strcmp0(current,keys[i])==0) shown=i;
    const guint selected=library ? oe_selection_count(ui->grid_selection) : 0;
    /* Selecting another game leaves the bar as it is: rebuilding it on every click
     * made the bar flash. It changes only with the section or the selection count. */
    const gboolean phone=oe_phone_layout(ui);
    /* Phone: views live in the top-right island, not the bar. */
    char *key=g_strdup_printf("%u:%d:%u:%d:%s",shown,library,selected>1?selected:0,phone,
                              phone && ui->view_modes ? luma_mode_switch_get_current(ui->view_modes) : "");
    if(g_strcmp0(key,ui->library_bar_key)==0){g_free(key);return;}
    g_free(ui->library_bar_key);ui->library_bar_key=key;
    LumaBarItem *browse=luma_bar_item_new_action(icons[shown],names[shown],NULL);
    /* Not the kit's compact picker: that caps the button while a panel is open and
     * squeezed "Library" to an ellipsis. */
    luma_bar_item_set_dropdown(browse,TRUE,FALSE);luma_bar_item_set_keep_label(browse,TRUE);luma_bar_item_set_tooltip(browse,"Browse");
    if(phone) luma_bar_item_set_panel(browse,"browse",oe_library_browse_panel,ui,NULL);
    else g_signal_connect(browse,"activated",G_CALLBACK(oe_library_browse),ui);
    LumaBarItem *items[5]={browse};guint count=1;
    if(selected>1) {
        /* Several games: the bar becomes what applies to all of them (LumaUI's bar
         * changes in place rather than opening a dialog to choose). */
        g_object_unref(browse);
        char number[16];g_snprintf(number,sizeof(number),"%u",selected);
        LumaBarItem *context=luma_bar_item_new_context("square-check","{} selected",number,FALSE);
        items[0]=luma_bar_item_new_action("trash-2","Remove…","app.openemu-remove-selected");
        luma_bar_item_set_danger(items[0],TRUE);
        items[1]=luma_bar_item_new_separator();
        items[2]=luma_bar_item_new_action("x","Done","app.openemu-select-none");
        count=3;
        luma_action_center_show_bar(ui->library_actions,items,count,context);
        for(guint i=0;i<count;i++)g_object_unref(items[i]);
        g_object_unref(context);
        return;
    }
    if(library && phone) {
        /* The Luma phone bar: only actions in thumb reach; the views are one button
         * that grows the bar in place. */
        const char *view=ui->view_modes ? luma_mode_switch_get_current(ui->view_modes) : "grid";
        LumaBarItem *views=luma_bar_item_new_action(oe_view_icon(view),NULL,NULL);
        luma_bar_item_set_tooltip(views,"View");
        luma_bar_item_set_panel(views,"views",oe_library_view_panel,ui,NULL);
        items[count++]=views;
        items[count++]=luma_bar_item_new_action("plus","Import","app.openemu-add-games");
        luma_bar_item_set_primary(items[count-1],TRUE);
    } else if(library) {
        /* Photos sizes its grid with zoom glyphs; "scaling" read as "open elsewhere". */
        LumaBarItem *size=luma_bar_item_new_action("zoom-in",NULL,NULL);
        luma_bar_item_set_tooltip(size,"Cover size");luma_bar_item_set_panel(size,"size",oe_library_size_panel,ui,NULL);
        items[count++]=g_object_ref(ui->library_modes_item);items[count++]=size;
        items[count++]=luma_bar_item_new_separator();items[count++]=luma_bar_item_new_action("plus","Import","app.openemu-add-games");
        luma_bar_item_set_primary(items[count-1],TRUE);
    }
    luma_action_center_show_bar(ui->library_actions,items,count,NULL);
    for(guint i=0;i<count;i++)g_object_unref(items[i]);
}
static GtkWidget *oe_linux_ui_build_header(OELinuxUI *ui) {
    ui->section_modes=LUMA_MODE_SWITCH(g_object_ref_sink(luma_mode_switch_new("Library section")));
    const char *keys[]={"library","states","screenshots","homebrew"};
    const char *labels[]={"Library","Save states","Screenshots","Homebrew"};
    const char *icons[]={"library","openemu-save-symbolic","camera","package"};
    for(guint i=0;i<G_N_ELEMENTS(keys);i++) luma_mode_switch_add(ui->section_modes,keys[i],labels[i],icons[i]);
    g_signal_connect(ui->section_modes,"changed",G_CALLBACK(oe_linux_ui_section_changed),ui);
    GtkWidget *modes=luma_mode_switch_new("Library view");ui->view_modes=LUMA_MODE_SWITCH(g_object_ref_sink(modes));
    luma_mode_switch_add(ui->view_modes,"grid","Grid","grid-2x2");
    luma_mode_switch_add(ui->view_modes,"flow","Cover Flow","openemu-cover-flow-symbolic");
    luma_mode_switch_add(ui->view_modes,"list","List","list");
    luma_mode_switch_set_icon_only(ui->view_modes,TRUE);
    g_signal_connect(modes,"changed",G_CALLBACK(oe_linux_ui_view_changed),ui);
    /* Photos' page head: a title-1 title with the shared trail bar's meta under it. */
    GtkWidget *heading=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);
    GtkWidget *title=gtk_label_new("All Games"),*meta=luma_navigation_trail_bar_new(FALSE);
    luma_ui_apply_type(title,"title-1");
    gtk_label_set_xalign(GTK_LABEL(title),0);
    gtk_label_set_ellipsize(GTK_LABEL(title),PANGO_ELLIPSIZE_END);
    gtk_box_append(GTK_BOX(heading),title);gtk_box_append(GTK_BOX(heading),meta);
    gtk_widget_set_margin_start(heading,24);gtk_widget_set_margin_end(heading,24);
    gtk_widget_set_margin_top(heading,20);gtk_widget_set_margin_bottom(heading,20);
    ui->header_title=GTK_LABEL(title);ui->library_meta=LUMA_NAVIGATION_TRAIL_BAR(meta);
    oe_linux_ui_update_game_count(ui);
    g_clear_pointer(&ui->library_bar_key, g_free);
    ui->library_actions=LUMA_ACTION_CENTER(luma_action_center_new(NULL));
    g_signal_connect(ui->library_actions,"grown-changed",G_CALLBACK(oe_bar_grown_changed),ui);
    ui->library_modes_item=luma_bar_item_new_modes(ui->view_modes);
    GSimpleAction *remove_selected=g_simple_action_new("openemu-remove-selected",NULL);
    g_signal_connect(remove_selected,"activate",G_CALLBACK(oe_action_remove_selected),ui);
    g_action_map_add_action(G_ACTION_MAP(ui->application),G_ACTION(remove_selected));g_object_unref(remove_selected);
    GSimpleAction *select_none=g_simple_action_new("openemu-select-none",NULL);
    g_signal_connect(select_none,"activate",G_CALLBACK(oe_action_select_none),ui);
    g_action_map_add_action(G_ACTION_MAP(ui->application),G_ACTION(select_none));g_object_unref(select_none);
    GSimpleAction *section_action=g_simple_action_new("openemu-section",G_VARIANT_TYPE_STRING);
    g_signal_connect(section_action,"activate",G_CALLBACK(oe_action_section),ui);
    g_action_map_add_action(G_ACTION_MAP(ui->application),G_ACTION(section_action));g_object_unref(section_action);
    GSimpleAction *view_action=g_simple_action_new("openemu-view",G_VARIANT_TYPE_STRING);
    g_signal_connect(view_action,"activate",G_CALLBACK(oe_action_view),ui);
    g_action_map_add_action(G_ACTION_MAP(ui->application),G_ACTION(view_action));g_object_unref(view_action);
    oe_library_actions(ui,TRUE);
    if(ui->saved_sessions_stack)luma_action_center_attach_scroller(ui->library_actions,GTK_SCROLLED_WINDOW(g_object_get_data(G_OBJECT(ui->saved_sessions_stack),"oe-saved-scroll")));
    if(ui->screenshots_stack)luma_action_center_attach_scroller(ui->library_actions,GTK_SCROLLED_WINDOW(g_object_get_data(G_OBJECT(ui->screenshots_stack),"oe-screenshots-scroll")));
    return heading;
}

static GtkWidget *oe_linux_ui_build_error_banner(OELinuxUI *ui) {
    GtkWidget *revealer = gtk_revealer_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *icon = luma_ui_icon_new("circle-alert");
    GtkWidget *label = gtk_label_new(NULL);
    GtkWidget *dismiss = oe_icon_button("lumaui-x-symbolic", "Dismiss Error");

    gtk_revealer_set_transition_type(
        GTK_REVEALER(revealer),
        GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN
    );
    gtk_widget_add_css_class(box, "openemu-error");
    gtk_widget_set_hexpand(label, TRUE);
    gtk_widget_set_halign(label, GTK_ALIGN_FILL);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_box_append(GTK_BOX(box), icon);
    gtk_box_append(GTK_BOX(box), label);
    gtk_box_append(GTK_BOX(box), dismiss);
    gtk_revealer_set_child(GTK_REVEALER(revealer), box);
    g_signal_connect(dismiss, "clicked", G_CALLBACK(oe_linux_ui_error_dismissed), ui);
    ui->error_revealer = GTK_REVEALER(revealer);
    ui->error_label = GTK_LABEL(label);
    return revealer;
}

static GtkWidget *oe_linux_ui_build_status_bar(OELinuxUI *ui) {
    GtkWidget *revealer = gtk_revealer_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
    GtkWidget *spinner = gtk_spinner_new();
    GtkWidget *label = gtk_label_new(NULL);

    gtk_revealer_set_transition_type(
        GTK_REVEALER(revealer),
        GTK_REVEALER_TRANSITION_TYPE_SLIDE_UP
    );
    gtk_widget_add_css_class(box, "openemu-status");
    gtk_widget_set_hexpand(label, TRUE);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_box_append(GTK_BOX(box), spinner);
    gtk_box_append(GTK_BOX(box), label);
    gtk_revealer_set_child(GTK_REVEALER(revealer), box);
    ui->status_revealer = GTK_REVEALER(revealer);
    ui->status_spinner = GTK_SPINNER(spinner);
    ui->status_label = GTK_LABEL(label);
    return revealer;
}

static void oe_linux_ui_install_css(OELinuxUI *ui) {
    luma_init();
    if (ui->css_provider != NULL) {
        return;
    }
    GdkDisplay *display = gdk_display_get_default();
    if (display == NULL) {
        return;
    }
    ui->css_provider = gtk_css_provider_new();
    gtk_css_provider_load_from_string(ui->css_provider, oe_linux_ui_css);
    gtk_style_context_add_provider_for_display(
        display,
        GTK_STYLE_PROVIDER(ui->css_provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );
    ui->css_display = display;

}

static gboolean oe_linux_ui_poll(gpointer data) {
    OELinuxUI *ui = data;
    if (g_atomic_int_get(&ui->destroying)) return G_SOURCE_REMOVE;
    if (ui->callbacks.poll != NULL)
        ui->callbacks.poll(ui->callbacks.context, (double)g_get_monotonic_time() / 1000000.0);
    return G_SOURCE_CONTINUE;
}
static void oe_linux_ui_update_poll_callback(OELinuxUI *ui) {
    if (ui->poll_source != NULL) {
        g_source_destroy(ui->poll_source);
        g_source_unref(ui->poll_source);
        ui->poll_source = NULL;
    }
    if (ui->window == NULL || ui->callbacks.poll == NULL || ui->poll_interval_ms == 0 ||
        g_atomic_int_get(&ui->destroying)) return;
    ui->poll_source = g_timeout_source_new(ui->poll_interval_ms);
    g_source_set_callback(ui->poll_source, oe_linux_ui_poll, ui, NULL);
    g_source_attach(ui->poll_source, ui->main_context);
}
void oe_linux_ui_set_poll_interval(OELinuxUI *ui, uint32_t milliseconds) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) return;
    ui->poll_interval_ms = milliseconds == 0 ? 0 : CLAMP(milliseconds, 4, 1000);
    oe_linux_ui_update_poll_callback(ui);
}

/* While a game plays, keys belong to the game: its picture (or skin) holds the
 * keyboard focus from the start, and Return or Space never reach a header button
 * that focus wandered to by a click. */
static GtkWidget *oe_game_focus_target(OELinuxUI *ui) {
    if (oe_skin_active(ui) && ui->skin_view != NULL && gtk_widget_get_mapped(ui->skin_view))
        return ui->skin_view;
    return ui->gl_area != NULL ? GTK_WIDGET(ui->gl_area) : NULL;
}
static void oe_game_take_focus(OELinuxUI *ui) {
    GtkWidget *target = oe_game_focus_target(ui);
    if (ui->showing_game && target != NULL) gtk_widget_grab_focus(target);
}
/* Focus on the picture, the skin or the game's own bar (its buttons keep working
 * from the keyboard); anything else, such as the window's title bar, is not. */
static gboolean oe_focus_in_game(OELinuxUI *ui, GtkWidget *focus) {
    if (focus == NULL) return FALSE;
    GtkWidget *parts[] = {ui->gl_area != NULL ? GTK_WIDGET(ui->gl_area) : NULL, ui->skin_view,
                          ui->player_hud, ui->game_overlay};
    for (guint i = 0; i < G_N_ELEMENTS(parts); i++)
        if (parts[i] != NULL && (focus == parts[i] || gtk_widget_is_ancestor(focus, parts[i])))
            return TRUE;
    return FALSE;
}
static void oe_player_focus_changed(GObject *object, GParamSpec *parameter, gpointer data) {
    OELinuxUI *ui = data;
    (void)parameter;
    if (ui->showing_game && gtk_window_get_focus(GTK_WINDOW(object)) == NULL) oe_game_take_focus(ui);
}
static void oe_game_pressed(GtkGestureClick *gesture, int presses, double x, double y, gpointer data) {
    (void)gesture; (void)presses; (void)x; (void)y;
    oe_game_take_focus(data);
}

static gboolean oe_linux_ui_key_pressed(
    GtkEventControllerKey *controller,
    guint keyval,
    guint keycode,
    GdkModifierType state,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    const GdkModifierType shortcut_modifiers =
        GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK | GDK_META_MASK;
    if (ui->player_window != NULL && adw_application_window_get_visible_dialog(
            ADW_APPLICATION_WINDOW(ui->player_window)) != NULL) return GDK_EVENT_PROPAGATE;
    guint normalized = gdk_keyval_to_lower(keyval);
    gboolean bound = FALSE;
    if (ui->callbacks.key_is_bound != NULL) {
        bound = ui->callbacks.key_is_bound(ui->callbacks.context, normalized) != 0;
    } else {
        /* Compatibility for the recovered controller until its Rust replacement
         * supplies an exact active-system query. Controls include saved bindings. */
        for (guint i = 0; i < ui->controls->len; i++) {
            OEControlCopy *control = g_ptr_array_index(ui->controls, i);
            if (control->device_kind == OE_LINUX_UI_INPUT_KEYBOARD &&
                control->keyval != 0 && gdk_keyval_to_lower(control->keyval) == normalized) {bound = TRUE; break;}
        }
    }
    /* F11 toggles fullscreen; Escape leaves it unless the game owns Escape. */
    if (ui->showing_game && ui->player_window != NULL && (state & shortcut_modifiers) == 0 &&
        (keyval == GDK_KEY_F11 || (keyval == GDK_KEY_Escape && !bound &&
                                   gtk_window_is_fullscreen(GTK_WINDOW(ui->player_window))))) {
        oe_linux_ui_player_fullscreen(NULL, ui);
        return GDK_EVENT_STOP;
    }
    if (ui->showing_game && ui->stage_shown && keyval == GDK_KEY_Escape && !bound && (state & shortcut_modifiers) == 0) {
        if (ui->callbacks.game_closed != NULL) ui->callbacks.game_closed(ui->callbacks.context);
        return GDK_EVENT_STOP;
    }
    const gboolean gameplay_key = (state & shortcut_modifiers) == 0 && bound;
    if (ui->showing_game && (state & shortcut_modifiers) == 0) {
        GtkRoot *root = gtk_widget_get_root(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller)));
        GtkWidget *focus = root != NULL ? gtk_root_get_focus(root) : NULL;
        const gboolean activates = keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter ||
                                   keyval == GDK_KEY_ISO_Enter || keyval == GDK_KEY_space ||
                                   keyval == GDK_KEY_KP_Space;
        /* Open menus keep their keys; elsewhere outside the game, focus goes back to it. */
        if (!oe_focus_in_game(ui, focus) &&
            (focus == NULL || gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER) == NULL) &&
            (gameplay_key || activates)) {
            oe_game_take_focus(ui);
            if (!gameplay_key) return GDK_EVENT_STOP;
        }
    }
    /* A key the game uses goes to the game alone; only other keys bring the HUD up. */
    if (ui->showing_game && !gameplay_key) oe_linux_ui_player_reveal_hud(ui);
    if (ui->showing_game && gameplay_key && ui->callbacks.key_event != NULL) {
        ui->callbacks.key_event(
            ui->callbacks.context,
            (uint32_t)keyval,
            (uint32_t)keycode,
            (uint32_t)state,
            1
        );
        return GDK_EVENT_STOP;
    }
    return GDK_EVENT_PROPAGATE;
}

static void oe_linux_ui_key_released(
    GtkEventControllerKey *controller,
    guint keyval,
    guint keycode,
    GdkModifierType state,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)controller;
    if (ui->showing_game && ui->callbacks.key_event != NULL) {
        ui->callbacks.key_event(
            ui->callbacks.context,
            (uint32_t)keyval,
            (uint32_t)keycode,
            (uint32_t)state,
            0
        );
    }
}

static void oe_linux_ui_player_pause(GtkButton *button, gpointer user_data);

static void oe_linux_ui_window_active_changed(
    GObject *object,
    GParamSpec *parameter,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)parameter;
    if (
        ui->showing_game &&
        !gtk_window_is_active(GTK_WINDOW(object)) &&
        ui->callbacks.input_reset != NULL
    ) {
        ui->callbacks.input_reset(ui->callbacks.context);
        oe_touch_controls_reset(ui->touch_controls);
    }
}

/* Pause When Inactive: the player pauses when its window stops being the one in
 * use (another window has focus, or it is minimised or hidden) and resumes on
 * return, unless the person paused it themselves. */
static void oe_linux_ui_player_presence_changed(
    GObject *object,
    GParamSpec *parameter,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)parameter;
    GtkWindow *window = GTK_WINDOW(object);
    const gboolean present = gtk_window_is_active(window) && !gtk_window_is_suspended(window) &&
                             gtk_widget_get_visible(GTK_WIDGET(window));
    if (!ui->showing_game || ui->player_pause_button == NULL) {
        ui->auto_paused = FALSE;
        return;
    }
    if (!present && ui->pause_when_inactive && !ui->game_paused) {
        oe_linux_ui_player_pause(GTK_BUTTON(ui->player_pause_button), ui);
        ui->auto_paused = TRUE;
    } else if (present && ui->auto_paused) {
        ui->auto_paused = FALSE;
        /* A question on the player (the close sheet) keeps the game paused. */
        if (ui->game_paused && luma_save_sheet_get_for_window(window) == NULL)
            oe_linux_ui_player_pause(GTK_BUTTON(ui->player_pause_button), ui);
    }
}

// Copyright (c) 2026 OpenLator contributors
static gboolean oe_linux_ui_close_requested(
    GtkWindow *window,
    gpointer user_data
) {
    OELinuxUI *ui = user_data;
    (void)window;

    /* On a phone the shell closes apps (swipe away in the switcher) and expects
     * them gone: a running game is quick-saved without asking, then the app quits. */
    if (ui->fullscreen_mobile) ui->shell_closing = TRUE;
    if (ui->callbacks.quit_requested != NULL) {
        ui->callbacks.quit_requested(ui->callbacks.context);
        return TRUE;
    }
    /* The legacy owner performs its shutdown after run() returns. */
    g_application_quit(G_APPLICATION(ui->application));
    return FALSE;
}

/* The phone library under the game stage: laid out at no less than its own minimum
 * and clipped, so it never stretches the stage past the screen. Not a scrolled
 * window: GTK counts external scrollbars as scrollable, so one claims every drag
 * (and latches touchpad scrolls) in the capture phase, before the grid, the sidebar
 * or the bar's cover-size slider beneath it see them. */
#define OE_TYPE_CLIP_BIN (oe_clip_bin_get_type())
G_DECLARE_FINAL_TYPE(OEClipBin, oe_clip_bin, OE, CLIP_BIN, GtkWidget)
struct _OEClipBin {
    GtkWidget parent_instance;
    GtkWidget *child;
};
G_DEFINE_FINAL_TYPE(OEClipBin, oe_clip_bin, GTK_TYPE_WIDGET)
static void oe_clip_bin_measure(GtkWidget *widget, GtkOrientation orientation, int for_size,
                                int *minimum, int *natural, int *minimum_baseline, int *natural_baseline) {
    (void)widget; (void)orientation; (void)for_size;
    *minimum = 0; *natural = 0;
    *minimum_baseline = -1; *natural_baseline = -1;
}
static void oe_clip_bin_size_allocate(GtkWidget *widget, int width, int height, int baseline) {
    (void)baseline;
    GtkWidget *child = OE_CLIP_BIN(widget)->child;
    if (child == NULL || !gtk_widget_should_layout(child)) return;
    int min_width = 0, min_height = 0;
    gtk_widget_measure(child, GTK_ORIENTATION_HORIZONTAL, -1, &min_width, NULL, NULL, NULL);
    width = MAX(width, min_width);
    gtk_widget_measure(child, GTK_ORIENTATION_VERTICAL, width, &min_height, NULL, NULL, NULL);
    gtk_widget_allocate(child, width, MAX(height, min_height), -1, NULL);
}
static void oe_clip_bin_dispose(GObject *object) {
    g_clear_pointer(&OE_CLIP_BIN(object)->child, gtk_widget_unparent);
    G_OBJECT_CLASS(oe_clip_bin_parent_class)->dispose(object);
}
static void oe_clip_bin_class_init(OEClipBinClass *klass) {
    G_OBJECT_CLASS(klass)->dispose = oe_clip_bin_dispose;
    GTK_WIDGET_CLASS(klass)->measure = oe_clip_bin_measure;
    GTK_WIDGET_CLASS(klass)->size_allocate = oe_clip_bin_size_allocate;
}
static void oe_clip_bin_init(OEClipBin *self) {
    gtk_widget_set_overflow(GTK_WIDGET(self), GTK_OVERFLOW_HIDDEN);
}
static GtkWidget *oe_clip_bin_new(GtkWidget *child) {
    OEClipBin *self = g_object_new(OE_TYPE_CLIP_BIN, NULL);
    self->child = child;
    gtk_widget_set_parent(child, GTK_WIDGET(self));
    return GTK_WIDGET(self);
}

/* ── TV posture (openlator_tv.c) ─────────────────────────────────────────────
 * The window's LumaContext says when the shell is in TV posture (`tv`, live). The
 * TV stage then lies over the window's content; these are its links to the app. */
static void oe_tv_cb_system(gpointer data, const char *system) {
    OELinuxUI *ui = data;
    if (ui->callbacks.library_selection_changed != NULL)
        ui->callbacks.library_selection_changed(ui->callbacks.context,
            system != NULL ? OE_LINUX_UI_LIBRARY_SYSTEM : OE_LINUX_UI_LIBRARY_ALL_GAMES, system);
}
static void oe_tv_cb_sort(gpointer data, guint mode) {
    OELinuxUI *ui = data;
    ui->sort_mode = mode;
    ui->more_available = FALSE;
    ui->more_pending = FALSE;
    if (ui->callbacks.sort_changed != NULL) ui->callbacks.sort_changed(ui->callbacks.context, mode);
    else {
        g_ptr_array_sort_with_data(ui->games, oe_linux_ui_compare_games, GUINT_TO_POINTER(mode));
        oe_linux_ui_sync_games(ui);
        oe_tv_sync_games(ui);
    }
}
static void oe_tv_cb_search(gpointer data, const char *query) {
    OELinuxUI *ui = data;
    if (ui->callbacks.search_changed != NULL) ui->callbacks.search_changed(ui->callbacks.context, query);
}
static void oe_tv_cb_play(gpointer data, const char *game, gboolean resume) {
    OELinuxUI *ui = data;
    (void)resume; /* the Continue question that follows is answered from it */
    if (ui->callbacks.game_activated != NULL) ui->callbacks.game_activated(ui->callbacks.context, game);
}
static void oe_tv_cb_rate(gpointer data, const char *game, guint stars) {
    OELinuxUI *ui = data;
    if (ui->callbacks.game_action_requested != NULL)
        ui->callbacks.game_action_requested(ui->callbacks.context, game, OE_LINUX_UI_GAME_SET_RATING, stars);
}
static void oe_tv_cb_load(gpointer data, const char *save) {
    OELinuxUI *ui = data;
    if (ui->callbacks.load_save_state_requested != NULL) ui->callbacks.load_save_state_requested(ui->callbacks.context, save);
}
static void oe_tv_cb_more(gpointer data) { oe_linux_ui_request_more(data); }
static void oe_tv_cb_menu(gpointer data, OETvMenuAction action, gboolean value) {
    OELinuxUI *ui = data;
    switch (action) {
    case OE_TV_MENU_PAUSE:
        ui->auto_paused = FALSE;
        ui->game_paused = value;
        if (ui->callbacks.game_paused != NULL) ui->callbacks.game_paused(ui->callbacks.context, value);
        break;
    case OE_TV_MENU_SAVE: oe_linux_ui_player_save(NULL, ui); break;
    case OE_TV_MENU_SCREENSHOT: oe_linux_ui_player_screenshot(NULL, ui); break;
    case OE_TV_MENU_QUIT:
        if (ui->callbacks.game_closed != NULL) ui->callbacks.game_closed(ui->callbacks.context);
        break;
    default: break;
    }
}
static void oe_tv_cb_look(gpointer data, OETvLook look) {
    OELinuxUI *ui = data;
    ui->tv_look = (int)look;
    if (ui->gl_area != NULL) gtk_gl_area_queue_render(ui->gl_area);
}
static void oe_tv_cb_capture(gpointer data, const char *system, const char *device, const char *control) {
    OELinuxUI *ui = data;
    if (ui->callbacks.control_capture_requested != NULL)
        ui->callbacks.control_capture_requested(ui->callbacks.context, system, 0, device, control);
}
static void oe_tv_cb_bind(gpointer data, const char *system, const char *device, const char *control, guint keyval) {
    OELinuxUI *ui = data;
    if (ui->callbacks.control_binding_requested != NULL)
        ui->callbacks.control_binding_requested(ui->callbacks.context, system, 0, device, control, keyval);
}
static void oe_tv_cb_reset(gpointer data, const char *system, const char *device) {
    OELinuxUI *ui = data;
    if (ui->callbacks.control_reset_requested != NULL) ui->callbacks.control_reset_requested(ui->callbacks.context, system, 0, device);
}
static void oe_tv_cb_leave(gpointer data) {
    OELinuxUI *ui = data;
    if (ui->window != NULL) gtk_window_minimize(GTK_WINDOW(ui->window)); /* back to the TV home */
}
static void oe_tv_sync_systems(OELinuxUI *ui) {
    if (ui->tv == NULL || ui->systems == NULL) return;
    OELinuxUISidebarItem *items = g_new0(OELinuxUISidebarItem, ui->systems->len + 1);
    for (guint i = 0; i < ui->systems->len; i++) {
        OESidebarItemCopy *c = g_ptr_array_index(ui->systems, i);
        items[i] = (OELinuxUISidebarItem){c->identifier, c->name, c->icon_name, c->game_count};
    }
    oe_tv_set_systems(ui->tv, items, ui->systems->len);
    g_free(items);
}
static void oe_tv_sync_games(OELinuxUI *ui) {
    if (ui->tv == NULL || ui->games == NULL) return;
    OELinuxUIGame *items = g_new0(OELinuxUIGame, ui->games->len + 1);
    for (guint i = 0; i < ui->games->len; i++) {
        OEGameCopy *c = g_ptr_array_index(ui->games, i);
        items[i] = (OELinuxUIGame){c->identifier, c->title, c->system_name, c->artwork_path, c->rating, c->favorite,
                                   c->last_played, c->last_played_timestamp};
    }
    oe_tv_set_games(ui->tv, items, ui->games->len, ui->game_total, ui->more_available);
    g_free(items);
}
/* The running game's console: its controls on the first player's controller (a keyboard
 * when no controller is connected), for the in-game menu's Controls row. */
static void oe_tv_sync_controls(OELinuxUI *ui) {
    if (ui->tv == NULL || ui->controls == NULL) return;
    const char *system = ui->touch_system;
    gboolean pad = FALSE;
    const char *system_name = NULL;
    for (guint i = 0; system && i < ui->controls->len; i++) {
        OEControlCopy *c = g_ptr_array_index(ui->controls, i);
        if (g_strcmp0(c->system_identifier, system) == 0 && c->player == 0 && c->device_kind != OE_LINUX_UI_INPUT_KEYBOARD) pad = TRUE;
    }
    OETvControl *rows = g_new0(OETvControl, ui->controls->len + 1);
    guint n = 0;
    for (guint i = 0; system && i < ui->controls->len; i++) {
        OEControlCopy *c = g_ptr_array_index(ui->controls, i);
        if (g_strcmp0(c->system_identifier, system) != 0 || c->player != 0) continue;
        const gboolean keyboard = c->device_kind == OE_LINUX_UI_INPUT_KEYBOARD;
        if (keyboard == pad) continue;
        system_name = c->system_name;
        rows[n++] = (OETvControl){c->control_identifier, c->control_label, c->binding_label, c->device_identifier, keyboard};
    }
    oe_tv_set_controls(ui->tv, system, system_name, rows, n);
    g_free(rows);
}
static void oe_tv_posture_changed(GObject *context, GParamSpec *property, gpointer data) {
    OELinuxUI *ui = data;
    (void)property;
    oe_tv_set_active(ui->tv, luma_context_get_tv(LUMA_CONTEXT(context)));
    if (oe_tv_get_active(ui->tv) && ui->showing_game) oe_player_hud_shown(ui, FALSE);
}
static void oe_tv_attach(OELinuxUI *ui, GtkWidget *window) {
    /* The TV stage replaces the kit's generic TV frame (title strip, island from the sidebar): the
     * frame is removed before the content is wrapped, so the kit never moves the window's content. */
    luma_window_set_tv_frame(GTK_WINDOW(window), NULL, NULL, NULL, NULL);
    if (ui->stage_overlay != NULL) ui->tv_overlay = ui->stage_overlay;
    else {
        GtkWidget *content = adw_application_window_get_content(ADW_APPLICATION_WINDOW(window));
        GtkWidget *overlay = gtk_overlay_new();
        g_object_ref(content);
        adw_application_window_set_content(ADW_APPLICATION_WINDOW(window), overlay);
        gtk_overlay_set_child(GTK_OVERLAY(overlay), content);
        g_object_unref(content);
        ui->tv_overlay = overlay;
    }
    const OETvCallbacks callbacks = {
        .data = ui, .select_system = oe_tv_cb_system, .sort = oe_tv_cb_sort, .search = oe_tv_cb_search,
        .play = oe_tv_cb_play, .rate = oe_tv_cb_rate, .load_save = oe_tv_cb_load, .more = oe_tv_cb_more,
        .menu = oe_tv_cb_menu, .look = oe_tv_cb_look, .capture = oe_tv_cb_capture, .bind_key = oe_tv_cb_bind,
        .reset_controls = oe_tv_cb_reset, .leave = oe_tv_cb_leave,
    };
    ui->tv = oe_tv_new(GTK_WINDOW(window), GTK_OVERLAY(ui->tv_overlay),
                       gtk_overlay_get_child(GTK_OVERLAY(ui->tv_overlay)), &callbacks);
    oe_tv_set_sort(ui->tv, ui->sort_mode);
    oe_tv_sync_systems(ui);
    oe_tv_sync_games(ui);
    g_signal_connect(ui->tv_context, "notify::tv", G_CALLBACK(oe_tv_posture_changed), ui);
    oe_tv_set_active(ui->tv, luma_context_get_tv(ui->tv_context));
}

static void oe_linux_ui_build_window(OELinuxUI *ui) {
    oe_linux_ui_install_css(ui);
    LumaContext *context = luma_context_new_from_environment();
    GtkWidget *window = oe_application_window_new(ui->application, context);
    ui->fullscreen_mobile = luma_context_get_presentation(context) == LUMA_PRESENTATION_FULLSCREEN_MOBILE;
    ui->touch_mode=luma_context_get_input(context)==LUMA_INPUT_TOUCH;
    ui->window = GTK_APPLICATION_WINDOW(window);
    ui->luma_window = LUMA_APPLICATION_WINDOW(window);
    ui->tv_context = context; /* the TV stage follows its posture */
    g_signal_connect(context, "notify::experience", G_CALLBACK(oe_play_posture_changed), ui);
    g_signal_connect(context, "notify::presentation", G_CALLBACK(oe_play_posture_changed), ui);
    GtkWidget *root = luma_island_new(GTK_ORIENTATION_VERTICAL);
    oe_linux_ui_build_sidebar(ui);
    luma_application_window_set_frame(ui->luma_window, GTK_WIDGET(ui->navigation), root);
    /* Attach the sidebar before the shared toggle wraps it in its revealer. */
    GtkWidget *toggle = luma_sidebar_toggle_new(GTK_WIDGET(ui->navigation), TRUE);
    ui->sidebar_toggle = LUMA_SIDEBAR_TOGGLE(toggle);
    luma_sidebar_toggle_set_drawer_below(ui->sidebar_toggle, 901);
    luma_sidebar_toggle_set_control_visible(ui->sidebar_toggle, FALSE);
    /* On a phone too: the toggle is what folds the sidebar into a drawer below
     * 901 pt; without it the sidebar stays inline and the library outgrows the screen. */
    luma_application_window_set_leading(ui->luma_window, toggle);
    GtkWidget *library = oe_linux_ui_build_library(ui);

    ui->window = GTK_APPLICATION_WINDOW(window);
    ui->luma_window = LUMA_APPLICATION_WINDOW(window);
    ui->toast_overlay = library;
    LumaWidthWatch *frame_watch = luma_width_watch_get(window);
    g_signal_connect(frame_watch, "notify::tier", G_CALLBACK(oe_linux_ui_adapt_sidebar), ui);
    oe_linux_ui_adapt_sidebar(G_OBJECT(frame_watch), NULL, ui);
    gtk_window_set_title(GTK_WINDOW(window), "OpenLator");
    gtk_window_set_default_size(GTK_WINDOW(window), 1040, 700);
    gtk_widget_set_size_request(window, 360, 294);
    g_signal_connect(window, "map", G_CALLBACK(oe_linux_ui_more_changed), ui);
    gtk_widget_add_css_class(window, "openemu-library");
    luma_application_window_set_identity(ui->luma_window, "OpenLator", "Game Library",
                                         ui->icon_name);
    GMenuModel *menu = oe_linux_ui_application_menu(ui);
    luma_application_window_set_menu_model(ui->luma_window, menu);
    g_object_unref(menu);
    g_signal_connect(
        window,
        "notify::is-active",
        G_CALLBACK(oe_linux_ui_window_active_changed),
        ui
    );
    g_signal_connect(
        window,
        "close-request",
        G_CALLBACK(oe_linux_ui_close_requested),
        ui
    );
    gtk_box_append(GTK_BOX(root), oe_linux_ui_build_error_banner(ui));
    gtk_box_append(GTK_BOX(root), library);
    gtk_widget_set_vexpand(library, TRUE);

    g_object_weak_ref(
        G_OBJECT(window),
        oe_linux_ui_window_finalized,
        ui
    );

    /* A breakpoint makes the window lay its content out in Adwaita's breakpoint bin,
     * which lets short windows squeeze the library instead of measuring past it.
     * Cover Flow fits itself to any height, so it sets nothing. */
    adw_application_window_add_breakpoint(ADW_APPLICATION_WINDOW(window),
        adw_breakpoint_new(adw_breakpoint_condition_parse("max-height: 650px")));
    if (ui->fullscreen_mobile) {
        /* Phone: games play in this window. The game page is a stage over the
         * library; a skinned game's cover morphs into the skin's screen. */
        GtkWidget *content = adw_application_window_get_content(ADW_APPLICATION_WINDOW(window));
        GtkWidget *stage = gtk_overlay_new();
        /* The library keeps its own minimum (clipped, as before) without stretching
         * the stage past the screen: the player always gets exactly the window. */
        g_object_ref(content);
        adw_application_window_set_content(ADW_APPLICATION_WINDOW(window), stage);
        gtk_overlay_set_child(GTK_OVERLAY(stage), oe_clip_bin_new(content));
        g_object_unref(content);
        ui->stage_overlay = stage;
    }
    oe_tv_attach(ui, window);
    oe_linux_ui_apply_status(ui, ui->status_message, ui->status_busy);
    oe_linux_ui_apply_error(ui, ui->error_message);
    oe_linux_ui_update_poll_callback(ui);
}

/* A swipe up from the bottom edge brings the in-game bar back. TRUE when it did. */
static gboolean oe_stage_edge_swipe(OELinuxUI *ui, uintptr_t sequence, double y, int phase) {
    const double height = gtk_widget_get_height(ui->stage);
    if (phase == 0) {
        ui->edge_swipe_active = y >= height - 24;
        ui->edge_swipe_sequence = sequence;
        ui->edge_swipe_y = y;
        return FALSE;
    }
    if (!ui->edge_swipe_active || sequence != ui->edge_swipe_sequence) return FALSE;
    if (phase == 2) {ui->edge_swipe_active = FALSE; return FALSE;}
    if (ui->edge_swipe_y - y > 32) {
        ui->edge_swipe_active = FALSE;
        oe_linux_ui_player_reveal_hud(ui);
        return TRUE;
    }
    return FALSE;
}
/* Touches on the stage go to the skin, except those that land on the in-game
 * menu (the action center and its panels). */
static gboolean oe_stage_event(GtkEventControllerLegacy *controller, GdkEvent *event, gpointer data) {
    OELinuxUI *ui = data;
    (void)controller;
    GdkEventType type = gdk_event_get_event_type(event);
    if (!oe_skin_active(ui) || ui->stage == NULL) return FALSE;
    {
        double ex, ey, tx = 0, ty = 0;
        GtkNative *native = gtk_widget_get_native(ui->stage);
        GdkEventSequence *s = gdk_event_get_event_sequence(event);
        if (native != NULL && gdk_event_get_position(event, &ex, &ey)) {
            gtk_native_get_surface_transform(native, &tx, &ty);
            graphene_point_t in = GRAPHENE_POINT_INIT((float)(ex - tx), (float)(ey - ty)), out;
            int phase = type == GDK_TOUCH_BEGIN || type == GDK_BUTTON_PRESS ? 0
                      : type == GDK_TOUCH_UPDATE || type == GDK_MOTION_NOTIFY ? 1 : 2;
            if (gtk_widget_compute_point(GTK_WIDGET(native), ui->stage, &in, &out) &&
                oe_stage_edge_swipe(ui, GPOINTER_TO_SIZE(s), out.y, phase)) {
                /* The skin had this finger: let it go before the bar comes up. */
                oe_skin_view_reset_input(OE_SKIN_VIEW(ui->skin_view));
                return TRUE;
            }
        }
    }
    if (type == GDK_TOUCH_BEGIN || type == GDK_BUTTON_PRESS) {
        double x, y, sx = 0, sy = 0;
        GtkNative *native = gtk_widget_get_native(ui->stage);
        if (native != NULL && gdk_event_get_position(event, &x, &y)) {
            gtk_native_get_surface_transform(native, &sx, &sy);
            graphene_point_t in = GRAPHENE_POINT_INIT((float)(x - sx), (float)(y - sy)), out;
            if (gtk_widget_compute_point(GTK_WIDGET(native), ui->stage, &in, &out)) {
                for (GtkWidget *w = gtk_widget_pick(ui->stage, out.x, out.y, GTK_PICK_DEFAULT); w && w != ui->stage; w = gtk_widget_get_parent(w)) {
                    if (w == ui->skin_view || w == ui->game_viewport) break;
                    if (LUMA_IS_ACTION_CENTER(w) || GTK_IS_BUTTON(w) || GTK_IS_RANGE(w) || gtk_widget_has_css_class(w, "lumaui-bar-panel")) {
                        if (oe_skin_view_debug_touch())
                            g_printerr("openlator touch: x=%.0f y=%.0f went to the in-game menu (%s)\n", out.x, out.y, G_OBJECT_TYPE_NAME(w));
                        return FALSE;
                    }
                }
            }
        }
    }
    if (!oe_skin_view_event(OE_SKIN_VIEW(ui->skin_view), event)) return FALSE;
    /* Ours from the first event: no ancestor gesture may hold or take it. */
    oe_skin_view_claim(ui->stage_claimer, event);
    if ((type == GDK_TOUCH_BEGIN || type == GDK_BUTTON_PRESS) && ui->player_actions != NULL &&
        !gtk_widget_has_css_class(GTK_WIDGET(ui->player_actions), "oe-hud-hidden")) {
        /* Playing again: the in-game bar tucks away at once. */
        g_clear_handle_id(&ui->player_hud_hide_source_id, g_source_remove);
        oe_player_hud_shown(ui, FALSE);
    }
    return TRUE;
}
static void oe_linux_ui_build_player(OELinuxUI *ui) {
    if (ui->player_window!=NULL || ui->stage!=NULL) return;
    if (ui->stage_overlay == NULL && oe_tv_get_active(ui->tv)) ui->stage_overlay = ui->tv_overlay; /* a TV plays in its window */
    if (ui->stage_overlay != NULL) {
        /* The skin is the whole screen under the game page, whose picture and
         * buttons step aside for it; the page keeps the in-game menu on top. */
        GtkWidget *game = oe_linux_ui_build_game_page(ui);
        GtkWidget *page = gtk_overlay_new();
        gtk_overlay_set_child(GTK_OVERLAY(page), oe_skin_ensure_view(ui));
        gtk_overlay_add_overlay(GTK_OVERLAY(page), game);
        /* The tucked in-game bar: a small handle at the foot of the screen, below the
         * skins' controls (they keep clear of the bottom 34 pt). */
        GtkWidget *handle = gtk_button_new();
        gtk_widget_add_css_class(handle, "oe-hud-handle");
        gtk_widget_set_halign(handle, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(handle, GTK_ALIGN_END);
        gtk_widget_set_size_request(handle, 72, 22);
        gtk_widget_set_margin_bottom(handle, 6);
        gtk_widget_set_tooltip_text(handle, "Show game menu");
        gtk_accessible_update_property(GTK_ACCESSIBLE(handle), GTK_ACCESSIBLE_PROPERTY_LABEL, "Show game menu", -1);
        gtk_widget_set_visible(handle, FALSE);
        g_signal_connect(handle, "clicked", G_CALLBACK(oe_hud_handle_clicked), ui);
        gtk_overlay_add_overlay(GTK_OVERLAY(page), handle);
        ui->hud_handle = handle;
        ui->stage_claimer = oe_skin_view_claimer_new();
        gtk_widget_add_controller(page, ui->stage_claimer);
        GtkEventController *touch = gtk_event_controller_legacy_new();
        gtk_event_controller_set_propagation_phase(touch, GTK_PHASE_CAPTURE);
        g_signal_connect(touch, "event", G_CALLBACK(oe_stage_event), ui);
        gtk_widget_add_controller(page, touch);
        gtk_widget_add_css_class(page, "oe-stage");
        gtk_widget_set_visible(page, FALSE);
        gtk_overlay_add_overlay(GTK_OVERLAY(ui->stage_overlay), page);
        oe_tv_raise(ui->tv);
        GtkEventController *keys = gtk_event_controller_key_new();
        gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
        g_signal_connect(keys, "key-pressed", G_CALLBACK(oe_linux_ui_key_pressed), ui);
        g_signal_connect(keys, "key-released", G_CALLBACK(oe_linux_ui_key_released), ui);
        gtk_widget_add_controller(page, keys);
        g_signal_connect(ui->window, "notify::is-active", G_CALLBACK(oe_linux_ui_player_presence_changed), ui);
        g_signal_connect(ui->window, "notify::suspended", G_CALLBACK(oe_linux_ui_player_presence_changed), ui);
        ui->stage = page;
        return;
    }
    LumaContext *player_context = luma_context_new_from_environment();
    GtkWidget *player = oe_application_window_new(ui->application, player_context);
    g_object_unref(player_context);
    ui->player_window = LUMA_APPLICATION_WINDOW(player);
    gtk_widget_add_css_class(player, "openemu-player");
    gtk_window_set_default_size(GTK_WINDOW(player), 860, 590);
    gtk_widget_set_size_request(player, 360, 294);
    luma_application_window_set_identity(ui->player_window, "OpenLator", "Game Player",
                                         ui->icon_name);
    GtkWidget *game_island=luma_island_new(GTK_ORIENTATION_VERTICAL);
    gtk_widget_set_overflow(game_island,GTK_OVERFLOW_HIDDEN);
    /* The island keeps its rounded corners, but draws no rim or shade over the
     * game: the picture is shown exactly as the core renders it. */
    gtk_widget_add_css_class(game_island,"embedded");
    gtk_widget_add_css_class(game_island,"openemu-game-island");
    gtk_box_append(GTK_BOX(game_island),oe_linux_ui_build_game_page(ui));
    GtkWidget *fit = adw_bin_new();
    gtk_widget_set_hexpand(fit, TRUE);
    gtk_widget_set_vexpand(fit, TRUE);
    gtk_widget_set_layout_manager(fit, gtk_custom_layout_new(NULL, oe_player_fit_measure,
                                                             oe_player_fit_allocate));
    g_object_set_data(G_OBJECT(fit), "oe-ui", ui);
    adw_bin_set_child(ADW_BIN(fit), game_island);
    ui->player_fit = fit;
    luma_application_window_set_body(ui->player_window,fit);
    /* The ratio is the game body's; the title bar and the 8 px gutter are the base. */
    oe_window_shape_resolve();
    if (oe_window_shape_api.set_content != NULL) oe_window_shape_api.set_content(GTK_WINDOW(player), fit);
    g_signal_connect(player, "realize", G_CALLBACK(oe_player_realized), ui);
    g_signal_connect_swapped(player, "notify::default-width", G_CALLBACK(oe_player_shape_changed), ui);
    g_signal_connect_swapped(player, "notify::default-height", G_CALLBACK(oe_player_shape_changed), ui);
    oe_touch_controls_add_breakpoints(ui->touch_controls,ADW_APPLICATION_WINDOW(ui->player_window));
    g_signal_connect(player, "close-request",
                     G_CALLBACK(oe_linux_ui_player_close_requested), ui);
    g_signal_connect(player, "notify::is-active",
                     G_CALLBACK(oe_linux_ui_window_active_changed), ui);
    g_signal_connect(player, "notify::is-active",
                     G_CALLBACK(oe_linux_ui_player_presence_changed), ui);
    g_signal_connect(player, "notify::suspended",
                     G_CALLBACK(oe_linux_ui_player_presence_changed), ui);
    g_signal_connect(player, "notify::fullscreened",
                     G_CALLBACK(oe_linux_ui_player_fullscreen_changed), ui);
    GtkEventController *key_controller = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key_controller, GTK_PHASE_CAPTURE);
    g_signal_connect(key_controller, "key-pressed",
                     G_CALLBACK(oe_linux_ui_key_pressed), ui);
    g_signal_connect(key_controller, "key-released",
                     G_CALLBACK(oe_linux_ui_key_released), ui);
    gtk_widget_add_controller(player, key_controller);
    g_signal_connect(player, "notify::focus-widget", G_CALLBACK(oe_player_focus_changed), ui);
    gtk_widget_set_visible(player, FALSE);
}

static void oe_linux_ui_activate(GtkApplication *application, gpointer user_data) {
    OELinuxUI *ui = user_data;
    (void)application;
    if (ui->window == NULL) {
        oe_linux_ui_build_window(ui);
    }
    gtk_window_present(GTK_WINDOW(ui->window));
    if (gtk_window_get_focus(GTK_WINDOW(ui->window)) == NULL ||
        gtk_widget_is_ancestor(gtk_window_get_focus(GTK_WINDOW(ui->window)), GTK_WIDGET(ui->navigation)))
        gtk_widget_child_focus(GTK_WIDGET(ui->games_content_stack), GTK_DIR_TAB_FORWARD);
}

static void oe_linux_ui_apply_page(OELinuxUI *ui, gboolean game, const char *title) {
    char *title_copy = g_strdup(title);
    const gboolean fit_new_game=game && (!ui->showing_game || g_strcmp0(ui->game_title,title)!=0);
    g_free(ui->game_title);
    ui->game_title = title_copy;
    ui->showing_game = game;
    if (game) {oe_linux_ui_build_player(ui);if(fit_new_game)ui->player_fit_pending=TRUE;}
    if (!game) {
        oe_touch_controls_reset(ui->touch_controls);
        if (ui->player_window!=NULL) gtk_widget_set_visible(GTK_WIDGET(ui->player_window),FALSE);
        oe_stage_hide(ui);
        if (ui->window!=NULL) gtk_window_present(GTK_WINDOW(ui->window));
    } else if (ui->stage != NULL) oe_stage_show(ui);
    oe_play_fullscreen_sync(ui);
    if (ui->player_window != NULL) {
        const char *subtitle = ui->game_subtitle != NULL ? ui->game_subtitle : ui->game_title;
        luma_application_window_set_identity(ui->player_window, "OpenLator", subtitle,
                                             ui->icon_name);
    }
    if (game && ui->player_window != NULL) {
        gtk_window_present(GTK_WINDOW(ui->player_window));
        oe_linux_ui_player_reveal_hud(ui);
        oe_game_take_focus(ui);
    } else if (game && ui->stage != NULL && !oe_skin_active(ui)) oe_linux_ui_player_reveal_hud(ui);
    if (game && ui->gl_area != NULL) {
        gtk_gl_area_queue_render(ui->gl_area);
    }
    oe_tv_game_shown(ui->tv, game, title, ui->touch_system);
}

/* The busy toast ("Finding cover art...") is placed above the bar once, when shown,
 * and takes touches. Over a grown bar it sat on the panel, on the View panel's
 * cover-size slider, and swallowed drags there; it steps aside while a panel is
 * open and comes back above the folded bar. */
static LumaActionCenter *oe_status_bar(OELinuxUI *ui) {
    return ui->showing_game ? ui->player_actions : ui->library_actions;
}
static void oe_busy_toast_show(OELinuxUI *ui) {
    LumaToast *old=g_weak_ref_get(&ui->busy_toast);
    if(old){luma_toast_dismiss(old);g_object_unref(old);g_weak_ref_set(&ui->busy_toast,NULL);}
    GtkWidget *where=ui->showing_game ? ui->player_toast_overlay : ui->toast_overlay;
    LumaActionCenter *bar=oe_status_bar(ui);
    if(!where || !ui->status_busy || !ui->status_message || !ui->status_message[0]) return;
    if(bar && luma_action_center_get_grown(bar)) return;
    g_weak_ref_set(&ui->busy_toast,luma_toast_show_busy(where,ui->status_message));
}
static gboolean oe_busy_toast_return(gpointer data) {
    OELinuxUI *ui=data;
    ui->busy_toast_source=0;
    oe_busy_toast_show(ui);
    return G_SOURCE_REMOVE;
}
static void oe_bar_grown_changed(LumaActionCenter *bar, const char *key, gpointer data) {
    OELinuxUI *ui=data;
    if(bar!=oe_status_bar(ui)) return;
    g_clear_handle_id(&ui->busy_toast_source,g_source_remove);
    if(key) oe_busy_toast_show(ui); /* dismisses it */
    /* Placed once the folded bar has its resting size. */
    else ui->busy_toast_source=g_timeout_add(300,oe_busy_toast_return,ui);
}
static void oe_linux_ui_apply_status(
    OELinuxUI *ui,
    const char *message,
    gboolean busy
) {
    const gboolean changed=g_strcmp0(ui->status_message,message)!=0 || ui->status_busy!=busy;
    char *copy=g_strdup(message);g_free(ui->status_message);ui->status_message=copy;ui->status_busy=busy;
    if (!changed) return;
    LumaToast *old=g_weak_ref_get(&ui->busy_toast);
    if(old){luma_toast_dismiss(old);g_object_unref(old);g_weak_ref_set(&ui->busy_toast,NULL);}
    GtkWidget *where=ui->showing_game ? ui->player_toast_overlay : ui->toast_overlay;
    if(!where || !copy || !copy[0])return;
    /* The bar is saying "Saved" itself: no second word for the same thing. */
    if(!busy && ui->showing_game && ui->save_feedback_id != 0)return;
    if(busy) oe_busy_toast_show(ui);
    else luma_toast_show(where,copy,"done");
}

static void oe_linux_ui_apply_error(OELinuxUI *ui, const char *message) {
    /* Errors are LumaUI error toasts over the action bar of the window in front,
     * shown once per new message; never a standing strip over the library. */
    const gboolean fresh = g_strcmp0(ui->error_message, message) != 0;
    char *message_copy = g_strdup(message);
    g_free(ui->error_message);
    ui->error_message = message_copy;
    if (ui->error_revealer != NULL) gtk_revealer_set_reveal_child(ui->error_revealer, FALSE);
    if (ui->save_pending && message_copy != NULL && message_copy[0] != '\0') {
        /* A save that failed says so where it was asked for. */
        ui->save_pending = FALSE;
        g_clear_object(&ui->save_thumbnail);
        oe_player_bar_notice(ui, "circle-alert", "{}", "Couldn't save", NULL);
    }
    if (!fresh || message_copy == NULL || message_copy[0] == '\0') return;
    GtkWidget *where = ui->showing_game ? ui->player_toast_overlay : ui->toast_overlay;
    if (where != NULL) luma_toast_show(where, message_copy, "error");
}

static gboolean oe_linux_ui_execute_command(gpointer user_data) {
    OEUICommand *command = user_data;
    OELinuxUI *ui = command->ui;
    g_assert(g_thread_self() == ui->owner_thread);
    if (g_atomic_int_get(&ui->destroying) && command->kind != OE_UI_COMMAND_QUIT) {
        return G_SOURCE_REMOVE;
    }

    switch (command->kind) {
        case OE_UI_COMMAND_PRESENT:
            g_application_activate(G_APPLICATION(ui->application));
            break;
        case OE_UI_COMMAND_QUIT:
            g_application_quit(G_APPLICATION(ui->application));
            break;
        case OE_UI_COMMAND_SHOW_LIBRARY:
            oe_linux_ui_apply_page(ui, FALSE, NULL);
            break;
        case OE_UI_COMMAND_SELECT_SYSTEM: {
            /* Show where an import went: the system's row, in the Library section. */
            char *key = g_strdup_printf("%u:%s", OE_LINUX_UI_LIBRARY_SYSTEM, command->text ? command->text : "");
            GtkListBoxRow *row = ui->navigation_rows ? g_hash_table_lookup(ui->navigation_rows, key) : NULL;
            g_free(key);
            if (row != NULL && ui->navigation != NULL) {
                if (ui->section_modes != NULL && g_strcmp0(luma_mode_switch_get_current(ui->section_modes), "library") != 0) {
                    luma_mode_switch_set_current(ui->section_modes, "library");
                    oe_linux_ui_section_changed(ui->section_modes, "library", ui);
                }
                gtk_list_box_select_row(luma_navigation_sidebar_get_list(ui->navigation), row);
                gtk_widget_grab_focus(GTK_WIDGET(row));
            }
            break;
        }
        case OE_UI_COMMAND_SHOW_GAME:
            oe_linux_ui_apply_page(ui, TRUE, command->text);
            break;
        case OE_UI_COMMAND_GAME_SUBTITLE:
            g_free(ui->game_subtitle);
            ui->game_subtitle = g_strdup(command->text);
            if (ui->player_window != NULL)
                luma_application_window_set_identity(ui->player_window, "OpenLator",
                    ui->game_subtitle, ui->icon_name);
            break;
        case OE_UI_COMMAND_GAME_PAUSED:
            ui->game_paused = command->flag;
            oe_tv_game_paused(ui->tv, command->flag);
            if (ui->player_pause_button != NULL) {
                g_signal_handlers_block_by_func(ui->player_pause_button,
                    oe_linux_ui_player_pause, ui);
                luma_icon_button_set_active(GTK_BUTTON(ui->player_pause_button),ui->game_paused);
                gtk_button_set_child(GTK_BUTTON(ui->player_pause_button),luma_ui_icon_new(ui->game_paused ? OE_PLAY_GLYPH : OE_PAUSE_GLYPH));
                g_signal_handlers_unblock_by_func(ui->player_pause_button,
                    oe_linux_ui_player_pause, ui);
            }
            break;
        case OE_UI_COMMAND_STATUS:
            oe_linux_ui_apply_status(ui, command->text, command->flag);
            break;
        case OE_UI_COMMAND_ERROR:
            oe_linux_ui_apply_error(ui, command->text);
            break;
    }
    return G_SOURCE_REMOVE;
}

static void oe_linux_ui_command_free(gpointer data) {
    OEUICommand *command = data;
    g_free(command->text);
    oe_linux_ui_unref(command->ui);
    g_free(command);
}

static void oe_linux_ui_schedule_command(
    OELinuxUI *ui,
    OEUICommandKind kind,
    const char *text,
    gboolean flag
) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) {
        return;
    }
    OEUICommand *command = g_new0(OEUICommand, 1);
    command->ui = oe_linux_ui_ref(ui);
    command->kind = kind;
    command->text = g_strdup(text);
    command->flag = flag;

    if (g_thread_self() == ui->owner_thread && g_main_context_is_owner(ui->main_context)) {
        oe_linux_ui_execute_command(command);
        oe_linux_ui_command_free(command);
    } else {
        g_mutex_lock(&ui->dispatch_lock);
        if (!g_atomic_int_get(&ui->destroying) && ui->dispatch_source != NULL) {
            g_queue_push_tail(&ui->commands, command);
            g_source_set_ready_time(ui->dispatch_source, 0);
            g_main_context_wakeup(ui->main_context);
            command = NULL;
        }
        g_mutex_unlock(&ui->dispatch_lock);
        if (command != NULL) oe_linux_ui_command_free(command);
    }
}

static void oe_linux_ui_request_more(OELinuxUI *ui) {
    if (g_atomic_int_get(&ui->destroying) || !ui->more_available || ui->more_pending || ui->callbacks.load_more == NULL ||
        ui->window == NULL || !gtk_widget_get_mapped(GTK_WIDGET(ui->window)) || ui->view_stack == NULL) return;
    const char *view = gtk_stack_get_visible_child_name(ui->view_stack);
    guint index = g_strcmp0(view,"list")==0 ? 1 : g_strcmp0(view,"flow")==0 ? 2 : 0;
    GtkAdjustment *adjustment = g_strcmp0(view,"sections")==0 ? ui->sections_adjustment : ui->page_adjustments[index];
    if (adjustment == NULL) return;
    const double page = gtk_adjustment_get_page_size(adjustment);
    if (page <= 0 || gtk_adjustment_get_upper(adjustment)-gtk_adjustment_get_value(adjustment)-page > page) return;
    ui->more_pending = TRUE;
    ui->callbacks.load_more(ui->callbacks.context);
}

static gboolean oe_linux_ui_dispatch_source(GSource *source, GSourceFunc callback, gpointer data) {
    (void)callback;
    (void)data;
    OELinuxUI *ui = oe_linux_ui_ref(((OEUIDispatchSource *)source)->ui);
    g_assert(g_thread_self() == ui->owner_thread);
    GQueue pending = G_QUEUE_INIT;
    g_mutex_lock(&ui->dispatch_lock);
    guint flags = ui->pending_notifications;
    ui->pending_notifications = 0;
    /* Bound each turn so input/rendering remain responsive during a burst. */
    for (guint i = 0; i < 64 && !g_queue_is_empty(&ui->commands); i++)
        g_queue_push_tail(&pending, g_queue_pop_head(&ui->commands));
    g_source_set_ready_time(source, g_queue_is_empty(&ui->commands) ? -1 : 0);
    g_mutex_unlock(&ui->dispatch_lock);
    if (flags & OE_UI_NOTIFY_FRAME) oe_linux_ui_queue_render(ui);
    if (flags & OE_UI_NOTIFY_MORE) oe_linux_ui_request_more(ui);
    if (!g_atomic_int_get(&ui->destroying) && (flags & OE_UI_NOTIFY_WAKE) && ui->callbacks.dispatch != NULL)
        ui->callbacks.dispatch(ui->callbacks.context);
    while (!g_queue_is_empty(&pending)) {
        OEUICommand *command = g_queue_pop_head(&pending);
        oe_linux_ui_execute_command(command);
        oe_linux_ui_command_free(command);
    }
    oe_linux_ui_unref(ui);
    return G_SOURCE_CONTINUE;
}

int oe_linux_ui_run_with_arguments(OELinuxUI *ui, int argc, char **argv) {
    if (
        ui == NULL ||
        g_atomic_int_get(&ui->destroying) ||
        !g_atomic_int_compare_and_exchange(&ui->running, 0, 1)
    ) {
        return 1;
    }

    int result;
    if (argc > 0 && argv != NULL) {
        result = g_application_run(G_APPLICATION(ui->application), argc, argv);
    } else {
        char program_name[] = "openlator";
        char *default_argv[] = { program_name, NULL };
        result = g_application_run(G_APPLICATION(ui->application), 1, default_argv);
    }
    g_atomic_int_set(&ui->running, 0);
    return result;
}

int oe_linux_ui_run(OELinuxUI *ui) {
    return oe_linux_ui_run_with_arguments(ui, 0, NULL);
}

void oe_linux_ui_wake(OELinuxUI *ui) {
    if (ui != NULL) oe_linux_ui_notify(ui, OE_UI_NOTIFY_WAKE);
}

/* ── Launch prompt ──────────────────────────────────────────────────────
 * What stops a game, in plain words, and the one fix for it: the kit's window sheet
 * (it hangs from the title bar and dims only this window) in the save sheet's look. */
static void oe_prompt_dismiss(OELinuxUI *ui) {
    if (ui->prompt == NULL) return;
    if (ui->window != NULL && luma_window_get_presented_sheet(GTK_WINDOW(ui->window)) == ui->prompt)
        luma_window_dismiss_sheet(GTK_WINDOW(ui->window));
    g_clear_object(&ui->prompt);
    ui->prompt_title = ui->prompt_body = ui->prompt_problem = NULL;
    ui->prompt_primary = ui->prompt_cancel = NULL;
    g_clear_pointer(&ui->prompt_identifier, g_free);
}

static void oe_prompt_file_chosen(GObject *source, GAsyncResult *result, gpointer data) {
    OELinuxUI *ui = data;
    GError *error = NULL;
    GFile *file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, &error);
    if (file != NULL) {
        char *path = g_file_get_path(file);
        if (path != NULL && ui->prompt_identifier != NULL && ui->callbacks.system_file_install_requested != NULL)
            ui->callbacks.system_file_install_requested(ui->callbacks.context, ui->prompt_identifier, path);
        else if (path == NULL && ui->prompt_problem != NULL) {
            gtk_label_set_text(GTK_LABEL(ui->prompt_problem), "Choose a file on this computer.");
            gtk_widget_set_visible(ui->prompt_problem, TRUE);
        }
        g_free(path);
        g_object_unref(file);
    }
    g_clear_error(&error);
    oe_linux_ui_unref(ui);
}

/* Settings → Controls with one input selected (the "Set Up Buttons" answer). */
static void oe_linux_ui_open_controls(OELinuxUI *ui, const char *device) {
    g_action_group_activate_action(G_ACTION_GROUP(ui->application), "openemu-settings", NULL);
    if (ui->settings_window == NULL) return;
    GtkListBox *list = g_object_get_data(G_OBJECT(ui->settings_window), "oe-settings-list");
    if (list != NULL) gtk_list_box_select_row(list, gtk_list_box_get_row_at_index(list, 2));
    OEControlsPreferencesContext *context = ui->controls_context;
    if (context == NULL || device == NULL) return;
    for (guint i = 0; i < context->device_ids->len; i++)
        if (g_strcmp0(g_ptr_array_index(context->device_ids, i), device) == 0)
            adw_combo_row_set_selected(context->device_dropdown, i);
}

static void oe_prompt_primary(GtkButton *button, gpointer data) {
    OELinuxUI *ui = data;
    (void)button;
    if (ui->prompt_action == 1 && ui->window != NULL) {
        GtkFileDialog *dialog = gtk_file_dialog_new();
        gtk_file_dialog_set_title(dialog, gtk_button_get_label(GTK_BUTTON(ui->prompt_primary)));
        gtk_file_dialog_set_modal(dialog, TRUE);
        gtk_file_dialog_open(dialog, GTK_WINDOW(ui->window), NULL, oe_prompt_file_chosen, oe_linux_ui_ref(ui));
        g_object_unref(dialog);
        return;
    }
    char *identifier = g_strdup(ui->prompt_identifier);
    const int action = ui->prompt_action;
    oe_prompt_dismiss(ui);
    if (action == 2 && identifier != NULL && ui->callbacks.game_activated != NULL)
        ui->callbacks.game_activated(ui->callbacks.context, identifier);
    if (action == 3) oe_linux_ui_open_controls(ui, identifier);
    g_free(identifier);
}

static void oe_prompt_cancel(GtkButton *button, gpointer data) {
    (void)button;
    oe_prompt_dismiss(data);
}

static gboolean oe_prompt_key(GtkEventControllerKey *keys, guint keyval, guint keycode,
                              GdkModifierType state, gpointer data) {
    OELinuxUI *ui = data;
    (void)keys; (void)keycode; (void)state;
    if (keyval == GDK_KEY_Escape) {
        oe_prompt_dismiss(ui);
        return TRUE;
    }
    if ((keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) && ui->prompt_primary != NULL &&
        gtk_widget_get_visible(ui->prompt_primary) &&
        (ui->window == NULL || gtk_window_get_focus(GTK_WINDOW(ui->window)) == ui->prompt_primary ||
         gtk_window_get_focus(GTK_WINDOW(ui->window)) == NULL)) {
        gtk_widget_activate(ui->prompt_primary);
        return TRUE;
    }
    return FALSE;
}

static gboolean oe_prompt_open(GtkWidget *widget, GdkFrameClock *clock, gpointer data) {
    (void)clock;
    (void)data;
    gtk_widget_add_css_class(widget, "open");
    return G_SOURCE_REMOVE;
}

static GtkWidget *oe_prompt_label(const char *css) {
    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_xalign(GTK_LABEL(label), 0.5f);
    gtk_label_set_justify(GTK_LABEL(label), GTK_JUSTIFY_CENTER);
    gtk_label_set_selectable(GTK_LABEL(label), g_str_equal(css, "luma-save-error"));
    gtk_widget_add_css_class(label, css);
    return label;
}

static void oe_prompt_build(OELinuxUI *ui) {
    static gboolean styled = FALSE;
    if (!styled) {
        styled = TRUE;
        luma_ui_add_style_resource("/org/projectluma/platform/luma-save-sheet.css",
                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    }
    GtkWidget *scrim = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(scrim, "luma-save-scrim");
    gtk_widget_add_css_class(scrim, "openemu-launch-prompt");
    gtk_widget_set_hexpand(scrim, TRUE);
    gtk_widget_set_vexpand(scrim, TRUE);
    GtkWidget *clamp = adw_clamp_new();
    adw_clamp_set_maximum_size(ADW_CLAMP(clamp), 380);
    adw_clamp_set_tightening_threshold(ADW_CLAMP(clamp), 380);
    gtk_widget_set_valign(clamp, GTK_ALIGN_START);
    gtk_widget_set_margin_start(clamp, 16);
    gtk_widget_set_margin_end(clamp, 16);
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_accessible_update_property(GTK_ACCESSIBLE(card), GTK_ACCESSIBLE_PROPERTY_LABEL, "Game can't start", -1);
    gtk_widget_add_css_class(card, "luma-save-sheet");
    ui->prompt_title = oe_prompt_label("luma-save-title");
    ui->prompt_body = oe_prompt_label("luma-save-body");
    ui->prompt_problem = oe_prompt_label("luma-save-error");
    gtk_widget_set_visible(ui->prompt_problem, FALSE);
    GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(actions, 18);
    ui->prompt_primary = gtk_button_new_with_label("");
    gtk_widget_add_css_class(ui->prompt_primary, "luma-save-primary");
    g_signal_connect(ui->prompt_primary, "clicked", G_CALLBACK(oe_prompt_primary), ui);
    ui->prompt_cancel = gtk_button_new_with_label("Cancel");
    gtk_widget_add_css_class(ui->prompt_cancel, "luma-save-secondary");
    g_signal_connect(ui->prompt_cancel, "clicked", G_CALLBACK(oe_prompt_cancel), ui);
    gtk_box_append(GTK_BOX(actions), ui->prompt_primary);
    gtk_box_append(GTK_BOX(actions), ui->prompt_cancel);
    gtk_box_append(GTK_BOX(card), ui->prompt_title);
    gtk_box_append(GTK_BOX(card), ui->prompt_body);
    gtk_box_append(GTK_BOX(card), ui->prompt_problem);
    gtk_box_append(GTK_BOX(card), actions);
    adw_clamp_set_child(ADW_CLAMP(clamp), card);
    gtk_box_append(GTK_BOX(scrim), clamp);
    ui->prompt = g_object_ref_sink(scrim);
}

int oe_linux_ui_show_launch_prompt(OELinuxUI *ui, const char *title, const char *message,
                                   const char *problem, const char *action_label, int action,
                                   const char *identifier, int present) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying) || ui->window == NULL || title == NULL ||
        action < 0 || action > 3) return 0;
    if (ui->prompt == NULL && !present) return 1;
    const gboolean fresh = ui->prompt == NULL;
    if (fresh) oe_prompt_build(ui);
    gtk_label_set_text(GTK_LABEL(ui->prompt_title), title);
    gtk_label_set_text(GTK_LABEL(ui->prompt_body), message != NULL ? message : "");
    gtk_widget_set_visible(ui->prompt_body, message != NULL && message[0] != '\0');
    gtk_label_set_text(GTK_LABEL(ui->prompt_problem), problem != NULL ? problem : "");
    gtk_widget_set_visible(ui->prompt_problem, problem != NULL && problem[0] != '\0');
    ui->prompt_action = action;
    g_free(ui->prompt_identifier);
    ui->prompt_identifier = g_strdup(identifier);
    const gboolean acts = action != 0 && action_label != NULL && action_label[0] != '\0';
    gtk_button_set_label(GTK_BUTTON(ui->prompt_primary), acts ? action_label : "OK");
    gtk_button_set_label(GTK_BUTTON(ui->prompt_cancel), action >= 2 ? "Not Now" : "Cancel");
    gtk_widget_set_visible(ui->prompt_cancel, acts);
    if (!acts) ui->prompt_action = 0;
    if (fresh) {
        GtkEventController *keys = gtk_event_controller_key_new();
        g_signal_connect(keys, "key-pressed", G_CALLBACK(oe_prompt_key), ui);
        oe_sheet_clear_status(ui->prompt, GTK_WINDOW(ui->window));
        luma_window_present_sheet(GTK_WINDOW(ui->window), ui->prompt, keys);
        g_object_unref(keys);
        gtk_window_present(GTK_WINDOW(ui->window));
        if (adw_get_enable_animations(ui->prompt))
            gtk_widget_add_tick_callback(ui->prompt, oe_prompt_open, NULL, NULL);
        else
            gtk_widget_add_css_class(ui->prompt, "open");
    }
    gtk_widget_grab_focus(ui->prompt_primary);
    return 1;
}

void oe_linux_ui_dismiss_launch_prompt(OELinuxUI *ui) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) return;
    oe_prompt_dismiss(ui);
}

void oe_linux_ui_quit(OELinuxUI *ui) {
    oe_linux_ui_schedule_command(ui, OE_UI_COMMAND_QUIT, NULL, FALSE);
}

void oe_linux_ui_present(OELinuxUI *ui) {
    oe_linux_ui_schedule_command(ui, OE_UI_COMMAND_PRESENT, NULL, FALSE);
}

void oe_linux_ui_show_library(OELinuxUI *ui) {
    oe_linux_ui_schedule_command(ui, OE_UI_COMMAND_SHOW_LIBRARY, NULL, FALSE);
}

void oe_linux_ui_select_system(OELinuxUI *ui, const char *identifier) {
    oe_linux_ui_schedule_command(ui, OE_UI_COMMAND_SELECT_SYSTEM, identifier, FALSE);
}

void oe_linux_ui_show_game(OELinuxUI *ui, const char *title) {
    oe_linux_ui_schedule_command(ui, OE_UI_COMMAND_SHOW_GAME, title, FALSE);
}

void oe_linux_ui_set_game_subtitle(OELinuxUI *ui, const char *subtitle) {
    oe_linux_ui_schedule_command(ui, OE_UI_COMMAND_GAME_SUBTITLE, subtitle, FALSE);
}

void oe_linux_ui_set_game_paused(OELinuxUI *ui, int paused) {
    oe_linux_ui_schedule_command(ui, OE_UI_COMMAND_GAME_PAUSED, NULL, paused != 0);
}

void oe_linux_ui_set_save_available(OELinuxUI *ui, int available) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) return;
    ui->save_available = available != 0;
    if (ui->player_save_item != NULL)
        luma_bar_item_set_sensitive(ui->player_save_item, ui->save_available);
    if (ui->player_screenshot_button != NULL)
        gtk_widget_set_sensitive(ui->player_screenshot_button, ui->save_available);
}

static void oe_linux_ui_sync_library_counts(OELinuxUI *ui) {
    if (ui == NULL) {
        return;
    }
    unsigned int all_games = ui->count_all_games;
    unsigned int recently_played = ui->count_recently_played;
    unsigned int favorites = ui->count_favorites;
    char text[32];
    if (ui->all_games_count_label != NULL) {
        g_snprintf(text, sizeof(text), "%u", all_games);
        gtk_label_set_text(ui->all_games_count_label, text);
    }
    if (ui->recent_games_count_label != NULL) {
        g_snprintf(text, sizeof(text), "%u", recently_played);
        gtk_label_set_text(ui->recent_games_count_label, text);
    }
    if (ui->favorite_games_count_label != NULL) {
        g_snprintf(text, sizeof(text), "%u", favorites);
        gtk_label_set_text(ui->favorite_games_count_label, text);
    }
    if (ui->footer_count_label != NULL) {
        g_snprintf(
            text, sizeof(text), "%u game%s", all_games, all_games == 1 ? "" : "s"
        );
        gtk_label_set_text(ui->footer_count_label, text);
    }
}

void oe_linux_ui_set_library_counts(
    OELinuxUI *ui,
    unsigned int all_games,
    unsigned int recently_played,
    unsigned int favorites
) {
    if (ui == NULL) {
        return;
    }
    ui->count_all_games = all_games;
    ui->count_recently_played = recently_played;
    ui->count_favorites = favorites;
    oe_linux_ui_sync_library_counts(ui);
    oe_linux_ui_rebuild_navigation(ui);
}

void oe_linux_ui_set_status(OELinuxUI *ui, const char *message, int busy) {
    oe_linux_ui_schedule_command(
        ui,
        OE_UI_COMMAND_STATUS,
        message,
        busy != 0
    );
}

void oe_linux_ui_set_error(OELinuxUI *ui, const char *message) {
    oe_linux_ui_schedule_command(ui, OE_UI_COMMAND_ERROR, message, FALSE);
}

size_t oe_linux_ui_copy_frame(OELinuxUI *ui, uint8_t *destination, size_t capacity,
    uint32_t *width, uint32_t *height, double *aspect) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) return 0;
    return oe_frame_mailbox_copy(ui->frames, destination, capacity, width, height, aspect);
}

const char *oe_linux_ui_key_name(uint32_t keyval) {return oe_linux_ui_key_label(keyval);}


/* ---------- Phone stage ---------- */
static GtkWidget *oe_player_host(OELinuxUI *ui) {
    if (ui->player_window != NULL) return GTK_WIDGET(ui->player_window);
    if (ui->stage != NULL && ui->window != NULL) return GTK_WIDGET(ui->window);
    return NULL;
}
static gboolean oe_is_player_window(OELinuxUI *ui, GtkWindow *window) {
    if (window == NULL) return FALSE;
    if (ui->player_window != NULL && window == GTK_WINDOW(ui->player_window)) return TRUE;
    return ui->stage_shown && window == GTK_WINDOW(ui->window);
}
static void oe_stage_hidden(gpointer data) {
    OELinuxUI *ui = data;
    if (ui->stage == NULL || ui->showing_game) return;
    gtk_widget_set_visible(ui->stage, FALSE);
    if (ui->skin_clear_pending && ui->skin_view != NULL) {
        ui->skin_clear_pending = FALSE;
        ui->skin_set = FALSE;
        oe_skin_view_set_skin(OE_SKIN_VIEW(ui->skin_view), NULL, 0);
        oe_skin_apply_mode(ui);
    }
    if (ui->window != NULL) gtk_widget_child_focus(GTK_WIDGET(ui->games_content_stack), GTK_DIR_TAB_FORWARD);
}
static void oe_stage_show(OELinuxUI *ui) {
    if (ui->stage == NULL) return;
    oe_skin_apply_mode(ui);
    oe_linux_ui_refresh_touch(ui);
    if (ui->stage_shown) return;
    ui->stage_shown = TRUE;
    gtk_widget_set_visible(ui->stage, TRUE);
    if (oe_skin_active(ui)) {
        oe_skin_view_morph(OE_SKIN_VIEW(ui->skin_view), TRUE, ui->morph_has_source ? &ui->morph_source : NULL,
                           ui->morph_cover, NULL, NULL);
        gtk_widget_grab_focus(ui->skin_view);
        if (oe_skin_view_debug_touch()) oe_skin_view_dump_ancestors(ui->skin_view);
        if (ui->player_actions != NULL) {
            g_clear_handle_id(&ui->player_hud_hide_source_id, g_source_remove);
            oe_player_hud_shown(ui, FALSE);
        }
    } else oe_game_take_focus(ui);
}
static void oe_stage_hide(OELinuxUI *ui) {
    if (ui->stage == NULL || !ui->stage_shown) return;
    ui->stage_shown = FALSE;
    if (oe_skin_active(ui) && gtk_widget_get_mapped(ui->skin_view)) {
        oe_skin_view_reset_input(OE_SKIN_VIEW(ui->skin_view));
        oe_skin_view_morph(OE_SKIN_VIEW(ui->skin_view), FALSE, ui->morph_has_source ? &ui->morph_source : NULL,
                           ui->morph_cover, G_CALLBACK(oe_stage_hidden), ui);
    } else oe_stage_hidden(ui);
}

void oe_linux_ui_set_skin(OELinuxUI *ui, const OELinuxUISkin *skin, uint64_t generation) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) {
        if (skin != NULL && skin->destroy != NULL) skin->destroy(skin->renderer);
        return;
    }
    g_assert(g_thread_self() == ui->owner_thread);
    GtkWidget *view = oe_skin_ensure_view(ui);
    /* While the stage morphs back to the library, the old skin stays until it is gone. */
    if (skin == NULL && ui->stage != NULL && gtk_widget_get_visible(ui->stage) && !ui->stage_shown) {
        ui->skin_clear_pending = TRUE;
        return;
    }
    ui->skin_clear_pending = FALSE;
    ui->skin_set = skin != NULL;
    ui->skin_generation = generation;
    oe_skin_view_set_skin(OE_SKIN_VIEW(view), skin, generation);
    oe_skin_apply_mode(ui);
    oe_linux_ui_refresh_touch(ui);
}

static void oe_skin_editor_command(void *context, uint32_t command, const char *target, const char *key, const char *text, double x, double y) {
    oe_skin_command(context, command, target, key, text, x, y);
}
static gboolean oe_skin_editor_close_request(GtkWindow *window, gpointer data) {
    (void)window;
    oe_skin_command(data, OE_LINUX_UI_SKIN_EDIT_CLOSE, NULL, NULL, NULL, 0, 0);
    return TRUE;
}
static void oe_skin_editor_breakpoint(AdwBreakpoint *breakpoint, gpointer data, gboolean applied) {
    OELinuxUI *ui = data;
    (void)breakpoint;
    if (ui->skin_editor != NULL) oe_skin_editor_set_narrow(ui->skin_editor, applied);
}
static void oe_skin_editor_applied(AdwBreakpoint *breakpoint, gpointer data) {oe_skin_editor_breakpoint(breakpoint, data, TRUE);}
static void oe_skin_editor_unapplied(AdwBreakpoint *breakpoint, gpointer data) {oe_skin_editor_breakpoint(breakpoint, data, FALSE);}
void oe_linux_ui_set_skin_editor(OELinuxUI *ui, const OELinuxUISkinEditor *editor) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying)) {
        if (editor != NULL && editor->skin != NULL && editor->skin->destroy != NULL) editor->skin->destroy(editor->skin->renderer);
        return;
    }
    g_assert(g_thread_self() == ui->owner_thread);
    if (editor == NULL || !editor->open) {
        if (editor != NULL && editor->skin != NULL && editor->skin->destroy != NULL) editor->skin->destroy(editor->skin->renderer);
        if (ui->skin_editor_window != NULL) gtk_window_destroy(GTK_WINDOW(ui->skin_editor_window));
        ui->skin_editor_window = NULL;
        ui->skin_editor = NULL;
        return;
    }
    if (ui->skin_editor_window == NULL) {
        LumaContext *context = luma_context_new_from_environment();
        GtkWidget *window = luma_application_window_new(ui->application, context);
        g_object_unref(context);
        luma_application_window_set_identity(LUMA_APPLICATION_WINDOW(window), "OpenLator", "Skin Editor", ui->icon_name);
        gtk_window_set_default_size(GTK_WINDOW(window), 900, 720);
        gtk_widget_set_size_request(window, 360, 480);
        ui->skin_editor = oe_skin_editor_new(oe_skin_editor_command, ui);
        luma_application_window_set_body(LUMA_APPLICATION_WINDOW(window), ui->skin_editor);
        AdwBreakpoint *narrow = adw_breakpoint_new(adw_breakpoint_condition_parse("max-width: 600px"));
        g_signal_connect(narrow, "apply", G_CALLBACK(oe_skin_editor_applied), ui);
        g_signal_connect(narrow, "unapply", G_CALLBACK(oe_skin_editor_unapplied), ui);
        adw_application_window_add_breakpoint(ADW_APPLICATION_WINDOW(window), narrow);
        if (ui->fullscreen_mobile) oe_skin_editor_set_narrow(ui->skin_editor, TRUE);
        g_signal_connect(window, "close-request", G_CALLBACK(oe_skin_editor_close_request), ui);
        GtkWindow *parent = GTK_WINDOW(ui->settings_window != NULL && gtk_widget_get_visible(GTK_WIDGET(ui->settings_window)) ? GTK_WIDGET(ui->settings_window) : GTK_WIDGET(ui->window));
        gtk_window_set_transient_for(GTK_WINDOW(window), parent);
        ui->skin_editor_window = window;
        gtk_window_present(GTK_WINDOW(window));
    }
    oe_skin_editor_update(ui->skin_editor, editor);
}
void oe_linux_ui_copy_text(OELinuxUI *ui, const char *text) {
    if (ui == NULL || g_atomic_int_get(&ui->destroying) || text == NULL) return;
    GdkDisplay *display = gdk_display_get_default();
    if (display != NULL) gdk_clipboard_set_text(gdk_display_get_clipboard(display), text);
}
int oe_linux_ui_skin_state(OELinuxUI *ui, OELinuxUISkinState *state) {
    if (ui == NULL || state == NULL || ui->skin_view == NULL) return 0;
    memset(state, 0, sizeof(*state));
    OESkinViewState view;
    oe_skin_view_get_state(OE_SKIN_VIEW(ui->skin_view), &view);
    state->active = oe_skin_active(ui) && ui->stage_shown;
    state->landscape = view.landscape;
    state->rendered = view.rendered;
    state->progress = view.progress;
    state->render_ms = view.render_ms;
    state->renders = view.renders;
    state->pressed = view.pressed;
    state->width = view.width;
    state->height = view.height;
    state->lcd_x = view.lcd_x; state->lcd_y = view.lcd_y;
    state->lcd_width = view.lcd_width; state->lcd_height = view.lcd_height;
    state->editor_open = ui->skin_editor_window != NULL;
    state->touch_events = view.touch_events;
    state->event_delay_ms = view.event_delay_ms;
    /* In window coordinates, like the synthetic touches. */
    graphene_point_t out;
    if (ui->window != NULL && gtk_widget_compute_point(ui->skin_view, GTK_WIDGET(ui->window),
            &GRAPHENE_POINT_INIT((float)view.lcd_x, (float)view.lcd_y), &out)) {
        state->lcd_x = out.x; state->lcd_y = out.y;
    }
    return 1;
}
int oe_linux_ui_skin_touch(OELinuxUI *ui, uint32_t finger, double x, double y, int phase) {
    if (ui == NULL || ui->skin_view == NULL || ui->window == NULL || !oe_skin_active(ui)) return 0;
    graphene_point_t out;
    if (!gtk_widget_compute_point(GTK_WIDGET(ui->window), ui->skin_view, &GRAPHENE_POINT_INIT((float)x, (float)y), &out)) return 0;
    oe_skin_view_touch(OE_SKIN_VIEW(ui->skin_view), 1000 + finger, out.x, out.y, phase);
    return 1;
}
int oe_linux_ui_skin_save_png(OELinuxUI *ui, const char *path) {
    if (ui == NULL || path == NULL) return 0;
    GtkWidget *view = ui->skin_editor != NULL ? GTK_WIDGET(oe_skin_editor_get_view(ui->skin_editor)) : ui->skin_view;
    return view != NULL && oe_skin_view_save_png(OE_SKIN_VIEW(view), path);
}
int oe_linux_ui_answer_sheet_for_test(OELinuxUI *ui, int answer) {
    if (ui == NULL || ui->window == NULL) return 0;
    LumaSaveSheet *sheet = luma_save_sheet_get_for_window(GTK_WINDOW(ui->window));
    if (sheet == NULL || !luma_save_sheet_get_open(sheet)) return 0;
    if (answer == 0) luma_save_sheet_activate_cancel(sheet);
    else if (answer == 1) luma_save_sheet_activate_primary(sheet);
    else if (answer == 3) luma_save_sheet_activate_discard(sheet);
    else {
        GtkWidget *start_over = oe_find_labelled(luma_save_sheet_get_card(sheet), "Start Over");
        if (start_over == NULL) start_over = oe_find_labelled(GTK_WIDGET(ui->window), "Start Over");
        if (start_over == NULL) return 0;
        g_signal_emit_by_name(start_over, "clicked");
    }
    return 1;
}
int oe_linux_ui_close_for_test(OELinuxUI *ui) {
    if (ui == NULL || ui->window == NULL) return 0;
    /* What GTK does when the compositor asks the window to close. */
    gtk_window_close(GTK_WINDOW(ui->window));
    return 1;
}
int oe_linux_ui_resize_for_test(OELinuxUI *ui, int width, int height) {
    if (ui != NULL && ui->window != NULL && width == -1 && height == -1) {
        /* The whole screen, as a phone shell gives it (real-touch tests under a compositor). */
        gtk_window_fullscreen(GTK_WINDOW(ui->window));
        return 1;
    }
    if (ui == NULL || ui->window == NULL || width < 1 || height < 1) return 0;
    GtkWindow *window = GTK_WINDOW(ui->window);
    gtk_widget_set_size_request(GTK_WIDGET(window), MIN(width, 360), MIN(height, 294));
    gtk_widget_set_visible(GTK_WIDGET(window), FALSE);
    gtk_window_set_default_size(window, width, height);
    gtk_window_present(window);
    /* Without a window manager an X11 window keeps its size; ask the server
     * directly (looked up at run time, so other backends are unaffected). */
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
    if (surface != NULL && strstr(G_OBJECT_TYPE_NAME(surface), "X11") != NULL) {
        void *(*xdisplay)(GdkDisplay *) = (void *(*)(GdkDisplay *))dlsym(RTLD_DEFAULT, "gdk_x11_display_get_xdisplay");
        unsigned long (*xid)(GdkSurface *) = (unsigned long (*)(GdkSurface *))dlsym(RTLD_DEFAULT, "gdk_x11_surface_get_xid");
        int (*resize)(void *, unsigned long, unsigned, unsigned) = (int (*)(void *, unsigned long, unsigned, unsigned))dlsym(RTLD_DEFAULT, "XResizeWindow");
        int (*flush)(void *) = (int (*)(void *))dlsym(RTLD_DEFAULT, "XFlush");
        if (xdisplay && xid && resize && flush) {
            void *display = xdisplay(gdk_surface_get_display(surface));
            int scale = gdk_surface_get_scale_factor(surface);
            resize(display, xid(surface), (unsigned)(width * scale), (unsigned)(height * scale));
            flush(display);
        }
    }
    return 1;
}
int oe_linux_ui_library_layout(OELinuxUI *ui, int *minimum, int *width, int *height) {
    if (ui == NULL || ui->window == NULL) return 0;
    GtkWidget *content = adw_application_window_get_content(ADW_APPLICATION_WINDOW(ui->window));
    if (ui->stage_overlay != NULL) content = OE_CLIP_BIN(gtk_overlay_get_child(GTK_OVERLAY(ui->stage_overlay)))->child;
    if (content == NULL) return 0;
    int min = 0;
    gtk_widget_measure(content, GTK_ORIENTATION_HORIZONTAL, -1, &min, NULL, NULL, NULL);
    GtkWidget *frame = ui->stage_overlay != NULL ? ui->stage_overlay : content;
    if (minimum) *minimum = min;
    if (width) *width = gtk_widget_get_width(frame);
    if (height) *height = gtk_widget_get_height(frame);
    return 1;
}
static gboolean oe_has_words(GtkWidget *widget, const char *text) {
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c != NULL; c = gtk_widget_get_next_sibling(c)) {
        if (GTK_IS_LABEL(c) && g_strcmp0(gtk_label_get_text(GTK_LABEL(c)), text) == 0) return TRUE;
        if (oe_has_words(c, text)) return TRUE;
    }
    return FALSE;
}
static GtkWidget *oe_find_labelled(GtkWidget *widget, const char *text) {
    if (widget == NULL || !gtk_widget_get_mapped(widget)) return NULL;
    if (g_strcmp0(gtk_widget_get_tooltip_text(widget), text) == 0) return widget;
    if (GTK_IS_BUTTON(widget) && oe_has_words(widget, text)) return widget;
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c != NULL; c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *found = oe_find_labelled(c, text);
        if (found != NULL) return found;
    }
    return NULL;
}
int oe_linux_ui_widget_point(OELinuxUI *ui, const char *text, double *x, double *y) {
    if (ui == NULL || ui->window == NULL || text == NULL) return 0;
    GtkWidget *found = oe_find_labelled(GTK_WIDGET(ui->window), text);
    graphene_rect_t bounds;
    if (found == NULL || !gtk_widget_compute_bounds(found, GTK_WIDGET(ui->window), &bounds)) return 0;
    *x = bounds.origin.x + bounds.size.width / 2;
    *y = bounds.origin.y + bounds.size.height / 2;
    return 1;
}
static void oe_count_labels(GtkWidget *widget, OELinuxUIPhoneBar *bar) {
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c != NULL; c = gtk_widget_get_next_sibling(c)) {
        if (!gtk_widget_get_mapped(c)) continue;
        if (GTK_IS_LABEL(c) && gtk_label_get_text(GTK_LABEL(c))[0] != '\0') {
            int natural = 0;
            gtk_widget_measure(c, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &natural, NULL, NULL);
            /* An ellipsis, or less room than the words need, both cut a label short. */
            gboolean cut = pango_layout_is_ellipsized(gtk_label_get_layout(GTK_LABEL(c))) ||
                (gtk_label_get_ellipsize(GTK_LABEL(c)) != PANGO_ELLIPSIZE_NONE &&
                 gtk_widget_get_width(c) + 1 < natural);
            bar->labels++;
            if (cut) bar->truncated_labels++;
        }
        oe_count_labels(c, bar);
    }
}
int oe_linux_ui_phone_bar(OELinuxUI *ui, OELinuxUIPhoneBar *bar) {
    if (ui == NULL || ui->window == NULL || bar == NULL) return 0;
    memset(bar, 0, sizeof(*bar));
    GtkWidget *window = GTK_WIDGET(ui->window);
    bar->window_width = gtk_widget_get_width(window);
    const gboolean playing = ui->stage != NULL && gtk_widget_get_visible(ui->stage);
    GtkWidget *center = GTK_WIDGET(playing ? ui->player_actions : ui->library_actions);
    graphene_rect_t bounds;
    if (center != NULL && gtk_widget_get_mapped(center) && gtk_widget_compute_bounds(center, window, &bounds)) {
        bar->bar_x = bounds.origin.x;
        bar->bar_width = bounds.size.width;
        oe_count_labels(center, bar);
    }
    /* View controls: the island's one button, the bar's mode switch, a size slider. */
    GtkWidget *controls[] = {oe_find_labelled(window, "View"), ui->view_modes ? GTK_WIDGET(ui->view_modes) : NULL, ui->zoom_scale};
    for (guint i = 0; i < G_N_ELEMENTS(controls); i++)
        if (controls[i] != NULL && gtk_widget_get_mapped(controls[i]) && gtk_widget_get_child_visible(controls[i])) bar->view_controls++;
    if (ui->player_actions != NULL)
        bar->hud_shown = gtk_widget_get_mapped(GTK_WIDGET(ui->player_actions)) &&
                         !gtk_widget_has_css_class(GTK_WIDGET(ui->player_actions), "oe-hud-hidden");
    bar->hud_handle = ui->hud_handle != NULL && gtk_widget_get_mapped(ui->hud_handle);
    bar->grown = center != NULL && luma_action_center_get_grown(LUMA_ACTION_CENTER(center)) != NULL;
    const char *sections[] = {"library", "states", "screenshots", "homebrew"}, *views[] = {"grid", "flow", "list"};
    for (int i = 0; i < 4; i++) if (ui->section_modes && g_strcmp0(luma_mode_switch_get_current(ui->section_modes), sections[i]) == 0) bar->section = i;
    for (int i = 0; i < 3; i++) if (ui->view_modes && g_strcmp0(luma_mode_switch_get_current(ui->view_modes), views[i]) == 0) bar->view = i;
    bar->notice = ui->save_feedback_id != 0;
    bar->paused = ui->game_paused;
    return 1;
}
int oe_linux_ui_first_game_point(OELinuxUI *ui, double *x, double *y) {
    if (ui == NULL || ui->window == NULL || ui->grid_view == NULL || !gtk_widget_get_mapped(GTK_WIDGET(ui->grid_view))) return 0;
    for (GtkWidget *c = gtk_widget_get_first_child(GTK_WIDGET(ui->grid_view)); c != NULL; c = gtk_widget_get_next_sibling(c)) {
        graphene_rect_t bounds;
        if (!gtk_widget_get_mapped(c) || !gtk_widget_compute_bounds(c, GTK_WIDGET(ui->window), &bounds) || bounds.size.width < 8) continue;
        /* The cover, not its caption: a third of the way down the cell. */
        *x = bounds.origin.x + bounds.size.width / 2;
        *y = bounds.origin.y + bounds.size.height / 3;
        return 1;
    }
    return 0;
}
int oe_linux_ui_save_window_png(OELinuxUI *ui, const char *path) {
    if (ui == NULL || ui->window == NULL || path == NULL) return 0;
    GtkWidget *widget = GTK_WIDGET(ui->window);
    GdkPaintable *paintable = gtk_widget_paintable_new(widget);
    double scale = gdk_surface_get_scale(gtk_native_get_surface(GTK_NATIVE(widget)));
    int w = gtk_widget_get_width(widget), h = gtk_widget_get_height(widget);
    GtkSnapshot *snapshot = gtk_snapshot_new();
    gtk_snapshot_scale(snapshot, (float)scale, (float)scale);
    gdk_paintable_snapshot(paintable, snapshot, w, h);
    GskRenderNode *node = gtk_snapshot_free_to_node(snapshot);
    gboolean saved = FALSE;
    if (node != NULL) {
        GdkTexture *texture = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(widget)), node,
                                                         &GRAPHENE_RECT_INIT(0, 0, (float)(w * scale), (float)(h * scale)));
        saved = texture != NULL && gdk_texture_save_to_png(texture, path);
        g_clear_object(&texture);
        gsk_render_node_unref(node);
    }
    g_object_unref(paintable);
    return saved;
}
int oe_linux_ui_skin_editor_drag(OELinuxUI *ui, const char *part, double x, double y) {
    if (ui == NULL || ui->skin_editor == NULL || part == NULL) return 0;
    OESkinView *view = oe_skin_editor_get_view(ui->skin_editor);
    /* Not laid out yet: the caller tries again. */
    if (!gtk_widget_get_mapped(GTK_WIDGET(view)) || gtk_widget_get_width(GTK_WIDGET(view)) < 8) return 0;
    double cx = 0, cy = 0;
    if (!oe_skin_view_part_centre(view, part, &cx, &cy)) return 0;
    double wx, wy, tx, ty;
    oe_skin_view_from_design(view, cx, cy, &wx, &wy);
    oe_skin_view_from_design(view, x, y, &tx, &ty);
    oe_skin_view_touch(view, 77, wx, wy, OE_SKIN_TOUCH_BEGIN);
    oe_skin_view_touch(view, 77, (wx + tx) / 2, (wy + ty) / 2, OE_SKIN_TOUCH_UPDATE);
    oe_skin_view_touch(view, 77, tx, ty, OE_SKIN_TOUCH_UPDATE);
    oe_skin_view_touch(view, 77, tx, ty, OE_SKIN_TOUCH_END);
    return 1;
}

int oe_linux_ui_controller_route(OELinuxUI *ui) {
    if (ui==NULL || g_atomic_int_get(&ui->destroying)) return 0;
    g_assert(g_thread_self()==ui->owner_thread);
    GtkWindow *window=gtk_application_get_active_window(ui->application);
    if (window==NULL || !gtk_window_is_active(window)) return 0;
    if (oe_tv_menu_open(ui->tv) && !oe_tv_capturing(ui->tv)) return 1; /* the in-game menu is the remote's */
    if (ADW_IS_APPLICATION_WINDOW(window) && adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window))!=NULL) return 1;
    return ui->showing_game && oe_is_player_window(ui, window) ? 2 : 1;
}
int oe_linux_ui_navigate(OELinuxUI *ui,OELinuxUINavigation command) {
    if (ui==NULL || g_atomic_int_get(&ui->destroying) || command>OE_LINUX_UI_NAVIGATE_NEXT) return 0;
    g_assert(g_thread_self()==ui->owner_thread);
    if (oe_tv_get_active(ui->tv) && ui->settings_window == NULL) return oe_tv_navigate(ui->tv, (int)command) ? 1 : 0;
    if (command>OE_LINUX_UI_NAVIGATE_MENU) return 0;
    GtkWindow *window=gtk_application_get_active_window(ui->application);
    if (window==NULL || !gtk_window_is_active(window)) {
        window=ui->settings_window!=NULL ? ui->settings_window :
            ui->showing_game ? GTK_WINDOW(ui->player_window) : GTK_WINDOW(ui->window);
    }
    if (window==NULL) return 0;
    gtk_window_set_focus_visible(window,TRUE);
    GtkWidget *focus=gtk_window_get_focus(window);
    if (command==OE_LINUX_UI_NAVIGATE_MENU) {
        g_action_group_activate_action(G_ACTION_GROUP(ui->application),"openemu-settings",NULL);return 1;
    }
    if (command==OE_LINUX_UI_NAVIGATE_BACK) {
        AdwDialog *dialog=ADW_IS_APPLICATION_WINDOW(window) ? adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window)) : NULL;
        GtkWidget *popover=focus!=NULL ? gtk_widget_get_ancestor(focus,GTK_TYPE_POPOVER) : NULL;
        if (dialog!=NULL) adw_dialog_close(dialog);
        else if (popover!=NULL) gtk_popover_popdown(GTK_POPOVER(popover));
        else if (window==ui->settings_window) gtk_window_close(window);
        else if (ui->stage_shown && window==GTK_WINDOW(ui->window)) {
            /* Phone: Back leaves the game for the library (the close sheet asks first). */
            if (ui->callbacks.game_closed != NULL) ui->callbacks.game_closed(ui->callbacks.context);
        }
        else if (window==GTK_WINDOW(ui->player_window)) {
            if (ui->game_paused && ui->player_pause_button!=NULL)
                oe_linux_ui_player_pause(GTK_BUTTON(ui->player_pause_button),ui);
        }
        else if (ui->sidebar_toggle!=NULL) {
            luma_sidebar_toggle_set_shown(ui->sidebar_toggle,TRUE);
            gtk_widget_child_focus(GTK_WIDGET(ui->navigation),GTK_DIR_TAB_FORWARD);
        }
        return 1;
    }
    if (focus==NULL) {
        if (oe_is_player_window(ui, window) && ui->player_pause_button!=NULL)
            gtk_widget_grab_focus(ui->player_pause_button);
        else gtk_widget_child_focus(GTK_WIDGET(window),GTK_DIR_TAB_FORWARD);
        focus=gtk_window_get_focus(window);
    }
    if (command==OE_LINUX_UI_NAVIGATE_ACTIVATE) {
        if (focus!=NULL && GTK_IS_BUTTON(focus) && gtk_widget_activate(focus)) return 1;
        gboolean in_games=focus!=NULL &&
            ((ui->grid_view!=NULL && (focus==GTK_WIDGET(ui->grid_view) || gtk_widget_is_ancestor(focus,GTK_WIDGET(ui->grid_view)))) ||
             (ui->list_view!=NULL && (focus==GTK_WIDGET(ui->list_view) || gtk_widget_is_ancestor(focus,GTK_WIDGET(ui->list_view)))) ||
             (ui->flow_view!=NULL && (focus==ui->flow_view || gtk_widget_is_ancestor(focus,ui->flow_view))));
        if (in_games && ui->selected_game_id!=NULL && ui->callbacks.game_activated!=NULL) {
            ui->callbacks.game_activated(ui->callbacks.context,ui->selected_game_id);return 1;
        }
        return focus!=NULL && gtk_widget_activate(focus);
    }
    const GtkDirectionType directions[]={GTK_DIR_UP,GTK_DIR_DOWN,GTK_DIR_LEFT,GTK_DIR_RIGHT};
    return gtk_widget_child_focus(GTK_WIDGET(window),directions[command]);
}
