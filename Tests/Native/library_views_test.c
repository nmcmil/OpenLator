// SPDX-License-Identifier: BSD-3-Clause
/* Library views: Cover size reaches every view with art, and resizing is continuous
 * both ways. Geometry is checked on every painted frame while the slider moves. */
#include "openlator_ui.h"
#include "../../Native/LinuxPlatform/openemu_cover_flow.h"
#include "../../Native/LinuxPlatform/openemu_scroll_fade.h"
#include <luma-ui.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static OELinuxUI *ui;
static GtkWindow *window;
static unsigned step, ticks, frames, failures;
static int phase, target, captured;
static double anchor_y = NAN;
static FILE *log_file;

static GtkWidget *find(GtkWidget *widget, GType type) {
    if (g_type_is_a(G_OBJECT_TYPE(widget), type)) return widget;
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c; c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *found = find(c, type);
        if (found) return found;
    }
    return NULL;
}
static GtkWidget *with_tooltip(GtkWidget *widget, const char *tooltip) {
    if (g_strcmp0(gtk_widget_get_tooltip_text(widget), tooltip) == 0) return widget;
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c; c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *found = with_tooltip(c, tooltip);
        if (found) return found;
    }
    return NULL;
}
static GtkWidget *with_class(GtkWidget *widget, const char *css) {
    if (gtk_widget_get_mapped(widget) && gtk_widget_has_css_class(widget, css)) return widget;
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c; c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *found = with_class(c, css);
        if (found) return found;
    }
    return NULL;
}
static void collect(GtkWidget *widget, const char *css, GPtrArray *out) {
    if (!gtk_widget_get_mapped(widget)) return;
    if (gtk_widget_has_css_class(widget, css)) { g_ptr_array_add(out, widget); return; }
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c; c = gtk_widget_get_next_sibling(c)) collect(c, css, out);
}
static void dump_walk(GtkWidget *widget, GtkWidget *root, int depth, GString *out) {
    if (!gtk_widget_get_mapped(widget)) return;
    graphene_rect_t b;
    if (gtk_widget_compute_bounds(widget, root, &b)) {
        char **classes = gtk_widget_get_css_classes(widget);
        char *joined = g_strjoinv(".", classes);
        g_strfreev(classes);
        g_string_append_printf(out, "%*s%s[%s] .%s %.0f,%.0f %.0fx%.0f", depth * 2, "", G_OBJECT_TYPE_NAME(widget),
            gtk_widget_get_css_name(widget), joined, b.origin.x, b.origin.y, b.size.width, b.size.height);
        g_free(joined);
        if (GTK_IS_LABEL(widget))
            g_string_append_printf(out, " text=\"%.40s\"", gtk_label_get_text(GTK_LABEL(widget)));
        g_string_append_c(out, '\n');
    }
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c; c = gtk_widget_get_next_sibling(c))
        dump_walk(c, root, depth + 1, out);
}
static gboolean capture(const char *name) {
    const char *directory = g_getenv("DEV_ARTIFACT_DIR");
    const char *suffix = g_getenv("OE_VISUAL_DARK") ? "-dark" : "-light";
    char *file = g_strdup_printf("%s%s.png", name, suffix), *tree = g_strdup_printf("%s%s.tree.txt", name, suffix);
    char *path = g_build_filename(directory, file, NULL), *tree_path = g_build_filename(directory, tree, NULL);
    GString *out = g_string_new(NULL);
    dump_walk(GTK_WIDGET(window), GTK_WIDGET(window), 0, out);
    assert(g_file_set_contents(tree_path, out->str, (gssize)out->len, NULL));
    g_string_free(out, TRUE);
    GdkPaintable *paintable = gtk_widget_paintable_new(GTK_WIDGET(window));
    GtkSnapshot *snapshot = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(snapshot), gtk_widget_get_width(GTK_WIDGET(window)),
        gtk_widget_get_height(GTK_WIDGET(window)));
    GskRenderNode *node = gtk_snapshot_free_to_node(snapshot);
    gboolean ok = node != NULL;
    if (ok) {
        GdkTexture *texture = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(window)), node, NULL);
        assert(texture && gdk_texture_save_to_png(texture, path));
        g_object_unref(texture);
        gsk_render_node_unref(node);
        printf("Captured %s\n", file);
    }
    g_object_unref(paintable);
    g_free(file); g_free(tree); g_free(path); g_free(tree_path);
    return ok;
}
/* The scroll-edge fade around the scroller on screen, and its scroller's adjustment. */
static OEScrollFade *shown_fade(GtkWidget *widget) {
    if (!gtk_widget_get_mapped(widget)) return NULL;
    if (OE_IS_SCROLL_FADE(widget)) return OE_SCROLL_FADE(widget);
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c; c = gtk_widget_get_next_sibling(c)) {
        OEScrollFade *found = shown_fade(c);
        if (found) return found;
    }
    return NULL;
}
static GtkAdjustment *fade_adjustment(OEScrollFade *fade) {
    return gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(gtk_widget_get_first_child(GTK_WIDGET(fade))));
}
static LumaModeSwitch *view_modes(GtkWidget *widget) {
    if (LUMA_IS_MODE_SWITCH(widget)) {
        const char *key = luma_mode_switch_get_current(LUMA_MODE_SWITCH(widget));
        if (g_strcmp0(key, "grid") == 0 || g_strcmp0(key, "list") == 0 || g_strcmp0(key, "flow") == 0)
            return LUMA_MODE_SWITCH(widget);
    }
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c; c = gtk_widget_get_next_sibling(c)) {
        LumaModeSwitch *found = view_modes(c);
        if (found) return found;
    }
    return NULL;
}
static void choose_view(const char *key) {
    LumaModeSwitch *modes = view_modes(GTK_WIDGET(window));
    assert(modes);
    luma_mode_switch_set_current(modes, key);
    g_signal_emit_by_name(modes, "changed", key);
}
static unsigned decoded(GtkWidget *widget) {
    unsigned count = GTK_IS_PICTURE(widget) && gtk_picture_get_paintable(GTK_PICTURE(widget)) && gtk_widget_get_mapped(widget);
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c; c = gtk_widget_get_next_sibling(c)) count += decoded(c);
    return count;
}
static GtkRange *size_range(void) {
    GtkWidget *button = with_tooltip(GTK_WIDGET(window), "Cover size");
    assert(button);
    GtkWidget *scale = find(GTK_WIDGET(window), GTK_TYPE_SCALE);
    if (!scale) { g_signal_emit_by_name(button, "clicked"); return NULL; }
    return GTK_RANGE(scale);
}
static void set_size(int value) {
    GtkRange *range = size_range();
    if (!range) range = size_range();
    assert(range);
    gtk_range_set_value(range, value);
}
static void fold(void) {
    luma_action_center_fold(LUMA_ACTION_CENTER(find(GTK_WIDGET(window), LUMA_TYPE_ACTION_CENTER)));
}
/* A box's square budget: portrait boxes take its height, landscape ones its width. */
static void expected_art(int budget, double ratio, int *width, int *height) {
    *height = ratio >= 1 ? budget : (int)(budget * ratio + .5);
    *width = ratio >= 1 ? (int)(budget / ratio + .5) : budget;
}
static double ratio_of(GtkWidget *art) {
    GtkWidget *picture = find(art, GTK_TYPE_PICTURE);
    GdkPaintable *paintable = picture ? gtk_picture_get_paintable(GTK_PICTURE(picture)) : NULL;
    if (!paintable || gdk_paintable_get_intrinsic_width(paintable) <= 0) return -1;
    return CLAMP((double)gdk_paintable_get_intrinsic_height(paintable) / gdk_paintable_get_intrinsic_width(paintable), .5, 1.6);
}
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL frame %u: ", frames); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

/* Every visible card matches the slider on the same painted frame: art at its box,
 * the picture inside the art (never cropped by an older, larger request), no
 * overlap between neighbours. */
static void check_cards(int budget, const char *view) {
    GPtrArray *cards = g_ptr_array_new();
    collect(GTK_WIDGET(window), "game-card", cards);
    CHECK(cards->len > 0, "%s: no cards", view);
    GtkWidget *scroller = cards->len ? gtk_widget_get_ancestor(g_ptr_array_index(cards, 0), GTK_TYPE_SCROLLED_WINDOW) : NULL;
    graphene_rect_t port = {0};
    if (scroller) assert(gtk_widget_compute_bounds(scroller, GTK_WIDGET(window), &port));
    int columns = 0;
    double first_row = -1, title_y = 0;
    for (guint i = 0; i < cards->len; i++) {
        GtkWidget *card = g_ptr_array_index(cards, i);
        GtkWidget *art = g_object_get_data(G_OBJECT(card), "oe-artwork-stack");
        graphene_rect_t a, c, p;
        assert(gtk_widget_compute_bounds(card, GTK_WIDGET(window), &c));
        assert(gtk_widget_compute_bounds(art, GTK_WIDGET(window), &a));
        if (c.origin.y + c.size.height < port.origin.y || c.origin.y > port.origin.y + port.size.height) continue;
        const double floor_y = c.origin.y + c.size.height;
        if (first_row < 0) first_row = floor_y;
        if (fabs(floor_y - first_row) < 1) {
            /* One row, one title line, rated or not. */
            graphene_rect_t t;
            assert(gtk_widget_compute_bounds(g_object_get_data(G_OBJECT(card), "oe-title"), GTK_WIDGET(window), &t));
            if (columns == 0) title_y = t.origin.y;
            CHECK(fabs(t.origin.y - title_y) < 1, "%s card %u title at %.0f, row's at %.0f", view, i, t.origin.y, title_y);
            columns++;
        }
        {
            /* No chin: with games rated, every card shows its stars line and ends there,
             * its padding below the same as at its sides. */
            GtkWidget *title = g_object_get_data(G_OBJECT(card), "oe-title"), *rating = g_object_get_data(G_OBJECT(card), "oe-rating");
            graphene_rect_t own, t, r;
            CHECK(gtk_widget_get_visible(rating), "%s card %u: no stars line though games are rated", view, i);
            assert(gtk_widget_compute_bounds(card, card, &own) && gtk_widget_compute_bounds(title, card, &t) &&
                   gtk_widget_compute_bounds(rating, card, &r));
            const double below = own.origin.y + own.size.height - (r.origin.y + r.size.height), side = t.origin.x - own.origin.x;
            CHECK(side > 0 && fabs(below - side) <= 1, "%s card %u: %.0f px under its stars, %.0f at its sides", view, i, below, side);
        }
        GtkWidget *well = g_object_get_data(G_OBJECT(card), "oe-art-well");
        CHECK(abs(gtk_widget_get_width(well) - budget) <= 1, "%s card %u well %d, slider %d", view, i, gtk_widget_get_width(well), budget);
        double ratio = ratio_of(art);
        if (ratio > 0) {
            int w, h;
            expected_art(budget, ratio, &w, &h);
            CHECK(abs((int)a.size.width - w) <= 1 && abs((int)a.size.height - h) <= 1,
                "%s card %u art %.0fx%.0f, expected %dx%d", view, i, a.size.width, a.size.height, w, h);
            GtkWidget *picture = find(art, GTK_TYPE_PICTURE);
            assert(gtk_widget_compute_bounds(picture, GTK_WIDGET(window), &p));
            CHECK(p.size.width <= a.size.width + 1 && p.size.height <= a.size.height + 1,
                "%s card %u picture %.0fx%.0f cropped by art %.0fx%.0f", view, i, p.size.width, p.size.height, a.size.width, a.size.height);
        }
        for (guint j = 0; j < i; j++) {
            graphene_rect_t o, overlap;
            assert(gtk_widget_compute_bounds(g_ptr_array_index(cards, j), GTK_WIDGET(window), &o));
            if (graphene_rect_intersection(&c, &o, &overlap))
                CHECK(overlap.size.width < 1 || overlap.size.height < 1, "%s cards %u and %u overlap %.0fx%.0f", view, i, j,
                    overlap.size.width, overlap.size.height);
        }
    }
    const int island = (int)port.size.width;
    fprintf(log_file, "%s frame %u slider %d columns %d island %d\n", view, frames, budget, columns, island);
    g_ptr_array_unref(cards);
}
static double selected_y(void) {
    GPtrArray *cards = g_ptr_array_new();
    collect(GTK_WIDGET(window), "game-card", cards);
    double y = NAN;
    for (guint i = 0; i < cards->len; i++) {
        GtkWidget *card = g_ptr_array_index(cards, i);
        GtkWidget *host = gtk_widget_get_parent(card);
        if (host && gtk_widget_get_state_flags(host) & GTK_STATE_FLAG_SELECTED) {
            graphene_rect_t b;
            GtkWidget *scroller = gtk_widget_get_ancestor(card, GTK_TYPE_SCROLLED_WINDOW);
            assert(gtk_widget_compute_bounds(card, scroller, &b));
            y = b.origin.y;
        }
    }
    g_ptr_array_unref(cards);
    return y;
}
static GtkAdjustment *grid_adjustment(void) {
    GtkWidget *card = with_class(GTK_WIDGET(window), "game-card");
    GtkWidget *scroller = card ? gtk_widget_get_ancestor(card, GTK_TYPE_SCROLLED_WINDOW) : NULL;
    return scroller ? gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller)) : NULL;
}
#ifndef OE_REPRO
int oe_linux_ui_list_thumbnail_size(int grid_budget);
#else
static int oe_linux_ui_list_thumbnail_size(int budget) { (void)budget; return 38; }
#define oe_cover_flow_get_focus_size(flow, w, h) (*(w) = *(h) = 0)
#define oe_cover_flow_get_budget(flow) 0
#define oe_cover_flow_get_position(flow) 13.0
#endif
static void check_list(int budget) {
    GPtrArray *rows = g_ptr_array_new();
    collect(GTK_WIDGET(window), "game-list-row", rows);
    CHECK(rows->len > 0, "list: no rows");
    for (guint i = 0; i < rows->len; i++) {
        GtkWidget *row = g_ptr_array_index(rows, i);
        GtkWidget *art = find(row, GTK_TYPE_STACK);
        const int thumb = oe_linux_ui_list_thumbnail_size(budget);
        int w = gtk_widget_get_width(art), h = gtk_widget_get_height(art);
        CHECK(MAX(w, h) <= thumb + 1 && MAX(w, h) >= thumb - 1, "list row %u art %dx%d, thumbnail %d", i, w, h, thumb);
        CHECK(gtk_widget_get_height(row) >= thumb, "list row %u height %d under thumbnail %d", i, gtk_widget_get_height(row), thumb);
        if (i == 0) fprintf(log_file, "list frame %u slider %d thumbnail %d row %d\n", frames, budget, thumb, gtk_widget_get_height(row));
    }
    g_ptr_array_unref(rows);
}
static void check_flow(int budget) {
    GtkWidget *flow = with_class(GTK_WIDGET(window), "cover-flow");
    CHECK(flow != NULL, "flow: no cover flow");
    if (!flow) return;
    int width = 0, height = 0;
    oe_cover_flow_get_focus_size(flow, &width, &height);
    const int budget_px = oe_cover_flow_get_budget(flow);
    CHECK(MAX(width, height) <= budget_px + 1, "flow focus %dx%d over budget %d", width, height, budget_px);
    CHECK(height <= gtk_widget_get_height(flow), "flow focus taller than its stage");
    fprintf(log_file, "flow frame %u slider %d budget %d focus %dx%d stage %dx%d\n", frames, budget, budget_px, width, height,
        gtk_widget_get_width(flow), gtk_widget_get_height(flow));
}

/* Phases driven from the frame clock: one slider step per painted frame. */
enum { IDLE, GRID_SHRINK, GRID_GROW, SECTIONS_SHRINK, SECTIONS_GROW, LIST_SWEEP, FLOW_SWEEP };
static const char *phase_names[] = {"idle", "grid", "grid", "sections", "sections", "list", "flow"};
static void after_paint(GdkFrameClock *clock, gpointer data) {
    (void)clock; (void)data;
    if (phase == IDLE) return;
    GtkRange *range = GTK_RANGE(find(GTK_WIDGET(window), GTK_TYPE_SCALE));
    if (!range) return;
    frames++;
    const int value = (int)(gtk_range_get_value(range) + .5);
    if (phase == LIST_SWEEP) check_list(value);
    else if (phase == FLOW_SWEEP) check_flow(value);
    else {
        check_cards(value, phase_names[phase]);
        GtkAdjustment *adjustment = grid_adjustment();
        double y = selected_y();
        if (!isnan(anchor_y) && !isnan(y) && adjustment && gtk_adjustment_get_value(adjustment) > 0 &&
            gtk_adjustment_get_value(adjustment) < gtk_adjustment_get_upper(adjustment) - gtk_adjustment_get_page_size(adjustment) - 1)
            CHECK(fabs(y - anchor_y) <= 2, "%s selected game moved from y %.0f to %.0f", phase_names[phase], anchor_y, y);
        fprintf(log_file, "  selected y %.0f anchor %.0f scroll %.0f/%.0f page %.0f\n", y, anchor_y,
            adjustment ? gtk_adjustment_get_value(adjustment) : -1, adjustment ? gtk_adjustment_get_upper(adjustment) : -1,
            adjustment ? gtk_adjustment_get_page_size(adjustment) : -1);
    }
    if (value == 150 && (phase == GRID_SHRINK || phase == SECTIONS_SHRINK))
        capture(phase == GRID_SHRINK ? "grid-shrinking" : "sections-shrinking");
    const gboolean shrinking = phase == GRID_SHRINK || phase == SECTIONS_SHRINK || (phase >= LIST_SWEEP && target < value);
    int next = shrinking ? value - 6 : value + 6;
    if ((shrinking && next < target) || (!shrinking && next > target)) next = target;
    if (value == target) { phase = IDLE; return; }
    gtk_range_set_value(range, next);
}

static char *synthetic_cover(const char *name, int width, int height, guint32 color, guint32 band) {
    char *path = g_build_filename(g_getenv("XDG_CACHE_HOME"), name, NULL);
    GdkPixbuf *pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, width, height);
    gdk_pixbuf_fill(pixbuf, color);
    GdkPixbuf *top = gdk_pixbuf_new_subpixbuf(pixbuf, 0, 0, width, height / 7);
    gdk_pixbuf_fill(top, band);
    g_object_unref(top);
    GdkPixbuf *art = gdk_pixbuf_new_subpixbuf(pixbuf, width / 8, height / 3, width * 3 / 4, height / 3);
    gdk_pixbuf_fill(art, band ^ 0x30303000);
    g_object_unref(art);
    assert(gdk_pixbuf_save(pixbuf, path, "png", NULL, NULL));
    g_object_unref(pixbuf);
    return path;
}

static gboolean check(gpointer unused) {
    (void)unused;
    assert(++ticks < 900);
    if (!window) {
        for (GList *i = gtk_application_get_windows(GTK_APPLICATION(g_application_get_default())); i; i = i->next)
            if (gtk_widget_has_css_class(i->data, "openemu-library")) window = i->data;
        if (!window) return G_SOURCE_CONTINUE;
        gtk_window_set_default_size(window, 1180, 740);
        g_signal_connect(gtk_widget_get_frame_clock(GTK_WIDGET(window)), "after-paint", G_CALLBACK(after_paint), NULL);
        return G_SOURCE_CONTINUE;
    }
    if (phase != IDLE) return G_SOURCE_CONTINUE;
    GtkRange *range = NULL;
    switch (step) {
    case 0: {
        /* Thirty games over three box shapes: portrait NES, landscape SNES, square GBA. */
        static const char *systems[] = {"Nintendo (NES)", "Super Nintendo (SNES)", "Game Boy Advance"};
        static const char *titles[] = {"Atlas Quest", "Pocket Circuit", "River Crossing", "Skyward Trail", "Lantern Keep",
            "Moonlit Harbor", "Copper Canyon", "Glass Garden", "Iron Meadow", "Northern Lights"};
        static const guint32 colors[] = {0x2f5d7cff, 0x8a3b2eff, 0x3f6b3aff, 0x6a4c93ff, 0xb8862bff};
        OELinuxUIGame games[30];
        char *paths[30], ids[30][24], names[30][64];
        for (unsigned i = 0; i < 30; i++) {
            const unsigned s = i % 3;
            const int w = s == 0 ? 140 : s == 1 ? 200 : 160, h = s == 0 ? 196 : s == 1 ? 144 : 160;
            char *file = g_strdup_printf("cover-%u.png", i);
            paths[i] = i == 7 ? NULL : synthetic_cover(file, w, h, colors[i % 5], 0xe8e2d0ff);
            g_free(file);
            snprintf(ids[i], sizeof ids[i], "game-%02u", i);
            snprintf(names[i], sizeof names[i], "%s %u", titles[i % 10], i / 10 + 1);
            games[i] = (OELinuxUIGame){.identifier = ids[i], .title = names[i], .system_name = systems[s],
                .artwork_path = paths[i], .last_played = i % 4 == 0 ? "Yesterday" : "Never", .rating = i % 6};
        }
        assert(oe_linux_ui_set_games(ui, games, 30));
        for (unsigned i = 0; i < 30; i++) g_free(paths[i]);
        step++;
        break;
    }
    case 1:
        if (decoded(GTK_WIDGET(window)) < 6) break;
        /* Sections first (All Games): select a game in the middle, scroll it into view. */
        range = size_range();
        if (!range) break;
        gtk_range_set_value(range, 240);
        step++;
        break;
    case 2: {
        if (++captured < 4) break;
        captured = 0;
        GPtrArray *cards = g_ptr_array_new();
        collect(GTK_WIDGET(window), "game-card", cards);
        assert(cards->len >= 4);
        GtkWidget *card = g_ptr_array_index(cards, cards->len / 2);
        GtkWidget *host = gtk_widget_get_parent(card);
        if (GTK_IS_FLOW_BOX_CHILD(host)) {
            GtkFlowBox *box = GTK_FLOW_BOX(gtk_widget_get_parent(host));
            gtk_flow_box_unselect_all(box);
            gtk_flow_box_select_child(box, GTK_FLOW_BOX_CHILD(host));
        }
        g_ptr_array_unref(cards);
        step++;
        break;
    }
    case 3: {
        if (++captured < 3) break;
        captured = 0;
        /* Bring the selected game to a third of the way down. */
        GtkAdjustment *adjustment = grid_adjustment();
        const double y = selected_y();
        assert(adjustment && !isnan(y));
        gtk_adjustment_set_value(adjustment, gtk_adjustment_get_value(adjustment) + y - gtk_adjustment_get_page_size(adjustment) / 3);
        step = 30;
        break;
    }
    case 30:
        if (++captured < 3) break;
        captured = 0;
        anchor_y = selected_y();
        printf("Sections: selected game at y %.0f before shrinking\n", anchor_y);
        target = 82; phase = SECTIONS_SHRINK; gtk_widget_queue_draw(GTK_WIDGET(window));
        step = 4;
        break;
    case 4:
        target = 240; phase = SECTIONS_GROW; gtk_widget_queue_draw(GTK_WIDGET(window));
        step++;
        break;
    case 5:
        /* One system: the plain GtkGridView. */
        oe_linux_ui_select_system(ui, "system-nes");
        step++;
        break;
    case 6: {
        if (++captured < 4) break;
        captured = 0;
        GtkGridView *grid = GTK_GRID_VIEW(find(GTK_WIDGET(window), GTK_TYPE_GRID_VIEW));
        GtkSelectionModel *model = gtk_grid_view_get_model(grid);
        const guint middle = g_list_model_get_n_items(G_LIST_MODEL(model)) / 2;
        gtk_selection_model_select_item(model, middle, TRUE);
        gtk_grid_view_scroll_to(grid, middle, GTK_LIST_SCROLL_NONE, NULL);
        step++;
        break;
    }
    case 7:
        if (++captured < 3) break;
        captured = 0;
        anchor_y = selected_y();
        printf("Grid: selected game at y %.0f before shrinking\n", anchor_y);
        target = 82; phase = GRID_SHRINK; gtk_widget_queue_draw(GTK_WIDGET(window));
        step++;
        break;
    case 8:
        target = 240; phase = GRID_GROW; gtk_widget_queue_draw(GTK_WIDGET(window));
        step++;
        break;
    case 9:
        anchor_y = NAN;
        {
            GtkWidget *nav = find(GTK_WIDGET(window), LUMA_TYPE_NAVIGATION_SIDEBAR);
            GtkListBox *list = luma_navigation_sidebar_get_list(LUMA_NAVIGATION_SIDEBAR(nav));
            gtk_list_box_select_row(list, gtk_list_box_get_row_at_index(list, 1));
        }
#ifdef OE_REPRO
        step = 99;
        break;
#endif
        range = size_range();
        if (range) gtk_range_set_value(range, 132);
        choose_view("list");
        step++;
        break;
    case 10:
        if (++captured < 4) break;
        captured = 0;
        range = size_range();
        if (!range) break;
        assert(gtk_widget_get_sensitive(GTK_WIDGET(range)));
        target = 240; phase = LIST_SWEEP; gtk_widget_queue_draw(GTK_WIDGET(window));
        step++;
        break;
    case 11:
        target = 82; phase = LIST_SWEEP; gtk_widget_queue_draw(GTK_WIDGET(window));
        step++;
        break;
    case 12:
        range = size_range();
        if (range) gtk_range_set_value(range, 132);
        choose_view("flow");
        step++;
        break;
    case 13:
        if (++captured < 4) break;
        captured = 0;
        target = 240; phase = FLOW_SWEEP; gtk_widget_queue_draw(GTK_WIDGET(window));
        step++;
        break;
    case 14:
        target = 82; phase = FLOW_SWEEP; gtk_widget_queue_draw(GTK_WIDGET(window));
        step++;
        break;
    case 15: {
        set_size(132);
        fold();
        GtkSelectionModel *model = gtk_grid_view_get_model(GTK_GRID_VIEW(find(GTK_WIDGET(window), GTK_TYPE_GRID_VIEW)));
        gtk_selection_model_select_item(model, 13, TRUE);
        step++;
        break;
    }
    case 16:
        if (++captured == 2) capture("flow-moving");
        if (captured < 6) break;
        {
            GtkWidget *flow = with_class(GTK_WIDGET(window), "cover-flow");
            if (flow && fabs(oe_cover_flow_get_position(flow) - 13) >= .01 && captured < 60) break;
            captured = 0;
            printf("Cover Flow at %.3f\n", flow ? oe_cover_flow_get_position(flow) : -1);
            assert(flow && fabs(oe_cover_flow_get_position(flow) - 13) < .01);
        }
        capture("flow-desktop");
        {
            /* Arrow focus (keyboard and controllers) walks the covers and moves the
             * shared selection with it. */
            GtkWidget *flow = with_class(GTK_WIDGET(window), "cover-flow");
            GtkSelectionModel *model = gtk_grid_view_get_model(GTK_GRID_VIEW(find(GTK_WIDGET(window), GTK_TYPE_GRID_VIEW)));
            gtk_widget_grab_focus(flow);
            assert(gtk_widget_child_focus(flow, GTK_DIR_RIGHT));
            assert(gtk_selection_model_is_selected(model, 14));
            assert(gtk_widget_child_focus(flow, GTK_DIR_LEFT));
            assert(gtk_selection_model_is_selected(model, 13));
            assert(!gtk_widget_child_focus(flow, GTK_DIR_DOWN));
        }
        gtk_window_set_default_size(window, 360, 780);
        step++;
        break;
    case 17:
        if (++captured < 6) break;
        captured = 0;
        capture("flow-phone");
        gtk_window_set_default_size(window, 768, 1024);
        step++;
        break;
    case 18:
        if (++captured < 6) break;
        captured = 0;
        capture("flow-tablet");
        gtk_window_set_default_size(window, 1180, 740);
        set_size(200);
        fold();
        choose_view("list");
        step++;
        break;
    case 19:
        if (++captured < 6) break;
        captured = 0;
        capture("list-large");
        set_size(82);
        fold();
        step++;
        break;
    case 20:
        if (++captured < 6) break;
        captured = 0;
        capture("list-small");
        set_size(132);
        fold();
        choose_view("grid");
        step++;
        break;
    case 21:
        if (++captured < 6) break;
        captured = 0;
        capture("sections-default");
        step++;
        break;
    case 22: {
        /* Scroll-edge fade: none at an end of the content, full past it, and in
         * between as the content nears the edge, never switched on or off. */
        OEScrollFade *fade = shown_fade(GTK_WIDGET(window));
        assert(fade);
        GtkAdjustment *adjustment = fade_adjustment(fade);
        gtk_adjustment_set_value(adjustment, gtk_adjustment_get_lower(adjustment));
        printf("Fade at the top: top %.2f bottom %.2f\n", oe_scroll_fade_get_top(fade), oe_scroll_fade_get_bottom(fade));
        assert(oe_scroll_fade_get_top(fade) == 0 && oe_scroll_fade_get_bottom(fade) == 1);
        gtk_adjustment_set_value(adjustment, 12);
        assert(fabs(oe_scroll_fade_get_top(fade) - 12.0 / 32) < .01);
        gtk_adjustment_set_value(adjustment, (gtk_adjustment_get_upper(adjustment) - gtk_adjustment_get_page_size(adjustment)) / 2);
        assert(oe_scroll_fade_get_top(fade) == 1 && oe_scroll_fade_get_bottom(fade) == 1);
        step++;
        break;
    }
    case 23: {
        if (++captured < 6) break;
        captured = 0;
        capture("library-scrolled");
        OEScrollFade *fade = shown_fade(GTK_WIDGET(window));
        GtkAdjustment *adjustment = fade_adjustment(fade);
        gtk_adjustment_set_value(adjustment, gtk_adjustment_get_upper(adjustment));
        assert(oe_scroll_fade_get_top(fade) == 1 && oe_scroll_fade_get_bottom(fade) == 0);
        /* Every library layout with a scroller carries it. */
        choose_view("list");
        step++;
        break;
    }
    case 24: {
        if (++captured < 6) break;
        captured = 0;
        OEScrollFade *fade = shown_fade(GTK_WIDGET(window));
        assert(fade);
        GtkAdjustment *adjustment = fade_adjustment(fade);
        gtk_adjustment_set_value(adjustment, 40);
        const double value = gtk_adjustment_get_value(adjustment);
        printf("List fade at %.0f: top %.2f\n", value, oe_scroll_fade_get_top(fade));
        assert(fabs(oe_scroll_fade_get_top(fade) - fmin(value / 32, 1)) < .01);
        step++;
        break;
    }
    case 25:
        if (++captured < 6) break;
        captured = 0;
        capture("list-scrolled");
        choose_view("grid");
        step++;
        break;
    default:
        printf("Resize checks: %u frames, %u failures\n", frames, failures);
        fclose(log_file);
        assert(failures == 0);
        oe_linux_ui_quit(ui);
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    g_log_set_always_fatal(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);
    if (g_getenv("OE_VISUAL_DARK")) {
        adw_init();
        GSettings *interface = g_settings_new("org.gnome.desktop.interface");
        assert(g_settings_set_string(interface, "color-scheme", "prefer-dark"));
        g_object_unref(interface);
    }
    char *log_path = g_build_filename(g_getenv("DEV_ARTIFACT_DIR"), g_getenv("OE_VISUAL_DARK") ? "resize-dark.log" : "resize-light.log", NULL);
    log_file = fopen(log_path, "w");
    assert(log_file);
    g_free(log_path);
    ui = oe_linux_ui_create("io.github.nmcmil.OpenLator.LibraryViewsDiagnostic");
    assert(ui);
    OELinuxUISidebarItem rows[] = {{.identifier = "system-nes", .name = "Nintendo (NES)", .game_count = 10},
        {.identifier = "system-snes", .name = "Super Nintendo (SNES)", .game_count = 10},
        {.identifier = "system-gba", .name = "Game Boy Advance", .game_count = 10}};
    assert(oe_linux_ui_set_systems(ui, rows, G_N_ELEMENTS(rows)));
    g_timeout_add(150, check, NULL);
    assert(oe_linux_ui_run(ui) == 0);
    oe_linux_ui_destroy(ui);
    puts("Library views: cover size in every view, continuous resize both ways");
}
