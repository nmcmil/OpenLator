// SPDX-License-Identifier: BSD-3-Clause
// Minimal public-kit consumer: isolates native Settings minimum from app code.
#include <gtk/gtk.h>
#include <adwaita.h>
#include <luma-ui.h>
static GtkApplication *application;
static GtkWidget *window;
static gboolean finish(gpointer unused) {
    (void)unused;
    g_print("Public-kit preferences host content: %dx%d\n",gtk_widget_get_width(window),gtk_widget_get_height(window));
    g_application_quit(G_APPLICATION(application));
    return G_SOURCE_REMOVE;
}
static gboolean present_settings(gpointer unused) {
    (void)unused;
    AdwDialog *dialog=adw_preferences_dialog_new();
    gtk_widget_set_size_request(GTK_WIDGET(dialog),320,200);
    AdwPreferencesPage *page=ADW_PREFERENCES_PAGE(adw_preferences_page_new());
    adw_preferences_page_set_title(page,"Example");
    AdwPreferencesGroup *group=ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    GtkWidget *row=adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row),"Example setting");
    adw_preferences_group_add(group,row);
    adw_preferences_page_add(page,group);
    adw_preferences_dialog_add(ADW_PREFERENCES_DIALOG(dialog),page);
    adw_dialog_present(dialog,window);
    g_timeout_add(600,finish,NULL);
    return G_SOURCE_REMOVE;
}
static void activate(GtkApplication *app,gpointer unused) {
    (void)unused;
    LumaContext *context=luma_context_new_from_environment();
    window=luma_application_window_new(app,context);
    g_object_unref(context);
    gtk_window_set_default_size(GTK_WINDOW(window),360,294);
    gtk_widget_set_size_request(window,360,294);
    luma_application_window_set_identity(LUMA_APPLICATION_WINDOW(window),"Kit diagnostic","Preferences","io.github.nmcmil.OpenLator.PreferencesContract");
    GtkWidget *island=luma_island_new(GTK_ORIENTATION_VERTICAL);
    gtk_box_append(GTK_BOX(island),gtk_label_new("Public components only"));
    luma_application_window_set_frame(LUMA_APPLICATION_WINDOW(window),NULL,island);
    gtk_window_present(GTK_WINDOW(window));
    g_timeout_add(200,present_settings,NULL);
}
int main(void) {
    luma_init();
    application=gtk_application_new("io.github.nmcmil.OpenLator.PreferencesContract",G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(application,"activate",G_CALLBACK(activate),NULL);
    int status=g_application_run(G_APPLICATION(application),0,NULL);
    g_object_unref(application);
    return status;
}
