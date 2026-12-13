// SPDX-License-Identifier: BSD-3-Clause
#ifndef OPENEMU_SKIN_VIEW_H
#define OPENEMU_SKIN_VIEW_H
#include "openlator_ui.h"
#include <gtk/gtk.h>

/* The phone player's console skin: the cached height-field render (drawn by the
 * renderer the application supplies), crisp prints in Figtree, the game frame
 * inside the skin's LCD rects, multi-touch input and the cover-to-screen morph.
 * Everything is laid out in the skin's design frame and fitted uniformly. */
#define OE_TYPE_SKIN_VIEW (oe_skin_view_get_type())
G_DECLARE_FINAL_TYPE(OESkinView, oe_skin_view, OE, SKIN_VIEW, GtkWidget)

typedef struct OESkinViewCallbacks {
    void *context;
    void (*input)(void *context, uint64_t generation, const char *control, int pressed);
    void (*pointer)(void *context, uint64_t generation, uint32_t screen, double x, double y, int pressed);
    void (*menu)(void *context);
    void (*stick)(void *context, uint64_t generation, const char *part, double x, double y, int active);
    /* Edit mode: a part was picked, dragged (live), or dropped (design points). */
    void (*edit)(void *context, uint32_t command, const char *part, double x, double y);
} OESkinViewCallbacks;

enum { OE_SKIN_EDIT_SELECT = 0, OE_SKIN_EDIT_DRAG = 1, OE_SKIN_EDIT_DROP = 2 };
enum { OE_SKIN_TOUCH_BEGIN = 0, OE_SKIN_TOUCH_UPDATE = 1, OE_SKIN_TOUCH_END = 2, OE_SKIN_TOUCH_CANCEL = 3 };

typedef struct OESkinViewState {
    gboolean has_skin;
    gboolean landscape;
    gboolean rendered;
    double progress;     /* morph: 0 library, 1 player */
    double render_ms;    /* the renderer's own time for the shown render (0 when cached) */
    unsigned renders;    /* renders requested from the application so far */
    unsigned pressed;    /* parts drawn pressed now */
    int width, height;   /* the render's device pixels */
    double lcd_x, lcd_y, lcd_width, lcd_height; /* first LCD in widget coordinates */
    unsigned touch_events;     /* real touch events handled */
    double event_delay_ms;     /* the longest compositor-to-view delay of those (0 when unknown) */
} OESkinViewState;

GtkWidget *oe_skin_view_new(void);
void oe_skin_view_set_callbacks(OESkinView *view, const OESkinViewCallbacks *callbacks);
/* Deep-copies the description and takes the renderer (its destroy runs when the
 * last render using it finishes). NULL clears. */
void oe_skin_view_set_skin(OESkinView *view, const OELinuxUISkin *skin, uint64_t generation);
gboolean oe_skin_view_has_skin(OESkinView *view);
/* The latest game frame (RGBA8, copied). NULL clears. */
/* The game picture showing now (a new reference), or NULL. */
GdkTexture *oe_skin_view_get_frame(OESkinView *view);
void oe_skin_view_set_frame(OESkinView *view, const uint8_t *rgba, uint32_t width, uint32_t height, size_t stride);
void oe_skin_view_reset_input(OESkinView *view);
/* One finger, in widget coordinates; the event controller and diagnostics both use it. */
void oe_skin_view_touch(OESkinView *view, uintptr_t sequence, double x, double y, int phase);
/* Routes a touch or primary-button event (from this view's controller or an
 * ancestor's): returns TRUE when the skin took it. */
gboolean oe_skin_view_event(OESkinView *view, GdkEvent *event);
/* A capture-phase gesture that claims the touches given to it at once, so no
 * ancestor (a scroller's drag, a drawer's swipe) can delay or take them. Add it
 * before the controller that routes events, and claim each sequence it routes. */
GtkEventController *oe_skin_view_claimer_new(void);
void oe_skin_view_claim(GtkEventController *claimer, GdkEvent *event);
/* OPENLATOR_DEBUG_TOUCH: the widgets above @widget and their event controllers. */
void oe_skin_view_dump_ancestors(GtkWidget *widget);
gboolean oe_skin_view_debug_touch(void);
/* Morphs from (in) or back to (out) a cover at source (widget coordinates); done runs once. */
void oe_skin_view_morph(OESkinView *view, gboolean in, const graphene_rect_t *source, GdkTexture *cover,
                        GCallback done, gpointer data);
void oe_skin_view_get_state(OESkinView *view, OESkinViewState *state);
/* Renders the widget (skin, prints and frame) at its device scale to a PNG. */
gboolean oe_skin_view_save_png(OESkinView *view, const char *path);
/* Edit mode: touches pick and drag parts instead of pressing them. */
void oe_skin_view_set_editing(OESkinView *view, gboolean editing);
void oe_skin_view_set_selection(OESkinView *view, const char *part, const double *guides, const int *vertical, size_t guide_count);
/* Edit mode, live drag: where the dragged part's outline is drawn (design points). */
void oe_skin_view_set_drag_outline(OESkinView *view, double x, double y, double width, double height, double rotation, gboolean round);
/* -1 follows the widget's aspect (the player); 0 portrait, 1 landscape (the editor). */
void oe_skin_view_set_orientation(OESkinView *view, int orientation);
/* A part's touch-area centre in design points (the current orientation). */
gboolean oe_skin_view_part_centre(OESkinView *view, const char *part, double *x, double *y);
/* Design point under a widget point, and back. */
void oe_skin_view_to_design(OESkinView *view, double x, double y, double *dx, double *dy);
void oe_skin_view_from_design(OESkinView *view, double x, double y, double *wx, double *wy);
#endif
