// SPDX-License-Identifier: BSD-3-Clause
#include "openemu_artwork.h"
#include <gdk-pixbuf/gdk-pixbuf.h>

#define OE_ARTWORK_CACHE_BYTES ((size_t)24 * 1024 * 1024)
#define OE_ARTWORK_WAITING_LIMIT 1024
#define OE_ARTWORK_FILE_BYTES ((goffset)25 * 1024 * 1024)

typedef struct {
    char *key;
    GdkTexture *texture;
    size_t bytes;
    GList *link;
} CacheEntry;
typedef struct {
    GWeakRef stack;
    GCancellable *cancel;
    GFile *file;
    GFileInputStream *stream;
    char *path;
    char *key;
    int width;
    int height;
    int display_width;
    guint64 generation;
} Request;
static GHashTable *cache;
static GQueue lru = G_QUEUE_INIT;
static GQueue waiting = G_QUEUE_INIT;
static GQueue active = G_QUEUE_INIT;
static size_t retained_bytes;
static guint clients;
static guint64 generation;
static void start_waiting(void);

static void cache_entry_free(gpointer data) {
    CacheEntry *entry = data;
    retained_bytes -= entry->bytes;
    g_queue_delete_link(&lru, entry->link);
    g_object_unref(entry->texture);
    g_free(entry->key);
    g_free(entry);
}
static void cancel_unref(gpointer value) {
    g_cancellable_cancel(value);
    g_object_unref(value);
}
void oe_artwork_cancel(GtkWidget *stack) {
    g_object_set_data(G_OBJECT(stack), "oe-artwork-request", NULL);
}
static void request_free(Request *request) {
    g_weak_ref_clear(&request->stack);
    g_clear_object(&request->stream);
    g_object_unref(request->file);
    g_object_unref(request->cancel);
    g_free(request->path);
    g_free(request->key);
    g_free(request);
}
static void finish(Request *request) {
    GtkWidget *stack = g_weak_ref_get(&request->stack);
    if (stack != NULL) {
        if (g_object_get_data(G_OBJECT(stack), "oe-artwork-request") == request->cancel)
            oe_artwork_cancel(stack);
        g_object_unref(stack);
    }
    g_queue_remove(&active, request);
    request_free(request);
    start_waiting();
}
static void apply_texture(GtkWidget *stack, GdkTexture *texture, int width) {
    GtkPicture *picture = g_object_get_data(G_OBJECT(stack), "oe-picture");
    if (picture == NULL) return;
    int height = MIN((int)(width * 1.4 + .5),
        (int)((double)width * gdk_texture_get_height(texture) / gdk_texture_get_width(texture) + .5));
    if (g_object_get_data(G_OBJECT(stack), "oe-artwork-fixed-geometry") == NULL) {
        gtk_widget_set_size_request(stack, width, MAX(1, height));
        gtk_widget_set_size_request(GTK_WIDGET(picture), width, MAX(1, height));
    }
    gtk_picture_set_content_fit(picture, GTK_CONTENT_FIT_CONTAIN);
    gtk_picture_set_paintable(picture, GDK_PAINTABLE(texture));
    if (GTK_IS_STACK(stack)) gtk_stack_set_visible_child_name(GTK_STACK(stack), "artwork");
    else if (GTK_IS_OVERLAY(stack)) gtk_widget_set_opacity(gtk_overlay_get_child(GTK_OVERLAY(stack)), 0);
}
static void decoded(GObject *source, GAsyncResult *result, gpointer data) {
    (void)source;
    Request *request = data;
    GError *error = NULL;
    GdkPixbuf *pixbuf = gdk_pixbuf_new_from_stream_finish(result, &error);
    if (pixbuf != NULL && request->generation == generation && !g_cancellable_is_cancelled(request->cancel)) {
        GtkWidget *stack = g_weak_ref_get(&request->stack);
        if (stack != NULL && g_object_get_data(G_OBJECT(stack), "oe-artwork-request") == request->cancel) {
            GdkTexture *texture = gdk_texture_new_for_pixbuf(pixbuf);
            if (cache == NULL) cache = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, cache_entry_free);
            CacheEntry *entry = g_hash_table_lookup(cache, request->key);
            if (entry == NULL) {
                const size_t bytes = (size_t)gdk_texture_get_width(texture) * gdk_texture_get_height(texture) * 4;
                while (!g_queue_is_empty(&lru) && retained_bytes + bytes > OE_ARTWORK_CACHE_BYTES) {
                    CacheEntry *oldest = g_queue_peek_head(&lru);
                    g_hash_table_remove(cache, oldest->key);
                }
                if (bytes <= OE_ARTWORK_CACHE_BYTES) {
                    entry = g_new0(CacheEntry, 1);
                    entry->key = g_strdup(request->key);
                    entry->texture = g_object_ref(texture);
                    entry->bytes = bytes;
                    g_queue_push_tail(&lru, entry);
                    entry->link = g_queue_peek_tail_link(&lru);
                    retained_bytes += bytes;
                    g_hash_table_insert(cache, entry->key, entry);
                }
            }
            apply_texture(stack, entry != NULL ? entry->texture : texture, request->display_width);
            g_object_unref(texture);
        }
        if (stack != NULL) g_object_unref(stack);
    }
    g_clear_object(&pixbuf);
    g_clear_error(&error);
    finish(request);
}
static void opened(GObject *source, GAsyncResult *result, gpointer data) {
    Request *request = data;
    GError *error = NULL;
    request->stream = g_file_read_finish(G_FILE(source), result, &error);
    if (request->stream == NULL) {
        g_clear_error(&error);
        finish(request);
        return;
    }
    gdk_pixbuf_new_from_stream_at_scale_async(G_INPUT_STREAM(request->stream), request->width,
        request->height, TRUE, request->cancel, decoded, request);
}
static void image_info(GObject *source, GAsyncResult *result, gpointer data) {
    (void)source;
    Request *request = data;
    GError *error = NULL;
    int width = 0, height = 0;
    GdkPixbufFormat *format = gdk_pixbuf_get_file_info_finish(result, &width, &height, &error);
    if (format == NULL || width <= 0 || height <= 0 || width > 16384 || height > 16384 ||
        (guint64)width * height > 16 * 1024 * 1024 || g_cancellable_is_cancelled(request->cancel)) {
        g_clear_error(&error);
        finish(request);
        return;
    }
    g_file_read_async(request->file, G_PRIORITY_LOW, request->cancel, opened, request);
}
static void file_info(GObject *source, GAsyncResult *result, gpointer data) {
    Request *request = data;
    GError *error = NULL;
    GFileInfo *info = g_file_query_info_finish(G_FILE(source), result, &error);
    gboolean allowed = info != NULL && g_file_info_get_file_type(info) == G_FILE_TYPE_REGULAR &&
        g_file_info_get_size(info) > 0 && g_file_info_get_size(info) <= OE_ARTWORK_FILE_BYTES;
    g_clear_object(&info);
    g_clear_error(&error);
    if (!allowed) { finish(request); return; }
    gdk_pixbuf_get_file_info_async(request->path, request->cancel, image_info, request);
}
static void start_waiting(void) {
    while (g_queue_get_length(&active) < 2 && !g_queue_is_empty(&waiting)) {
        Request *request = g_queue_pop_head(&waiting);
        if (g_cancellable_is_cancelled(request->cancel) || request->generation != generation) {request_free(request);continue;}
        g_queue_push_tail(&active, request);
        g_file_query_info_async(request->file, "standard::type,standard::size", G_FILE_QUERY_INFO_NONE,
            G_PRIORITY_LOW, request->cancel, file_info, request);
    }
}
void oe_artwork_load(GtkWidget *stack, const char *path, int display_width) {
    if (path == NULL || path[0] == '\0') {oe_artwork_cancel(stack);return;}
    display_width = CLAMP(display_width, 1, 768);
    const int scale = MAX(1, gtk_widget_get_scale_factor(stack));
    /* Decode in 32 px steps: a slider moving through sizes reuses one texture that
     * the picture scales, instead of queueing a decode per step. */
    const int device = CLAMP(display_width * MIN(scale, 4), 1, 768);
    const int width = MIN(768, (device + 31) / 32 * 32);
    const int height = MIN(1088, MAX(1, (int)(width * 1.4 + .5)));
    char *key = g_strdup_printf("%d:%d@%s", width, height, path);
    CacheEntry *entry = cache != NULL ? g_hash_table_lookup(cache, key) : NULL;
    if (entry != NULL) {
        oe_artwork_cancel(stack);
        g_queue_unlink(&lru, entry->link);
        g_queue_push_tail_link(&lru, entry->link);
        apply_texture(stack, entry->texture, display_width);
        g_free(key);
        return;
    }
    GCancellable *current = g_object_get_data(G_OBJECT(stack), "oe-artwork-request");
    if (current != NULL && g_strcmp0(g_object_get_data(G_OBJECT(current), "oe-artwork-key"), key) == 0) {g_free(key);return;}
    oe_artwork_cancel(stack);
    /* Prune canceled/recycled cells before admitting more work. The queue is
     * bounded even if a malformed model asks for an extreme number of covers. */
    for (GList *link = waiting.head; link != NULL; ) {
        GList *next = link->next;
        Request *request = link->data;
        if (g_cancellable_is_cancelled(request->cancel)) {
            g_queue_delete_link(&waiting, link);
            request_free(request);
        }
        link = next;
    }
    if (g_queue_get_length(&waiting) >= OE_ARTWORK_WAITING_LIMIT) {g_free(key);return;}
    Request *request = g_new0(Request, 1);
    g_weak_ref_init(&request->stack, stack);
    request->cancel = g_cancellable_new();
    g_object_set_data_full(G_OBJECT(request->cancel), "oe-artwork-key", g_strdup(key), g_free);
    g_object_set_data_full(G_OBJECT(stack), "oe-artwork-request", g_object_ref(request->cancel), cancel_unref);
    request->file = g_file_new_for_path(path);
    request->path = g_strdup(path);
    request->key = key;
    request->width = width;
    request->height = height;
    request->display_width = MAX(1, display_width);
    request->generation = generation;
    g_queue_push_tail(&waiting, request);
    start_waiting();
}
void oe_artwork_client_ref(void) {clients++;}
void oe_artwork_client_unref(void) {
    g_return_if_fail(clients != 0);
    if (--clients != 0) return;
    generation++;
    for (GList *link = active.head; link != NULL; link = link->next) g_cancellable_cancel(((Request *)link->data)->cancel);
    while (!g_queue_is_empty(&waiting)) request_free(g_queue_pop_head(&waiting));
    g_clear_pointer(&cache, g_hash_table_unref);
}
void oe_artwork_stats(size_t *bytes, guint *entries, guint *running, guint *queued) {
    if (bytes != NULL) *bytes = retained_bytes;
    if (entries != NULL) *entries = cache != NULL ? g_hash_table_size(cache) : 0;
    if (running != NULL) *running = g_queue_get_length(&active);
    if (queued != NULL) *queued = g_queue_get_length(&waiting);
}
