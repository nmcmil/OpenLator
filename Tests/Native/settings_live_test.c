// SPDX-License-Identifier: BSD-3-Clause
// Public facade + widget observations; synthetic settings and device names only.
#include "openlator_ui.h"
#include <gtk/gtk.h>
#include <adwaita.h>
#include <assert.h>
#include <stdio.h>
static OELinuxUI *ui;
static unsigned captures,cancels,preferences,quits;
static gboolean finished;
static GtkWindow *closing_window;
static GtkWidget *find(GtkWidget *widget,GType type,const char *title) {
    if (g_type_is_a(G_OBJECT_TYPE(widget),type)) {
        const char *value=GTK_IS_BUTTON(widget) ? gtk_button_get_label(GTK_BUTTON(widget)) :
            ADW_IS_PREFERENCES_ROW(widget) ? adw_preferences_row_get_title(ADW_PREFERENCES_ROW(widget)) :
            ADW_IS_PREFERENCES_PAGE(widget) ? adw_preferences_page_get_title(ADW_PREFERENCES_PAGE(widget)) :
            GTK_IS_LABEL(widget) ? gtk_label_get_text(GTK_LABEL(widget)) : NULL;
        if (g_strcmp0(value,title)==0) return widget;
        if (GTK_IS_BUTTON(widget) && value==NULL && find(widget,GTK_TYPE_LABEL,title)!=NULL) return widget;
    }
    for (GtkWidget *child=gtk_widget_get_first_child(widget);child;child=gtk_widget_get_next_sibling(child)) {
        GtkWidget *result=find(child,type,title);if (result) return result;
    }
    return NULL;
}
static GtkWindow *settings(void) {
    GListModel *windows=gtk_window_get_toplevels();
    for (guint i=0;i<g_list_model_get_n_items(windows);i++) {
        GtkWindow *window=g_list_model_get_item(windows,i);
        if (find(GTK_WIDGET(window),ADW_TYPE_PREFERENCES_PAGE,"Controls")!=NULL) return window;
        g_object_unref(window);
    }
    return NULL;
}
static void capture(void *context,const char *system,uint32_t player,const char *device,const char *control) {
    (void)context;assert(g_str_equal(system,"two") && player==0 && g_str_equal(device,"pad") && g_str_equal(control,"A"));captures++;
}
static void cancel(void *context) {(void)context;cancels++;}
static void preference(void *context,OELinuxUIPreferenceKind kind,int active) {(void)context;assert(kind==0 && active);preferences++;}
static void quit(void *context) {(void)context;quits++;}
static OELinuxUIControl rows[] = {
    {.system_identifier="one",.system_name="One",.control_identifier="A",.control_label="A",.device_identifier="keyboard",.binding_label="Key X",.player_count=1},
    {.system_identifier="one",.system_name="One",.control_identifier="A",.control_label="A",.device_identifier="pad",.device_kind=OE_LINUX_UI_INPUT_GAMEPAD,.binding_label="South",.player_count=1},
    {.system_identifier="two",.system_name="Two",.control_identifier="A",.control_label="A",.device_identifier="keyboard",.binding_label="Key X",.player_count=1},
    {.system_identifier="two",.system_name="Two",.control_identifier="A",.control_label="A",.device_identifier="pad",.device_kind=OE_LINUX_UI_INPUT_GAMEPAD,.binding_label="South",.player_count=1},
};
static OELinuxUIInputDevice devices[]={{.identifier="keyboard",.name="Keyboard"},{.identifier="pad",.name="Synthetic Pad",.kind=OE_LINUX_UI_INPUT_GAMEPAD}};
static gboolean check(gpointer unused) {
    (void)unused;
    GApplication *application=g_application_get_default();assert(application);
    if (closing_window!=NULL) {
        assert(quits==1 && gtk_widget_get_visible(GTK_WIDGET(closing_window)));
        g_action_group_activate_action(G_ACTION_GROUP(application),"quit",NULL);assert(quits==2);
        g_object_unref(closing_window);closing_window=NULL;
        finished=TRUE;oe_linux_ui_quit(ui);return G_SOURCE_REMOVE;
    }
    g_action_group_activate_action(G_ACTION_GROUP(application),"openemu-settings",NULL);
    GtkWindow *window=settings();assert(window);
    GtkWidget *controls=find(GTK_WIDGET(window),ADW_TYPE_PREFERENCES_PAGE,"Controls");assert(controls);
    GtkStack *pages=GTK_STACK(gtk_widget_get_parent(controls));gtk_stack_set_visible_child(pages,controls);
    AdwComboRow *system=ADW_COMBO_ROW(find(controls,ADW_TYPE_COMBO_ROW,"System"));
    AdwComboRow *input=ADW_COMBO_ROW(find(controls,ADW_TYPE_COMBO_ROW,"Input"));assert(system && input);
    adw_combo_row_set_selected(system,1);adw_combo_row_set_selected(input,1);
    GtkWidget *button=find(controls,GTK_TYPE_BUTTON,"South");assert(button);
    g_signal_emit_by_name(button,"clicked");assert(captures==1 && cancels==0);
    rows[3].binding_label="East";assert(oe_linux_ui_set_controls(ui,rows,G_N_ELEMENTS(rows)));
    assert(cancels==1 && adw_combo_row_get_selected(system)==1 && adw_combo_row_get_selected(input)==1);
    button=find(controls,GTK_TYPE_BUTTON,"East");assert(button);g_signal_emit_by_name(button,"clicked");assert(captures==2);
    assert(oe_linux_ui_set_input_devices(ui,devices,1));
    assert(cancels==2 && adw_combo_row_get_selected(system)==1 && adw_combo_row_get_selected(input)==0);
    AdwSwitchRow *automatic=ADW_SWITCH_ROW(find(GTK_WIDGET(window),ADW_TYPE_SWITCH_ROW,"Automatic Save on Close"));assert(automatic);
    oe_linux_ui_set_preference(ui,OE_LINUX_UI_PREFERENCE_AUTOMATIC_SAVE_ON_CLOSE,0);
    assert(!adw_switch_row_get_active(automatic) && preferences==0);
    adw_switch_row_set_active(automatic,TRUE);assert(preferences==1);
    GtkWidget *cores=find(GTK_WIDGET(window),ADW_TYPE_PREFERENCES_PAGE,"Cores");assert(cores);gtk_stack_set_visible_child(pages,cores);
    OELinuxUICore core={.identifier="test",.name="Synthetic Core",.version="1",.systems="Two"};
    assert(oe_linux_ui_set_cores(ui,&core,1));assert(g_str_equal(gtk_stack_get_visible_child_name(pages),"Cores"));
    GtkWidget *files=find(GTK_WIDGET(window),ADW_TYPE_PREFERENCES_PAGE,"System Files");assert(files);gtk_stack_set_visible_child(pages,files);
    OELinuxUISystemFile file={.identifier="test",.description="Synthetic definition",.system_name="Two",.file_name="no-firmware.bin",.status="Missing"};
    assert(oe_linux_ui_set_system_files(ui,&file,1));assert(g_str_equal(gtk_stack_get_visible_child_name(pages),"System Files"));
    closing_window=g_object_ref(gtk_window_get_transient_for(window));assert(closing_window);
    gtk_window_destroy(window);g_object_unref(window);
    gtk_window_close(closing_window);return G_SOURCE_CONTINUE;
}
int main(void) {
    g_log_set_always_fatal(G_LOG_FATAL_MASK|G_LOG_LEVEL_CRITICAL);
    ui=oe_linux_ui_create("io.github.nmcmil.OpenLator.SettingsLiveDiagnostic");assert(ui);
    OELinuxUICallbacks callbacks={.control_capture_requested=capture,.control_capture_cancelled=cancel,.preference_changed=preference,.quit_requested=quit};
    oe_linux_ui_set_callbacks(ui,&callbacks);oe_linux_ui_set_poll_interval(ui,0);
    assert(oe_linux_ui_set_controls(ui,rows,G_N_ELEMENTS(rows)) && oe_linux_ui_set_input_devices(ui,devices,G_N_ELEMENTS(devices)));
    g_timeout_add(100,check,NULL);assert(oe_linux_ui_run(ui)==0 && finished);oe_linux_ui_destroy(ui);
    puts("Settings: live bindings/device selection, capture cancellation, preference feedback, refreshed pages and deferred quit passed");return 0;
}
