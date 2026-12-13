// Copyright (c) 2026 OpenLator contributors
// SPDX-License-Identifier: BSD-3-Clause

/* OpenLator on a TV (see openlator_tv.h). One unit is one pixel of a 1920x1080
 * layout, min(width/1920, height/1080) (luma_ui_tv_unit); every size below is in
 * units and pinned to an edge or the centre, so any screen and aspect works.
 * Sizes, materials and the remote's rules follow LumaUI's shared TV system: the
 * top bar, pickers and their drop lists, covers lifting with a ring on the art,
 * buttons, the TV action bar and its grown row, the TV toast and keyboard. The
 * runtime's LumaUI (8 Nov) has no C parts for these yet, so they are drawn here
 * from the same values; each is a kit follow-up. */

#include "openlator_tv.h"

#include <adwaita.h>
#include <luma-ui.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TV_PLAY "M7 4.5v15a1 1 0 0 0 1.5.86l12.4-7.5a1 1 0 0 0 0-1.72L8.5 3.64A1 1 0 0 0 7 4.5Z"
#define TV_RESUME "M3 12a9 9 0 1 0 9-9 9.75 9.75 0 0 0-6.74 2.74L3 8M3 3v5h5"
#define TV_SAVES "M5 3h14a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2zM7 3v5h8V3M7 21v-7h10v7"
#define TV_STAR "M11.5 2.3a.6.6 0 0 1 1 0l2.9 5.9 6.5.9a.6.6 0 0 1 .3 1l-4.7 4.6 1.1 6.4a.6.6 0 0 1-.8.6L12 18.7l-5.8 3a.6.6 0 0 1-.8-.6l1.1-6.4L1.8 10a.6.6 0 0 1 .3-1l6.5-.9z"
#define TV_CAMERA "M14.5 4h-5L7 7H4a2 2 0 0 0-2 2v9a2 2 0 0 0 2 2h16a2 2 0 0 0 2-2V9a2 2 0 0 0-2-2h-3l-2.5-3zM15 13a3 3 0 1 1-6 0 3 3 0 0 1 6 0z"
#define TV_QUIT "M12 2v10M18.4 6.6a9 9 0 1 1-12.77.04"
#define TV_SEARCH "M19 11a8 8 0 1 1-16 0 8 8 0 0 1 16 0zM21 21l-4.3-4.3"
#define TV_CHEV "m6 9 6 6 6-6"
#define TV_GRID "M4 3h5a1 1 0 0 1 1 1v5a1 1 0 0 1-1 1H4a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1zM15 3h5a1 1 0 0 1 1 1v5a1 1 0 0 1-1 1h-5a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1zM15 14h5a1 1 0 0 1 1 1v5a1 1 0 0 1-1 1h-5a1 1 0 0 1-1-1v-5a1 1 0 0 1 1-1zM4 14h5a1 1 0 0 1 1 1v5a1 1 0 0 1-1 1H4a1 1 0 0 1-1-1v-5a1 1 0 0 1 1-1z"
#define TV_PAD "M6 11h4M8 9v4M15 12h.01M18 10h.01M17.32 5H6.68a4 4 0 0 0-3.978 3.59c-.006.052-.01.101-.017.152C2.604 9.416 2 14.456 2 16a3 3 0 0 0 3 3c1 0 1.5-.5 2-1l1.414-1.414A2 2 0 0 1 9.828 16h4.344a2 2 0 0 1 1.414.586L17 18c.5.5 1 1 2 1a3 3 0 0 0 3-3c0-1.545-.604-6.584-.685-7.258-.007-.05-.011-.1-.017-.151A4 4 0 0 0 17.32 5z"
#define TV_SHADER "M4 3h16a2 2 0 0 1 2 2v10a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2zM8 21h8M12 17v4M6 7h.01M6 10h.01M6 13h.01"
#define TV_TICK "M20 6 9 17l-5-5"
#define TV_DEL "M10 5a2 2 0 0 0-1.34.52l-6.33 5.74a1 1 0 0 0 0 1.48l6.33 5.74A2 2 0 0 0 10 19h10a2 2 0 0 0 2-2V7a2 2 0 0 0-2-2zM12 9l6 6M18 9l-6 6"
#define TV_SHIFT "M9 18v-6H5l7-7 7 7h-4v6H9z"

/* ── the room's sizes (units) ─────────────────────────────────────────── */
#define SAFE_X 96.0
#define SAFE_Y 56.0
#define TOOLS_Y 166.0
#define SCROLL_Y 236.0
#define SCROLL_PAD 40.0
#define COLUMNS 6
#define LS_COLUMNS 4

typedef struct { char *id, *name, *icon; guint count; } TvSystem;
typedef struct { char *id, *title, *system, *art, *played; guint rating; double when; } TvGame;
typedef struct { char *id, *title, *detail, *path; } TvShot;
typedef struct { char *control, *label, *binding, *device; gboolean keyboard; } TvControl;

typedef enum { DROP_NONE, DROP_SYSTEM, DROP_SORT } DropKind;
typedef enum { GROW_NONE, GROW_SHADER, GROW_CONTROLS } Grow;

struct OETv {
    GtkWindow *window;
    GtkOverlay *overlay;
    GtkWidget *desktop;
    OETvCallbacks cb;
    gboolean active;
    double u;
    int width, height;
    GtkCssProvider *css;
    GdkDisplay *css_display;
    double css_u;

    GPtrArray *systems, *games, *saves, *shots, *states, *controls;
    char *controls_system, *controls_system_name;
    guint64 total, saves_total, shots_total;
    gboolean more, more_asked;

    /* where the remote is */
    char *tab;      /* library, saves, shots, search */
    char *focus;    /* a focusable's key */
    char *system;   /* NULL: every console */
    guint sort;
    DropKind drop;
    int drop_index;
    char *sheet;    /* the game whose page is open */
    gboolean rating;
    char *sheet_from;
    char *query;
    gboolean typing;
    int kb_row, kb_col;
    gboolean kb_symbols, kb_caps;
    gboolean playing, paused, launching, resume_asked;
    char *back_to;
    Grow grow;
    char *remap;
    OETvLook look;
    char *game_system;

    GHashTable *keys_down;
    gboolean ok_down;
    GHashTable *fmap; /* key → widget (borrowed; dropped on destroy) */

    /* widgets */
    GtkWidget *stage, *top;
    GtkWidget *room, *dim, *bar, *nav, *clock;
    GtkWidget *pages[4];
    GtkWidget *tools[4], *count[4], *scroll[4], *grid[4];
    GtkWidget *pick, *sortpick;
    GtkWidget *field, *field_text, *results_note;
    GtkWidget *drop_box, *sheet_box, *menu, *toast, *toast_lead, *toast_title, *hint, *launch, *launch_art, *launch_text;
    GtkWidget *keyboard, *veil;
    double scroll_y[4], scroll_target[4];
    guint scroll_tick[4];
    guint clock_source, toast_source, hint_source, launch_source;
    gboolean grid_dirty[4];
    char *pending_state; /* OPENLATOR_TV_STATE: tests and conform captures */
    guint state_source;
};

static const struct { const char *key, *title; } TABS[] = {
    {.key = "library", .title = "Library"}, {.key = "saves", .title = "Save States"},
    {.key = "shots", .title = "Screenshots"}, {.key = "search", .title = "Search"}};
/* The app's sort modes (title, rating, recent, system) in the picker's order. */
static const struct { guint mode; const char *name; } SORTS[] = {{2, "Recently played"}, {0, "Title"}, {1, "Rating"}, {3, "Console"}};
static const char *LOOKS[] = {"Original", "Smooth", "CRT", "Handheld LCD"};

static void tv_show(OETv *tv);
static void tv_paint(OETv *tv);
static void tv_draw_menu(OETv *tv);
static void tv_draw_sheet(OETv *tv);
static void tv_draw_drop(OETv *tv);
static void tv_kb_draw(OETv *tv);
static void tv_kb_close(OETv *tv);
static gboolean tv_try_state(gpointer data);
static void tv_launch(OETv *tv, TvGame *g, gboolean resume, gboolean start);

static int tab_index(const char *tab) {
    for (guint i = 0; i < G_N_ELEMENTS(TABS); i++) if (g_strcmp0(tab, TABS[i].key) == 0) return (int)i;
    return 0;
}
static void set_str(char **slot, const char *value) {
    if (*slot == value) return;
    char *copy = g_strdup(value);
    g_free(*slot);
    *slot = copy;
}

/* ── a container that places its children itself ─────────────────────── */
typedef void (*PinAllocate)(GtkWidget *pin, int width, int height, gpointer data);
#define OE_TYPE_TV_PIN (oe_tv_pin_get_type())
G_DECLARE_FINAL_TYPE(OETvPin, oe_tv_pin, OE, TV_PIN, GtkWidget)
struct _OETvPin { GtkWidget parent; PinAllocate allocate; gpointer data; };
G_DEFINE_FINAL_TYPE(OETvPin, oe_tv_pin, GTK_TYPE_WIDGET)
static void oe_tv_pin_measure(GtkWidget *w, GtkOrientation o, int for_size, int *min, int *nat, int *mb, int *nb) {
    (void)w; (void)o; (void)for_size; *min = *nat = 0; *mb = *nb = -1;
}
static void oe_tv_pin_size_allocate(GtkWidget *w, int width, int height, int baseline) {
    (void)baseline;
    OETvPin *pin = OE_TV_PIN(w);
    if (pin->allocate != NULL) pin->allocate(w, width, height, pin->data);
}
static void oe_tv_pin_dispose(GObject *object) {
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(object))) != NULL) gtk_widget_unparent(child);
    G_OBJECT_CLASS(oe_tv_pin_parent_class)->dispose(object);
}
static void oe_tv_pin_class_init(OETvPinClass *klass) {
    GTK_WIDGET_CLASS(klass)->measure = oe_tv_pin_measure;
    GTK_WIDGET_CLASS(klass)->size_allocate = oe_tv_pin_size_allocate;
    G_OBJECT_CLASS(klass)->dispose = oe_tv_pin_dispose;
}
static void oe_tv_pin_init(OETvPin *pin) { (void)pin; }
static GtkWidget *pin_new(const char *css, PinAllocate allocate, gpointer data) {
    OETvPin *pin = g_object_new(OE_TYPE_TV_PIN, "css-name", "oetv-pin", NULL);
    pin->allocate = allocate;
    pin->data = data;
    if (css != NULL) gtk_widget_add_css_class(GTK_WIDGET(pin), css);
    return GTK_WIDGET(pin);
}
static void place(GtkWidget *child, double x, double y, int w, int h) {
    if (!gtk_widget_get_visible(child)) return;
    GskTransform *t = gsk_transform_translate(NULL, &GRAPHENE_POINT_INIT((float)round(x), (float)round(y)));
    gtk_widget_allocate(child, MAX(w, 0), MAX(h, 0), -1, t);
}
static void natural(GtkWidget *child, int for_width, int *w, int *h) {
    int min, nat;
    gtk_widget_measure(child, GTK_ORIENTATION_HORIZONTAL, -1, &min, &nat, NULL, NULL);
    *w = for_width > 0 ? MIN(MAX(min, nat), for_width) : MAX(min, nat);
    gtk_widget_measure(child, GTK_ORIENTATION_VERTICAL, *w, &min, &nat, NULL, NULL);
    *h = MAX(min, nat);
}

/* ── artwork: a cover standing on its baseline, a screenshot cut to 4:3, a big box ── */
typedef enum { ART_COVER, ART_SHOT, ART_BIG, ART_LAUNCH } ArtMode;
#define OE_TYPE_TV_ART (oe_tv_art_get_type())
G_DECLARE_FINAL_TYPE(OETvArt, oe_tv_art, OE, TV_ART, GtkWidget)
struct _OETvArt { GtkWidget parent; GdkTexture *texture; ArtMode mode; OETv *tv; };
G_DEFINE_FINAL_TYPE(OETvArt, oe_tv_art, GTK_TYPE_WIDGET)
static gboolean art_focused(GtkWidget *art) {
    GtkWidget *owner = gtk_widget_get_parent(art);
    return owner != NULL && gtk_widget_has_css_class(owner, "focus");
}
static void art_rect(OETvArt *art, int width, int height, graphene_rect_t *rect) {
    double u = art->tv->u;
    if (art->mode == ART_SHOT) { graphene_rect_init(rect, 0, 0, width, height); return; }
    double tw = art->texture ? gdk_texture_get_width(art->texture) : 3, th = art->texture ? gdk_texture_get_height(art->texture) : 4;
    double scale = MIN(width / tw, height / th);
    double w = tw * scale, h = th * scale;
    (void)u;
    if (art->mode == ART_COVER) graphene_rect_init(rect, (width - w) / 2, height - h, w, h);
    else graphene_rect_init(rect, (width - w) / 2, (height - h) / 2, w, h);
}
static void oe_tv_art_snapshot(GtkWidget *widget, GtkSnapshot *snapshot) {
    OETvArt *art = OE_TV_ART(widget);
    const int width = gtk_widget_get_width(widget), height = gtk_widget_get_height(widget);
    if (width <= 0 || height <= 0) return;
    double u = art->tv->u;
    graphene_rect_t r;
    art_rect(art, width, height, &r);
    const gboolean focus = art_focused(widget);
    const double radius = (art->mode == ART_SHOT ? 18 : art->mode == ART_BIG || art->mode == ART_LAUNCH ? 10 : 8) * u;
    gtk_snapshot_save(snapshot);
    if (focus) {
        const double s = art->mode == ART_SHOT ? 1.05 : 1.07;
        const double ox = r.origin.x + r.size.width / 2, oy = art->mode == ART_SHOT ? r.origin.y + r.size.height / 2 : r.origin.y + r.size.height;
        gtk_snapshot_translate(snapshot, &GRAPHENE_POINT_INIT(ox, oy));
        gtk_snapshot_scale(snapshot, s, s);
        gtk_snapshot_translate(snapshot, &GRAPHENE_POINT_INIT(-ox, -oy));
    }
    GskRoundedRect rr;
    gsk_rounded_rect_init_from_rect(&rr, &r, radius);
    GdkRGBA shade = {0, 0, 0, focus ? .6f : art->mode == ART_BIG ? .55f : .45f};
    const double dy = (focus ? 24 : art->mode == ART_BIG ? 24 : 14) * u, blur = (focus ? 50 : art->mode == ART_BIG ? 60 : 30) * u;
    if (art->mode != ART_LAUNCH) gtk_snapshot_append_outset_shadow(snapshot, &rr, &shade, 0, dy, 0, blur);
    if (focus) {
        GdkRGBA white = {1, 1, 1, 1};
        gtk_snapshot_append_outset_shadow(snapshot, &rr, &white, 0, 0, 5 * u, 0);
    }
    gtk_snapshot_push_rounded_clip(snapshot, &rr);
    if (art->texture != NULL) {
        graphene_rect_t d = r;
        if (art->mode == ART_SHOT) { /* cover: fill the 4:3 frame */
            double tw = gdk_texture_get_width(art->texture), th = gdk_texture_get_height(art->texture);
            double s = MAX(r.size.width / tw, r.size.height / th);
            graphene_rect_init(&d, r.origin.x + (r.size.width - tw * s) / 2, r.origin.y + (r.size.height - th * s) / 2, tw * s, th * s);
        }
        gtk_snapshot_append_scaled_texture(snapshot, art->texture,
            art->mode == ART_SHOT ? GSK_SCALING_FILTER_NEAREST : GSK_SCALING_FILTER_LINEAR, &d);
    } else {
        GdkRGBA blank = {.16f, .17f, .2f, 1};
        gtk_snapshot_append_color(snapshot, &blank, &r);
    }
    gtk_snapshot_pop(snapshot);
    gtk_snapshot_restore(snapshot);
}
static void oe_tv_art_dispose(GObject *object) {
    g_clear_object(&OE_TV_ART(object)->texture);
    G_OBJECT_CLASS(oe_tv_art_parent_class)->dispose(object);
}
static void oe_tv_art_class_init(OETvArtClass *klass) {
    GTK_WIDGET_CLASS(klass)->snapshot = oe_tv_art_snapshot;
    G_OBJECT_CLASS(klass)->dispose = oe_tv_art_dispose;
}
static void oe_tv_art_init(OETvArt *art) { (void)art; }

/* Textures load off the main thread, once per file. */
typedef struct { GdkTexture *texture; GPtrArray *waiting; } ArtEntry;
static GHashTable *art_cache;
static void art_entry_free(gpointer data) {
    ArtEntry *e = data;
    g_clear_object(&e->texture);
    if (e->waiting) g_ptr_array_unref(e->waiting);
    g_free(e);
}
static void weak_free(gpointer data) { g_weak_ref_clear(data); g_free(data); }
static void art_set(GtkWidget *widget, GdkTexture *texture) {
    if (OE_IS_TV_ART(widget)) {
        OETvArt *art = OE_TV_ART(widget);
        g_set_object(&art->texture, texture);
        gtk_widget_queue_draw(widget);
    } else {
        g_object_set_data_full(G_OBJECT(widget), "oe-texture", g_object_ref(texture), g_object_unref);
        void (*ready)(GtkWidget *) = g_object_get_data(G_OBJECT(widget), "oe-ready");
        if (ready != NULL) ready(widget);
    }
}
static void art_load_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel) {
    (void)source; (void)cancel;
    GError *error = NULL;
    GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file_at_scale(data, 720, 720, TRUE, &error);
    if (pixbuf == NULL) { g_task_return_error(task, error); return; }
    g_task_return_pointer(task, pixbuf, g_object_unref);
}
static void art_loaded(GObject *source, GAsyncResult *result, gpointer data) {
    (void)source;
    char *path = data;
    GdkPixbuf *pixbuf = g_task_propagate_pointer(G_TASK(result), NULL);
    ArtEntry *e = art_cache ? g_hash_table_lookup(art_cache, path) : NULL;
    if (e != NULL && pixbuf != NULL) {
        G_GNUC_BEGIN_IGNORE_DEPRECATIONS
        e->texture = gdk_texture_new_for_pixbuf(pixbuf);
        G_GNUC_END_IGNORE_DEPRECATIONS
        for (guint i = 0; e->waiting && i < e->waiting->len; i++) {
            GtkWidget *w = g_weak_ref_get(g_ptr_array_index(e->waiting, i));
            if (w != NULL) { art_set(w, e->texture); g_object_unref(w); }
        }
        g_clear_pointer(&e->waiting, g_ptr_array_unref);
    }
    if (pixbuf) g_object_unref(pixbuf);
    g_free(path);
}
static void art_request(GtkWidget *widget, const char *path) {
    if (path == NULL || path[0] == '\0') return;
    if (art_cache == NULL) art_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, art_entry_free);
    ArtEntry *e = g_hash_table_lookup(art_cache, path);
    if (e != NULL && e->texture != NULL) { art_set(widget, e->texture); return; }
    gboolean start = e == NULL;
    if (e == NULL) { e = g_new0(ArtEntry, 1); g_hash_table_insert(art_cache, g_strdup(path), e); }
    if (e->waiting == NULL) e->waiting = g_ptr_array_new_with_free_func(weak_free);
    GWeakRef *ref = g_new0(GWeakRef, 1);
    g_weak_ref_init(ref, widget);
    g_ptr_array_add(e->waiting, ref);
    if (!start) return;
    GTask *task = g_task_new(NULL, NULL, art_loaded, g_strdup(path));
    g_task_set_task_data(task, g_strdup(path), g_free);
    g_task_run_in_thread(task, art_load_thread);
    g_object_unref(task);
}
static GtkWidget *art_new(OETv *tv, ArtMode mode, const char *path) {
    OETvArt *art = g_object_new(OE_TYPE_TV_ART, "css-name", "oetv-art", NULL);
    art->mode = mode;
    art->tv = tv;
    gtk_widget_add_css_class(GTK_WIDGET(art), "art");
    art_request(GTK_WIDGET(art), path);
    return GTK_WIDGET(art);
}

/* ── an icon: a 24-unit path, stroked (Lucide) or filled, in the widget's colour ── */
#define OE_TYPE_TV_ICON (oe_tv_icon_get_type())
G_DECLARE_FINAL_TYPE(OETvIcon, oe_tv_icon, OE, TV_ICON, GtkWidget)
struct _OETvIcon { GtkWidget parent; GskPath *path; gboolean fill; double stroke; };
G_DEFINE_FINAL_TYPE(OETvIcon, oe_tv_icon, GTK_TYPE_WIDGET)
static void oe_tv_icon_snapshot(GtkWidget *widget, GtkSnapshot *snapshot) {
    OETvIcon *icon = OE_TV_ICON(widget);
    const int w = gtk_widget_get_width(widget), h = gtk_widget_get_height(widget);
    if (icon->path == NULL || w <= 0 || h <= 0) return;
    GdkRGBA color;
    gtk_widget_get_color(widget, &color);
    gtk_snapshot_save(snapshot);
    gtk_snapshot_scale(snapshot, w / 24.0f, h / 24.0f);
    if (icon->fill) gtk_snapshot_append_fill(snapshot, icon->path, GSK_FILL_RULE_WINDING, &color);
    else {
        GskStroke *stroke = gsk_stroke_new(icon->stroke);
        gsk_stroke_set_line_cap(stroke, GSK_LINE_CAP_ROUND);
        gsk_stroke_set_line_join(stroke, GSK_LINE_JOIN_ROUND);
        gtk_snapshot_append_stroke(snapshot, icon->path, stroke, &color);
        gsk_stroke_free(stroke);
    }
    gtk_snapshot_restore(snapshot);
}
static void oe_tv_icon_dispose(GObject *object) {
    g_clear_pointer(&OE_TV_ICON(object)->path, gsk_path_unref);
    G_OBJECT_CLASS(oe_tv_icon_parent_class)->dispose(object);
}
static void oe_tv_icon_class_init(OETvIconClass *klass) {
    GTK_WIDGET_CLASS(klass)->snapshot = oe_tv_icon_snapshot;
    G_OBJECT_CLASS(klass)->dispose = oe_tv_icon_dispose;
}
static void oe_tv_icon_init(OETvIcon *icon) { icon->stroke = 2; }
static GtkWidget *icon_new(const char *path, gboolean fill, const char *css) {
    OETvIcon *icon = g_object_new(OE_TYPE_TV_ICON, "css-name", "oetv-icon", NULL);
    icon->path = gsk_path_parse(path);
    icon->fill = fill;
    gtk_widget_add_css_class(GTK_WIDGET(icon), "tvi");
    if (css != NULL) gtk_widget_add_css_class(GTK_WIDGET(icon), css);
    gtk_widget_set_valign(GTK_WIDGET(icon), GTK_ALIGN_CENTER);
    gtk_widget_set_halign(GTK_WIDGET(icon), GTK_ALIGN_CENTER);
    gtk_widget_set_can_target(GTK_WIDGET(icon), FALSE);
    return GTK_WIDGET(icon);
}
static GtkWidget *stars_new(guint rating, const char *css) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(row, "stars");
    if (css) gtk_widget_add_css_class(row, css);
    for (guint i = 1; i <= 5; i++) {
        GtkWidget *star = icon_new(TV_STAR, TRUE, i <= rating ? "on" : NULL);
        gtk_widget_add_css_class(star, "star");
        gtk_box_append(GTK_BOX(row), star);
    }
    return row;
}

/* ── the room: the focused cover blown up, turned and blurred ─────────── */
#define OE_TYPE_TV_ROOM (oe_tv_room_get_type())
G_DECLARE_FINAL_TYPE(OETvRoom, oe_tv_room, OE, TV_ROOM, GtkWidget)
struct _OETvRoom { GtkWidget parent; OETv *tv; GdkTexture *cover, *now, *was; char *path; double mix; guint tick; gint64 start; };
G_DEFINE_FINAL_TYPE(OETvRoom, oe_tv_room, GTK_TYPE_WIDGET)
/* The room's picture, made once per cover: the cover's centre square shrunk to ROOM_PX, blurred
 * (three box passes, about the Gaussian of blur(110 units) on a square 1.3 times the screen's long
 * side), saturated 1.5 and dimmed to .42, as the mockup's filter does. Each frame then only scales
 * one small texture: no blur node, which a software renderer cannot draw in a frame. */
#define ROOM_PX 96
#define ROOM_BOX 4
static void room_box_pass(float *px, int n, gboolean vertical) {
    float line[ROOM_PX][3];
    for (int a = 0; a < n; a++) {
        for (int i = 0; i < n; i++) {
            float sum[3] = {0, 0, 0};
            for (int k = -ROOM_BOX; k <= ROOM_BOX; k++) {
                const int j = CLAMP(i + k, 0, n - 1);
                const float *q = px + 3 * (vertical ? j * n + a : a * n + j);
                sum[0] += q[0]; sum[1] += q[1]; sum[2] += q[2];
            }
            for (int c = 0; c < 3; c++) line[i][c] = sum[c] / (2 * ROOM_BOX + 1);
        }
        for (int i = 0; i < n; i++) memcpy(px + 3 * (vertical ? i * n + a : a * n + i), line[i], sizeof line[i]);
    }
}
static GdkTexture *room_texture_new(GdkTexture *cover) {
    const int tw = gdk_texture_get_width(cover), th = gdk_texture_get_height(cover), n = ROOM_PX;
    if (tw <= 0 || th <= 0) return NULL;
    guchar *src = g_malloc((gsize)tw * th * 4);
    gdk_texture_download(cover, src, (gsize)tw * 4); /* GDK_MEMORY_DEFAULT: B, G, R, A premultiplied */
    const double m = MIN(tw, th), ox = (tw - m) / 2.0, oy = (th - m) / 2.0, step = m / n;
    float *px = g_new0(float, n * n * 3);
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            const int x0 = (int)(ox + x * step), x1 = MAX(x0 + 1, (int)(ox + (x + 1) * step));
            const int y0 = (int)(oy + y * step), y1 = MAX(y0 + 1, (int)(oy + (y + 1) * step));
            double sum[3] = {0, 0, 0}, count = 0;
            for (int yy = y0; yy < MIN(y1, th); yy++)
                for (int xx = x0; xx < MIN(x1, tw); xx++) {
                    const guchar *q = src + ((gsize)yy * tw + xx) * 4;
                    sum[0] += q[2]; sum[1] += q[1]; sum[2] += q[0]; count++;
                }
            for (int c = 0; c < 3 && count > 0; c++) px[3 * (y * n + x) + c] = (float)(sum[c] / count / 255.0);
        }
    g_free(src);
    for (int pass = 0; pass < 3; pass++) { room_box_pass(px, n, FALSE); room_box_pass(px, n, TRUE); }
    guchar *out = g_malloc((gsize)n * n * 4);
    const float k = 1.5f, dim = .42f;
    for (int i = 0; i < n * n; i++) {
        const float r = px[3 * i], g = px[3 * i + 1], b = px[3 * i + 2];
        const float sr = (.213f + .787f * k) * r + (.715f - .715f * k) * g + (.072f - .072f * k) * b;
        const float sg = (.213f - .213f * k) * r + (.715f + .285f * k) * g + (.072f - .072f * k) * b;
        const float sb = (.213f - .213f * k) * r + (.715f - .715f * k) * g + (.072f + .928f * k) * b;
        out[4 * i + 2] = (guchar)lround(CLAMP(sr, 0.f, 1.f) * dim * 255);
        out[4 * i + 1] = (guchar)lround(CLAMP(sg, 0.f, 1.f) * dim * 255);
        out[4 * i + 0] = (guchar)lround(CLAMP(sb, 0.f, 1.f) * dim * 255);
        out[4 * i + 3] = 255;
    }
    g_free(px);
    GBytes *bytes = g_bytes_new_take(out, (gsize)n * n * 4);
    GdkTexture *t = gdk_memory_texture_new(n, n, GDK_MEMORY_DEFAULT, bytes, (gsize)n * 4);
    g_bytes_unref(bytes);
    return t;
}
static void room_layer(OETvRoom *room, GtkSnapshot *snapshot, GdkTexture *t, double alpha, int w, int h) {
    (void)room;
    if (t == NULL || alpha <= 0) return;
    const float side = 1.3f * MAX(w, h);
    gtk_snapshot_push_opacity(snapshot, alpha);
    gtk_snapshot_save(snapshot);
    gtk_snapshot_translate(snapshot, &GRAPHENE_POINT_INIT(w / 2.0f, h / 2.0f));
    gtk_snapshot_rotate(snapshot, -8);
    gtk_snapshot_append_scaled_texture(snapshot, t, GSK_SCALING_FILTER_LINEAR,
        &GRAPHENE_RECT_INIT(-side / 2, -side / 2, side, side));
    gtk_snapshot_restore(snapshot);
    gtk_snapshot_pop(snapshot);
}
static void oe_tv_room_snapshot(GtkWidget *widget, GtkSnapshot *snapshot) {
    OETvRoom *room = OE_TV_ROOM(widget);
    const int w = gtk_widget_get_width(widget), h = gtk_widget_get_height(widget);
    GdkRGBA black = {0, 0, 0, 1};
    gtk_snapshot_append_color(snapshot, &black, &GRAPHENE_RECT_INIT(0, 0, w, h));
    gtk_snapshot_push_clip(snapshot, &GRAPHENE_RECT_INIT(0, 0, w, h));
    room_layer(room, snapshot, room->was, 1.0 - room->mix, w, h);
    room_layer(room, snapshot, room->now, room->mix, w, h);
    gtk_snapshot_pop(snapshot);
}
static gboolean room_step(GtkWidget *widget, GdkFrameClock *clock, gpointer data) {
    (void)data;
    OETvRoom *room = OE_TV_ROOM(widget);
    room->mix = MIN(1.0, (gdk_frame_clock_get_frame_time(clock) - room->start) / 1000000.0);
    gtk_widget_queue_draw(widget);
    if (room->mix < 1.0) return G_SOURCE_CONTINUE;
    room->tick = 0;
    g_clear_object(&room->was);
    return G_SOURCE_REMOVE;
}
static void room_texture_ready(GtkWidget *widget) {
    OETvRoom *room = OE_TV_ROOM(widget);
    GdkTexture *t = g_object_get_data(G_OBJECT(widget), "oe-texture");
    if (t == NULL || t == room->cover) return;
    GdkTexture *picture = room_texture_new(t);
    if (picture == NULL) return;
    g_set_object(&room->cover, t);
    g_set_object(&room->was, room->now);
    g_set_object(&room->now, picture);
    g_object_unref(picture);
    room->mix = room->was != NULL ? 0 : 1;
    if (room->was != NULL && room->tick == 0) {
        GdkFrameClock *clock = gtk_widget_get_frame_clock(widget);
        room->start = clock ? gdk_frame_clock_get_frame_time(clock) : g_get_monotonic_time();
        room->tick = gtk_widget_add_tick_callback(widget, room_step, NULL, NULL);
    }
    gtk_widget_queue_draw(widget);
}
static void oe_tv_room_dispose(GObject *object) {
    OETvRoom *room = OE_TV_ROOM(object);
    g_clear_object(&room->cover);
    g_clear_object(&room->now);
    g_clear_object(&room->was);
    g_clear_pointer(&room->path, g_free);
    G_OBJECT_CLASS(oe_tv_room_parent_class)->dispose(object);
}
static void oe_tv_room_class_init(OETvRoomClass *klass) {
    GTK_WIDGET_CLASS(klass)->snapshot = oe_tv_room_snapshot;
    G_OBJECT_CLASS(klass)->dispose = oe_tv_room_dispose;
}
static void oe_tv_room_init(OETvRoom *room) { room->mix = 1; }
static void room_show(OETv *tv, const char *path) {
    OETvRoom *room = OE_TV_ROOM(tv->room);
    if (path == NULL || g_strcmp0(path, room->path) == 0) return;
    set_str(&room->path, path);
    g_object_set_data(G_OBJECT(room), "oe-texture", NULL);
    art_request(tv->room, path);
    room_texture_ready(tv->room);
}

/* ── the stylesheet, in units ─────────────────────────────────────────── */
static const char *CSS =
"oetv-pin.stage { font-family: Figtree, sans-serif; color: oklch(0.98 0.003 265); }\n"
".tvdim { background-image: linear-gradient(180deg, oklch(0 0 0 / .3), oklch(0 0 0 / .08) 35%, oklch(0 0 0 / .5)); }\n"
/* the top bar */
".tvnav { min-height: U(56); padding: U(9); border-radius: U(25); background-color: oklch(0.12 0.01 265 / .45);"
"  box-shadow: inset 0 0 0 U(1.5) rgba(0,0,0,.42), inset 0 U(2) U(4) rgba(0,0,0,.38), 0 U(1.5) 0 oklch(1 0 0 / .07); }\n"
".tvnav > box { min-height: U(56); padding: 0 U(26); border-radius: U(16); font-size: U(26); font-weight: 650; color: oklch(1 0 0 / .74); }\n"
".tvnav > box.on { background-color: oklch(0.42 0.01 265 / .9); color: oklch(0.98 0.003 265);"
"  box-shadow: inset 0 U(1.5) 0 oklch(1 0 0 / .16), 0 0 0 U(1.5) rgba(0,0,0,.32), 0 U(2) U(5) rgba(0,0,0,.35); }\n"
".focus.tvkey, .tvnav > box.focus, .tvpick.focus, .tvbtn.focus, .tvab-item.focus, .tvdrop .opt.focus {"
"  background-image: linear-gradient(180deg, oklch(0.97 0.003 265), oklch(0.86 0.004 265)); color: oklch(0.2 0.006 265);"
"  box-shadow: inset 0 U(1.5) 0 rgba(255,255,255,.85), 0 0 0 U(1.5) rgba(0,0,0,.45), 0 U(3) U(10) rgba(0,0,0,.4); }\n"
".tvnav .tvi { min-width: U(28); min-height: U(28); }\n"
".tvclock { font-size: U(28); font-weight: 700; font-feature-settings: \"tnum\"; color: oklch(0.98 0.003 265); }\n"
/* type */
".tvh1 { font-size: U(52); font-weight: 750; letter-spacing: U(-1.56); line-height: U(54.6); }\n"
".tvmeta { font-size: U(20); font-weight: 600; color: oklch(1 0 0 / .52); }\n"
/* pickers */
".tvpick { min-height: U(62); padding: 0 U(20) 0 U(16); border-radius: U(20); font-size: U(24); font-weight: 650;"
"  background-color: oklch(0.12 0.01 265 / .45); box-shadow: inset 0 0 0 U(1.5) rgba(0,0,0,.42), inset 0 U(2) U(4) rgba(0,0,0,.38), 0 U(1.5) 0 oklch(1 0 0 / .07); }\n"
".tvpick .k { color: oklch(1 0 0 / .52); font-weight: 600; }\n"
".tvpick .tvi { min-width: U(24); min-height: U(24); color: oklch(1 0 0 / .52); }\n"
".tvpick .tvi.lead { color: inherit; } .tvpick image { -gtk-icon-size: U(34); }\n"
".tvpick.focus .k, .tvpick.focus .tvi { color: oklch(0.2 0.006 265 / .55); } .tvpick.focus .tvi.lead { color: oklch(0.2 0.006 265); }\n"
/* covers */
".box .art { min-height: U(250); }\n"
".box .cap { margin-top: U(16); }\n"
".cap .t { font-size: U(22); font-weight: 650; }\n"
".cap .s { font-size: U(18); font-weight: 600; color: oklch(1 0 0 / .52); }\n"
".box .cap .s { margin-top: U(5); } .shot .cap { margin-top: U(14); } .shot .cap .s { margin-top: U(4); }\n"
".box, .shot { transition: opacity 250ms; } .above { opacity: 0; }\n"
".stars .star { min-width: U(17); min-height: U(17); margin: 0 U(1.5); color: oklch(1 0 0 / .2); } .stars { margin-top: U(5); }\n"
".stars .star.on { color: oklch(0.86 0.15 85); }\n"
".stars.large .star { min-width: U(24); min-height: U(24); }\n"
/* drop lists */
".tvdrop { padding: U(12); border-radius: U(30); background-color: oklch(0.25 0.008 265 / .95);"
"  box-shadow: inset 0 U(1.5) 0 oklch(1 0 0 / .14), 0 0 0 U(1.5) rgba(0,0,0,.45), 0 U(18) U(44) U(-10) rgba(0,0,0,.55); }\n"
".tvdrop .opt { min-height: U(68); padding: 0 U(22); border-radius: U(20); font-size: U(24); font-weight: 600; margin-bottom: U(2); }\n"
".tvdrop .opt .ic { min-width: U(38); min-height: U(38); color: oklch(1 0 0 / .74); } .tvdrop .opt .ic .tvi { min-width: U(28); min-height: U(28); }\n"
".tvdrop .opt image { -gtk-icon-size: U(38); }\n"
".tvdrop .opt .n { font-size: U(20); color: oklch(1 0 0 / .52); font-feature-settings: \"tnum\"; }\n"
".tvdrop .opt .tick { min-width: U(24); min-height: U(24); opacity: 0; } .tvdrop .opt.sel .tick { opacity: 1; }\n"
".tvdrop .opt.focus .ic, .tvdrop .opt.focus .n { color: oklch(0.2 0.006 265 / .6); }\n"
/* buttons */
".tvbtn { min-height: U(66); padding: 0 U(30); border-radius: U(22); font-size: U(25); font-weight: 650; color: oklch(0.98 0.003 265);"
"  background-color: oklch(0.42 0.01 265 / .9); box-shadow: inset 0 U(1.5) 0 oklch(1 0 0 / .16), 0 0 0 U(1.5) rgba(0,0,0,.32), 0 U(2) U(5) rgba(0,0,0,.35); }\n"
".tvbtn .tvi { min-width: U(26); min-height: U(26); }\n"
".tvbtn.go { background-image: linear-gradient(oklch(.66 .14 250), oklch(.56 .15 250)); color: #fff;"
"  box-shadow: inset 0 U(1.5) 0 rgba(255,255,255,.25), 0 0 0 U(1.5) rgba(0,0,0,.4); }\n"
".tvbtn.go.focus { background-image: linear-gradient(oklch(.76 .13 250), oklch(.64 .15 250)); color: #fff; }\n"
".tvrate .tvbtn { min-width: U(80); padding: 0; } .tvrate .tvi { min-width: U(34); min-height: U(34); color: oklch(1 0 0 / .25); }\n"
".tvrate .tvi.on { color: oklch(0.86 0.15 85); } .tvrate .tvbtn.focus .tvi.on { color: oklch(0.72 0.16 70); }\n"
".tvrate .tvbtn.focus .tvi { color: oklch(0.2 0.006 265 / .25); } .tvrate .tvbtn.focus .tvi.on { color: oklch(0.72 0.16 70); }\n"
/* the game's page */
".tvscrim { background-color: oklch(0 0 0 / .55); }\n"
".gamep { padding: U(48); border-radius: U(44); background-color: oklch(0.25 0.008 265 / .9);"
"  box-shadow: inset 0 U(1.5) 0 oklch(1 0 0 / .14), 0 0 0 U(1.5) rgba(0,0,0,.45), 0 U(18) U(44) U(-10) rgba(0,0,0,.55); }\n"
".gamep .big { min-width: U(380); min-height: U(440); }\n"
".gamep .sys { font-size: U(22); font-weight: 650; color: oklch(1 0 0 / .52); } .gamep .sys image { -gtk-icon-size: U(30); }\n"
".gamep .sys label { font-size: U(22); }\n"
".gamep .tvh1 { margin: U(10) 0 U(14); }\n"
".gamep .acts, .gamep .tvrate { margin-top: U(34); } .gamep .stars { margin-top: 0; }\n"
".gamep .h3 { margin: U(40) 0 U(16); font-size: U(20); font-weight: 650; color: oklch(1 0 0 / .52); letter-spacing: U(1); }\n"
".gamep .shot { min-width: U(240); }\n"
".gamep .shot .art { min-height: U(180); }\n"
".shot .art { min-height: U(1); }\n"
/* the TV action bar: the in-game menu */
".tvab { min-height: U(76); padding: U(10); border-radius: U(32); background-color: oklch(0.26 0.008 265 / .62);"
"  box-shadow: inset 0 U(1.5) 0 oklch(1 0 0 / .14), 0 0 0 U(1.5) rgba(0,0,0,.45), 0 U(18) U(44) U(-10) rgba(0,0,0,.55); }\n"
".tvab-row { min-height: U(76); }\n"
".tvab-row.top { min-height: U(76); padding-bottom: U(10); margin-bottom: U(10); border-bottom: U(1.5) solid oklch(1 0 0 / .1); }\n"
".tvab-item { min-height: U(76); min-width: U(28); padding: 0 U(24); border-radius: U(22); font-size: U(24); font-weight: 650; color: oklch(1 0 0 / .74); }\n"
".tvab-item .tvi { min-width: U(32); min-height: U(32); }\n"
".tvab-item.on { background-color: oklch(0.42 0.01 265 / .9); color: oklch(0.98 0.003 265);"
"  box-shadow: inset 0 U(1.5) 0 oklch(1 0 0 / .16), 0 0 0 U(1.5) rgba(0,0,0,.32), 0 U(2) U(5) rgba(0,0,0,.35); }\n"
".tvab-label { padding: 0 U(14) 0 U(10); font-size: U(22); font-weight: 650; color: oklch(1 0 0 / .74); }\n"
".tvab-item.key { min-height: U(86); padding: 0 U(16); }\n"
".tvab-item.key .b { font-size: U(22); font-weight: 700; color: oklch(0.98 0.003 265); }\n"
".tvab-item.key .e { font-size: U(17); font-weight: 600; color: oklch(1 0 0 / .52); margin-top: U(2); }\n"
".tvab-item.key.focus .b, .tvab-item.key.focus .e { color: oklch(0.2 0.006 265); } .tvab-item.key.focus .e { opacity: .6; }\n"
".tvab-item.key.wait .e { color: oklch(.8 .14 85); } .tvab-item.key.wait.focus .e { color: oklch(.5 .14 60); opacity: 1; }\n"
".tvveil { background-color: rgba(0,0,0,.6); }\n"
/* the toast */
".tvtoast { min-height: U(52); padding: U(12) U(30) U(12) U(16); border-radius: U(28); background-color: oklch(0.24 0.008 265 / .9);"
"  box-shadow: inset 0 U(1.5) 0 oklch(1 0 0 / .14), 0 0 0 U(1.5) rgba(0,0,0,.45), 0 U(18) U(44) U(-10) rgba(0,0,0,.55); }\n"
".tvtoast .lead { min-width: U(52); min-height: U(52); border-radius: U(16); background-color: oklch(1 0 0 / .08); }\n"
".tvtoast .lead .tvi { min-width: U(28); min-height: U(28); }\n"
".tvtoast .t { font-size: U(25); font-weight: 650; }\n"
/* the hint and the launch */
".tvhint { min-height: U(48); padding: 0 U(18); border-radius: U(16); font-size: U(20); font-weight: 650; color: oklch(1 0 0 / .8); background-color: oklch(0 0 0 / .45); }\n"
".tvhint .kbd { padding: U(3) U(10); border-radius: U(8); background-color: oklch(1 0 0 / .16); }\n"
".tvlaunch { background-color: #000; } .tvlaunch .t { font-size: U(26); font-weight: 600; color: oklch(1 0 0 / .74); }\n"
/* search */
".tvfield { min-height: U(88); min-width: U(836); padding: 0 U(32); border-radius: U(28); font-size: U(32); color: oklch(1 0 0 / .52);"
"  background-color: oklch(0.12 0.01 265 / .45); box-shadow: inset 0 0 0 U(1.5) rgba(0,0,0,.42), inset 0 U(2) U(4) rgba(0,0,0,.38), 0 U(1.5) 0 oklch(1 0 0 / .07); }\n"
".tvfield.focus { box-shadow: inset 0 0 0 U(1.5) rgba(0,0,0,.42), inset 0 U(2) U(4) rgba(0,0,0,.38), 0 U(1.5) 0 oklch(1 0 0 / .07), 0 0 0 U(4) oklch(0.97 0.003 265); }\n"
".tvfield .tvi { min-width: U(28); min-height: U(28); } .tvfield.typing .q { color: oklch(0.98 0.003 265); }\n"
".tvfield .caret { min-width: U(3); min-height: U(36); margin-left: U(4); border-radius: U(2); background-color: oklch(.75 .14 250); }\n"
".tvnote { font-size: U(28); color: oklch(1 0 0 / .52); }\n"
/* the TV keyboard */
".tvkb { padding: U(26) U(96) U(48); background-image: linear-gradient(#18181b, #0c0c0e);"
"  box-shadow: inset 0 U(3) U(10) rgba(0,0,0,.5), 0 U(-20) U(60) rgba(0,0,0,.45); }\n"
".tvkb .row { margin-bottom: U(14); } .tvkb .row:last-child { margin-bottom: 0; }\n"
".tvkb .k { min-height: U(78); min-width: U(56); padding: 0 U(20); margin: 0 U(6); border-radius: U(16); font-size: U(34); font-weight: 600; color: #e9e9ee;"
"  background-image: linear-gradient(#3a3a40, #2c2c31);"
"  box-shadow: inset 0 U(1.5) 0 rgba(255,255,255,.1), inset 0 U(-3) U(3) rgba(0,0,0,.25), 0 U(5) 0 #050506, 0 U(7) U(10) rgba(0,0,0,.5); }\n"
".tvkb .k .tvi { min-width: U(36); min-height: U(36); }\n"
".tvkb .k.fn { background-image: linear-gradient(#26262b, #1d1d21); font-size: U(26); }\n"
".tvkb .k.sp { min-width: U(520); } .tvkb .k.go { min-width: U(160); background-image: linear-gradient(oklch(.66 .14 250), oklch(.56 .15 250)); color: #fff; }\n"
".tvkb .k.focus { background-image: linear-gradient(oklch(0.97 0.003 265), oklch(0.86 0.004 265)); color: oklch(0.2 0.006 265);"
"  transform: translateY(U(-3)) scale(1.06); box-shadow: inset 0 U(1.5) 0 rgba(255,255,255,.85), 0 U(5) 0 #050506, 0 U(14) U(26) rgba(0,0,0,.55); }\n"
".tvkb .k.go.focus { background-image: linear-gradient(oklch(.74 .14 250), oklch(.62 .15 250)); color: #fff; }\n"
"oetv-pin .focus.tvkey, oetv-pin .tvnav > box.focus, oetv-pin .tvpick.focus, oetv-pin .tvbtn.focus, oetv-pin .tvab-item.focus, oetv-pin .tvdrop .opt.focus {"
"  background-image: linear-gradient(180deg, oklch(0.97 0.003 265), oklch(0.86 0.004 265)); color: oklch(0.2 0.006 265);"
"  box-shadow: inset 0 U(1.5) 0 rgba(255,255,255,.85), 0 0 0 U(1.5) rgba(0,0,0,.45), 0 U(3) U(10) rgba(0,0,0,.4); }\n"
"oetv-pin .tvbtn.go.focus { background-image: linear-gradient(oklch(.76 .13 250), oklch(.64 .15 250)); color: #fff; }\n"
"oetv-pin .tvab-item.key.focus .b, oetv-pin .tvab-item.key.focus .e { color: oklch(0.2 0.006 265); } oetv-pin .tvab-item.key.focus .e { opacity: .6; }\n"
"oetv-pin .tvab-item.key.wait.focus .e { color: oklch(.5 .14 60); opacity: 1; }\n";

/* Margins and paddings in units, as whole pixels per side. GTK truncates a fractional side
 * (4.5 px at 0.75 becomes 4 + 4), so a row of keys or chips drifts by a pixel per part; here a
 * symmetric pair keeps its sum (4 + 5) and an uneven one rounds each side. */
static void css_pair(double a, double b, int *lo, int *hi) {
    if (fabs(a - b) < 1e-6) {
        *lo = (int)floor(a + 1e-6);
        *hi = (int)lround(2 * a) - *lo;
    } else {
        *lo = (int)lround(a);
        *hi = (int)lround(b);
    }
}
static gboolean css_box_units(const char *start, const char **pp, double u, GString *out) {
    const char *p = *pp;
    if (p > start && (g_ascii_isalnum(p[-1]) || p[-1] == '-')) return FALSE;
    const char *name = g_str_has_prefix(p, "padding: ") ? "padding" : g_str_has_prefix(p, "margin: ") ? "margin" : NULL;
    if (name == NULL) return FALSE;
    const char *q = p + strlen(name) + 2;
    double v[4];
    int n = 0;
    for (;;) {
        while (*q == ' ') q++;
        if (*q == ';' || *q == '}' || *q == '\0') break;
        if (n == 4) return FALSE;
        char *end = NULL;
        if (g_str_has_prefix(q, "U(")) {
            v[n] = g_ascii_strtod(q + 2, &end) * u;
            if (end == NULL || *end != ')') return FALSE;
            q = end + 1;
        } else {
            v[n] = g_ascii_strtod(q, &end);
            if (end == NULL || end == q) return FALSE;
            if (g_str_has_prefix(end, "px")) end += 2;
            q = end;
        }
        if (*q != ' ' && *q != ';' && *q != '}' && *q != '\0') return FALSE;
        n++;
    }
    if (n == 0) return FALSE;
    const double t = v[0], r = n > 1 ? v[1] : t, b = n > 2 ? v[2] : t, l = n > 3 ? v[3] : r;
    int side[4];
    css_pair(t, b, &side[0], &side[2]);
    css_pair(l, r, &side[3], &side[1]);
    g_string_append_printf(out, "%s: %dpx %dpx %dpx %dpx", name, side[0], side[1], side[2], side[3]);
    *pp = q;
    return TRUE;
}
static char *css_for_unit(double u) {
    GString *out = g_string_sized_new(strlen(CSS) + 8192);
    for (const char *p = CSS; *p; ) {
        if (css_box_units(CSS, &p, u, out)) continue;
        if (g_str_has_prefix(p, "font-size: U(")) {
            char *end = NULL;
            const double v = g_ascii_strtod(p + 13, &end);
            if (end != NULL && *end == ')') {
                char size[G_ASCII_DTOSTR_BUF_SIZE], line[G_ASCII_DTOSTR_BUF_SIZE];
                g_ascii_formatd(size, sizeof size, "%.2f", v * u);
                g_ascii_formatd(line, sizeof line, "%.2f", 1.2 * v * u);
                g_string_append_printf(out, "font-size: %spx; line-height: %spx", size, line);
                p = end + 1;
                continue;
            }
        }
        if (p[0] == 'U' && p[1] == '(' && (p == CSS || !g_ascii_isalnum(p[-1]))) {
            char *end = NULL;
            double v = g_ascii_strtod(p + 2, &end);
            if (end != NULL && *end == ')') {
                char number[G_ASCII_DTOSTR_BUF_SIZE];
                g_ascii_formatd(number, sizeof number, "%.2f", v * u);
                g_string_append_printf(out, "%spx", number);
                p = end + 1;
                continue;
            }
        }
        g_string_append_c(out, *p++);
    }
    return g_string_free(out, FALSE);
}
static void tv_css(OETv *tv) {
    if (tv->css != NULL && fabs(tv->css_u - tv->u) < 0.0005) return;
    if (tv->css == NULL) {
        tv->css = gtk_css_provider_new();
        tv->css_display = gtk_widget_get_display(GTK_WIDGET(tv->window));
        gtk_style_context_add_provider_for_display(tv->css_display,
            GTK_STYLE_PROVIDER(tv->css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 2);
    }
    tv->css_u = tv->u;
    char *text = css_for_unit(tv->u);
    gtk_css_provider_load_from_string(tv->css, text);
    g_free(text);
}

/* ── focusables ───────────────────────────────────────────────────────── */
static void fmap_forget(GtkWidget *w, gpointer data) {
    OETv *tv = data;
    const char *key = g_object_get_data(G_OBJECT(w), "oe-tv-f");
    if (key != NULL && tv->fmap != NULL && g_hash_table_lookup(tv->fmap, key) == w) g_hash_table_remove(tv->fmap, key);
}
static GtkWidget *focusable(OETv *tv, GtkWidget *w, const char *key) {
    g_object_set_data_full(G_OBJECT(w), "oe-tv-f", g_strdup(key), g_free);
    g_hash_table_replace(tv->fmap, g_strdup(key), w);
    g_signal_connect(w, "destroy", G_CALLBACK(fmap_forget), tv);
    gtk_widget_add_css_class(w, "f");
    return w;
}
static GtkWidget *fget(OETv *tv, const char *key) { return key ? g_hash_table_lookup(tv->fmap, key) : NULL; }
static void clear_box(GtkWidget *box) {
    GtkWidget *c;
    while ((c = gtk_widget_get_first_child(box)) != NULL) {
        if (GTK_IS_BOX(box)) gtk_box_remove(GTK_BOX(box), c);
        else if (GTK_IS_GRID(box)) gtk_grid_remove(GTK_GRID(box), c);
        else gtk_widget_unparent(c);
    }
}
static GtkWidget *label_new(const char *text, const char *css) {
    GtkWidget *l = gtk_label_new(text);
    if (css) gtk_widget_add_css_class(l, css);
    gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
    gtk_label_set_single_line_mode(GTK_LABEL(l), TRUE);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    return l;
}
static GtkWidget *hbox(int spacing, const char *css) {
    GtkWidget *b = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, spacing);
    if (css) gtk_widget_add_css_class(b, css);
    return b;
}
static GtkWidget *vbox(int spacing, const char *css) {
    GtkWidget *b = gtk_box_new(GTK_ORIENTATION_VERTICAL, spacing);
    if (css) gtk_widget_add_css_class(b, css);
    return b;
}
/* Box gaps follow the unit: GtkBox spacing is set when the unit changes. */
static void gap(GtkWidget *box, double units) {
    g_object_set_data(G_OBJECT(box), "oe-gap", GINT_TO_POINTER((int)lround(units * 100)));
}
static void apply_gaps(GtkWidget *w, double u) {
    gpointer g = g_object_get_data(G_OBJECT(w), "oe-gap");
    if (g != NULL && GTK_IS_BOX(w)) gtk_box_set_spacing(GTK_BOX(w), (int)lround(GPOINTER_TO_INT(g) / 100.0 * u));
    for (GtkWidget *c = gtk_widget_get_first_child(w); c != NULL; c = gtk_widget_get_next_sibling(c)) apply_gaps(c, u);
}
static GtkWidget *tv_box(OETv *tv, double gap_units, gboolean vertical, const char *css) {
    GtkWidget *b = vertical ? vbox(0, css) : hbox(0, css);
    gap(b, gap_units);
    gtk_box_set_spacing(GTK_BOX(b), (int)lround(gap_units * tv->u));
    return b;
}

/* ── data ─────────────────────────────────────────────────────────────── */
static void system_free(gpointer p) { TvSystem *s = p; g_free(s->id); g_free(s->name); g_free(s->icon); g_free(s); }
static void game_free(gpointer p) { TvGame *g = p; g_free(g->id); g_free(g->title); g_free(g->system); g_free(g->art); g_free(g->played); g_free(g); }
static void shot_free(gpointer p) { TvShot *s = p; g_free(s->id); g_free(s->title); g_free(s->detail); g_free(s->path); g_free(s); }
static void control_free(gpointer p) { TvControl *c = p; g_free(c->control); g_free(c->label); g_free(c->binding); g_free(c->device); g_free(c); }
static TvGame *game_by_id(OETv *tv, const char *id) {
    for (guint i = 0; id && i < tv->games->len; i++) { TvGame *g = g_ptr_array_index(tv->games, i); if (g_strcmp0(g->id, id) == 0) return g; }
    return NULL;
}
static TvGame *game_by_title(OETv *tv, const char *title) {
    for (guint i = 0; title && i < tv->games->len; i++) { TvGame *g = g_ptr_array_index(tv->games, i); if (g_strcmp0(g->title, title) == 0) return g; }
    return NULL;
}
static TvSystem *system_by_id(OETv *tv, const char *id) {
    for (guint i = 0; id && i < tv->systems->len; i++) { TvSystem *s = g_ptr_array_index(tv->systems, i); if (g_strcmp0(s->id, id) == 0) return s; }
    return NULL;
}
static TvSystem *system_by_name(OETv *tv, const char *name) {
    for (guint i = 0; name && i < tv->systems->len; i++) { TvSystem *s = g_ptr_array_index(tv->systems, i); if (g_strcmp0(s->name, name) == 0) return s; }
    return NULL;
}
static GtkWidget *system_icon(TvSystem *s) {
    GtkWidget *image = gtk_image_new_from_icon_name(s != NULL && s->icon ? s->icon : "applications-games-symbolic");
    gtk_widget_set_valign(image, GTK_ALIGN_CENTER);
    return image;
}

/* ── the pages ────────────────────────────────────────────────────────── */
static GtkWidget *cover_new(OETv *tv, TvGame *g, const char *key, gboolean show_system) {
    GtkWidget *box = vbox(0, "box");
    gtk_widget_set_hexpand(box, TRUE);
    GtkWidget *art = art_new(tv, ART_COVER, g->art);
    gtk_box_append(GTK_BOX(box), art);
    GtkWidget *cap = vbox(0, "cap");
    GtkWidget *t = label_new(g->title, "t");
    gtk_label_set_xalign(GTK_LABEL(t), 0.5);
    gtk_label_set_width_chars(GTK_LABEL(t), 1);
    gtk_box_append(GTK_BOX(cap), t);
    if (show_system) {
        GtkWidget *s = label_new(g->system, "s");
        gtk_label_set_xalign(GTK_LABEL(s), 0.5);
        gtk_label_set_width_chars(GTK_LABEL(s), 1);
        gtk_box_append(GTK_BOX(cap), s);
    } else {
        GtkWidget *stars = stars_new(g->rating, NULL);
        gtk_widget_set_halign(stars, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(cap), stars);
    }
    gtk_box_append(GTK_BOX(box), cap);
    g_object_set_data_full(G_OBJECT(box), "oe-art", g_strdup(g->art), g_free);
    return focusable(tv, box, key);
}
static GtkWidget *shot_new(OETv *tv, TvShot *s, const char *key, double width_units) {
    GtkWidget *box = vbox(0, "shot");
    gtk_widget_set_hexpand(box, TRUE);
    GtkWidget *art = art_new(tv, ART_SHOT, s->path);
    g_object_set_data(G_OBJECT(art), "oe-ratio", GINT_TO_POINTER(1));
    if (width_units > 0) gtk_widget_set_size_request(art, -1, (int)lround(width_units * .75 * tv->u));
    gtk_box_append(GTK_BOX(box), art);
    GtkWidget *cap = vbox(0, "cap");
    gtk_box_append(GTK_BOX(cap), label_new(s->title, "t"));
    gtk_box_append(GTK_BOX(cap), label_new(s->detail, "s"));
    gtk_box_append(GTK_BOX(box), cap);
    g_object_set_data_full(G_OBJECT(box), "oe-art", g_strdup(s->path), g_free);
    return focusable(tv, box, key);
}
static void grid_fill_row(GtkWidget *grid, guint used, guint columns) {
    /* a short first row keeps the columns' width */
    for (guint i = used; i < columns; i++) {
        GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_set_hexpand(spacer, TRUE);
        gtk_grid_attach(GTK_GRID(grid), spacer, (int)i, 0, 1, 1);
    }
}
static double cell_width(OETv *tv, guint columns, double gap_units) {
    return (tv->width / tv->u - 2 * SAFE_X - (columns - 1) * gap_units) / columns;
}
static void grid_gaps(OETv *tv, int index) {
    const gboolean ls = index == 1 || index == 2;
    gtk_grid_set_row_spacing(GTK_GRID(tv->grid[index]), (guint)lround((ls ? 44 : 52) * tv->u));
    gtk_grid_set_column_spacing(GTK_GRID(tv->grid[index]), (guint)lround((ls ? 36 : 40) * tv->u));
}
static void draw_grid(OETv *tv, int index) {
    GtkWidget *grid = tv->grid[index];
    clear_box(grid);
    grid_gaps(tv, index);
    tv->grid_dirty[index] = FALSE;
    char key[64];
    if (index == 0 || index == 3) {
        guint n = tv->games->len;
        if (index == 3 && (tv->query == NULL || tv->query[0] == '\0')) n = 0;
        if (index == 3) n = MIN(n, 12);
        for (guint i = 0; i < n; i++) {
            TvGame *g = g_ptr_array_index(tv->games, i);
            g_snprintf(key, sizeof key, "%s:%u", index == 0 ? "g" : "r", i);
            gtk_grid_attach(GTK_GRID(grid), cover_new(tv, g, key, tv->system == NULL || index == 3), (int)(i % COLUMNS), (int)(i / COLUMNS), 1, 1);
        }
        if (n > 0 && n < COLUMNS) grid_fill_row(grid, n, COLUMNS);
    } else {
        GPtrArray *items = index == 1 ? tv->saves : tv->shots;
        double w = cell_width(tv, LS_COLUMNS, 36);
        for (guint i = 0; i < items->len; i++) {
            g_snprintf(key, sizeof key, "%s:%u", index == 1 ? "sv" : "sh", i);
            gtk_grid_attach(GTK_GRID(grid), shot_new(tv, g_ptr_array_index(items, i), key, w), (int)(i % LS_COLUMNS), (int)(i / LS_COLUMNS), 1, 1);
        }
        if (items->len > 0 && items->len < LS_COLUMNS) grid_fill_row(grid, items->len, LS_COLUMNS);
    }
}
static void draw_counts(OETv *tv) {
    char text[96];
    g_snprintf(text, sizeof text, "%" G_GUINT64_FORMAT " game%s", tv->total, tv->total == 1 ? "" : "s");
    gtk_label_set_text(GTK_LABEL(tv->count[0]), text);
    g_snprintf(text, sizeof text, "%" G_GUINT64_FORMAT " save%s", tv->saves_total, tv->saves_total == 1 ? "" : "s");
    gtk_label_set_text(GTK_LABEL(tv->count[1]), text);
    g_snprintf(text, sizeof text, "%" G_GUINT64_FORMAT " screenshot%s", tv->shots_total, tv->shots_total == 1 ? "" : "s");
    gtk_label_set_text(GTK_LABEL(tv->count[2]), text);
}
static void draw_pickers(OETv *tv) {
    clear_box(tv->pick);
    TvSystem *s = system_by_id(tv, tv->system);
    if (s != NULL) gtk_box_append(GTK_BOX(tv->pick), system_icon(s));
    else gtk_box_append(GTK_BOX(tv->pick), icon_new(TV_GRID, FALSE, "lead"));
    gtk_box_append(GTK_BOX(tv->pick), label_new(s ? s->name : "All consoles", NULL));
    gtk_box_append(GTK_BOX(tv->pick), icon_new(TV_CHEV, FALSE, NULL));
    clear_box(tv->sortpick);
    gtk_box_append(GTK_BOX(tv->sortpick), label_new("Sort", "k"));
    const char *name = SORTS[0].name;
    for (guint i = 0; i < G_N_ELEMENTS(SORTS); i++) if (SORTS[i].mode == tv->sort) name = SORTS[i].name;
    gtk_box_append(GTK_BOX(tv->sortpick), label_new(name, NULL));
    gtk_box_append(GTK_BOX(tv->sortpick), icon_new(TV_CHEV, FALSE, NULL));
}
static void draw_nav(OETv *tv) {
    clear_box(tv->nav);
    for (guint i = 0; i < G_N_ELEMENTS(TABS); i++) {
        GtkWidget *tab = tv_box(tv, 10, FALSE, NULL);
        if (g_str_equal(TABS[i].key, "search")) gtk_box_append(GTK_BOX(tab), icon_new(TV_SEARCH, FALSE, NULL));
        GtkWidget *l = gtk_label_new(TABS[i].title);
        gtk_box_append(GTK_BOX(tab), l);
        gtk_widget_set_valign(l, GTK_ALIGN_CENTER);
        if (g_strcmp0(tv->tab, TABS[i].key) == 0) gtk_widget_add_css_class(tab, "on");
        char key[32];
        g_snprintf(key, sizeof key, "tab:%s", TABS[i].key);
        gtk_box_append(GTK_BOX(tv->nav), focusable(tv, tab, key));
    }
}
static void draw_search(OETv *tv) {
    const gboolean typing = tv->keyboard != NULL && gtk_widget_get_visible(tv->keyboard);
    const char *q = tv->query != NULL && tv->query[0] ? tv->query : typing ? "" : "Games on every console";
    gtk_label_set_text(GTK_LABEL(tv->field_text), q);
    if (typing) gtk_widget_add_css_class(tv->field, "typing"); else gtk_widget_remove_css_class(tv->field, "typing");
    GtkWidget *caret = g_object_get_data(G_OBJECT(tv->field), "oe-caret");
    gtk_widget_set_visible(caret, typing);
    gboolean empty = tv->query != NULL && tv->query[0] && tv->games->len == 0;
    if (empty) {
        char *note = g_strdup_printf("No games match “%s”", tv->query);
        gtk_label_set_text(GTK_LABEL(tv->results_note), note);
        g_free(note);
    }
    gtk_widget_set_visible(tv->results_note, empty);
}

/* ── layout ───────────────────────────────────────────────────────────── */
static void scroll_allocate(GtkWidget *pin, int width, int height, gpointer data) {
    OETv *tv = data;
    int index = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(pin), "oe-index"));
    GtkWidget *grid = tv->grid[index];
    const double u = tv->u;
    int w = (int)lround(width - 2 * SAFE_X * u), min, nat;
    gtk_widget_measure(grid, GTK_ORIENTATION_VERTICAL, w, &min, &nat, NULL, NULL);
    (void)height;
    place(grid, SAFE_X * u, SCROLL_PAD * u - tv->scroll_y[index], w, MAX(min, nat));
}
static void search_allocate(GtkWidget *pin, int width, int height, gpointer data) {
    OETv *tv = data;
    (void)pin; (void)height;
    const double u = tv->u;
    int fw, fh;
    natural(tv->field, -1, &fw, &fh);
    place(tv->field, (width - fw) / 2.0, 190 * u, fw, fh);
    int y = (int)lround(190 * u + fh + 44 * u);
    int w = (int)lround(width - 2 * SAFE_X * u), min, nat;
    gtk_widget_measure(tv->grid[3], GTK_ORIENTATION_VERTICAL, w, &min, &nat, NULL, NULL);
    place(tv->grid[3], SAFE_X * u, y, w, MAX(min, nat));
    int nw, nh;
    natural(tv->results_note, w, &nw, &nh);
    place(tv->results_note, (width - nw) / 2.0, y, nw, nh);
}
static void page_allocate(GtkWidget *pin, int width, int height, gpointer data) {
    OETv *tv = data;
    int index = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(pin), "oe-index"));
    const double u = tv->u;
    if (index == 3) { search_allocate(pin, width, height, data); return; }
    int tw, th;
    natural(tv->tools[index], -1, &tw, &th);
    int full = (int)lround(width - 2 * SAFE_X * u);
    /* the tools row: centred on y = 166 + 31 (the pickers are 62 tall) */
    place(tv->tools[index], SAFE_X * u, TOOLS_Y * u + (62 * u - th) / 2, full, th);
    place(tv->scroll[index], 0, SCROLL_Y * u, width, (int)lround(height - SCROLL_Y * u));
}
static void stage_allocate(GtkWidget *pin, int width, int height, gpointer data) {
    OETv *tv = data;
    (void)pin;
    if (width != tv->width || height != tv->height) {
        tv->width = width;
        tv->height = height;
        tv->u = luma_ui_tv_unit(width, height);
        tv_css(tv);
        apply_gaps(tv->stage, tv->u);
        apply_gaps(tv->top, tv->u);
        for (int i = 0; i < 4; i++) tv->grid_dirty[i] = TRUE;
        g_idle_add_once((GSourceOnceFunc)tv_show, tv);
    }
    const double u = tv->u;
    place(tv->room, 0, 0, width, height);
    place(tv->dim, 0, 0, width, height);
    for (int i = 0; i < 4; i++) place(tv->pages[i], 0, 0, width, height);
    int bw, bh;
    natural(tv->bar, (int)lround(width - 2 * SAFE_X * u), &bw, &bh);
    place(tv->bar, SAFE_X * u, SAFE_Y * u + (74 * u - bh) / 2, (int)lround(width - 2 * SAFE_X * u), bh);
}
static void sheet_allocate(GtkWidget *pin, int width, int height, gpointer data) {
    OETv *tv = data;
    GtkWidget *panel = gtk_widget_get_first_child(pin);
    if (panel == NULL) return;
    const double u = tv->u;
    int pw = (int)lround(MIN(1360 * u, width - 192 * u)), w, h;
    natural(panel, pw, &w, &h);
    place(panel, (width - pw) / 2.0, (height - h) / 2.0, pw, h);
}
static void top_allocate(GtkWidget *pin, int width, int height, gpointer data) {
    OETv *tv = data;
    (void)pin;
    const double u = tv->u;
    int w, h;
    place(tv->veil, 0, 0, width, height);
    if (gtk_widget_get_visible(tv->drop_box)) {
        GtkWidget *anchor = tv->drop == DROP_SORT ? tv->sortpick : tv->pick;
        graphene_rect_t r;
        if (gtk_widget_compute_bounds(anchor, tv->top, &r)) {
            natural(tv->drop_box, (int)lround(520 * u), &w, &h);
            /* 12 px under its pill at any size, as the shared drop sits */
            place(tv->drop_box, r.origin.x, r.origin.y + r.size.height + 12, (int)lround(520 * u), h);
        }
    }
    place(tv->sheet_box, 0, 0, width, height);
    natural(tv->menu, (int)lround(width - 192 * u), &w, &h);
    place(tv->menu, (width - w) / 2.0, height - 56 * u - h, w, h);
    if (gtk_widget_get_visible(tv->keyboard)) {
        natural(tv->keyboard, width, &w, &h);
        place(tv->keyboard, 0, height - h, width, h);
    }
    natural(tv->toast, (int)lround(width - 192 * u), &w, &h);
    double lift = tv->keyboard && gtk_widget_get_visible(tv->keyboard) ? 586 : tv->paused ? 172 : 56;
    place(tv->toast, (width - w) / 2.0, height - lift * u - h, w, h);
    natural(tv->hint, -1, &w, &h);
    place(tv->hint, width - SAFE_X * u - w, SAFE_Y * u, w, h);
    place(tv->launch, 0, 0, width, height);
}

/* ── painting the focus ───────────────────────────────────────────────── */
static gboolean scroll_step(GtkWidget *widget, GdkFrameClock *clock, gpointer data) {
    OETv *tv = data;
    int index = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), "oe-index"));
    gint64 start = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(widget), "oe-start"));
    double from = *(double *)g_object_get_data(G_OBJECT(widget), "oe-from");
    double t = MIN(1.0, (gdk_frame_clock_get_frame_time(clock) - start) / 350000.0);
    double e = 1 - pow(1 - t, 3);
    tv->scroll_y[index] = from + (tv->scroll_target[index] - from) * e;
    gtk_widget_queue_allocate(widget);
    if (t < 1) return G_SOURCE_CONTINUE;
    tv->scroll_tick[index] = 0;
    return G_SOURCE_REMOVE;
}
static void scroll_to(OETv *tv, int index, double y) {
    GtkWidget *sc = tv->scroll[index];
    if (fabs(tv->scroll_target[index] - y) < 0.5) return;
    tv->scroll_target[index] = y;
    GdkFrameClock *clock = gtk_widget_get_frame_clock(sc);
    if (clock == NULL || !gtk_widget_get_mapped(sc)) { tv->scroll_y[index] = y; gtk_widget_queue_allocate(sc); return; }
    double *from = g_new(double, 1);
    *from = tv->scroll_y[index];
    g_object_set_data_full(G_OBJECT(sc), "oe-from", from, g_free);
    g_object_set_data(G_OBJECT(sc), "oe-start", GSIZE_TO_POINTER(gdk_frame_clock_get_frame_time(clock)));
    if (tv->scroll_tick[index] == 0) tv->scroll_tick[index] = gtk_widget_add_tick_callback(sc, scroll_step, tv, NULL);
}
static const char *layer(OETv *tv) {
    if (tv->drop != DROP_NONE) return "drop";
    if (tv->sheet != NULL) return "sheet";
    if (tv->paused) return "menu";
    return NULL;
}
static void tv_paint(OETv *tv) {
    GHashTableIter it;
    gpointer k, v;
    g_hash_table_iter_init(&it, tv->fmap);
    while (g_hash_table_iter_next(&it, &k, &v)) {
        gtk_widget_remove_css_class(v, "focus");
        if (OE_IS_TV_ART(gtk_widget_get_first_child(v))) gtk_widget_queue_draw(gtk_widget_get_first_child(v));
    }
    GtkWidget *el = fget(tv, tv->focus);
    if (el == NULL) return;
    if (tv->drop == DROP_NONE) gtk_widget_add_css_class(el, "focus");
    for (GtkWidget *c = gtk_widget_get_first_child(el); c; c = gtk_widget_get_next_sibling(c))
        if (OE_IS_TV_ART(c)) gtk_widget_queue_draw(c);
    const char *art = g_object_get_data(G_OBJECT(el), "oe-art");
    if (art == NULL && tv->sheet != NULL) { TvGame *g = game_by_id(tv, tv->sheet); if (g) art = g->art; }
    if (art == NULL && OE_TV_ROOM(tv->room)->path == NULL && tv->games->len > 0) art = ((TvGame *)g_ptr_array_index(tv->games, 0))->art;
    if (art != NULL) room_show(tv, art);
    /* rows above the focused one fade; the grid scrolls the row to the top */
    int index = tab_index(tv->tab);
    GtkWidget *grid = tv->grid[index];
    if (gtk_widget_get_parent(el) == grid && layer(tv) == NULL) {
        int col, row, w, h;
        gtk_grid_query_child(GTK_GRID(grid), el, &col, &row, &w, &h);
        for (GtkWidget *c = gtk_widget_get_first_child(grid); c; c = gtk_widget_get_next_sibling(c)) {
            int cc, cr;
            gtk_grid_query_child(GTK_GRID(grid), c, &cc, &cr, &w, &h);
            if (cr < row) gtk_widget_add_css_class(c, "above"); else gtk_widget_remove_css_class(c, "above");
        }
        if (index != 3) {
            graphene_rect_t r;
            int min, nat;
            gtk_widget_measure(grid, GTK_ORIENTATION_VERTICAL, (int)lround(tv->width - 2 * SAFE_X * tv->u), &min, &nat, NULL, NULL);
            if (gtk_widget_compute_bounds(el, grid, &r)) {
                double view = tv->height - SCROLL_Y * tv->u, limit = MAX(0, nat - view + 140 * tv->u);
                scroll_to(tv, index, CLAMP(r.origin.y, 0, limit));
            }
            /* near the end of what has loaded: ask for the next page */
            guint at = (guint)(row * COLUMNS + col);
            if (index == 0 && tv->more && !tv->more_asked && at + 2 * COLUMNS >= tv->games->len && tv->cb.more) {
                tv->more_asked = TRUE;
                tv->cb.more(tv->cb.data);
            }
        }
    } else if (g_str_has_prefix(tv->focus, "tab:")) {
        for (GtkWidget *c = gtk_widget_get_first_child(grid); c; c = gtk_widget_get_next_sibling(c)) gtk_widget_remove_css_class(c, "above");
        if (index != 3) scroll_to(tv, index, 0);
    }
}
static const char *first_in(OETv *tv, GtkWidget *root) {
    if (root == NULL) return NULL;
    const char *key = g_object_get_data(G_OBJECT(root), "oe-tv-f");
    if (key != NULL && gtk_widget_get_visible(root)) return key;
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c)) {
        const char *k = first_in(tv, c);
        if (k) return k;
    }
    return NULL;
}
static const char *tv_first(OETv *tv) {
    const char *l = layer(tv);
    if (l != NULL && g_str_equal(l, "drop")) return tv->focus;
    if (l != NULL) return first_in(tv, g_str_equal(l, "sheet") ? tv->sheet_box : tv->menu);
    int index = tab_index(tv->tab);
    const char *k = first_in(tv, tv->grid[index]);
    if (k == NULL && index == 0) k = "pick";
    if (k == NULL && index == 3) k = "field";
    static char tab[32];
    if (k == NULL) { g_snprintf(tab, sizeof tab, "tab:%s", tv->tab); k = tab; }
    return k;
}

/* ── drawing the layers ───────────────────────────────────────────────── */
static void tv_show(OETv *tv) {
    if (tv->stage == NULL) return;
    int index = tab_index(tv->tab);
    if (!g_str_equal(tv->tab, "search") && tv->keyboard && gtk_widget_get_visible(tv->keyboard)) tv_kb_close(tv);
    for (int i = 0; i < 4; i++) gtk_widget_set_visible(tv->pages[i], i == index);
    draw_nav(tv);
    draw_counts(tv);
    if (index == 0) draw_pickers(tv);
    if (tv->grid_dirty[index]) draw_grid(tv, index);
    if (index == 3) draw_search(tv);
    tv_draw_sheet(tv);
    tv_draw_drop(tv);
    if (tv->focus == NULL || fget(tv, tv->focus) == NULL) set_str(&tv->focus, tv_first(tv));
    tv_paint(tv);
    gtk_widget_queue_allocate(tv->top);
    if (tv->pending_state != NULL && tv->state_source == 0) tv->state_source = g_timeout_add(1500, tv_try_state, tv);
}
static GtkWidget *drop_option(OETv *tv, GtkWidget *icon, const char *title, const char *count, gboolean selected, int i) {
    GtkWidget *opt = tv_box(tv, 16, FALSE, "opt");
    /* Rows on the list's 70-unit pitch (68 and a 2 gap): whole-pixel heights that alternate where the
     * pitch is fractional (52 and 53 at 0.75), so the last row does not drift by half a pixel a row. */
    /* (GTK counts the CSS margin, the gap, inside a size request.) */
    if (i >= 0) gtk_widget_set_size_request(opt, -1, (int)(lround((i + 1) * 70 * tv->u) - lround(i * 70 * tv->u)));
    GtkWidget *ic = hbox(0, "ic");
    gtk_widget_set_valign(ic, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(ic, FALSE);
    if (icon) { gtk_widget_set_halign(icon, GTK_ALIGN_CENTER); gtk_widget_set_hexpand(icon, TRUE); gtk_box_append(GTK_BOX(ic), icon); }
    gtk_box_append(GTK_BOX(opt), ic);
    GtkWidget *t = label_new(title, "t");
    gtk_widget_set_hexpand(t, TRUE);
    gtk_box_append(GTK_BOX(opt), t);
    if (count) gtk_box_append(GTK_BOX(opt), label_new(count, "n"));
    gtk_box_append(GTK_BOX(opt), icon_new(TV_TICK, FALSE, "tick"));
    OETvIcon *tick = OE_TV_ICON(gtk_widget_get_last_child(opt));
    tick->stroke = 2.4;
    if (selected) gtk_widget_add_css_class(opt, "sel");
    if (i == tv->drop_index) gtk_widget_add_css_class(opt, "focus");
    return opt;
}
static void tv_draw_drop(OETv *tv) {
    clear_box(tv->drop_box);
    gtk_widget_set_visible(tv->drop_box, tv->drop != DROP_NONE);
    if (tv->drop == DROP_NONE) return;
    char n[32];
    if (tv->drop == DROP_SYSTEM) {
        guint64 all = 0;
        for (guint i = 0; i < tv->systems->len; i++) all += ((TvSystem *)g_ptr_array_index(tv->systems, i))->count;
        g_snprintf(n, sizeof n, "%" G_GUINT64_FORMAT, all);
        gtk_box_append(GTK_BOX(tv->drop_box), drop_option(tv, icon_new(TV_GRID, FALSE, NULL), "All consoles", n, tv->system == NULL, 0));
        for (guint i = 0; i < tv->systems->len; i++) {
            TvSystem *s = g_ptr_array_index(tv->systems, i);
            g_snprintf(n, sizeof n, "%u", s->count);
            gtk_box_append(GTK_BOX(tv->drop_box), drop_option(tv, system_icon(s), s->name, n, g_strcmp0(tv->system, s->id) == 0, (int)i + 1));
        }
    } else {
        for (guint i = 0; i < G_N_ELEMENTS(SORTS); i++)
            gtk_box_append(GTK_BOX(tv->drop_box), drop_option(tv, NULL, SORTS[i].name, NULL, SORTS[i].mode == tv->sort, (int)i));
    }
}
static int drop_length(OETv *tv) { return tv->drop == DROP_SYSTEM ? (int)tv->systems->len + 1 : (int)G_N_ELEMENTS(SORTS); }
static GtkWidget *button_new(OETv *tv, const char *icon, gboolean fill, const char *text, const char *key, const char *css) {
    GtkWidget *b = tv_box(tv, 12, FALSE, "tvbtn");
    gtk_widget_set_halign(b, GTK_ALIGN_START);
    if (css) gtk_widget_add_css_class(b, css);
    if (icon) gtk_box_append(GTK_BOX(b), icon_new(icon, fill, NULL));
    if (text) gtk_box_append(GTK_BOX(b), gtk_label_new(text));
    return focusable(tv, b, key);
}
static GPtrArray *saves_of(OETv *tv, TvGame *g) {
    GPtrArray *out = g_ptr_array_new();
    for (guint i = 0; g && i < tv->saves->len; i++) {
        TvShot *s = g_ptr_array_index(tv->saves, i);
        if (g_strcmp0(s->title, g->title) == 0) g_ptr_array_add(out, s);
    }
    return out;
}
static void tv_draw_sheet(OETv *tv) {
    clear_box(tv->sheet_box);
    TvGame *g = game_by_id(tv, tv->sheet);
    gtk_widget_set_visible(tv->sheet_box, g != NULL);
    if (g == NULL) return;
    GtkWidget *panel = tv_box(tv, 52, FALSE, "gamep");
    GtkWidget *big = hbox(0, "big");
    gtk_widget_set_size_request(big, (int)lround(380 * tv->u), (int)lround(440 * tv->u));
    GtkWidget *art = art_new(tv, ART_BIG, g->art);
    gtk_widget_set_hexpand(art, TRUE);
    gtk_box_append(GTK_BOX(big), art);
    gtk_widget_set_hexpand(big, FALSE);
    gtk_widget_set_valign(big, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(panel), big);
    GtkWidget *side = vbox(0, NULL);
    gtk_widget_set_valign(side, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(side, TRUE);
    GtkWidget *sys = tv_box(tv, 10, FALSE, "sys");
    gtk_box_append(GTK_BOX(sys), system_icon(system_by_name(tv, g->system)));
    gtk_box_append(GTK_BOX(sys), label_new(g->system, NULL));
    gtk_box_append(GTK_BOX(side), sys);
    GtkWidget *h1 = label_new(g->title, "tvh1");
    gtk_box_append(GTK_BOX(side), h1);
    if (tv->rating) {
        GtkWidget *rate = tv_box(tv, 12, FALSE, "tvrate");
        for (guint i = 1; i <= 5; i++) {
            char key[16];
            g_snprintf(key, sizeof key, "rt:%u", i);
            GtkWidget *b = button_new(tv, NULL, FALSE, NULL, key, NULL);
            gtk_box_append(GTK_BOX(b), icon_new(TV_STAR, TRUE, i <= g->rating ? "on" : NULL));
            gtk_widget_set_halign(gtk_widget_get_last_child(b), GTK_ALIGN_CENTER);
            gtk_widget_set_hexpand(gtk_widget_get_last_child(b), TRUE);
            gtk_box_append(GTK_BOX(rate), b);
        }
        gtk_box_append(GTK_BOX(side), rate);
    } else {
        GtkWidget *stars = stars_new(g->rating, "large");
        gtk_widget_set_halign(stars, GTK_ALIGN_START);
        gtk_box_append(GTK_BOX(side), stars);
        GtkWidget *acts = tv_box(tv, 14, FALSE, "acts");
        gtk_box_append(GTK_BOX(acts), button_new(tv, TV_PLAY, TRUE, "Play", "act:play", "go"));
        GPtrArray *saves = saves_of(tv, g);
        if (saves->len > 0) gtk_box_append(GTK_BOX(acts), button_new(tv, TV_RESUME, FALSE, "Resume", "act:resume", NULL));
        gtk_box_append(GTK_BOX(acts), button_new(tv, TV_STAR, FALSE, "Rate", "act:rate", NULL));
        gtk_box_append(GTK_BOX(side), acts);
        if (saves->len > 0) {
            GtkWidget *h3 = label_new("SAVE STATES", "h3");
            gtk_box_append(GTK_BOX(side), h3);
            GtkWidget *row = tv_box(tv, 22, FALSE, "saves");
            for (guint i = 0; i < MIN(saves->len, 4); i++) {
                TvShot *s = g_ptr_array_index(saves, i);
                char key[16];
                g_snprintf(key, sizeof key, "ss:%u", i);
                TvShot named = {s->id, s->detail, NULL, s->path};
                GtkWidget *tile = shot_new(tv, &named, key, 240);
                gtk_widget_set_hexpand(tile, FALSE);
                gtk_widget_set_size_request(tile, (int)lround(240 * tv->u), -1);
                g_object_set_data_full(G_OBJECT(tile), "oe-save", g_strdup(s->id), g_free);
                gtk_box_append(GTK_BOX(row), tile);
            }
            gtk_box_append(GTK_BOX(side), row);
        }
        g_ptr_array_unref(saves);
    }
    gtk_box_append(GTK_BOX(panel), side);
    gtk_widget_set_parent(panel, tv->sheet_box);
}
static GtkWidget *menu_item(OETv *tv, const char *icon, gboolean fill, const char *text, const char *key, gboolean on) {
    GtkWidget *item = tv_box(tv, 12, FALSE, "tvab-item");
    if (icon) gtk_box_append(GTK_BOX(item), icon_new(icon, fill, NULL));
    GtkWidget *l = gtk_label_new(text);
    gtk_widget_set_hexpand(l, icon == NULL);
    gtk_box_append(GTK_BOX(item), l);
    if (on) gtk_widget_add_css_class(item, "on");
    return focusable(tv, item, key);
}
static void tv_draw_menu(OETv *tv) {
    clear_box(tv->menu);
    gtk_widget_set_visible(tv->menu, tv->paused);
    gtk_widget_set_visible(tv->veil, tv->paused);
    if (!tv->paused) return;
    if (tv->grow == GROW_SHADER) {
        GtkWidget *row = tv_box(tv, 6, FALSE, "tvab-row");
        gtk_widget_add_css_class(row, "top");
        gtk_widget_set_halign(row, GTK_ALIGN_FILL);
        GtkWidget *inner = tv_box(tv, 6, FALSE, NULL);
        gtk_widget_set_halign(inner, GTK_ALIGN_CENTER);
        gtk_widget_set_hexpand(inner, TRUE);
        for (int i = 0; i < 4; i++) {
            char key[16];
            g_snprintf(key, sizeof key, "look:%d", i);
            gtk_box_append(GTK_BOX(inner), menu_item(tv, NULL, FALSE, LOOKS[i], key, (int)tv->look == i));
        }
        gtk_box_append(GTK_BOX(row), inner);
        gtk_box_append(GTK_BOX(tv->menu), row);
    } else if (tv->grow == GROW_CONTROLS) {
        GtkWidget *row = tv_box(tv, 6, FALSE, "tvab-row");
        gtk_widget_add_css_class(row, "top");
        GtkWidget *label = label_new(tv->controls_system_name ? tv->controls_system_name : "", "tvab-label");
        gtk_box_append(GTK_BOX(row), label);
        for (guint i = 0; i < tv->controls->len; i++) {
            TvControl *c = g_ptr_array_index(tv->controls, i);
            char key[160];
            g_snprintf(key, sizeof key, "pad:%s", c->control);
            GtkWidget *item = vbox(0, "tvab-item");
            gtk_widget_add_css_class(item, "key");
            GtkWidget *b = gtk_label_new(c->label), *e = gtk_label_new(g_strcmp0(tv->remap, c->control) == 0 ? "Press a button" : c->binding);
            gtk_widget_add_css_class(b, "b");
            gtk_widget_add_css_class(e, "e");
            gtk_widget_set_vexpand(b, TRUE);
            gtk_widget_set_valign(b, GTK_ALIGN_END);
            gtk_widget_set_vexpand(e, TRUE);
            gtk_widget_set_valign(e, GTK_ALIGN_START);
            gtk_box_append(GTK_BOX(item), b);
            gtk_box_append(GTK_BOX(item), e);
            if (g_strcmp0(tv->remap, c->control) == 0) gtk_widget_add_css_class(item, "wait");
            gtk_box_append(GTK_BOX(row), focusable(tv, item, key));
        }
        gtk_box_append(GTK_BOX(row), menu_item(tv, NULL, FALSE, "Reset", "pad-reset", FALSE));
        gtk_box_append(GTK_BOX(tv->menu), row);
    }
    GtkWidget *row = tv_box(tv, 6, FALSE, "tvab-row");
    static const struct { const char *key, *icon, *text; gboolean fill; } ITEMS[] = {
        {"m:resume", TV_PLAY, "Resume", TRUE}, {"m:save", TV_SAVES, "Save", FALSE}, {"m:load", TV_RESUME, "Load", FALSE},
        {"m:screenshot", TV_CAMERA, "Screenshot", FALSE}, {"m:shader", TV_SHADER, "Shader", FALSE},
        {"m:controls", TV_PAD, "Controls", FALSE}, {"m:quit", TV_QUIT, "Quit", FALSE}};
    for (guint i = 0; i < G_N_ELEMENTS(ITEMS); i++) {
        gboolean on = (tv->grow == GROW_SHADER && g_str_equal(ITEMS[i].key, "m:shader")) ||
                      (tv->grow == GROW_CONTROLS && g_str_equal(ITEMS[i].key, "m:controls"));
        gtk_box_append(GTK_BOX(row), menu_item(tv, ITEMS[i].icon, ITEMS[i].fill, ITEMS[i].text, ITEMS[i].key, on));
    }
    gtk_box_append(GTK_BOX(tv->menu), row);
    gtk_widget_queue_allocate(tv->top);
}

/* ── the TV keyboard ──────────────────────────────────────────────────── */
static const char *KB_LETTERS[] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
static const char *KB_SYMBOLS[] = {"1234567890", "@#&-+()/", ".,?!'\":"};
static int kb_row_length(OETv *tv, int r) {
    const char **rows = tv->kb_symbols ? KB_SYMBOLS : KB_LETTERS;
    if (r == 3) return 3;
    return (int)g_utf8_strlen(rows[r], -1) + (r == 2 ? 2 : 0);
}
static void tv_kb_draw(OETv *tv) {
    clear_box(tv->keyboard);
    const char **rows = tv->kb_symbols ? KB_SYMBOLS : KB_LETTERS;
    for (int r = 0; r < 4; r++) {
        GtkWidget *row = hbox(0, "row");
        gtk_widget_set_halign(row, GTK_ALIGN_CENTER);
        for (int c = 0; c < kb_row_length(tv, r); c++) {
            GtkWidget *k = hbox(0, "k");
            GtkWidget *child = NULL;
            if (r == 3) {
                if (c == 0) { child = gtk_label_new(tv->kb_symbols ? "ABC" : "123"); gtk_widget_add_css_class(k, "fn"); }
                else if (c == 1) { child = gtk_label_new(""); gtk_widget_add_css_class(k, "sp"); }
                else { child = gtk_label_new("Search"); gtk_widget_add_css_class(k, "go"); }
            } else if (r == 2 && c == 0) { child = icon_new(TV_SHIFT, FALSE, NULL); gtk_widget_add_css_class(k, "fn"); }
            else if (r == 2 && c == kb_row_length(tv, r) - 1) { child = icon_new(TV_DEL, FALSE, NULL); gtk_widget_add_css_class(k, "fn"); }
            else {
                int at = r == 2 ? c - 1 : c;
                char ch[8] = {0};
                g_utf8_strncpy(ch, g_utf8_offset_to_pointer(rows[r], at), 1);
                if (tv->kb_caps) { char *up = g_utf8_strup(ch, -1); g_strlcpy(ch, up, sizeof ch); g_free(up); }
                child = gtk_label_new(ch);
            }
            gtk_widget_set_hexpand(child, TRUE);
            gtk_widget_set_halign(child, GTK_ALIGN_CENTER);
            gtk_box_append(GTK_BOX(k), child);
            if (r == tv->kb_row && c == tv->kb_col) gtk_widget_add_css_class(k, "focus");
            gtk_box_append(GTK_BOX(row), k);
        }
        gtk_box_append(GTK_BOX(tv->keyboard), row);
    }
}
static void query_changed(OETv *tv) {
    if (tv->cb.search) tv->cb.search(tv->cb.data, tv->query ? tv->query : "");
    tv->grid_dirty[3] = TRUE;
    draw_search(tv);
}
static void tv_kb_open(OETv *tv) {
    tv->kb_row = 0; tv->kb_col = 0; tv->kb_symbols = FALSE; tv->kb_caps = FALSE;
    gtk_widget_set_visible(tv->keyboard, TRUE);
    tv_kb_draw(tv);
    draw_search(tv);
    gtk_widget_queue_allocate(tv->top);
}
static void tv_kb_close(OETv *tv) {
    gtk_widget_set_visible(tv->keyboard, FALSE);
    draw_search(tv);
    gtk_widget_queue_allocate(tv->top);
}
static void type_text(OETv *tv, const char *text) {
    char *q = g_strconcat(tv->query ? tv->query : "", text, NULL);
    g_free(tv->query);
    tv->query = q;
    query_changed(tv);
}
static void type_delete(OETv *tv) {
    if (tv->query == NULL || tv->query[0] == '\0') return;
    char *end = g_utf8_find_prev_char(tv->query, tv->query + strlen(tv->query));
    if (end) *end = '\0';
    query_changed(tv);
}
static void kb_done(OETv *tv) {
    tv_kb_close(tv);
    tv_show(tv);
    const char *r = first_in(tv, tv->grid[3]);
    if (r) { set_str(&tv->focus, r); tv_paint(tv); }
}
static gboolean tv_kb_key(OETv *tv, const char *action) {
    if (g_str_equal(action, "back")) { tv_kb_close(tv); return TRUE; }
    int len = kb_row_length(tv, tv->kb_row);
    if (g_str_equal(action, "up")) {
        if (tv->kb_row == 0) { tv_kb_close(tv); set_str(&tv->focus, "field"); tv_paint(tv); return TRUE; }
        tv->kb_row--;
    } else if (g_str_equal(action, "down")) tv->kb_row = MIN(3, tv->kb_row + 1);
    else if (g_str_equal(action, "left")) tv->kb_col = MAX(0, tv->kb_col - 1);
    else if (g_str_equal(action, "right")) tv->kb_col = MIN(len - 1, tv->kb_col + 1);
    else if (g_str_equal(action, "ok")) {
        const char **rows = tv->kb_symbols ? KB_SYMBOLS : KB_LETTERS;
        if (tv->kb_row == 3) {
            if (tv->kb_col == 0) tv->kb_symbols = !tv->kb_symbols;
            else if (tv->kb_col == 1) type_text(tv, " ");
            else { kb_done(tv); return TRUE; }
        } else if (tv->kb_row == 2 && tv->kb_col == 0) tv->kb_caps = !tv->kb_caps;
        else if (tv->kb_row == 2 && tv->kb_col == len - 1) type_delete(tv);
        else {
            int at = tv->kb_row == 2 ? tv->kb_col - 1 : tv->kb_col;
            char ch[8] = {0};
            g_utf8_strncpy(ch, g_utf8_offset_to_pointer(rows[tv->kb_row], at), 1);
            if (tv->kb_caps) { char *up = g_utf8_strup(ch, -1); type_text(tv, up); g_free(up); tv->kb_caps = FALSE; }
            else type_text(tv, ch);
        }
    }
    tv->kb_col = MIN(tv->kb_col, kb_row_length(tv, tv->kb_row) - 1);
    tv_kb_draw(tv);
    return TRUE;
}

/* ── the toast ────────────────────────────────────────────────────────── */
static gboolean toast_hide(gpointer data) {
    OETv *tv = data;
    tv->toast_source = 0;
    gtk_widget_set_visible(tv->toast, FALSE);
    return G_SOURCE_REMOVE;
}
void oe_tv_toast(OETv *tv, const char *icon, const char *title) {
    if (tv == NULL || !tv->active) return;
    clear_box(tv->toast_lead);
    gtk_widget_set_visible(tv->toast_lead, icon != NULL);
    if (icon) gtk_box_append(GTK_BOX(tv->toast_lead), icon_new(icon, FALSE, NULL));
    gtk_label_set_text(GTK_LABEL(tv->toast_title), title);
    gtk_widget_set_visible(tv->toast, TRUE);
    g_clear_handle_id(&tv->toast_source, g_source_remove);
    tv->toast_source = g_timeout_add(2600, toast_hide, tv);
    gtk_widget_queue_allocate(tv->top);
}

/* ── moving ───────────────────────────────────────────────────────────── */
static void collect(GtkWidget *root, GPtrArray *out) {
    if (!gtk_widget_get_visible(root)) return;
    if (g_object_get_data(G_OBJECT(root), "oe-tv-f") != NULL) g_ptr_array_add(out, root);
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c)) collect(c, out);
}
static void tv_move(OETv *tv, const char *dir) {
    if (tv->drop != DROP_NONE) {
        if (g_str_equal(dir, "up")) tv->drop_index = MAX(0, tv->drop_index - 1);
        else if (g_str_equal(dir, "down")) tv->drop_index = MIN(drop_length(tv) - 1, tv->drop_index + 1);
        tv_draw_drop(tv);
        return;
    }
    const char *l = layer(tv);
    GPtrArray *pool = g_ptr_array_new();
    if (l != NULL) collect(g_str_equal(l, "sheet") ? tv->sheet_box : tv->menu, pool);
    else { collect(tv->pages[tab_index(tv->tab)], pool); collect(tv->bar, pool); }
    GtkWidget *me = fget(tv, tv->focus);
    graphene_rect_t r;
    if (me == NULL || !gtk_widget_compute_bounds(me, GTK_WIDGET(tv->window), &r)) { g_ptr_array_unref(pool); return; }
    const double cx = r.origin.x + r.size.width / 2, cy = r.origin.y + r.size.height / 2;
    const gboolean across_h = g_str_equal(dir, "left") || g_str_equal(dir, "right");
    GtkWidget *best = NULL;
    double score = G_MAXDOUBLE;
    for (guint i = 0; i < pool->len; i++) {
        GtkWidget *e = g_ptr_array_index(pool, i);
        graphene_rect_t b;
        if (e == me || !gtk_widget_compute_bounds(e, GTK_WIDGET(tv->window), &b)) continue;
        const double dx = b.origin.x + b.size.width / 2 - cx, dy = b.origin.y + b.size.height / 2 - cy;
        const double along = g_str_equal(dir, "left") ? -dx : g_str_equal(dir, "right") ? dx : g_str_equal(dir, "up") ? -dy : dy;
        const double across = across_h ? fabs(dy) : fabs(dx);
        if (along <= 4) continue;
        if (across_h && fabs(dy) > MAX(r.size.height, b.size.height) * .5) continue; /* left and right stay on their row */
        const double s = along + across * 2.2;
        if (s < score) { score = s; best = e; }
    }
    g_ptr_array_unref(pool);
    if (best == NULL) return;
    char *was = g_strdup(tv->focus);
    const char *f = g_object_get_data(G_OBJECT(best), "oe-tv-f");
    set_str(&tv->focus, f);
    if (g_str_has_prefix(was, "tab:") && g_str_has_prefix(f, "tab:")) { /* moving along the bar opens the place */
        g_free(was);
        const char *t = f + 4;
        if (g_str_equal(t, "search") && !g_str_equal(tv->tab, "search")) {
            if (tv->cb.select_system && tv->system) tv->cb.select_system(tv->cb.data, NULL);
            query_changed(tv);
        } else if (g_str_equal(tv->tab, "search") && !g_str_equal(t, "search")) {
            set_str(&tv->query, NULL);
            if (tv->cb.search) tv->cb.search(tv->cb.data, "");
            if (tv->cb.select_system && tv->system) tv->cb.select_system(tv->cb.data, tv->system);
        }
        set_str(&tv->tab, t);
        tv->grid_dirty[tab_index(t)] = TRUE;
        tv_show(tv);
        return;
    }
    if (g_str_has_prefix(f, "tab:") && !g_str_has_prefix(was, "tab:")) {
        char key[32];
        g_snprintf(key, sizeof key, "tab:%s", tv->tab);
        set_str(&tv->focus, key);
    }
    g_free(was);
    tv_paint(tv);
}

/* ── acting ───────────────────────────────────────────────────────────── */
static void tv_open_game(OETv *tv, TvGame *g, gboolean rating, const char *from) {
    char *f = g_strdup(from);
    set_str(&tv->sheet, g->id);
    tv->rating = rating;
    g_free(tv->sheet_from);
    tv->sheet_from = f;
    tv_draw_sheet(tv);
    set_str(&tv->focus, tv_first(tv));
    tv_paint(tv);
    gtk_widget_queue_allocate(tv->top);
}
static void tv_close_sheet(OETv *tv) {
    char *f = g_strdup(tv->sheet_from);
    set_str(&tv->sheet, NULL);
    tv_draw_sheet(tv);
    set_str(&tv->focus, f);
    g_free(f);
    tv_paint(tv);
}
static gboolean launch_done(gpointer data) {
    OETv *tv = data;
    tv->launch_source = 0;
    gtk_widget_set_visible(tv->launch, FALSE);
    tv->launching = FALSE;
    return G_SOURCE_REMOVE;
}
static void tv_launch(OETv *tv, TvGame *g, gboolean resume, gboolean start) {
    OETvArt *art = OE_TV_ART(tv->launch_art);
    g_clear_object(&art->texture);
    art_request(tv->launch_art, g->art);
    char *text = g_strdup_printf("%s %s", resume ? "Resuming" : "Starting", g->title);
    gtk_label_set_text(GTK_LABEL(tv->launch_text), text);
    g_free(text);
    gtk_widget_set_visible(tv->launch, TRUE);
    tv->launching = TRUE;
    g_clear_handle_id(&tv->launch_source, g_source_remove);
    tv->launch_source = g_timeout_add(8000, launch_done, tv); /* never stuck if the game doesn't start */
    set_str(&tv->back_to, tv->sheet ? tv->sheet_from : tv->focus);
    set_str(&tv->sheet, NULL);
    tv_draw_sheet(tv);
    tv->resume_asked = resume;
    if (start && tv->cb.play) tv->cb.play(tv->cb.data, g->id, resume);
}
static void tv_pause(OETv *tv) {
    tv->paused = TRUE;
    tv->grow = GROW_NONE;
    set_str(&tv->remap, NULL);
    gtk_widget_set_visible(tv->hint, FALSE);
    tv_draw_menu(tv);
    set_str(&tv->focus, "m:resume");
    tv_paint(tv);
    if (tv->cb.menu) tv->cb.menu(tv->cb.data, OE_TV_MENU_PAUSE, TRUE);
}
static void tv_resume(OETv *tv) {
    tv->paused = FALSE;
    tv->grow = GROW_NONE;
    set_str(&tv->remap, NULL);
    tv_draw_menu(tv);
    if (tv->cb.menu) tv->cb.menu(tv->cb.data, OE_TV_MENU_PAUSE, FALSE);
    gtk_widget_queue_allocate(tv->top);
}
static void tv_grow(OETv *tv, Grow grow) {
    tv->grow = tv->grow == grow ? GROW_NONE : grow;
    set_str(&tv->remap, NULL);
    tv_draw_menu(tv);
    char key[160];
    if (tv->grow == GROW_SHADER) g_snprintf(key, sizeof key, "look:%d", tv->look);
    else if (tv->grow == GROW_CONTROLS && tv->controls->len > 0) g_snprintf(key, sizeof key, "pad:%s", ((TvControl *)g_ptr_array_index(tv->controls, 0))->control);
    else g_snprintf(key, sizeof key, "m:%s", grow == GROW_SHADER ? "shader" : "controls");
    set_str(&tv->focus, key);
    tv_paint(tv);
}
static void tv_ok(OETv *tv) {
    if (tv->drop != DROP_NONE) {
        int i = tv->drop_index;
        if (tv->drop == DROP_SYSTEM) {
            TvSystem *s = i > 0 && (guint)i <= tv->systems->len ? g_ptr_array_index(tv->systems, i - 1) : NULL;
            set_str(&tv->system, s ? s->id : NULL);
            if (tv->cb.select_system) tv->cb.select_system(tv->cb.data, tv->system);
            set_str(&tv->focus, "pick");
        } else {
            tv->sort = SORTS[CLAMP(i, 0, (int)G_N_ELEMENTS(SORTS) - 1)].mode;
            if (tv->cb.sort) tv->cb.sort(tv->cb.data, tv->sort);
            set_str(&tv->focus, "sort");
        }
        tv->drop = DROP_NONE;
        tv->grid_dirty[0] = TRUE;
        tv_show(tv);
        return;
    }
    const char *f = tv->focus ? tv->focus : "";
    if (g_str_has_prefix(f, "tab:")) return;
    if (g_str_equal(f, "pick") || g_str_equal(f, "sort")) {
        tv->drop = g_str_equal(f, "pick") ? DROP_SYSTEM : DROP_SORT;
        tv->drop_index = 0;
        if (tv->drop == DROP_SYSTEM) {
            for (guint i = 0; i < tv->systems->len; i++)
                if (g_strcmp0(((TvSystem *)g_ptr_array_index(tv->systems, i))->id, tv->system) == 0) tv->drop_index = (int)i + 1;
        } else {
            for (guint i = 0; i < G_N_ELEMENTS(SORTS); i++) if (SORTS[i].mode == tv->sort) tv->drop_index = (int)i;
        }
        tv_paint(tv);
        tv_draw_drop(tv);
        gtk_widget_queue_allocate(tv->top);
        return;
    }
    if (g_str_has_prefix(f, "g:") || g_str_has_prefix(f, "r:")) {
        guint i = (guint)g_ascii_strtoull(f + 2, NULL, 10);
        if (i < tv->games->len) tv_open_game(tv, g_ptr_array_index(tv->games, i), FALSE, f);
        return;
    }
    if (g_str_has_prefix(f, "sh:")) {
        guint i = (guint)g_ascii_strtoull(f + 3, NULL, 10);
        TvGame *g = i < tv->shots->len ? game_by_title(tv, ((TvShot *)g_ptr_array_index(tv->shots, i))->title) : NULL;
        if (g) tv_open_game(tv, g, FALSE, f);
        else oe_tv_toast(tv, TV_CAMERA, "This game isn't in the library");
        return;
    }
    if (g_str_has_prefix(f, "sv:")) {
        guint i = (guint)g_ascii_strtoull(f + 3, NULL, 10);
        if (i >= tv->saves->len) return;
        TvShot *s = g_ptr_array_index(tv->saves, i);
        TvGame *g = game_by_title(tv, s->title);
        set_str(&tv->back_to, f);
        if (g) tv_launch(tv, g, TRUE, FALSE);
        if (tv->cb.load_save) tv->cb.load_save(tv->cb.data, s->id);
        return;
    }
    if (g_str_has_prefix(f, "act:")) {
        TvGame *g = game_by_id(tv, tv->sheet);
        if (g == NULL) return;
        if (g_str_equal(f, "act:play")) tv_launch(tv, g, FALSE, TRUE);
        else if (g_str_equal(f, "act:resume")) tv_launch(tv, g, TRUE, TRUE);
        else if (g_str_equal(f, "act:rate")) tv_open_game(tv, g, TRUE, tv->sheet_from);
        return;
    }
    if (g_str_has_prefix(f, "ss:")) {
        GtkWidget *tile = fget(tv, f);
        TvGame *g = game_by_id(tv, tv->sheet);
        const char *save = tile ? g_object_get_data(G_OBJECT(tile), "oe-save") : NULL;
        if (g && save) {
            char *id = g_strdup(save);
            tv_launch(tv, g, TRUE, FALSE);
            if (tv->cb.load_save) tv->cb.load_save(tv->cb.data, id);
            g_free(id);
        }
        return;
    }
    if (g_str_has_prefix(f, "rt:")) {
        TvGame *g = game_by_id(tv, tv->sheet);
        guint stars = (guint)g_ascii_strtoull(f + 3, NULL, 10);
        if (g == NULL) return;
        g->rating = stars;
        if (tv->cb.rate) tv->cb.rate(tv->cb.data, g->id, stars);
        tv->rating = FALSE;
        tv_close_sheet(tv);
        tv->grid_dirty[tab_index(tv->tab)] = TRUE;
        tv_show(tv);
        char *t = g_strdup_printf("Rated %u star%s", stars, stars == 1 ? "" : "s");
        oe_tv_toast(tv, TV_STAR, t);
        g_free(t);
        return;
    }
    if (g_str_equal(f, "field")) { tv_kb_open(tv); return; }
    if (g_str_has_prefix(f, "m:")) {
        const char *v = f + 2;
        if (g_str_equal(v, "resume")) tv_resume(tv);
        else if (g_str_equal(v, "quit")) {
            tv_resume(tv);
            if (tv->cb.menu) tv->cb.menu(tv->cb.data, OE_TV_MENU_QUIT, TRUE);
        } else if (g_str_equal(v, "shader")) tv_grow(tv, GROW_SHADER);
        else if (g_str_equal(v, "controls")) tv_grow(tv, GROW_CONTROLS);
        else if (g_str_equal(v, "screenshot")) {
            tv_resume(tv);
            if (tv->cb.menu) tv->cb.menu(tv->cb.data, OE_TV_MENU_SCREENSHOT, TRUE);
            oe_tv_toast(tv, TV_CAMERA, "Screenshot saved");
        } else if (g_str_equal(v, "save")) {
            tv_resume(tv);
            if (tv->cb.menu) tv->cb.menu(tv->cb.data, OE_TV_MENU_SAVE, TRUE);
            oe_tv_toast(tv, TV_SAVES, "State saved");
        } else if (g_str_equal(v, "load")) {
            if (tv->states->len == 0) { oe_tv_toast(tv, TV_RESUME, "No saves for this game yet"); return; }
            tv_resume(tv);
            if (tv->cb.load_save) tv->cb.load_save(tv->cb.data, ((TvShot *)g_ptr_array_index(tv->states, 0))->id);
            oe_tv_toast(tv, TV_RESUME, "Loaded your last save");
        }
        return;
    }
    if (g_str_has_prefix(f, "look:")) {
        tv->look = (OETvLook)CLAMP(atoi(f + 5), 0, 3);
        if (tv->cb.look) tv->cb.look(tv->cb.data, tv->look);
        tv_draw_menu(tv);
        tv_paint(tv);
        char *t = g_strdup_printf("Shader: %s", LOOKS[tv->look]);
        oe_tv_toast(tv, TV_SHADER, t);
        g_free(t);
        return;
    }
    if (g_str_equal(f, "pad-reset")) {
        const char *device = tv->controls->len ? ((TvControl *)g_ptr_array_index(tv->controls, 0))->device : NULL;
        if (tv->cb.reset_controls && tv->controls_system && device) tv->cb.reset_controls(tv->cb.data, tv->controls_system, device);
        oe_tv_toast(tv, TV_PAD, "Controls reset");
        return;
    }
    if (g_str_has_prefix(f, "pad:")) {
        const char *control = f + 4;
        TvControl *c = NULL;
        for (guint i = 0; i < tv->controls->len; i++) if (g_strcmp0(((TvControl *)g_ptr_array_index(tv->controls, i))->control, control) == 0) c = g_ptr_array_index(tv->controls, i);
        if (c == NULL) return;
        set_str(&tv->remap, c->control);
        char *key = g_strdup(f);
        tv_draw_menu(tv);
        set_str(&tv->focus, key);
        g_free(key);
        tv_paint(tv);
        if (tv->cb.capture && tv->controls_system) tv->cb.capture(tv->cb.data, tv->controls_system, c->device, c->control);
        return;
    }
}
static void tv_back(OETv *tv) {
    if (tv->keyboard && gtk_widget_get_visible(tv->keyboard)) { tv_kb_close(tv); return; }
    if (tv->drop != DROP_NONE) {
        set_str(&tv->focus, tv->drop == DROP_SYSTEM ? "pick" : "sort");
        tv->drop = DROP_NONE;
        tv_draw_drop(tv);
        tv_paint(tv);
        return;
    }
    if (tv->sheet != NULL) { tv->rating = FALSE; tv_close_sheet(tv); return; }
    if (tv->playing) {
        if (tv->remap) { set_str(&tv->remap, NULL); tv_draw_menu(tv); tv_paint(tv); return; }
        if (tv->grow != GROW_NONE) {
            const char *k = tv->grow == GROW_SHADER ? "m:shader" : "m:controls";
            tv->grow = GROW_NONE;
            tv_draw_menu(tv);
            set_str(&tv->focus, k);
            tv_paint(tv);
            return;
        }
        if (tv->paused) tv_resume(tv); else tv_pause(tv);
        return;
    }
    if (tv->focus == NULL || !g_str_has_prefix(tv->focus, "tab:")) {
        char key[32];
        g_snprintf(key, sizeof key, "tab:%s", tv->tab);
        set_str(&tv->focus, key);
        tv_paint(tv);
        return;
    }
    if (tv->cb.leave) tv->cb.leave(tv->cb.data);
}
static void tv_shoulder(OETv *tv, int step) {
    if (!g_str_equal(tv->tab, "library") || layer(tv) != NULL || tv->playing) return;
    int n = (int)tv->systems->len + 1, i = 0;
    for (guint k = 0; k < tv->systems->len; k++)
        if (g_strcmp0(((TvSystem *)g_ptr_array_index(tv->systems, k))->id, tv->system) == 0) i = (int)k + 1;
    i = ((i + step) % n + n) % n;
    set_str(&tv->system, i > 0 ? ((TvSystem *)g_ptr_array_index(tv->systems, i - 1))->id : NULL);
    if (tv->cb.select_system) tv->cb.select_system(tv->cb.data, tv->system);
    set_str(&tv->focus, NULL);
    tv->grid_dirty[0] = TRUE;
    tv_show(tv);
}
static gboolean in_game(OETv *tv) { return tv->launching || (tv->playing && !tv->paused); }
static gboolean tv_action(OETv *tv, const char *a) {
    if (in_game(tv)) {
        if (g_str_equal(a, "back") && !tv->launching) { tv_pause(tv); return TRUE; }
        return FALSE; /* every other button goes to the game */
    }
    if (tv->remap != NULL && !g_str_equal(a, "back")) return TRUE; /* the app captures the next button */
    if (tv->keyboard && gtk_widget_get_visible(tv->keyboard)) return tv_kb_key(tv, a);
    if (g_str_equal(a, "up") || g_str_equal(a, "down") || g_str_equal(a, "left") || g_str_equal(a, "right")) tv_move(tv, a);
    else if (g_str_equal(a, "ok")) tv_ok(tv);
    else if (g_str_equal(a, "back")) tv_back(tv);
    else if (g_str_equal(a, "pageup")) tv_shoulder(tv, -1);
    else if (g_str_equal(a, "pagedown")) tv_shoulder(tv, 1);
    else return FALSE;
    return TRUE;
}

/* ── the remote: OK acts on release; arrow repeats move, other repeats are dropped ── */
static const char *key_action(guint keyval) {
    switch (keyval) {
    case GDK_KEY_Up: case GDK_KEY_KP_Up: return "up";
    case GDK_KEY_Down: case GDK_KEY_KP_Down: return "down";
    case GDK_KEY_Left: case GDK_KEY_KP_Left: return "left";
    case GDK_KEY_Right: case GDK_KEY_KP_Right: return "right";
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: case GDK_KEY_ISO_Enter: case GDK_KEY_Select: return "ok";
    case GDK_KEY_Escape: case GDK_KEY_BackSpace: case GDK_KEY_Back: return "back";
    case GDK_KEY_Menu: return "menu";
    case GDK_KEY_Page_Up: case GDK_KEY_KP_Page_Up: case GDK_KEY_bracketleft: return "pageup";
    case GDK_KEY_Page_Down: case GDK_KEY_KP_Page_Down: case GDK_KEY_bracketright: return "pagedown";
    default: return NULL;
    }
}
static gboolean tv_key_pressed(GtkEventControllerKey *c, guint keyval, guint code, GdkModifierType state, gpointer data) {
    OETv *tv = data;
    (void)c;
    if (!tv->active) return GDK_EVENT_PROPAGATE;
    if (state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK)) return GDK_EVENT_PROPAGATE;
    if (in_game(tv)) {
        if ((keyval == GDK_KEY_Escape || keyval == GDK_KEY_Back) && !tv->launching) { tv_pause(tv); return GDK_EVENT_STOP; }
        return GDK_EVENT_PROPAGATE;
    }
    if (tv->remap != NULL && keyval != GDK_KEY_Escape && keyval != GDK_KEY_Back) {
        /* remapping: a keyboard's control takes this key; a controller's takes its next button (the app captures it) */
        for (guint i = 0; i < tv->controls->len; i++) {
            TvControl *ctl = g_ptr_array_index(tv->controls, i);
            if (g_strcmp0(ctl->control, tv->remap) == 0 && ctl->keyboard && tv->cb.bind_key && tv->controls_system) {
                tv->cb.bind_key(tv->cb.data, tv->controls_system, ctl->device, ctl->control, gdk_keyval_to_lower(keyval));
                set_str(&tv->remap, NULL);
                tv_draw_menu(tv);
                tv_paint(tv);
            }
        }
        return GDK_EVENT_STOP;
    }
    const gboolean repeat = g_hash_table_contains(tv->keys_down, GUINT_TO_POINTER(code));
    g_hash_table_add(tv->keys_down, GUINT_TO_POINTER(code));
    /* a real keyboard types straight into search: letters the remote names are letters here */
    const gboolean searching = g_str_equal(tv->tab, "search") && layer(tv) == NULL;
    gunichar ch = gdk_keyval_to_unicode(keyval);
    if (searching && ch >= 0x20 && keyval != GDK_KEY_bracketleft && keyval != GDK_KEY_bracketright) {
        char text[8] = {0};
        g_unichar_to_utf8(ch, text);
        if (!gtk_widget_get_visible(tv->keyboard)) tv_kb_open(tv);
        type_text(tv, text);
        return GDK_EVENT_STOP;
    }
    if (searching && keyval == GDK_KEY_BackSpace && gtk_widget_get_visible(tv->keyboard)) { type_delete(tv); return GDK_EVENT_STOP; }
    const char *a = key_action(keyval);
    if (a == NULL) return GDK_EVENT_PROPAGATE;
    if (g_str_equal(a, "ok")) { if (!repeat) tv->ok_down = TRUE; return GDK_EVENT_STOP; }
    if (repeat && !(g_str_equal(a, "up") || g_str_equal(a, "down") || g_str_equal(a, "left") || g_str_equal(a, "right"))) return GDK_EVENT_STOP;
    return tv_action(tv, a) ? GDK_EVENT_STOP : GDK_EVENT_PROPAGATE;
}
static void tv_key_released(GtkEventControllerKey *c, guint keyval, guint code, GdkModifierType state, gpointer data) {
    OETv *tv = data;
    (void)c; (void)state;
    g_hash_table_remove(tv->keys_down, GUINT_TO_POINTER(code));
    if (!tv->active || in_game(tv)) return;
    const char *a = key_action(keyval);
    if (a != NULL && g_str_equal(a, "ok") && tv->ok_down) { tv->ok_down = FALSE; tv_action(tv, "ok"); }
}

gboolean oe_tv_navigate(OETv *tv, int command) {
    if (tv == NULL || !tv->active) return FALSE;
    static const char *ACTIONS[] = {"up", "down", "left", "right", "ok", "back", "menu", "pageup", "pagedown"};
    if (command < 0 || command >= (int)G_N_ELEMENTS(ACTIONS)) return FALSE;
    if (command == 6) return FALSE; /* Start in menus belongs to the system's quick panel */
    return tv_action(tv, ACTIONS[command]);
}

/* ── building the stage ───────────────────────────────────────────────── */
static gboolean clock_tick(gpointer data) {
    OETv *tv = data;
    GDateTime *now = g_date_time_new_now_local();
    char *text = g_date_time_format(now, "%-l:%M");
    gtk_label_set_text(GTK_LABEL(tv->clock), g_strstrip(text));
    g_free(text);
    int wait = 60 - g_date_time_get_second(now);
    g_date_time_unref(now);
    tv->clock_source = g_timeout_add_seconds((guint)MAX(1, wait), clock_tick, tv);
    return G_SOURCE_REMOVE;
}
static GtkWidget *picker_new(OETv *tv, const char *key) {
    GtkWidget *p = tv_box(tv, 12, FALSE, "tvpick");
    gtk_widget_set_valign(p, GTK_ALIGN_CENTER);
    return focusable(tv, p, key);
}
static void build(OETv *tv) {
    tv->u = luma_ui_tv_unit(1920, 1080);
    tv->stage = pin_new("stage", stage_allocate, tv);
    tv->top = pin_new("stage", top_allocate, tv);
    tv->room = g_object_new(oe_tv_room_get_type(), NULL);
    OE_TV_ROOM(tv->room)->tv = tv;
    g_object_set_data(G_OBJECT(tv->room), "oe-ready", (gpointer)room_texture_ready);
    gtk_widget_set_parent(tv->room, tv->stage);
    tv->dim = hbox(0, "tvdim");
    gtk_widget_set_parent(tv->dim, tv->stage);
    for (int i = 0; i < 4; i++) {
        tv->pages[i] = pin_new("page", page_allocate, tv);
        g_object_set_data(G_OBJECT(tv->pages[i]), "oe-index", GINT_TO_POINTER(i));
        gtk_widget_set_parent(tv->pages[i], tv->stage);
        tv->grid[i] = gtk_grid_new();
        gtk_grid_set_column_homogeneous(GTK_GRID(tv->grid[i]), TRUE);
        gtk_widget_set_valign(tv->grid[i], GTK_ALIGN_START);
        tv->grid_dirty[i] = TRUE;
        if (i == 3) { gtk_widget_set_parent(tv->grid[i], tv->pages[i]); continue; }
        tv->tools[i] = tv_box(tv, 16, FALSE, "tools");
        gtk_widget_set_parent(tv->tools[i], tv->pages[i]);
        tv->scroll[i] = pin_new("scroll", scroll_allocate, tv);
        gtk_widget_set_overflow(tv->scroll[i], GTK_OVERFLOW_HIDDEN);
        g_object_set_data(G_OBJECT(tv->scroll[i]), "oe-index", GINT_TO_POINTER(i));
        gtk_widget_set_parent(tv->scroll[i], tv->pages[i]);
        gtk_widget_set_parent(tv->grid[i], tv->scroll[i]);
        if (i == 0) {
            tv->pick = picker_new(tv, "pick");
            tv->sortpick = picker_new(tv, "sort");
            gtk_box_append(GTK_BOX(tv->tools[i]), tv->pick);
            gtk_box_append(GTK_BOX(tv->tools[i]), tv->sortpick);
        } else {
            GtkWidget *h1 = gtk_label_new(i == 1 ? "Save States" : "Screenshots");
            gtk_widget_add_css_class(h1, "tvh1");
            gtk_box_append(GTK_BOX(tv->tools[i]), h1);
        }
        GtkWidget *spacer = hbox(0, NULL);
        gtk_widget_set_hexpand(spacer, TRUE);
        gtk_box_append(GTK_BOX(tv->tools[i]), spacer);
        tv->count[i] = label_new("", "tvmeta");
        gtk_widget_set_valign(tv->count[i], GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(tv->tools[i]), tv->count[i]);
    }
    tv->field = tv_box(tv, 18, FALSE, "tvfield");
    gtk_box_append(GTK_BOX(tv->field), icon_new(TV_SEARCH, FALSE, NULL));
    tv->field_text = label_new("", "q");
    gtk_box_append(GTK_BOX(tv->field), tv->field_text);
    GtkWidget *caret = hbox(0, "caret");
    gtk_widget_set_valign(caret, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(tv->field), caret);
    g_object_set_data(G_OBJECT(tv->field), "oe-caret", caret);
    gtk_box_set_spacing(GTK_BOX(tv->field), (int)lround(18 * tv->u));
    gtk_widget_set_parent(focusable(tv, tv->field, "field"), tv->pages[3]);
    tv->results_note = label_new("", "tvnote");
    gtk_widget_set_visible(tv->results_note, FALSE);
    gtk_widget_set_parent(tv->results_note, tv->pages[3]);

    tv->bar = tv_box(tv, 24, FALSE, "tvbar");
    tv->nav = tv_box(tv, 4, FALSE, "tvnav");
    gtk_widget_set_valign(tv->nav, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(tv->bar), tv->nav);
    GtkWidget *sp = hbox(0, NULL);
    gtk_widget_set_hexpand(sp, TRUE);
    gtk_box_append(GTK_BOX(tv->bar), sp);
    tv->clock = gtk_label_new("");
    gtk_widget_add_css_class(tv->clock, "tvclock");
    gtk_widget_set_valign(tv->clock, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(tv->bar), tv->clock);
    gtk_widget_set_parent(tv->bar, tv->stage);

    tv->veil = hbox(0, "tvveil");
    gtk_widget_set_visible(tv->veil, FALSE);
    gtk_widget_set_parent(tv->veil, tv->top);
    tv->drop_box = vbox(0, "tvdrop");
    gtk_widget_set_visible(tv->drop_box, FALSE);
    gtk_widget_set_parent(tv->drop_box, tv->top);
    tv->sheet_box = pin_new("tvscrim", sheet_allocate, tv);
    gtk_widget_set_visible(tv->sheet_box, FALSE);
    gtk_widget_set_parent(tv->sheet_box, tv->top);
    tv->menu = vbox(0, "tvab");
    gtk_widget_set_visible(tv->menu, FALSE);
    gtk_widget_set_parent(tv->menu, tv->top);
    tv->keyboard = vbox(0, "tvkb");
    gtk_widget_set_visible(tv->keyboard, FALSE);
    gtk_widget_set_parent(tv->keyboard, tv->top);
    tv->toast = tv_box(tv, 18, FALSE, "tvtoast");
    tv->toast_lead = hbox(0, "lead");
    gtk_widget_set_valign(tv->toast_lead, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(tv->toast), tv->toast_lead);
    tv->toast_title = label_new("", "t");
    gtk_widget_set_valign(tv->toast_title, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(tv->toast), tv->toast_title);
    gtk_widget_set_visible(tv->toast, FALSE);
    gtk_widget_set_parent(tv->toast, tv->top);
    tv->hint = tv_box(tv, 10, FALSE, "tvhint");
    GtkWidget *kbd = gtk_label_new("Back");
    gtk_widget_add_css_class(kbd, "kbd");
    gtk_widget_set_valign(kbd, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(tv->hint), kbd);
    gtk_box_append(GTK_BOX(tv->hint), gtk_label_new("Menu"));
    gtk_widget_set_visible(tv->hint, FALSE);
    gtk_widget_set_parent(tv->hint, tv->top);
    tv->launch = tv_box(tv, 34, TRUE, "tvlaunch");
    gtk_widget_set_valign(tv->launch, GTK_ALIGN_FILL);
    GtkWidget *mid = vbox(0, NULL);
    gtk_widget_set_vexpand(mid, TRUE);
    gtk_box_append(GTK_BOX(tv->launch), mid);
    tv->launch_art = art_new(tv, ART_LAUNCH, NULL);
    gtk_widget_set_size_request(tv->launch_art, (int)lround(420 * tv->u), (int)lround(420 * tv->u));
    gtk_widget_set_halign(tv->launch_art, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(tv->launch), tv->launch_art);
    tv->launch_text = gtk_label_new("");
    gtk_widget_add_css_class(tv->launch_text, "t");
    gtk_box_append(GTK_BOX(tv->launch), tv->launch_text);
    GtkWidget *mid2 = vbox(0, NULL);
    gtk_widget_set_vexpand(mid2, TRUE);
    gtk_box_append(GTK_BOX(tv->launch), mid2);
    gtk_widget_set_visible(tv->launch, FALSE);
    gtk_widget_set_parent(tv->launch, tv->top);
    gtk_widget_set_can_target(tv->top, FALSE);
}

OETv *oe_tv_new(GtkWindow *window, GtkOverlay *overlay, GtkWidget *desktop, const OETvCallbacks *callbacks) {
    OETv *tv = g_new0(OETv, 1);
    tv->window = window;
    tv->overlay = overlay;
    tv->desktop = desktop;
    tv->cb = *callbacks;
    tv->systems = g_ptr_array_new_with_free_func(system_free);
    tv->games = g_ptr_array_new_with_free_func(game_free);
    tv->saves = g_ptr_array_new_with_free_func(shot_free);
    tv->shots = g_ptr_array_new_with_free_func(shot_free);
    tv->states = g_ptr_array_new_with_free_func(shot_free);
    tv->controls = g_ptr_array_new_with_free_func(control_free);
    tv->keys_down = g_hash_table_new(NULL, NULL);
    tv->fmap = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    tv->tab = g_strdup("library");
    tv->sort = 2;
    tv->look = OE_TV_LOOK_ORIGINAL;
    tv->pending_state = g_strdup(g_getenv("OPENLATOR_TV_STATE"));
    if (tv->pending_state != NULL && tv->pending_state[0] == '\0') g_clear_pointer(&tv->pending_state, g_free);
    build(tv);
    gtk_widget_set_visible(tv->stage, FALSE);
    gtk_widget_set_visible(tv->top, FALSE);
    gtk_overlay_add_overlay(overlay, tv->stage);
    gtk_overlay_add_overlay(overlay, tv->top);
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(tv_key_pressed), tv);
    g_signal_connect(keys, "key-released", G_CALLBACK(tv_key_released), tv);
    gtk_widget_add_controller(GTK_WIDGET(window), keys);
    return tv;
}
void oe_tv_free(OETv *tv) {
    if (tv == NULL) return;
    g_clear_handle_id(&tv->clock_source, g_source_remove);
    g_clear_handle_id(&tv->toast_source, g_source_remove);
    g_clear_handle_id(&tv->hint_source, g_source_remove);
    g_clear_handle_id(&tv->launch_source, g_source_remove);
    g_clear_handle_id(&tv->state_source, g_source_remove);
    g_free(tv->pending_state);
    g_ptr_array_unref(tv->systems); g_ptr_array_unref(tv->games); g_ptr_array_unref(tv->saves);
    g_ptr_array_unref(tv->shots); g_ptr_array_unref(tv->states); g_ptr_array_unref(tv->controls);
    g_hash_table_unref(tv->keys_down);
    g_hash_table_unref(tv->fmap);
    tv->fmap = NULL;
    g_free(tv->tab); g_free(tv->focus); g_free(tv->system); g_free(tv->sheet); g_free(tv->sheet_from);
    g_free(tv->query); g_free(tv->back_to); g_free(tv->remap); g_free(tv->game_system);
    g_free(tv->controls_system); g_free(tv->controls_system_name);
    if (tv->css && tv->css_display) gtk_style_context_remove_provider_for_display(tv->css_display, GTK_STYLE_PROVIDER(tv->css));
    g_clear_object(&tv->css);
    g_free(tv);
}
void oe_tv_raise(OETv *tv) {
    if (tv == NULL || tv->top == NULL) return;
    g_object_ref(tv->top);
    gtk_overlay_remove_overlay(tv->overlay, tv->top);
    gtk_overlay_add_overlay(tv->overlay, tv->top);
    g_object_unref(tv->top);
}
gboolean oe_tv_get_active(OETv *tv) { return tv != NULL && tv->active; }
void oe_tv_set_active(OETv *tv, gboolean active) {
    if (tv == NULL || tv->active == active) return;
    tv->active = active;
    gtk_widget_set_visible(tv->stage, active && !tv->playing);
    gtk_widget_set_visible(tv->top, active);
    if (tv->desktop) gtk_widget_set_visible(tv->desktop, !active);
    if (active) {
        gtk_window_fullscreen(tv->window);
        clock_tick(tv);
        for (int i = 0; i < 4; i++) tv->grid_dirty[i] = TRUE;
        tv_show(tv);
    } else {
        g_clear_handle_id(&tv->clock_source, g_source_remove);
        if (tv->keyboard) gtk_widget_set_visible(tv->keyboard, FALSE);
        gtk_window_unfullscreen(tv->window);
    }
}

/* ── the app's data ───────────────────────────────────────────────────── */
void oe_tv_set_systems(OETv *tv, const OELinuxUISidebarItem *items, guint count) {
    if (tv == NULL) return;
    g_ptr_array_set_size(tv->systems, 0);
    for (guint i = 0; i < count; i++) {
        if (items[i].game_count == 0) continue;
        TvSystem *s = g_new0(TvSystem, 1);
        s->id = g_strdup(items[i].identifier); s->name = g_strdup(items[i].name); s->icon = g_strdup(items[i].icon_name); s->count = items[i].game_count;
        g_ptr_array_add(tv->systems, s);
    }
    if (tv->active && tv->stage && g_str_equal(tv->tab, "library")) { draw_pickers(tv); if (tv->drop == DROP_SYSTEM) tv_draw_drop(tv); }
}
void oe_tv_set_games(OETv *tv, const OELinuxUIGame *games, guint count, guint64 total, gboolean more) {
    if (tv == NULL) return;
    gboolean same_prefix = tv->games->len <= count && tv->games->len > 0;
    for (guint i = 0; same_prefix && i < tv->games->len; i++)
        same_prefix = g_strcmp0(((TvGame *)g_ptr_array_index(tv->games, i))->id, games[i].identifier) == 0;
    guint from = same_prefix ? tv->games->len : 0;
    if (!same_prefix) g_ptr_array_set_size(tv->games, 0);
    for (guint i = from; i < count; i++) {
        TvGame *g = g_new0(TvGame, 1);
        g->id = g_strdup(games[i].identifier); g->title = g_strdup(games[i].title); g->system = g_strdup(games[i].system_name);
        g->art = g_strdup(games[i].artwork_path); g->played = g_strdup(games[i].last_played);
        g->rating = games[i].rating; g->when = games[i].last_played_timestamp;
        g_ptr_array_add(tv->games, g);
    }
    tv->total = total ? total : count;
    tv->more = more;
    tv->more_asked = FALSE;
    if (!tv->active || tv->stage == NULL) { tv->grid_dirty[0] = tv->grid_dirty[3] = TRUE; return; }
    int index = tab_index(tv->tab);
    if (same_prefix && from < count && (index == 0 || index == 3)) {
        /* the next page: append the new covers in place */
        char key[32];
        for (guint i = from; i < count && index == 0; i++) {
            g_snprintf(key, sizeof key, "g:%u", i);
            gtk_grid_attach(GTK_GRID(tv->grid[0]), cover_new(tv, g_ptr_array_index(tv->games, i), key, tv->system == NULL), (int)(i % COLUMNS), (int)(i / COLUMNS), 1, 1);
        }
        if (index == 3) tv->grid_dirty[3] = TRUE;
    } else if (!same_prefix || from != count) tv->grid_dirty[0] = tv->grid_dirty[3] = TRUE;
    draw_counts(tv);
    tv_show(tv);
}
void oe_tv_set_sort(OETv *tv, guint mode) { if (tv) tv->sort = mode; }
static void shots_into(GPtrArray *into, gboolean append, const char *const *ids, const char *const *titles, const char *const *details, const char *const *paths, guint count) {
    if (!append) g_ptr_array_set_size(into, 0);
    for (guint i = 0; i < count; i++) {
        TvShot *s = g_new0(TvShot, 1);
        s->id = g_strdup(ids[i]); s->title = g_strdup(titles[i]); s->detail = g_strdup(details[i]); s->path = g_strdup(paths[i]);
        g_ptr_array_add(into, s);
    }
}
void oe_tv_set_saved_sessions(OETv *tv, const OELinuxUISavedSession *items, guint count, gboolean append, guint64 total) {
    if (tv == NULL) return;
    const char **ids = g_new0(const char *, count + 1), **t = g_new0(const char *, count + 1), **d = g_new0(const char *, count + 1), **p = g_new0(const char *, count + 1);
    for (guint i = 0; i < count; i++) { ids[i] = items[i].identifier; t[i] = items[i].title; d[i] = items[i].description; p[i] = items[i].preview_path; }
    shots_into(tv->saves, append, ids, t, d, p, count);
    g_free(ids); g_free(t); g_free(d); g_free(p);
    tv->saves_total = total ? total : tv->saves->len;
    tv->grid_dirty[1] = TRUE;
    if (tv->active && tv->stage) { draw_counts(tv); if (g_str_equal(tv->tab, "saves")) tv_show(tv); }
}
void oe_tv_set_screenshots(OETv *tv, const OELinuxUIScreenshot *items, guint count, gboolean append, guint64 total) {
    if (tv == NULL) return;
    const char **ids = g_new0(const char *, count + 1), **t = g_new0(const char *, count + 1), **d = g_new0(const char *, count + 1), **p = g_new0(const char *, count + 1);
    for (guint i = 0; i < count; i++) { ids[i] = items[i].identifier; t[i] = items[i].title; d[i] = items[i].description; p[i] = items[i].path; }
    shots_into(tv->shots, append, ids, t, d, p, count);
    g_free(ids); g_free(t); g_free(d); g_free(p);
    tv->shots_total = total ? total : tv->shots->len;
    tv->grid_dirty[2] = TRUE;
    if (tv->active && tv->stage) { draw_counts(tv); if (g_str_equal(tv->tab, "shots")) tv_show(tv); }
}
void oe_tv_set_save_states(OETv *tv, const OELinuxUISaveState *items, guint count) {
    if (tv == NULL) return;
    g_ptr_array_set_size(tv->states, 0);
    for (guint i = 0; i < count; i++) {
        TvShot *s = g_new0(TvShot, 1);
        s->id = g_strdup(items[i].identifier); s->title = g_strdup(items[i].name); s->detail = g_strdup(items[i].timestamp);
        g_ptr_array_add(tv->states, s);
    }
}
void oe_tv_set_controls(OETv *tv, const char *system, const char *system_name, const OETvControl *controls, guint count) {
    if (tv == NULL) return;
    set_str(&tv->controls_system, system);
    set_str(&tv->controls_system_name, system_name);
    g_ptr_array_set_size(tv->controls, 0);
    for (guint i = 0; i < count; i++) {
        TvControl *c = g_new0(TvControl, 1);
        c->control = g_strdup(controls[i].control); c->label = g_strdup(controls[i].label);
        c->binding = g_strdup(controls[i].binding); c->device = g_strdup(controls[i].device); c->keyboard = controls[i].keyboard;
        g_ptr_array_add(tv->controls, c);
    }
    if (tv->remap != NULL) {
        set_str(&tv->remap, NULL); /* the new binding has landed */
    }
    if (tv->active && tv->paused && tv->grow == GROW_CONTROLS) { tv_draw_menu(tv); tv_paint(tv); }
}

/* ── the game ─────────────────────────────────────────────────────────── */
static gboolean hint_hide(gpointer data) {
    OETv *tv = data;
    tv->hint_source = 0;
    gtk_widget_set_visible(tv->hint, FALSE);
    return G_SOURCE_REMOVE;
}
void oe_tv_game_shown(OETv *tv, gboolean shown, const char *title, const char *system) {
    if (tv == NULL) return;
    (void)title;
    set_str(&tv->game_system, system);
    if (shown == tv->playing) return;
    tv->playing = shown;
    tv->paused = FALSE;
    tv->grow = GROW_NONE;
    if (!tv->active) return;
    gtk_widget_set_visible(tv->stage, !shown);
    tv_draw_menu(tv);
    if (shown) {
        g_clear_handle_id(&tv->launch_source, g_source_remove);
        tv->launch_source = g_timeout_add(400, launch_done, tv);
        gtk_widget_set_visible(tv->hint, TRUE);
        g_clear_handle_id(&tv->hint_source, g_source_remove);
        tv->hint_source = g_timeout_add(3500, hint_hide, tv);
    } else {
        launch_done(tv);
        gtk_widget_set_visible(tv->hint, FALSE);
        char *back = g_strdup(tv->back_to);
        set_str(&tv->focus, back);
        g_free(back);
        tv->grid_dirty[tab_index(tv->tab)] = TRUE;
        tv_show(tv);
    }
    gtk_widget_queue_allocate(tv->top);
}
void oe_tv_game_paused(OETv *tv, gboolean paused) {
    if (tv == NULL || !tv->active || !tv->playing || paused == tv->paused) return;
    if (paused) {
        tv->paused = TRUE;
        tv->grow = GROW_NONE;
        tv_draw_menu(tv);
        set_str(&tv->focus, "m:resume");
        tv_paint(tv);
    } else {
        tv->paused = FALSE;
        tv_draw_menu(tv);
    }
    gtk_widget_queue_allocate(tv->top);
}
int oe_tv_continue_answer(OETv *tv) {
    if (tv == NULL || !tv->active) return -1;
    return tv->resume_asked ? OE_LINUX_UI_GAME_CONTINUE_QUICK_SAVE : OE_LINUX_UI_GAME_START_IN_GAME_SAVE;
}
gboolean oe_tv_menu_open(OETv *tv) { return tv != NULL && tv->active && tv->paused; }
gboolean oe_tv_capturing(OETv *tv) { return tv != NULL && tv->active && tv->remap != NULL; }

/* ── named states, for tests and captures ─────────────────────────────── */
gboolean oe_tv_goto_state(OETv *tv, const char *state) {
    if (tv == NULL || !tv->active || state == NULL) return FALSE;
    if (g_str_equal(state, "library")) {
        set_str(&tv->tab, "library");
        set_str(&tv->focus, NULL);
        tv_show(tv);
        return TRUE;
    }
    if (g_str_equal(state, "picker")) {
        set_str(&tv->tab, "library");
        set_str(&tv->focus, "pick");
        tv_show(tv);
        tv_ok(tv);
        return TRUE;
    }
    if (g_str_equal(state, "game")) {
        set_str(&tv->tab, "library");
        set_str(&tv->focus, NULL);
        tv_show(tv);
        if (tv->games->len == 0) return FALSE;
        set_str(&tv->focus, "g:0");
        tv_ok(tv);
        return TRUE;
    }
    if (g_str_equal(state, "menu") || g_str_equal(state, "shader") || g_str_equal(state, "controls")) {
        if (!tv->playing) return FALSE;
        if (!tv->paused) tv_pause(tv);
        if (!g_str_equal(state, "menu")) tv_grow(tv, g_str_equal(state, "shader") ? GROW_SHADER : GROW_CONTROLS);
        return TRUE;
    }
    if (g_str_equal(state, "search")) {
        set_str(&tv->tab, "search");
        set_str(&tv->focus, "field");
        tv_show(tv);
        tv_kb_open(tv);
        return TRUE;
    }
    return FALSE;
}

/* A named state from the environment, once there is something to show: a game state
 * starts the first game and waits for it. */
static gboolean tv_try_state(gpointer data) {
    OETv *tv = data;
    tv->state_source = 0;
    if (tv->pending_state == NULL || !tv->active) return G_SOURCE_REMOVE;
    const char *st = tv->pending_state;
    const gboolean game = g_str_equal(st, "menu") || g_str_equal(st, "shader") || g_str_equal(st, "controls");
    if (!g_str_equal(st, "search") && tv->games->len == 0) { tv->state_source = g_timeout_add(1000, tv_try_state, tv); return G_SOURCE_REMOVE; }
    if (game && !tv->playing) {
        if (!tv->launching) tv_launch(tv, g_ptr_array_index(tv->games, 0), FALSE, TRUE);
        tv->state_source = g_timeout_add(1000, tv_try_state, tv);
        return G_SOURCE_REMOVE;
    }
    char *name = tv->pending_state;
    tv->pending_state = NULL;
    oe_tv_goto_state(tv, name);
    g_free(name);
    return G_SOURCE_REMOVE;
}
