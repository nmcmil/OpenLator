// SPDX-License-Identifier: BSD-3-Clause
#include "openemu_skin_editor.h"
#include <adwaita.h>
#include <luma-ui.h>
#include <string.h>

typedef struct Editor {
    OESkinEditorCommand command;
    void *context;
    GtkWidget *root, *preview_frame, *panel, *view;
    GtkWidget *title, *orientation, *undo, *redo, *parts;
    GtkWidget *part_box, *materials_box, *house_box;
    GtkStringList *part_ids;
    gboolean updating, narrow, landscape;
    char *selected;
} Editor;

static Editor *editor_of(GtkWidget *widget) {return g_object_get_data(G_OBJECT(widget), "oe-skin-editor");}
static void send(Editor *e, uint32_t command, const char *target, const char *key, const char *text, double x, double y) {
    if (!e->updating && e->command != NULL) e->command(e->context, command, target, key, text, x, y);
}
static void clear(GtkWidget *box) {
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(box)) != NULL) gtk_box_remove(GTK_BOX(box), child);
}
static GtkWidget *row(const char *label, GtkWidget *control) {
    GtkWidget *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget *name = gtk_label_new(label);
    gtk_label_set_xalign(GTK_LABEL(name), 0);
    gtk_widget_set_hexpand(name, TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
    luma_ui_apply_type(name, "body");
    gtk_box_append(GTK_BOX(line), name);
    gtk_widget_set_valign(control, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(line), control);
    gtk_accessible_update_property(GTK_ACCESSIBLE(control), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    return line;
}

/* ---------- Commands from controls ---------- */
static void on_view_edit(void *context, uint32_t command, const char *part, double x, double y) {
    Editor *e = context;
    uint32_t c = command == OE_SKIN_EDIT_SELECT ? OE_LINUX_UI_SKIN_EDIT_SELECT
               : command == OE_SKIN_EDIT_DRAG ? OE_LINUX_UI_SKIN_EDIT_DRAG : OE_LINUX_UI_SKIN_EDIT_DROP;
    send(e, c, part, NULL, NULL, x, y);
}
static void orientation_changed(GObject *control, Editor *e) {
    const char *key = luma_segmented_control_get_selected(LUMA_SEGMENTED_CONTROL(control));
    send(e, OE_LINUX_UI_SKIN_EDIT_ORIENTATION, NULL, NULL, NULL, g_strcmp0(key, "landscape") == 0, 0);
}
static void on_button(GtkButton *button, gpointer data) {
    Editor *e = data;
    uint32_t command = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "oe-command"));
    send(e, command, command == OE_LINUX_UI_SKIN_EDIT_RESET_PART ? e->selected : NULL, NULL, NULL, 0, 0);
}
static void on_part_picked(GObject *dropdown, GParamSpec *pspec, gpointer data) {
    (void)pspec;
    Editor *e = data;
    guint index = gtk_drop_down_get_selected(GTK_DROP_DOWN(dropdown));
    if (index == GTK_INVALID_LIST_POSITION || e->part_ids == NULL) return;
    send(e, OE_LINUX_UI_SKIN_EDIT_SELECT, gtk_string_list_get_string(e->part_ids, index), NULL, NULL, 0, 0);
}
static void on_number(GtkSpinButton *spin, gpointer data) {
    Editor *e = data;
    const char *key = g_object_get_data(G_OBJECT(spin), "oe-key");
    send(e, OE_LINUX_UI_SKIN_EDIT_FIELD, e->selected, key, NULL, gtk_spin_button_get_value(spin), 0);
}
static void on_slider(GtkRange *range, gpointer data) {
    Editor *e = data;
    GtkWidget *label = g_object_get_data(G_OBJECT(range), "oe-value");
    char text[32];
    g_snprintf(text, sizeof(text), "%.1f", gtk_range_get_value(range));
    gtk_label_set_text(GTK_LABEL(label), text);
    (void)e;
}
static void slider_commit(GtkGestureClick *gesture, int n, double x, double y, gpointer data) {
    (void)n; (void)x; (void)y;
    Editor *e = data;
    GtkWidget *range = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
    send(e, OE_LINUX_UI_SKIN_EDIT_HOUSE, g_object_get_data(G_OBJECT(range), "oe-profile"),
         g_object_get_data(G_OBJECT(range), "oe-key"), NULL, gtk_range_get_value(GTK_RANGE(range)), 0);
}
static void on_choice(GObject *dropdown, GParamSpec *pspec, gpointer data) {
    (void)pspec;
    Editor *e = data;
    GtkStringObject *item = gtk_drop_down_get_selected_item(GTK_DROP_DOWN(dropdown));
    if (item == NULL) return;
    const char *group = g_object_get_data(dropdown, "oe-group"), *key = g_object_get_data(dropdown, "oe-key");
    const char *value = gtk_string_object_get_string(item);
    if (g_strcmp0(group, "part") == 0) send(e, OE_LINUX_UI_SKIN_EDIT_PART_MATERIAL, e->selected, NULL, value, 0, 0);
    else send(e, OE_LINUX_UI_SKIN_EDIT_MATERIAL, NULL, key, value, 0, 0);
}
static void on_colour(GtkWidget *well, gpointer data) {
    Editor *e = data;
    const GdkRGBA *rgba = luma_color_well_get_rgba(LUMA_COLOR_WELL(well));
    if (rgba == NULL) return;
    char hex[8];
    g_snprintf(hex, sizeof(hex), "#%02x%02x%02x", (int)(rgba->red * 255 + .5), (int)(rgba->green * 255 + .5), (int)(rgba->blue * 255 + .5));
    const char *key = g_object_get_data(G_OBJECT(well), "oe-key");
    if (g_strcmp0(key, "print") == 0) send(e, OE_LINUX_UI_SKIN_EDIT_PRINT, NULL, NULL, hex, 0, 0);
    else send(e, OE_LINUX_UI_SKIN_EDIT_MATERIAL, NULL, key, hex, 0, 0);
}

/* LumaUI signals carry zero or one argument depending on the kit version; the
 * handler is picked from the signal's own description. */
static void orientation_0(GObject *control, gpointer data) {orientation_changed(control, data);}
static void orientation_1(GObject *control, gpointer arg, gpointer data) {(void)arg; orientation_changed(control, data);}
static void colour_0(GtkWidget *well, gpointer data) {on_colour(well, data);}
static void colour_1(GtkWidget *well, gpointer arg, gpointer data) {(void)arg; on_colour(well, data);}
static void connect_changed(gpointer object, const char *name, GCallback zero, GCallback one, gpointer data) {
    guint id = g_signal_lookup(name, G_OBJECT_TYPE(object));
    if (id == 0) return;
    GSignalQuery query;
    g_signal_query(id, &query);
    if (query.n_params == 0) g_signal_connect(object, name, zero, data);
    else if (query.n_params == 1) g_signal_connect(object, name, one, data);
}

/* ---------- Building rows ---------- */
static GtkWidget *choice(Editor *e, const OELinuxUISkinField *f) {
    char **items = g_strsplit(f->choices ? f->choices : "", "\n", -1);
    GtkStringList *list = gtk_string_list_new((const char *const *)items);
    GtkWidget *dropdown = gtk_drop_down_new(G_LIST_MODEL(list), NULL);
    for (guint i = 0; items[i]; i++) if (g_strcmp0(items[i], f->text) == 0) gtk_drop_down_set_selected(GTK_DROP_DOWN(dropdown), i);
    g_strfreev(items);
    g_object_set_data_full(G_OBJECT(dropdown), "oe-group", g_strdup(f->group), g_free);
    g_object_set_data_full(G_OBJECT(dropdown), "oe-key", g_strdup(f->key), g_free);
    g_signal_connect(dropdown, "notify::selected", G_CALLBACK(on_choice), e);
    return dropdown;
}
static GtkWidget *colour(Editor *e, const OELinuxUISkinField *f) {
    GtkWidget *well = luma_color_well_new();
    GdkRGBA rgba;
    if (f->text && gdk_rgba_parse(&rgba, f->text)) luma_color_well_set_rgba(LUMA_COLOR_WELL(well), &rgba);
    g_object_set_data_full(G_OBJECT(well), "oe-key", g_strdup(f->key), g_free);
    connect_changed(well, "color-changed", G_CALLBACK(colour_0), G_CALLBACK(colour_1), e);
    return well;
}
static void build(Editor *e, const OELinuxUISkinEditor *state) {
    clear(e->part_box); clear(e->materials_box); clear(e->house_box);
    GPtrArray *ids = g_ptr_array_new();
    guint selected_index = GTK_INVALID_LIST_POSITION;
    for (size_t i = 0; i < state->field_count; i++) {
        const OELinuxUISkinField *f = &state->fields[i];
        if (g_strcmp0(f->group, "parts") == 0) {
            if (g_strcmp0(f->key, state->selected) == 0) selected_index = ids->len;
            g_ptr_array_add(ids, (gpointer)f->key);
        }
    }
    g_ptr_array_add(ids, NULL);
    GtkStringList *list = gtk_string_list_new((const char *const *)ids->pdata);
    g_ptr_array_unref(ids);
    g_clear_object(&e->part_ids);
    e->part_ids = list;
    gtk_drop_down_set_model(GTK_DROP_DOWN(e->parts), G_LIST_MODEL(list));
    gtk_drop_down_set_selected(GTK_DROP_DOWN(e->parts), selected_index);
    GtkWidget *finish_for = NULL;
    for (size_t i = 0; i < state->field_count; i++) {
        const OELinuxUISkinField *f = &state->fields[i];
        if (g_strcmp0(f->group, "part") == 0) {
            if (f->kind == 3) {gtk_box_append(GTK_BOX(e->part_box), row(f->label, choice(e, f))); continue;}
            GtkWidget *spin = gtk_spin_button_new_with_range(f->minimum, f->maximum, f->step > 0 ? f->step : 1);
            gtk_spin_button_set_digits(GTK_SPIN_BUTTON(spin), f->step < 1 ? 1 : 0);
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), f->value);
            g_object_set_data_full(G_OBJECT(spin), "oe-key", g_strdup(f->key), g_free);
            g_signal_connect(spin, "value-changed", G_CALLBACK(on_number), e);
            gtk_box_append(GTK_BOX(e->part_box), row(f->label, spin));
        } else if (g_strcmp0(f->group, "materials") == 0) {
            if (f->kind == 2) {
                GtkWidget *line = row(f->label, colour(e, f));
                gtk_box_append(GTK_BOX(e->materials_box), line);
                finish_for = line;
            } else if (f->kind == 3 && finish_for != NULL) {
                gtk_box_append(GTK_BOX(finish_for), choice(e, f));
            }
        } else if (g_strcmp0(f->group, "house") == 0) {
            GtkWidget *scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, f->minimum, f->maximum, f->step);
            gtk_scale_set_draw_value(GTK_SCALE(scale), FALSE);
            gtk_range_set_value(GTK_RANGE(scale), f->value);
            gtk_widget_set_size_request(scale, 140, -1);
            GtkWidget *value = gtk_label_new(NULL);
            luma_ui_apply_type(value, "caption");
            gtk_label_set_width_chars(GTK_LABEL(value), 4);
            g_object_set_data(G_OBJECT(scale), "oe-value", value);
            g_object_set_data_full(G_OBJECT(scale), "oe-key", g_strdup(f->key), g_free);
            g_object_set_data_full(G_OBJECT(scale), "oe-profile", g_strdup(f->text), g_free);
            g_signal_connect(scale, "value-changed", G_CALLBACK(on_slider), e);
            on_slider(GTK_RANGE(scale), e);
            /* Committed on release, so one drag is one undo step and one render. */
            GtkGesture *release = gtk_gesture_click_new();
            gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(release), GTK_PHASE_CAPTURE);
            g_signal_connect(release, "released", G_CALLBACK(slider_commit), e);
            gtk_widget_add_controller(scale, GTK_EVENT_CONTROLLER(release));
            GtkWidget *pair = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
            gtk_box_append(GTK_BOX(pair), scale);
            gtk_box_append(GTK_BOX(pair), value);
            gtk_box_append(GTK_BOX(e->house_box), row(f->label, pair));
        }
    }
}

static GtkWidget *section(const char *title, GtkWidget *body, const char *note) {
    GtkWidget *s = luma_inspector_section_new(title);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    if (note != NULL) {
        GtkWidget *label = gtk_label_new(note);
        gtk_label_set_wrap(GTK_LABEL(label), TRUE);
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        luma_ui_apply_type_full(label, "caption", TRUE);
        gtk_box_append(GTK_BOX(box), label);
    }
    gtk_box_append(GTK_BOX(box), body);
    luma_inspector_section_set_child(LUMA_INSPECTOR_SECTION(s), box);
    luma_inspector_section_set_expanded(LUMA_INSPECTOR_SECTION(s), TRUE);
    return s;
}
static GtkWidget *command_button(Editor *e, const char *label, const char *icon, uint32_t command, const char *style) {
    /* Without a style it is an icon button and label is its accessible name. */
    GtkWidget *button = style ? luma_text_button_new(label, icon, style) : luma_icon_button_new(icon, label);
    g_object_set_data(G_OBJECT(button), "oe-command", GUINT_TO_POINTER(command));
    g_signal_connect(button, "clicked", G_CALLBACK(on_button), e);
    return button;
}
static gboolean shortcut(GtkWidget *widget, GVariant *args, gpointer data) {
    (void)args;
    Editor *e = editor_of(widget);
    if (e != NULL) send(e, GPOINTER_TO_UINT(data), NULL, NULL, NULL, 0, 0);
    return TRUE;
}
static void editor_free(gpointer data) {
    Editor *e = data;
    g_clear_object(&e->part_ids);
    g_free(e->selected);
    g_free(e);
}

GtkWidget *oe_skin_editor_new(OESkinEditorCommand command, void *context) {
    Editor *e = g_new0(Editor, 1);
    e->command = command; e->context = context;
    e->root = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(e->root, "oe-skin-editor");
    g_object_set_data_full(G_OBJECT(e->root), "oe-skin-editor", e, editor_free);

    e->view = oe_skin_view_new();
    oe_skin_view_set_editing(OE_SKIN_VIEW(e->view), TRUE);
    OESkinViewCallbacks callbacks = {.context = e, .edit = on_view_edit};
    oe_skin_view_set_callbacks(OE_SKIN_VIEW(e->view), &callbacks);
    e->preview_frame = luma_island_new(GTK_ORIENTATION_VERTICAL);
    gtk_widget_set_overflow(e->preview_frame, GTK_OVERFLOW_HIDDEN);
    gtk_widget_add_css_class(e->preview_frame, "embedded");
    gtk_widget_set_hexpand(e->preview_frame, TRUE);
    gtk_widget_set_vexpand(e->preview_frame, TRUE);
    gtk_box_append(GTK_BOX(e->preview_frame), e->view);
    gtk_box_append(GTK_BOX(e->root), e->preview_frame);

    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_start(content, 14); gtk_widget_set_margin_end(content, 14);
    gtk_widget_set_margin_top(content, 12); gtk_widget_set_margin_bottom(content, 16);
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    e->title = gtk_label_new("Skin");
    luma_ui_apply_type(e->title, "row-title");
    gtk_label_set_xalign(GTK_LABEL(e->title), 0);
    gtk_widget_set_hexpand(e->title, TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(e->title), PANGO_ELLIPSIZE_END);
    gtk_box_append(GTK_BOX(head), e->title);
    e->undo = command_button(e, "Undo", "undo", OE_LINUX_UI_SKIN_EDIT_UNDO, NULL);
    gtk_widget_set_tooltip_text(e->undo, "Undo");
    e->redo = command_button(e, "Redo", "redo", OE_LINUX_UI_SKIN_EDIT_REDO, NULL);
    gtk_widget_set_tooltip_text(e->redo, "Redo");
    gtk_box_append(GTK_BOX(head), e->undo);
    gtk_box_append(GTK_BOX(head), e->redo);
    gtk_box_append(GTK_BOX(content), head);
    e->orientation = luma_segmented_control_new();
    luma_segmented_control_append(LUMA_SEGMENTED_CONTROL(e->orientation), "portrait", "Portrait");
    luma_segmented_control_append(LUMA_SEGMENTED_CONTROL(e->orientation), "landscape", "Landscape");
    luma_segmented_control_set_selected(LUMA_SEGMENTED_CONTROL(e->orientation), "portrait");
    connect_changed(e->orientation, "selection-changed", G_CALLBACK(orientation_0), G_CALLBACK(orientation_1), e);
    gtk_box_append(GTK_BOX(content), e->orientation);
    e->parts = gtk_drop_down_new(NULL, NULL);
    g_signal_connect(e->parts, "notify::selected", G_CALLBACK(on_part_picked), e);
    gtk_box_append(GTK_BOX(content), row("Part", e->parts));

    e->part_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *part = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_append(GTK_BOX(part), e->part_box);
    gtk_box_append(GTK_BOX(part), command_button(e, "Reset Part", "rotate-ccw", OE_LINUX_UI_SKIN_EDIT_RESET_PART, "plain"));
    gtk_box_append(GTK_BOX(content), section("Part", part, "Drag a part in the preview to move it. It snaps to a 2 pt grid and lines up with other parts."));
    e->materials_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_box_append(GTK_BOX(content), section("Materials", e->materials_box, NULL));
    e->house_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *house = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_append(GTK_BOX(house), e->house_box);
    gtk_box_append(GTK_BOX(house), command_button(e, "Reset House Style", "rotate-ccw", OE_LINUX_UI_SKIN_EDIT_RESET_HOUSE, "plain"));
    gtk_box_append(GTK_BOX(content), section("House Style", house, "These change every skin, not just this one."));
    GtkWidget *foot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *reset = command_button(e, "Reset Skin", "rotate-ccw", OE_LINUX_UI_SKIN_EDIT_RESET_SKIN, "plain");
    luma_text_button_set_danger(GTK_BUTTON(reset), TRUE);
    gtk_widget_set_hexpand(reset, TRUE);
    gtk_widget_set_halign(reset, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(foot), reset);
    gtk_box_append(GTK_BOX(foot), command_button(e, "Done", NULL, OE_LINUX_UI_SKIN_EDIT_CLOSE, "raised"));
    gtk_box_append(GTK_BOX(content), foot);

    e->panel = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(e->panel), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(e->panel), content);
    gtk_widget_add_css_class(e->panel, "oe-skin-inspector");
    gtk_widget_set_size_request(e->panel, 340, -1);
    gtk_box_append(GTK_BOX(e->root), e->panel);

    GtkEventController *keys = gtk_shortcut_controller_new();
    gtk_shortcut_controller_set_scope(GTK_SHORTCUT_CONTROLLER(keys), GTK_SHORTCUT_SCOPE_MANAGED);
    struct {const char *accel; uint32_t command;} accels[] = {
        {"<Control>z", OE_LINUX_UI_SKIN_EDIT_UNDO}, {"<Control><Shift>z", OE_LINUX_UI_SKIN_EDIT_REDO}, {"<Control>y", OE_LINUX_UI_SKIN_EDIT_REDO}};
    for (guint i = 0; i < G_N_ELEMENTS(accels); i++)
        gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys), gtk_shortcut_new(gtk_shortcut_trigger_parse_string(accels[i].accel),
            gtk_callback_action_new(shortcut, GUINT_TO_POINTER(accels[i].command), NULL)));
    gtk_widget_add_controller(e->root, keys);
    return e->root;
}

void oe_skin_editor_set_narrow(GtkWidget *editor, gboolean narrow) {
    Editor *e = editor_of(editor);
    if (e == NULL) return;
    e->narrow = narrow;
    /* Phone width: the preview above, the inspector in a bottom drawer. */
    gtk_orientable_set_orientation(GTK_ORIENTABLE(e->root), narrow ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_size_request(e->panel, narrow ? -1 : 340, narrow ? 300 : -1);
    if (narrow) gtk_widget_add_css_class(e->panel, "oe-skin-drawer");
    else gtk_widget_remove_css_class(e->panel, "oe-skin-drawer");
}
OESkinView *oe_skin_editor_get_view(GtkWidget *editor) {
    Editor *e = editor_of(editor);
    return e ? OE_SKIN_VIEW(e->view) : NULL;
}
void oe_skin_editor_update(GtkWidget *editor, const OELinuxUISkinEditor *state) {
    Editor *e = editor_of(editor);
    if (e == NULL || state == NULL) return;
    e->updating = TRUE;
    gtk_label_set_text(GTK_LABEL(e->title), state->skin_name && state->skin_name[0] ? state->skin_name : "Skin");
    luma_segmented_control_set_selected(LUMA_SEGMENTED_CONTROL(e->orientation), state->landscape ? "landscape" : "portrait");
    gtk_widget_set_sensitive(e->undo, state->can_undo);
    gtk_widget_set_sensitive(e->redo, state->can_redo);
    g_free(e->selected); e->selected = g_strdup(state->selected);
    if (state->skin != NULL) oe_skin_view_set_skin(OE_SKIN_VIEW(e->view), state->skin, 0);
    oe_skin_view_set_selection(OE_SKIN_VIEW(e->view), state->selected, state->guides, state->guide_vertical, state->guide_count);
    /* The preview shows the orientation being edited. */
    e->landscape = state->landscape;
    oe_skin_view_set_orientation(OE_SKIN_VIEW(e->view), state->landscape ? 1 : 0);
    build(e, state);
    e->updating = FALSE;
}
