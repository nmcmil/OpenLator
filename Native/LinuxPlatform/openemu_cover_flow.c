// SPDX-License-Identifier: BSD-3-Clause
/* Cover Flow after Finder/iTunes and the original OpenEmu library, as little game
 * boxes: the focus box faces you, neighbours turn a little and show their spines, the
 * outermost fade away. Each box is the cover art on its front, with spine and top
 * extruded from the art's edge pixels, lit from the upper left, standing on a soft
 * contact shadow over a short reflection.
 *
 * Projection is ours: every face is cut into narrow strips, and each strip is drawn
 * with a 2D affine transform fitted to its projected corners. That keeps the art in
 * perspective without the affine warp a two-triangle quad gives, never stretches it
 * (the front is the art's own aspect), and draws the same on GL and Cairo. */
#include "openemu_cover_flow.h"
#include <luma-ui.h>
#include <math.h>
#include <string.h>

/* Geometry, in units of the focus box's square budget B. */
#define FLOW_GAP 1.12      /* focus centre to the first neighbour's centre: clear of the focus */
#define FLOW_STEP 0.50     /* between neighbours: spaced, not piled */
#define FLOW_DEPTH 0.48    /* how far neighbours stand back: smaller than the focus */
#define FLOW_ANGLE 34.0    /* degrees a neighbour turns: enough to show its spine */
#define FLOW_PERSPECTIVE 4.2
#define FLOW_EYE 1.10      /* eye height over the floor: a touch above the tallest box */
#define FLOW_REFLECTION 0.16
#define FLOW_REFLECTION_ALPHA 0.16
#define FLOW_SHADE 0.12    /* turned-away boxes catch a little less light */
#define FLOW_TOP 20
#define FLOW_CAPTION_GAP 6
#define FLOW_MAX_SIDE 3    /* neighbours each side; the outermost fade */
#define FLOW_SPARES 8
#define FLOW_STRIPS 32     /* strips per front face: perspective-correct to under a pixel */
#define FLOW_DEPTH_STRIPS 6 /* strips front to back along a spine */
#define FLOW_STRIP_PAD 2   /* columns each strip overlaps its neighbours by */
/* Light from the upper left: spine toward it, spine away, top, front sheen. */
#define FLOW_SPINE_LIT 0.74
#define FLOW_SPINE_DARK 0.64
#define FLOW_TOP_LIGHT 1.10
#define FLOW_SHEEN 0.07

struct _OECoverFlow {
    GtkWidget parent_instance;
    gboolean single_tap;
    GtkSingleSelection *selection;
    OECoverFlowCallbacks callbacks;
    gpointer data;
    GHashTable *slots;      /* position + 1 -> art */
    GPtrArray *spare;       /* unbound arts, kept parented */
    GtkWidget *caption, *title, *detail;
    GtkAdjustment *adjustment;
    double position, velocity;
    guint target;
    guint tick_id;
    gint64 last_time;
    int size_request; /* the slider's grid budget */
    int budget;       /* fitted focus budget */
    int art_budget;   /* what the bound arts were last sized to */
    int floor_y, eye_y, centre_x;
    int side;         /* neighbours drawn each side */
    gint64 window_first, window_last;
    gboolean dragging, moved;
    double drag_start, drag_last_x, drag_velocity;
    gint64 drag_time;
    double scroll_total;
    gboolean scroll_smooth;
    gulong selected_handler, items_handler;
};

G_DEFINE_FINAL_TYPE(OECoverFlow, oe_cover_flow, GTK_TYPE_WIDGET)

static guint flow_count(OECoverFlow *self) {
    return self->selection ? g_list_model_get_n_items(G_LIST_MODEL(self->selection)) : 0;
}
static gboolean flow_animates(OECoverFlow *self) {
    gboolean enabled = TRUE;
    g_object_get(gtk_widget_get_settings(GTK_WIDGET(self)), "gtk-enable-animations", &enabled, NULL);
    return enabled && gtk_widget_get_mapped(GTK_WIDGET(self));
}
static GtkWidget *flow_art_at(OECoverFlow *self, guint position) {
    return g_hash_table_lookup(self->slots, GUINT_TO_POINTER(position + 1));
}
static void flow_update_adjustment(OECoverFlow *self) {
    const double count = flow_count(self), page = MIN(count, 2.0 * self->side + 1);
    const double value = CLAMP(self->position - self->side, 0, MAX(0, count - page));
    gtk_adjustment_configure(self->adjustment, value, 0, count, 1, page, page);
}
static GtkWidget *flow_take_art(OECoverFlow *self) {
    if (self->spare->len > 0) return g_ptr_array_steal_index(self->spare, self->spare->len - 1);
    GtkWidget *art = self->callbacks.create_art(self->data);
    gtk_widget_set_can_target(art, FALSE);
    gtk_widget_set_parent(art, GTK_WIDGET(self));
    return art;
}
static void flow_release_all(OECoverFlow *self) {
    GHashTableIter iter;
    gpointer key, value;
    g_hash_table_iter_init(&iter, self->slots);
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        self->callbacks.bind_art(value, G_MAXUINT, self->budget, self->data);
        gtk_widget_set_child_visible(value, FALSE);
        g_ptr_array_add(self->spare, value);
    }
    g_hash_table_remove_all(self->slots);
    self->window_first = 1;
    self->window_last = 0;
}
/* Keep an art bound for every cover the stage can show; recycle the rest. */
static gboolean flow_sync_window(OECoverFlow *self) {
    const guint count = flow_count(self);
    gint64 first = MAX(0, (gint64)floor(self->position) - self->side);
    gint64 last = MIN((gint64)count - 1, (gint64)ceil(self->position) + self->side);
    if (first == self->window_first && last == self->window_last) return FALSE;
    GHashTableIter iter;
    gpointer key, value;
    g_hash_table_iter_init(&iter, self->slots);
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        const gint64 position = (gint64)GPOINTER_TO_UINT(key) - 1;
        if (position >= first && position <= last) continue;
        self->callbacks.bind_art(value, G_MAXUINT, self->budget, self->data);
        gtk_widget_set_child_visible(value, FALSE);
        g_ptr_array_add(self->spare, value);
        g_hash_table_iter_remove(&iter);
    }
    for (gint64 position = first; position <= last; position++) {
        if (flow_art_at(self, (guint)position)) continue;
        GtkWidget *art = flow_take_art(self);
        self->callbacks.bind_art(art, (guint)position, self->budget, self->data);
        gtk_widget_set_child_visible(art, TRUE);
        g_hash_table_insert(self->slots, GUINT_TO_POINTER((guint)position + 1), art);
    }
    while (self->spare->len > FLOW_SPARES) {
        GtkWidget *art = g_ptr_array_steal_index(self->spare, 0);
        gtk_widget_unparent(art);
    }
    self->window_first = first;
    self->window_last = last;
    return TRUE;
}

/* Where a cover stands for its offset from the focus. */
typedef struct {
    double x, z, angle, t, opacity;
} FlowPlace;
static FlowPlace flow_place(OECoverFlow *self, double offset) {
    const double b = self->budget, t = MIN(fabs(offset), 1.0), sign = offset < 0 ? -1 : 1;
    FlowPlace place = {
        .x = sign * (t * FLOW_GAP + MAX(fabs(offset) - 1, 0) * FLOW_STEP) * b,
        .z = t * FLOW_DEPTH * b,
        .angle = sign * t * FLOW_ANGLE * G_PI / 180,
        .t = t,
        /* The outermost fade out rather than squash against the edge. */
        .opacity = CLAMP(self->side + 0.6 - fabs(offset), 0, 1),
    };
    return place;
}

/* A point of a box, in the box's own frame: u across the front (0 at its centre), v up
 * from the floor (negative is up on screen), k into the box from the front face. */
typedef struct { double u, v, k; } FlowPoint;
typedef struct { double x, y, scale; } FlowScreen;
static FlowScreen flow_project(OECoverFlow *self, FlowPlace place, FlowPoint p) {
    const double c = cos(place.angle), s = sin(place.angle);
    const double x = place.x + p.u * c - p.k * s, z = place.z + p.u * s + p.k * c;
    const double y = (self->floor_y - self->eye_y) + p.v;
    const double perspective = FLOW_PERSPECTIVE * self->budget;
    const double scale = perspective / MAX(1.0, perspective + z);
    return (FlowScreen){self->centre_x + x * scale, self->eye_y + y * scale, scale};
}
/* The screen box a cover's front covers, for hit testing. */
static graphene_rect_t flow_bounds(OECoverFlow *self, FlowPlace place, int width, int height) {
    const FlowPoint corners[] = {{-width / 2.0, -height, 0}, {width / 2.0, -height, 0},
                                 {width / 2.0, 0, 0}, {-width / 2.0, 0, 0}};
    double x0 = G_MAXDOUBLE, y0 = G_MAXDOUBLE, x1 = -G_MAXDOUBLE, y1 = -G_MAXDOUBLE;
    for (guint i = 0; i < G_N_ELEMENTS(corners); i++) {
        const FlowScreen p = flow_project(self, place, corners[i]);
        x0 = MIN(x0, p.x); y0 = MIN(y0, p.y); x1 = MAX(x1, p.x); y1 = MAX(y1, p.y);
    }
    graphene_rect_t rect;
    graphene_rect_init(&rect, (float)x0, (float)y0, (float)(x1 - x0), (float)(y1 - y0));
    return rect;
}

/* ── Faces ─────────────────────────────────────────────────────────────────
 * A cover's pixels, cut once per texture into strips: the front, and the edges the
 * box is extruded from (left and right columns, top row, each averaged over two
 * pixels and blurred along the edge so noise does not streak across a spine). Each
 * strip carries FLOW_STRIP_PAD columns of its neighbours on each side, drawn under
 * the next strip, so a strip's soft (filtered, antialiased) edge never shows as a
 * seam. */
typedef struct {
    int count, width;
    int x[FLOW_STRIPS + 1];
    int lead[FLOW_STRIPS]; /* padding columns before each strip's start */
    GdkTexture *texture[FLOW_STRIPS];
} FlowStrips;
typedef struct {
    int width, height;
    FlowStrips front, left, right, top;
} FlowFaces;
static void flow_strips_clear(FlowStrips *strips) {
    for (int i = 0; i < strips->count; i++) g_clear_object(&strips->texture[i]);
}
static void flow_faces_free(gpointer data) {
    FlowFaces *faces = data;
    flow_strips_clear(&faces->front);
    flow_strips_clear(&faces->left);
    flow_strips_clear(&faces->right);
    flow_strips_clear(&faces->top);
    g_free(faces);
}
static GdkTexture *flow_memory_texture(const guint8 *pixels, int width, int height, gsize stride) {
    GBytes *bytes = g_bytes_new(pixels, stride * height);
    GdkTexture *texture = gdk_memory_texture_new(width, height, GDK_MEMORY_R8G8B8A8_PREMULTIPLIED, bytes, stride);
    g_bytes_unref(bytes);
    return texture;
}
/* Cut @pixels (@width x @height) into @count strips. */
static void flow_cut(FlowStrips *strips, const guint8 *pixels, gsize stride, int width, int height, int count) {
    strips->count = CLAMP(count, 1, FLOW_STRIPS);
    strips->width = width;
    for (int i = 0; i <= strips->count; i++) strips->x[i] = (int)lround((double)width * i / strips->count);
    for (int i = 0; i < strips->count; i++) {
        const int x0 = MAX(0, MIN(strips->x[i], width - 1) - FLOW_STRIP_PAD);
        const int x1 = MIN(width, strips->x[i + 1] + FLOW_STRIP_PAD);
        const int w = MAX(1, x1 - x0);
        strips->lead[i] = strips->x[i] - x0;
        guint8 *strip = g_malloc((gsize)w * 4 * height);
        for (int y = 0; y < height; y++)
            memcpy(strip + (gsize)y * w * 4, pixels + (gsize)y * stride + (gsize)x0 * 4, (gsize)w * 4);
        strips->texture[i] = flow_memory_texture(strip, w, height, (gsize)w * 4);
        g_free(strip);
    }
}
/* An edge as strips running away from the front: @count samples along it (column or
 * row), blurred along it, laid out so the strips' x runs front to back (spines) or
 * across (the top), and cut like the front. */
static void flow_edge(FlowStrips *strips, const guint8 *pixels, gsize stride, int width, int height, gboolean column,
                      int at) {
    const int count = column ? height : width;
    guint8 *edge = g_malloc0((gsize)count * 4);
    const int radius = MAX(1, count / 48); /* small marks on an edge would streak */
    for (int i = 0; i < count; i++) {
        int sum[4] = {0}, n = 0;
        for (int j = MAX(0, i - radius); j <= MIN(count - 1, i + radius); j++)
            for (int d = 0; d < 2; d++) {
                const int x = column ? CLAMP(at + (at == 0 ? d : -d), 0, width - 1) : j;
                const int y = column ? j : CLAMP(at + (at == 0 ? d : -d), 0, height - 1);
                const guint8 *p = pixels + (gsize)y * stride + (gsize)x * 4;
                for (int c = 0; c < 4; c++) sum[c] += p[c];
                n++;
            }
        for (int c = 0; c < 4; c++) edge[i * 4 + c] = (guint8)(sum[c] / n);
    }
    /* A spine: FLOW_DEPTH_STRIPS columns deep, the edge down each. The top: the edge
     * across, two rows deep. */
    const int w = column ? FLOW_DEPTH_STRIPS : count, h = column ? count : 2;
    guint8 *out = g_malloc((gsize)w * h * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            memcpy(out + ((gsize)y * w + x) * 4, edge + (column ? y : x) * 4, 4);
    flow_cut(strips, out, (gsize)w * 4, w, h, column ? FLOW_DEPTH_STRIPS : FLOW_STRIPS);
    g_free(out);
    g_free(edge);
}
static FlowFaces *flow_faces_new(GdkTexture *source) {
    FlowFaces *faces = g_new0(FlowFaces, 1);
    const int width = gdk_texture_get_width(source), height = gdk_texture_get_height(source);
    faces->width = width;
    faces->height = height;
    const gsize stride = (gsize)width * 4;
    guint8 *pixels = g_malloc(stride * height);
    GdkTextureDownloader *downloader = gdk_texture_downloader_new(source);
    gdk_texture_downloader_set_format(downloader, GDK_MEMORY_R8G8B8A8_PREMULTIPLIED);
    gdk_texture_downloader_download_into(downloader, pixels, stride);
    gdk_texture_downloader_free(downloader);
    flow_cut(&faces->front, pixels, stride, width, height, FLOW_STRIPS);
    flow_edge(&faces->left, pixels, stride, width, height, TRUE, 0);
    flow_edge(&faces->right, pixels, stride, width, height, TRUE, width - 1);
    flow_edge(&faces->top, pixels, stride, width, height, FALSE, 0);
    g_free(pixels);
    return faces;
}
/* The art as a texture: the cover the app decoded, else the art widget (its
 * placeholder) rendered once at its size. */
static GdkTexture *flow_art_texture(OECoverFlow *self, GtkWidget *art, int width, int height) {
    GdkTexture *texture = self->callbacks.art_texture ? self->callbacks.art_texture(art, self->data) : NULL;
    if (texture) return g_object_ref(texture);
    GdkTexture *cached = g_object_get_data(G_OBJECT(art), "oe-flow-rendered");
    if (cached && gdk_texture_get_width(cached) == width && gdk_texture_get_height(cached) == height)
        return g_object_ref(cached);
    GtkNative *native = gtk_widget_get_native(GTK_WIDGET(self));
    GskRenderer *renderer = native ? gtk_native_get_renderer(native) : NULL;
    if (!renderer) return NULL;
    GdkPaintable *paintable = gtk_widget_paintable_new(art);
    GtkSnapshot *snapshot = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(snapshot), width, height);
    GskRenderNode *node = gtk_snapshot_free_to_node(snapshot);
    g_object_unref(paintable);
    if (!node) return NULL;
    texture = gsk_renderer_render_texture(renderer, node, &GRAPHENE_RECT_INIT(0, 0, width, height));
    gsk_render_node_unref(node);
    g_object_set_data_full(G_OBJECT(art), "oe-flow-rendered", g_object_ref(texture), g_object_unref);
    return texture;
}
static FlowFaces *flow_faces(OECoverFlow *self, GtkWidget *art, int width, int height) {
    GdkTexture *texture = flow_art_texture(self, art, width, height);
    if (!texture) return NULL;
    FlowFaces *faces = g_object_get_data(G_OBJECT(texture), "oe-flow-faces");
    if (!faces) {
        faces = flow_faces_new(texture);
        g_object_set_data_full(G_OBJECT(texture), "oe-flow-faces", faces, flow_faces_free);
    }
    g_object_unref(texture); /* the art (or its cache) holds it */
    return faces;
}

/* Apply the 2D affine map x' = xx x + xy y + x0, y' = yx x + yy y + y0 as rotate, scale and
 * skew, so every renderer (Cairo included) sees a 2D transform, not a 4x4 matrix it
 * cannot draw. FALSE when the map is degenerate (a face seen edge on). */
static gboolean flow_affine(GtkSnapshot *snapshot, double xx, double yx, double xy, double yy, double x0, double y0) {
    const double sx = hypot(xx, yx);
    const double det = xx * yy - xy * yx;
    if (sx < 1e-6 || fabs(det) < 1e-6) return FALSE;
    const double sy = det / sx, shear = (xx * xy + yx * yy) / (sx * sx);
    GskTransform *transform = gsk_transform_translate(NULL, &GRAPHENE_POINT_INIT((float)x0, (float)y0));
    transform = gsk_transform_rotate(transform, (float)(atan2(yx, xx) * 180 / G_PI));
    transform = gsk_transform_scale(transform, (float)sx, (float)sy);
    transform = gsk_transform_skew(transform, (float)(atan(shear) * 180 / G_PI), 0);
    gtk_snapshot_transform(snapshot, transform);
    gsk_transform_unref(transform);
    return TRUE;
}
/* Draw @texture over a strip of a face. Perspective makes the strip a trapezoid; the
 * affine map keeps its left edge exact (top @a, bottom @d) and runs its x along the
 * strip's middle (@m0 to @m1), so its right edge is off by half the trapezoid's
 * slant at most: well under a pixel for a strip this narrow. @span is the strip's
 * width in texture pixels. */
static gboolean flow_strip_map(GtkSnapshot *snapshot, double span, double th, FlowScreen a, FlowScreen d,
                               FlowScreen m0, FlowScreen m1) {
    return flow_affine(snapshot, (m1.x - m0.x) / span, (m1.y - m0.y) / span, (d.x - a.x) / th, (d.y - a.y) / th, a.x,
                       a.y);
}
static FlowPoint flow_lerp(FlowPoint p, FlowPoint q, double t) {
    return (FlowPoint){p.u + (q.u - p.u) * t, p.v + (q.v - p.v) * t, p.k + (q.k - p.k) * t};
}
/* Whether a face (corners top-left, top-right, bottom-right, bottom-left as seen from
 * outside the box) faces the eye: its projection keeps that winding. */
static gboolean flow_faces_eye(FlowScreen q[4]) {
    double area = 0;
    for (int i = 0; i < 4; i++) area += q[i].x * q[(i + 1) % 4].y - q[(i + 1) % 4].x * q[i].y;
    return area > 0.5;
}
/* A face: @corners as above, @mirror flips it under the floor. @strips span the face
 * from its left to its right edge. @sheen lays a soft light across it, strongest
 * toward the light (upper left), fading by the middle. */
static void flow_face(OECoverFlow *self, GtkSnapshot *snapshot, FlowPlace place, const FlowPoint corners[4],
                      gboolean mirror, const FlowStrips *strips, float light, gboolean sheen) {
    FlowPoint c[4];
    FlowScreen q[4];
    for (int i = 0; i < 4; i++) {
        c[i] = corners[i];
        if (mirror) c[i].v = -c[i].v;
        q[i] = flow_project(self, place, c[i]);
    }
    if (!mirror && !flow_faces_eye(q)) return;
    if (mirror) { /* winding flips with the mirror */
        FlowScreen r[4] = {q[3], q[2], q[1], q[0]};
        if (!flow_faces_eye(r)) return;
    }
    graphene_matrix_t shade;
    graphene_matrix_init_scale(&shade, light, light, light);
    gtk_snapshot_push_color_matrix(snapshot, &shade, graphene_vec4_zero());
    const double total = strips->width;
    /* Two passes: the art, then the sheen over it (a later strip's padding would cover
     * an earlier strip's sheen). */
    for (int pass = 0; pass < (sheen ? 2 : 1); pass++)
        for (int i = 0; i < strips->count; i++) {
            GdkTexture *texture = strips->texture[i];
            const double tw = gdk_texture_get_width(texture), th = gdk_texture_get_height(texture);
            const double span = MAX(1, strips->x[i + 1] - strips->x[i]), lead = strips->lead[i];
            const double s0 = strips->x[i] / total, s1 = strips->x[i + 1] / total;
            const FlowPoint mid0 = flow_lerp(c[0], c[3], .5), mid1 = flow_lerp(c[1], c[2], .5);
            const FlowScreen a = flow_project(self, place, flow_lerp(c[0], c[1], s0));
            const FlowScreen d = flow_project(self, place, flow_lerp(c[3], c[2], s0));
            const FlowScreen m0 = flow_project(self, place, flow_lerp(mid0, mid1, s0));
            const FlowScreen m1 = flow_project(self, place, flow_lerp(mid0, mid1, s1));
            gtk_snapshot_save(snapshot);
            if (flow_strip_map(snapshot, span, th, a, d, m0, m1)) {
                if (pass == 0) {
                    gtk_snapshot_append_scaled_texture(snapshot, texture, GSK_SCALING_FILTER_TRILINEAR,
                                                       &GRAPHENE_RECT_INIT((float)-lead, 0, (float)tw, (float)th));
                } else {
                    /* The face's diagonal in this strip's texture space. */
                    const GskColorStop stops[] = {{0, {1, 1, 1, FLOW_SHEEN}}, {0.35f, {1, 1, 1, FLOW_SHEEN * 0.35f}},
                                                  {0.6f, {1, 1, 1, 0}}, {1, {1, 1, 1, 0}}};
                    const float x0 = -(float)strips->x[i];
                    gtk_snapshot_append_linear_gradient(snapshot, &GRAPHENE_RECT_INIT(0, 0, (float)span, (float)th),
                        &GRAPHENE_POINT_INIT(x0, 0), &GRAPHENE_POINT_INIT(x0 + (float)total, (float)th), stops,
                        G_N_ELEMENTS(stops));
                }
            }
            gtk_snapshot_restore(snapshot);
        }
    gtk_snapshot_pop(snapshot);
}
/* One box: faces back to front, mirrored first when drawing the reflection. */
static void flow_box(OECoverFlow *self, GtkSnapshot *snapshot, FlowPlace place, FlowFaces *faces, double w, double h,
                     double depth, gboolean mirror, float light) {
    const double l = -w / 2, r = w / 2;
    const FlowPoint front[4] = {{l, -h, 0}, {r, -h, 0}, {r, 0, 0}, {l, 0, 0}};
    const FlowPoint left[4] = {{l, -h, depth}, {l, -h, 0}, {l, 0, 0}, {l, 0, depth}};
    const FlowPoint right[4] = {{r, -h, 0}, {r, -h, depth}, {r, 0, depth}, {r, 0, 0}};
    const FlowPoint top[4] = {{l, -h, depth}, {r, -h, depth}, {r, -h, 0}, {l, -h, 0}};
    flow_face(self, snapshot, place, left, mirror, &faces->left, light * FLOW_SPINE_LIT, FALSE);
    flow_face(self, snapshot, place, right, mirror, &faces->right, light * FLOW_SPINE_DARK, FALSE);
    if (!mirror) flow_face(self, snapshot, place, top, FALSE, &faces->top, light * FLOW_TOP_LIGHT, FALSE);
    flow_face(self, snapshot, place, front, mirror, &faces->front, light, !mirror);
}
/* The shadow a box casts where it stands: a soft dark ellipse under its footprint. */
static void flow_contact_shadow(OECoverFlow *self, GtkSnapshot *snapshot, FlowPlace place, double w, double depth) {
    const FlowScreen left = flow_project(self, place, (FlowPoint){-w / 2, 0, depth / 2});
    const FlowScreen right = flow_project(self, place, (FlowPoint){w / 2, 0, depth / 2});
    const double cx = (left.x + right.x) / 2, cy = (left.y + right.y) / 2;
    const double rx = fabs(right.x - left.x) * 0.62 + 6, ry = MAX(3.0, self->budget * 0.05 * left.scale);
    const GskColorStop stops[] = {{0, {0, 0, 0, 0.42f}}, {0.55f, {0, 0, 0, 0.16f}}, {1, {0, 0, 0, 0}}};
    gtk_snapshot_append_radial_gradient(snapshot, &GRAPHENE_RECT_INIT((float)(cx - rx), (float)(cy - ry),
                                        (float)(2 * rx), (float)(2 * ry)),
        &GRAPHENE_POINT_INIT((float)cx, (float)cy), (float)rx, (float)ry, 0, 1, stops, G_N_ELEMENTS(stops));
}

static void flow_stop_tick(OECoverFlow *self) {
    if (self->tick_id) gtk_widget_remove_tick_callback(GTK_WIDGET(self), self->tick_id);
    self->tick_id = 0;
}
static void flow_moved(OECoverFlow *self) {
    if (flow_sync_window(self)) gtk_widget_queue_allocate(GTK_WIDGET(self));
    else gtk_widget_queue_draw(GTK_WIDGET(self));
    flow_update_adjustment(self);
}
/* A critically damped spring toward the target: flicks carry, nothing overshoots. */
static gboolean flow_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer unused) {
    (void)unused;
    OECoverFlow *self = OE_COVER_FLOW(widget);
    const gint64 now = gdk_frame_clock_get_frame_time(clock);
    double dt = self->last_time ? (now - self->last_time) / 1e6 : 1.0 / 60;
    self->last_time = now;
    dt = CLAMP(dt, 0.001, 0.1);
    if (self->dragging) return G_SOURCE_CONTINUE;
    const double stiffness = 140, damping = 2 * sqrt(stiffness);
    /* Small steps keep the integration stable on slow frames. */
    for (double left = dt; left > 0; left -= 1.0 / 240) {
        const double h = MIN(left, 1.0 / 240);
        const double force = stiffness * (self->target - self->position) - damping * self->velocity;
        self->velocity += force * h;
        self->position += self->velocity * h;
    }
    if (fabs(self->target - self->position) < 0.002 && fabs(self->velocity) < 0.01) {
        self->position = self->target;
        self->velocity = 0;
        self->tick_id = 0;
        self->last_time = 0;
        flow_moved(self);
        return G_SOURCE_REMOVE;
    }
    flow_moved(self);
    return G_SOURCE_CONTINUE;
}
static void flow_animate(OECoverFlow *self) {
    if (!flow_animates(self)) {
        flow_stop_tick(self);
        self->position = self->target;
        self->velocity = 0;
        flow_moved(self);
        return;
    }
    if (!self->tick_id) {
        self->last_time = 0;
        self->tick_id = gtk_widget_add_tick_callback(GTK_WIDGET(self), flow_tick, NULL, NULL);
    }
}
/* Choose a cover: the selection follows, and the stage glides there. */
static void flow_go(OECoverFlow *self, gint64 position) {
    const guint count = flow_count(self);
    if (count == 0) return;
    position = CLAMP(position, 0, (gint64)count - 1);
    self->target = (guint)position;
    if (gtk_single_selection_get_selected(self->selection) != self->target) {
        g_signal_handler_block(self->selection, self->selected_handler);
        gtk_single_selection_set_selected(self->selection, self->target);
        g_signal_handler_unblock(self->selection, self->selected_handler);
    }
    flow_animate(self);
}
static void flow_selected_changed(GObject *selection, GParamSpec *property, gpointer data) {
    (void)selection; (void)property;
    OECoverFlow *self = data;
    const guint selected = gtk_single_selection_get_selected(self->selection);
    if (selected == GTK_INVALID_LIST_POSITION) return;
    self->target = selected;
    if (!gtk_widget_get_mapped(GTK_WIDGET(self))) {
        self->position = selected;
        self->velocity = 0;
        flow_moved(self);
    } else flow_animate(self);
}
static void flow_items_changed(GListModel *model, guint position, guint removed, guint added, gpointer data) {
    (void)model; (void)position; (void)removed; (void)added;
    OECoverFlow *self = data;
    const guint count = flow_count(self);
    flow_release_all(self);
    if (count == 0) {
        self->position = self->target = 0;
    } else {
        const guint selected = gtk_single_selection_get_selected(self->selection);
        self->target = selected != GTK_INVALID_LIST_POSITION ? selected : MIN(self->target, count - 1);
        self->position = CLAMP(self->position, 0, count - 1);
    }
    flow_moved(self);
    gtk_widget_queue_allocate(GTK_WIDGET(self));
}

static void flow_measure(GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                         int *minimum_baseline, int *natural_baseline) {
    OECoverFlow *self = OE_COVER_FLOW(widget);
    int caption_min = 0, caption_nat = 0;
    gtk_widget_measure(self->caption, orientation, -1, &caption_min, &caption_nat, NULL, NULL);
    (void)for_size;
    if (orientation == GTK_ORIENTATION_HORIZONTAL) {
        *minimum = 120;
        *natural = MAX(480, caption_nat);
    } else {
        /* Short windows shrink the boxes, never the window. */
        *minimum = 72 + caption_min;
        *natural = 420 + caption_nat;
    }
    *minimum_baseline = *natural_baseline = -1;
}
static void flow_size_allocate(GtkWidget *widget, int width, int height, int baseline) {
    OECoverFlow *self = OE_COVER_FLOW(widget);
    (void)baseline;
    int caption_height = 0;
    gtk_widget_measure(self->caption, GTK_ORIENTATION_VERTICAL, MAX(1, width - 48), NULL, &caption_height, NULL, NULL);
    /* The library bar floats over the island's foot; the stage stays above it. */
    const int foot = luma_ui_is_phone_width(widget) ? 92 : 76;
    const int room = MAX(40, height - FLOW_TOP - foot - caption_height - FLOW_CAPTION_GAP);
    const int fitted = (int)floor(room / (1 + FLOW_REFLECTION));
    const int wanted = (int)(self->size_request * 2.3);
    self->budget = MAX(40, MIN(MIN(wanted, fitted), (int)(width * 0.46)));
    /* Centre the stage and its caption in the free height. */
    const int content = (int)(self->budget * (1 + FLOW_REFLECTION)) + FLOW_CAPTION_GAP + caption_height;
    const int top = FLOW_TOP + MAX(0, (height - FLOW_TOP - foot - content) / 2);
    self->floor_y = top + self->budget;
    self->eye_y = self->floor_y - (int)(self->budget * FLOW_EYE);
    self->centre_x = width / 2;
    const int caption_y = self->floor_y + (int)(self->budget * FLOW_REFLECTION) + FLOW_CAPTION_GAP;
    gtk_widget_allocate(self->caption, MAX(1, width - 48), caption_height, -1,
        gsk_transform_translate(NULL, &GRAPHENE_POINT_INIT(24, caption_y)));
    /* Neighbours that fit across, up to a few each side. */
    const double perspective = FLOW_PERSPECTIVE * self->budget;
    const double scale = perspective / (perspective + FLOW_DEPTH * self->budget);
    const double reach = (width / 2.0) / scale - FLOW_GAP * self->budget;
    const int side = 1 + (int)ceil(MAX(0, reach) / (FLOW_STEP * self->budget));
    if (side != self->side) {
        self->side = CLAMP(side, 1, FLOW_MAX_SIDE);
        self->window_first = 1;
        self->window_last = 0;
    }
    flow_sync_window(self);
    flow_update_adjustment(self);
    const gboolean resized = self->art_budget != self->budget;
    self->art_budget = self->budget;
    GHashTableIter iter;
    gpointer key, value;
    g_hash_table_iter_init(&iter, self->slots);
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        if (resized) self->callbacks.resize_art(value, self->budget, self->data);
        int w = 0, h = 0;
        gtk_widget_measure(value, GTK_ORIENTATION_HORIZONTAL, -1, &w, NULL, NULL, NULL);
        gtk_widget_measure(value, GTK_ORIENTATION_VERTICAL, w, &h, NULL, NULL, NULL);
        gtk_widget_allocate(value, MAX(1, w), MAX(1, h), -1, NULL);
    }
}

typedef struct {
    GtkWidget *art;
    double offset;
} FlowDraw;
static int flow_draw_order(gconstpointer a, gconstpointer b) {
    const double left = fabs(((const FlowDraw *)a)->offset), right = fabs(((const FlowDraw *)b)->offset);
    return (left < right) - (left > right);
}
static GArray *flow_visible(OECoverFlow *self) {
    GArray *covers = g_array_new(FALSE, FALSE, sizeof(FlowDraw));
    GHashTableIter iter;
    gpointer key, value;
    g_hash_table_iter_init(&iter, self->slots);
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        FlowDraw draw = {value, (double)(GPOINTER_TO_UINT(key) - 1) - self->position};
        if (fabs(draw.offset) <= self->side + 0.5) g_array_append_val(covers, draw);
    }
    g_array_sort(covers, flow_draw_order); /* farthest first */
    return covers;
}
/* The depth of a cover's box, from its art: permille of its height (the app's table). */
static double flow_box_depth(GtkWidget *art, double height) {
    const int permille = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(art), "oe-box-depth"));
    return height * (permille > 0 ? permille : 140) / 1000.0;
}
static void flow_snapshot(GtkWidget *widget, GtkSnapshot *snapshot) {
    OECoverFlow *self = OE_COVER_FLOW(widget);
    const int width = gtk_widget_get_width(widget), height = gtk_widget_get_height(widget);
    gtk_snapshot_push_clip(snapshot, &GRAPHENE_RECT_INIT(0, 0, width, height));
    GArray *covers = flow_visible(self);
    for (guint i = 0; i < covers->len; i++) {
        FlowDraw *draw = &g_array_index(covers, FlowDraw, i);
        const int w = gtk_widget_get_width(draw->art), h = gtk_widget_get_height(draw->art);
        if (w <= 1 || h <= 1) continue;
        const FlowPlace place = flow_place(self, draw->offset);
        if (place.opacity <= 0.01) continue;
        FlowFaces *faces = flow_faces(self, draw->art, w, h);
        if (!faces) continue;
        const double depth = flow_box_depth(draw->art, h);
        const float light = (float)(1 - FLOW_SHADE * place.t);
        gtk_snapshot_push_opacity(snapshot, place.opacity);
        /* The reflection: the box mirrored under the floor, fading within a short way. */
        const FlowScreen floor = flow_project(self, place, (FlowPoint){0, 0, 0});
        const double fade = h * FLOW_REFLECTION * floor.scale;
        gtk_snapshot_push_mask(snapshot, GSK_MASK_MODE_ALPHA);
        const GskColorStop stops[] = {{0, {0, 0, 0, FLOW_REFLECTION_ALPHA}}, {1, {0, 0, 0, 0}}};
        gtk_snapshot_append_linear_gradient(snapshot,
            &GRAPHENE_RECT_INIT(0, (float)floor.y, (float)width, (float)MAX(1.0, fade)),
            &GRAPHENE_POINT_INIT(0, (float)floor.y), &GRAPHENE_POINT_INIT(0, (float)(floor.y + fade)),
            stops, G_N_ELEMENTS(stops));
        gtk_snapshot_pop(snapshot);
        flow_box(self, snapshot, place, faces, w, h, depth, TRUE, light);
        gtk_snapshot_pop(snapshot);
        flow_contact_shadow(self, snapshot, place, w, depth);
        flow_box(self, snapshot, place, faces, w, h, depth, FALSE, light);
        gtk_snapshot_pop(snapshot);
    }
    g_array_unref(covers);
    gtk_snapshot_pop(snapshot);
    gtk_widget_snapshot_child(widget, self->caption, snapshot);
}

/* The cover under a point, nearest first. */
static gint64 flow_hit(OECoverFlow *self, double x, double y) {
    GArray *covers = flow_visible(self);
    gint64 hit = -1;
    for (guint i = covers->len; i-- > 0 && hit < 0;) {
        FlowDraw *draw = &g_array_index(covers, FlowDraw, i);
        graphene_rect_t rect = flow_bounds(self, flow_place(self, draw->offset),
            gtk_widget_get_width(draw->art), gtk_widget_get_height(draw->art));
        if (graphene_rect_contains_point(&rect, &GRAPHENE_POINT_INIT((float)x, (float)y)))
            hit = (gint64)llround(draw->offset + self->position);
    }
    g_array_unref(covers);
    return hit;
}
static double flow_pixels_per_cover(OECoverFlow *self) {
    return MAX(24.0, self->budget * 0.42);
}
static void flow_drag_begin(GtkGestureDrag *gesture, double x, double y, gpointer data) {
    (void)gesture; (void)x; (void)y;
    OECoverFlow *self = data;
    self->dragging = TRUE;
    self->moved = FALSE;
    self->drag_start = self->position;
    self->drag_last_x = 0;
    self->drag_velocity = 0;
    self->drag_time = g_get_monotonic_time();
    self->velocity = 0;
}
static void flow_drag_update(GtkGestureDrag *gesture, double dx, double dy, gpointer data) {
    (void)dy;
    OECoverFlow *self = data;
    if (!self->moved && fabs(dx) < 6) return;
    if (!self->moved) gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
    self->moved = TRUE;
    const gint64 now = g_get_monotonic_time();
    const double dt = MAX(1, now - self->drag_time) / 1e6;
    const double instant = -(dx - self->drag_last_x) / flow_pixels_per_cover(self) / dt;
    self->drag_velocity = self->drag_velocity * 0.6 + instant * 0.4;
    self->drag_last_x = dx;
    self->drag_time = now;
    const double count = flow_count(self);
    self->position = CLAMP(self->drag_start - dx / flow_pixels_per_cover(self), -0.35, MAX(0, count - 1) + 0.35);
    flow_moved(self);
}
static void flow_drag_end(GtkGestureDrag *gesture, double dx, double dy, gpointer data) {
    (void)gesture; (void)dx; (void)dy;
    OECoverFlow *self = data;
    self->dragging = FALSE;
    if (!self->moved) return;
    /* A flick carries on in proportion to its speed. */
    if (g_get_monotonic_time() - self->drag_time > 80000) self->drag_velocity = 0;
    self->velocity = CLAMP(self->drag_velocity, -40, 40);
    flow_go(self, (gint64)llround(self->position + self->velocity * 0.22));
}
static void flow_click_released(GtkGestureClick *gesture, int presses, double x, double y, gpointer data) {
    OECoverFlow *self = data;
    if (self->moved) return;
    gtk_widget_grab_focus(GTK_WIDGET(self));
    const gint64 hit = flow_hit(self, x, y);
    if (hit < 0) return;
    const guint button = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture));
    if (button == GDK_BUTTON_SECONDARY) {
        flow_go(self, hit);
        if (self->callbacks.context) self->callbacks.context((guint)hit, GTK_WIDGET(self), x, y, self->data);
        return;
    }
    if ((guint)hit != self->target) flow_go(self, hit);
    else if ((presses >= 2 || self->single_tap) && self->callbacks.activate) self->callbacks.activate(self->target, self->data);
}
static void flow_long_pressed(GtkGestureLongPress *gesture, double x, double y, gpointer data) {
    (void)gesture;
    OECoverFlow *self = data;
    const gint64 hit = flow_hit(self, x, y);
    if (hit < 0) return;
    flow_go(self, hit);
    if (self->callbacks.context) self->callbacks.context((guint)hit, GTK_WIDGET(self), x, y, self->data);
}
/* Wheel notches step one cover; touchpads move the stage directly, then settle. */
static gboolean flow_scroll(GtkEventControllerScroll *controller, double dx, double dy, gpointer data) {
    OECoverFlow *self = data;
    const double delta = fabs(dx) > fabs(dy) ? dx : dy;
    if (gtk_event_controller_scroll_get_unit(controller) == GDK_SCROLL_UNIT_WHEEL) {
        self->scroll_total += delta;
        const double steps = trunc(self->scroll_total);
        if (steps != 0) {
            self->scroll_total -= steps;
            flow_go(self, (gint64)self->target + (gint64)steps);
        }
        return TRUE;
    }
    flow_stop_tick(self);
    self->scroll_smooth = TRUE;
    const double count = flow_count(self);
    self->position = CLAMP(self->position + delta / flow_pixels_per_cover(self), -0.35, MAX(0, count - 1) + 0.35);
    self->velocity = 0;
    flow_moved(self);
    return TRUE;
}
static void flow_scroll_end(GtkEventControllerScroll *controller, gpointer data) {
    (void)controller;
    OECoverFlow *self = data;
    if (!self->scroll_smooth) return;
    self->scroll_smooth = FALSE;
    flow_go(self, (gint64)llround(self->position));
}
static void flow_decelerate(GtkEventControllerScroll *controller, double vx, double vy, gpointer data) {
    (void)controller;
    OECoverFlow *self = data;
    const double v = (fabs(vx) > fabs(vy) ? vx : vy) / flow_pixels_per_cover(self);
    self->velocity = CLAMP(v, -40, 40);
    flow_go(self, (gint64)llround(self->position + self->velocity * 0.22));
}
static gboolean flow_key(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType modifiers, gpointer data) {
    (void)controller; (void)code;
    OECoverFlow *self = data;
    if (modifiers & (GDK_CONTROL_MASK | GDK_ALT_MASK)) return FALSE;
    const guint count = flow_count(self);
    if (count == 0) return FALSE;
    switch (key) {
    case GDK_KEY_Left: case GDK_KEY_KP_Left: flow_go(self, (gint64)self->target - 1); return TRUE;
    case GDK_KEY_Right: case GDK_KEY_KP_Right: flow_go(self, (gint64)self->target + 1); return TRUE;
    case GDK_KEY_Page_Up: case GDK_KEY_KP_Page_Up: flow_go(self, (gint64)self->target - 5); return TRUE;
    case GDK_KEY_Page_Down: case GDK_KEY_KP_Page_Down: flow_go(self, (gint64)self->target + 5); return TRUE;
    case GDK_KEY_Home: case GDK_KEY_KP_Home: flow_go(self, 0); return TRUE;
    case GDK_KEY_End: case GDK_KEY_KP_End: flow_go(self, count - 1); return TRUE;
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: case GDK_KEY_ISO_Enter: case GDK_KEY_space:
        if (self->callbacks.activate) self->callbacks.activate(self->target, self->data);
        return TRUE;
    default: return FALSE;
    }
}
/* Arrow focus (keyboard and controllers): sideways moves through the covers,
 * up and down leave the stage. */
static gboolean flow_focus(GtkWidget *widget, GtkDirectionType direction) {
    OECoverFlow *self = OE_COVER_FLOW(widget);
    const guint count = flow_count(self);
    if (!gtk_widget_has_focus(widget)) {
        if (count == 0) return FALSE;
        gtk_widget_grab_focus(widget);
        return TRUE;
    }
    if (direction == GTK_DIR_LEFT && self->target > 0) { flow_go(self, (gint64)self->target - 1); return TRUE; }
    if (direction == GTK_DIR_RIGHT && self->target + 1 < count) { flow_go(self, (gint64)self->target + 1); return TRUE; }
    return FALSE;
}

static void flow_dispose(GObject *object) {
    OECoverFlow *self = OE_COVER_FLOW(object);
    flow_stop_tick(self);
    if (self->selection) {
        g_clear_signal_handler(&self->selected_handler, self->selection);
        g_clear_signal_handler(&self->items_handler, self->selection);
        g_clear_object(&self->selection);
    }
    if (self->slots) {
        GHashTableIter iter;
        gpointer key, value;
        g_hash_table_iter_init(&iter, self->slots);
        while (g_hash_table_iter_next(&iter, &key, &value)) gtk_widget_unparent(value);
        g_clear_pointer(&self->slots, g_hash_table_unref);
    }
    if (self->spare) {
        for (guint i = 0; i < self->spare->len; i++) gtk_widget_unparent(g_ptr_array_index(self->spare, i));
        g_clear_pointer(&self->spare, g_ptr_array_unref);
    }
    g_clear_pointer(&self->caption, gtk_widget_unparent);
    g_clear_object(&self->adjustment);
    G_OBJECT_CLASS(oe_cover_flow_parent_class)->dispose(object);
}
static void flow_unmap(GtkWidget *widget) {
    OECoverFlow *self = OE_COVER_FLOW(widget);
    flow_stop_tick(self);
    self->position = self->target;
    self->velocity = 0;
    GTK_WIDGET_CLASS(oe_cover_flow_parent_class)->unmap(widget);
}
static void oe_cover_flow_class_init(OECoverFlowClass *klass) {
    GObjectClass *object_class = G_OBJECT_CLASS(klass);
    GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);
    object_class->dispose = flow_dispose;
    widget_class->measure = flow_measure;
    widget_class->size_allocate = flow_size_allocate;
    widget_class->snapshot = flow_snapshot;
    widget_class->focus = flow_focus;
    widget_class->unmap = flow_unmap;
    gtk_widget_class_set_css_name(widget_class, "coverflow");
    gtk_widget_class_set_accessible_role(widget_class, GTK_ACCESSIBLE_ROLE_LIST);
}
static void oe_cover_flow_init(OECoverFlow *self) {
    GtkWidget *widget = GTK_WIDGET(self);
    gtk_widget_add_css_class(widget, "cover-flow");
    gtk_widget_set_focusable(widget, TRUE);
    gtk_widget_set_hexpand(widget, TRUE);
    gtk_widget_set_vexpand(widget, TRUE);
    gtk_widget_set_overflow(widget, GTK_OVERFLOW_HIDDEN);
    self->slots = g_hash_table_new(NULL, NULL);
    self->spare = g_ptr_array_new();
    self->adjustment = g_object_ref_sink(gtk_adjustment_new(0, 0, 0, 1, 0, 0));
    self->size_request = 132;
    self->budget = 264;
    self->side = 4;
    self->window_first = 1;
    self->caption = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_add_css_class(self->caption, "cover-flow-caption");
    self->title = gtk_label_new(NULL);
    self->detail = gtk_label_new(NULL);
    luma_ui_apply_type(self->title, "title-2");
    luma_ui_apply_type_full(self->detail, "body", TRUE);
    for (GtkWidget *label = self->title; label; label = label == self->title ? self->detail : NULL) {
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(label), 1);
        gtk_label_set_justify(GTK_LABEL(label), GTK_JUSTIFY_CENTER);
        gtk_widget_set_hexpand(label, TRUE);
        gtk_box_append(GTK_BOX(self->caption), label);
    }
    gtk_widget_set_parent(self->caption, widget);

    GtkGesture *drag = gtk_gesture_drag_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag), GDK_BUTTON_PRIMARY);
    g_signal_connect(drag, "drag-begin", G_CALLBACK(flow_drag_begin), self);
    g_signal_connect(drag, "drag-update", G_CALLBACK(flow_drag_update), self);
    g_signal_connect(drag, "drag-end", G_CALLBACK(flow_drag_end), self);
    gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(drag));
    GtkGesture *click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), 0);
    g_signal_connect(click, "released", G_CALLBACK(flow_click_released), self);
    gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(click));
    GtkGesture *press = gtk_gesture_long_press_new();
    gtk_gesture_single_set_touch_only(GTK_GESTURE_SINGLE(press), TRUE);
    g_signal_connect(press, "pressed", G_CALLBACK(flow_long_pressed), self);
    gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(press));
    GtkEventController *scroll = gtk_event_controller_scroll_new(
        GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES | GTK_EVENT_CONTROLLER_SCROLL_KINETIC);
    g_signal_connect(scroll, "scroll", G_CALLBACK(flow_scroll), self);
    g_signal_connect(scroll, "scroll-end", G_CALLBACK(flow_scroll_end), self);
    g_signal_connect(scroll, "decelerate", G_CALLBACK(flow_decelerate), self);
    gtk_widget_add_controller(widget, scroll);
    GtkEventController *keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", G_CALLBACK(flow_key), self);
    gtk_widget_add_controller(widget, keys);
}

GtkWidget *oe_cover_flow_new(GtkSingleSelection *selection, const OECoverFlowCallbacks *callbacks, gpointer data) {
    g_return_val_if_fail(GTK_IS_SINGLE_SELECTION(selection) && callbacks && callbacks->create_art &&
        callbacks->bind_art && callbacks->resize_art, NULL);
    OECoverFlow *self = g_object_new(OE_TYPE_COVER_FLOW, NULL);
    self->selection = g_object_ref(selection);
    self->callbacks = *callbacks;
    self->data = data;
    self->selected_handler = g_signal_connect(selection, "notify::selected", G_CALLBACK(flow_selected_changed), self);
    self->items_handler = g_signal_connect(selection, "items-changed", G_CALLBACK(flow_items_changed), self);
    const guint selected = gtk_single_selection_get_selected(selection);
    self->target = selected != GTK_INVALID_LIST_POSITION ? selected : 0;
    self->position = self->target;
    return GTK_WIDGET(self);
}
void oe_cover_flow_set_size(OECoverFlow *self, int grid_budget) {
    g_return_if_fail(OE_IS_COVER_FLOW(self));
    if (grid_budget == self->size_request) return;
    self->size_request = grid_budget;
    gtk_widget_queue_allocate(GTK_WIDGET(self));
}
void oe_cover_flow_set_single_tap(OECoverFlow *self, gboolean single_tap) {self->single_tap = single_tap;}
void oe_cover_flow_set_caption(OECoverFlow *self, const char *title, const char *detail) {
    g_return_if_fail(OE_IS_COVER_FLOW(self));
    gtk_label_set_text(GTK_LABEL(self->title), title ? title : "");
    gtk_label_set_text(GTK_LABEL(self->detail), detail ? detail : "");
    gtk_widget_set_visible(self->detail, detail && detail[0]);
}
void oe_cover_flow_refresh(OECoverFlow *self) {
    g_return_if_fail(OE_IS_COVER_FLOW(self));
    flow_release_all(self);
    flow_moved(self);
    gtk_widget_queue_allocate(GTK_WIDGET(self));
}
GtkAdjustment *oe_cover_flow_get_adjustment(OECoverFlow *self) {
    g_return_val_if_fail(OE_IS_COVER_FLOW(self), NULL);
    return self->adjustment;
}
void oe_cover_flow_get_focus_size(GtkWidget *flow, int *width, int *height) {
    g_return_if_fail(OE_IS_COVER_FLOW(flow));
    OECoverFlow *self = OE_COVER_FLOW(flow);
    GtkWidget *art = flow_art_at(self, self->target);
    *width = art ? gtk_widget_get_width(art) : 0;
    *height = art ? gtk_widget_get_height(art) : 0;
}
int oe_cover_flow_get_budget(GtkWidget *flow) {
    g_return_val_if_fail(OE_IS_COVER_FLOW(flow), 0);
    return OE_COVER_FLOW(flow)->budget;
}
double oe_cover_flow_get_position(GtkWidget *flow) {
    g_return_val_if_fail(OE_IS_COVER_FLOW(flow), 0);
    return OE_COVER_FLOW(flow)->position;
}
