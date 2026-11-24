// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include <gtk/gtk.h>

G_BEGIN_DECLS

/* Scroll-edge fade: content scrolled past the top or bottom edge of a scroller
 * fades out over a short band instead of being cut hard. Each band follows the
 * distance to that end of the content, so it grows in as you scroll away from the
 * end and is gone when the content ends at that edge. The scroller's own scrollbar
 * is not faded.
 *
 * Toolkit gap: LumaUI's C kit has only the sidebar's footer fade
 * (luma_navigation_sidebar_set_footer_fade). This is the general primitive, with
 * no app dependencies, written to move into the kit as is. */
#define OE_TYPE_SCROLL_FADE (oe_scroll_fade_get_type())
G_DECLARE_FINAL_TYPE(OEScrollFade, oe_scroll_fade, OE, SCROLL_FADE, GtkWidget)

/* Wraps @scroller (a GtkScrolledWindow) and fades along its vertical adjustment. */
GtkWidget *oe_scroll_fade_new(GtkWidget *scroller);
/* The band's full length in px (default 32). */
void oe_scroll_fade_set_length(OEScrollFade *self, int length);
/* Diagnostics: how strong each band is now, 0 (none) to 1 (fully faded edge). */
double oe_scroll_fade_get_top(OEScrollFade *self);
double oe_scroll_fade_get_bottom(OEScrollFade *self);

G_END_DECLS
