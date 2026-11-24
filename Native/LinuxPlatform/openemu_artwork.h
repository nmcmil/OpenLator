// SPDX-License-Identifier: BSD-3-Clause
#ifndef OPENEMU_ARTWORK_H
#define OPENEMU_ARTWORK_H
#include <gtk/gtk.h>
/* GTK-thread-only, app-owned thumbnail pipeline. No file IO/decoding on GTK.
 * Two active jobs, bounded waiting queue and 24 MiB retained-texture LRU.
 * Visible GtkPictures own their displayed paintables independently. */
void oe_artwork_client_ref(void);
void oe_artwork_client_unref(void);
void oe_artwork_cancel(GtkWidget *stack);
void oe_artwork_load(GtkWidget *stack, const char *path, int display_width);
void oe_artwork_stats(size_t *bytes, guint *entries, guint *active, guint *waiting);
#endif
