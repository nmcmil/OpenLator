// SPDX-License-Identifier: BSD-3-Clause
#define _GNU_SOURCE
#include "openemu_skin_view.h"
#include <adwaita.h>
#include <luma-ui.h>
#include <math.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---------- The copied skin (shared with render jobs) ---------- */
typedef struct Layout {
    double width, height;
    OELinuxUISkinLcd *lcds;
    size_t lcd_count;
    OELinuxUISkinHit *hits;
    size_t hit_count;
    OELinuxUISkinPrint *prints;
    size_t print_count;
    uint32_t shell;
} Layout;
typedef struct SkinCopy {
    gint refs;
    char *identifier, *font;
    Layout layouts[2];
    int lcd_dots;
    double dead_zone, diagonal;
    double model_size, model_tracking, model_gap, model_rise, model_alpha, led_diameter;
    uint32_t model_weight;
    void *renderer;
    OELinuxUISkinRenderCallback render;
    OELinuxUISkinReleaseCallback release;
    OELinuxUISkinDestroyCallback destroy;
} SkinCopy;

static void copy_layout(Layout *to, const OELinuxUISkinLayout *from) {
    to->width = from->width > 0 ? from->width : 390;
    to->height = from->height > 0 ? from->height : 844;
    to->shell = from->shell_color;
    to->lcd_count = from->lcds ? from->lcd_count : 0;
    to->lcds = g_new0(OELinuxUISkinLcd, MAX(to->lcd_count, 1));
    if (to->lcd_count) memcpy(to->lcds, from->lcds, sizeof(*to->lcds) * to->lcd_count);
    to->hit_count = from->hits ? from->hit_count : 0;
    to->hits = g_new0(OELinuxUISkinHit, MAX(to->hit_count, 1));
    for (size_t i = 0; i < to->hit_count; i++) {
        to->hits[i] = from->hits[i];
        to->hits[i].identifier = g_strdup(from->hits[i].identifier);
        to->hits[i].control = g_strdup(from->hits[i].control);
        to->hits[i].up = g_strdup(from->hits[i].up);
        to->hits[i].down = g_strdup(from->hits[i].down);
        to->hits[i].left = g_strdup(from->hits[i].left);
        to->hits[i].right = g_strdup(from->hits[i].right);
    }
    to->print_count = from->prints ? from->print_count : 0;
    to->prints = g_new0(OELinuxUISkinPrint, MAX(to->print_count, 1));
    for (size_t i = 0; i < to->print_count; i++) {
        to->prints[i] = from->prints[i];
        to->prints[i].text = g_strdup(from->prints[i].text);
        to->prints[i].detail = g_strdup(from->prints[i].detail);
    }
}
static void free_layout(Layout *layout) {
    for (size_t i = 0; i < layout->hit_count; i++) {
        OELinuxUISkinHit *h = &layout->hits[i];
        g_free((char *)h->identifier); g_free((char *)h->control); g_free((char *)h->up);
        g_free((char *)h->down); g_free((char *)h->left); g_free((char *)h->right);
    }
    for (size_t i = 0; i < layout->print_count; i++) {
        g_free((char *)layout->prints[i].text); g_free((char *)layout->prints[i].detail);
    }
    g_free(layout->lcds); g_free(layout->hits); g_free(layout->prints);
}
static SkinCopy *skin_copy(const OELinuxUISkin *skin) {
    SkinCopy *copy = g_new0(SkinCopy, 1);
    copy->refs = 1;
    copy->identifier = g_strdup(skin->identifier);
    copy->font = g_strdup(skin->font != NULL && skin->font[0] ? skin->font : "Figtree");
    copy_layout(&copy->layouts[0], &skin->portrait);
    copy_layout(&copy->layouts[1], &skin->landscape);
    copy->lcd_dots = skin->lcd_dots;
    copy->dead_zone = skin->dead_zone > 0 ? skin->dead_zone : .22;
    copy->diagonal = skin->diagonal > 0 ? skin->diagonal : 2.2;
    copy->model_size = skin->model_size; copy->model_weight = skin->model_weight;
    copy->model_tracking = skin->model_tracking; copy->model_gap = skin->model_gap;
    copy->model_rise = skin->model_rise; copy->model_alpha = skin->model_alpha;
    copy->led_diameter = skin->led_diameter > 0 ? skin->led_diameter : 7;
    copy->renderer = skin->renderer; copy->render = skin->render;
    copy->release = skin->release; copy->destroy = skin->destroy;
    return copy;
}
static SkinCopy *skin_ref(SkinCopy *skin) {g_atomic_int_inc(&skin->refs); return skin;}
static void skin_unref(SkinCopy *skin) {
    if (skin == NULL || !g_atomic_int_dec_and_test(&skin->refs)) return;
    if (skin->destroy != NULL) skin->destroy(skin->renderer);
    free_layout(&skin->layouts[0]); free_layout(&skin->layouts[1]);
    g_free(skin->identifier); g_free(skin->font); g_free(skin);
}

/* ---------- Renders ---------- */
typedef struct Patch {char *part; uint32_t state; GdkTexture *texture; int x, y, w, h;} Patch;
typedef struct Render {
    SkinCopy *skin;
    int landscape, width, height;
    double scale, milliseconds;
    int pressed;                  /* a job: also render the pressed states */
    gboolean complete;            /* a result: the pressed states are in */
    GdkTexture *base;
    GPtrArray *patches;
} Render;
static void patch_free(gpointer data) {Patch *p = data; g_free(p->part); g_clear_object(&p->texture); g_free(p);}
static void render_free(Render *render) {
    if (render == NULL) return;
    g_clear_object(&render->base);
    if (render->patches) g_ptr_array_unref(render->patches);
    skin_unref(render->skin);
    g_free(render);
}
/* Runs on the render worker: the renderer's straight RGBA becomes premultiplied
 * BGRA, the format every GSK renderer takes as it is (Cairo's own; GL and Vulkan
 * swizzle it on upload). In straight RGBA a software renderer converted the whole
 * skin again on every frame that redrew any part of it. */
static GdkTexture *texture_from(const OELinuxUISkinImage *image) {
    if (image->pixels == NULL || image->width == 0 || image->height == 0) return NULL;
    const gsize count = (gsize)image->width * image->height;
    guint8 *pixels = g_malloc(count * 4);
    const guint8 *in = image->pixels;
    for (gsize i = 0; i < count; i++, in += 4) {
        guint8 *out = pixels + i * 4;
        const guint a = in[3];
        if (a == 255) {out[0] = in[2]; out[1] = in[1]; out[2] = in[0]; out[3] = 255;}
        else {
            out[0] = (guint8)((in[2] * a + 127) / 255); out[1] = (guint8)((in[1] * a + 127) / 255);
            out[2] = (guint8)((in[0] * a + 127) / 255); out[3] = (guint8)a;
        }
    }
    GBytes *bytes = g_bytes_new_take(pixels, count * 4);
    GdkTexture *texture = gdk_memory_texture_new((int)image->width, (int)image->height, GDK_MEMORY_B8G8R8A8_PREMULTIPLIED, bytes, (gsize)image->width * 4);
    g_bytes_unref(bytes);
    return texture;
}
static void render_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancellable) {
    (void)source; (void)cancellable;
    Render *job = data;
    OELinuxUISkinRendering rendering = {0};
    if (job->skin->render == NULL ||
        !job->skin->render(job->skin->renderer, job->landscape, (uint32_t)job->width, (uint32_t)job->height, job->scale, job->pressed, &rendering)) {
        g_task_return_pointer(task, NULL, NULL);
        return;
    }
    Render *render = g_new0(Render, 1);
    render->skin = skin_ref(job->skin);
    render->landscape = job->landscape; render->width = job->width; render->height = job->height;
    render->scale = job->scale; render->milliseconds = rendering.milliseconds;
    render->patches = g_ptr_array_new_with_free_func(patch_free);
    for (size_t i = 0; i < rendering.count; i++) {
        const OELinuxUISkinImage *image = &rendering.images[i];
        if (image->part == NULL) {
            if (render->base == NULL) render->base = texture_from(image);
            continue;
        }
        Patch *patch = g_new0(Patch, 1);
        patch->part = g_strdup(image->part); patch->state = image->state;
        patch->texture = texture_from(image);
        patch->x = image->x; patch->y = image->y; patch->w = (int)image->width; patch->h = (int)image->height;
        if (patch->texture) g_ptr_array_add(render->patches, patch); else patch_free(patch);
    }
    if (job->skin->release != NULL) job->skin->release(job->skin->renderer, &rendering);
    render->complete = job->pressed || render->patches->len > 0;
    if (render->base == NULL) {render_free(render); render = NULL;}
    g_task_return_pointer(task, render, (GDestroyNotify)render_free);
}

/* ---------- The view ---------- */
typedef struct Finger {int hit; int dx, dy; gboolean editing; double start_x, start_y, hit_x, hit_y, x, y;} Finger;
struct _OESkinView {
    GtkWidget parent_instance;
    SkinCopy *skin;
    uint64_t generation;
    Render *shown, *spare;        /* the shown render and the other orientation's */
    Render *wanted;               /* the key of the newest request (no textures) */
    unsigned renders;
    GdkTexture *frame;
    GHashTable *fingers;          /* sequence -> Finger */
    GHashTable *held;             /* control -> count */
    int *pressed;                 /* per hit of the shown layout: 0 up, 1 down, 2..10 a direction code+1 */
    size_t pressed_count;
    int pressed_landscape;
    OESkinViewCallbacks callbacks;
    double progress;
    AdwAnimation *animation;
    graphene_rect_t source;
    GdkTexture *cover;
    GCallback done;
    gpointer done_data;
    gboolean editing;
    char *selected;
    double *guides;
    int *guide_vertical;
    size_t guide_count;
    gboolean outline;
    double outline_x, outline_y, outline_w, outline_h, outline_r;
    gboolean outline_round;
    int orientation;
    gboolean debug_touch;         /* OPENLATOR_DEBUG_TOUCH=1: hit areas, touch points, a log line per event */
    gboolean debug_overlay;       /* ...unless it is "log": the log alone, drawing exactly as without it */
    double debug_x[10], debug_y[10];
    int debug_count;
    unsigned touch_events;
    double event_delay_ms;        /* this event's delay, for the log */
    double event_delay_max;       /* the longest seen */
    GtkEventController *claimer;  /* weak: owned by the widget */
    GdkFrameClock *clock;         /* OPENLATOR_DEBUG_TOUCH: frames that hold input back */
    /* The screens' glass (dot grid, inset shadows, glare), rendered once per size:
     * redrawn as nodes on every game frame it cost a software renderer ~10 ms. */
    GdkTexture *glass[4];
    float glass_w[4], glass_h[4], glass_k[4], glass_s[4];
    gint64 paused_at;
};
G_DEFINE_FINAL_TYPE(OESkinView, oe_skin_view, GTK_TYPE_WIDGET)

static const Layout *current_layout(OESkinView *view, int *landscape_out) {
    if (view->skin == NULL) return NULL;
    int w = gtk_widget_get_width(GTK_WIDGET(view)), h = gtk_widget_get_height(GTK_WIDGET(view));
    int landscape = view->orientation >= 0 ? view->orientation : w > h ? 1 : 0;
    if (landscape_out) *landscape_out = landscape;
    return &view->skin->layouts[landscape];
}
static double device_scale(OESkinView *view) {
    GtkNative *native = gtk_widget_get_native(GTK_WIDGET(view));
    GdkSurface *surface = native ? gtk_native_get_surface(native) : NULL;
    double scale = surface ? gdk_surface_get_scale(surface) : gtk_widget_get_scale_factor(GTK_WIDGET(view));
    return scale > 0 ? scale : 1;
}
/* Same fit as the renderer: uniform scale of the design frame, centred. */
static void fit(OESkinView *view, const Layout *layout, double *s, double *ox, double *oy) {
    double scale = device_scale(view);
    double pw = round(gtk_widget_get_width(GTK_WIDGET(view)) * scale), ph = round(gtk_widget_get_height(GTK_WIDGET(view)) * scale);
    double lw = pw / scale, lh = ph / scale;
    *s = MIN(lw / layout->width, lh / layout->height);
    *ox = (lw - layout->width * *s) / 2;
    *oy = (lh - layout->height * *s) / 2;
}
void oe_skin_view_to_design(OESkinView *view, double x, double y, double *dx, double *dy) {
    const Layout *layout = current_layout(view, NULL);
    if (layout == NULL) {*dx = x; *dy = y; return;}
    double s, ox, oy; fit(view, layout, &s, &ox, &oy);
    *dx = (x - ox) / s; *dy = (y - oy) / s;
}
gboolean oe_skin_view_part_centre(OESkinView *view, const char *part, double *x, double *y) {
    const Layout *layout = current_layout(view, NULL);
    for (size_t i = 0; layout && i < layout->hit_count; i++) {
        if (g_strcmp0(layout->hits[i].identifier, part) == 0) {*x = layout->hits[i].x; *y = layout->hits[i].y; return TRUE;}
    }
    return FALSE;
}
void oe_skin_view_from_design(OESkinView *view, double x, double y, double *wx, double *wy) {
    const Layout *layout = current_layout(view, NULL);
    if (layout == NULL) {*wx = x; *wy = y; return;}
    double s, ox, oy; fit(view, layout, &s, &ox, &oy);
    *wx = ox + x * s; *wy = oy + y * s;
}

/* OPENLATOR_DEBUG_TOUCH: one line per touch event, written only when stderr
 * can take it at once (a slow journal never stalls input). */
static void debug_write(const char *line, size_t length) {
    struct pollfd ready = {STDERR_FILENO, POLLOUT, 0};
    if (poll(&ready, 1, 0) != 1 || !(ready.revents & POLLOUT)) return;
    struct stat info;
    if (fstat(STDERR_FILENO, &info) == 0 && S_ISSOCK(info.st_mode)) (void)send(STDERR_FILENO, line, length, MSG_DONTWAIT | MSG_NOSIGNAL);
    else (void)!write(STDERR_FILENO, line, length);
}
static void debug_log(OESkinView *view, uintptr_t sequence, int phase, double x, double y, const OELinuxUISkinHit *hit, int dx, int dy) {
    if (!view->debug_touch) return;
    static const char *const phases[] = {"begin", "update", "end", "cancel"};
    char controls[160] = "";
    if (hit != NULL && hit->kind == 2 && hit->gate <= 0)
        g_snprintf(controls, sizeof(controls), "%s%s%s%s%s%s%s", dx < 0 ? hit->left : "", dx < 0 ? " " : "", dx > 0 ? hit->right : "", dx > 0 ? " " : "",
                   dy < 0 ? hit->up : "", dy < 0 ? " " : "", dy > 0 ? hit->down : "");
    else if (hit != NULL && hit->kind == 2) g_snprintf(controls, sizeof(controls), "stick");
    else if (hit != NULL && hit->control != NULL) g_strlcpy(controls, hit->control, sizeof(controls));
    char line[320];
    int n = g_snprintf(line, sizeof(line), "openlator touch: seq=%" G_GUINTPTR_FORMAT " %s x=%.1f y=%.1f part=%s core=%s delay=%.1fms\n", sequence,
                       phases[CLAMP(phase, 0, 3)], x, y, hit ? hit->identifier : "-", controls[0] ? g_strstrip(controls) : "-", view->event_delay_ms);
    if (n > 0) debug_write(line, MIN((size_t)n, sizeof(line) - 1));
}
static void debug_point(OESkinView *view, double x, double y) {
    if (!view->debug_overlay) return;
    if (view->debug_count == G_N_ELEMENTS(view->debug_x)) {
        memmove(view->debug_x, view->debug_x + 1, sizeof(double) * 9); memmove(view->debug_y, view->debug_y + 1, sizeof(double) * 9);
        view->debug_count--;
    }
    view->debug_x[view->debug_count] = x; view->debug_y[view->debug_count] = y; view->debug_count++;
    gtk_widget_queue_draw(GTK_WIDGET(view));
}
static void control(OESkinView *view, const char *name, gboolean on) {
    if (name == NULL || name[0] == '\0') return;
    int count = GPOINTER_TO_INT(g_hash_table_lookup(view->held, name));
    int next = MAX(0, count + (on ? 1 : -1));
    if (next == 0) g_hash_table_remove(view->held, name);
    else g_hash_table_insert(view->held, g_strdup(name), GINT_TO_POINTER(next));
    if ((count == 0) != (next == 0) && view->callbacks.input != NULL)
        view->callbacks.input(view->callbacks.context, view->generation, name, next > 0);
}
static void pad_controls(OESkinView *view, const OELinuxUISkinHit *hit, int dx, int dy, gboolean on) {
    if (dx < 0) control(view, hit->left, on);
    if (dx > 0) control(view, hit->right, on);
    if (dy < 0) control(view, hit->up, on);
    if (dy > 0) control(view, hit->down, on);
}
/* An analog stick: the position inside the gate, clamped to the unit circle. */
static void stick_report(OESkinView *view, const OELinuxUISkinHit *hit, double x, double y, gboolean active) {
    if (view->callbacks.stick == NULL) return;
    double nx = 0, ny = 0;
    if (active) {
        nx = (x - hit->x) / hit->gate; ny = (y - hit->y) / hit->gate;
        double r = hypot(nx, ny);
        if (r > 1) {nx /= r; ny /= r;}
    }
    view->callbacks.stick(view->callbacks.context, view->generation, hit->identifier, nx, ny, active);
}
static void sync_pressed(OESkinView *view) {
    int landscape = 0;
    const Layout *layout = current_layout(view, &landscape);
    size_t count = layout ? layout->hit_count : 0;
    if (view->pressed_count != count || view->pressed_landscape != landscape) {
        g_free(view->pressed);
        view->pressed = g_new0(int, MAX(count, 1));
        view->pressed_count = count;
        view->pressed_landscape = landscape;
    }
    memset(view->pressed, 0, sizeof(int) * MAX(count, 1));
    GHashTableIter iter; gpointer key, value;
    g_hash_table_iter_init(&iter, view->fingers);
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        Finger *f = value;
        if (f->editing || f->hit < 0 || (size_t)f->hit >= count) continue;
        if (layout->hits[f->hit].kind == 2) {
            if (f->dx || f->dy) view->pressed[f->hit] = 2 + (f->dx + 1) * 3 + (f->dy + 1);
        } else view->pressed[f->hit] = 1;
    }
    gtk_widget_queue_draw(GTK_WIDGET(view));
}
void oe_skin_view_reset_input(OESkinView *view) {
    const Layout *layout = current_layout(view, NULL);
    GHashTableIter iter; gpointer key, value;
    g_hash_table_iter_init(&iter, view->fingers);
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        Finger *f = value;
        if (layout && !f->editing && f->hit >= 0 && (size_t)f->hit < layout->hit_count) {
            const OELinuxUISkinHit *hit = &layout->hits[f->hit];
            if (hit->kind == 2 && hit->gate > 0) stick_report(view, hit, hit->x, hit->y, FALSE);
            else if (hit->kind == 2) pad_controls(view, hit, f->dx, f->dy, FALSE);
            else control(view, hit->control, FALSE);
        }
    }
    g_hash_table_remove_all(view->fingers);
    /* Anything still held (a layout change mid-press) is released too. */
    GList *names = g_hash_table_get_keys(view->held);
    for (GList *l = names; l; l = l->next) {
        if (view->callbacks.input) view->callbacks.input(view->callbacks.context, view->generation, l->data, FALSE);
    }
    g_list_free(names);
    g_hash_table_remove_all(view->held);
    sync_pressed(view);
}

static double sd_box(double px, double py, double hw, double hh, double r) {
    double qx = fabs(px) - hw + r, qy = fabs(py) - hh + r;
    return hypot(MAX(qx, 0), MAX(qy, 0)) + MIN(MAX(qx, qy), 0) - r;
}
static gboolean inside(const OELinuxUISkinHit *hit, double x, double y) {
    double a = -hit->rotation * G_PI / 180, qx = x - hit->x, qy = y - hit->y;
    double px = qx * cos(a) - qy * sin(a), py = qx * sin(a) + qy * cos(a);
    double hw = hit->width / 2, hh = hit->height / 2;
    if (hit->kind == 0 || hit->kind == 2) return (px * px) / (hw * hw) + (py * py) / (hh * hh) <= 1;
    return sd_box(px, py, hw, hh, MIN(hit->radius, MIN(hw, hh))) <= 0;
}
static int hit_at(const Layout *layout, double x, double y, gboolean editing) {
    for (size_t i = layout->hit_count; i-- > 0;) {
        if (!editing && layout->hits[i].kind > 2) continue;
        if (inside(&layout->hits[i], x, y)) return (int)i;
    }
    return -1;
}
static void pad_direction(const SkinCopy *skin, const OELinuxUISkinHit *hit, double x, double y, int *dx, int *dy) {
    double nx = (x - hit->x) / (hit->width / 2), ny = (y - hit->y) / (hit->height / 2), dz = skin->dead_zone;
    *dx = nx < -dz ? -1 : nx > dz ? 1 : 0;
    *dy = ny < -dz ? -1 : ny > dz ? 1 : 0;
    if (fabs(nx) > fabs(ny) * skin->diagonal) *dy = 0;
    if (fabs(ny) > fabs(nx) * skin->diagonal) *dx = 0;
}
static gboolean screen_touch(OESkinView *view, const Layout *layout, double x, double y, int pressed) {
    for (size_t i = 0; i < layout->lcd_count; i++) {
        const OELinuxUISkinLcd *lcd = &layout->lcds[i];
        if (lcd->screen != 1) continue;
        if (x >= lcd->x && y >= lcd->y && x <= lcd->x + lcd->width && y <= lcd->y + lcd->height) {
            if (view->callbacks.pointer)
                view->callbacks.pointer(view->callbacks.context, view->generation, 1,
                    (x - lcd->x) / lcd->width, (y - lcd->y) / lcd->height, pressed);
            return TRUE;
        }
    }
    return FALSE;
}
void oe_skin_view_touch(OESkinView *view, uintptr_t sequence, double wx, double wy, int phase) {
    int landscape = 0;
    const Layout *layout = current_layout(view, &landscape);
    if (layout == NULL || view->progress < 1) return;
    double x, y; oe_skin_view_to_design(view, wx, wy, &x, &y);
    gpointer key = GSIZE_TO_POINTER(sequence + 1);
    Finger *f = g_hash_table_lookup(view->fingers, key);
    if (phase == OE_SKIN_TOUCH_BEGIN) {
        if (f != NULL) oe_skin_view_touch(view, sequence, wx, wy, OE_SKIN_TOUCH_CANCEL);
        int hit = hit_at(layout, x, y, view->editing);
        if (hit < 0) {
            debug_log(view, sequence, phase, x, y, NULL, 0, 0);
            debug_point(view, x, y);
            if (!view->editing) screen_touch(view, layout, x, y, 1);
            return;
        }
        f = g_new0(Finger, 1);
        f->hit = hit; f->editing = view->editing;
        f->start_x = x; f->start_y = y; f->hit_x = layout->hits[hit].x; f->hit_y = layout->hits[hit].y;
        f->x = x; f->y = y;
        g_hash_table_insert(view->fingers, key, f);
        const OELinuxUISkinHit *h = &layout->hits[hit];
        if (f->editing) {
            if (view->callbacks.edit) view->callbacks.edit(view->callbacks.context, OE_SKIN_EDIT_SELECT, h->identifier, h->x, h->y);
            return;
        }
        if (g_strcmp0(h->identifier, "menu") == 0) {
            sync_pressed(view);
            return;
        }
        if (h->kind == 2) {
            pad_direction(view->skin, h, x, y, &f->dx, &f->dy);
            if (h->gate > 0) stick_report(view, h, x, y, TRUE);
            else pad_controls(view, h, f->dx, f->dy, TRUE);
        } else control(view, h->control, TRUE);
        debug_log(view, sequence, phase, x, y, h, f->dx, f->dy);
        sync_pressed(view);
        return;
    }
    if (f == NULL) {
        if (view->debug_touch && phase != OE_SKIN_TOUCH_UPDATE) debug_log(view, sequence, phase, x, y, NULL, 0, 0);
        if (!view->editing && phase != OE_SKIN_TOUCH_UPDATE) screen_touch(view, layout, x, y, 0);
        return;
    }
    f->x = x; f->y = y;
    if ((size_t)f->hit >= layout->hit_count) {g_hash_table_remove(view->fingers, key); return;}
    const OELinuxUISkinHit *h = &layout->hits[f->hit];
    if (f->editing) {
        double cx = f->hit_x + (x - f->start_x), cy = f->hit_y + (y - f->start_y);
        if (phase == OE_SKIN_TOUCH_UPDATE) {
            oe_skin_view_set_drag_outline(view, cx, cy, h->width, h->height, h->rotation, h->kind != 1 && h->kind != 3);
            if (view->callbacks.edit) view->callbacks.edit(view->callbacks.context, OE_SKIN_EDIT_DRAG, h->identifier, cx, cy);
        } else {
            view->outline = FALSE;
            gboolean moved = hypot(x - f->start_x, y - f->start_y) > 1;
            char *id = g_strdup(h->identifier);
            g_hash_table_remove(view->fingers, key);
            if (moved && phase == OE_SKIN_TOUCH_END && view->callbacks.edit)
                view->callbacks.edit(view->callbacks.context, OE_SKIN_EDIT_DROP, id, cx, cy);
            g_free(id);
            gtk_widget_queue_draw(GTK_WIDGET(view));
        }
        return;
    }
    if (phase == OE_SKIN_TOUCH_UPDATE) {
        if (h->kind == 2 && h->gate > 0) {
            /* The cap's drawn tilt follows the nearest of the eight directions. */
            int dx, dy; pad_direction(view->skin, h, x, y, &dx, &dy);
            stick_report(view, h, x, y, TRUE);
            if (dx != f->dx || dy != f->dy) {f->dx = dx; f->dy = dy; sync_pressed(view);}
        } else if (h->kind == 2) {
            int dx, dy; pad_direction(view->skin, h, x, y, &dx, &dy);
            if (dx != f->dx || dy != f->dy) {
                /* Press the new directions before releasing the old: a diagonal never drops to neutral. */
                pad_controls(view, h, dx, dy, TRUE);
                pad_controls(view, h, f->dx, f->dy, FALSE);
                f->dx = dx; f->dy = dy;
                debug_log(view, sequence, phase, x, y, h, dx, dy);
                sync_pressed(view);
            }
        } else if (!inside(h, x, y) && g_strcmp0(h->identifier, "menu") != 0) {
            /* Sliding a thumb from one button onto another moves the press with it
             * (press the new one first, so a roll from B to A never drops both).
             * Off every button, the press stays where it is. */
            int next = hit_at(layout, x, y, FALSE);
            const OELinuxUISkinHit *n = next >= 0 ? &layout->hits[next] : NULL;
            if (n != NULL && next != f->hit && n->kind != 2 && g_strcmp0(n->identifier, "menu") != 0) {
                control(view, n->control, TRUE);
                control(view, h->control, FALSE);
                f->hit = next; f->hit_x = n->x; f->hit_y = n->y;
                debug_log(view, sequence, phase, x, y, n, 0, 0);
                sync_pressed(view);
            }
        }
        if (view->debug_overlay) gtk_widget_queue_draw(GTK_WIDGET(view));
        return;
    }
    gboolean menu = g_strcmp0(h->identifier, "menu") == 0;
    if (h->kind == 2 && h->gate > 0) stick_report(view, h, x, y, FALSE);
    else if (h->kind == 2) pad_controls(view, h, f->dx, f->dy, FALSE);
    else control(view, h->control, FALSE);
    debug_log(view, sequence, phase, x, y, h, 0, 0);
    g_hash_table_remove(view->fingers, key);
    sync_pressed(view);
    if (menu && phase == OE_SKIN_TOUCH_END && inside(h, x, y) && view->callbacks.menu) view->callbacks.menu(view->callbacks.context);
}

gboolean oe_skin_view_event(OESkinView *view, GdkEvent *event) {
    GdkEventType type = gdk_event_get_event_type(event);
    int phase;
    uintptr_t sequence;
    switch (type) {
    case GDK_TOUCH_BEGIN: phase = OE_SKIN_TOUCH_BEGIN; break;
    case GDK_TOUCH_UPDATE: phase = OE_SKIN_TOUCH_UPDATE; break;
    case GDK_TOUCH_END: phase = OE_SKIN_TOUCH_END; break;
    case GDK_TOUCH_CANCEL: phase = OE_SKIN_TOUCH_CANCEL; break;
    case GDK_BUTTON_PRESS: if (gdk_button_event_get_button(event) != GDK_BUTTON_PRIMARY) return FALSE; phase = OE_SKIN_TOUCH_BEGIN; break;
    case GDK_BUTTON_RELEASE: if (gdk_button_event_get_button(event) != GDK_BUTTON_PRIMARY) return FALSE; phase = OE_SKIN_TOUCH_END; break;
    case GDK_MOTION_NOTIFY: if (!(gdk_event_get_modifier_state(event) & GDK_BUTTON1_MASK)) return FALSE; phase = OE_SKIN_TOUCH_UPDATE; break;
    default: return FALSE;
    }
    /* Touch events can carry the "emulating pointer" flag (the first finger on
     * Wayland and X11): they are still real touches. Only the pointer events GDK
     * synthesises from that finger are dropped, so a press is never seen twice. */
    const gboolean touch = type == GDK_TOUCH_BEGIN || type == GDK_TOUCH_UPDATE || type == GDK_TOUCH_END || type == GDK_TOUCH_CANCEL;
    if (!touch && gdk_event_get_pointer_emulated(event)) return TRUE;
    GdkEventSequence *s = gdk_event_get_event_sequence(event);
    sequence = s != NULL ? GPOINTER_TO_SIZE(s) : 0;
    /* A finger that started elsewhere (the in-game menu) is not ours. */
    if (phase != OE_SKIN_TOUCH_BEGIN && !g_hash_table_contains(view->fingers, GSIZE_TO_POINTER(sequence + 1))) return FALSE;
    double x, y;
    if (!gdk_event_get_position(event, &x, &y)) return FALSE;
    if (touch) {
        /* The compositor's event time is CLOCK_MONOTONIC milliseconds on Wayland. */
        guint32 now = (guint32)(g_get_monotonic_time() / 1000), at = gdk_event_get_time(event);
        guint32 delay = now - at;
        view->touch_events++;
        view->event_delay_ms = at != 0 && delay < 5000 ? delay : 0;
        if (at != 0 && delay < 5000 && delay > view->event_delay_max) view->event_delay_max = delay;
    }
    GtkNative *native = gtk_widget_get_native(GTK_WIDGET(view));
    double sx = 0, sy = 0;
    gtk_native_get_surface_transform(native, &sx, &sy);
    graphene_point_t in = GRAPHENE_POINT_INIT((float)(x - sx), (float)(y - sy)), out;
    if (!gtk_widget_compute_point(GTK_WIDGET(native), GTK_WIDGET(view), &in, &out)) return FALSE;
    oe_skin_view_touch(view, sequence, out.x, out.y, phase);
    return TRUE;
}
gboolean oe_skin_view_debug_touch(void) {
    const char *debug = g_getenv("OPENLATOR_DEBUG_TOUCH");
    return debug != NULL && debug[0] != '\0' && strcmp(debug, "0") != 0;
}
GtkEventController *oe_skin_view_claimer_new(void) {
    /* A drag gesture tracks every touch sequence that reaches it (more than its one
     * point only stops it recognising, which it never needs to). */
    GtkGesture *gesture = gtk_gesture_drag_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gesture), 0);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(gesture), GTK_PHASE_CAPTURE);
    gtk_event_controller_set_name(GTK_EVENT_CONTROLLER(gesture), "openlator-skin-claim");
    return GTK_EVENT_CONTROLLER(gesture);
}
void oe_skin_view_claim(GtkEventController *claimer, GdkEvent *event) {
    GdkEventType type = gdk_event_get_event_type(event);
    if (claimer == NULL || (type != GDK_TOUCH_BEGIN && type != GDK_BUTTON_PRESS)) return;
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    gtk_gesture_set_sequence_state(GTK_GESTURE(claimer), gdk_event_get_event_sequence(event), GTK_EVENT_SEQUENCE_CLAIMED);
    G_GNUC_END_IGNORE_DEPRECATIONS
}
void oe_skin_view_dump_ancestors(GtkWidget *widget) {
    for (GtkWidget *w = widget; w != NULL; w = gtk_widget_get_parent(w)) {
        GString *line = g_string_new(NULL);
        g_string_append_printf(line, "openlator touch: ancestor %s", G_OBJECT_TYPE_NAME(w));
        GListModel *controllers = gtk_widget_observe_controllers(w);
        for (guint i = 0; i < g_list_model_get_n_items(controllers); i++) {
            GtkEventController *c = g_list_model_get_item(controllers, i);
            GtkPropagationPhase phase = gtk_event_controller_get_propagation_phase(c);
            g_string_append_printf(line, " [%s%s%s]", G_OBJECT_TYPE_NAME(c),
                                   phase == GTK_PHASE_CAPTURE ? " capture" : phase == GTK_PHASE_BUBBLE ? " bubble" : phase == GTK_PHASE_TARGET ? " target" : " none",
                                   GTK_IS_GESTURE_SINGLE(c) && gtk_gesture_single_get_touch_only(GTK_GESTURE_SINGLE(c)) ? " touch-only" : "");
            g_object_unref(c);
        }
        g_object_unref(controllers);
        g_string_append_c(line, '\n');
        debug_write(line->str, line->len);
        g_string_free(line, TRUE);
    }
}
static gboolean legacy_event(GtkEventControllerLegacy *controller, GdkEvent *event, gpointer data) {
    (void)controller;
    OESkinView *view = data;
    gboolean handled = oe_skin_view_event(view, event);
    if (handled) oe_skin_view_claim(view->claimer, event);
    return handled;
}

/* ---------- Rendering requests ---------- */
static void render_done(GObject *source, GAsyncResult *result, gpointer data);
/* Renders on a worker thread, never on the input path. The base comes first
 * (the skin can be shown at once); the pressed states follow in a second job,
 * and until they arrive a press is drawn with a cheap fallback. */
static void start_render(OESkinView *view, const Render *key, int pressed) {
    Render *job = g_new0(Render, 1);
    job->skin = skin_ref(key->skin);
    job->landscape = key->landscape; job->width = key->width; job->height = key->height; job->scale = key->scale;
    job->pressed = pressed;
    view->renders++;
    GTask *task = g_task_new(view, NULL, render_done, NULL);
    g_task_set_task_data(task, job, (GDestroyNotify)render_free);
    g_task_run_in_thread(task, render_thread);
    g_object_unref(task);
}
static void render_done(GObject *source, GAsyncResult *result, gpointer data) {
    (void)source; (void)data;
    GTask *task = G_TASK(result);
    OESkinView *view = g_task_get_source_object(task);
    Render *render = g_task_propagate_pointer(task, NULL);
    if (render == NULL) return;
    Render *wanted = view->wanted;
    if (wanted == NULL || render->skin != view->skin || render->landscape != wanted->landscape ||
        render->width != wanted->width || render->height != wanted->height || render->scale != wanted->scale) {
        /* A rotation's render that is no longer shown is still worth keeping
         * (a complete one is never replaced by a base-only one). */
        if (render->skin == view->skin && (view->spare == NULL || render->complete || !view->spare->complete ||
                                           view->spare->landscape != render->landscape)) {
            render_free(view->spare); view->spare = render;
        } else render_free(render);
        return;
    }
    if (view->shown != NULL && view->shown->complete && !render->complete && view->shown->landscape == render->landscape &&
        view->shown->width == render->width && view->shown->height == render->height && view->shown->scale == render->scale &&
        view->shown->skin == render->skin) {
        render_free(render);
        return;
    }
    if (view->shown != NULL && view->shown->landscape != render->landscape) {render_free(view->spare); view->spare = view->shown;}
    else render_free(view->shown);
    view->shown = render;
    if (!render->complete) start_render(view, render, 1);
    gtk_widget_queue_draw(GTK_WIDGET(view));
}
static gboolean matches(const Render *r, const SkinCopy *skin, int landscape, int w, int h, double scale) {
    return r != NULL && r->skin == skin && r->landscape == landscape && r->width == w && r->height == h && r->scale == scale;
}
static void request_render(OESkinView *view) {
    int landscape = 0;
    const Layout *layout = current_layout(view, &landscape);
    if (layout == NULL || !gtk_widget_get_mapped(GTK_WIDGET(view))) return;
    double scale = device_scale(view);
    int w = (int)round(gtk_widget_get_width(GTK_WIDGET(view)) * scale), h = (int)round(gtk_widget_get_height(GTK_WIDGET(view)) * scale);
    if (w < 8 || h < 8) return;
    if (matches(view->shown, view->skin, landscape, w, h, scale)) return;
    if (matches(view->spare, view->skin, landscape, w, h, scale)) {
        Render *swap = view->shown; view->shown = view->spare; view->spare = swap;
        g_clear_pointer(&view->wanted, render_free);
        if (!view->shown->complete) {
            view->wanted = g_new0(Render, 1);
            *view->wanted = *view->shown;
            view->wanted->skin = skin_ref(view->shown->skin); view->wanted->base = NULL; view->wanted->patches = NULL;
            start_render(view, view->shown, 1);
        }
        gtk_widget_queue_draw(GTK_WIDGET(view));
        return;
    }
    if (matches(view->wanted, view->skin, landscape, w, h, scale)) return;
    g_clear_pointer(&view->wanted, render_free);
    view->wanted = g_new0(Render, 1);
    view->wanted->skin = skin_ref(view->skin);
    view->wanted->landscape = landscape; view->wanted->width = w; view->wanted->height = h; view->wanted->scale = scale;
    start_render(view, view->wanted, 0);
}
static void size_allocate(GtkWidget *widget, int width, int height, int baseline) {
    (void)width; (void)height; (void)baseline;
    OESkinView *view = OE_SKIN_VIEW(widget);
    int landscape = 0;
    if (current_layout(view, &landscape) && landscape != view->pressed_landscape) oe_skin_view_reset_input(view);
    request_render(view);
}
/* GDK holds input events from a frame's flush until its paint is done: a long
 * paint delays every touch. OPENLATOR_DEBUG_TOUCH logs each frame that held
 * input back longer than 8 ms. */
static void frame_flushed(GdkFrameClock *clock, gpointer data) {(void)clock; ((OESkinView *)data)->paused_at = g_get_monotonic_time();}
static void frame_resumed(GdkFrameClock *clock, gpointer data) {
    (void)clock;
    OESkinView *view = data;
    if (view->paused_at == 0) return;
    double held = (g_get_monotonic_time() - view->paused_at) / 1000.0;
    view->paused_at = 0;
    if (held <= 8) return;
    char line[96];
    int n = g_snprintf(line, sizeof(line), "openlator frame: input held %.1f ms by layout and paint\n", held);
    if (n > 0) debug_write(line, MIN((size_t)n, sizeof(line) - 1));
}
static void map(GtkWidget *widget) {
    GTK_WIDGET_CLASS(oe_skin_view_parent_class)->map(widget);
    OESkinView *view = OE_SKIN_VIEW(widget);
    if (view->debug_touch && view->clock == NULL) {
        view->clock = g_object_ref(gtk_widget_get_frame_clock(widget));
        g_signal_connect(view->clock, "flush-events", G_CALLBACK(frame_flushed), view);
        g_signal_connect(view->clock, "resume-events", G_CALLBACK(frame_resumed), view);
    }
    request_render(view);
}

/* ---------- Drawing ---------- */
static GdkRGBA rgb(uint32_t color, double alpha) {
    return (GdkRGBA){((color >> 16) & 255) / 255.f, ((color >> 8) & 255) / 255.f, (color & 255) / 255.f, (float)alpha};
}
static PangoLayout *text_layout(OESkinView *view, const char *text, double size, int weight, gboolean italic, double tracking, gboolean glyph) {
    PangoLayout *layout = gtk_widget_create_pango_layout(GTK_WIDGET(view), text);
    PangoFontDescription *font = pango_font_description_new();
    char *family = glyph ? g_strdup("Noto Sans Symbols 2, DejaVu Sans, Noto Sans, sans-serif")
                         : g_strdup_printf("%s, sans-serif", view->skin->font);
    pango_font_description_set_family(font, family);
    g_free(family);
    pango_font_description_set_weight(font, weight > 0 ? weight : 400);
    pango_font_description_set_style(font, italic ? PANGO_STYLE_ITALIC : PANGO_STYLE_NORMAL);
    pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
    pango_layout_set_font_description(layout, font);
    pango_font_description_free(font);
    if (tracking != 0) {
        PangoAttrList *attributes = pango_attr_list_new();
        pango_attr_list_insert(attributes, pango_attr_letter_spacing_new((int)(tracking * size * PANGO_SCALE)));
        pango_layout_set_attributes(layout, attributes);
        pango_attr_list_unref(attributes);
    }
    return layout;
}
static void draw_layout(GtkSnapshot *snapshot, PangoLayout *layout, double x, double y, const GdkRGBA *color) {
    gtk_snapshot_save(snapshot);
    gtk_snapshot_translate(snapshot, &GRAPHENE_POINT_INIT((float)x, (float)y));
    gtk_snapshot_append_layout(snapshot, layout, color);
    gtk_snapshot_restore(snapshot);
}
static void draw_print(OESkinView *view, GtkSnapshot *snapshot, const OELinuxUISkinPrint *p, double s) {
    const double size = p->size * s;
    gboolean glyph = p->kind == 4;
    PangoLayout *layout = text_layout(view, p->text ? p->text : "", size, (int)p->weight, p->italic, p->tracking, glyph);
    int w, h; pango_layout_get_pixel_size(layout, &w, &h);
    GdkRGBA ink = rgb(p->color, 1);
    gtk_snapshot_save(snapshot);
    gtk_snapshot_translate(snapshot, &GRAPHENE_POINT_INIT((float)(p->x * s), (float)(p->y * s)));
    if (p->kind == 3) {
        /* Vertical, reading upward; the box's top-left is at (x, y). */
        gtk_snapshot_translate(snapshot, &GRAPHENE_POINT_INIT(0, (float)w));
        gtk_snapshot_rotate(snapshot, -90);
        draw_layout(snapshot, layout, 0, 0, &ink);
    } else if (p->kind == 1) {
        PangoLayout *model = text_layout(view, p->detail ? p->detail : "", view->skin->model_size * s, (int)view->skin->model_weight,
                                         FALSE, view->skin->model_tracking, FALSE);
        int mw, mh; pango_layout_get_pixel_size(model, &mw, &mh);
        double gap = view->skin->model_gap * s, total = w + gap + mw;
        double left = -p->anchor * total, top = -h / 2.0;
        draw_layout(snapshot, layout, left, top, &ink);
        double baseline = top + pango_layout_get_baseline(layout) / (double)PANGO_SCALE - view->skin->model_rise * s;
        GdkRGBA faded = rgb(p->color, view->skin->model_alpha > 0 ? view->skin->model_alpha : 1);
        draw_layout(snapshot, model, left + w + gap, baseline - pango_layout_get_baseline(model) / (double)PANGO_SCALE, &faded);
        g_object_unref(model);
    } else {
        gtk_snapshot_rotate(snapshot, (float)p->rotation);
        double left = -p->anchor * w, top = -h / 2.0;
        if (p->kind == 2 || glyph) {
            GdkRGBA light = {1, 1, 1, glyph ? .25f : .16f}, dark = {0, 0, 0, glyph ? .25f : .30f};
            draw_layout(snapshot, layout, left, top + s, &light);
            draw_layout(snapshot, layout, left, top - s, &dark);
        }
        draw_layout(snapshot, layout, left, top, &ink);
    }
    gtk_snapshot_restore(snapshot);
    g_object_unref(layout);
}
static void draw_led(GtkSnapshot *snapshot, double cx, double cy, double d) {
    GskRoundedRect round;
    graphene_rect_t box = GRAPHENE_RECT_INIT((float)(cx - d / 2), (float)(cy - d / 2), (float)d, (float)d);
    gsk_rounded_rect_init_from_rect(&round, &box, (float)(d / 2));
    gtk_snapshot_append_outset_shadow(snapshot, &round, &(GdkRGBA){1, 1, 1, .08f}, 0, 1, 1.6f, 0);
    gtk_snapshot_append_outset_shadow(snapshot, &round, &(GdkRGBA){0, 0, 0, .55f}, 0, 0, 1.2f, 0);
    gtk_snapshot_append_outset_shadow(snapshot, &round, &(GdkRGBA){1, .25f, .17f, .5f}, 0, 0, 1.5f, 7);
    gtk_snapshot_push_rounded_clip(snapshot, &round);
    GskColorStop stops[] = {{0, {1, .82f, .80f, 1}}, {.4f, {1, .29f, .235f, 1}}, {1, {.62f, .07f, .035f, 1}}};
    gtk_snapshot_append_radial_gradient(snapshot, &box, &GRAPHENE_POINT_INIT((float)(box.origin.x + d * .38), (float)(box.origin.y + d * .32)),
                                        (float)(d * .75), (float)(d * .75), 0, 1, stops, G_N_ELEMENTS(stops));
    gtk_snapshot_pop(snapshot);
}
static void draw_glass(OESkinView *view, GtkSnapshot *snapshot, const OELinuxUISkinLcd *lcd, const graphene_rect_t *r);
static void draw_frame(OESkinView *view, GtkSnapshot *snapshot, const Layout *layout, const OELinuxUISkinLcd *lcd, const graphene_rect_t *r) {
    gtk_snapshot_append_color(snapshot, &(GdkRGBA){0, 0, 0, 1}, r);
    if (view->frame != NULL && lcd->screen <= 1) {
        int screens = 0;
        for (size_t i = 0; i < layout->lcd_count; i++) if (layout->lcds[i].screen <= 1) screens++;
        int fw = gdk_texture_get_width(view->frame), fh = gdk_texture_get_height(view->frame);
        gtk_snapshot_push_clip(snapshot, r);
        graphene_rect_t bounds = *r;
        /* Two screens share one frame stacked top and bottom (the DS). */
        if (screens == 2 && fh > fw / 2) {
            bounds.size.height = r->size.height * 2;
            if (lcd->screen == 1) bounds.origin.y -= r->size.height;
        }
        gtk_snapshot_append_scaled_texture(snapshot, view->frame, GSK_SCALING_FILTER_NEAREST, &bounds);
        gtk_snapshot_pop(snapshot);
    }
    draw_glass(view, snapshot, lcd, r);
}
static void glass_nodes(OESkinView *view, GtkSnapshot *snapshot, const OELinuxUISkinLcd *lcd, const graphene_rect_t *r) {
    if (view->skin->lcd_dots) {
        double s = r->size.width / lcd->width;
        float step = (float)(2 * s), line = (float)MAX(s, 1);
        GdkRGBA ink = {31 / 255.f, 31 / 255.f, 31 / 255.f, .045f};
        gtk_snapshot_push_repeat(snapshot, r, &GRAPHENE_RECT_INIT(r->origin.x, r->origin.y, step, step));
        gtk_snapshot_append_color(snapshot, &ink, &GRAPHENE_RECT_INIT(r->origin.x, r->origin.y, step, line));
        gtk_snapshot_append_color(snapshot, &ink, &GRAPHENE_RECT_INIT(r->origin.x, r->origin.y + line, line, step - line));
        gtk_snapshot_pop(snapshot);
    }
    GskRoundedRect round;
    gsk_rounded_rect_init_from_rect(&round, r, 0);
    double s = r->size.width / lcd->width;
    gtk_snapshot_append_inset_shadow(snapshot, &round, &(GdkRGBA){0, 0, 0, .40f}, 0, (float)(3 * s), 0, (float)(5 * s));
    gtk_snapshot_append_inset_shadow(snapshot, &round, &(GdkRGBA){0, 0, 0, .18f}, (float)(2 * s), 0, 0, (float)(3 * s));
    gtk_snapshot_append_inset_shadow(snapshot, &round, &(GdkRGBA){0, 0, 0, .5f}, 0, 0, (float)s, 0);
    double a = 125 * G_PI / 180, dx = sin(a), dy = -cos(a);
    double len = fabs(r->size.width * dx) + fabs(r->size.height * dy);
    double cx = r->origin.x + r->size.width / 2, cy = r->origin.y + r->size.height / 2;
    GskColorStop glare[] = {{0, {1, 1, 1, .09f}}, {.34f, {1, 1, 1, .025f}}, {.35f, {1, 1, 1, 0}}, {1, {1, 1, 1, 0}}};
    gtk_snapshot_append_linear_gradient(snapshot, r, &GRAPHENE_POINT_INIT((float)(cx - dx * len / 2), (float)(cy - dy * len / 2)),
                                        &GRAPHENE_POINT_INIT((float)(cx + dx * len / 2), (float)(cy + dy * len / 2)), glare, G_N_ELEMENTS(glare));
}
/* The glass as one texture at device pixels (each screen's size, the scale and
 * the design scale make the key); nodes until the widget has a renderer. */
static void draw_glass(OESkinView *view, GtkSnapshot *snapshot, const OELinuxUISkinLcd *lcd, const graphene_rect_t *r) {
    GtkNative *native = gtk_widget_get_native(GTK_WIDGET(view));
    GskRenderer *renderer = native != NULL ? gtk_native_get_renderer(native) : NULL;
    const float k = (float)device_scale(view), w = r->size.width, h = r->size.height, s = (float)(r->size.width / lcd->width);
    if (renderer == NULL || w < 1 || h < 1 || w * k > 8192 || h * k > 8192) {glass_nodes(view, snapshot, lcd, r); return;}
    int slot = -1;
    for (int i = 0; i < 4; i++)
        if (view->glass[i] != NULL && view->glass_w[i] == w && view->glass_h[i] == h && view->glass_k[i] == k && view->glass_s[i] == s) slot = i;
    if (slot < 0) {
        slot = 0;
        for (int i = 0; i < 4; i++) if (view->glass[i] == NULL) {slot = i; break;}
        g_clear_object(&view->glass[slot]);
        GtkSnapshot *local = gtk_snapshot_new();
        gtk_snapshot_scale(local, k, k);
        glass_nodes(view, local, lcd, &GRAPHENE_RECT_INIT(0, 0, w, h));
        GskRenderNode *node = gtk_snapshot_free_to_node(local);
        if (node == NULL) {glass_nodes(view, snapshot, lcd, r); return;}
        view->glass[slot] = gsk_renderer_render_texture(renderer, node, &GRAPHENE_RECT_INIT(0, 0, ceilf(w * k), ceilf(h * k)));
        gsk_render_node_unref(node);
        view->glass_w[slot] = w; view->glass_h[slot] = h; view->glass_k[slot] = k; view->glass_s[slot] = s;
    }
    if (view->glass[slot] == NULL) {glass_nodes(view, snapshot, lcd, r); return;}
    gtk_snapshot_append_texture(snapshot, view->glass[slot],
        &GRAPHENE_RECT_INIT(r->origin.x, r->origin.y, ceilf(w * k) / k, ceilf(h * k) / k));
}
static const Patch *find_patch(const Render *render, const char *part, uint32_t state) {
    for (guint i = 0; render && i < render->patches->len; i++) {
        const Patch *p = g_ptr_array_index(render->patches, i);
        if (p->state == state && g_strcmp0(p->part, part) == 0) return p;
    }
    return NULL;
}
/* A press before its pre-rendered state is ready: the part's shape darkened.
 * Cheap enough for the input path; replaced by the real state once it lands. */
static void hit_shape(const OELinuxUISkinHit *h, double s, GskRoundedRect *box, graphene_rect_t *rect) {
    *rect = GRAPHENE_RECT_INIT((float)(-h->width * s / 2), (float)(-h->height * s / 2), (float)(h->width * s), (float)(h->height * s));
    gboolean round = h->kind == 0 || h->kind == 2;
    gsk_rounded_rect_init_from_rect(box, rect, round ? (float)(MIN(h->width, h->height) * s / 2) : (float)(MIN(h->radius, MIN(h->width, h->height) / 2) * s));
}
static void draw_press_fallback(GtkSnapshot *snapshot, const OELinuxUISkinHit *h, double s, double ox, double oy) {
    GskRoundedRect box; graphene_rect_t rect;
    hit_shape(h, s, &box, &rect);
    gtk_snapshot_save(snapshot);
    gtk_snapshot_translate(snapshot, &GRAPHENE_POINT_INIT((float)(ox + h->x * s), (float)(oy + h->y * s)));
    gtk_snapshot_rotate(snapshot, (float)h->rotation);
    gtk_snapshot_push_rounded_clip(snapshot, &box);
    gtk_snapshot_append_color(snapshot, &(GdkRGBA){0, 0, 0, .22f}, &rect);
    gtk_snapshot_pop(snapshot);
    gtk_snapshot_restore(snapshot);
}
static void draw_debug_touch(OESkinView *view, GtkSnapshot *snapshot, const Layout *layout, double s) {
    for (size_t i = 0; i < layout->hit_count; i++) {
        const OELinuxUISkinHit *h = &layout->hits[i];
        if (h->kind > 2) continue;
        GskRoundedRect box; graphene_rect_t rect;
        hit_shape(h, s, &box, &rect);
        gboolean down = i < view->pressed_count && view->pressed[i] != 0;
        GdkRGBA fill = down ? (GdkRGBA){1, .3f, .2f, .35f} : (GdkRGBA){.2f, .9f, .5f, .14f};
        GdkRGBA line = {.2f, .9f, .5f, .8f};
        float widths[4] = {1, 1, 1, 1};
        GdkRGBA lines[4] = {line, line, line, line};
        gtk_snapshot_save(snapshot);
        gtk_snapshot_translate(snapshot, &GRAPHENE_POINT_INIT((float)(h->x * s), (float)(h->y * s)));
        gtk_snapshot_rotate(snapshot, (float)h->rotation);
        gtk_snapshot_push_rounded_clip(snapshot, &box);
        gtk_snapshot_append_color(snapshot, &fill, &rect);
        gtk_snapshot_pop(snapshot);
        gtk_snapshot_append_border(snapshot, &box, widths, lines);
        if (h->kind == 2 && h->gate <= 0) {
            /* The pad's dead zone. */
            double dz = view->skin->dead_zone;
            graphene_rect_t zone = GRAPHENE_RECT_INIT((float)(-h->width * dz * s / 2), (float)(-h->height * dz * s / 2), (float)(h->width * dz * s), (float)(h->height * dz * s));
            GskRoundedRect z; gsk_rounded_rect_init_from_rect(&z, &zone, (float)(MIN(zone.size.width, zone.size.height) / 2));
            gtk_snapshot_append_border(snapshot, &z, widths, lines);
        }
        gtk_snapshot_restore(snapshot);
    }
    GHashTableIter iter; gpointer key, value;
    g_hash_table_iter_init(&iter, view->fingers);
    GdkRGBA dot = {1, .85f, .1f, .9f};
    float widths[4] = {2, 2, 2, 2};
    GdkRGBA lines[4] = {dot, dot, dot, dot};
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        const Finger *f = value;
        graphene_rect_t r = GRAPHENE_RECT_INIT((float)(f->x * s - 14), (float)(f->y * s - 14), 28, 28);
        GskRoundedRect ring; gsk_rounded_rect_init_from_rect(&ring, &r, 14);
        gtk_snapshot_append_border(snapshot, &ring, widths, lines);
    }
    for (int i = 0; i < view->debug_count; i++) {
        /* Touches that landed on no part (on the screen or the shell). */
        graphene_rect_t r = GRAPHENE_RECT_INIT((float)(view->debug_x[i] * s - 10), (float)(view->debug_y[i] * s - 10), 20, 20);
        GskRoundedRect ring; gsk_rounded_rect_init_from_rect(&ring, &r, 10);
        GdkRGBA grey[4] = {{1, 1, 1, .6f}, {1, 1, 1, .6f}, {1, 1, 1, .6f}, {1, 1, 1, .6f}};
        gtk_snapshot_append_border(snapshot, &ring, widths, grey);
    }
}
static double ease(double t) {t = CLAMP(t, 0, 1); return 1 - pow(1 - t, 3);}
static void draw(OESkinView *view, GtkSnapshot *snapshot) {
    int landscape = 0;
    const Layout *layout = current_layout(view, &landscape);
    if (layout == NULL) return;
    const double W = gtk_widget_get_width(GTK_WIDGET(view)), H = gtk_widget_get_height(GTK_WIDGET(view));
    double s, ox, oy; fit(view, layout, &s, &ox, &oy);
    const double p = view->progress, skin_alpha = CLAMP(p * 1.6, 0, 1);
    if (skin_alpha < 1) gtk_snapshot_push_opacity(snapshot, skin_alpha);
    Render *render = view->shown;
    gboolean usable = render != NULL && render->landscape == landscape;
    if (usable) {
        double scale = render->scale;
        gtk_snapshot_append_color(snapshot, &(GdkRGBA){0, 0, 0, 1}, &GRAPHENE_RECT_INIT(0, 0, (float)W, (float)H));
        gtk_snapshot_append_texture(snapshot, render->base, &GRAPHENE_RECT_INIT(0, 0, (float)(render->width / scale), (float)(render->height / scale)));
        for (size_t i = 0; i < view->pressed_count && i < layout->hit_count; i++) {
            if (view->pressed[i] == 0) continue;
            const Patch *patch = find_patch(render, layout->hits[i].identifier, view->pressed[i] == 1 ? 0u : (uint32_t)(view->pressed[i] - 1));
            if (patch != NULL)
                gtk_snapshot_append_texture(snapshot, patch->texture,
                    &GRAPHENE_RECT_INIT((float)(patch->x / scale), (float)(patch->y / scale), (float)(patch->w / scale), (float)(patch->h / scale)));
            else draw_press_fallback(snapshot, &layout->hits[i], s, ox, oy);
        }
    } else {
        gtk_snapshot_append_color(snapshot, &(GdkRGBA){((layout->shell >> 16) & 255) / 255.f, ((layout->shell >> 8) & 255) / 255.f, (layout->shell & 255) / 255.f, 1},
                                  &GRAPHENE_RECT_INIT(0, 0, (float)W, (float)H));
    }
    gtk_snapshot_save(snapshot);
    gtk_snapshot_translate(snapshot, &GRAPHENE_POINT_INIT((float)ox, (float)oy));
    for (size_t i = 0; i < layout->lcd_count; i++) {
        const OELinuxUISkinLcd *lcd = &layout->lcds[i];
        graphene_rect_t r = GRAPHENE_RECT_INIT((float)(lcd->x * s), (float)(lcd->y * s), (float)(lcd->width * s), (float)(lcd->height * s));
        if (!(i == 0 && p < 1)) draw_frame(view, snapshot, layout, lcd, &r);
        if (lcd->has_led) draw_led(snapshot, lcd->led_x * s, (lcd->led_y + view->skin->led_diameter / 2) * s, view->skin->led_diameter * s);
    }
    for (size_t i = 0; i < layout->print_count; i++) draw_print(view, snapshot, &layout->prints[i], s);
    if (view->debug_overlay && !view->editing) draw_debug_touch(view, snapshot, layout, s);
    if (view->editing) {
        GdkRGBA accent = {.36f, .55f, 1, 1};
        for (size_t i = 0; i < view->guide_count; i++) {
            if (view->guide_vertical[i]) gtk_snapshot_append_color(snapshot, &accent, &GRAPHENE_RECT_INIT((float)(view->guides[i] * s - .5), 0, 1, (float)(layout->height * s)));
            else gtk_snapshot_append_color(snapshot, &accent, &GRAPHENE_RECT_INIT(0, (float)(view->guides[i] * s - .5), (float)(layout->width * s), 1));
        }
        for (size_t i = 0; i < layout->hit_count; i++) {
            const OELinuxUISkinHit *h = &layout->hits[i];
            gboolean selected = g_strcmp0(h->identifier, view->selected) == 0;
            double x = h->x, y = h->y, w = h->width, hh = h->height, r = h->rotation;
            gboolean round = h->kind == 0 || h->kind == 2;
            if (selected && view->outline) {x = view->outline_x; y = view->outline_y; w = view->outline_w; hh = view->outline_h; r = view->outline_r; round = view->outline_round;}
            GskRoundedRect box;
            graphene_rect_t rect = GRAPHENE_RECT_INIT((float)(-w * s / 2), (float)(-hh * s / 2), (float)(w * s), (float)(hh * s));
            gsk_rounded_rect_init_from_rect(&box, &rect, round ? (float)(MIN(w, hh) * s / 2) : (float)(MIN(h->radius, MIN(w, hh) / 2) * s));
            gtk_snapshot_save(snapshot);
            gtk_snapshot_translate(snapshot, &GRAPHENE_POINT_INIT((float)(x * s), (float)(y * s)));
            gtk_snapshot_rotate(snapshot, (float)r);
            float widths[4] = {selected ? 2.f : 1.f, selected ? 2.f : 1.f, selected ? 2.f : 1.f, selected ? 2.f : 1.f};
            GdkRGBA line = selected ? accent : (GdkRGBA){1, 1, 1, .35f};
            GdkRGBA lines[4] = {line, line, line, line};
            if (selected) gtk_snapshot_append_color(snapshot, &(GdkRGBA){.36f, .55f, 1, .14f}, &rect);
            gtk_snapshot_append_border(snapshot, &box, widths, lines);
            gtk_snapshot_restore(snapshot);
        }
    }
    gtk_snapshot_restore(snapshot);
    if (skin_alpha < 1) gtk_snapshot_pop(snapshot);
    if (p < 1 && layout->lcd_count > 0) {
        /* The cover flies from the library into the first screen, and the game fades in. */
        const OELinuxUISkinLcd *lcd = &layout->lcds[0];
        graphene_rect_t target = GRAPHENE_RECT_INIT((float)(ox + lcd->x * s), (float)(oy + lcd->y * s), (float)(lcd->width * s), (float)(lcd->height * s));
        double t = ease(p);
        graphene_rect_t r, source = view->source;
        if (source.size.width <= 0 || source.size.height <= 0)
            source = GRAPHENE_RECT_INIT((float)(W * .35), (float)(H * .38), (float)(W * .3), (float)(W * .3));
        graphene_rect_interpolate(&source, &target, t, &r);
        gtk_snapshot_append_color(snapshot, &(GdkRGBA){0, 0, 0, (float)CLAMP(p * 2, 0, 1)}, &r);
        double fade = CLAMP((p - .45) / .55, 0, 1);
        if (view->cover != NULL && fade < 1) {
            gtk_snapshot_push_opacity(snapshot, 1 - fade);
            gtk_snapshot_push_clip(snapshot, &r);
            double cw = gdk_texture_get_width(view->cover), ch = gdk_texture_get_height(view->cover);
            double k = MAX(r.size.width / cw, r.size.height / ch);
            gtk_snapshot_append_texture(snapshot, view->cover, &GRAPHENE_RECT_INIT((float)(r.origin.x + (r.size.width - cw * k) / 2),
                (float)(r.origin.y + (r.size.height - ch * k) / 2), (float)(cw * k), (float)(ch * k)));
            gtk_snapshot_pop(snapshot);
            gtk_snapshot_pop(snapshot);
        }
        if (fade > 0) {
            gtk_snapshot_push_opacity(snapshot, fade);
            gtk_snapshot_save(snapshot);
            gtk_snapshot_translate(snapshot, &GRAPHENE_POINT_INIT(r.origin.x, r.origin.y));
            gtk_snapshot_scale(snapshot, r.size.width / target.size.width, r.size.height / target.size.height);
            graphene_rect_t local = GRAPHENE_RECT_INIT(0, 0, target.size.width, target.size.height);
            draw_frame(view, snapshot, layout, lcd, &local);
            gtk_snapshot_restore(snapshot);
            gtk_snapshot_pop(snapshot);
        }
    }
}
static void snapshot_vfunc(GtkWidget *widget, GtkSnapshot *snapshot) {draw(OE_SKIN_VIEW(widget), snapshot);}

gboolean oe_skin_view_save_png(OESkinView *view, const char *path) {
    GtkNative *native = gtk_widget_get_native(GTK_WIDGET(view));
    if (native == NULL || view->skin == NULL) return FALSE;
    double scale = device_scale(view);
    int w = (int)round(gtk_widget_get_width(GTK_WIDGET(view)) * scale), h = (int)round(gtk_widget_get_height(GTK_WIDGET(view)) * scale);
    GtkSnapshot *snapshot = gtk_snapshot_new();
    gtk_snapshot_scale(snapshot, (float)scale, (float)scale);
    draw(view, snapshot);
    GskRenderNode *node = gtk_snapshot_free_to_node(snapshot);
    if (node == NULL) return FALSE;
    GdkTexture *texture = gsk_renderer_render_texture(gtk_native_get_renderer(native), node, &GRAPHENE_RECT_INIT(0, 0, (float)w, (float)h));
    gsk_render_node_unref(node);
    gboolean saved = texture != NULL && gdk_texture_save_to_png(texture, path);
    g_clear_object(&texture);
    return saved;
}

/* ---------- Public API ---------- */
static void finish_morph(OESkinView *view) {
    GCallback done = view->done;
    gpointer data = view->done_data;
    view->done = NULL; view->done_data = NULL;
    g_clear_object(&view->cover);
    if (done != NULL) ((void (*)(gpointer))done)(data);
}
static void morph_value(double value, gpointer data) {
    OESkinView *view = data;
    view->progress = value;
    gtk_widget_queue_draw(GTK_WIDGET(view));
}
static void morph_done(AdwAnimation *animation, gpointer data) {(void)animation; finish_morph(data);}
void oe_skin_view_morph(OESkinView *view, gboolean in, const graphene_rect_t *source, GdkTexture *cover, GCallback done, gpointer data) {
    if (view->animation != NULL) {
        g_signal_handlers_disconnect_by_data(view->animation, view);
        adw_animation_skip(view->animation);
        g_clear_object(&view->animation);
        finish_morph(view);
    }
    oe_skin_view_reset_input(view);
    const double W = gtk_widget_get_width(GTK_WIDGET(view)), H = gtk_widget_get_height(GTK_WIDGET(view));
    /* Without a cover (a game opened another way) the screen grows from the middle. */
    view->source = source ? *source : GRAPHENE_RECT_INIT((float)(W * .35), (float)(H * .38), (float)(W * .3), (float)(W * .3));
    g_set_object(&view->cover, cover);
    view->done = done; view->done_data = data;
    double from = in ? 0 : 1, to = in ? 1 : 0;
    view->progress = from;
    AdwAnimationTarget *target = adw_callback_animation_target_new(morph_value, view, NULL);
    view->animation = adw_timed_animation_new(GTK_WIDGET(view), from, to, luma_ui_reduced_motion() ? 1 : 340, target);
    adw_timed_animation_set_easing(ADW_TIMED_ANIMATION(view->animation), in ? ADW_EASE_OUT_CUBIC : ADW_EASE_IN_OUT_CUBIC);
    g_signal_connect(view->animation, "done", G_CALLBACK(morph_done), view);
    adw_animation_play(view->animation);
}
void oe_skin_view_set_callbacks(OESkinView *view, const OESkinViewCallbacks *callbacks) {
    view->callbacks = callbacks ? *callbacks : (OESkinViewCallbacks){0};
}
void oe_skin_view_set_skin(OESkinView *view, const OELinuxUISkin *skin, uint64_t generation) {
    oe_skin_view_reset_input(view);
    for (int i = 0; i < 4; i++) g_clear_object(&view->glass[i]);
    SkinCopy *old = view->skin;
    view->skin = skin ? skin_copy(skin) : NULL;
    view->generation = generation;
    /* Keep showing the previous render until the new one arrives (an edit re-renders on drop). */
    if (view->skin == NULL) {
        g_clear_pointer(&view->shown, render_free);
        g_clear_pointer(&view->spare, render_free);
    } else {
        g_clear_pointer(&view->spare, render_free);
    }
    g_clear_pointer(&view->wanted, render_free);
    skin_unref(old);
    sync_pressed(view);
    request_render(view);
    gtk_widget_queue_draw(GTK_WIDGET(view));
}
gboolean oe_skin_view_has_skin(OESkinView *view) {return view->skin != NULL;}
GdkTexture *oe_skin_view_get_frame(OESkinView *view) {return view->frame != NULL ? g_object_ref(view->frame) : NULL;}
void oe_skin_view_set_frame(OESkinView *view, const uint8_t *rgba, uint32_t width, uint32_t height, size_t stride) {
    g_clear_object(&view->frame);
    if (rgba != NULL && width > 0 && height > 0) {
        GBytes *bytes = g_bytes_new(rgba, stride * height);
        /* Core frames are opaque: no alpha to premultiply on any renderer. */
        view->frame = gdk_memory_texture_new((int)width, (int)height, GDK_MEMORY_R8G8B8X8, bytes, stride);
        g_bytes_unref(bytes);
    }
    gtk_widget_queue_draw(GTK_WIDGET(view));
}
void oe_skin_view_get_state(OESkinView *view, OESkinViewState *state) {
    memset(state, 0, sizeof(*state));
    int landscape = 0;
    const Layout *layout = current_layout(view, &landscape);
    state->has_skin = layout != NULL;
    state->landscape = landscape;
    state->progress = view->progress;
    state->renders = view->renders;
    state->touch_events = view->touch_events;
    state->event_delay_ms = view->event_delay_max;
    if (layout == NULL) return;
    double scale = device_scale(view);
    int w = (int)round(gtk_widget_get_width(GTK_WIDGET(view)) * scale), h = (int)round(gtk_widget_get_height(GTK_WIDGET(view)) * scale);
    /* 1: the base is shown, 2: the pressed states are in too. */
    state->rendered = matches(view->shown, view->skin, landscape, w, h, scale) ? (view->shown->complete ? 2 : 1) : 0;
    if (view->shown) {state->render_ms = view->shown->milliseconds; state->width = view->shown->width; state->height = view->shown->height;}
    for (size_t i = 0; i < view->pressed_count; i++) if (view->pressed[i]) state->pressed++;
    if (layout->lcd_count > 0) {
        double s, ox, oy; fit(view, layout, &s, &ox, &oy);
        state->lcd_x = ox + layout->lcds[0].x * s; state->lcd_y = oy + layout->lcds[0].y * s;
        state->lcd_width = layout->lcds[0].width * s; state->lcd_height = layout->lcds[0].height * s;
    }
}
void oe_skin_view_set_orientation(OESkinView *view, int orientation) {
    if (view->orientation == orientation) return;
    oe_skin_view_reset_input(view);
    view->orientation = orientation;
    request_render(view);
    gtk_widget_queue_draw(GTK_WIDGET(view));
}
void oe_skin_view_set_editing(OESkinView *view, gboolean editing) {
    if (view->editing == editing) return;
    oe_skin_view_reset_input(view);
    view->editing = editing;
    view->outline = FALSE;
    gtk_widget_queue_draw(GTK_WIDGET(view));
}
void oe_skin_view_set_selection(OESkinView *view, const char *part, const double *guides, const int *vertical, size_t count) {
    g_free(view->selected); view->selected = g_strdup(part);
    g_free(view->guides); g_free(view->guide_vertical);
    view->guide_count = guides && vertical ? count : 0;
    view->guides = g_new0(double, MAX(view->guide_count, 1));
    view->guide_vertical = g_new0(int, MAX(view->guide_count, 1));
    if (view->guide_count) {
        memcpy(view->guides, guides, sizeof(double) * count);
        memcpy(view->guide_vertical, vertical, sizeof(int) * count);
    }
    gtk_widget_queue_draw(GTK_WIDGET(view));
}
void oe_skin_view_set_drag_outline(OESkinView *view, double x, double y, double width, double height, double rotation, gboolean round) {
    view->outline = TRUE;
    view->outline_x = x; view->outline_y = y; view->outline_w = width; view->outline_h = height;
    view->outline_r = rotation; view->outline_round = round;
    gtk_widget_queue_draw(GTK_WIDGET(view));
}

static void unmap(GtkWidget *widget) {
    OESkinView *view = OE_SKIN_VIEW(widget);
    if (view->clock != NULL) {
        g_signal_handlers_disconnect_by_data(view->clock, view);
        g_clear_object(&view->clock);
    }
    /* The glass may live in the renderer's GPU context, which goes with the surface. */
    for (int i = 0; i < 4; i++) g_clear_object(&view->glass[i]);
    oe_skin_view_reset_input(view);
    GTK_WIDGET_CLASS(oe_skin_view_parent_class)->unmap(widget);
}
static void dispose(GObject *object) {
    OESkinView *view = OE_SKIN_VIEW(object);
    if (view->animation != NULL) {
        g_signal_handlers_disconnect_by_data(view->animation, view);
        g_clear_object(&view->animation);
    }
    view->done = NULL;
    g_clear_object(&view->cover);
    g_clear_object(&view->frame);
    for (int i = 0; i < 4; i++) g_clear_object(&view->glass[i]);
    g_clear_pointer(&view->shown, render_free);
    g_clear_pointer(&view->spare, render_free);
    g_clear_pointer(&view->wanted, render_free);
    if (view->fingers) g_hash_table_remove_all(view->fingers);
    if (view->held) g_hash_table_remove_all(view->held);
    skin_unref(view->skin); view->skin = NULL;
    G_OBJECT_CLASS(oe_skin_view_parent_class)->dispose(object);
}
static void finalize(GObject *object) {
    OESkinView *view = OE_SKIN_VIEW(object);
    g_hash_table_unref(view->fingers); g_hash_table_unref(view->held);
    g_free(view->pressed); g_free(view->selected); g_free(view->guides); g_free(view->guide_vertical);
    G_OBJECT_CLASS(oe_skin_view_parent_class)->finalize(object);
}
static void oe_skin_view_class_init(OESkinViewClass *klass) {
    GObjectClass *object = G_OBJECT_CLASS(klass);
    GtkWidgetClass *widget = GTK_WIDGET_CLASS(klass);
    object->dispose = dispose;
    object->finalize = finalize;
    widget->snapshot = snapshot_vfunc;
    widget->size_allocate = size_allocate;
    widget->map = map;
    widget->unmap = unmap;
    gtk_widget_class_set_css_name(widget, "oe-skin-view");
    gtk_widget_class_set_accessible_role(widget, GTK_ACCESSIBLE_ROLE_APPLICATION);
}
static void oe_skin_view_init(OESkinView *view) {
    view->fingers = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
    view->held = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    view->progress = 1;
    view->pressed_landscape = -1;
    view->orientation = -1;
    view->debug_touch = oe_skin_view_debug_touch();
    view->debug_overlay = view->debug_touch && g_strcmp0(g_getenv("OPENLATOR_DEBUG_TOUCH"), "log") != 0;
    gtk_widget_set_focusable(GTK_WIDGET(view), TRUE);
    gtk_widget_set_hexpand(GTK_WIDGET(view), TRUE);
    gtk_widget_set_vexpand(GTK_WIDGET(view), TRUE);
    view->claimer = oe_skin_view_claimer_new();
    gtk_widget_add_controller(GTK_WIDGET(view), view->claimer);
    GtkEventController *legacy = gtk_event_controller_legacy_new();
    g_signal_connect(legacy, "event", G_CALLBACK(legacy_event), view);
    gtk_widget_add_controller(GTK_WIDGET(view), legacy);
}
GtkWidget *oe_skin_view_new(void) {return g_object_new(OE_TYPE_SKIN_VIEW, NULL);}
