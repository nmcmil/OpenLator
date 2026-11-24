// SPDX-License-Identifier: BSD-3-Clause
#include "openemu_scroll_fade.h"

struct _OEScrollFade {
    GtkWidget parent_instance;
    GtkWidget *scroller;
    GtkAdjustment *adjustment;
    int length;
};

G_DEFINE_FINAL_TYPE(OEScrollFade, oe_scroll_fade, GTK_TYPE_WIDGET)

/* Distance from each end of the content, as a share of the band: 0 at the end. */
static double oe_scroll_fade_strength(OEScrollFade *self, gboolean top) {
    if (self->adjustment == NULL || self->length <= 0) return 0;
    const double value = gtk_adjustment_get_value(self->adjustment);
    const double past = top ? value - gtk_adjustment_get_lower(self->adjustment)
                            : gtk_adjustment_get_upper(self->adjustment) -
                                  gtk_adjustment_get_page_size(self->adjustment) - value;
    return CLAMP(past / self->length, 0, 1);
}

double oe_scroll_fade_get_top(OEScrollFade *self) {
    g_return_val_if_fail(OE_IS_SCROLL_FADE(self), 0);
    return oe_scroll_fade_strength(self, TRUE);
}

double oe_scroll_fade_get_bottom(OEScrollFade *self) {
    g_return_val_if_fail(OE_IS_SCROLL_FADE(self), 0);
    return oe_scroll_fade_strength(self, FALSE);
}

static void oe_scroll_fade_snapshot(GtkWidget *widget, GtkSnapshot *snapshot) {
    OEScrollFade *self = OE_SCROLL_FADE(widget);
    if (self->scroller == NULL || !gtk_widget_get_visible(self->scroller)) return;
    const double top = oe_scroll_fade_strength(self, TRUE), bottom = oe_scroll_fade_strength(self, FALSE);
    const float width = gtk_widget_get_width(widget), height = gtk_widget_get_height(widget);
    if ((top <= 0 && bottom <= 0) || width <= 0 || height <= 0) {
        gtk_widget_snapshot_child(widget, self->scroller, snapshot);
        return;
    }
    /* The scrollbar stays whole: only the content column fades. */
    float content_width = width;
    GtkWidget *bar = GTK_IS_SCROLLED_WINDOW(self->scroller)
        ? gtk_scrolled_window_get_vscrollbar(GTK_SCROLLED_WINDOW(self->scroller)) : NULL;
    graphene_rect_t bar_bounds;
    if (bar != NULL && gtk_widget_get_mapped(bar) && gtk_widget_compute_bounds(bar, widget, &bar_bounds) &&
        bar_bounds.origin.x > width / 2)
        content_width = bar_bounds.origin.x;
    const float band = MIN((float)self->length, height / 4) / height;
    /* Smooth at both ends of each band: the edge is clear of hard lines. */
    const GskColorStop stops[] = {
        {0, {1, 1, 1, (float)(1 - top)}},
        {band * .5f, {1, 1, 1, (float)(1 - top * .4)}},
        {band, {1, 1, 1, 1}},
        {1 - band, {1, 1, 1, 1}},
        {1 - band * .5f, {1, 1, 1, (float)(1 - bottom * .4)}},
        {1, {1, 1, 1, (float)(1 - bottom)}},
    };
    const graphene_rect_t content = GRAPHENE_RECT_INIT(0, 0, content_width, height);
    const graphene_point_t start = GRAPHENE_POINT_INIT(0, 0), end = GRAPHENE_POINT_INIT(0, height);
    gtk_snapshot_push_mask(snapshot, GSK_MASK_MODE_ALPHA);
    gtk_snapshot_append_linear_gradient(snapshot, &content, &start, &end, stops, G_N_ELEMENTS(stops));
    if (content_width < width)
        gtk_snapshot_append_color(snapshot, &(GdkRGBA){1, 1, 1, 1},
                                  &GRAPHENE_RECT_INIT(content_width, 0, width - content_width, height));
    gtk_snapshot_pop(snapshot);
    gtk_widget_snapshot_child(widget, self->scroller, snapshot);
    gtk_snapshot_pop(snapshot);
}

static void oe_scroll_fade_scrolled(GtkAdjustment *adjustment, gpointer widget) {
    (void)adjustment;
    gtk_widget_queue_draw(widget);
}

static void oe_scroll_fade_dispose(GObject *object) {
    OEScrollFade *self = OE_SCROLL_FADE(object);
    if (self->adjustment != NULL) g_signal_handlers_disconnect_by_data(self->adjustment, self);
    g_clear_object(&self->adjustment);
    g_clear_pointer(&self->scroller, gtk_widget_unparent);
    G_OBJECT_CLASS(oe_scroll_fade_parent_class)->dispose(object);
}

static void oe_scroll_fade_class_init(OEScrollFadeClass *klass) {
    G_OBJECT_CLASS(klass)->dispose = oe_scroll_fade_dispose;
    GTK_WIDGET_CLASS(klass)->snapshot = oe_scroll_fade_snapshot;
    gtk_widget_class_set_layout_manager_type(GTK_WIDGET_CLASS(klass), GTK_TYPE_BIN_LAYOUT);
}

static void oe_scroll_fade_init(OEScrollFade *self) {
    self->length = 32;
}

GtkWidget *oe_scroll_fade_new(GtkWidget *scroller) {
    g_return_val_if_fail(GTK_IS_SCROLLED_WINDOW(scroller), NULL);
    OEScrollFade *self = g_object_new(OE_TYPE_SCROLL_FADE, NULL);
    self->scroller = scroller;
    gtk_widget_set_parent(scroller, GTK_WIDGET(self));
    gtk_widget_set_hexpand(GTK_WIDGET(self), TRUE);
    gtk_widget_set_vexpand(GTK_WIDGET(self), TRUE);
    self->adjustment = g_object_ref(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller)));
    g_signal_connect(self->adjustment, "value-changed", G_CALLBACK(oe_scroll_fade_scrolled), self);
    g_signal_connect(self->adjustment, "changed", G_CALLBACK(oe_scroll_fade_scrolled), self);
    return GTK_WIDGET(self);
}

void oe_scroll_fade_set_length(OEScrollFade *self, int length) {
    g_return_if_fail(OE_IS_SCROLL_FADE(self));
    self->length = MAX(0, length);
    gtk_widget_queue_draw(GTK_WIDGET(self));
}
