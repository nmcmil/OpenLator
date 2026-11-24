// SPDX-License-Identifier: BSD-3-Clause
// Controllers end to end below the Rust controller: the SDL adapter's mapping
// fallback and hot-plug with SDL virtual pads, then Settings → Controls fed from
// those pads. Synthetic device names only; screenshots go to DEV_ARTIFACT_DIR.
#include "openlator_ui.h"
#include "openemu_sdl_gamepads.h"
#include <adwaita.h>
#include <assert.h>
#include <gtk/gtk.h>
#include <stdio.h>
#include <string.h>

static OELinuxUI *ui;
static oe_sdl_gamepads *pads;
static gboolean finished;
static unsigned step, waits, player_requests, last_player;
static char last_player_device[256];
static uint32_t mapped_pad, unknown_pad;
static unsigned connected, disconnected, generated;
static int last_button = -2;

/* ---- pure mapping helpers ------------------------------------------------ */

static void mapping_lookup_and_fallback(void) {
    char out[512];
    const char *database =
        "# comment line\n"
        "03000000aaaa00001111000022220000,Exact Pad,a:b0,b:b1,platform:Linux,\n"
        "030000000000000033330000444400005,broken guid line\n"
        "03000000000000005555000066660000,Old Format Pad,a:b1,b:b0,platform:Linux,\r\n"
        "05000000000000007777000000000000,Versionless Pad,a:b2,b:b3,platform:Linux,\n"
        "03000000000000008888000099990000,Windows Pad,a:b0,platform:Windows,\n";
    assert(oe_sdl_gamepads_find_mapping(database, "03000000aaaa00001111000022220000", out, sizeof(out)) > 0);
    assert(strncmp(out, "03000000aaaa00001111000022220000,Exact Pad,", 43) == 0);
    /* SDL3 GUIDs carry a name CRC the 2.0.16-format database lacks. */
    assert(oe_sdl_gamepads_find_mapping(database, "03001234000000005555000066660000", out, sizeof(out)) > 0);
    assert(strstr(out, "Old Format Pad") != NULL && strchr(out, '\r') == NULL);
    /* ...and some entries were recorded without the product version. */
    assert(oe_sdl_gamepads_find_mapping(database, "0500abcd000000007777000011110000", out, sizeof(out)) > 0);
    assert(strstr(out, "Versionless Pad") != NULL);
    assert(oe_sdl_gamepads_find_mapping(database, "03000000000000008888000099990000", out, sizeof(out)) == 0);
    assert(oe_sdl_gamepads_find_mapping(database, "not-a-guid", out, sizeof(out)) == 0);
    assert(oe_sdl_gamepads_find_mapping(database, "03000000aaaa00001111000022220000", out, 8) == 0);

    const char *guid = "03000000790000001100000010010000";
    assert(oe_sdl_gamepads_default_mapping(guid, "USB, Gamepad", 12, 4, 1, out, sizeof(out)) > 0);
    assert(strcmp(out, "03000000790000001100000010010000,USB  Gamepad,a:b0,b:b1,x:b2,y:b3,"
        "leftshoulder:b4,rightshoulder:b5,lefttrigger:b6,righttrigger:b7,back:b8,start:b9,"
        "leftstick:b10,rightstick:b11,leftx:a0,lefty:a1,rightx:a2,righty:a3,"
        "dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8,") == 0);
    /* An eight-button retro pad with its cross on the first two axes. */
    assert(oe_sdl_gamepads_default_mapping(guid, NULL, 8, 2, 0, out, sizeof(out)) > 0);
    assert(strstr(out, ",Controller,") != NULL && strstr(out, "back:b6,start:b7,") != NULL &&
        strstr(out, "dpup:-a1,dpdown:+a1,dpleft:-a0,dpright:+a0,") != NULL);
    assert(oe_sdl_gamepads_default_mapping(guid, "Two buttons", 3, 2, 0, out, sizeof(out)) == 0);
    assert(oe_sdl_gamepads_default_mapping(guid, "Tiny buffer", 12, 4, 1, out, 40) == 0);
    puts("Controllers: database lookup (exact, CRC-less, version-less, platform) and generated layouts passed");
}

/* ---- SDL adapter with virtual pads -------------------------------------- */

static void on_device(void *data, oe_sdl_gamepad_device_event event, const oe_sdl_gamepad_device_info *device) {
    (void)data;
    if (event == OE_SDL_GAMEPAD_DEVICE_CONNECTED) {
        connected++;
        assert(device->guid != NULL && strlen(device->guid) == 32);
        if (device->mapping_source == OE_SDL_GAMEPAD_MAPPING_GENERATED) generated++;
    }
    if (event == OE_SDL_GAMEPAD_DEVICE_DISCONNECTED) disconnected++;
}
static void on_button(void *data, uint32_t instance, int32_t player, oe_sdl_gamepad_button button, bool pressed, uint64_t time) {
    (void)data; (void)instance; (void)player; (void)time;
    if (pressed) last_button = button;
}
static void pump(void) {
    size_t processed = 0;
    assert(oe_sdl_gamepads_poll(pads, &processed));
}
static gboolean device_info(uint32_t instance, oe_sdl_gamepad_device_info *info) {
    for (size_t i = 0; i < oe_sdl_gamepads_count(pads); i++)
        if (oe_sdl_gamepads_device_at(pads, i, info) && info->instance_id == instance) return TRUE;
    return FALSE;
}

static void hotplug(void) {
    oe_sdl_gamepad_device_info info;
    const oe_sdl_gamepad_callbacks callbacks = {.device = on_device, .button = on_button};
    char error[256];
    pads = oe_sdl_gamepads_create(&callbacks, NULL, g_getenv("OE_GAMECONTROLLERDB"), error, sizeof(error));
    assert(pads != NULL);
    /* A standard pad SDL maps itself. */
    mapped_pad = oe_sdl_gamepads_attach_virtual(pads, "Xbox Wireless Controller", 0x045e, 0x0b13, true);
    assert(mapped_pad != 0);
    pump();
    assert(connected == 1 && device_info(mapped_pad, &info));
    assert(info.mapping_source == OE_SDL_GAMEPAD_MAPPING_SDL && info.player_index == 0);
    assert(info.capabilities & OE_SDL_GAMEPAD_CAN_RUMBLE);
    assert(oe_sdl_gamepads_set_virtual_button(pads, mapped_pad, 1, true));
    pump();
    assert(last_button == OE_SDL_GAMEPAD_BUTTON_EAST);
    assert(oe_sdl_gamepads_set_virtual_button(pads, mapped_pad, 1, false));
    uint16_t low = 0, high = 0;
    assert(oe_sdl_gamepads_rumble(pads, mapped_pad, 0x8000, 0x4000, 200));
    assert(oe_sdl_gamepads_virtual_rumble(pads, mapped_pad, &low, &high) && low == 0x8000 && high == 0x4000);
    /* A joystick SDL has no layout for gets a generated one and is Player 2. */
    unknown_pad = oe_sdl_gamepads_attach_virtual(pads, "Generic USB Joystick", 0x0079, 0x0011, false);
    assert(unknown_pad != 0);
    pump();
    assert(connected == 2 && generated == 1 && device_info(unknown_pad, &info));
    assert(info.mapping_source == OE_SDL_GAMEPAD_MAPPING_GENERATED && info.player_index == 1);
    assert(oe_sdl_gamepads_set_virtual_button(pads, unknown_pad, 0, true));
    pump();
    assert(last_button == OE_SDL_GAMEPAD_BUTTON_SOUTH);
    assert(oe_sdl_gamepads_set_virtual_button(pads, unknown_pad, 0, false));
    /* Unplug and replug: the slot is free again and the pad comes back to it. */
    assert(oe_sdl_gamepads_detach_virtual(pads, mapped_pad));
    pump();
    assert(disconnected == 1 && oe_sdl_gamepads_count(pads) == 1);
    mapped_pad = oe_sdl_gamepads_attach_virtual(pads, "Xbox Wireless Controller", 0x045e, 0x0b13, true);
    pump();
    assert(connected == 3 && device_info(mapped_pad, &info) && info.player_index == 0);
    /* Reassignment swaps through an unassigned step, never sharing a player. */
    assert(!oe_sdl_gamepads_assign_player(pads, unknown_pad, 0));
    assert(oe_sdl_gamepads_assign_player(pads, mapped_pad, -1));
    assert(oe_sdl_gamepads_assign_player(pads, unknown_pad, 0));
    assert(oe_sdl_gamepads_assign_player(pads, mapped_pad, 1));
    pump();
    puts("Controllers: SDL virtual pads plug in, press, rumble, unplug, replug and swap players");
}

/* ---- Settings → Controls ------------------------------------------------- */

static GtkWidget *find(GtkWidget *widget, GType type, const char *title) {
    if (g_type_is_a(G_OBJECT_TYPE(widget), type)) {
        const char *value = GTK_IS_BUTTON(widget) ? gtk_button_get_label(GTK_BUTTON(widget)) :
            ADW_IS_PREFERENCES_ROW(widget) ? adw_preferences_row_get_title(ADW_PREFERENCES_ROW(widget)) :
            ADW_IS_PREFERENCES_PAGE(widget) ? adw_preferences_page_get_title(ADW_PREFERENCES_PAGE(widget)) :
            GTK_IS_LABEL(widget) ? gtk_label_get_text(GTK_LABEL(widget)) : NULL;
        if (title == NULL || g_strcmp0(value, title) == 0) return widget;
        /* LumaUI text buttons carry their words in a child label. */
        if (GTK_IS_BUTTON(widget) && value == NULL && title != NULL && find(widget, GTK_TYPE_LABEL, title) != NULL)
            return widget;
    }
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *result = find(child, type, title);
        if (result) return result;
    }
    return NULL;
}
static GtkWidget *find_row(GtkWidget *page, GType type, const char *title, gboolean visible) {
    /* Two rows are titled "Input"; pick the one in the requested state. */
    for (GtkWidget *child = gtk_widget_get_first_child(page); child; child = gtk_widget_get_next_sibling(child)) {
        if (g_type_is_a(G_OBJECT_TYPE(child), type) && ADW_IS_PREFERENCES_ROW(child) &&
            g_strcmp0(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(child)), title) == 0 &&
            gtk_widget_get_visible(child) == visible)
            return child;
        GtkWidget *result = find_row(child, type, title, visible);
        if (result) return result;
    }
    return NULL;
}
static GtkWindow *settings_window(void) {
    GListModel *windows = gtk_window_get_toplevels();
    for (guint i = 0; i < g_list_model_get_n_items(windows); i++) {
        GtkWindow *window = g_list_model_get_item(windows, i);
        g_object_unref(window);
        if (find(GTK_WIDGET(window), ADW_TYPE_PREFERENCES_PAGE, "Controls") != NULL) return window;
    }
    return NULL;
}
static gboolean capture(GtkWindow *window, const char *name) {
    const char *directory = g_getenv("DEV_ARTIFACT_DIR");
    assert(directory);
    GdkPaintable *paintable = gtk_widget_paintable_new(GTK_WIDGET(window));
    GtkSnapshot *snapshot = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(snapshot), gtk_widget_get_width(GTK_WIDGET(window)),
        gtk_widget_get_height(GTK_WIDGET(window)));
    GskRenderNode *node = gtk_snapshot_free_to_node(snapshot);
    g_object_unref(paintable);
    if (node == NULL) return FALSE;
    GdkTexture *texture = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(window)), node, NULL);
    char *path = g_build_filename(directory, name, NULL);
    assert(gdk_texture_save_to_png(texture, path));
    printf("Controls screenshot: %s\n", path);
    g_free(path);
    g_object_unref(texture);
    gsk_render_node_unref(node);
    return TRUE;
}

static const char *controls[][2] = {
    {"OESNESButtonUp", "Up"}, {"OESNESButtonDown", "Down"}, {"OESNESButtonLeft", "Left"},
    {"OESNESButtonRight", "Right"}, {"OESNESButtonSelect", "Select"}, {"OESNESButtonStart", "Start"},
    {"OESNESButtonA", "A"}, {"OESNESButtonB", "B"}, {"OESNESButtonX", "X"}, {"OESNESButtonY", "Y"},
    {"OESNESButtonTriggerLeft", "L"}, {"OESNESButtonTriggerRight", "R"},
};
static const double positions[][2] = {
    {127, 242}, {127, 198}, {105, 220}, {150, 220}, {210, 205}, {257, 205},
    {414, 218}, {371, 183}, {374, 252}, {331, 218}, {124, 308}, {381, 308},
};
static const char *pad_labels[] = {"D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right", "Back", "Start",
    "East", "South", "North", "West", "Left Shoulder", "Right Shoulder"};

/* Rows for the keyboard plus every pad the adapter reports. */
static void publish(gboolean with_pads) {
    static char ids[8][160], names[8][128];
    OELinuxUIInputDevice devices[8] = {{.identifier = "keyboard", .name = "Keyboard"}};
    size_t count = 1;
    for (size_t i = 0; with_pads && i < oe_sdl_gamepads_count(pads) && count < 8; i++) {
        oe_sdl_gamepad_device_info info;
        assert(oe_sdl_gamepads_device_at(pads, i, &info));
        g_snprintf(ids[count], sizeof(ids[count]), "sdl:%x:%x:%s:player-%d", info.vendor_id, info.product_id,
            info.guid, info.player_index);
        g_snprintf(names[count], sizeof(names[count]), "%s", info.name);
        devices[count] = (OELinuxUIInputDevice){.identifier = ids[count], .name = names[count],
            .kind = OE_LINUX_UI_INPUT_GAMEPAD, .player = (uint32_t)info.player_index,
            .detail = info.mapping_source == OE_SDL_GAMEPAD_MAPPING_GENERATED
                ? "OpenEmu doesn't know this controller, so it guessed a standard layout." : NULL};
        count++;
    }
    static OELinuxUIControl rows[8 * 12];
    size_t n = 0;
    const char *image = g_getenv("OE_CONTROLLER_IMAGE");
    for (size_t d = 0; d < count; d++)
        for (size_t c = 0; c < G_N_ELEMENTS(controls); c++)
            rows[n++] = (OELinuxUIControl){.system_identifier = "openemu.system.snes",
                .system_name = "Super Nintendo (SNES)", .control_identifier = controls[c][0],
                .control_label = controls[c][1], .controller_image_path = image,
                .device_identifier = devices[d].identifier, .device_kind = devices[d].kind,
                .binding_label = devices[d].kind == OE_LINUX_UI_INPUT_GAMEPAD ? pad_labels[c] : controls[c][1],
                .player_count = 8, .player = devices[d].player,
                .position_x = positions[c][0], .position_y = positions[c][1]};
    assert(oe_linux_ui_set_input_devices(ui, devices, count));
    assert(oe_linux_ui_set_controls(ui, rows, n));
}

static void player_requested(void *context, const char *device, uint32_t player) {
    (void)context;
    player_requests++;
    last_player = player;
    g_strlcpy(last_player_device, device, sizeof(last_player_device));
}

static gboolean diagram_shown(GtkWidget *page) {
    GtkWidget *picture = find(page, GTK_TYPE_PICTURE, NULL);
    GtkWidget *stack = picture != NULL ? gtk_widget_get_parent(picture) : NULL;
    return stack != NULL && GTK_IS_STACK(stack) &&
        g_strcmp0(gtk_stack_get_visible_child_name(GTK_STACK(stack)), "artwork") == 0 &&
        gtk_picture_get_paintable(GTK_PICTURE(picture)) != NULL;
}

static gboolean check(gpointer unused) {
    (void)unused;
    GApplication *application = g_application_get_default();
    GtkWindow *window = settings_window();
    GtkWidget *page = window != NULL ? find(GTK_WIDGET(window), ADW_TYPE_PREFERENCES_PAGE, "Controls") : NULL;
    switch (step) {
    case 0:
        publish(FALSE);
        g_action_group_activate_action(G_ACTION_GROUP(application), "openemu-settings", NULL);
        step++;
        return G_SOURCE_CONTINUE;
    case 1: {
        assert(window && page);
        GtkListBox *list = g_object_get_data(G_OBJECT(window), "oe-settings-list");
        assert(list);
        gtk_list_box_select_row(list, gtk_list_box_get_row_at_index(list, 2));
        /* Keyboard only: a read-only row that explains, no dead dropdown. */
        assert(find_row(page, ADW_TYPE_COMBO_ROW, "Input", FALSE) != NULL);
        GtkWidget *info = find_row(page, ADW_TYPE_ACTION_ROW, "Input", TRUE);
        assert(info && !ADW_IS_COMBO_ROW(info) && !gtk_widget_get_focusable(info));
        assert(strstr(adw_action_row_get_subtitle(ADW_ACTION_ROW(info)), "Connect a USB or Bluetooth controller"));
        assert(find_row(page, ADW_TYPE_COMBO_ROW, "Player", TRUE) == NULL);
        step++;
        return G_SOURCE_CONTINUE;
    }
    case 2:
        if (!diagram_shown(page)) { assert(++waits < 100); return G_SOURCE_CONTINUE; }
        waits = 0;
        if (!capture(window, "controls-keyboard-only-synthetic.png")) return G_SOURCE_CONTINUE;
        /* Hot-plug while the page is open: the list updates in place. */
        publish(TRUE);
        step++;
        return G_SOURCE_CONTINUE;
    case 3: {
        AdwComboRow *input = ADW_COMBO_ROW(find_row(page, ADW_TYPE_COMBO_ROW, "Input", TRUE));
        assert(input && find_row(page, ADW_TYPE_ACTION_ROW, "Input", TRUE) == GTK_WIDGET(input));
        assert(g_list_model_get_n_items(adw_combo_row_get_model(input)) == 3);
        GtkStringObject *first = g_list_model_get_item(adw_combo_row_get_model(input), 1);
        assert(g_str_has_suffix(gtk_string_object_get_string(first), "· Player 1"));
        g_object_unref(first);
        /* The Xbox pad was moved to Player 2 above. */
        adw_combo_row_set_selected(input, 2);
        AdwComboRow *player = ADW_COMBO_ROW(find_row(page, ADW_TYPE_COMBO_ROW, "Player", TRUE));
        assert(player && adw_combo_row_get_selected(player) == 1);
        assert(find(page, GTK_TYPE_BUTTON, "East") != NULL);
        /* Moving a pad to another player asks the owner, once. */
        adw_combo_row_set_selected(player, 0);
        assert(player_requests == 1 && last_player == 0 && strstr(last_player_device, ":player-1"));
        step++;
        return G_SOURCE_CONTINUE;
    }
    case 4: {
        if (!diagram_shown(page)) { assert(++waits < 100); return G_SOURCE_CONTINUE; }
        AdwComboRow *input = ADW_COMBO_ROW(find_row(page, ADW_TYPE_COMBO_ROW, "Input", TRUE));
        adw_combo_row_set_selected(input, 1);
        step++;
        return G_SOURCE_CONTINUE;
    }
    case 5:
        /* The unknown pad shows its guessed-layout note above its buttons. */
        assert(find(page, GTK_TYPE_LABEL,
            "OpenEmu doesn't know this controller, so it guessed a standard layout.") != NULL);
        if (!capture(window, "controls-virtual-pad-synthetic.png")) return G_SOURCE_CONTINUE;
        /* Unplug: the list drops the pad; the selection falls back to the keyboard. */
        assert(oe_sdl_gamepads_detach_virtual(pads, unknown_pad));
        pump();
        publish(TRUE);
        step++;
        return G_SOURCE_CONTINUE;
    case 6: {
        AdwComboRow *input = ADW_COMBO_ROW(find_row(page, ADW_TYPE_COMBO_ROW, "Input", TRUE));
        assert(input && g_list_model_get_n_items(adw_combo_row_get_model(input)) == 2);
        gtk_window_destroy(window);
        /* "Set Up Buttons" opens Controls with that pad selected. */
        char id[160];
        oe_sdl_gamepad_device_info info;
        assert(device_info(mapped_pad, &info));
        g_snprintf(id, sizeof(id), "sdl:%x:%x:%s:player-%d", info.vendor_id, info.product_id, info.guid, info.player_index);
        assert(oe_linux_ui_show_launch_prompt(ui, "Set up this controller?", "Synthetic", NULL,
            "Set Up Buttons", 3, id, 1));
        GtkWidget *primary = NULL;
        GListModel *windows = gtk_window_get_toplevels();
        for (guint i = 0; i < g_list_model_get_n_items(windows) && primary == NULL; i++) {
            GtkWidget *top = g_list_model_get_item(windows, i);
            primary = find(top, GTK_TYPE_BUTTON, "Set Up Buttons");
            g_object_unref(top);
        }
        assert(primary);
        g_signal_emit_by_name(primary, "clicked");
        step++;
        return G_SOURCE_CONTINUE;
    }
    case 7: {
        assert(window && page);
        GtkStack *pages = GTK_STACK(gtk_widget_get_parent(page));
        assert(gtk_stack_get_visible_child(pages) == page);
        AdwComboRow *input = ADW_COMBO_ROW(find_row(page, ADW_TYPE_COMBO_ROW, "Input", TRUE));
        assert(adw_combo_row_get_selected(input) == 1);
        gtk_window_destroy(window);
        finished = TRUE;
        oe_linux_ui_quit(ui);
        return G_SOURCE_REMOVE;
    }
    }
    return G_SOURCE_REMOVE;
}

int main(void) {
    g_log_set_always_fatal(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);
    mapping_lookup_and_fallback();
    hotplug();
    ui = oe_linux_ui_create("io.github.nmcmil.OpenLator.ControlsDiagnostic");
    assert(ui);
    OELinuxUICallbacks callbacks = {.control_player_requested = player_requested};
    oe_linux_ui_set_callbacks(ui, &callbacks);
    oe_linux_ui_set_poll_interval(ui, 0);
    g_timeout_add(100, check, NULL);
    assert(oe_linux_ui_run(ui) == 0 && finished);
    oe_linux_ui_destroy(ui);
    oe_sdl_gamepads_destroy(pads);
    puts("Controls: keyboard-only read-only row, live hot-plug list, player reassignment, guessed-layout note, "
         "rendered diagram and Set Up Buttons passed");
    return 0;
}
