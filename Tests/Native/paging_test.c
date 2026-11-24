// SPDX-License-Identifier: BSD-3-Clause
// Synthetic rows only: exercise real GTK models and deferred paging callbacks.
#include "openlator_ui.h"
#include <gtk/gtk.h>
#include <assert.h>
#include <stdio.h>
static OELinuxUI *ui;
static unsigned requests,sorts,ticks;
static gboolean in_setter,finished;
static GtkGridView *find_grid(GtkWidget *widget) {
    if (GTK_IS_GRID_VIEW(widget)) return GTK_GRID_VIEW(widget);
    for (GtkWidget *child=gtk_widget_get_first_child(widget);child!=NULL;child=gtk_widget_get_next_sibling(child)) {
        GtkGridView *grid=find_grid(child);if (grid!=NULL) return grid;
    }
    return NULL;
}
static GListModel *model(void) {
    GListModel *windows=gtk_window_get_toplevels();
    for (guint i=0;i<g_list_model_get_n_items(windows);i++) {
        GtkWindow *window=g_list_model_get_item(windows,i);
        GtkGridView *grid=find_grid(GTK_WIDGET(window));
        GListModel *model=grid!=NULL ? G_LIST_MODEL(gtk_grid_view_get_model(grid)) : NULL;
        g_object_unref(window);
        if (model!=NULL) return model;
    }
    return NULL;
}
static void check_title(GListModel *model,guint index,const char *title) {
    GtkStringObject *item=g_list_model_get_item(model,index);
    assert(item!=NULL && g_strcmp0(gtk_string_object_get_string(item),title)==0);
    g_object_unref(item);
}
static void more(void *context) {
    (void)context;
    assert(!in_setter && ++requests==1);
    GListModel *items=model();assert(items && g_list_model_get_n_items(items)==2);
    // Owner-supplied order must survive; the first page is only part of the sort.
    check_title(items,0,"Zulu");check_title(items,1,"Alpha");
    OELinuxUIGame third={.identifier="third",.title="Omega",.system_name="Diagnostic"};
    assert(!oe_linux_ui_append_games(ui,&third,1,99));
    assert(g_list_model_get_n_items(items)==2);
    assert(oe_linux_ui_append_games(ui,&third,1,2));
    assert(g_list_model_get_n_items(items)==3);
    check_title(items,2,"Omega");
    in_setter=TRUE;
    for (unsigned i=0;i<1000;i++) oe_linux_ui_set_paging(ui,3,FALSE);
    in_setter=FALSE;
}
static void sorted(void *context,uint32_t mode) {(void)context;assert(mode==1);sorts++;}
static gboolean check(gpointer data) {
    (void)data;
    assert(++ticks<100);
    if (requests==0) return G_SOURCE_CONTINUE;
    if (sorts==0) {
        oe_linux_ui_set_sort(ui,2);assert(sorts==0);
        GApplication *application=g_application_get_default();assert(application);
        g_action_group_activate_action(G_ACTION_GROUP(application),"openemu-sort",g_variant_new_string("rating"));
        assert(sorts==1);
        return G_SOURCE_CONTINUE;
    }
    assert(requests==1);
    GListModel *items=model();assert(items && g_list_model_get_n_items(items)==3);
    check_title(items,0,"Zulu");check_title(items,2,"Omega");
    finished=TRUE;oe_linux_ui_quit(ui);return G_SOURCE_REMOVE;
}
int main(void) {
    g_log_set_always_fatal(G_LOG_FATAL_MASK|G_LOG_LEVEL_CRITICAL);
    ui=oe_linux_ui_create("io.github.nmcmil.OpenLator.PagingDiagnostic");assert(ui);
    OELinuxUICallbacks callbacks={.load_more=more,.sort_changed=sorted};
    oe_linux_ui_set_callbacks(ui,&callbacks);oe_linux_ui_set_poll_interval(ui,0);
    OELinuxUIGame games[]={{.identifier="first",.title="Zulu",.system_name="Diagnostic"},{.identifier="second",.title="Alpha",.system_name="Diagnostic"}};
    assert(oe_linux_ui_set_games(ui,games,2));
    in_setter=TRUE;oe_linux_ui_set_paging(ui,3,TRUE);in_setter=FALSE;
    assert(requests==0);
    g_timeout_add(50,check,NULL);
    assert(oe_linux_ui_run(ui)==0 && finished);
    oe_linux_ui_destroy(ui);
    puts("paging: deferred/coalesced request, incremental titles, stale-page rejection and SQL owner order passed");
    return 0;
}
