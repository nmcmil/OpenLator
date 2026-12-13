// SPDX-License-Identifier: BSD-3-Clause
// Exercise the real UI against the documented minimum geometry on the server.
#include "openlator_ui.h"
#include <gtk/gtk.h>
#include <adwaita.h>
#include <luma-ui.h>
#include <gdk/x11/gdkx.h>
#include <X11/Xlib.h>
#include <assert.h>
#include <stdio.h>

static OELinuxUI *ui;
static unsigned step;
static unsigned phase;
static unsigned settings_step;
static const char *settings_pages[] = {"Library","Gameplay","Controls","Cores","System Files"};
static const int sizes[][2] = {{360,294},{360,800},{500,800},{1024,600},{1200,800}};
static const char *views[] = {"grid", "list", "flow"};

static LumaModeSwitch *find_modes(GtkWidget *widget) {
    if (LUMA_IS_MODE_SWITCH(widget)) {
        const char *key = luma_mode_switch_get_current(LUMA_MODE_SWITCH(widget));
        if (g_strcmp0(key,"grid")==0 || g_strcmp0(key,"list")==0 || g_strcmp0(key,"flow")==0)
            return LUMA_MODE_SWITCH(widget);
    }
    for (GtkWidget *child=gtk_widget_get_first_child(widget); child; child=gtk_widget_get_next_sibling(child)) {
        LumaModeSwitch *found=find_modes(child);
        if (found) return found;
    }
    return NULL;
}

static void check_island(GtkWidget *widget) {
    if (!gtk_widget_get_mapped(widget)) return;
    if (LUMA_IS_ISLAND(widget)) {
        int minimum=0;
        gtk_widget_measure(widget,GTK_ORIENTATION_HORIZONTAL,-1,&minimum,NULL,NULL,NULL);
        assert(minimum<=gtk_widget_get_width(widget));
    }
    for (GtkWidget *child=gtk_widget_get_first_child(widget); child; child=gtk_widget_get_next_sibling(child)) check_island(child);
}

static GtkWidget *find_page(GtkWidget *widget, const char *title) {
    if (ADW_IS_PREFERENCES_PAGE(widget) && g_strcmp0(adw_preferences_page_get_title(ADW_PREFERENCES_PAGE(widget)), title) == 0) return widget;
    for (GtkWidget *child=gtk_widget_get_first_child(widget);child;child=gtk_widget_get_next_sibling(child)) {
        GtkWidget *found=find_page(child,title);if(found) return found;
    }
    return NULL;
}
static GtkWindow *find_settings(void) {
    GListModel *windows=gtk_window_get_toplevels();
    for (guint i=0;i<g_list_model_get_n_items(windows);i++) {
        GtkWindow *window=g_list_model_get_item(windows,i);
        if (g_object_get_data(G_OBJECT(window),"oe-ui-owner")==ui) return window;
        g_object_unref(window);
    }
    return NULL;
}
static void configure_size(GtkWindow *window,int width,int height) {
    gtk_widget_set_visible(GTK_WIDGET(window),FALSE);
    gtk_window_set_default_size(window,width,height);
    gtk_window_present(window);
    GdkSurface *surface=gtk_native_get_surface(GTK_NATIVE(window));
    Display *display=gdk_x11_display_get_xdisplay(gdk_surface_get_display(surface));
    XResizeWindow(display,gdk_x11_surface_get_xid(surface),width,height);
    XFlush(display);
}

static gboolean check(gpointer unused) {
    (void)unused;
    GListModel *windows=gtk_window_get_toplevels();
    GtkWindow *window=NULL;
    for (guint i=0;i<g_list_model_get_n_items(windows);i++) {
        GtkWindow *candidate=g_list_model_get_item(windows,i);
        if (gtk_widget_get_visible(GTK_WIDGET(candidate))) {window=candidate;break;}
        g_object_unref(candidate);
    }
    assert(window);
    if (step==G_N_ELEMENTS(sizes)*G_N_ELEMENTS(views)) {
        const guint size=settings_step/G_N_ELEMENTS(settings_pages);
        const char *name=settings_pages[settings_step%G_N_ELEMENTS(settings_pages)];
        if (phase==0) {
            GtkWindow *settings=find_settings();
            if (settings==NULL) {
                g_action_group_activate_action(G_ACTION_GROUP(gtk_window_get_application(window)),"openemu-settings",NULL);
                settings=find_settings();
            }
            assert(settings);
            configure_size(settings,sizes[size][0],sizes[size][1]);
            GtkWidget *page=find_page(GTK_WIDGET(settings),name);assert(page);
            GtkWidget *pages=gtk_widget_get_parent(page);assert(GTK_IS_STACK(pages));
            gtk_stack_set_visible_child(GTK_STACK(pages),page);
            g_object_unref(settings);
            phase=1;
        } else if (phase++>=3) {
            GtkWindow *settings=find_settings();assert(settings);
            int minimum=0;gtk_widget_measure(GTK_WIDGET(settings),GTK_ORIENTATION_HORIZONTAL,-1,&minimum,NULL,NULL,NULL);
            printf("Settings/%s %dx%d: minimum %d, content %dx%d\n",name,sizes[size][0],sizes[size][1],minimum,gtk_widget_get_width(GTK_WIDGET(settings)),gtk_widget_get_height(GTK_WIDGET(settings)));
            fflush(stdout);
            assert(minimum<=sizes[size][0]);
            assert(gtk_widget_get_width(GTK_WIDGET(settings))<=sizes[size][0]);
            assert(gtk_widget_get_height(GTK_WIDGET(settings))<=sizes[size][1]);
            check_island(GTK_WIDGET(settings));
            phase=0;
            if (++settings_step==G_N_ELEMENTS(sizes)*G_N_ELEMENTS(settings_pages)) {
                gtk_window_destroy(settings);
                g_object_unref(settings);
                oe_linux_ui_quit(ui);
                g_object_unref(window);
                return G_SOURCE_REMOVE;
            }
            g_object_unref(settings);
        }
        g_object_unref(window);
        return G_SOURCE_CONTINUE;
    }
    const unsigned size=step/3, view=step%3;
    if (phase==0) {
        configure_size(window,sizes[size][0],sizes[size][1]);
        LumaModeSwitch *modes=find_modes(GTK_WIDGET(window));
        if (modes) {
            luma_mode_switch_set_current(modes,views[view]);
            g_signal_emit_by_name(modes,"changed",views[view]);
        } else {
            /* At phone widths the views are the bar's View panel, one action. */
            GtkApplication *app=gtk_window_get_application(GTK_WINDOW(window));
            assert(app);
            g_action_group_activate_action(G_ACTION_GROUP(app),"openemu-view",g_variant_new_string(views[view]));
        }
        phase=1;
    } else if (phase++ < 3) {
        /* Allow remapping, drawer transitions and native width watches to settle. */
    } else {
        int minimum=0,natural=0;
        gtk_widget_measure(GTK_WIDGET(window),GTK_ORIENTATION_HORIZONTAL,-1,&minimum,&natural,NULL,NULL);
        const int actual_width=gtk_widget_get_width(GTK_WIDGET(window));
        const int actual_height=gtk_widget_get_height(GTK_WIDGET(window));
        printf("%s %dx%d: actual %dx%d, minimum width %d\n",views[view],sizes[size][0],sizes[size][1],actual_width,actual_height,minimum);
        fflush(stdout);
        check_island(GTK_WIDGET(window));
        assert(minimum<=sizes[size][0]);
        assert(actual_width<=sizes[size][0]);
        assert(actual_height<=sizes[size][1]);
        phase=0;
        ++step;
    }
    g_object_unref(window);
    return G_SOURCE_CONTINUE;
}

static void layout_warning(const char *domain, GLogLevelFlags level, const char *message, gpointer data) {
    g_log_default_handler(domain,level,message,data);
    if (g_strstr_len(message,-1,"exceeds LumaApplicationWindow") != NULL)
        g_error("Native content exceeds its available layout.");
}

int main(void) {
    g_log_set_always_fatal(G_LOG_FATAL_MASK|G_LOG_LEVEL_CRITICAL);
    g_log_set_handler("Adwaita",G_LOG_LEVEL_WARNING,layout_warning,NULL);
    printf("mode: presentation=%s input=%s\n",g_getenv("LUMA_PRESENTATION_MODE"),g_getenv("LUMA_INPUT_MODE"));
    ui=oe_linux_ui_create("io.github.nmcmil.OpenLator.AdaptiveDiagnostic");
    assert(ui);
    char *portrait=g_build_filename(g_getenv("XDG_CACHE_HOME"),"diagnostic-portrait.png",NULL);
    char *landscape=g_build_filename(g_getenv("XDG_CACHE_HOME"),"diagnostic-landscape.png",NULL);
    GdkPixbuf *pixbuf=gdk_pixbuf_new(GDK_COLORSPACE_RGB,TRUE,8,100,140);
    gdk_pixbuf_fill(pixbuf,0x335577ff);
    assert(gdk_pixbuf_save(pixbuf,portrait,"png",NULL,NULL));g_object_unref(pixbuf);
    pixbuf=gdk_pixbuf_new(GDK_COLORSPACE_RGB,TRUE,8,140,100);gdk_pixbuf_fill(pixbuf,0x667744ff);
    assert(gdk_pixbuf_save(pixbuf,landscape,"png",NULL,NULL));g_object_unref(pixbuf);
    const OELinuxUIGame games[] = {
        {.identifier="one",.title="A very long diagnostic game title with enough words to exercise ellipsis",.system_name="Diagnostic console",.artwork_path=portrait,.rating=4,.last_played="Never"},
        {.identifier="two",.title="Second diagnostic entry",.system_name="Diagnostic console",.artwork_path=landscape,.rating=2},
    };
    if (g_getenv("OE_TEST_EMPTY") == NULL) assert(oe_linux_ui_set_games(ui,games,G_N_ELEMENTS(games)));
    const OELinuxUIInputDevice devices[]={{.identifier="keyboard",.name="Keyboard & Mouse",.kind=OE_LINUX_UI_INPUT_KEYBOARD,.player=0}};
    const OELinuxUIControl controls[]={
        {.system_identifier="diagnostic",.system_name="Diagnostic console with a deliberately long native selection title",.control_identifier="A",.control_label="Button A",.device_identifier="keyboard",.device_kind=OE_LINUX_UI_INPUT_KEYBOARD,.binding_label="D",.default_binding_label="D",.player_count=1,.keyval=100,.default_keyval=100,.position_x=.5,.position_y=.5},
    };
    assert(oe_linux_ui_set_input_devices(ui,devices,G_N_ELEMENTS(devices)));
    assert(oe_linux_ui_set_controls(ui,controls,G_N_ELEMENTS(controls)));
    const OELinuxUICore cores[]={{.identifier="diagnostic",.name="Diagnostic native core with a long title",.version="0.0.test",.systems="Diagnostic console"}};
    const OELinuxUISystemFile bios[]={{.identifier="diagnostic-only",.description="Diagnostic firmware definition with a long title",.system_name="Diagnostic console",.file_name="diagnostic_definition_only.bin",.status="Missing",.installed=0}};
    assert(oe_linux_ui_set_cores(ui,cores,G_N_ELEMENTS(cores)));
    assert(oe_linux_ui_set_system_files(ui,bios,G_N_ELEMENTS(bios)));
    /* Large filtered totals must not widen the compact shared action bar. */
    oe_linux_ui_set_paging(ui,12345678,TRUE);
    g_timeout_add(150,check,NULL);
    assert(oe_linux_ui_run(ui)==0);
    assert(step==G_N_ELEMENTS(sizes)*G_N_ELEMENTS(views));
    oe_linux_ui_destroy(ui);
    assert(settings_step==G_N_ELEMENTS(sizes)*G_N_ELEMENTS(settings_pages));
    g_free(portrait);g_free(landscape);
    return 0;
}
