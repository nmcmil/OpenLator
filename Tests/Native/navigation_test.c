// SPDX-License-Identifier: BSD-3-Clause
#include "openlator_ui.h"
#include <gtk/gtk.h>
#include <adwaita.h>
#include <assert.h>
#include <stdio.h>
static OELinuxUI *ui;
static unsigned step,activated;
static gboolean finished;
static GtkGridView *grid(GtkWidget *widget) {
    if (GTK_IS_GRID_VIEW(widget)) return GTK_GRID_VIEW(widget);
    for (GtkWidget *child=gtk_widget_get_first_child(widget);child;child=gtk_widget_get_next_sibling(child)) {GtkGridView *found=grid(child);if(found)return found;}
    return NULL;
}
static GtkWindow *main_window(void) {
    GList *windows=gtk_application_get_windows(GTK_APPLICATION(g_application_get_default()));
    for (GList *item=windows;item;item=item->next) if (grid(GTK_WIDGET(item->data))) return item->data;
    return NULL;
}
static GtkWindow *settings(void) {
    GList *windows=gtk_application_get_windows(GTK_APPLICATION(g_application_get_default()));
    for (GList *item=windows;item;item=item->next) if (gtk_window_get_transient_for(item->data)==main_window()) return item->data;
    return NULL;
}
static void play(void *context,const char *identifier) {(void)context;assert(g_str_equal(identifier,"second"));activated++;}
static gboolean check(gpointer unused) {
    (void)unused;assert(step<10);
    GtkWindow *window=main_window();assert(window);
    switch(step++) {
        case 0: {
            GtkGridView *view=grid(GTK_WIDGET(window));assert(view);
            GtkSingleSelection *selection=GTK_SINGLE_SELECTION(gtk_grid_view_get_model(view));
            gtk_single_selection_set_selected(selection,1);assert(gtk_widget_grab_focus(GTK_WIDGET(view)));
            assert(oe_linux_ui_navigate(ui,OE_LINUX_UI_NAVIGATE_ACTIVATE));break;
        }
        case 1:
            assert(activated==1);
            assert(oe_linux_ui_navigate(ui,OE_LINUX_UI_NAVIGATE_MENU));break;
        case 2: {
            GtkWindow *preferences=settings();assert(preferences);
            oe_linux_ui_navigate(ui,OE_LINUX_UI_NAVIGATE_DOWN);
            assert(gtk_window_get_focus(preferences)!=NULL);
            assert(oe_linux_ui_navigate(ui,OE_LINUX_UI_NAVIGATE_BACK));break;
        }
        case 3:
            assert(settings()==NULL);
            assert(!oe_linux_ui_navigate(ui,(OELinuxUINavigation)99));
            assert(oe_linux_ui_navigate(ui,OE_LINUX_UI_NAVIGATE_BACK));
            finished=TRUE;oe_linux_ui_quit(ui);return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}
int main(void) {
    g_log_set_always_fatal(G_LOG_FATAL_MASK|G_LOG_LEVEL_CRITICAL);
    ui=oe_linux_ui_create("io.github.nmcmil.OpenLator.NavigationDiagnostic");assert(ui);
    OELinuxUICallbacks callbacks={.game_activated=play};oe_linux_ui_set_callbacks(ui,&callbacks);oe_linux_ui_set_poll_interval(ui,0);
    OELinuxUIGame rows[]={{.identifier="first",.title="First",.system_name="Diagnostic"},{.identifier="second",.title="Second",.system_name="Diagnostic"}};
    assert(oe_linux_ui_set_games(ui,rows,G_N_ELEMENTS(rows)));
    g_timeout_add(100,check,NULL);assert(oe_linux_ui_run(ui)==0 && finished);oe_linux_ui_destroy(ui);
    puts("Native navigation: selected-game activation, Settings focus/back, sidebar return and invalid-command rejection passed");return 0;
}
