// SPDX-License-Identifier: BSD-3-Clause
// Synthetic solid-colour files only: validate async ownership and cache bounds.
#include "../../Native/LinuxPlatform/openemu_artwork.h"
#include <assert.h>
#include <stdio.h>
#include <glib/gstdio.h>

static GtkWidget *tile(void) {
    GtkWidget *stack = gtk_stack_new();
    g_object_ref_sink(stack);
    GtkWidget *picture = gtk_picture_new();
    gtk_picture_set_can_shrink(GTK_PICTURE(picture), TRUE);
    gtk_stack_add_named(GTK_STACK(stack), gtk_label_new("Diagnostic cover"), "placeholder");
    gtk_stack_add_named(GTK_STACK(stack), picture, "artwork");
    gtk_stack_set_visible_child_name(GTK_STACK(stack), "placeholder");
    g_object_set_data(G_OBJECT(stack), "oe-picture", picture);
    return stack;
}
static GdkPaintable *image(GtkWidget *stack) {
    return gtk_picture_get_paintable(g_object_get_data(G_OBJECT(stack), "oe-picture"));
}
static void drain(void) {
    const gint64 deadline = g_get_monotonic_time() + 20 * G_TIME_SPAN_SECOND;
    for (;;) {
        guint running, queued;
        size_t bytes;
        oe_artwork_stats(&bytes, NULL, &running, &queued);
        assert(bytes <= (size_t)24 * 1024 * 1024);
        assert(running <= 2 && queued <= 1024);
        if (running == 0 && queued == 0) break;
        assert(g_get_monotonic_time() < deadline);
        g_main_context_iteration(NULL, TRUE);
    }
}
static void write_image(const char *path, int width, int height, guint32 color) {
    GdkPixbuf *pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, width, height);
    gdk_pixbuf_fill(pixbuf, color);
    GError *error = NULL;
    if (!gdk_pixbuf_save(pixbuf, path, "png", &error, NULL)) g_error("Synthetic PNG encoder: %s", error != NULL ? error->message : "no diagnostic");
    assert(error == NULL);
    g_object_unref(pixbuf);
}
int main(void) {
    g_log_set_always_fatal(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);
    gtk_init();
    oe_artwork_client_ref();
    GError *error = NULL;
    char *directory = g_dir_make_tmp("openemu-artwork-XXXXXXXX", &error);
    assert(directory != NULL && error == NULL);
    char *portrait = g_build_filename(directory, "portrait.png", NULL);
    char *landscape = g_build_filename(directory, "landscape.png", NULL);
    char *invalid = g_build_filename(directory, "broken.png", NULL);
    write_image(portrait, 320, 448, 0xff0000ff);
    write_image(landscape, 448, 320, 0x00ff00ff);
    assert(g_file_set_contents(invalid, "invalid diagnostic image", -1, &error));
    GtkWidget *icon = gtk_overlay_new();
    g_object_ref_sink(icon);
    GtkWidget *fallback = gtk_image_new_from_icon_name("input-gaming-symbolic");
    gtk_overlay_set_child(GTK_OVERLAY(icon),fallback);
    GtkWidget *picture = gtk_picture_new();
    gtk_picture_set_can_shrink(GTK_PICTURE(picture),TRUE);
    gtk_overlay_add_overlay(GTK_OVERLAY(icon),picture);
    gtk_overlay_set_measure_overlay(GTK_OVERLAY(icon),picture,FALSE);
    g_object_set_data(G_OBJECT(icon),"oe-picture",picture);
    g_object_set_data(G_OBJECT(icon),"oe-artwork-fixed-geometry",GINT_TO_POINTER(1));
    int before=0;gtk_widget_measure(icon,GTK_ORIENTATION_HORIZONTAL,-1,&before,NULL,NULL,NULL);
    oe_artwork_load(icon,portrait,24);
    GtkWidget *recycled = tile();
    oe_artwork_load(recycled, portrait, 132);
    oe_artwork_load(recycled, landscape, 132);
    GtkWidget *fixed = tile();
    gtk_widget_set_size_request(fixed,500,500);
    g_object_set_data(G_OBJECT(fixed),"oe-artwork-fixed-geometry",GINT_TO_POINTER(1));
    oe_artwork_load(fixed,portrait,500);
    GtkWidget *broken = tile();
    oe_artwork_load(broken, invalid, 132);
    GtkWidget *destroyed = tile();
    oe_artwork_load(destroyed, portrait, 132);
    g_object_unref(destroyed);
    drain();
    assert(image(icon) != NULL && gtk_widget_get_opacity(fallback)==0);
    int after=0;gtk_widget_measure(icon,GTK_ORIENTATION_HORIZONTAL,-1,&after,NULL,NULL,NULL);
    assert(before==after);
    g_object_unref(icon);
    assert(image(recycled) != NULL);
    int fixed_width=0,fixed_height=0;
    gtk_widget_get_size_request(fixed,&fixed_width,&fixed_height);
    assert(fixed_width==500 && fixed_height==500 && image(fixed)!=NULL);
    g_object_unref(fixed);
    assert(gdk_paintable_get_intrinsic_width(image(recycled)) > gdk_paintable_get_intrinsic_height(image(recycled)));
    assert(image(broken) == NULL);
    assert(g_strcmp0(gtk_stack_get_visible_child_name(GTK_STACK(broken)), "placeholder") == 0);
    g_object_unref(recycled);
    g_object_unref(broken);
    GtkWidget *tiles[50];
    char *paths[50];
    for (guint i = 0; i < G_N_ELEMENTS(tiles); i++) {
        char *name = g_strdup_printf("budget-%u.png", i);
        paths[i] = g_build_filename(directory, name, NULL);
        g_free(name);
        write_image(paths[i], 320, 448, 0x334455ff);
        tiles[i] = tile();
        oe_artwork_load(tiles[i], paths[i], 384);
    }
    drain();
    size_t bytes;
    guint entries;
    oe_artwork_stats(&bytes, &entries, NULL, NULL);
    assert(bytes > 20 * 1024 * 1024 && entries < 50);
    GtkWidget *hit = tile();
    oe_artwork_load(hit, paths[49], 384);
    assert(image(hit) == image(tiles[49])); /* shared paintable on LRU hit */
    g_object_unref(hit);
    for (guint i = 0; i < G_N_ELEMENTS(tiles); i++) {g_object_unref(tiles[i]);g_unlink(paths[i]);g_free(paths[i]);}
    oe_artwork_client_unref();
    drain();
    oe_artwork_stats(&bytes, &entries, NULL, NULL);
    assert(bytes == 0 && entries == 0);
    g_unlink(portrait);g_unlink(landscape);g_unlink(invalid);g_rmdir(directory);
    g_free(portrait);g_free(landscape);g_free(invalid);g_free(directory);
    puts("artwork: async decode, recycled/destroyed targets, bad images, LRU sharing and 24 MiB budget passed");
    return 0;
}
