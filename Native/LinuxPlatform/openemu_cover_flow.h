// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include <gtk/gtk.h>

G_BEGIN_DECLS

/* Cover Flow: the selected box faces you at full size; its neighbours turn away
 * and recede in perspective, standing over a soft reflection. Driven by a
 * GtkSingleSelection; the app supplies the art widgets. */
typedef struct {
    GtkWidget *(*create_art)(gpointer data);
    /* Binds a game into an art widget at a square budget; G_MAXUINT unbinds. */
    void (*bind_art)(GtkWidget *art, guint position, int budget, gpointer data);
    void (*resize_art)(GtkWidget *art, int budget, gpointer data);
    void (*activate)(guint position, gpointer data);
    void (*context)(guint position, GtkWidget *flow, double x, double y, gpointer data);
    /* The cover the art shows, or NULL while it shows a placeholder (then the art
     * widget itself is drawn). The box's depth is the art's "oe-box-depth" data:
     * permille of the box's height. */
    GdkTexture *(*art_texture)(GtkWidget *art, gpointer data);
} OECoverFlowCallbacks;

#define OE_TYPE_COVER_FLOW (oe_cover_flow_get_type())
G_DECLARE_FINAL_TYPE(OECoverFlow, oe_cover_flow, OE, COVER_FLOW, GtkWidget)

GtkWidget *oe_cover_flow_new(GtkSingleSelection *selection, const OECoverFlowCallbacks *callbacks, gpointer data);
/* The Cover size slider's value (the grid's square budget); the focus box is
 * twice that, fitted to the stage. */
void oe_cover_flow_set_size(OECoverFlow *self, int grid_budget);
/* Touch: one tap on the box facing you opens it (desktop: a double click). */
void oe_cover_flow_set_single_tap(OECoverFlow *self, gboolean single_tap);
void oe_cover_flow_set_caption(OECoverFlow *self, const char *title, const char *detail);
/* Rebinds every visible cover (the games changed in place). */
void oe_cover_flow_refresh(OECoverFlow *self);
/* Value runs over the covers; the page is what the stage shows (paging). */
GtkAdjustment *oe_cover_flow_get_adjustment(OECoverFlow *self);
/* Diagnostics. */
void oe_cover_flow_get_focus_size(GtkWidget *flow, int *width, int *height);
int oe_cover_flow_get_budget(GtkWidget *flow);
double oe_cover_flow_get_position(GtkWidget *flow);

G_END_DECLS
