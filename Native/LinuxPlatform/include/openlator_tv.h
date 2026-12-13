// Copyright (c) 2026 OpenLator contributors
// SPDX-License-Identifier: BSD-3-Clause

/* OpenLator on a TV: the 10-foot library, game page, search and in-game menu,
 * driven by a remote or a controller. Built while the window's LumaContext is in
 * TV posture (luma_context_get_tv, live through notify::tv); desktop, tablet and
 * phone never see it. The window keeps its own content; the TV stage is laid over
 * it and the kit's generic TV frame is left off (the app has its own TV stage). */

#ifndef OPENLATOR_TV_H
#define OPENLATOR_TV_H

#include <gtk/gtk.h>
#include "openlator_ui.h"

G_BEGIN_DECLS

typedef struct OETv OETv;

typedef enum {
    OE_TV_MENU_RESUME,
    OE_TV_MENU_SAVE,
    OE_TV_MENU_LOAD,
    OE_TV_MENU_SCREENSHOT,
    OE_TV_MENU_QUIT,
    OE_TV_MENU_PAUSE,
} OETvMenuAction;

/* The game picture's look (Shader row): the GL program reads it. */
typedef enum {
    OE_TV_LOOK_ORIGINAL = 0,
    OE_TV_LOOK_SMOOTH = 1,
    OE_TV_LOOK_CRT = 2,
    OE_TV_LOOK_LCD = 3,
} OETvLook;

typedef struct OETvControl {
    const char *control;
    const char *label;
    const char *binding;
    const char *device;
    gboolean keyboard;
} OETvControl;

typedef struct OETvCallbacks {
    gpointer data;
    void (*select_system)(gpointer data, const char *system); /* NULL: every console */
    void (*sort)(gpointer data, guint mode);                   /* the app's modes: title, rating, recent, system */
    void (*search)(gpointer data, const char *query);
    void (*play)(gpointer data, const char *game, gboolean resume);
    void (*rate)(gpointer data, const char *game, guint stars);
    void (*load_save)(gpointer data, const char *save);
    void (*more)(gpointer data);
    void (*menu)(gpointer data, OETvMenuAction action, gboolean value);
    void (*look)(gpointer data, OETvLook look);
    void (*capture)(gpointer data, const char *system, const char *device, const char *control);
    void (*bind_key)(gpointer data, const char *system, const char *device, const char *control, guint keyval);
    void (*reset_controls)(gpointer data, const char *system, const char *device);
    void (*leave)(gpointer data);
} OETvCallbacks;

OETv *oe_tv_new(GtkWindow *window, GtkOverlay *overlay, GtkWidget *desktop, const OETvCallbacks *callbacks);
void oe_tv_free(OETv *tv);
void oe_tv_set_active(OETv *tv, gboolean active);
gboolean oe_tv_get_active(OETv *tv);
/* Keep the in-game layer above a game page added to the overlay after the TV. */
void oe_tv_raise(OETv *tv);

void oe_tv_set_systems(OETv *tv, const OELinuxUISidebarItem *items, guint count);
void oe_tv_set_games(OETv *tv, const OELinuxUIGame *games, guint count, guint64 total, gboolean more);
void oe_tv_set_sort(OETv *tv, guint mode);
void oe_tv_set_saved_sessions(OETv *tv, const OELinuxUISavedSession *items, guint count, gboolean append, guint64 total);
void oe_tv_set_screenshots(OETv *tv, const OELinuxUIScreenshot *items, guint count, gboolean append, guint64 total);
void oe_tv_set_save_states(OETv *tv, const OELinuxUISaveState *items, guint count);
void oe_tv_set_controls(OETv *tv, const char *system, const char *system_name, const OETvControl *controls, guint count);

/* The game: launched, shown, paused (from the app or a controller's guide button), closed. */
void oe_tv_game_shown(OETv *tv, gboolean shown, const char *title, const char *system);
void oe_tv_game_paused(OETv *tv, gboolean paused);
/* Answers the app's own questions on a TV, where a sheet would break the flow:
 * Continue? follows what was chosen (Play or Resume); a close quick-saves. */
int oe_tv_continue_answer(OETv *tv);
void oe_tv_toast(OETv *tv, const char *icon, const char *title);

/* Remote keys and controller navigation (OELinuxUINavigation, plus the shoulders). */
gboolean oe_tv_navigate(OETv *tv, int command);
gboolean oe_tv_menu_open(OETv *tv);
gboolean oe_tv_capturing(OETv *tv);

/* Tests and conform captures: drive the TV to a named state (library, picker,
 * game, menu, shader, controls, search). */
gboolean oe_tv_goto_state(OETv *tv, const char *state);

G_END_DECLS

#endif
