// SPDX-License-Identifier: BSD-3-Clause
#include "openlator_ui.h"
#include <luma-ui.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
static OELinuxUI *ui;
static unsigned step;
static double scroll;
static unsigned wait_ticks,total_ticks,settle_ticks;
static int browse_width;
static unsigned saved_size_stage,fullscreen_stage,size_stage,about_stage;
/* The action bar's width and its row's insets, closed, to compare with the bar grown. */
typedef struct { int width, left, right; } BarShape;
static BarShape closed_bar;
static GtkWidget *bar_row(GtkWidget *center) {
    for (GtkWidget *bar = gtk_widget_get_first_child(center); bar; bar = gtk_widget_get_next_sibling(bar))
        for (GtkWidget *c = gtk_widget_get_first_child(bar); c; c = gtk_widget_get_next_sibling(c))
            if (gtk_widget_has_css_class(c, "lumaui-ac-row")) return c;
    return NULL;
}
static BarShape bar_shape(GtkWidget *center) {
    GtkWidget *row = bar_row(center);
    graphene_rect_t r;
    assert(row && gtk_widget_compute_bounds(row, center, &r));
    const int width = gtk_widget_get_width(center);
    return (BarShape){width, (int)r.origin.x, width - (int)(r.origin.x + r.size.width)};
}
/* A bar that grows into a panel keeps its closed width and its row's insets. */
static void assert_bar_kept(GtkWidget *center, const char *what) {
    const BarShape open = bar_shape(center);
    printf("%s: bar %d (closed %d), row insets %d/%d (closed %d/%d)\n", what, open.width, closed_bar.width,
           open.left, open.right, closed_bar.left, closed_bar.right);
    assert(open.width == closed_bar.width && open.left == closed_bar.left && open.right == closed_bar.right);
}
static GtkWidget *find(GtkWidget *widget, GType type) {
    if (g_type_is_a(G_OBJECT_TYPE(widget),type)) return widget;
    for (GtkWidget *child=gtk_widget_get_first_child(widget);child;child=gtk_widget_get_next_sibling(child)) {
        GtkWidget *found=find(child,type);if(found)return found;
    }
    return NULL;
}
static GtkWidget *with_text(GtkWidget *widget,const char *text) {
    if(GTK_IS_LABEL(widget) && gtk_widget_get_mapped(widget) && g_strcmp0(gtk_label_get_text(GTK_LABEL(widget)),text)==0)return widget;
    for(GtkWidget *child=gtk_widget_get_first_child(widget);child;child=gtk_widget_get_next_sibling(child)) {
        GtkWidget *found=with_text(child,text);if(found)return found;
    }
    return NULL;
}
static GtkWidget *with_tooltip_in(GtkWidget *widget,const char *tooltip,gboolean mapped) {
    if(mapped&&!gtk_widget_get_mapped(widget))return NULL;
    if(g_strcmp0(gtk_widget_get_tooltip_text(widget),tooltip)==0)return widget;
    for(GtkWidget *child=gtk_widget_get_first_child(widget);child;child=gtk_widget_get_next_sibling(child)) {
        GtkWidget *found=with_tooltip_in(child,tooltip,mapped);if(found)return found;
    }
    return NULL;
}
/* The control on screen first: the phone's view island repeats the size buttons, hidden on desktop. */
static GtkWidget *with_tooltip(GtkWidget *widget,const char *tooltip) {
    GtkWidget *found=with_tooltip_in(widget,tooltip,TRUE);
    return found?found:with_tooltip_in(widget,tooltip,FALSE);
}
/* A geometry/type dump in the same format as the reference-app capture, so
 * sidebar, bar and card metrics compare as numbers rather than by eye. */
static void dump_walk(GtkWidget *widget,GtkWidget *root,int depth,GString *out) {
    if(!gtk_widget_get_mapped(widget))return;
    graphene_rect_t b;
    if(gtk_widget_compute_bounds(widget,root,&b)) {
        char **classes=gtk_widget_get_css_classes(widget);char *joined=g_strjoinv(".",classes);g_strfreev(classes);
        g_string_append_printf(out,"%*s%s[%s] .%s %.0f,%.0f %.0fx%.0f",depth*2,"",G_OBJECT_TYPE_NAME(widget),
            gtk_widget_get_css_name(widget),joined,b.origin.x,b.origin.y,b.size.width,b.size.height);
        g_free(joined);
        if(GTK_IS_LABEL(widget)) {
            char *font=pango_font_description_to_string(pango_context_get_font_description(gtk_widget_get_pango_context(widget)));
            GdkRGBA c;gtk_widget_get_color(widget,&c);
            g_string_append_printf(out," font=\"%s\" color=%.2f,%.2f,%.2f,%.2f text=\"%.40s\"",font,c.red,c.green,c.blue,c.alpha,gtk_label_get_text(GTK_LABEL(widget)));
            g_free(font);
        } else if(GTK_IS_IMAGE(widget)) {
            g_string_append_printf(out," icon=%s px=%d",gtk_image_get_icon_name(GTK_IMAGE(widget)),gtk_image_get_pixel_size(GTK_IMAGE(widget)));
        }
        g_string_append_c(out,'\n');
    }
    for(GtkWidget *child=gtk_widget_get_first_child(widget);child;child=gtk_widget_get_next_sibling(child))dump_walk(child,root,depth+1,out);
}
static void dump_tree(GtkWindow *window,const char *directory,const char *name) {
    GString *out=g_string_new(NULL);dump_walk(GTK_WIDGET(window),GTK_WIDGET(window),0,out);
    char *stem=g_strndup(name,strlen(name)-4),*file=g_strconcat(stem,".tree.txt",NULL),*path=g_build_filename(directory,file,NULL);
    assert(g_file_set_contents(path,out->str,(gssize)out->len,NULL));
    g_free(path);g_free(file);g_free(stem);g_string_free(out,TRUE);
}
static gboolean capture(GtkWindow *window, const char *name) {
    const char *directory=g_getenv("DEV_ARTIFACT_DIR");assert(directory);
    dump_tree(window,directory,name);
    GdkPaintable *paintable=gtk_widget_paintable_new(GTK_WIDGET(window));
    GtkSnapshot *snapshot=gtk_snapshot_new();
    gdk_paintable_snapshot(paintable,GDK_SNAPSHOT(snapshot),gtk_widget_get_width(GTK_WIDGET(window)),gtk_widget_get_height(GTK_WIDGET(window)));
    GskRenderNode *node=gtk_snapshot_free_to_node(snapshot);
    if(!node){printf("Waiting for rendered frame: %s\n",name);fflush(stdout);g_object_unref(paintable);gtk_widget_queue_draw(GTK_WIDGET(window));return FALSE;}
    GdkTexture *texture=gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(window)),node,NULL);assert(texture);
    char *path=g_build_filename(directory,name,NULL);assert(gdk_texture_save_to_png(texture,path));
    g_free(path);g_object_unref(texture);gsk_render_node_unref(node);g_object_unref(paintable);return TRUE;
}
static LumaModeSwitch *view_modes(GtkWidget *widget) {
    if(LUMA_IS_MODE_SWITCH(widget)) {
        const char *key=luma_mode_switch_get_current(LUMA_MODE_SWITCH(widget));
        if(g_strcmp0(key,"grid")==0 || g_strcmp0(key,"list")==0 || g_strcmp0(key,"flow")==0)return LUMA_MODE_SWITCH(widget);
    }
    for(GtkWidget *child=gtk_widget_get_first_child(widget);child;child=gtk_widget_get_next_sibling(child)) {
        LumaModeSwitch *found=view_modes(child);if(found)return found;
    }
    return NULL;
}
static void choose_view(GtkWindow *window,const char *key) {
    LumaModeSwitch *modes=view_modes(GTK_WIDGET(window));assert(modes);
    luma_mode_switch_set_current(modes,key);g_signal_emit_by_name(modes,"changed",key);
}
static unsigned geometry(GtkWidget *widget,const char *css) {
    unsigned found=0;
    if(gtk_widget_get_mapped(widget) && gtk_widget_has_css_class(widget,css)) {
        GtkWidget *art=g_object_get_data(G_OBJECT(widget),"oe-artwork-stack");
        if(!art) art=find(widget,GTK_TYPE_STACK);
        assert(art);
        const int width=gtk_widget_get_width(art),height=gtk_widget_get_height(art);
        printf("%s artwork %dx%d\n",css,width,height);
        if(g_str_equal(css,"game-list-row")){assert(width<=48);assert(gtk_widget_get_height(widget)<110);}
        else {
            /* Each cover fits its cell's square well, standing on the well's floor. */
            GtkWidget *well=g_object_get_data(G_OBJECT(widget),"oe-art-well");assert(well);
            graphene_rect_t a,w;assert(gtk_widget_compute_bounds(art,well,&a));assert(gtk_widget_compute_bounds(well,widget,&w));
            printf("card content %d well %dx%d artwork %dx%d floor %.0f\n",gtk_widget_get_width(widget),gtk_widget_get_width(well),gtk_widget_get_height(well),width,height,gtk_widget_get_height(well)-a.origin.y-a.size.height);
            assert(width<=gtk_widget_get_width(well)+1 && height<=gtk_widget_get_height(well)+1);
            assert(fabs(gtk_widget_get_height(well)-a.origin.y-a.size.height)<1);
            assert(fabs((a.origin.x+a.size.width/2)-gtk_widget_get_width(well)/2.0)<1);
            assert(gtk_widget_get_width(widget)<=gtk_widget_get_width(well)+1);
            /* No chin: an unrated card (none here is rated) ends at its one-line title,
             * its padding below the same as at its sides. */
            GtkWidget *title=g_object_get_data(G_OBJECT(widget),"oe-title"),*rating=g_object_get_data(G_OBJECT(widget),"oe-rating");
            assert(title && rating && !gtk_widget_get_visible(rating));
            assert(pango_layout_get_line_count(gtk_label_get_layout(GTK_LABEL(title)))==1);
            graphene_rect_t own,t;assert(gtk_widget_compute_bounds(widget,widget,&own) && gtk_widget_compute_bounds(title,widget,&t));
            const double below=own.origin.y+own.size.height-(t.origin.y+t.size.height),side=t.origin.x-own.origin.x;
            printf("card title to bottom %.0f px, side %.0f px\n",below,side);
            assert(side>0 && fabs(below-side)<=1);
            assert(g_strcmp0(gtk_widget_get_tooltip_text(title),gtk_label_get_text(GTK_LABEL(title)))==0);
        }
        found++;
    }
    for(GtkWidget *child=gtk_widget_get_first_child(widget);child;child=gtk_widget_get_next_sibling(child)) found+=geometry(child,css);
    return found;
}
static unsigned decoded(GtkWidget *widget) {
    unsigned count=GTK_IS_PICTURE(widget) && gtk_picture_get_paintable(GTK_PICTURE(widget))!=NULL && gtk_widget_get_mapped(widget);
    for(GtkWidget *child=gtk_widget_get_first_child(widget);child;child=gtk_widget_get_next_sibling(child)) count+=decoded(child);
    return count;
}
static GtkWidget *row_titled(GtkWidget *widget,const char *text) {
    if(ADW_IS_PREFERENCES_ROW(widget) && gtk_widget_get_mapped(widget) &&
       strstr(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(widget)),text))return widget;
    for(GtkWidget *child=gtk_widget_get_first_child(widget);child;child=gtk_widget_get_next_sibling(child)) {
        GtkWidget *found=row_titled(child,text);if(found)return found;
    }
    return NULL;
}
static GtkWindow *window_with(GType type) {
    GList *windows=gtk_application_get_windows(GTK_APPLICATION(g_application_get_default()));
    for(GList *i=windows;i;i=i->next)if(find(GTK_WIDGET(i->data),type))return i->data;
    return NULL;
}
static char *synthetic_cover(const char *name,int width,int height,guint32 color) {
    char *path=g_build_filename(g_getenv("XDG_CACHE_HOME"),name,NULL);
    GdkPixbuf *pixbuf=gdk_pixbuf_new(GDK_COLORSPACE_RGB,TRUE,8,width,height);
    gdk_pixbuf_fill(pixbuf,color);assert(gdk_pixbuf_save(pixbuf,path,"png",NULL,NULL));g_object_unref(pixbuf);
    return path;
}
static gboolean check(gpointer unused) {
    (void)unused;assert(++total_ticks<260);
    GtkWindow *window=NULL;
    for(GList *i=gtk_application_get_windows(GTK_APPLICATION(g_application_get_default()));i;i=i->next)
        if(gtk_widget_has_css_class(i->data,"openemu-library"))window=i->data;
    assert(window);
    GtkWidget *nav=find(GTK_WIDGET(window),LUMA_TYPE_NAVIGATION_SIDEBAR);assert(nav);
    GtkListBox *list=luma_navigation_sidebar_get_list(LUMA_NAVIGATION_SIDEBAR(nav));
    GtkWidget *scroller=gtk_widget_get_ancestor(GTK_WIDGET(list),GTK_TYPE_SCROLLED_WINDOW);assert(scroller);
    GtkAdjustment *adjustment=gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller));
    GtkWidget *menu=find(GTK_WIDGET(window),GTK_TYPE_MENU_BUTTON);
    if (!menu) menu=find(GTK_WIDGET(window),LUMA_TYPE_TITLE_ISLAND);
    if (!menu) {
        /* Stock Adw lacks the Luma shell's native identity menu. Exercise the GTK
         * popover focus path with a fixture anchor through the public kit API. */
        menu=g_object_get_data(G_OBJECT(window),"test-menu");
        if (!menu) {
            menu=gtk_menu_button_new();
            GMenu *model=g_menu_new();g_menu_append(model,"Settings","app.openemu-settings");
            gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(menu),G_MENU_MODEL(model));g_object_unref(model);
            luma_navigation_sidebar_append_header(LUMA_NAVIGATION_SIDEBAR(nav),menu);
            g_object_set_data(G_OBJECT(window),"test-menu",menu);
        }
    }
    if (step==0 && gtk_widget_get_width(GTK_WIDGET(window))<1000) {
        gtk_window_set_default_size(window,1200,800);
        return G_SOURCE_CONTINUE;
    }
    switch(step++) {
    case 0: {
        GtkWidget *center=find(GTK_WIDGET(window),LUMA_TYPE_ACTION_CENTER);assert(center && gtk_widget_get_mapped(center));
        GtkWidget *page=find(GTK_WIDGET(window),ADW_TYPE_STATUS_PAGE);assert(page);
        GtkWidget *action=adw_status_page_get_child(ADW_STATUS_PAGE(page));assert(action);
        assert(gtk_widget_get_width(action)<300);
        if(!capture(window,"library-empty-synthetic.png")){step--;break;}
        GtkIconTheme *theme=gtk_icon_theme_get_for_display(gtk_widget_get_display(menu));
        assert(gtk_icon_theme_has_icon(theme,"openemu-cover-flow-symbolic"));
        const char *glyphs[]={"openemu-save-symbolic","lumaui-maximize-2-symbolic","lumaui-volume-2-symbolic","lumaui-library-symbolic","openemu-cover-flow-symbolic","lumaui-zoom-in-symbolic","lumaui-power-symbolic","openemu-pause-filled-symbolic","openemu-play-filled-symbolic","openemu-fullscreen-symbolic","openemu-fullscreen-exit-symbolic","lumaui-volume-x-symbolic","lumaui-ellipsis-symbolic","lumaui-settings-2-symbolic","lumaui-rotate-ccw-symbolic","lumaui-camera-symbolic","lumaui-grid-2x2-symbolic","lumaui-list-symbolic","lumaui-plus-symbolic"};
        for(guint i=0;i<G_N_ELEMENTS(glyphs);i++)assert(gtk_icon_theme_has_icon(theme,glyphs[i]));
        assert(gtk_widget_has_css_class(nav,"lumaui-sidebar-destinations"));
        GtkListBoxRow *first=gtk_list_box_get_row_at_index(list,1);assert(first);
        /* Photos' destinations: rows 10 px from the window edge and 10 px from the island,
         * 36 tall, 16 px headings. */
        graphene_rect_t bounds,island;assert(gtk_widget_compute_bounds(GTK_WIDGET(first),GTK_WIDGET(window),&bounds));
        assert(gtk_widget_compute_bounds(find(GTK_WIDGET(window),LUMA_TYPE_ISLAND),GTK_WIDGET(window),&island));
        double left=bounds.origin.x,right=island.origin.x-bounds.origin.x-bounds.size.width;
        printf("sidebar row inset %.1f / %.1f to island\n",left,right);
        assert(fabs(left-10)<1);assert(fabs(right-10)<1);
        printf("Destinations row height %d\n",gtk_widget_get_height(GTK_WIDGET(first)));
        assert(gtk_widget_get_height(GTK_WIDGET(first))==36);
        GtkWidget *heading=gtk_list_box_row_get_child(gtk_list_box_get_row_at_index(list,0));
        while(heading && !GTK_IS_LABEL(heading))heading=gtk_widget_get_first_child(heading);
        assert(heading && gtk_widget_get_height(heading)==16);
        GtkWidget *focus=gtk_window_get_focus(window);
        assert(focus && !gtk_widget_is_ancestor(focus,GTK_WIDGET(list)));
        gtk_adjustment_set_value(adjustment,300);scroll=gtk_adjustment_get_value(adjustment);assert(scroll>100);
        break;
    }
    case 1:
        oe_linux_ui_set_library_counts(ui,4,0,0);break;
    case 2:
        printf("Counts scroll before %.1f after %.1f\n",scroll,gtk_adjustment_get_value(adjustment));fflush(stdout);
        assert(fabs(gtk_adjustment_get_value(adjustment)-scroll)<1);
        if (GTK_IS_MENU_BUTTON(menu)) gtk_menu_button_popup(GTK_MENU_BUTTON(menu));
        else {luma_title_island_toggle(LUMA_TITLE_ISLAND(menu));assert(luma_title_island_get_grown(LUMA_TITLE_ISLAND(menu)));}
        break;
    case 3:
        if (GTK_IS_MENU_BUTTON(menu)) gtk_menu_button_popdown(GTK_MENU_BUTTON(menu));
        else luma_title_island_fold(LUMA_TITLE_ISLAND(menu));
        break;
    case 4:
        printf("GTK popover scroll before %.1f after %.1f\n",scroll,gtk_adjustment_get_value(adjustment));fflush(stdout);
        assert(fabs(gtk_adjustment_get_value(adjustment)-scroll)<1);
        {
            if(g_object_get_data(G_OBJECT(window),"test-menu"))gtk_widget_set_visible(gtk_widget_get_parent(menu),FALSE);
            gtk_adjustment_set_value(adjustment,0);
            char *square=synthetic_cover("square.png",128,128,0x427a91ff);
            char *landscape=synthetic_cover("landscape.png",180,128,0xbe794cff);
            OELinuxUIGame games[]={{.identifier="synthetic-a",.title="Atlas Quest: A Very Long Adventure Title That Must Never Widen This Card",.system_name="Game Boy Advance",.artwork_path=square},
                {.identifier="synthetic-b",.title="Pocket Circuit",.system_name="Game Boy Advance"},
                {.identifier="synthetic-c",.title="River Crossing",.system_name="Nintendo 64",.artwork_path=landscape},
                {.identifier="synthetic-d",.title="Skyward Trail With Another Very Long Title",.system_name="Nintendo (NES)"}};
            assert(oe_linux_ui_set_games(ui,games,G_N_ELEMENTS(games)));
            g_free(square);g_free(landscape);
        }
        break;
    case 5:
        if(decoded(GTK_WIDGET(window))<2){assert(++wait_ticks<80);step--;break;}
        if(++settle_ticks<3){step--;break;}settle_ticks=0;
        assert(geometry(GTK_WIDGET(window),"game-card")==4);
        if(size_stage==0) {
            if(!capture(window,"library-cards-synthetic.png")){step--;break;}
            closed_bar=bar_shape(find(GTK_WIDGET(window),LUMA_TYPE_ACTION_CENTER));
            GtkWidget *size=with_tooltip(GTK_WIDGET(window),"Cover size");assert(GTK_IS_BUTTON(size));
            g_signal_emit_by_name(size,"clicked");size_stage=1;step--;break;
        }
        if(size_stage==1) {
            /* Cover size is a slider between zoom glyphs; its buttons step the grid. */
            GtkWidget *smaller=with_tooltip(GTK_WIDGET(window),"Smaller covers");assert(smaller && gtk_widget_get_mapped(smaller));
            /* An open panel must not squeeze the section picker's label. */
            assert_bar_kept(find(GTK_WIDGET(window),LUMA_TYPE_ACTION_CENTER),"Cover size open");
            GtkWidget *picker=with_tooltip(GTK_WIDGET(window),"Browse");assert(picker);
            GtkWidget *words=find(picker,GTK_TYPE_LABEL);assert(words);
            int natural=0;gtk_widget_measure(words,GTK_ORIENTATION_HORIZONTAL,-1,NULL,&natural,NULL,NULL);
            printf("Section picker label %d of %d px with a panel open\n",gtk_widget_get_width(words),natural);
            assert(gtk_widget_get_width(words)>=natural);
            if(!capture(window,"library-size-panel-synthetic.png")){step--;break;}
            /* The size buttons step every live cover cell (the slider once read destroyed cells). */
            GtkWidget *larger=with_tooltip(GTK_WIDGET(window),"Larger covers");assert(larger);
            g_signal_emit_by_name(larger,"clicked");g_signal_emit_by_name(larger,"clicked");
            g_signal_emit_by_name(smaller,"clicked");g_signal_emit_by_name(smaller,"clicked");
            LumaActionCenter *center=LUMA_ACTION_CENTER(find(GTK_WIDGET(window),LUMA_TYPE_ACTION_CENTER));
            luma_action_center_fold(center);size_stage=2;
            GtkSelectionModel *model=gtk_grid_view_get_model(GTK_GRID_VIEW(find(GTK_WIDGET(window),GTK_TYPE_GRID_VIEW)));
            assert(GTK_IS_MULTI_SELECTION(model));gtk_selection_model_select_all(model);step--;break;
        }
        if(size_stage==2) {
            /* Several selected: the bar becomes "N selected · Remove… · Done". */
            assert(with_text(find(GTK_WIDGET(window),LUMA_TYPE_ACTION_CENTER),"Remove…"));
            if(!capture(window,"library-selection-synthetic.png")){step--;break;}
            g_action_group_activate_action(G_ACTION_GROUP(g_application_get_default()),"openemu-select-none",NULL);
            GtkSelectionModel *model=gtk_grid_view_get_model(GTK_GRID_VIEW(find(GTK_WIDGET(window),GTK_TYPE_GRID_VIEW)));
            GtkBitset *set=gtk_selection_model_get_selection(model);assert(gtk_bitset_get_size(set)==1);gtk_bitset_unref(set);
            size_stage=3;
        }
        choose_view(window,"list");break;
    case 6:
        if(decoded(GTK_WIDGET(window))<2){assert(++wait_ticks<80);step--;break;}
        if(++settle_ticks<3){step--;break;}settle_ticks=0;
        assert(geometry(GTK_WIDGET(window),"game-list-row")==4);
        if(!capture(window,"library-list-synthetic.png")){step--;break;}choose_view(window,"flow");break;
    case 7:
        if(about_stage==0) {
            if(!capture(window,"library-flow-synthetic.png")){step--;break;}
            g_action_group_activate_action(G_ACTION_GROUP(g_application_get_default()),"openemu-about",NULL);
            about_stage=1;step--;break;
        }
        if(about_stage<3) {
            /* About shows the app's own icon, the OpenEmu tribute and the illustrators. */
            GtkWindow *about=window_with(ADW_TYPE_ABOUT_DIALOG);assert(about);
            AdwAboutDialog *dialog=ADW_ABOUT_DIALOG(find(GTK_WIDGET(about),ADW_TYPE_ABOUT_DIALOG));
            assert(g_strcmp0(adw_about_dialog_get_application_name(dialog),"OpenLator")==0);
            assert(g_strcmp0(adw_about_dialog_get_application_icon(dialog),"io.github.nmcmil.OpenLator")==0);
            assert(gtk_icon_theme_has_icon(gtk_icon_theme_get_for_display(gtk_widget_get_display(GTK_WIDGET(about))),
                                           "io.github.nmcmil.OpenLator"));
            if(++settle_ticks<3){step--;break;}
            if(about_stage==1) {
                if(!capture(about,"about-synthetic.png")){step--;break;}
                GtkWidget *credits=row_titled(GTK_WIDGET(dialog),"Credits");assert(credits);
                gtk_widget_activate(credits);settle_ticks=0;about_stage=2;step--;break;
            }
            if(!with_text(GTK_WIDGET(dialog),"Controller Illustrations")||!with_text(GTK_WIDGET(dialog),"Ricky Romero")) {
                assert(++wait_ticks<20);step--;break;
            }
            if(!capture(about,"about-credits-synthetic.png")){step--;break;}
            assert(adw_dialog_close(ADW_DIALOG(dialog)));settle_ticks=0;wait_ticks=0;about_stage=3;
        }
        g_action_group_activate_action(G_ACTION_GROUP(g_application_get_default()),"openemu-settings",NULL);break;
    case 8: {
        GtkWindow *settings=window_with(ADW_TYPE_PREFERENCES_PAGE);assert(settings);
        /* Settings is a Settings-variant sidebar of pages beside one island, no chooser bar. */
        GtkWidget *pages_nav=find(GTK_WIDGET(settings),LUMA_TYPE_NAVIGATION_SIDEBAR);
        assert(pages_nav && gtk_widget_has_css_class(pages_nav,"lumaui-sidebar-settings"));
        assert(!find(GTK_WIDGET(settings),LUMA_TYPE_ACTION_CENTER));
        if(!capture(settings,"settings-synthetic.png")){step--;break;}gtk_window_destroy(settings);
        oe_linux_ui_set_preference(ui,OE_LINUX_UI_PREFERENCE_HUD_AUTO_HIDE,0);
        oe_linux_ui_set_save_available(ui,1);
        oe_linux_ui_show_game(ui,"Synthetic gameplay");
        break;
    }
    case 9: {
        guint8 pixels[240*160*4];
        for(unsigned y=0;y<160;y++)for(unsigned x=0;x<240;x++) {
            const unsigned i=(y*240+x)*4;pixels[i]=(guint8)(x*255/240);pixels[i+1]=(guint8)(y*255/160);pixels[i+2]=120;pixels[i+3]=255;
        }
        assert(oe_linux_ui_present_rgba_frame(ui,pixels,240,160,240*4,3.0/2.0));
        oe_linux_ui_set_status(ui,"Game saved",0);break;
    }
    case 10: {
        GtkWindow *player=window_with(GTK_TYPE_GL_AREA);assert(player);
        assert(find(GTK_WIDGET(player),LUMA_TYPE_ACTION_CENTER));
        GtkWidget *aspect=find(GTK_WIDGET(player),GTK_TYPE_ASPECT_FRAME);assert(aspect);
        GtkWidget *surface=gtk_widget_get_parent(aspect);
        double ratio=(double)gtk_widget_get_width(surface)/gtk_widget_get_height(surface);
        printf("Initial player surface ratio %.4f expected %.4f\n",ratio,3.0/2.0);
        assert(fabs(ratio-3.0/2.0)<.02);
        GtkWidget *toast=find(GTK_WIDGET(player),LUMA_TYPE_TOAST);assert(toast);
        assert(luma_toast_get_timeout_ms(LUMA_TOAST(toast))==2400);
        if(!capture(player,"player-toast-synthetic.png")){step--;break;}wait_ticks=0;break;
    }
    case 11: {
        if(++wait_ticks<9){step--;break;}
        GtkWindow *player=window_with(GTK_TYPE_GL_AREA);assert(player);
        GtkWidget *toast=find(GTK_WIDGET(player),LUMA_TYPE_TOAST);assert(!toast || !gtk_widget_get_mapped(toast));
        if(!capture(player,"player-synthetic.png")){step--;break;}
        GtkWidget *full=with_tooltip(GTK_WIDGET(player),"Enter Full Screen");assert(GTK_IS_BUTTON(full));
        g_signal_emit_by_name(full,"clicked");wait_ticks=0;fullscreen_stage=1;break;
    }
    case 12: {
        /* Fullscreen hides the title bar and the frame; a WM-less X server may refuse the state. */
        GtkWindow *player=window_with(GTK_TYPE_GL_AREA);assert(player);
        if(fullscreen_stage==1) {
            if(!gtk_window_is_fullscreen(player) && ++wait_ticks<8){step--;break;}
            if(gtk_window_is_fullscreen(player)) {
                GtkWidget *toolbar=find(GTK_WIDGET(player),ADW_TYPE_TOOLBAR_VIEW);
                assert(toolbar && !adw_toolbar_view_get_reveal_top_bars(ADW_TOOLBAR_VIEW(toolbar)));
                assert(with_tooltip(GTK_WIDGET(player),"Exit Full Screen"));
                if(++settle_ticks<4){step--;break;}settle_ticks=0;
                if(!capture(player,"player-fullscreen-synthetic.png")){step--;break;}
                printf("Fullscreen: top bar hidden, exit control shown\n");
            } else printf("Fullscreen: this X server did not grant the state; not verified here\n");
            gtk_window_unfullscreen(player);fullscreen_stage=2;wait_ticks=0;step--;break;
        }
        if(gtk_window_is_fullscreen(player) && ++wait_ticks<8){step--;break;}
        if(fullscreen_stage==2) {
            GtkWidget *quit=with_tooltip(GTK_WIDGET(player),"Quit Game");assert(GTK_IS_BUTTON(quit));
            g_signal_emit_by_name(quit,"clicked");
            /* The controller asks before a game with a library file closes. */
            oe_linux_ui_ask_quick_save(ui,"Synthetic Game",
                "This replaces your quick save from today at 10:30 AM. That one is kept as your previous quick save.",0);
            fullscreen_stage=3;wait_ticks=0;step--;break;
        }
        if(fullscreen_stage==3) {
            /* The kit's save sheet hangs from the player's title bar: Save, then
             * Cancel, then Don't save set apart below. */
            LumaSaveSheet *sheet=luma_save_sheet_get_for_window(player);
            if(!sheet || !gtk_widget_has_css_class(GTK_WIDGET(sheet),"open")){assert(++wait_ticks<40);step--;break;}
            if(++settle_ticks<4){step--;break;}settle_ticks=0;
            assert(g_strcmp0(gtk_label_get_label(luma_save_sheet_get_title_label(sheet)),"Quick save before closing?")==0);
            GtkWidget *card=luma_save_sheet_get_card(sheet);
            GtkWidget *buttons[]={GTK_WIDGET(luma_save_sheet_get_primary_button(sheet)),
                GTK_WIDGET(luma_save_sheet_get_cancel_button(sheet)),GTK_WIDGET(luma_save_sheet_get_discard_button(sheet))};
            assert(g_strcmp0(gtk_button_get_label(GTK_BUTTON(buttons[0])),"Save")==0);
            assert(g_strcmp0(gtk_button_get_label(GTK_BUTTON(buttons[1])),"Cancel")==0);
            assert(gtk_widget_get_visible(buttons[2]) && gtk_widget_has_focus(buttons[0]));
            graphene_rect_t c,b[3],h;
            assert(gtk_widget_compute_bounds(card,GTK_WIDGET(player),&c));
            for(guint i=0;i<3;i++) assert(gtk_widget_compute_bounds(buttons[i],GTK_WIDGET(player),&b[i]));
            GtkWidget *header=find(GTK_WIDGET(player),ADW_TYPE_HEADER_BAR);
            const double top=header && gtk_widget_compute_bounds(header,GTK_WIDGET(player),&h)?h.origin.y+h.size.height:0;
            printf("Quick save sheet: card %.0f,%.0f %.0fx%.0f under title bar at %.0f; Save y %.0f, Cancel y %.0f, Don't save y %.0f\n",
                   c.origin.x,c.origin.y,c.size.width,c.size.height,top,b[0].origin.y,b[1].origin.y,b[2].origin.y);
            assert(fabs(c.origin.y-top)<=2 && c.size.width<=360.5);
            assert(b[0].origin.y<b[1].origin.y && b[1].origin.y<b[2].origin.y);
            if(!capture(player,"player-quick-save-sheet-synthetic.png")){step--;break;}
            luma_save_sheet_activate_cancel(sheet);fullscreen_stage=4;wait_ticks=0;step--;break;
        }
        if(fullscreen_stage==4) {
            if(luma_save_sheet_get_for_window(player)){assert(++wait_ticks<40);step--;break;}
            char *picture=g_build_filename(g_getenv("DEV_ARTIFACT_DIR"),"player-quick-save-sheet-synthetic.png",NULL);
            oe_linux_ui_ask_continue(ui,"synthetic-game","Synthetic Game",
                "Your quick save from today at 10:30 AM is newer than the game's own save.",picture);
            g_free(picture);fullscreen_stage=5;wait_ticks=0;step--;break;
        }
        if(fullscreen_stage==5) {
            /* Opening a game: the same sheet on the library window, with the quick save's picture. */
            GtkWindow *library=NULL;LumaSaveSheet *sheet=NULL;
            GListModel *windows=gtk_window_get_toplevels();
            for(guint i=0;i<g_list_model_get_n_items(windows) && !sheet;i++){
                GtkWindow *window=g_list_model_get_item(windows,i);
                if((sheet=luma_save_sheet_get_for_window(window))) library=window;
                g_object_unref(window);
            }
            if(!sheet || !gtk_widget_has_css_class(GTK_WIDGET(sheet),"open")){assert(++wait_ticks<40);step--;break;}
            if(++settle_ticks<4){step--;break;}settle_ticks=0;
            assert(library!=player);
            assert(g_strcmp0(gtk_label_get_label(luma_save_sheet_get_title_label(sheet)),"Continue from your quick save?")==0);
            assert(g_strcmp0(gtk_button_get_label(luma_save_sheet_get_primary_button(sheet)),"Continue")==0);
            /* Cancel stays Cancel (dismissing starts nothing); Start Over is its own button:
             * the kit's extra choice, or on older kits the second button relabelled. */
            assert(g_strcmp0(gtk_button_get_label(luma_save_sheet_get_cancel_button(sheet)),"Start Over")!=0);
            GtkButton *second=luma_save_sheet_get_discard_button(sheet);
            assert(!gtk_widget_get_visible(GTK_WIDGET(second)) || g_strcmp0(gtk_button_get_label(second),"Start Over")==0);
            GtkWidget *shot=find(luma_save_sheet_get_card(sheet),GTK_TYPE_PICTURE);
            assert(shot && gtk_widget_has_css_class(shot,"openemu-continue-shot"));
            graphene_rect_t c;assert(gtk_widget_compute_bounds(luma_save_sheet_get_card(sheet),GTK_WIDGET(library),&c));
            printf("Continue sheet: card %.0f,%.0f %.0fx%.0f, picture %dx%d\n",c.origin.x,c.origin.y,c.size.width,c.size.height,
                   gtk_widget_get_width(shot),gtk_widget_get_height(shot));
            assert(gtk_widget_get_width(shot)<=240);
            if(!capture(library,"library-continue-sheet-synthetic.png")){step--;break;}
            luma_save_sheet_activate_cancel(sheet);fullscreen_stage=6;wait_ticks=0;step--;break;
        }
        if(fullscreen_stage==6) {
            GListModel *windows=gtk_window_get_toplevels();gboolean open=FALSE;
            for(guint i=0;i<g_list_model_get_n_items(windows);i++){
                GtkWindow *window=g_list_model_get_item(windows,i);
                open=open||luma_save_sheet_get_for_window(window)!=NULL;g_object_unref(window);
            }
            if(open){assert(++wait_ticks<40);step--;break;}
            fullscreen_stage=7;
        }
        GtkWidget *more=with_tooltip(GTK_WIDGET(player),"Game options");assert(GTK_IS_BUTTON(more));
        closed_bar=bar_shape(find(GTK_WIDGET(player),LUMA_TYPE_ACTION_CENTER));
        g_signal_emit_by_name(more,"clicked");break;
    }
    case 13: {
        GtkWindow *player=window_with(GTK_TYPE_GL_AREA);assert(player);
        LumaActionCenter *center=LUMA_ACTION_CENTER(find(GTK_WIDGET(player),LUMA_TYPE_ACTION_CENTER));
        assert(g_strcmp0(luma_action_center_get_grown(center),"game-options")==0);
        if(!capture(player,"player-options-synthetic.png")){step--;break;}
        assert_bar_kept(GTK_WIDGET(center),"Game options open");
        luma_action_center_fold(center);
        GtkWidget *audio=with_tooltip(GTK_WIDGET(player),"Volume");assert(GTK_IS_BUTTON(audio));
        g_signal_emit_by_name(audio,"clicked");break;
    }
    case 14: {
        GtkWindow *player=window_with(GTK_TYPE_GL_AREA);assert(player);
        GtkWidget *scale=find(GTK_WIDGET(player),GTK_TYPE_SCALE);assert(scale);
        gtk_range_set_value(GTK_RANGE(scale),.5);break;
    }
    case 15: {
        GtkWindow *player=window_with(GTK_TYPE_GL_AREA);assert(player);
        if(!capture(player,"player-volume-synthetic.png")){step--;break;}
        LumaActionCenter *center=LUMA_ACTION_CENTER(find(GTK_WIDGET(player),LUMA_TYPE_ACTION_CENTER));
        assert_bar_kept(GTK_WIDGET(center),"Volume open");
        luma_action_center_fold(center);
        GtkWidget *audio=with_tooltip(GTK_WIDGET(player),"Volume");assert(GTK_IS_BUTTON(audio));
        g_signal_emit_by_name(audio,"clicked");break;
    }
    case 16: {
        GtkWindow *player=window_with(GTK_TYPE_GL_AREA);assert(player);
        GtkWidget *scale=find(GTK_WIDGET(player),GTK_TYPE_SCALE);assert(scale);
        assert(fabs(gtk_range_get_value(GTK_RANGE(scale))-.5)<.01);
        luma_action_center_fold(LUMA_ACTION_CENTER(find(GTK_WIDGET(player),LUMA_TYPE_ACTION_CENTER)));
        oe_linux_ui_show_library(ui);
        char *preview=synthetic_cover("saved-preview.png",320,180,0x4f7aa1ff);
        OELinuxUISavedSession saves[]={{"save-a","Atlas Quest","Auto Save · Today, 10:30 AM",preview},{"save-b","Pocket Circuit with a long title that must truncate on compact displays","Manual Save · Yesterday, 8:00 PM",NULL}};
        assert(oe_linux_ui_set_saved_sessions(ui,saves,2,0,3));
        OELinuxUISavedSession last={"save-c","River Crossing","Auto Save · Yesterday, 7:00 PM",preview};
        assert(!oe_linux_ui_set_saved_sessions(ui,&last,1,1,3));
        assert(oe_linux_ui_set_saved_sessions(ui,&last,1,2,3));g_free(preview);
        g_action_group_activate_action(G_ACTION_GROUP(g_application_get_default()),"openemu-section",g_variant_new_string("states"));
        break;
    }
    case 17:
        if(saved_size_stage==0) {
            if(!capture(window,"saved-sessions-synthetic.png")){step--;break;}
            gtk_window_set_default_size(window,360,800);saved_size_stage=1;settle_ticks=0;step--;break;
        }
        if(++settle_ticks<3){step--;break;}
        if(saved_size_stage==1) {
            int minimum,natural;gtk_widget_measure(GTK_WIDGET(window),GTK_ORIENTATION_HORIZONTAL,-1,&minimum,&natural,NULL,NULL);
            printf("Populated saved-session page minimum width %d\n",minimum);assert(minimum<=360);
            if(!capture(window,"saved-sessions-compact-synthetic.png")){step--;break;}
            gtk_window_set_default_size(window,1200,800);saved_size_stage=2;settle_ticks=0;step--;break;
        }
        {GtkWidget *browse=with_tooltip(GTK_WIDGET(window),"Browse");assert(GTK_IS_BUTTON(browse));browse_width=gtk_widget_get_width(browse);g_signal_emit_by_name(browse,"clicked");}
        break;
    case 18: {
        GtkWidget *browse=with_tooltip(GTK_WIDGET(window),"Browse");assert(browse);
        assert(abs(gtk_widget_get_width(browse)-browse_width)<=1);
        GtkWidget *menu=find(GTK_WIDGET(window),LUMA_TYPE_FLOATING_MENU);assert(menu);
        if(!capture(window,"browse-picker-synthetic.png")){step--;break;}
        g_object_ref(menu);
        g_action_group_activate_action(G_ACTION_GROUP(g_application_get_default()),"openemu-section",g_variant_new_string("library"));
        luma_floating_menu_close(LUMA_FLOATING_MENU(menu));g_object_unref(menu);
        oe_linux_ui_show_game(ui,"Synthetic gameplay");
        OELinuxUISaveState saves[]={{"save-a","Auto Save","Today, 10:30 AM"},{"save-b","Manual Save","Yesterday, 8:00 PM"}};
        assert(oe_linux_ui_set_save_states(ui,saves,2));break;
    }
    case 19: {
        GtkWindow *player=window_with(GTK_TYPE_GL_AREA);assert(player);
        GtkWidget *save=with_tooltip(GTK_WIDGET(player),"Save game");assert(GTK_IS_BUTTON(save));g_signal_emit_by_name(save,"clicked");break;
    }
    case 20: {
        GtkWindow *player=window_with(GTK_TYPE_GL_AREA);assert(player);
        /* Save grows the bar in place (a new snapshot, the quick save, the states). */
        LumaActionCenter *center=LUMA_ACTION_CENTER(find(GTK_WIDGET(player),LUMA_TYPE_ACTION_CENTER));assert(center);
        assert(g_strcmp0(luma_action_center_get_grown(center),"game-save")==0);
        if(!capture(player,"player-save-picker-synthetic.png")){step--;break;}
        luma_action_center_fold(center);oe_linux_ui_quit(ui);return G_SOURCE_REMOVE;
    }
    }
    return G_SOURCE_CONTINUE;
}
int main(void) {
    setvbuf(stdout,NULL,_IONBF,0);
    g_log_set_always_fatal(G_LOG_FATAL_MASK|G_LOG_LEVEL_CRITICAL);
    if(g_getenv("OE_VISUAL_DARK")) {
        adw_init();
        GSettings *interface=g_settings_new("org.gnome.desktop.interface");
        assert(g_settings_set_string(interface,"color-scheme","prefer-dark"));
        g_object_unref(interface);
    }
    ui=oe_linux_ui_create("io.github.nmcmil.OpenLator.LibraryPolishDiagnostic");assert(ui);
    oe_linux_ui_set_locations(ui,"/var/player-home/.local/share/openlator","/var/player-home/.local/share/openlator/ROMs",
        "/var/player-home/.local/share/openlator/Save States","/var/player-home/.local/share/openlator/Screenshots");
    /* The real system list, so captures show the names and glyphs a library has. */
    static const char *const names[]={"3DO","Arcade","Atari 8-bit","Atari 2600","Atari 5200","Atari 7800","Atari Jaguar",
        "Atari Lynx","ColecoVision","Commodore 64","Dreamcast","Famicom Disk System","Game Boy","Game Boy Advance",
        "Game Gear","GameCube","Intellivision","MSX","NeoGeo Pocket","Nintendo (NES)","Nintendo 64","Nintendo DS",
        "Odyssey²","PC-FX","Pokémon mini","Sega 32X","Sega Master System","Sega Mega Drive","Sega Mega-CD",
        "Sega Saturn","SG-1000","Sony PlayStation","Sony PlayStation 2","Sony PSP","Super Nintendo (SNES)",
        "TurboGrafx-16","Vectrex","Virtual Boy","WonderSwan","Supervision"};
    static const char *const art[]={"3do","arcade","atari8bit","atari2600","atari5200","atari7800","jaguar","lynx",
        "colecovision","c64","dc","famicom","gameboy","gba","gamegear","gamecube","intellivision","msx","neogeopocket",
        "nes","n64","nds","odyssey2","pcfx","pokemonmini","32x_na","sms","genesis","segacd","saturn","sg1000","psx",
        NULL,"psp","snes","pce","vectrex","vb","wonderswan","supervision"};
    OELinuxUISidebarItem rows[G_N_ELEMENTS(names)]={0};char ids[G_N_ELEMENTS(names)][16];char *paths[G_N_ELEMENTS(names)]={0};
    for (unsigned i=0;i<G_N_ELEMENTS(names);i++) {
        snprintf(ids[i],16,"system%u",i);
        if(art[i]){char *file=g_strdup_printf("/work/Resources/Systems/%s_library.png",art[i]);
            if(g_file_test(file,G_FILE_TEST_EXISTS))paths[i]=file;else g_free(file);}
        rows[i]=(OELinuxUISidebarItem){.identifier=ids[i],.name=names[i],.icon_name=paths[i],.game_count=i==13?3:0};
    }
    assert(oe_linux_ui_set_systems(ui,rows,G_N_ELEMENTS(names)));
    g_timeout_add(400,check,NULL);assert(oe_linux_ui_run(ui)==0);oe_linux_ui_destroy(ui);
    puts("Library empty action, native floating bar, icon and GTK popover/sidebar scroll regression passed");
}
