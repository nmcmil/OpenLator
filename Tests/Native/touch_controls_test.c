// SPDX-License-Identifier: BSD-3-Clause
// Actual facade/shared controls with synthetic input, geometry and lifetime probes.
#include "openlator_ui.h"
#include <gtk/gtk.h>
#include <adwaita.h>
#include <luma-ui.h>
#include <gdk/x11/gdkx.h>
#include <X11/Xlib.h>
#include <assert.h>
#include <stdio.h>
static OELinuxUI *ui;
static GtkWindow *player;
static GtkGesture *old_gesture;
static unsigned phase,size_index,ticks,changes;
static gboolean up,a,finished;
static const int sizes[][2]={{360,800},{640,360},{360,294},{1024,600}};
static GtkWidget *find(GtkWidget *widget,GType type,const char *tooltip) {
    if (g_type_is_a(G_OBJECT_TYPE(widget),type) && (tooltip==NULL || g_strcmp0(gtk_widget_get_tooltip_text(widget),tooltip)==0)) return widget;
    for (GtkWidget *child=gtk_widget_get_first_child(widget);child;child=gtk_widget_get_next_sibling(child)) {GtkWidget *found=find(child,type,tooltip);if(found)return found;}
    return NULL;
}
static GtkWindow *find_player(void) {
    GListModel *windows=gtk_window_get_toplevels();
    for (guint i=0;i<g_list_model_get_n_items(windows);i++) {
        GtkWindow *window=g_list_model_get_item(windows,i);
        if (find(GTK_WIDGET(window),GTK_TYPE_GL_AREA,NULL)) return window;
        g_object_unref(window);
    }
    return NULL;
}
static GtkGesture *gesture(GtkWidget *widget) {
    GListModel *controllers=gtk_widget_observe_controllers(widget);GtkGesture *result=NULL;
    for (guint i=0;i<g_list_model_get_n_items(controllers);i++) {
        GObject *controller=g_list_model_get_item(controllers,i);
        if (GTK_IS_GESTURE_CLICK(controller) && gtk_event_controller_get_propagation_phase(GTK_EVENT_CONTROLLER(controller))==GTK_PHASE_CAPTURE) {result=GTK_GESTURE(controller);break;}
        g_object_unref(controller);
    }
    g_object_unref(controllers);assert(result);return result;
}
static void input(void *context,uint64_t generation,const char *control,int pressed) {
    (void)context;assert(generation==9 || generation==10);changes++;
    if (g_str_equal(control,"up")) up=pressed;
    else if (g_str_equal(control,"a")) a=pressed;
    else assert(FALSE);
}
static void configure(GtkWindow *window,int width,int height) {
    gtk_widget_set_visible(GTK_WIDGET(window),FALSE);gtk_window_set_default_size(window,width,height);gtk_window_present(window);
    GdkSurface *surface=gtk_native_get_surface(GTK_NATIVE(window));
    Display *display=gdk_x11_display_get_xdisplay(gdk_surface_get_display(surface));
    XResizeWindow(display,gdk_x11_surface_get_xid(surface),width,height);XFlush(display);
}
static void check_geometry(void) {
    GtkWidget *frame=find(GTK_WIDGET(player),GTK_TYPE_GL_AREA,NULL);
    for (const char **name=(const char*[]){"Up","A","Mic",NULL};*name;name++) {
        GtkWidget *button=find(GTK_WIDGET(player),GTK_TYPE_BUTTON,*name);assert(button && gtk_widget_get_mapped(button));
        int minimum;gtk_widget_measure(button,GTK_ORIENTATION_HORIZONTAL,-1,&minimum,NULL,NULL,NULL);assert(minimum>=44);
        gtk_widget_measure(button,GTK_ORIENTATION_VERTICAL,-1,&minimum,NULL,NULL,NULL);assert(minimum>=44);
        graphene_rect_t frame_bounds,button_bounds;
        assert(gtk_widget_compute_bounds(frame,GTK_WIDGET(player),&frame_bounds));
        assert(gtk_widget_compute_bounds(button,GTK_WIDGET(player),&button_bounds));
        assert(button_bounds.size.width>=44 && button_bounds.size.height>=44);
        assert(!graphene_rect_intersection(&frame_bounds,&button_bounds,NULL));
        assert(button_bounds.origin.x>=0 && button_bounds.origin.y>=0);
        assert(button_bounds.origin.x+button_bounds.size.width<=gtk_widget_get_width(GTK_WIDGET(player))+1);
        assert(button_bounds.origin.y+button_bounds.size.height<=gtk_widget_get_height(GTK_WIDGET(player))+1);
    }
    printf("Touch controls %dx%d: reachable targets outside game viewport\n",sizes[size_index][0],sizes[size_index][1]);
}
static gboolean check(gpointer unused) {
    (void)unused;assert(++ticks<100);
    if (player==NULL) {player=find_player();if(player==NULL)return G_SOURCE_CONTINUE;}
    if (size_index<G_N_ELEMENTS(sizes)) {
        if (phase==0) {configure(player,sizes[size_index][0],sizes[size_index][1]);phase=1;}
        else if (phase++>=3) {check_geometry();size_index++;phase=0;}
        return G_SOURCE_CONTINUE;
    }
    GtkWidget *up_button=find(GTK_WIDGET(player),GTK_TYPE_BUTTON,"Up");
    GtkWidget *a_button=find(GTK_WIDGET(player),GTK_TYPE_BUTTON,"A");assert(up_button && a_button);
    old_gesture=gesture(up_button);GtkGesture *a_gesture=gesture(a_button);
    g_signal_emit_by_name(old_gesture,"pressed",1,0.0,0.0);g_signal_emit_by_name(a_gesture,"pressed",1,0.0,0.0);assert(up && a);
    g_signal_emit_by_name(a_gesture,"cancel",NULL);assert(up && !a);g_object_unref(a_gesture);
    oe_linux_ui_set_touch_system(ui,"synthetic",10);assert(!up && !a);
    unsigned before=changes;g_signal_emit_by_name(old_gesture,"pressed",1,0.0,0.0);assert(changes==before);g_object_unref(old_gesture);
    a_button=find(GTK_WIDGET(player),GTK_TYPE_BUTTON,"A");assert(a_button);a_gesture=gesture(a_button);
    g_signal_emit_by_name(a_gesture,"pressed",1,0.0,0.0);assert(a);
    OELinuxUIInputDevice pad={.identifier="pad",.name="Synthetic Pad",.kind=OE_LINUX_UI_INPUT_GAMEPAD,.player=0};
    assert(oe_linux_ui_set_input_devices(ui,&pad,1));assert(!a);g_object_unref(a_gesture);
    assert(oe_linux_ui_set_input_devices(ui,NULL,0));
    up_button=find(GTK_WIDGET(player),GTK_TYPE_BUTTON,"Up");assert(up_button);old_gesture=gesture(up_button);
    g_signal_emit_by_name(old_gesture,"pressed",1,0.0,0.0);assert(up);
    oe_linux_ui_show_library(ui);assert(!up && !gtk_widget_get_visible(GTK_WIDGET(player)));
    oe_linux_ui_set_touch_system(ui,NULL,0);
    before=changes;g_signal_emit_by_name(old_gesture,"pressed",1,0.0,0.0);assert(changes==before);g_object_unref(old_gesture);
    finished=TRUE;oe_linux_ui_quit(ui);return G_SOURCE_REMOVE;
}
int main(void) {
    g_log_set_always_fatal(G_LOG_FATAL_MASK|G_LOG_LEVEL_CRITICAL);
    LumaContext *context=luma_context_new_from_environment();
    assert(luma_context_get_input(context)==LUMA_INPUT_TOUCH);
    if (g_strcmp0(g_getenv("LUMA_PRESENTATION_MODE"),"fullscreen-mobile")==0)
        assert(luma_context_get_presentation(context)==LUMA_PRESENTATION_FULLSCREEN_MOBILE);
    g_object_unref(context);
    ui=oe_linux_ui_create("io.github.nmcmil.OpenLator.TouchDiagnostic");assert(ui);
    OELinuxUICallbacks callbacks={.touch_input=input};oe_linux_ui_set_callbacks(ui,&callbacks);oe_linux_ui_set_poll_interval(ui,0);
    const char *names[]={"Up","Down","Left","Right","A","B","X","Y","L","R","Start","Select","Lid","Mic"};
    const char *identifiers[]={"up","down","left","right","a","b","x","y","l","r","start","select","lid","mic"};
    OELinuxUIControl controls[G_N_ELEMENTS(names)]={0};
    for(guint i=0;i<G_N_ELEMENTS(names);i++) controls[i]=(OELinuxUIControl){.system_identifier="synthetic",.system_name="Synthetic",.control_identifier=identifiers[i],.control_label=names[i],.device_identifier="keyboard",.player_count=1};
    assert(oe_linux_ui_set_controls(ui,controls,G_N_ELEMENTS(controls)));oe_linux_ui_set_touch_system(ui,"synthetic",9);
    oe_linux_ui_show_game(ui,"Synthetic touch controls");
    g_timeout_add(100,check,NULL);assert(oe_linux_ui_run(ui)==0 && finished);
    g_object_unref(player);oe_linux_ui_destroy(ui);
    puts("Touch input: simultaneous holds, cancellation, stale gestures, hotplug takeover and library-return releases passed");return 0;
}
