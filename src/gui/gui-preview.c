/**
 * @file    gui-preview.c
 * @brief
 *
 * Copyright (C) 2009 Gummi Developers
 * All Rights reserved.
 *
 * Permission is hereby granted, free of charge, to any person
 * obtaining a copy of this software and associated documentation
 * files (the "Software"), to deal in the Software without
 * restriction, including without limitation the rights to use,
 * copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following
 * conditions:
 *
 * The above copyright notice and this permission notice shall be
 * included in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
 * EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES
 * OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 * NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
 * HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
 * WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 * OTHER DEALINGS IN THE SOFTWARE.
 */

#include "gui/gui-preview.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cairo.h>
#include <glib.h>
#include <gdk/gdk.h>
#include <gtk/gtk.h>
#include <math.h>
#include <poppler.h>

#ifdef WIN32
  #include "syncTeX/synctex_parser.h"
#else
  #include <synctex_parser.h>
#endif

#include "configfile.h"
#include "constants.h"
#include "environment.h"
#include "motion.h"
#include "gui/gui-main.h"

#ifdef HAVE_CONFIG_H
#   include "config.h"
#endif

// compatibility fixes for libsynctex (>=1.16 && <=2.00):
#ifdef USE_SYNCTEX1
  typedef synctex_scanner_t synctex_scanner_p;
  typedef synctex_node_t synctex_node_p;
  #define synctex_display_query(scanner, file, line, column, page) synctex_display_query(scanner, file, line, column)
  #define synctex_scanner_next_result(scanner) synctex_next_result(scanner)
#endif

#define page_inner(pc,i) (((pc)->pages + (i))->inner)
#define page_outer(pc,i) (((pc)->pages + (i))->outer)

enum {
    ZOOM_FIT_BOTH = 0,
    ZOOM_FIT_WIDTH,
    ZOOM_CROP_MARGINS,
    ZOOM_50,
    ZOOM_70,
    ZOOM_85,
    ZOOM_100,
    ZOOM_125,
    ZOOM_150,
    ZOOM_200,
    ZOOM_300,
    ZOOM_400,
    N_ZOOM_SIZES
};

static gfloat list_sizes[] = {-1, -1, -1, 0.50, 0.70, 0.85, 1.0, 1.25, 1.5, 2.0,
                              3.0, 4.0};

extern Gummi* gummi;
extern GummiGui* gui;

typedef struct {
    gint page;
    gint x; // of lower left corner
    gint y; // of lower left corner
    gint width;
    gint height;
    gint score;
} SyncNode;

////////////////////////////////////////////////////////////////////////////////

// Update functions, to update cached values and gui-parameters after changes
static void update_scaled_size (GuPreviewGui* pc);
static void update_fit_scale (GuPreviewGui* pc);
static void update_current_page (GuPreviewGui* pc);
static void update_drawarea_size (GuPreviewGui *pc);
static void update_page_sizes (GuPreviewGui* pc);
static void update_prev_next_page (GuPreviewGui* pc);
static void update_page_input (GuPreviewGui* pc);

// Simplicity functions for page layout
inline static gboolean is_continuous (GuPreviewGui* pc);

// Functions for infos about the GUI */
inline static gboolean is_vscrollbar_visible (GuPreviewGui* pc);
inline static gboolean is_hscrollbar_visible (GuPreviewGui* pc);

// Functions for simpler accessing of the array and struct data
inline static gdouble get_page_height (GuPreviewGui* pc, int page);
inline static gdouble get_page_width (GuPreviewGui* pc, int page);
inline static gboolean is_crop_mode (GuPreviewGui* pc);
static gdouble get_page_scale (GuPreviewGui* pc, int page);
static gdouble get_disp_page_width (GuPreviewGui* pc, int page);
static gdouble get_disp_page_height (GuPreviewGui* pc, int page);
static gdouble get_page_origin_x (GuPreviewGui* pc, int page);
static gdouble get_page_origin_y (GuPreviewGui* pc, int page);
static gdouble get_page_margin_pad (GuPreviewGui* pc);
static void ensure_all_crop_boxes (GuPreviewGui* pc);
static gboolean update_crop_scales (GuPreviewGui* pc);
static void previewgui_invalidate_renderings (GuPreviewGui* pc);

inline static gint get_document_margin (GuPreviewGui* pc);
inline static gint get_page_margin (GuPreviewGui* pc);

// Other functions
static void block_handlers_current_page (GuPreviewGui* pc);
static void unblock_handlers_current_page (GuPreviewGui* pc);
static void set_fit_mode (GuPreviewGui* pc, enum GuPreviewFitModes fit_mode);

static gboolean on_page_input_lost_focus (GtkWidget *widget, GdkEvent *event,
                                          gpointer user_data);
static gboolean focus_active_editor_idle (gpointer user_data);
static gboolean update_status_label_idle (gpointer user_data);
static void on_combo_sizes_popup_shown (GObject *object, GParamSpec *pspec,
                                        gpointer user_data);
static const gchar* previewgui_get_pdf_path (GuPreviewGui* pc);

static gboolean on_button_pressed (GtkWidget* w, GdkEventButton* e, void* user);

// Functions for layout and painting
static gint page_offset_x (GuPreviewGui* pc, gint page, gdouble x);
static gint page_offset_y (GuPreviewGui* pc, gint page, gdouble y);
static void paint_page (cairo_t *cr, GuPreviewGui* pc, gint page, gint x, gint y);
static cairo_surface_t* get_page_rendering (GuPreviewGui* pc, int page);
static gboolean remove_page_rendering (GuPreviewGui* pc, gint page);

// Functions for syncronizing editor and preview via SyncTeX
static gboolean synctex_run_parser (GuPreviewGui* pc, GtkTextIter *sync_to, gchar* tex_file);
static void synctex_filter_results (GuPreviewGui* pc, GtkTextIter *sync_to);
static void synctex_scroll_to_node (GuPreviewGui* pc, SyncNode* node);
static SyncNode* synctex_one_node_found (GuPreviewGui* pc);
static void synctex_merge_nodes (GuPreviewGui* pc);
static void synctex_clear_sync_nodes (GuPreviewGui* pc);

// Page Layout functions
static inline LayeredRectangle get_fov (GuPreviewGui* pc);
static void update_page_positions (GuPreviewGui* pc);
static gboolean layered_rectangle_intersect (const LayeredRectangle *src1,
                                             const LayeredRectangle *src2,
                                             LayeredRectangle *dest);

static void previewgui_set_scale (GuPreviewGui* pc, gdouble scale, gdouble x, gdouble y);

////////////////////////////////////////////////////////////////////////////////


GuPreviewGui* previewgui_init (GtkBuilder * builder) {
    g_return_val_if_fail (GTK_IS_BUILDER (builder), NULL);

    GuPreviewGui* p = g_new0 (GuPreviewGui, 1);

    p->scrollw = GTK_WIDGET (gtk_builder_get_object (builder, "preview_scrollw"));
    p->viewport = GTK_VIEWPORT (gtk_builder_get_object (builder, "preview_vport"));
    p->drawarea = GTK_WIDGET (gtk_builder_get_object (builder, "preview_draw"));
    p->toolbar = GTK_WIDGET (gtk_builder_get_object (builder, "preview_toolbar"));

    p->combo_sizes =
        GTK_COMBO_BOX  (gtk_builder_get_object (builder, "combo_preview_size"));
    p->model_sizes =
        GTK_TREE_MODEL (gtk_builder_get_object (builder, "model_preview_size"));

    p->page_next = GTK_WIDGET (gtk_builder_get_object (builder, "page_next"));
    p->page_prev = GTK_WIDGET (gtk_builder_get_object (builder, "page_prev"));
    p->page_label = GTK_WIDGET (gtk_builder_get_object (builder, "page_label"));
    p->page_input = GTK_WIDGET (gtk_builder_get_object (builder, "page_input"));
    p->preview_pause =
        GTK_TOGGLE_TOOL_BUTTON (gtk_builder_get_object (builder, "preview_pause"));
    p->status_label =
        GTK_WIDGET (gtk_builder_get_object (builder, "preview_status_label"));

    if (p->status_label != NULL) {
        GtkCssProvider* status_css = gtk_css_provider_new ();
        const gchar* css_data =
            ".gummi-status-ok {\n"
            "   background-color: #2e9e44;\n"
            "   color: #ffffff;\n"
            "   border-radius: 4px;\n"
            "   padding: 2px 8px;\n"
            "   font-weight: bold;\n"
            "}\n"
            ".gummi-status-building {\n"
            "   background-color: #f0b429;\n"
            "   color: #1f1f1f;\n"
            "   border-radius: 4px;\n"
            "   padding: 2px 8px;\n"
            "   font-weight: bold;\n"
            "}\n"
            ".gummi-status-error {\n"
            "   background-color: #d64545;\n"
            "   color: #ffffff;\n"
            "   border-radius: 4px;\n"
            "   padding: 2px 8px;\n"
            "   font-weight: bold;\n"
            "}\n";
        gtk_css_provider_load_from_data (status_css, css_data, -1, NULL);
        GtkStyleContext* ctx = gtk_widget_get_style_context (p->status_label);
        gtk_style_context_add_provider (ctx, GTK_STYLE_PROVIDER (status_css),
                                        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref (status_css);
    }

    p->page_layout_single_page = GTK_RADIO_MENU_ITEM
        (gtk_builder_get_object (builder, "page_layout_single_page"));
    p->page_layout_one_column = GTK_RADIO_MENU_ITEM
        (gtk_builder_get_object (builder, "page_layout_one_column"));
    p->update_timer = 0;
    
    p->uri = NULL;
    p->doc = NULL;
    p->preview_on_idle = FALSE;
    p->errormode = FALSE;
    
    p->hadj = gtk_scrolled_window_get_hadjustment (GTK_SCROLLED_WINDOW (p->scrollw));
    p->vadj = gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (p->scrollw));

    // Event handlers:
    gtk_widget_add_events (p->drawarea, GDK_SCROLL_MASK
                                      | GDK_BUTTON_PRESS_MASK
                                      | GDK_BUTTON_MOTION_MASK);

    // Signals:
    p->page_input_changed_handler = g_signal_connect (p->page_input,
            "changed", G_CALLBACK (on_page_input_changed), p);
    g_signal_connect (p->page_input,
            "focus-out-event", G_CALLBACK(on_page_input_lost_focus), p);
    p->combo_sizes_changed_handler = g_signal_connect (p->combo_sizes,
            "changed", G_CALLBACK (on_combo_sizes_changed), p);
    gtk_widget_set_focus_on_click (GTK_WIDGET (p->combo_sizes), FALSE);
    g_signal_connect (p->combo_sizes,
            "notify::popup-shown", G_CALLBACK (on_combo_sizes_popup_shown), p);
    g_signal_connect (p->page_prev,
            "clicked", G_CALLBACK (on_prev_page_clicked), p);
    g_signal_connect (p->page_next,
            "clicked", G_CALLBACK (on_next_page_clicked), p);

    p->on_resize_handler = g_signal_connect (p->scrollw, "size-allocate",
            G_CALLBACK (on_resize), p);

    p->on_draw_handler = g_signal_connect (p->drawarea, "draw",
            G_CALLBACK (on_draw), p);

    g_signal_connect (p->drawarea, "scroll-event",
                      G_CALLBACK (on_scroll), p);
    g_signal_connect (p->drawarea, "button-press-event",
                      G_CALLBACK (on_button_pressed), p);
    g_signal_connect (p->drawarea, "motion-notify-event",
                      G_CALLBACK (on_motion), p);

    p->hvalue_changed_handler = g_signal_connect (p->hadj, "value-changed",
                      G_CALLBACK (on_adj_changed), p);
    p->vvalue_changed_handler = g_signal_connect (p->vadj, "value-changed",
                      G_CALLBACK (on_adj_changed), p);
    p->hchanged_handler = g_signal_connect (p->hadj, "changed",
                      G_CALLBACK (on_adj_changed), p);
    p->vchanged_handler = g_signal_connect (p->vadj, "changed",
                      G_CALLBACK (on_adj_changed), p);


    // The error panel is now imported from Glade. The following
    // functions re-parent the panel widgets for use in Gummi
    GtkWidget *holder =
        GTK_WIDGET(gtk_builder_get_object (builder, "errorwindow"));
    p->errorpanel =
        GTK_WIDGET(gtk_builder_get_object (builder, "errorpanel"));

    gtk_container_remove(GTK_CONTAINER(holder), p->errorpanel);
    g_object_unref(holder);

    // The scale to correct for the users DPI
    gdouble screen_dpi = gdk_screen_get_resolution (
						 gdk_screen_get_default());

    if (screen_dpi == -1) screen_dpi = 96.0;
	gdouble poppler_scale = screen_dpi / 72.0;
    slog (L_DEBUG, "Preview detected screen DPI at %.1f\n", screen_dpi);

    int i;
    for (i = ZOOM_50; i < N_ZOOM_SIZES; i++) {
        list_sizes[i] *= poppler_scale;
    }

    if (config_value_as_str_equals ("Preview", "pagelayout", "single_page")) {
        gtk_check_menu_item_set_active(
                GTK_CHECK_MENU_ITEM(p->page_layout_single_page), TRUE);
        p->pageLayout = POPPLER_PAGE_LAYOUT_SINGLE_PAGE;
    } else  {
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(
                    p->page_layout_one_column), TRUE);
        p->pageLayout = POPPLER_PAGE_LAYOUT_ONE_COLUMN;
    }

    if (config_get_boolean ("Compile", "pause")) {
        gtk_toggle_tool_button_set_active (p->preview_pause, TRUE);
    }

    previewgui_update_status_label (p);

    slog (L_INFO, "Using libpoppler %s\n", poppler_get_version ());
    return p;
}

inline static gint get_document_margin (GuPreviewGui* pc) {
    if (pc->pageLayout == POPPLER_PAGE_LAYOUT_SINGLE_PAGE) {
        return 0;
    } else {
        return DOCUMENT_MARGIN;
    }
}

inline static gint get_page_margin (GuPreviewGui* pc) {
    return PAGE_MARGIN;
}

static void block_handlers_current_page (GuPreviewGui* pc) {
    g_signal_handler_block(pc->hadj, pc->hvalue_changed_handler);
    g_signal_handler_block(pc->vadj, pc->vvalue_changed_handler);
    g_signal_handler_block(pc->hadj, pc->hchanged_handler);
    g_signal_handler_block(pc->vadj, pc->vchanged_handler);
}

static void unblock_handlers_current_page (GuPreviewGui* pc) {
    g_signal_handler_unblock(pc->hadj, pc->hvalue_changed_handler);
    g_signal_handler_unblock(pc->vadj, pc->vvalue_changed_handler);
    g_signal_handler_unblock(pc->hadj, pc->hchanged_handler);
    g_signal_handler_unblock(pc->vadj, pc->vchanged_handler);
}

inline static gboolean is_vscrollbar_visible (GuPreviewGui* pc) {
    GtkAllocation alloc1, alloc2;
    gtk_widget_get_allocation(pc->scrollw, &alloc1);
    gtk_widget_get_allocation(GTK_WIDGET(pc->viewport), &alloc2);

    return alloc1.width != alloc2.width;
}

inline static gboolean is_hscrollbar_visible (GuPreviewGui* pc) {
    GtkAllocation alloc1, alloc2;
    gtk_widget_get_allocation(pc->scrollw, &alloc1);
    gtk_widget_get_allocation(GTK_WIDGET(pc->viewport), &alloc2);

    return alloc1.height != alloc2.height;
}

G_MODULE_EXPORT
void previewgui_page_layout_radio_changed(GtkMenuItem *radioitem, gpointer data) {
    //L_F_DEBUG;

    if (!gtk_check_menu_item_get_active (GTK_CHECK_MENU_ITEM(radioitem))) {
        return;
    }

    GuPreviewGui* pc = gui->previewgui;

    PopplerPageLayout pageLayout;
    if (gtk_check_menu_item_get_active(
                GTK_CHECK_MENU_ITEM(pc->page_layout_single_page))) {
        pageLayout = POPPLER_PAGE_LAYOUT_SINGLE_PAGE;
        config_set_string ("Preview", "pagelayout", "single_page");
    } else {
        pageLayout = POPPLER_PAGE_LAYOUT_ONE_COLUMN;
        config_set_string ("Preview", "pagelayout", "one_column");
    }

    previewgui_set_page_layout(gui->previewgui, pageLayout);
}

static gboolean previewgui_animated_scroll_step(gpointer data) {
    //L_F_DEBUG;
    GuPreviewGui* pc = GU_PREVIEW_GUI(data);

    if (pc->ascroll_steps_left == 0) {

        return FALSE;
    } else if (pc->ascroll_steps_left == 1) {

        block_handlers_current_page(pc);
        previewgui_goto_xy (pc, pc->ascroll_end_x, pc->ascroll_end_y);
        unblock_handlers_current_page(pc);
        return FALSE;
    } else {

        pc->ascroll_steps_left -= 1;

        gdouble r = (2.*pc->ascroll_steps_left) / ASCROLL_STEPS - 1;
        gdouble r2 = r*r;

        gdouble rel_dist = 0.5*(ASCROLL_CONST_A * r2 * r2 * r +
                ASCROLL_CONST_B * r2 * r + ASCROLL_CONST_C * r) + 0.5;
        gdouble new_x = pc->ascroll_end_x + pc->ascroll_dist_x*rel_dist;
        gdouble new_y = pc->ascroll_end_y + pc->ascroll_dist_y*rel_dist;

        block_handlers_current_page(pc);
        previewgui_goto_xy (pc, new_x, new_y);
        unblock_handlers_current_page(pc);

        return TRUE;
    }
}

static void update_fit_scale(GuPreviewGui* pc) {

    if (g_active_tab == NULL || g_active_tab->fit_mode == FIT_NUMERIC) {
        return;
    }
    if (g_active_tab->fit_mode == FIT_CROP) {
        ensure_all_crop_boxes (pc);
        if (update_crop_scales (pc)) {
            previewgui_invalidate_renderings (pc);
            update_scaled_size (pc);
            update_page_positions (pc);
            update_drawarea_size (pc);
            gtk_widget_queue_draw (pc->drawarea);
        }
        return;
    }
    //L_F_DEBUG;

    GdkWindow *viewport_window;
    gint view_width_without_bar;
    gint view_height_without_bar;

    gdouble width_scaling;
    gdouble height_scaling;
    gdouble width_non_scaling;
    gdouble height_non_scaling;

    width_scaling = pc->width_pages;
    width_non_scaling = 2*get_document_margin(pc);

    if (is_continuous(pc)) {
        height_scaling = pc->max_page_height;
        height_non_scaling = 2*get_document_margin(pc);
    } else {
        height_scaling = get_page_height(pc, pc->current_page);
        height_non_scaling = 2*get_document_margin(pc);
    }

    gdouble full_height_scaling = pc->height_pages;
    gdouble full_height_non_scaling = (pc->n_pages-1) * get_page_margin(pc) +
        2*get_document_margin(pc);

    gint spacing;
    GtkRequisition req;
    gtk_widget_style_get (pc->scrollw, "scrollbar_spacing", &spacing, NULL);
    gtk_widget_get_preferred_size (gtk_scrolled_window_get_hscrollbar(
                GTK_SCROLLED_WINDOW(pc->scrollw)), &req, NULL);

    gint vscrollbar_width = spacing + req.width;
    gint hscrollbar_height = spacing + req.height;

    viewport_window = gtk_viewport_get_view_window (pc->viewport);
    view_width_without_bar = gdk_window_get_width (viewport_window);
    view_height_without_bar = gdk_window_get_height (viewport_window);

    if (gtk_widget_get_visible (gtk_scrolled_window_get_vscrollbar(
                    GTK_SCROLLED_WINDOW(pc->scrollw)))) {
        view_width_without_bar += vscrollbar_width;
    }

    if (gtk_widget_get_visible(gtk_scrolled_window_get_hscrollbar(
                    GTK_SCROLLED_WINDOW(pc->scrollw)))) {
        view_height_without_bar += hscrollbar_height;
    }
    gint view_width_with_bar = view_width_without_bar - vscrollbar_width;

    gdouble scale_height_without_bar = (view_height_without_bar -
            height_non_scaling) / height_scaling;
    gdouble scale_full_height_without_bar = (view_height_without_bar -
            full_height_non_scaling) / full_height_scaling;
    gdouble scale_width_without_bar = (view_width_without_bar -
            width_non_scaling)  / width_scaling;
    gdouble scale_width_with_bar = (view_width_with_bar - width_non_scaling) /
        width_scaling;
    gdouble scale_both = MIN(scale_width_without_bar, scale_height_without_bar);
    gdouble scale_both_full = MIN(scale_width_without_bar,
            scale_full_height_without_bar);

    // When the preview window size is shrunk, in FIT_WIDTH there is a point 
    // right after the scrollbar has disappeared, where the document should
    // must not be shrunk, because the height just fits. We catch this
    // case here.

    gdouble scale_width = MAX(scale_width_with_bar, scale_both_full);

    // Now for the scale_both....
    // Check if we need a bar:
    if (scale_full_height_without_bar < scale_both) {
        // We need a vsbar
        scale_both = MAX(scale_both_full, MIN(scale_width_with_bar,
                    scale_height_without_bar));
    } else {
        // We do not need a vsbar, everything is fine...
    }

    gdouble scale = pc->scale;

    if (g_active_tab->fit_mode == FIT_WIDTH) {
        scale = scale_width;
    }
    else if (g_active_tab->fit_mode == FIT_BOTH) {
        scale = scale_both;
    }

    if (scale == pc->scale) {
        return;
    }

    slog(L_DEBUG, "Document size wrong for fitting, changing scale from %f "
            "to %f.\n", pc->scale, scale);

    // We do not really know where to center the scroll that might appear,
    // passing the center of the window causes the toolbar to not be darn
    // (don't ask me why).
    // Passing NAN as position to center the scrolling on, causes no
    // scrolling to happen (this is checked in previewgui_goto_xy)
    // So this is basically a bugfix - but I could not see any unwanted side
    // effects up till now...
    previewgui_set_scale(pc, scale,
        NAN,
        NAN);
}

inline static gboolean is_continuous(GuPreviewGui* pc) {

    if (pc->pageLayout == POPPLER_PAGE_LAYOUT_ONE_COLUMN) {
        return TRUE;
    } else {
        return FALSE;
    }
}

static gint page_offset_x (GuPreviewGui* pc, gint page, gdouble x) {
    if (page < 0 || page >= pc->n_pages) {
        return 0;
    }

    return x + (pc->width_scaled - get_disp_page_width(pc, page)) / 2;
}

static gint page_offset_y (GuPreviewGui* pc, gint page, gdouble y) {
    if (page < 0 || page >= pc->n_pages) {
        return 0;
    }

    return y;
}

void previewgui_start_errormode (GuPreviewGui *pc, const gchar *msg) {

    if (pc->errormode) {
        infoscreengui_set_message (gui->infoscreengui, msg);
        return;
    }

    previewgui_save_position (pc);

    infoscreengui_enable (gui->infoscreengui, msg);
    pc->errormode = TRUE;
}

void previewgui_stop_errormode (GuPreviewGui *pc) {

    if (!pc->errormode) return;

    previewgui_restore_position (pc);

    infoscreengui_disable (gui->infoscreengui);
    pc->errormode = FALSE;
}

static volatile gint status_update_pending = 0;

void previewgui_update_status_label (GuPreviewGui *pc) {
    if (pc == NULL || pc->status_label == NULL) return;

    if (config_get_boolean ("Compile", "pause")) {
        gtk_widget_hide (pc->status_label);
        return;
    }

    gboolean is_compiling = FALSE;
    gboolean pending_rebuild = FALSE;
    gboolean needs_rebuild = FALSE;
    gboolean last_error = FALSE;
    if (gummi != NULL && gummi->motion != NULL) {
        motion_get_compile_state (gummi->motion, &is_compiling,
                                  &pending_rebuild, &needs_rebuild,
                                  &last_error);
    }

    const gchar* text = _("Up to date");
    const gchar* css_class = "gummi-status-ok";

    if (is_compiling && needs_rebuild) {
        css_class = "gummi-status-building";
        text = last_error ? _("Error & rebuilding twice")
                          : _("Rebuilding (twice)");
    } else if (is_compiling || pending_rebuild) {
        css_class = "gummi-status-building";
        text = last_error ? _("Error & rebuilding")
                          : _("Rebuilding");
    } else if (last_error) {
        css_class = "gummi-status-error";
        text = _("Error");
    }

    const gchar* prev_text = gtk_label_get_text (GTK_LABEL (pc->status_label));
    if (!STR_EQU (prev_text, text)) {
        slog (L_DEBUG, "Preview status: %s\n", text);
    }

    GtkStyleContext* ctx = gtk_widget_get_style_context (pc->status_label);
    gtk_style_context_remove_class (ctx, "gummi-status-ok");
    gtk_style_context_remove_class (ctx, "gummi-status-building");
    gtk_style_context_remove_class (ctx, "gummi-status-error");
    gtk_style_context_add_class (ctx, css_class);

    gtk_label_set_text (GTK_LABEL (pc->status_label), text);
    gtk_widget_show (pc->status_label);
    gtk_widget_queue_draw (pc->status_label);
}

static gboolean update_status_label_idle (gpointer user_data) {
    g_atomic_int_set (&status_update_pending, 0);
    if (gui != NULL && gui->previewgui != NULL) {
        previewgui_update_status_label (gui->previewgui);
    }
    return G_SOURCE_REMOVE;
}

void previewgui_schedule_status_update (void) {
    if (g_atomic_int_compare_and_exchange (&status_update_pending, 0, 1)) {
        gdk_threads_add_idle_full (G_PRIORITY_HIGH_IDLE,
                                   update_status_label_idle, NULL, NULL);
    }
}

gboolean on_document_compiled (gpointer data) {
    GuPreviewGui* pc = gui->previewgui;
    GuEditor* editor = GU_EDITOR(data);
    GuLatex* latex = gummi_get_latex();
    GuEditor* active = gummi_get_active_editor();
    GuEditor* active_compile = tabmanager_get_compile_editor(active);

    previewgui_update_status_label (pc);

    // Make sure the editor still exists and matches the active document root
    if (tabmanager_has_editor (editor) && active != NULL && editor == active_compile) {
        editor_apply_errortags (editor, latex->errorlines);
        gui_buildlog_set_text (latex->compilelog);

        gchar* last_good = latex_get_last_good_pdf (editor);
        gboolean has_last_good = (last_good != NULL &&
                                  g_file_test (last_good, G_FILE_TEST_IS_REGULAR));

        if (latex->errorlines[0]) {
            if (!pc->uri && has_last_good) {
                gchar* uri = g_strconcat ("file://", last_good, NULL);
                previewgui_set_pdffile (pc, uri);
                g_free (uri);
            }
            if (pc->uri != NULL && utils_uri_path_exists (pc->uri)) {
                if (pc->errormode) previewgui_stop_errormode (pc);
            } else {
                previewgui_start_errormode (pc, "compile_error");
            }
        } else {
            const gchar* display_pdf = has_last_good ? last_good : editor->pdffile;
            gchar* display_uri = (display_pdf != NULL)
                                 ? g_strconcat ("file://", display_pdf, NULL)
                                 : NULL;

            if (display_uri != NULL) {
                if (!pc->uri || !STR_EQU (pc->uri, display_uri)) {
                    previewgui_set_pdffile (pc, display_uri);
                } else {
                    gchar* sync_file = NULL;
                    gchar* shadow_file = NULL;
                    if (active == editor) {
                        sync_file = editor->workfile;
                    } else if (editor_buffer_changed (active)) {
                        shadow_file = latex_get_shadow_path (editor, active->filename);
                        if (shadow_file != NULL &&
                            g_file_test (shadow_file, G_FILE_TEST_IS_REGULAR)) {
                            sync_file = shadow_file;
                        } else {
                            sync_file = active->filename;
                        }
                    } else {
                        sync_file = active->filename;
                    }

                    previewgui_refresh (gui->previewgui,
                            active->sync_to_last_edit ?
                            &(active->last_edit) : NULL, sync_file);
                    g_free (shadow_file);
                }
                g_free (display_uri);
            }
            if (pc->errormode) previewgui_stop_errormode (pc);
        }
        g_free (last_good);
    }
    return FALSE;
}

gboolean on_document_error (gpointer data) {
    GuPreviewGui* pc = gui->previewgui;
    previewgui_update_status_label (pc);

    GuEditor* active = gummi_get_active_editor ();
    GuEditor* compile_editor = tabmanager_get_compile_editor (active);
    gchar* last_good = latex_get_last_good_pdf (compile_editor);
    if (!pc->uri && last_good != NULL &&
        g_file_test (last_good, G_FILE_TEST_IS_REGULAR)) {
        gchar* uri = g_strconcat ("file://", last_good, NULL);
        previewgui_set_pdffile (pc, uri);
        g_free (uri);
    }
    g_free (last_good);

    if (pc->uri != NULL && utils_uri_path_exists (pc->uri)) {
        if (pc->errormode) previewgui_stop_errormode (pc);
    } else {
        previewgui_start_errormode (pc, (const gchar*) data);
    }
    return FALSE;
}

static void previewgui_set_current_page (GuPreviewGui* pc, gint page) {

    page = MAX(0, page);
    page = MIN(page, pc->n_pages-1);

    // Always run the code below, in case the document has changed
    //if (pc->current_page == page) {
    //    return;
    //}
    //L_F_DEBUG;

    pc->current_page = page;

    update_page_input(pc);

}

static void update_page_input(GuPreviewGui* pc) {

    if (!gtk_widget_has_focus(pc->page_input)) {
        gchar* num = g_strdup_printf ("%d", pc->current_page+1);
        g_signal_handler_block(pc->page_input, pc->page_input_changed_handler);
        gtk_entry_set_text (GTK_ENTRY(pc->page_input), num);
        g_signal_handler_unblock(pc->page_input,pc->page_input_changed_handler);
        g_free (num);
    }

    update_prev_next_page(pc);

}

static void update_page_positions(GuPreviewGui* pc) {
    //L_F_DEBUG;

    LayeredRectangle fov = get_fov(pc);
    int i;

    if (is_continuous(pc)) {
        gint y = get_document_margin(pc);

        for (i=0; i<pc->n_pages; i++) {
            page_inner(pc, i).y = y;
            page_inner(pc, i).width = get_disp_page_width(pc, i);
            page_inner(pc, i).x = MAX((fov.width - page_inner(pc, i).width)/2,
                                       get_document_margin(pc));
            page_inner(pc, i).height = get_disp_page_height(pc, i);
            page_inner(pc, i).layer = 0;

            y += page_inner(pc, i).height + get_page_margin(pc);
        }

        y -= get_page_margin(pc);
        y += get_document_margin(pc);

        if (y < fov.height) {
            gint diff = (fov.height - y) / 2;
            for (i=0; i<pc->n_pages; i++) {
                page_inner(pc, i).y += diff;
            }
        }
    } else {

        for (i=0; i<pc->n_pages; i++) {
            page_inner(pc, i).height = get_disp_page_height(pc, i);
            page_inner(pc, i).width = get_disp_page_width(pc, i);
            page_inner(pc, i).y = MAX((fov.height - page_inner(pc, i).height)/2,
                                       get_document_margin(pc));
            page_inner(pc, i).x = MAX((fov.width - page_inner(pc, i).width)/2,
                                       get_document_margin(pc));
            page_inner(pc, i).layer = i;
        }

    }

    for (i=0; i<pc->n_pages; i++) {
        page_outer(pc, i).x = page_inner(pc, i).x - 1;
        page_outer(pc, i).y = page_inner(pc, i).y - 1;
        page_outer(pc, i).width = page_inner(pc, i).width + PAGE_SHADOW_WIDTH;
        page_outer(pc, i).height = page_inner(pc, i).height + PAGE_SHADOW_WIDTH;
        page_outer(pc, i).layer = page_inner(pc, i).layer;
    }
}

static gboolean on_page_input_lost_focus(GtkWidget *widget, GdkEvent  *event,
                                         gpointer   user_data) {
    update_page_input(user_data);
    return FALSE;
}

static void update_prev_next_page(GuPreviewGui* pc) {

    pc->next_page = pc->current_page + 1;
    if (pc->next_page >= pc->n_pages) {
        pc->next_page = -1;
    }
    pc->prev_page = pc->current_page - 1;
    if (pc->prev_page < 0) {
        pc->prev_page = -1;
    }

    gtk_widget_set_sensitive(pc->page_prev, (pc->prev_page != -1));
    gtk_widget_set_sensitive(pc->page_next, (pc->next_page != -1));
}

static void update_current_page(GuPreviewGui* pc) {

    // Only update current page when in continuous layout...
    if (!is_continuous(pc)) {
        return;
    }
    //L_F_DEBUG;

    gdouble offset_y = MAX(get_document_margin(pc),
            (gtk_adjustment_get_page_size(pc->vadj) - pc->height_scaled)/2 );

    // TODO: This can be simplified...

    // The page margins are just for safety...
    gdouble view_start_y = gtk_adjustment_get_value(pc->vadj) -
        get_page_margin(pc);
    gdouble view_end_y   = view_start_y + gtk_adjustment_get_page_size(pc->vadj)
        + 2*get_page_margin(pc);

    gint page;
    for (page=0; page < pc->n_pages; page++) {
        offset_y += get_disp_page_height(pc, page) + get_page_margin(pc);
        if (offset_y >= view_start_y) {
            break;
        }
    }

    // If the first page that is painted covers at least half the screen,
    // it is the current one, otherwise it is the one after that.
    if (offset_y <= (view_start_y+view_end_y)/2)  {
        page += 1;
    }

    previewgui_set_current_page(pc, page);

}

inline static gdouble get_page_height(GuPreviewGui* pc, int page) {
    if (page < 0 || page >= pc->n_pages) {
        return -1;
    }
    return (pc->pages + page)->height;
}

inline static gdouble get_page_width(GuPreviewGui* pc, int page) {
    if (page < 0 || page >= pc->n_pages) {
        return -1;
    }
    return (pc->pages + page)->width;
}

inline static gboolean is_crop_mode (GuPreviewGui* pc) {
    return (g_active_tab != NULL && g_active_tab->fit_mode == FIT_CROP);
}

static void sync_preview_mode_to_doc_tabs (GuTabContext* source) {
    if (source == NULL || source->editor == NULL) return;
    GuEditor* root = tabmanager_get_compile_editor (source->editor);
    GList* it;
    for (it = g_tabs; it != NULL; it = it->next) {
        GuTabContext* tc = GU_TAB_CONTEXT (it->data);
        if (tc != NULL && tc != source && tc->editor != NULL &&
            tabmanager_get_compile_editor (tc->editor) == root) {
            tc->fit_mode = source->fit_mode;
            tc->zoom_mode = source->zoom_mode;
        }
    }
}

static gdouble get_page_scale (GuPreviewGui* pc, int page) {
    if (is_crop_mode (pc) && page >= 0 && page < pc->n_pages &&
        pc->pages[page].crop_valid && pc->pages[page].crop_scale > 0.0) {
        return pc->pages[page].crop_scale;
    }
    return pc->scale;
}

static gdouble get_crop_margin_px (void) {
    gint val = config_get_integer ("Preview", "crop_margin_px");
    return (gdouble)CLAMP (val, 0, 200);
}

static gdouble get_disp_page_width (GuPreviewGui* pc, int page) {
    if (page < 0 || page >= pc->n_pages) {
        return -1;
    }
    GuPreviewPage* p = pc->pages + page;
    if (is_crop_mode (pc) && p->crop_valid && p->crop_scale > 0.0) {
        return (p->crop_x1 - p->crop_x0) * p->crop_scale + 2 * get_crop_margin_px ();
    }
    return p->width * pc->scale;
}

static gdouble get_disp_page_height (GuPreviewGui* pc, int page) {
    if (page < 0 || page >= pc->n_pages) {
        return -1;
    }
    GuPreviewPage* p = pc->pages + page;
    if (is_crop_mode (pc) && p->crop_valid && p->crop_scale > 0.0) {
        return (p->crop_y1 - p->crop_y0) * p->crop_scale + 2 * get_crop_margin_px ();
    }
    return p->height * pc->scale;
}

static gdouble get_page_origin_x (GuPreviewGui* pc, int page) {
    if (is_crop_mode (pc) && page >= 0 && page < pc->n_pages &&
        pc->pages[page].crop_valid) {
        return pc->pages[page].crop_x0;
    }
    return 0.0;
}

static gdouble get_page_origin_y (GuPreviewGui* pc, int page) {
    if (is_crop_mode (pc) && page >= 0 && page < pc->n_pages &&
        pc->pages[page].crop_valid) {
        return pc->pages[page].crop_y0;
    }
    return 0.0;
}

static gdouble get_page_margin_pad (GuPreviewGui* pc) {
    return is_crop_mode (pc) ? get_crop_margin_px () : 0.0;
}

static void compute_page_crop_box (PopplerPage* ppage, GuPreviewPage* page) {
    if (ppage == NULL || page == NULL || page->width <= 0 || page->height <= 0) {
        return;
    }

    gdouble max_dim = MAX (page->width, page->height);
    gdouble scan_scale = 1.0;
    if (max_dim > 1200.0) {
        scan_scale = 1200.0 / max_dim;
    }
    if (scan_scale < 0.25) {
        scan_scale = 0.25;
    }

    gint sw = MAX (1, (gint)ceil (page->width * scan_scale));
    gint sh = MAX (1, (gint)ceil (page->height * scan_scale));

    cairo_surface_t* surf = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, sw, sh);
    cairo_t* cr = cairo_create (surf);
    cairo_set_source_rgb (cr, 1.0, 1.0, 1.0);
    cairo_paint (cr);
    cairo_scale (cr, scan_scale, scan_scale);
    poppler_page_render (ppage, cr);
    cairo_destroy (cr);
    cairo_surface_flush (surf);

    const unsigned char* data = cairo_image_surface_get_data (surf);
    gint stride = cairo_image_surface_get_stride (surf);

    gint min_x = sw, min_y = sh, max_x = -1, max_y = -1;
    gint y, x;
    for (y = 0; y < sh; y++) {
        const guint32* row = (const guint32*)(data + y * stride);
        for (x = 0; x < sw; x++) {
            guint32 pix = row[x];
            guint8 r = (pix >> 16) & 0xff;
            guint8 g = (pix >> 8) & 0xff;
            guint8 b = pix & 0xff;
            if (r < 250 || g < 250 || b < 250) {
                if (x < min_x) min_x = x;
                if (x > max_x) max_x = x;
                if (y < min_y) min_y = y;
                if (y > max_y) max_y = y;
            }
        }
    }

    cairo_surface_destroy (surf);

    if (max_x < min_x || max_y < min_y) {
        /* Blank page: keep full page bounds */
        page->crop_x0 = 0.0;
        page->crop_y0 = 0.0;
        page->crop_x1 = page->width;
        page->crop_y1 = page->height;
    } else {
        page->crop_x0 = MAX (0.0, (gdouble)min_x / scan_scale);
        page->crop_y0 = MAX (0.0, (gdouble)min_y / scan_scale);
        page->crop_x1 = MIN (page->width, (gdouble)(max_x + 1) / scan_scale);
        page->crop_y1 = MIN (page->height, (gdouble)(max_y + 1) / scan_scale);
        if (page->crop_x1 - page->crop_x0 < 1.0 ||
            page->crop_y1 - page->crop_y0 < 1.0) {
            page->crop_x0 = 0.0;
            page->crop_y0 = 0.0;
            page->crop_x1 = page->width;
            page->crop_y1 = page->height;
        }
    }
    page->crop_valid = TRUE;
}

static void ensure_all_crop_boxes (GuPreviewGui* pc) {
    if (pc == NULL || pc->doc == NULL || pc->pages == NULL) return;

    gint i;
    for (i = 0; i < pc->n_pages; i++) {
        if (!pc->pages[i].crop_valid) {
            PopplerPage* ppage = poppler_document_get_page (pc->doc, i);
            if (ppage != NULL) {
                compute_page_crop_box (ppage, pc->pages + i);
                g_object_unref (ppage);
            }
        }
    }
}

static gboolean update_crop_scales (GuPreviewGui* pc) {
    if (pc == NULL || pc->pages == NULL || pc->n_pages <= 0) return FALSE;

    gdouble crop_margin = get_crop_margin_px ();
    gdouble view_width = (gdouble)gtk_widget_get_allocated_width (GTK_WIDGET (pc->viewport));
    if (view_width < 2.0 * crop_margin + 20.0) {
        view_width = gtk_adjustment_get_page_size (pc->hadj);
    }
    if (view_width < 2.0 * crop_margin + 20.0) {
        return FALSE;
    }

    gdouble avail_page_w = MAX (2.0 * crop_margin + 10.0,
                                view_width - 2.0 * get_document_margin (pc));
    gdouble target_content_w = MAX (10.0, avail_page_w - 2.0 * crop_margin);

    gboolean changed = FALSE;
    gint i;
    for (i = 0; i < pc->n_pages; i++) {
        GuPreviewPage* p = pc->pages + i;
        gdouble cw = p->crop_valid ? (p->crop_x1 - p->crop_x0) : p->width;
        if (cw < 1.0) cw = p->width;
        if (cw < 1.0) cw = 1.0;

        gdouble new_scale = CLAMP (target_content_w / cw, 0.1, 8.0);
        if (fabs (p->crop_scale - new_scale) > 1e-4) {
            p->crop_scale = new_scale;
            changed = TRUE;
        }
    }
    return changed;
}

static void previewgui_invalidate_renderings(GuPreviewGui* pc) {
    //L_F_DEBUG;

    int i;
    for (i = 0; i < pc->n_pages; i++) {
        remove_page_rendering(pc, i);
    }

    if (pc->cache_size != 0) {
        slog(L_ERROR, "Cleared all page renderings, but cache not empty. "
                "Cache size is %iB.\n", pc->cache_size);
    }

}

static gboolean remove_page_rendering(GuPreviewGui* pc, gint page) {
    if ((pc->pages + page)->rendering == NULL) {
        return FALSE;
    }
    //L_F_DEBUG;

    cairo_surface_destroy((pc->pages + page)->rendering);
    (pc->pages + page)->rendering = NULL;
    gint rw = (pc->pages + page)->rendered_w;
    gint rh = (pc->pages + page)->rendered_h;
    if (rw > 0 && rh > 0) {
        pc->cache_size -= rw * rh * BYTES_PER_PIXEL;
    } else {
        pc->cache_size -= page_inner(pc, page).width *
                page_inner(pc, page).height * BYTES_PER_PIXEL;
    }
    (pc->pages + page)->rendered_w = 0;
    (pc->pages + page)->rendered_h = 0;

    return TRUE;
}

static void update_drawarea_size(GuPreviewGui *pc) {
    //L_F_DEBUG;

    gint width = 1;
    gint height = 1;

    // If the document should be fit, we set the requested size to 1 so
    // scrollbars will not appear.
    if (g_active_tab != NULL) {
        switch (g_active_tab->fit_mode) {
            case FIT_NUMERIC:
                width = pc->width_scaled + 2*get_document_margin(pc);
                height = pc->height_scaled + 2*get_document_margin(pc);
                break;
            case FIT_WIDTH:
            case FIT_CROP:
                height = pc->height_scaled + 2*get_document_margin(pc);
                break;
            case FIT_UNSET:
            case FIT_BOTH:
                if (is_continuous(pc)) {
                    height = pc->height_scaled + 2*get_document_margin(pc);
                }
                break;
        }
    }

    gtk_widget_set_size_request (pc->drawarea, width, height);

    // The upper values probably get updated through signals, but in some cases
    // this is too slow, so we do it here manually...

    // Minimize the number of calls to on_adjustment_changed
    block_handlers_current_page(pc);

    gtk_adjustment_set_upper(pc->hadj,
        (width==1) ? gtk_adjustment_get_page_size(pc->hadj) : width);
    gtk_adjustment_set_upper(pc->vadj,
        (height==1) ? gtk_adjustment_get_page_size(pc->vadj) : height);

    unblock_handlers_current_page(pc);
}

static void update_page_sizes(GuPreviewGui* pc) {

    // recalculate document properties

    int i;
    // calculate document height and width
        pc->height_pages = 0;
        for (i=0; i < pc->n_pages; i++) {
            pc->height_pages += get_page_height(pc, i);
        }

        pc->width_pages = 0;
        for (i=0; i < pc->n_pages; i++) {
            pc->width_pages = MAX(pc->width_pages, get_page_width(pc, i));
        }

        pc->width_no_scale = pc->width_pages;

    pc->max_page_height = 0;
    for (i=0; i < pc->n_pages; i++) {
        pc->max_page_height = MAX(pc->max_page_height, get_page_height(pc, i));
    }

    update_scaled_size(pc);
    update_drawarea_size(pc);

    update_fit_scale(pc);
}

void previewgui_set_page_layout(GuPreviewGui* pc, PopplerPageLayout pageLayout) {
    //L_F_DEBUG;

    if (pageLayout == POPPLER_PAGE_LAYOUT_UNSET) {
        return;
    }

    pc->pageLayout = pageLayout;

    update_page_sizes(pc);
    previewgui_goto_page(pc, pc->current_page);
}

void previewgui_apply_crop_margin (GuPreviewGui* pc) {
    if (pc == NULL || pc->doc == NULL || pc->pages == NULL || pc->n_pages <= 0) {
        return;
    }
    if (!is_crop_mode (pc)) {
        return;
    }

    previewgui_invalidate_renderings (pc);
    ensure_all_crop_boxes (pc);
    update_crop_scales (pc);
    update_scaled_size (pc);
    update_page_positions (pc);
    update_drawarea_size (pc);
    update_current_page (pc);
    gtk_widget_queue_draw (pc->drawarea);
}

static void set_fit_mode (GuPreviewGui* pc, enum GuPreviewFitModes fit_mode) {
    //L_F_DEBUG;
    update_fit_scale (pc);
    update_page_positions (pc);
}

static void update_scaled_size(GuPreviewGui* pc) {
    //L_F_DEBUG;

    if (is_crop_mode (pc)) {
        if (is_continuous (pc)) {
            pc->height_scaled = 0;
            gint i;
            for (i = 0; i < pc->n_pages; i++) {
                pc->height_scaled += get_disp_page_height (pc, i);
            }
            if (pc->n_pages > 1) {
                pc->height_scaled += (pc->n_pages - 1) * get_page_margin (pc);
            }
        } else {
            pc->height_scaled = get_disp_page_height (pc, pc->current_page);
        }

        pc->width_scaled = 0;
        gint i;
        for (i = 0; i < pc->n_pages; i++) {
            pc->width_scaled = MAX (pc->width_scaled, get_disp_page_width (pc, i));
        }
        return;
    }

    if (is_continuous(pc)) {
        pc->height_scaled = pc->height_pages*pc->scale + (pc->n_pages-1) * get_page_margin(pc);
    } else {
        pc->height_scaled = get_page_height(pc, pc->current_page) * pc->scale;
    }

    pc->width_scaled = pc->width_pages*pc->scale;
}

static void previewgui_set_scale(GuPreviewGui* pc, gdouble scale, gdouble x,
    gdouble y) {

    if (pc->scale == scale) {
        return;
    }
    //L_F_DEBUG;

    gdouble old_x = (gtk_adjustment_get_value(pc->hadj) + x) /
            (pc->width_scaled + 2*get_document_margin(pc));
    gdouble old_y = (gtk_adjustment_get_value(pc->vadj) + y) /
            (pc->height_scaled + 2*get_document_margin(pc));

    // We have to do this before changing the scale, as otherwise the cache
    // size would be calcualted wrong!
    previewgui_invalidate_renderings(pc);

    pc->scale = scale;

    update_scaled_size(pc);
    update_page_positions(pc);

    // TODO: Blocking the expose event is probably not the best way.
    // It would be great if we could change all 3 properties (hadj, vadj & scale)
    // at the same time.
    // Probably blocking the expose handler causes the gray background of the
    // window to be drawn - but at least we do not scroll to a different page
    // anymore...
    // Without blocking the handler, after changing the first property, e.g.
    // vadj, a signal is emitted that causes a redraw but still contains the
    // the not-updated hadj & scale values.
    g_signal_handler_block (pc->drawarea, pc->on_draw_handler);

    update_drawarea_size (pc);

    if (x >= 0 && y>= 0) {
        gdouble new_x = old_x * (pc->width_scaled + 2 * get_document_margin(pc)) -x;
        gdouble new_y = old_y * (pc->height_scaled + 2 * get_document_margin(pc)) -y;

        previewgui_goto_xy (pc, new_x, new_y);
    }
    g_signal_handler_unblock (pc->drawarea, pc->on_draw_handler);

    update_current_page (pc);
    gtk_widget_queue_draw (pc->drawarea);
}

static void load_document(GuPreviewGui* pc, gboolean update) {
    //L_F_DEBUG;

    previewgui_invalidate_renderings(pc);
    g_free(pc->pages);

    pc->n_pages = poppler_document_get_n_pages (pc->doc);
    gchar* page_text = g_strdup_printf (_("of %d"), pc->n_pages);
    gtk_label_set_text (GTK_LABEL (pc->page_label), page_text);
    g_free (page_text);

    pc->pages = g_new0(GuPreviewPage, pc->n_pages);

    int i;
    gboolean crop_active = is_crop_mode (pc);
    for (i=0; i < pc->n_pages; i++) {
        PopplerPage *poppler = poppler_document_get_page(pc->doc, i);

        GuPreviewPage *page = pc->pages + i;
        poppler_page_get_size(poppler, &(page->width), &(page->height));
        if (crop_active) {
            compute_page_crop_box (poppler, page);
        }
        g_object_unref(poppler);
        poppler = NULL;
    }

    if (crop_active) {
        update_crop_scales (pc);
    }

    update_page_sizes(pc);
    update_prev_next_page(pc);
}

void previewgui_set_pdffile (GuPreviewGui* pc, const gchar *uri) {
    //L_F_DEBUG;
    GError *error = NULL;

    previewgui_cleanup_fds (pc);

    pc->uri = g_strdup(uri);
    pc->doc = poppler_document_new_from_file (pc->uri, NULL, &error);

    if (pc->doc == NULL) {
        statusbar_set_message(error->message);
        return;
    }

    load_document(pc, FALSE);

    // Clear old sync nodes before loading
    synctex_clear_sync_nodes(pc);

    // Restore scale and fit mode
    if (g_active_tab == NULL) {
        return;
    }
    if (g_active_tab->fit_mode == FIT_UNSET) {

        const gchar* conf_zoom = config_get_string ("Preview", "zoom_mode");

        GtkTreeIter iter;
        gboolean    iter_next;
        gint        iter_count = 0;

        iter_next = gtk_tree_model_get_iter_first (pc->model_sizes, &iter);

        while (iter_next) {
            gchar *str_data;
            gtk_tree_model_get (pc->model_sizes, &iter, 0, &str_data, -1);

            // match zoom/fit mode from configfile with mapping from glade:
            if (STR_EQU (conf_zoom, str_data)) {

                // set zoom_mode
                g_active_tab->zoom_mode = iter_count;

                // set fit_mode
                switch (iter_count) {
                    case ZOOM_FIT_BOTH:
                        g_active_tab->fit_mode = FIT_BOTH;
                        break;
                    case ZOOM_FIT_WIDTH:
                        g_active_tab->fit_mode = FIT_WIDTH;
                        break;
                    case ZOOM_CROP_MARGINS:
                        g_active_tab->fit_mode = FIT_CROP;
                        break;
                    default:
                        g_active_tab->fit_mode = FIT_NUMERIC;
                        break;
                }
                g_free (str_data);
                break;
            }

            iter_next   = gtk_tree_model_iter_next (pc->model_sizes, &iter);
            iter_count += 1;
        }
        if (g_active_tab->fit_mode == FIT_UNSET) {
            g_active_tab->fit_mode = FIT_BOTH;
            g_active_tab->zoom_mode = ZOOM_FIT_BOTH;
        }
    }

    // TODO: further cleanup above and below please!

    g_signal_handler_block(pc->combo_sizes, pc->combo_sizes_changed_handler);

    switch (g_active_tab->fit_mode) {
        case FIT_UNSET:
        case FIT_BOTH:
            set_fit_mode (pc, FIT_BOTH);
            gtk_combo_box_set_active (pc->combo_sizes, ZOOM_FIT_BOTH);
            break;
        case FIT_WIDTH:
            set_fit_mode (pc, FIT_WIDTH);
            gtk_combo_box_set_active (pc->combo_sizes, ZOOM_FIT_WIDTH);
            break;
        case FIT_CROP:
            ensure_all_crop_boxes (pc);
            update_crop_scales (pc);
            previewgui_invalidate_renderings (pc);
            update_scaled_size (pc);
            update_page_positions (pc);
            update_drawarea_size (pc);
            gtk_combo_box_set_active (pc->combo_sizes, ZOOM_CROP_MARGINS);
            break;
        case FIT_NUMERIC: // should compile on both gcc and clang
            set_fit_mode (pc, FIT_NUMERIC);
            previewgui_set_scale (pc, list_sizes[g_active_tab->zoom_mode], NAN, NAN);
            // We pass NAN to avoid scrolling to happen. This is checked
            // in previewgui_goto_xy() and might also have caused bug #252
            gtk_combo_box_set_active (pc->combo_sizes, g_active_tab->zoom_mode);
            break;
    }

    g_signal_handler_unblock(pc->combo_sizes, pc->combo_sizes_changed_handler);

    sync_preview_mode_to_doc_tabs (g_active_tab);

    // Restore scrollbar positions after layout/scale are configured:
    previewgui_restore_position (pc);

    gtk_widget_queue_draw (pc->drawarea);

    if (g_active_tab->scroll_y > 0.0 && is_continuous (pc)) {
        update_current_page (pc);
    } else {
        previewgui_goto_page (pc, 0);
    }
}

void previewgui_refresh (GuPreviewGui* pc, GtkTextIter *sync_to, gchar* tex_file) {
    //L_F_DEBUG;
    // The preview always reads from the atomically replaced last-good PDF copy,
    // so it is safe to refresh even while a second compile pass is already running.
    // This line is very important, if no pdf exist, preview will fail.
    if (!pc->uri || !utils_uri_path_exists (pc->uri)) return;

    // If no document had been loaded successfully before, force call of set_pdffile
    if (pc->doc == NULL) {
        previewgui_set_pdffile (pc, pc->uri);
        return;
    }

    previewgui_cleanup_fds (pc);

    pc->doc = poppler_document_new_from_file (pc->uri, NULL, NULL);

    /* return when poppler doc is damaged or missing */
    if (pc->doc == NULL) return;

    load_document(pc, TRUE);
    update_page_positions(pc);

    if (config_get_boolean ("Compile", "synctex") &&
        config_get_boolean ("Preview", "autosync") &&
        synctex_run_parser(pc, sync_to, tex_file)) {

        SyncNode *node;
        if (synctex_one_node_found(pc) == NULL) {
            // See if the nodes are so close they all fit in
            // the window - in that case we just merge them
            synctex_merge_nodes(pc);
        }

        if (synctex_one_node_found(pc) == NULL) {
            // Search for words in the pdf
            synctex_filter_results(pc, sync_to);
        }

        // Here we could try merging again - but only with
        // nodes which contained the searched text

        // If we have only one node left/selected, scroll to it.
        if ((node = synctex_one_node_found(pc)) != NULL) {
            synctex_scroll_to_node(pc, node);
        }

    } else {

        // This is mainly for debugging - to make sure the boxes in the preview disappear.
        synctex_clear_sync_nodes(pc);

        if (pc->current_page >= pc->n_pages) {
            previewgui_goto_page (pc, pc->n_pages-1);
        }

    }

    update_current_page (pc);
    gtk_widget_queue_draw (pc->drawarea);
}

static const gchar* previewgui_get_pdf_path (GuPreviewGui* pc) {
    if (pc == NULL || pc->uri == NULL) return NULL;
    if (g_str_has_prefix (pc->uri, "file://")) {
        return pc->uri + 7;
    }
    return pc->uri;
}

static gboolean synctex_run_parser(GuPreviewGui* pc, GtkTextIter *sync_to, gchar* tex_file) {

    if (sync_to == NULL || tex_file == NULL) {
        return FALSE;
    }

    const gchar* pdf_path = previewgui_get_pdf_path (pc);
    if (pdf_path == NULL) {
        return FALSE;
    }

    // sync to position...
    gint line = gtk_text_iter_get_line(sync_to)+1; // SyncTeX lines are 1 based, TextBuffer lines are 0 based
    gint column = gtk_text_iter_get_line_offset(sync_to);
    slog(L_DEBUG, "Syncing to %s, line %i, column %i\n", tex_file, line, column);

    gchar* sync_dir = g_path_get_dirname (pdf_path);
    synctex_scanner_p sync_scanner = synctex_scanner_new_with_output_file(pdf_path, sync_dir, 1);
    g_free (sync_dir);
    if (sync_scanner == NULL) {
        return FALSE;
    }

    synctex_clear_sync_nodes(pc);

    if (synctex_display_query (sync_scanner, tex_file, line, column, -1) > 0) {
        synctex_node_p node;

        // SyncTeX can return several nodes. It seems best to use the last one
        // as this one rarely is below (usually slightly above) the edited line
        while ((node = synctex_scanner_next_result(sync_scanner))) {

            SyncNode *sn = g_new0(SyncNode, 1);

            sn->page = synctex_node_page(node) - 1; // syncTeX counts from 1, but poppler from 0
            sn->x = synctex_node_box_visible_h(node);
            sn->y = synctex_node_box_visible_v(node);
            sn->width = synctex_node_box_visible_width(node);
            sn->height = synctex_node_box_visible_height(node);
            sn->y -= sn->height;    // We want y to be the upper value

            pc->sync_nodes = g_slist_append(pc->sync_nodes, sn);

        }
    }

    synctex_scanner_free(sync_scanner);
    return TRUE;
}

static void synctex_filter_results(GuPreviewGui* pc, GtkTextIter *sync_to) {

    // First look if we even have to filter...
    if (g_slist_length(pc->sync_nodes) == 0) {
        return;
    }

    GtkTextIter wordStart = *sync_to;
    int i;
    for (i=0; i<5; i++) {

        gtk_text_iter_backward_word_start(&wordStart);

        GtkTextIter wordEnd = wordStart;
        gtk_text_iter_forward_word_end(&wordEnd);


        if (gtk_text_iter_compare(&wordStart, &wordEnd) >= 0) {
            break;
        }

        gchar *raw_word = gtk_text_iter_get_text (&wordStart, &wordEnd);
        gchar *escaped_word = g_regex_escape_string (raw_word, -1);
        gchar *word = g_strconcat("\\b", escaped_word, "\\b", NULL);
        g_free (escaped_word);
        g_free (raw_word);

        //gchar *pattern g_strconcat

        slog(L_DEBUG, "Searching for word \"%s\"\n", word);

        GSList *nl = pc->sync_nodes;

        while (nl != NULL) {

            SyncNode *sn =  nl->data;

            PopplerRectangle selection;
            selection.x1 = sn->x;               // lower left corner
            selection.y1 = sn->y + sn->height;  // lower left corner
            selection.x2 = sn->x + sn->width;   // upper right corner
            selection.y2 = sn->y;               // upper right corner

            PopplerPage* ppage = poppler_document_get_page(pc->doc, sn->page);
            if (ppage != NULL) {
                gchar *node_text = poppler_page_get_selected_text(ppage,
                            POPPLER_SELECTION_WORD, &selection);

                //slog(L_DEBUG, "Node contains text\"%s\"\n", node_text);

                if (node_text != NULL && g_regex_match_simple(word, node_text, 0, 0)) {
                    sn->score += 1;
                }

                g_free(node_text);
                g_object_unref(ppage);
            }

            nl = nl->next;
        }

        g_free(word);
    }
}

static SyncNode* synctex_one_node_found(GuPreviewGui* pc) {

    if (g_slist_length(pc->sync_nodes) == 1) {
        SyncNode *node = g_slist_nth_data(pc->sync_nodes, 0);
        node->score = -1;
        return node;
    }

    // See if we have found a single match
    GSList *nl = pc->sync_nodes;

    gint score_max_id = -1;
    gint score_other = 0;
    gint n = 0;
    while (nl != NULL) {
        SyncNode *sn =  nl->data;

        if (sn->score > score_other) {
            score_other = sn->score;
            score_max_id = n;
        } else if (sn->score == score_other) {
            // If we find a second node with the same score, we forget about
            // the first one..
            score_max_id = -1;
        }

        nl = nl->next;
        n++;
    }

    if (score_max_id >= 0) {
        SyncNode *node = g_slist_nth_data(pc->sync_nodes, score_max_id);
        node->score = -1;
        return node;
    }

    return NULL;
}

static void synctex_merge_nodes(GuPreviewGui* pc) {

    gint x1 = INT_MAX;   // upper left corner
    gint y1 = INT_MAX;   // upper left corner
    gint x2 = -1;   // lower right corner
    gint y2 = -1;   // lower right corner

    gint page = -1;

    GSList *nl = pc->sync_nodes;

    while (nl != NULL) {

        SyncNode *sn =  nl->data;


        slog(L_DEBUG, "Nodes (%i, %i), w=%i, h=%i, P=%i\n", sn->x, sn->y, sn->width, sn->height, sn->page);

        if (page == -1) {
            page = sn->page;
        } else if (page != sn->page) {
            return; // The Nodes are on different pages. We don't hande this for now...
        }

        x1 = MIN(x1, sn->x);
        y1 = MIN(y1, sn->y);
        x2 = MAX(x2, sn->x + sn->width);
        y2 = MAX(y2, sn->y + sn->height);

        nl = nl->next;
    }

    if ((y2-y1)*get_page_scale(pc, page) < gtk_adjustment_get_page_size(pc->vadj)/3) {
        SyncNode *sn = g_new0(SyncNode, 1);
        sn->y = y1;
        sn->x = x1;

        sn->width = x2 - x1;
        sn->height = y2 - y1;
        sn->page = page;

        slog(L_DEBUG, "Merged nodes to (%i, %i), w=%i, h=%i, p=%i\n", sn->x, sn->y, sn->width, sn->height, sn->page);

        synctex_clear_sync_nodes(pc);
        pc->sync_nodes = g_slist_append(pc->sync_nodes, sn);
    }

}

static void synctex_clear_sync_nodes(GuPreviewGui* pc) {
    GSList *el = pc->sync_nodes;
    while (el != NULL) {
        SyncNode *node = el->data;
        g_free(node);
        node = NULL;

        el = el->next;
    }

    g_slist_free (pc->sync_nodes);
    pc->sync_nodes = NULL;
}

static void synctex_scroll_to_node (GuPreviewGui* pc, SyncNode* node) {

    gint adjpage_width = gtk_adjustment_get_page_size(pc->hadj);
    gint adjpage_height = gtk_adjustment_get_page_size(pc->vadj);

    gdouble node_x = MAX(get_document_margin(pc),
                          (adjpage_width - pc->width_scaled) / 2);
    gdouble node_y;

    if (is_continuous(pc)) {
        node_y = MAX(get_document_margin(pc),
                               (adjpage_height - pc->height_scaled) / 2);

        int i;
        for (i=0; i < node->page; i++) {
            node_y += get_disp_page_height(pc, i) + get_page_margin(pc);
        }
    } else {
        gdouble height = get_disp_page_height(pc, pc->current_page);
        node_y = MAX(get_document_margin(pc), (adjpage_height-height)/2);
    }

    gdouble pscale = get_page_scale (pc, node->page);
    gdouble pad = get_page_margin_pad (pc);
    node_y += (node->y - get_page_origin_y (pc, node->page)) * pscale + pad;
    node_x += (node->x - get_page_origin_x (pc, node->page)) * pscale + pad;
    gdouble node_height = node->height * pscale;
    gdouble node_width = node->width * pscale;

    gdouble view_x = gtk_adjustment_get_value(pc->hadj);
    gdouble view_width = adjpage_width;
    gdouble view_y = gtk_adjustment_get_value(pc->vadj);
    gdouble view_height = adjpage_height;

    slog(L_DEBUG, "node: (%f, %f), w=%f, h=%f\n", node_x, node_y, node_width,
            node_height);
    slog(L_DEBUG, "view: (%f, %f), w=%f, h=%f\n", view_x, view_y,
        view_width, view_height);

    gdouble to_y;
    gdouble to_x;
    // Positioning algorithm:
    // The x and y coordinates are treated separately.  For each,
    //  - If the node is already within the view, do not change the view.
    //  - Else, if the node can fit in the view, center it.
    //  - Else, align the view to the top/left of the view.
    // The functions used to change the view do bounds checking, so we
    // don't do that here.

    if (node_y > view_y && node_y + node_height < view_y + view_height) {
        to_y = view_y;
    } else if (node_height < view_height) {
        to_y = node_y + (node_height - view_height)/2;
    } else {
        to_y = node_y;
    }

    if (node_x > view_x && node_x + node_width < view_x + view_width) {
        to_x = view_x;
    } else if (node_width < view_width) {
        to_x = node_x + (node_width - view_width)/2;
    } else {
        to_x = node_x;
    }

    if (!is_continuous(pc) && pc->current_page != node->page) {

        previewgui_goto_page (pc, node->page);
        previewgui_goto_xy(pc, to_x, to_y);

    } else {
        if (config_value_as_str_equals ("Preview", "animated_scroll", "always") ||
            config_value_as_str_equals ("Preview", "animated_scroll", "autosync")) {
            previewgui_scroll_to_xy(pc, to_x, to_y);
        } else {
            previewgui_goto_xy(pc, to_x, to_y);
        }
    }

}

void previewgui_goto_page (GuPreviewGui* pc, int page) {
    //L_F_DEBUG;
    page = MAX(page, 0);
    page = MIN(page, pc->n_pages-1);

    previewgui_set_current_page(pc, page);

    gint i;
    gdouble y = 0;

    if (!is_continuous(pc)) {
        update_scaled_size(pc);
        update_drawarea_size(pc);
        previewgui_goto_xy(pc, gtk_adjustment_get_value(pc->hadj),
                               gtk_adjustment_get_value(pc->vadj));
    } else {
        for (i=0; i < page; i++) {
            y += get_disp_page_height(pc, i) + get_page_margin(pc);
        }
        previewgui_goto_xy(pc, gtk_adjustment_get_value(pc->hadj),
                               page_offset_y(pc, page, y));
    }

    if (!is_continuous(pc)) {
        gtk_widget_queue_draw (pc->drawarea);
    }
}

void previewgui_scroll_to_page (GuPreviewGui* pc, int page) {
    //L_F_DEBUG;

    if (!is_continuous(pc)) {
        // We do not scroll in single page mode...
        previewgui_goto_page(pc, page);
        return;
    }

    page = MAX(page, 0);
    page = MIN(page, pc->n_pages-1);

    previewgui_set_current_page(pc, page);

    gint i;
    gdouble y = 0;
    for (i=0; i < page; i++) {
        y += get_disp_page_height(pc, i) + get_page_margin(pc);
    }

    //previewgui_scroll_to_xy(pc, page_offset_x(pc, page, 0),
    //                       page_offset_y(pc, page, y));
    // We do not want to scroll horizontally in single paged mode...
    previewgui_scroll_to_xy(pc, gtk_adjustment_get_value(pc->hadj),
                           page_offset_y(pc, page, y));
}

void previewgui_goto_xy (GuPreviewGui* pc, gdouble x, gdouble y) {

    if (!isfinite(x) || !isfinite(y)) {
        return;
    }

    x = CLAMP(x, 0, gtk_adjustment_get_upper(pc->hadj) -
                    gtk_adjustment_get_page_size(pc->hadj));
    y = CLAMP(y, 0, gtk_adjustment_get_upper(pc->vadj) -
                    gtk_adjustment_get_page_size(pc->vadj));

    // Minimize the number of calls to on_adjustment_changed
    block_handlers_current_page(pc);

    gtk_adjustment_set_value(pc->hadj, x);
    gtk_adjustment_set_value(pc->vadj, y);
    previewgui_save_position (pc);

    unblock_handlers_current_page(pc);
}

void previewgui_scroll_to_xy (GuPreviewGui* pc, gdouble x, gdouble y) {

    if (!isfinite(x) || !isfinite(y)) {
        return;
    }
    //L_F_DEBUG;

    x = CLAMP(x, 0, gtk_adjustment_get_upper(pc->hadj) -
               gtk_adjustment_get_page_size(pc->hadj));
    y = CLAMP(y, 0, gtk_adjustment_get_upper(pc->vadj) -
               gtk_adjustment_get_page_size(pc->vadj));

    pc->ascroll_steps_left = ASCROLL_STEPS;

    pc->ascroll_end_x = x;
    pc->ascroll_end_y = y;

    pc->ascroll_dist_x = gtk_adjustment_get_value(pc->hadj) - x;
    pc->ascroll_dist_y = gtk_adjustment_get_value(pc->vadj) - y;

    g_timeout_add (1000./25., previewgui_animated_scroll_step, pc);

}

void previewgui_save_position (GuPreviewGui* pc) {
    //L_F_DEBUG;
    if (g_active_tab != NULL && !pc->errormode) {
        g_active_tab->scroll_x = gtk_adjustment_get_value (pc->hadj);
        g_active_tab->scroll_y = gtk_adjustment_get_value (pc->vadj);
        slog(L_DEBUG, "Preview scrollbar positions saved at x/y = %.2f/%.2f\n",
                       g_active_tab->scroll_x, g_active_tab->scroll_y);
    }
}

void previewgui_restore_position (GuPreviewGui* pc) {
    //L_F_DEBUG;
    // Restore scroll window position to value before error mode
    // TODO: might want to merge this with synctex funcs in future
    if (g_active_tab != NULL) {
        previewgui_goto_xy (pc, g_active_tab->scroll_x,
                                g_active_tab->scroll_y);
        slog(L_DEBUG, "Preview scrollbar positions restored at x/y = %.2f/%.2f\n",
                       g_active_tab->scroll_x, g_active_tab->scroll_y);
    }
}

static cairo_surface_t* do_render (PopplerPage* ppage, gdouble scale,
                                   gint width, gint height) {

    cairo_surface_t* r = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
                                                width*scale,
                                                height*scale);
    cairo_t *c = cairo_create(r);

    cairo_scale (c, scale, scale);
    poppler_page_render(ppage, c);

    // TODO for what is this used?
    cairo_set_operator (c, CAIRO_OPERATOR_DEST_OVER);
    cairo_set_source_rgb (c, 1, 1, 1);
    cairo_paint (c);
    cairo_destroy (c);

    return r;
}

static cairo_surface_t* do_render_cropped (PopplerPage* ppage,
                                           GuPreviewPage* p) {
    gdouble crop_margin = get_crop_margin_px ();
    gdouble scale = (p->crop_scale > 0.0) ? p->crop_scale : 1.0;
    gdouble content_w = (p->crop_x1 - p->crop_x0) * scale;
    gdouble content_h = (p->crop_y1 - p->crop_y0) * scale;
    gint surf_w = MAX (1, (gint)ceil (content_w + 2.0 * crop_margin));
    gint surf_h = MAX (1, (gint)ceil (content_h + 2.0 * crop_margin));

    cairo_surface_t* r = cairo_image_surface_create (CAIRO_FORMAT_ARGB32,
                                                     surf_w, surf_h);
    cairo_t* c = cairo_create (r);

    cairo_set_source_rgb (c, 1.0, 1.0, 1.0);
    cairo_paint (c);

    cairo_rectangle (c, crop_margin, crop_margin, content_w, content_h);
    cairo_clip (c);

    cairo_translate (c, crop_margin - p->crop_x0 * scale,
                        crop_margin - p->crop_y0 * scale);
    cairo_scale (c, scale, scale);
    poppler_page_render (ppage, c);

    cairo_set_operator (c, CAIRO_OPERATOR_DEST_OVER);
    cairo_set_source_rgb (c, 1.0, 1.0, 1.0);
    cairo_paint (c);
    cairo_destroy (c);

    return r;
}

static cairo_surface_t* get_page_rendering (GuPreviewGui* pc, int page) {

    GuPreviewPage *p = pc->pages + page;
    gboolean want_cropped = (is_crop_mode (pc) && p->crop_valid && p->crop_scale > 0.0);
    gdouble want_scale = want_cropped ? p->crop_scale : pc->scale;
    gint want_w = MAX (1, (gint)ceil (get_disp_page_width (pc, page)));
    gint want_h = MAX (1, (gint)ceil (get_disp_page_height (pc, page)));

    if (p->rendering != NULL &&
        (p->rendered_cropped != want_cropped ||
         fabs (p->rendered_scale - want_scale) > 1e-4 ||
         p->rendered_w != want_w ||
         p->rendered_h != want_h)) {
        remove_page_rendering (pc, page);
    }

    if (p->rendering == NULL) {
        PopplerPage* ppage = poppler_document_get_page(pc->doc, page);
        if (want_cropped) {
            p->rendering = do_render_cropped (ppage, p);
        } else {
            p->rendering = do_render(ppage, pc->scale, p->width, p->height);
        }
        p->rendered_cropped = want_cropped;
        p->rendered_scale = want_scale;
        p->rendered_w = want_w;
        p->rendered_h = want_h;
        g_object_unref(ppage);
        pc->cache_size += want_w * want_h * BYTES_PER_PIXEL;

        // Trigger the garbage collector to be run - it will exit if nothing is TBD.
        g_idle_add( (GSourceFunc) run_garbage_collector, pc);
    }

    return cairo_surface_reference(p->rendering);
}

void previewgui_reset (GuPreviewGui* pc) {
    //L_F_DEBUG;
    /* reset uri */
    g_free (pc->uri);
    pc->uri = NULL;

    gummi->latex->modified_since_compile = TRUE;
    motion_reset_compile_state (gummi->motion);
    previewgui_stop_preview (pc);
    if (config_get_boolean ("Compile", "pause") == FALSE) {
        motion_mark_dirty (gummi->motion);
    }
    motion_do_compile (gummi->motion);

    if (config_get_boolean ("Compile", "pause") == FALSE) {
        previewgui_start_preview (pc);
    }
    previewgui_update_status_label (pc);
}

void previewgui_clear_cache (GuPreviewGui* pc) {
    if (pc == NULL) return;

    synctex_clear_sync_nodes (pc);
    previewgui_invalidate_renderings (pc);
    g_free (pc->pages);
    pc->pages = NULL;
    pc->n_pages = 0;
    pc->current_page = 0;
    pc->next_page = -1;
    pc->prev_page = -1;

    previewgui_cleanup_fds (pc);
    g_free (pc->uri);
    pc->uri = NULL;

    motion_reset_compile_state (gummi->motion);
    previewgui_update_status_label (pc);

    if (pc->page_label != NULL) {
        gtk_label_set_text (GTK_LABEL (pc->page_label), _("of 0"));
    }
    if (pc->drawarea != NULL) {
        gtk_widget_queue_draw (pc->drawarea);
    }
}


void previewgui_cleanup_fds (GuPreviewGui* pc) {
    //L_F_DEBUG;

    if (pc->doc) {
        g_object_unref (pc->doc);
        pc->doc = NULL;
    }
}

void previewgui_start_preview (GuPreviewGui* pc) {
    if (config_value_as_str_equals ("Compile", "scheme", "on_idle")) {
        pc->preview_on_idle = TRUE;
    } else {
        pc->update_timer = g_timeout_add_seconds (
                                config_get_integer ("Compile", "timer"),
                                motion_do_compile, gummi->motion);
    }
}

void previewgui_stop_preview (GuPreviewGui* pc) {
    pc->preview_on_idle = FALSE;
    if (pc->update_timer != 0)
        g_source_remove (pc->update_timer);
    pc->update_timer = 0;
}

G_MODULE_EXPORT
void on_page_input_changed (GtkEntry* entry, void* user) {
    //L_F_DEBUG;

    gint newpage = atoi (gtk_entry_get_text (entry));
    newpage -= 1;
    newpage = MAX(newpage, 0);
    newpage = MIN(newpage, gui->previewgui->n_pages);

    if (config_value_as_str_equals ("Preview", "animated_scroll", "always")) {
        previewgui_scroll_to_page (gui->previewgui, newpage);
    } else {
        previewgui_goto_page (gui->previewgui, newpage);
    }

}

G_MODULE_EXPORT
void on_next_page_clicked (GtkWidget* widget, void* user) {
    //L_F_DEBUG;
    GuPreviewGui *pc = gui->previewgui;

    if (config_value_as_str_equals ("Preview", "animated_scroll", "always")) {
        previewgui_scroll_to_page (pc, pc->next_page);
    } else {
        previewgui_goto_page (pc, pc->next_page);
    }
}

G_MODULE_EXPORT
void on_prev_page_clicked (GtkWidget* widget, void* user) {
    //L_F_DEBUG;
    GuPreviewGui *pc = gui->previewgui;

    if (config_value_as_str_equals ("Preview", "animated_scroll", "always")) {
        previewgui_scroll_to_page (pc, pc->prev_page);
    } 
    else {
        previewgui_goto_page (pc, pc->prev_page);
    }
}

G_MODULE_EXPORT
void on_preview_pause_toggled (GtkWidget *widget, void * user) {
    gboolean value =
        gtk_toggle_tool_button_get_active (GTK_TOGGLE_TOOL_BUTTON (widget));

    config_set_boolean ("Compile", "pause", value);

    if (value) { // toggled --> PAUSE
        previewgui_stop_preview (gui->previewgui);
        motion_pause_compile_thread (gummi->motion);
    } else { // untoggled --> RESUME
        motion_resume_compile_thread (gummi->motion);
        previewgui_start_preview (gui->previewgui);
    }

    previewgui_update_status_label (gui->previewgui);
}

static gboolean focus_active_editor_idle (gpointer user_data) {
    if (g_active_editor != NULL && g_active_editor->view != NULL &&
        GTK_IS_WIDGET (g_active_editor->view)) {
        gtk_widget_grab_focus (GTK_WIDGET (g_active_editor->view));
    }
    return G_SOURCE_REMOVE;
}

static void on_combo_sizes_popup_shown (GObject *object, GParamSpec *pspec,
                                        gpointer user_data) {
    gboolean shown = FALSE;
    g_object_get (object, "popup-shown", &shown, NULL);
    if (!shown) {
        g_idle_add (focus_active_editor_idle, NULL);
    }
}

G_MODULE_EXPORT
void on_combo_sizes_changed (GtkWidget* widget, void* user) {
    //L_F_DEBUG;
    if (g_active_tab == NULL) return;

    gint new_zoom_mode = gtk_combo_box_get_active (GTK_COMBO_BOX (widget));

    switch (new_zoom_mode) {
        case ZOOM_FIT_BOTH:
            g_active_tab->fit_mode = FIT_BOTH;
            g_active_tab->zoom_mode = ZOOM_FIT_BOTH;
            previewgui_invalidate_renderings (gui->previewgui);
            set_fit_mode (gui->previewgui, FIT_BOTH);
            update_scaled_size (gui->previewgui);
            update_page_positions (gui->previewgui);
            update_drawarea_size (gui->previewgui);
            gtk_widget_queue_draw (gui->previewgui->drawarea);
            break;
        case ZOOM_FIT_WIDTH:
            g_active_tab->fit_mode = FIT_WIDTH;
            g_active_tab->zoom_mode = ZOOM_FIT_WIDTH;
            previewgui_invalidate_renderings (gui->previewgui);
            set_fit_mode (gui->previewgui, FIT_WIDTH);
            update_scaled_size (gui->previewgui);
            update_page_positions (gui->previewgui);
            update_drawarea_size (gui->previewgui);
            gtk_widget_queue_draw (gui->previewgui->drawarea);
            break;
        case ZOOM_CROP_MARGINS:
            g_active_tab->fit_mode = FIT_CROP;
            g_active_tab->zoom_mode = ZOOM_CROP_MARGINS;
            ensure_all_crop_boxes (gui->previewgui);
            update_crop_scales (gui->previewgui);
            previewgui_invalidate_renderings (gui->previewgui);
            update_scaled_size (gui->previewgui);
            update_page_positions (gui->previewgui);
            update_drawarea_size (gui->previewgui);
            update_current_page (gui->previewgui);
            gtk_widget_queue_draw (gui->previewgui->drawarea);
            break;
        case ZOOM_50 ... ZOOM_400:
            g_active_tab->fit_mode = FIT_NUMERIC;
            g_active_tab->zoom_mode = new_zoom_mode;
            previewgui_invalidate_renderings (gui->previewgui);
            set_fit_mode (gui->previewgui, FIT_NUMERIC);
            previewgui_set_scale (gui->previewgui, list_sizes[new_zoom_mode],
                    gtk_adjustment_get_page_size (gui->previewgui->hadj) / 2,
                    gtk_adjustment_get_page_size (gui->previewgui->vadj) / 2);
            update_scaled_size (gui->previewgui);
            update_page_positions (gui->previewgui);
            update_drawarea_size (gui->previewgui);
            gtk_widget_queue_draw (gui->previewgui->drawarea);
            break;
        }

    sync_preview_mode_to_doc_tabs (g_active_tab);

    g_idle_add (focus_active_editor_idle, NULL);
}

static void paint_page (cairo_t *cr, GuPreviewGui* pc, gint page, gint x, gint y) {
    if (page < 0 || page >= pc->n_pages) {
        return;
    }

    //slog (L_DEBUG, "printing page %i at (%i, %i)\n", page, x, y);

    gdouble page_width = get_disp_page_width (pc, page);
    gdouble page_height = get_disp_page_height (pc, page);

    // Paint shadow
    cairo_set_source_rgb (cr, 0.302, 0.302, 0.302);
    cairo_rectangle (cr, x + page_width , y + PAGE_SHADOW_OFFSET ,
                     PAGE_SHADOW_WIDTH, page_height);
    cairo_fill (cr);
    cairo_rectangle (cr, x + PAGE_SHADOW_OFFSET , y + page_height,
                         page_width - PAGE_SHADOW_OFFSET, PAGE_SHADOW_WIDTH);
    cairo_fill (cr);

    cairo_surface_t* rendering = get_page_rendering(pc, page);

    // Paint rendering clipped strictly to this page's rectangle so pages never overlap
    cairo_save (cr);
    cairo_rectangle (cr, x, y, page_width, page_height);
    cairo_clip (cr);
    cairo_set_source_surface (cr, rendering, x, y);
    cairo_paint (cr);
    cairo_restore (cr);

    // Paint border around page on top
    cairo_set_line_width (cr, 0.5);
    cairo_set_source_rgb (cr, 0, 0, 0);
    cairo_rectangle (cr, x - 0.5, y - 0.5, page_width + 1, page_height + 1);
    cairo_stroke (cr);


    GSList *nl = pc->sync_nodes;
    while (nl != NULL && in_debug_mode()) {

        SyncNode *sn =  nl->data;

        if (sn->page == page) {
            gdouble pscale = get_page_scale (pc, page);
            gdouble pad = get_page_margin_pad (pc);
            gint mark_x = (sn->x - get_page_origin_x (pc, page)) * pscale + pad;
            gint mark_y = (sn->y - get_page_origin_y (pc, page)) * pscale + pad;
            gint mark_width = sn->width * pscale;
            gint mark_height = sn->height * pscale;

            cairo_set_line_width (cr, 1);
            if (sn->score < 0) {
                cairo_set_source_rgb (cr, 1, 0, 0); // Mark selected node red
            } else if (sn->score > 0) {
                cairo_set_source_rgb (cr, 0, 1, 0); // Mark nodes with matches green
            } else {
                cairo_set_source_rgb (cr, 0, 0, 1); // Mark other nodes blue
            }
            cairo_rectangle (cr, x+mark_x-1, y+mark_y-1, mark_width+2, mark_height+2);
            cairo_stroke (cr);
        }

        nl = nl->next;
    }

    cairo_surface_destroy(rendering);
}

static inline LayeredRectangle get_fov(GuPreviewGui* pc) {
    //L_F_DEBUG;

    LayeredRectangle fov;
    fov.x = gtk_adjustment_get_value(pc->hadj);
    fov.y = gtk_adjustment_get_value(pc->vadj);
    fov.width = gtk_adjustment_get_page_size(pc->hadj); // TODO: Validate this is alsways correct
    fov.height = gtk_adjustment_get_page_size(pc->vadj);// TODO: Validate this is alsways correct
    if (is_continuous(pc)) {
        fov.layer = 0;
    } else {
        fov.layer = pc->current_page;
    }

    return fov;
}

/**
 *  Tests for the intersection of both rectangles src1 and src2.
 *  If dest is set and there is a intersection, it will be the intersecting,
 *  rectangle. If dest is set but src1 and src2 do not intersect, dest's width
 *  and height will be set to 0. All other values will be undefined. Dest may be
 *  the same as src1 or src2.
 *
 *  Set dest to NULL, if you are only interested in the boolean result.
 */
static gboolean layered_rectangle_intersect (const LayeredRectangle *src1,
                                             const LayeredRectangle *src2,
                                             LayeredRectangle *dest) {

    if (src1 == NULL || src2 == NULL) {
        if (dest) {
            dest->width = 0;
            dest->height = 0;
        }
        return FALSE;
    }

    if (src1->layer == src2->layer) {

        gint dest_x = MAX (src1->x, src2->x);
        gint dest_y = MAX (src1->y, src2->y);
        gint dest_x2 = MIN (src1->x + src1->width, src2->x + src2->width);
        gint dest_y2 = MIN (src1->y + src1->height, src2->y + src2->height);

        if (dest_x2 > dest_x && dest_y2 > dest_y) {
            if (dest) {
                dest->x = dest_x;
                dest->y = dest_y;
                dest->width = dest_x2 - dest_x;
                dest->height = dest_y2 - dest_y;
                dest->layer = src1->layer;
            }
            return TRUE;
        }
    }

    if (dest) {
        dest->width = 0;
        dest->height = 0;
    }
    return FALSE;
}

gboolean run_garbage_collector (GuPreviewGui* pc) {

    gint max_cache_size = config_get_integer ("Preview", "cache_size") * 1024 * 1024;

    if (pc->cache_size < max_cache_size) {
        return FALSE;
    }

    LayeredRectangle fov = get_fov(pc);

    gint first = -1;
    gint last = -1;

    gint i;
    for (i=0; i < pc->n_pages; i++) {
        if (layered_rectangle_intersect(&fov, &(page_inner(pc, i)), NULL)) {
            if (first == -1) {
                first = i;
            }
            last = i;
        }
    }

    if (first == -1) {
        slog (L_ERROR, "No pages are shown. Clearing whole cache.\n");
        previewgui_invalidate_renderings(pc);
    }

    gint n=0;
    gint dist = MAX(first, pc->n_pages - 1 - last);
    for (; dist > 0; dist--) {
        gint up = first - dist;
        if (up >= 0 && up < pc->n_pages) {
            if (!layered_rectangle_intersect(&fov, &(page_inner(pc, up)), NULL)) {
                if (remove_page_rendering(pc, up)) {
                    n += 1;
                }
            }
        }
        if (pc->cache_size < max_cache_size / 2) {
            break;
        }

        gint down = last + dist;
        if (down < pc->n_pages && down >= 0) {
            if (!layered_rectangle_intersect(&fov, &(page_inner(pc, down)), NULL)) {
                if (remove_page_rendering(pc, down)) {
                    n += 1;
                }
            }
        }
        if (pc->cache_size < max_cache_size / 2) {
            break;
        }
    }

    if (n == 0) {
        slog(L_DEBUG, "Could not delete any pages from cache. All pages are "
                "currently visible.\n");
    } else {
        slog(L_DEBUG, "Deleted %i pages from cache.\n", n);
    }

    return FALSE;   // We only want this to run once - so always return false!
}

G_MODULE_EXPORT
gboolean on_draw (GtkWidget* w, cairo_t* cr, void* user) {
    GuPreviewGui* pc = GU_PREVIEW_GUI(user);

    if (!pc->uri || !utils_uri_path_exists (pc->uri)) {
        return FALSE;
    }

    gdouble page_width = gtk_adjustment_get_page_size(pc->hadj);
    gdouble page_height = gtk_adjustment_get_page_size(pc->vadj);

    gdouble offset_x = MAX(get_document_margin(pc),
                          (page_width - pc->width_scaled) / 2);


    if (is_continuous(pc)) {

        gdouble offset_y = MAX(get_document_margin(pc),
                               (page_height - pc->height_scaled) / 2);

        // The page margins are just for safety...
        gdouble view_start_y = gtk_adjustment_get_value(pc->vadj) -
                               get_page_margin(pc);
        gdouble view_end_y = view_start_y + page_height + 2*get_page_margin(pc);

        int i;
        for (i=0; i < pc->n_pages; i++) {
            offset_y += get_disp_page_height(pc, i) + get_page_margin(pc);
            if (offset_y >= view_start_y) {
                break;
            }
        }
        if (i >= pc->n_pages) {
            return TRUE;
        }

        // We added one offset to many...
        offset_y -= get_disp_page_height(pc, i) + get_page_margin(pc);

        for (; i < pc->n_pages; i++) {

            paint_page(cr, pc, i,
                page_offset_x(pc, i, offset_x),
                page_offset_y(pc, i, offset_y));

            offset_y += get_disp_page_height(pc, i) + get_page_margin(pc);

            if (offset_y > view_end_y) {
                break;
            }
        }

    } else {    // "Page" Layout...

        gdouble height = get_disp_page_height(pc, pc->current_page);
        gdouble offset_y = MAX(get_document_margin(pc), (page_height-height)/2);

        paint_page(cr, pc, pc->current_page,
            page_offset_x(pc, pc->current_page, offset_x),
            page_offset_y(pc, pc->current_page, offset_y));
    }

    return TRUE;
}

G_MODULE_EXPORT
void on_adj_changed (GtkAdjustment *adjustment, gpointer user) {
    //L_F_DEBUG;
    GuPreviewGui* pc = GU_PREVIEW_GUI(user);

    // Abort any animated scrolls that might be running...
    pc->ascroll_steps_left = 0;

    update_current_page(pc);
}

static void draw2page (GuPreviewGui* pc, gint dx, gint dy, gint *pp, gint *px, gint *py) {

    *px = dx;
    *py = dy;
    *pp = 0;

    gint adjpage_width = gtk_adjustment_get_page_size(pc->hadj);
    gint adjpage_height = gtk_adjustment_get_page_size(pc->vadj);

    *px -= MAX(get_document_margin(pc),
                          (adjpage_width - pc->width_scaled) / 2);

    if (is_continuous(pc)) {
        *py -= MAX(get_document_margin(pc),
                               (adjpage_height - pc->height_scaled) / 2);

        int i;
        for (i=0; i < pc->n_pages-1; i++) {
            gint pheight = get_disp_page_height(pc, i) + get_page_margin(pc);
            if (*py > pheight) {
                *py -= pheight;
                *pp += 1;
            } else {
                break;
            }
        }
    } else {
        gdouble height = get_disp_page_height(pc, pc->current_page);
        *py -= MAX(get_document_margin(pc), (adjpage_height-height)/2);
        *pp += pc->current_page;
    }

    /* Adjust horizontal offset for variable-width pages */
    if (*pp >= 0 && *pp < pc->n_pages) {
        *px -= (pc->width_scaled - get_disp_page_width (pc, *pp)) / 2;
    }

    //TODO Check if we still are inside a page...
}

G_MODULE_EXPORT
gboolean on_button_pressed (GtkWidget* w, GdkEventButton* e, void* user) {
    GuPreviewGui* pc = GU_PREVIEW_GUI(user);

    if (!pc->uri || !utils_uri_path_exists (pc->uri)) return FALSE;

    // Check where the user clicked
    gint page;
    gint x;
    gint y;
    draw2page(pc, e->x, e->y, &page, &x, &y);

    if (e->button == 1 && (e->state & GDK_CONTROL_MASK)) {
        const gchar* pdf_path = previewgui_get_pdf_path (pc);
        gdouble pscale = (page >= 0 && page < pc->n_pages)
                         ? get_page_scale (pc, page) : 0.0;

        slog(L_DEBUG, "Ctrl-click to %i, %i\n", x, y);

        gchar* sync_dir = (pdf_path != NULL) ? g_path_get_dirname (pdf_path) : NULL;
        synctex_scanner_p sync_scanner =
            (pdf_path != NULL && sync_dir != NULL && page >= 0 &&
             page < pc->n_pages && pscale > 0.0)
            ? synctex_scanner_new_with_output_file(pdf_path, sync_dir, 1)
            : NULL;
        g_free (sync_dir);

        if (sync_scanner != NULL) {
            gdouble pad = get_page_margin_pad (pc);
            gdouble pdf_x = (x - pad) / pscale + get_page_origin_x (pc, page);
            gdouble pdf_y = (y - pad) / pscale + get_page_origin_y (pc, page);
            if (synctex_edit_query(sync_scanner, page+1, pdf_x, pdf_y) > 0) {
                synctex_node_p node;

                if ((node = synctex_scanner_next_result(sync_scanner))) {
                    const gchar *file = synctex_scanner_get_name(sync_scanner, synctex_node_tag(node));
                    gint line = synctex_node_line(node);

                    slog(L_DEBUG, "File \"%s\", Line %i\n", file, line);

                    if (file != NULL) {
                        GuEditor* compile_editor = tabmanager_get_compile_editor (gummi_get_active_editor ());
                        gchar* resolved = latex_map_shadow_to_source (compile_editor, file);

                        if (resolved == NULL) {
                            if (g_path_is_absolute (file)) {
                                resolved = utils_canonical_path (file);
                            } else if (compile_editor != NULL && compile_editor->filename != NULL) {
                                gchar* base_dir = g_path_get_dirname (compile_editor->filename);
                                gchar* joined = g_build_filename (base_dir, file, NULL);
                                resolved = utils_canonical_path (joined);
                                g_free (joined);
                                g_free (base_dir);
                            } else {
                                resolved = utils_canonical_path (file);
                            }
                        }

                        gint target_pos = tabmanager_find_tab_by_filename (resolved);
                        if (target_pos < 0 && resolved != NULL &&
                            g_file_test (resolved, G_FILE_TEST_IS_REGULAR)) {
                            gboolean prev_batch = gummi->tabmanager->loading_batch;
                            gummi->tabmanager->loading_batch = TRUE;
                            tabmanager_create_tab (A_LOAD, resolved, NULL);
                            gummi->tabmanager->loading_batch = prev_batch;
                            target_pos = tabmanager_find_tab_by_filename (resolved);
                            if (target_pos >= 0 && compile_editor != NULL &&
                                compile_editor->filename != NULL) {
                                GuTabContext* new_tc =
                                    GU_TAB_CONTEXT (g_list_nth_data (g_tabs, target_pos));
                                if (new_tc != NULL && new_tc->editor != NULL) {
                                    g_free (new_tc->editor->rootfile);
                                    new_tc->editor->rootfile =
                                        utils_canonical_path (compile_editor->filename);
                                }
                            }
                        }

                        if (target_pos >= 0) {
                            tabmanagergui_set_current_page (target_pos);
                            tabmanager_set_active_tab (target_pos);
                            GuEditor* target_editor = gummi_get_active_editor ();
                            editor_scroll_to_line (target_editor, line - 1);
                            if (target_editor != NULL && target_editor->view != NULL) {
                                gtk_widget_grab_focus (GTK_WIDGET (target_editor->view));
                            }
                        } else {
                            editor_scroll_to_line (gummi_get_active_editor (), line - 1);
                        }

                        g_free (resolved);
                    } else {
                        editor_scroll_to_line (gummi_get_active_editor (), line - 1);
                    }
                }
            }

            synctex_scanner_free(sync_scanner);
        }
    }

    pc->prev_x = e->x;
    pc->prev_y = e->y;
    return FALSE;
}

G_MODULE_EXPORT
gboolean on_motion (GtkWidget* w, GdkEventMotion* e, void* user) {
    GuPreviewGui* pc = GU_PREVIEW_GUI(user);

    if (!pc->uri || !utils_uri_path_exists (pc->uri)) return FALSE;

    gdouble new_x = gtk_adjustment_get_value (pc->hadj) - (e->x - pc->prev_x);
    gdouble new_y = gtk_adjustment_get_value (pc->vadj) - (e->y - pc->prev_y);

    previewgui_goto_xy(pc, new_x, new_y);

    return TRUE;
}

G_MODULE_EXPORT
gboolean on_resize (GtkWidget* w, GdkRectangle* r, void* user) {
    //L_F_DEBUG;
    GuPreviewGui* pc = GU_PREVIEW_GUI(user);

    if (!pc->uri || !utils_uri_path_exists (pc->uri)) return FALSE;

    LayeredRectangle fov = get_fov(pc);
    gboolean has_size = (pc->width_scaled > 0.0 && pc->height_scaled > 0.0);
    gdouble x_rel = has_size ? (gdouble) (fov.x + fov.width/2) / pc->width_scaled : 0.0;
    gdouble y_rel = has_size ? (gdouble) (fov.y + fov.height/2) / pc->height_scaled : 0.0;

    update_fit_scale(pc);
    update_page_positions(pc);

    if (has_size && pc->width_scaled > 0.0 && pc->height_scaled > 0.0) {
        fov = get_fov(pc);
        previewgui_goto_xy (pc, x_rel*pc->width_scaled - fov.width/2,
                                y_rel*pc->height_scaled - fov.height/2);
    }

    return FALSE;
}

G_MODULE_EXPORT
gboolean on_scroll (GtkWidget* w, GdkEventScroll* e, void* user) {
    //L_F_DEBUG;
    GuPreviewGui* pc = GU_PREVIEW_GUI(user);

    if (!pc->uri || !utils_uri_path_exists (pc->uri)) return FALSE;

    if (GDK_CONTROL_MASK & e->state) {

        gdouble old_scale = is_crop_mode (pc)
                            ? get_page_scale (pc, pc->current_page)
                            : pc->scale;
        gdouble new_scale = -1;
        gint    new_index = -1;
        int i;

        // we only go through the percentage entrys - the fit entrys are not
        // always uo to date...
        for (i=0; i<N_ZOOM_SIZES; i++) {
            if (i == ZOOM_FIT_WIDTH || i == ZOOM_FIT_BOTH || i == ZOOM_CROP_MARGINS) {
                continue;
            }
            if (list_sizes[i] > old_scale && e->direction == GDK_SCROLL_UP) {
                if (new_index == -1 || list_sizes[i] < new_scale) {
                    new_scale = list_sizes[i];
                    new_index = i;
                }
            } else if (list_sizes[i] < old_scale &&
                       e->direction == GDK_SCROLL_DOWN) {
                if (new_index == -1 || list_sizes[i] > new_scale) {
                    new_scale = list_sizes[i];
                    new_index = i;
                }
            }
        }

        if (new_index != -1) {

            if (g_active_tab != NULL) {
                g_active_tab->fit_mode = FIT_NUMERIC;
                g_active_tab->zoom_mode = new_index;
                sync_preview_mode_to_doc_tabs (g_active_tab);
            }
            previewgui_invalidate_renderings (pc);
            previewgui_set_scale(pc, list_sizes[new_index],
                e->x - gtk_adjustment_get_value(pc->hadj),
                e->y - gtk_adjustment_get_value(pc->vadj));

            set_fit_mode(pc, FIT_NUMERIC);
            update_scaled_size (pc);
            update_page_positions (pc);
            update_drawarea_size (pc);
            gtk_widget_queue_draw (pc->drawarea);
            g_signal_handler_block(pc->combo_sizes,
                                   pc->combo_sizes_changed_handler);
            gtk_combo_box_set_active(pc->combo_sizes, new_index);
            g_signal_handler_unblock(pc->combo_sizes,
                                     pc->combo_sizes_changed_handler);

        }

        update_current_page(pc);

        return TRUE;

    } else if (e->state & GDK_SHIFT_MASK) {
        // Shift+Wheel scrolls the in the perpendicular direction
        if (e->direction == GDK_SCROLL_UP)
            e->direction = GDK_SCROLL_LEFT;
        else if (e->direction == GDK_SCROLL_LEFT)
            e->direction = GDK_SCROLL_UP;
        else if (e->direction == GDK_SCROLL_DOWN)
            e->direction = GDK_SCROLL_RIGHT;
        else if (e->direction == GDK_SCROLL_RIGHT)
            e->direction = GDK_SCROLL_DOWN;

        e->state &= ~GDK_SHIFT_MASK;
    } else {
        // Scroll if no scroll bars visible

        if (!is_vscrollbar_visible(pc)) {
            switch (e->direction) {
                case GDK_SCROLL_UP:

                    if (pc->prev_page != -1) {
                        previewgui_goto_page (pc, pc->prev_page);
                    }

                    break;
                case GDK_SCROLL_DOWN:

                    if (pc->next_page != -1) {
                        previewgui_goto_page (pc, pc->next_page);
                    }
                    break;

                default:
                    // Do nothing
                    break;
            }
            return TRUE;
        }
    }
    return FALSE;
}
