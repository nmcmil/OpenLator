// SPDX-License-Identifier: BSD-3-Clause
#include "openlator_ui.h"
#include <epoxy/gl.h>
#include <gtk/gtk.h>
#include <adwaita.h>
#include <luma-ui.h>
#include <assert.h>
#include <execinfo.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

static OELinuxUI *ui;
static unsigned attempts;
static int finished;

static unsigned key_count;
static unsigned polls;
static unsigned polls_before_hide;
static void polled(void *context, double monotonic) {
    (void)context;
    assert(monotonic > 0);
    polls++;
}
static int is_bound(void *context, uint32_t key) {
    (void)context;
    return key == GDK_KEY_d || key == GDK_KEY_F6;
}
static void key_received(void *context, uint32_t key, uint32_t code, uint32_t modifiers, int pressed) {
    (void)context; (void)code; (void)modifiers;
    assert(key == GDK_KEY_d || key == GDK_KEY_F6);
    if (pressed) key_count++;
}
static void check_keyboard(GtkWidget *window) {
    GListModel *controllers = gtk_widget_observe_controllers(window);
    gboolean exercised = FALSE;
    for (guint i = 0; i < g_list_model_get_n_items(controllers); i++) {
        GtkEventController *controller = g_list_model_get_item(controllers, i);
        if (GTK_IS_EVENT_CONTROLLER_KEY(controller) && g_signal_handler_find(
                controller, G_SIGNAL_MATCH_ID | G_SIGNAL_MATCH_DATA,
                g_signal_lookup("key-pressed", GTK_TYPE_EVENT_CONTROLLER_KEY),
                0, NULL, NULL, ui) != 0) {
            gboolean handled = FALSE;
            g_signal_emit_by_name(controller, "key-pressed", GDK_KEY_d, 38u, 0, &handled);
            assert(handled && key_count == 1);
            g_signal_emit_by_name(controller, "key-pressed", GDK_KEY_F6, 72u, 0, &handled);
            assert(handled && key_count == 2);
            g_signal_emit_by_name(controller, "key-pressed", GDK_KEY_d, 38u, GDK_CONTROL_MASK, &handled);
            assert(!handled && key_count == 2);
            g_signal_emit_by_name(controller, "key-pressed", GDK_KEY_q, 24u, 0, &handled);
            assert(!handled && key_count == 2);
            AdwDialog *dialog = adw_alert_dialog_new("Diagnostic dialog", "Gameplay keys must not capture dialog input.");
            adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "close", "Close");
            adw_dialog_present(dialog, window);
            g_signal_emit_by_name(controller, "key-pressed", GDK_KEY_d, 38u, 0, &handled);
            assert(!handled && key_count == 2);
            adw_dialog_close(dialog);
            exercised = TRUE;
        }
        g_object_unref(controller);
    }
    g_object_unref(controllers);
    assert(exercised);
}

static GtkGLArea *find_area(GtkWidget *widget) {
    if (GTK_IS_GL_AREA(widget)) return GTK_GL_AREA(widget);
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child)) {
        GtkGLArea *area = find_area(child);
        if (area != NULL) return area;
    }
    return NULL;
}

static GtkWidget *find_class(GtkWidget *widget, const char *css) {
    if (gtk_widget_has_css_class(widget, css)) return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_class(child, css);
        if (found != NULL) return found;
    }
    return NULL;
}

static GtkWidget *find_label(GtkWidget *widget, const char *text) {
    if (GTK_IS_LABEL(widget) && g_strcmp0(gtk_label_get_text(GTK_LABEL(widget)), text) == 0) return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_label(child, text);
        if (found != NULL) return found;
    }
    return NULL;
}

/* Write @widget's window as a PNG into OE_TEST_SCREENSHOT_DIR, when set. A widget
 * paintable draws once the window has drawn a frame after it exists: FALSE until then. */
static gboolean screenshot(GtkWidget *widget, const char *name) {
    static GdkPaintable *paintable;
    static GtkWidget *painted;
    const char *directory = g_getenv("OE_TEST_SCREENSHOT_DIR");
    if (directory == NULL) return TRUE;
    GtkWidget *window = GTK_WIDGET(gtk_widget_get_root(widget));
    if (painted != window) {
        g_clear_object(&paintable);
        paintable = gtk_widget_paintable_new(window);
        painted = window;
        gtk_widget_queue_draw(window);
        return FALSE;
    }
    GtkSnapshot *snapshot = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, snapshot, gtk_widget_get_width(window), gtk_widget_get_height(window));
    GskRenderNode *node = gtk_snapshot_free_to_node(snapshot);
    if (node == NULL) {
        gtk_widget_queue_draw(window);
        return FALSE;
    }
    GdkTexture *texture = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(window)), node, NULL);
    char *path = g_build_filename(directory, name, NULL);
    assert(gdk_texture_save_to_png(texture, path));
    printf("screenshot %s (%dx%d)\n", path, gtk_widget_get_width(window), gtk_widget_get_height(window));
    g_free(path);
    g_object_unref(texture);
    gsk_render_node_unref(node);
    g_clear_object(&paintable);
    painted = NULL;
    return TRUE;
}

/* The game island holds the picture's aspect and the picture fills it (no band). */
static void check_island(GtkGLArea *area, double aspect, const char *when) {
    GtkWidget *window = GTK_WIDGET(gtk_widget_get_root(GTK_WIDGET(area)));
    GtkWidget *island = find_class(window, "openemu-game-island");
    assert(island != NULL);
    const int iw = gtk_widget_get_width(island), ih = gtk_widget_get_height(island);
    const int aw = gtk_widget_get_width(GTK_WIDGET(area)), ah = gtk_widget_get_height(GTK_WIDGET(area));
    printf("%s: window %dx%d island %dx%d picture %dx%d\n", when, gtk_widget_get_width(window),
           gtk_widget_get_height(window), iw, ih, aw, ah);
    assert(fabs((double)iw / ih - aspect) < 0.02);
    assert(iw - aw <= 2 && ih - ah <= 2);
}

static void render_and_read(GtkGLArea *area, uint8_t pixel[4]) {
    gtk_gl_area_make_current(area);
    gtk_gl_area_attach_buffers(area);
    gboolean handled = FALSE;
    g_signal_emit_by_name(area, "render", gtk_gl_area_get_context(area), &handled);
    assert(handled);
    const int scale = gtk_widget_get_scale_factor(GTK_WIDGET(area));
    glReadPixels(gtk_widget_get_width(GTK_WIDGET(area)) * scale / 2,
        gtk_widget_get_height(GTK_WIDGET(area)) * scale / 2,
        1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    assert(glGetError() == GL_NO_ERROR);
}

static gboolean check_renderer(gpointer unused) {
    (void)unused;
    assert(++attempts < 200);
    if (attempts == 1) {
        polls_before_hide = polls;
        GListModel *windows = gtk_window_get_toplevels();
        for (guint i = 0; i < g_list_model_get_n_items(windows); i++) {
            GtkWindow *window = g_list_model_get_item(windows, i);
            if (find_area(GTK_WIDGET(window)) == NULL) gtk_widget_set_visible(GTK_WIDGET(window), FALSE);
            g_object_unref(window);
        }
        oe_linux_ui_show_game(ui, "Renderer diagnostic");
        return G_SOURCE_CONTINUE;
    }
    GListModel *windows = gtk_window_get_toplevels();
    GtkGLArea *area = NULL;
    for (guint i = 0; i < g_list_model_get_n_items(windows); i++) {
        GtkWindow *window = g_list_model_get_item(windows, i);
        area = find_area(GTK_WIDGET(window));
        g_object_unref(window);
        if (area != NULL) break;
    }
    if (area == NULL || !gtk_widget_get_mapped(GTK_WIDGET(area)) ||
        gtk_widget_get_width(GTK_WIDGET(area)) == 0) return G_SOURCE_CONTINUE;
    assert(polls > polls_before_hide); /* hidden library must not stop device events */
    const GError *error = gtk_gl_area_get_error(area);
    if (error != NULL) g_error("Renderer failed: %s", error->message);
    const gboolean expect_es = g_strcmp0(g_getenv("OE_TEST_GL_API"), "gles") == 0;
    assert((gtk_gl_area_get_api(area) == GDK_GL_API_GLES) == expect_es);
    static int phase;
    static gint64 since;
    uint8_t source[16], pixel[4];
    if (phase == 0) {
        for (int i = 0; i < 4; i++) memcpy(source + i * 4, (uint8_t[]){17,137,241,255}, 4);
        assert(oe_linux_ui_present_rgba_frame(ui, source, 2, 2, 8, 1));
        render_and_read(area, pixel);
        assert(pixel[2] > pixel[1] && pixel[1] > pixel[0]);
        /* Same dimensions exercise the subimage path, then a resolution change
         * must recreate storage and show the new image without a GL error. */
        for (int i = 0; i < 4; i++) memcpy(source + i * 4, (uint8_t[]){241,17,17,255}, 4);
        assert(oe_linux_ui_present_rgba_frame(ui, source, 2, 2, 8, 1));
        render_and_read(area, pixel);
        assert(pixel[0] > pixel[1] && pixel[0] > pixel[2]);
        for (int i = 0; i < 4; i++) memcpy(source + i * 4, (uint8_t[]){17,241,17,255}, 4);
        assert(oe_linux_ui_present_rgba_frame(ui, source, 3, 1, 12, 1));
        render_and_read(area, pixel);
        assert(pixel[1] > pixel[0] && pixel[1] > pixel[2]);
    }
    GtkWindow *player = GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(area)));
    if (phase == 1) {
        /* A 4:3 game in a window of another shape: the island follows the picture. */
        check_island(area, 4.0 / 3.0, "4:3 in a 900x500 window");
        if (g_get_monotonic_time() - since < 700 * 1000) return G_SOURCE_CONTINUE;
        /* After the resize settles the window snaps to the picture. */
        GtkWidget *fit = gtk_widget_get_parent(find_class(GTK_WIDGET(player), "openemu-game-island"));
        printf("snapped: body %dx%d\n", gtk_widget_get_width(fit), gtk_widget_get_height(fit));
        assert(fabs((double)gtk_widget_get_width(fit) / gtk_widget_get_height(fit) - 4.0 / 3.0) < 0.02);
        check_island(area, 4.0 / 3.0, "snapped");
        if (!screenshot(GTK_WIDGET(area), "player-4x3.png")) return G_SOURCE_CONTINUE;
        uint8_t wide[4 * 3 * 2 * 4];
        for (int i = 0; i < 4 * 3 * 2; i++) memcpy(wide + i * 4, (uint8_t[]){200,60,60,255}, 4);
        assert(oe_linux_ui_present_rgba_frame(ui, wide, 6, 4, 24, 1.5));
        render_and_read(area, pixel);
        phase = 2;
        return G_SOURCE_CONTINUE;
    }
    if (phase == 2) {
        check_island(area, 1.5, "3:2 picture");
        oe_linux_ui_clear_frame(ui);
        render_and_read(area, pixel);
        assert(pixel[0] < 64 && pixel[1] < 64 && pixel[2] < 64);
        check_keyboard(GTK_WIDGET(player));
        /* The launch prompt: kit window sheet with the fix built in. */
        assert(oe_linux_ui_show_launch_prompt(ui, "Famicom Disk System BIOS needed",
            "Famicom Disk System games need the Disk System BIOS (disksys.rom, 8 KB). Choose your copy and OpenLator checks it before use.",
            NULL, "Browse…", 1, "launch\nbios\nNESGameCore:openemu.system.fds:disksys.rom", 1));
        phase = 3;
        return G_SOURCE_CONTINUE;
    }
    if (phase == 3 || phase == 5) {
        GListModel *windows = gtk_window_get_toplevels();
        GtkWidget *title = NULL, *sheet_window = NULL;
        for (guint i = 0; i < g_list_model_get_n_items(windows) && title == NULL; i++) {
            GtkWidget *window = g_list_model_get_item(windows, i);
            title = find_label(window, "Famicom Disk System BIOS needed");
            if (title != NULL) sheet_window = window;
            g_object_unref(window);
        }
        assert(title != NULL && find_label(sheet_window, "Browse…") != NULL);
        assert(luma_window_get_presented_sheet(GTK_WINDOW(sheet_window)) != NULL);
        /* An update with the result of a wrong file keeps the prompt and shows why. */
        assert(oe_linux_ui_show_launch_prompt(ui, "Famicom Disk System BIOS needed",
            "Famicom Disk System games need the Disk System BIOS (disksys.rom, 8 KB). Choose your copy and OpenLator checks it before use.",
            "bad.rom is not the Disk System BIOS (disksys.rom).", "Browse…", 1, "launch\nbios\nx", 0));
        assert(find_label(sheet_window, "bad.rom is not the Disk System BIOS (disksys.rom).") != NULL);
        if (phase == 3) since = g_get_monotonic_time();
        phase = 5;
        /* Past the sheet's 240 ms opening. */
        if (g_get_monotonic_time() - since < 500 * 1000) return G_SOURCE_CONTINUE;
        if (!screenshot(title, "launch-prompt.png")) return G_SOURCE_CONTINUE;
        oe_linux_ui_dismiss_launch_prompt(ui);
        assert(luma_window_get_presented_sheet(GTK_WINDOW(sheet_window)) == NULL);
        /* With none up, an update opens nothing. */
        assert(oe_linux_ui_show_launch_prompt(ui, "t", "m", NULL, "", 0, "", 0));
        assert(luma_window_get_presented_sheet(GTK_WINDOW(sheet_window)) == NULL);
        phase = 4;
    }
    if (phase == 0) {
        uint8_t four_three[4 * 3 * 4];
        for (int i = 0; i < 12; i++) memcpy(four_three + i * 4, (uint8_t[]){60,200,60,255}, 4);
        assert(oe_linux_ui_present_rgba_frame(ui, four_three, 4, 3, 16, 4.0 / 3.0));
        render_and_read(area, pixel);
        gtk_window_set_default_size(player, 900, 500);
        since = g_get_monotonic_time();
        phase = 1;
        return G_SOURCE_CONTINUE;
    }
    printf("%s renderer: shader, upload, subimage, resize and clear passed (%s)\n",
        expect_es ? "GLES" : "desktop GL", glGetString(GL_RENDERER));
    finished = 1;
    oe_linux_ui_quit(ui);
    return G_SOURCE_REMOVE;
}

static void critical_trace(const gchar *domain, GLogLevelFlags level, const gchar *message, gpointer data) {
    (void)data;
    void *frames[40];
    backtrace_symbols_fd(frames, backtrace(frames, 40), STDERR_FILENO);
    g_log_default_handler(domain, level, message, NULL);
}

int main(void) {
    g_log_set_handler("Gtk", G_LOG_LEVEL_CRITICAL, critical_trace, NULL);
    g_log_set_always_fatal(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);
    ui = oe_linux_ui_create("io.github.nmcmil.OpenLator.RendererDiagnostic");
    assert(ui != NULL);
    OELinuxUICallbacks callbacks = {.key_event = key_received, .key_is_bound = is_bound, .poll = polled};
    oe_linux_ui_set_callbacks(ui, &callbacks);
    oe_linux_ui_set_poll_interval(ui, 10);
    g_timeout_add(50, check_renderer, NULL);
    assert(oe_linux_ui_run(ui) == 0);
    assert(finished);
    oe_linux_ui_destroy(ui);
    return 0;
}
