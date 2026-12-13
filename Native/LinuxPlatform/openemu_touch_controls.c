// SPDX-License-Identifier: BSD-3-Clause
#include "openemu_touch_controls.h"
#include <luma-ui.h>
#include <string.h>
struct OETouchControls {
    guint refs;
    gboolean touch_mode,available,dying;
    uint64_t generation;
    GtkWidget *root,*frame,*left,*right;
    GtkGrid *directions,*faces,*auxiliary;
    GPtrArray *buttons;
    OETouchInput input;
    void *context;
};
typedef struct TouchButton {
    OETouchControls *owner;
    GtkWidget *widget;
    char *identifier;
    uint64_t generation;
    gboolean pressed;
    guint pulse;
    GWeakRef gesture;
} TouchButton;
static void owner_unref(OETouchControls *owner) {
    if (--owner->refs!=0) return;
    g_ptr_array_unref(owner->buttons);g_free(owner);
}
static void emit(TouchButton *button,gboolean pressed) {
    OETouchControls *owner=button->owner;
    if (owner->dying || button->pressed==pressed) return;
    button->pressed=pressed;
    if (pressed) gtk_widget_set_state_flags(button->widget,GTK_STATE_FLAG_ACTIVE,FALSE);
    else gtk_widget_unset_state_flags(button->widget,GTK_STATE_FLAG_ACTIVE);
    if (owner->input!=NULL) owner->input(owner->context,button->generation,button->identifier,pressed);
}
static void button_free(gpointer data) {
    TouchButton *button=data;OETouchControls *owner=button->owner;
    if (button->pulse!=0) g_source_remove(button->pulse);
    GObject *gesture=g_weak_ref_get(&button->gesture);
    if (gesture!=NULL) {g_signal_handlers_disconnect_by_data(gesture,button);g_object_unref(gesture);}
    g_weak_ref_clear(&button->gesture);
    if (button->pressed && !owner->dying && owner->input!=NULL)
        owner->input(owner->context,button->generation,button->identifier,FALSE);
    g_ptr_array_remove_fast(owner->buttons,button);
    g_free(button->identifier);g_free(button);owner_unref(owner);
}
void oe_touch_controls_reset(OETouchControls *owner) {
    if (owner==NULL || owner->dying) return;
    for (guint i=0;i<owner->buttons->len;i++) {
        TouchButton *button=g_ptr_array_index(owner->buttons,i);
        if (button->pulse!=0) {g_source_remove(button->pulse);button->pulse=0;}
        emit(button,FALSE);
    }
}
static void root_free(gpointer data) {
    OETouchControls *owner=data;
    oe_touch_controls_reset(owner);owner->dying=TRUE;owner->input=NULL;owner->context=NULL;owner_unref(owner);
}
static void pressed(GtkGestureClick *gesture,int presses,double x,double y,gpointer data) {
    (void)presses;(void)x;(void)y;
    TouchButton *button=data;emit(button,TRUE);
    if (gtk_gesture_is_active(GTK_GESTURE(gesture))) gtk_gesture_set_state(GTK_GESTURE(gesture),GTK_EVENT_SEQUENCE_CLAIMED);
}
static void released(GtkGestureClick *gesture,int presses,double x,double y,gpointer data) {
    (void)gesture;(void)presses;(void)x;(void)y;emit(data,FALSE);
}
static void cancelled(GtkGesture *gesture,GdkEventSequence *sequence,gpointer data) {
    (void)gesture;(void)sequence;emit(data,FALSE);
}
static gboolean pulse_end(gpointer data) {TouchButton *button=data;button->pulse=0;emit(button,FALSE);return G_SOURCE_REMOVE;}
static void activated(GtkButton *widget,gpointer data) {
    (void)widget;TouchButton *button=data;
    if (button->owner->dying) return;
    emit(button,TRUE);
    if (button->pulse!=0) g_source_remove(button->pulse);
    button->pulse=g_timeout_add(70,pulse_end,button);
}
static GtkWidget *make_button(OETouchControls *owner,const OETouchControl *item,const char *icon) {
    GtkWidget *widget;
    if (icon!=NULL) widget=luma_icon_button_new(icon,item->label);
    else {widget=luma_text_button_new(item->label,NULL,"raised");luma_text_button_set_size(GTK_BUTTON(widget),"touch");}
    gtk_widget_set_size_request(widget,46,46);
    gtk_widget_set_tooltip_text(widget,item->label);
    gtk_accessible_update_property(GTK_ACCESSIBLE(widget),GTK_ACCESSIBLE_PROPERTY_LABEL,item->label,-1);
    TouchButton *button=g_new0(TouchButton,1);owner->refs++;
    button->owner=owner;button->widget=widget;button->identifier=g_strdup(item->identifier);button->generation=owner->generation;
    g_ptr_array_add(owner->buttons,button);
    GtkGesture *gesture=gtk_gesture_click_new();
    g_weak_ref_init(&button->gesture,gesture);
    g_object_set_data_full(G_OBJECT(widget),"oe-touch-button",button,button_free);
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gesture),GDK_BUTTON_PRIMARY);
    gtk_gesture_single_set_exclusive(GTK_GESTURE_SINGLE(gesture),TRUE);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(gesture),GTK_PHASE_CAPTURE);
    g_signal_connect(gesture,"pressed",G_CALLBACK(pressed),button);
    g_signal_connect(gesture,"released",G_CALLBACK(released),button);
    g_signal_connect(gesture,"cancel",G_CALLBACK(cancelled),button);
    gtk_widget_add_controller(widget,GTK_EVENT_CONTROLLER(gesture));
    g_signal_connect(widget,"clicked",G_CALLBACK(activated),button);
    return widget;
}
static GtkGrid *make_grid(void) {
    GtkGrid *grid=GTK_GRID(gtk_grid_new());gtk_grid_set_row_spacing(grid,6);gtk_grid_set_column_spacing(grid,6);
    gtk_widget_set_halign(GTK_WIDGET(grid),GTK_ALIGN_CENTER);gtk_widget_set_valign(GTK_WIDGET(grid),GTK_ALIGN_CENTER);
    return grid;
}
OETouchControls *oe_touch_controls_new(GtkWidget *frame,gboolean touch_mode,OETouchInput input,void *context) {
    OETouchControls *owner=g_new0(OETouchControls,1);owner->refs=1;owner->buttons=g_ptr_array_new();
    owner->touch_mode=touch_mode;owner->available=TRUE;owner->input=input;owner->context=context;owner->frame=frame;
    if (!touch_mode) {owner->root=frame;g_object_set_data_full(G_OBJECT(frame),"oe-touch-owner",owner,root_free);return owner;}
    GtkGrid *root=GTK_GRID(gtk_grid_new());owner->root=GTK_WIDGET(root);
    gtk_grid_set_row_spacing(root,8);gtk_grid_set_column_spacing(root,12);
    gtk_widget_set_hexpand(owner->root,TRUE);gtk_widget_set_vexpand(owner->root,TRUE);
    owner->directions=make_grid();owner->faces=make_grid();owner->auxiliary=make_grid();
    owner->left=GTK_WIDGET(owner->directions);
    GtkWidget *right=gtk_box_new(GTK_ORIENTATION_VERTICAL,6);
    gtk_box_append(GTK_BOX(right),GTK_WIDGET(owner->faces));gtk_box_append(GTK_BOX(right),GTK_WIDGET(owner->auxiliary));
    owner->right=gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(owner->right),right);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(owner->right),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(owner->right),TRUE);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(owner->right),TRUE);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(owner->right),46);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(owner->right),208);
    gtk_widget_set_halign(owner->right,GTK_ALIGN_CENTER);gtk_widget_set_valign(owner->right,GTK_ALIGN_CENTER);
    gtk_grid_attach(root,frame,0,0,2,1);gtk_grid_attach(root,owner->left,0,1,1,1);gtk_grid_attach(root,owner->right,1,1,1,1);
    gtk_widget_set_visible(owner->left,FALSE);gtk_widget_set_visible(owner->right,FALSE);
    g_object_set_data_full(G_OBJECT(root),"oe-touch-owner",owner,root_free);return owner;
}
GtkWidget *oe_touch_controls_widget(OETouchControls *owner) {return owner->root;}
void oe_touch_controls_add_breakpoints(OETouchControls *owner,AdwApplicationWindow *window) {
    if (!owner->touch_mode) return;
    GtkLayoutManager *layout=gtk_widget_get_layout_manager(owner->root);
    GObject *frame=G_OBJECT(gtk_layout_manager_get_layout_child(layout,owner->frame));
    GObject *left=G_OBJECT(gtk_layout_manager_get_layout_child(layout,owner->left));
    GObject *right=G_OBJECT(gtk_layout_manager_get_layout_child(layout,owner->right));
    AdwBreakpoint *short_window=adw_breakpoint_new(adw_breakpoint_condition_parse("max-height: 500px"));
    adw_breakpoint_add_setters(short_window,frame,"column",1,frame,"column-span",1,
        left,"row",0,right,"row",0,right,"column",2,NULL);
    adw_application_window_add_breakpoint(window,short_window);
}
static void clear_grid(GtkGrid *grid) {
    GtkWidget *child;
    while ((child=gtk_widget_get_first_child(GTK_WIDGET(grid)))!=NULL) gtk_grid_remove(grid,child);
}
void oe_touch_controls_set_available(OETouchControls *owner,gboolean available) {
    if (owner==NULL || !owner->touch_mode || owner->dying) return;
    if (!available) oe_touch_controls_reset(owner);
    owner->available=available;
    gboolean visible=available && owner->buttons->len>0;
    gtk_widget_set_visible(owner->left,visible);gtk_widget_set_visible(owner->right,visible);
}
static gboolean direction_label(const char *label) {
    return g_ascii_strcasecmp(label,"Up")==0 || g_ascii_strcasecmp(label,"Down")==0 || g_ascii_strcasecmp(label,"Left")==0 || g_ascii_strcasecmp(label,"Right")==0;
}
static gboolean face_label(const char *label) {
    return g_utf8_strlen(label,-1)<=2 && g_ascii_strcasecmp(label,"L")!=0 && g_ascii_strcasecmp(label,"R")!=0;
}
void oe_touch_controls_set_model(OETouchControls *owner,const OETouchControl *items,size_t count,uint64_t generation) {
    if (owner==NULL || !owner->touch_mode || owner->dying) return;
    oe_touch_controls_reset(owner);clear_grid(owner->directions);clear_grid(owner->faces);clear_grid(owner->auxiliary);
    owner->generation=generation;
    if (items==NULL) count=0;
    guint face_count=0,auxiliary_count=0;
    for (size_t i=0;i<count && i<64;i++) {
        if (items[i].label==NULL || items[i].identifier==NULL || direction_label(items[i].label)) continue;
        if (face_label(items[i].label)) face_count++;else auxiliary_count++;
    }
    guint face_columns=face_count>4 ? 3 : 2,auxiliary_columns=auxiliary_count>4 ? 3 : 2;
    guint faces=0,auxiliary=0;
    for (size_t i=0;i<count && i<64;i++) {
        const OETouchControl *item=&items[i];
        if (item->identifier==NULL || item->label==NULL) continue;
        const char *icon=NULL;int column=-1,row=-1;
        if (g_ascii_strcasecmp(item->label,"Up")==0) {icon="arrow-up";column=1;row=0;}
        else if (g_ascii_strcasecmp(item->label,"Down")==0) {icon="arrow-down";column=1;row=2;}
        else if (g_ascii_strcasecmp(item->label,"Left")==0) {icon="openemu-arrow-left-symbolic";column=0;row=1;}
        else if (g_ascii_strcasecmp(item->label,"Right")==0) {icon="arrow-right";column=2;row=1;}
        gboolean face=face_label(item->label);
        if (column<0 && !face) {
            if (g_ascii_strcasecmp(item->label,"Start")==0) icon="play";
            else if (g_ascii_strcasecmp(item->label,"Select")==0) icon="minus";
            else if (g_utf8_strlen(item->label,-1)>2) icon="circle";
        }
        GtkWidget *button=make_button(owner,item,icon);
        if (column>=0) gtk_grid_attach(owner->directions,button,column,row,1,1);
        else if (face) {gtk_grid_attach(owner->faces,button,faces%face_columns,faces/face_columns,1,1);faces++;}
        else {gtk_grid_attach(owner->auxiliary,button,auxiliary%auxiliary_columns,auxiliary/auxiliary_columns,1,1);auxiliary++;}
    }
    oe_touch_controls_set_available(owner,owner->available);
}
