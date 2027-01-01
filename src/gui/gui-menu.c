/**
 * @file   gui-menu.c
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

#include "gui-menu.h"

#include "configfile.h"
#include "constants.h"
#include "editor.h"
#include "environment.h"
#include "external.h"
#include "gitdiff.h"
#include "project.h"

#include "gui-main.h"
#include "gui-preview.h"


extern Gummi* gummi;
extern GummiGui* gui;

/* TODO: split the gui struct up into smaller pieces and try to remove all
 * non-gui functions and the "extern gummi" from this file */

GuMenuGui* menugui_init (GtkBuilder* builder) {
    g_return_val_if_fail (GTK_IS_BUILDER (builder), NULL);

    GuMenuGui* m = g_new0 (GuMenuGui, 1);

    m->menu_projcreate = GTK_MENU_ITEM(
                        gtk_builder_get_object (builder, "menu_projcreate"));
    m->menu_projopen = GTK_MENU_ITEM(
                        gtk_builder_get_object (builder, "menu_projopen"));
    m->menu_projclose = GTK_MENU_ITEM(
                        gtk_builder_get_object (builder, "menu_projclose"));
    m->menu_cut = GTK_MENU_ITEM(gtk_builder_get_object (builder, "menu_cut"));
    m->menu_copy = GTK_MENU_ITEM(gtk_builder_get_object (builder, "menu_copy"));
    m->menu_gitdiff = GTK_MENU_ITEM(
                        gtk_builder_get_object (builder, "menu_gitdiff"));

    /* TODO: There has to be a better way than this.. (bug 246)
    GtkSettings *settings = gtk_settings_get_default();
    gchar *iconsizes;
    g_object_get(settings, "gtk-icon-sizes", &iconsizes, NULL);
    if (iconsizes != NULL) {
        printf("%s\n", iconsizes);
    }*/
    return m;
}

/*******************************************************************************
 * FILE MENU                                                                   *
 ******************************************************************************/

G_MODULE_EXPORT
void on_menu_new_activate (GtkWidget *widget, void* user) {
    if (!gtk_widget_get_sensitive (GTK_WIDGET (gui->rightpane)))
        gui_set_hastabs_sensitive (TRUE);
    tabmanager_create_tab (A_NONE, NULL, NULL);
}

G_MODULE_EXPORT
void on_menu_template_activate (GtkWidget *widget, void *user) {
    gtk_list_store_clear (gummi->templ->list_templates);
    template_setup (gummi->templ);
    gtk_widget_show_all (GTK_WIDGET (gummi->templ->templatewindow));
}

G_MODULE_EXPORT
void on_menu_open_activate (GtkWidget *widget, void* user) {
    gchar *filename = NULL;

    if ( (filename = get_open_filename (TYPE_LATEX)))
        gui_open_file (filename);
    g_free (filename);

    if (g_active_editor)
        gtk_widget_grab_focus (GTK_WIDGET (g_active_editor->view));
}

G_MODULE_EXPORT
void on_menu_open_main_activate (GtkWidget *widget, void* user) {
    gchar *filename = NULL;

    if ((filename = get_open_filename (TYPE_LATEX_MAIN))) {
        gui_open_main_file (filename);
    }
    g_free (filename);

    if (g_active_editor) {
        gtk_widget_grab_focus (GTK_WIDGET (g_active_editor->view));
    }
}

G_MODULE_EXPORT
void on_menu_save_activate (GtkWidget *widget, void* user) {
    gui_save_file (g_active_tab, FALSE);
}

G_MODULE_EXPORT
void on_menu_saveas_activate (GtkWidget *widget, void* user) {
    gui_save_file (g_active_tab, TRUE);
}

G_MODULE_EXPORT
void on_menu_export_activate (GtkWidget *widget, void *user) {
    gchar* filename = NULL;

    filename = get_save_filename (TYPE_PDF);
    if (filename)
        latex_export_pdffile (gummi->latex, g_active_editor, filename, TRUE);
    g_free (filename);
}

G_MODULE_EXPORT
void on_menu_recent_activate (GtkWidget *widget, void *user) {
    const gchar* name = gtk_menu_item_get_label (GTK_MENU_ITEM (widget));
    gchar* tstr;
    gint index = name[0] - '0' -1;
    if (index < 0 || index >= RECENT_FILES_NUM) {
        return;
    }

    if (utils_path_exists (gui->recent_list[index])) {
        gui_open_file (gui->recent_list[index]);
    } else {
        tstr = g_strdup_printf (_("Error loading recent file: %s"),
                gui->recent_list[index]);
        slog (L_ERROR, "%s\n", tstr);
        slog (L_G_ERROR, "Could not find the file %s.\n",
             gui->recent_list[index]);
        statusbar_set_message (tstr);
        g_free (tstr);
        g_free (gui->recent_list[index]);
        gui->recent_list[index] = NULL;
        while (index < RECENT_FILES_NUM -1) {
            gui->recent_list[index] = gui->recent_list[index+1];
            ++index;
        }
        gui->recent_list[RECENT_FILES_NUM -1] = g_strdup ("__NULL__");
    }
    display_recent_files (gui);
}

G_MODULE_EXPORT
void on_menu_close_activate (GtkWidget *widget, void* user) {
    GuTabContext* tab = NULL;

    tab = (user)? GU_TAB_CONTEXT (user): g_active_tab;

    gint ret = check_for_save (tab->editor);

    if (GTK_RESPONSE_YES == ret)
        gui_save_file (tab, FALSE);
    else if (GTK_RESPONSE_CANCEL == ret || GTK_RESPONSE_DELETE_EVENT == ret)
        return;

    // kill typesetter thread
    motion_kill_typesetter(gummi->motion);

    // remove tab:
    gint remaining_tabs = tabmanager_remove_tab (tab);
    if (remaining_tabs == 0) {
        previewgui_start_errormode (gui->previewgui, "");
        gui_set_hastabs_sensitive (FALSE);
    }
    else {
        gui_set_filename_display (g_active_tab, TRUE, FALSE);
    }
}

G_MODULE_EXPORT
gboolean on_menu_quit_activate (void) {
    gint length = g_list_length (gummi->tabmanager->tabs);
    int i = 0;

    motion_pause_compile_thread (gummi->motion);

    for(i = 0; i < length; i++){
        gtk_notebook_set_current_page(gui->tabmanagergui->notebook, i);
        tabmanager_set_active_tab (i);

        gint ret = check_for_save (g_active_editor);
        if (GTK_RESPONSE_YES == ret)
            gui_save_file (g_active_tab, FALSE);
        else if (GTK_RESPONSE_CANCEL == ret || GTK_RESPONSE_DELETE_EVENT == ret) {
            if (!config_get_boolean ("Compile", "pause")) {
                motion_resume_compile_thread (gummi->motion);
            }
            return TRUE;
        }
    }

    // stop compile thread
    motion_stop_compile_thread (gummi->motion);

    // save current window size/position to persistent config
    if (gtk_window_is_maximized (gui->mainwindow)) {
        config_set_boolean ("Interface", "mainwindow_max", TRUE);
    }
    else { // unmaximized mainwindow:
        gint wx = 0, wy = 0, width = 0, height = 0;
        gtk_window_get_size (gui->mainwindow, &width, &height);
        gtk_window_get_position (gui->mainwindow, &wx, &wy);

        config_set_boolean ("Interface", "mainwindow_max", FALSE);
        config_set_integer ("Interface", "mainwindow_x", wx);
        config_set_integer ("Interface", "mainwindow_y", wy);
        config_set_integer ("Interface", "mainwindow_w", width);
        config_set_integer ("Interface", "mainwindow_h", height);
    }

    gtk_main_quit ();

    for(i = 0; i < length; i++)
        editor_destroy (GU_TAB_CONTEXT (g_list_nth_data
                    (gummi->tabmanager->tabs, i))->editor);

    printf ("   ___ \n"
            "  {o,o}    Thanks for using Gummi2027!\n"
            "  |)__)    I welcome your feedback at:\n"
            "  -\"-\"-    https://github.com/alexandervdm/gummi\n\n");
    return FALSE;
}

/*******************************************************************************
 * EDIT MENU                                                                   *
 ******************************************************************************/

G_MODULE_EXPORT
void on_menu_edit_activate (GtkWidget *widget, void *user) {
    if (g_active_editor == NULL)
        return;

    if (gtk_text_buffer_get_has_selection
	(GTK_TEXT_BUFFER(g_active_editor->buffer))) {
        gtk_widget_set_sensitive (GTK_WIDGET (gui->menugui->menu_cut), TRUE);
        gtk_widget_set_sensitive (GTK_WIDGET (gui->menugui->menu_copy), TRUE);
        return;
    }

    gtk_widget_set_sensitive (GTK_WIDGET (gui->menugui->menu_cut), FALSE);
    gtk_widget_set_sensitive (GTK_WIDGET (gui->menugui->menu_copy), FALSE);
}

G_MODULE_EXPORT
void on_menu_undo_activate (GtkWidget *widget, void* user) {
    editor_undo_change (g_active_editor);
}

G_MODULE_EXPORT
void on_menu_redo_activate (GtkWidget *widget, void* user) {
    editor_redo_change (g_active_editor);
}

G_MODULE_EXPORT
void on_menu_cut_activate (GtkWidget *widget, void* user) {
    GtkClipboard     *clipboard;

    clipboard = gtk_clipboard_get (GDK_SELECTION_CLIPBOARD);
    gtk_text_buffer_cut_clipboard (g_e_buffer, clipboard, TRUE);
}

G_MODULE_EXPORT
void on_menu_copy_activate (GtkWidget *widget, void* user) {
    GtkClipboard     *clipboard;

    clipboard = gtk_clipboard_get (GDK_SELECTION_CLIPBOARD);
    gtk_text_buffer_copy_clipboard (g_e_buffer, clipboard);
}
G_MODULE_EXPORT
void on_menu_paste_activate (GtkWidget *widget, void* user) {
    GtkClipboard     *clipboard;

    clipboard = gtk_clipboard_get (GDK_SELECTION_CLIPBOARD);
    gtk_text_buffer_paste_clipboard (g_e_buffer, clipboard, NULL, TRUE);
}



G_MODULE_EXPORT
void on_menu_delete_activate (GtkWidget *widget, void *user) {
    gtk_text_buffer_delete_selection (g_e_buffer, FALSE, TRUE);
}

G_MODULE_EXPORT
void on_menu_selectall_activate (GtkWidget *widget, void *user) {
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds (g_e_buffer, &start, &end);
    gtk_text_buffer_select_range (g_e_buffer, &start, &end);
}

G_MODULE_EXPORT
void on_menu_preferences_activate (GtkWidget *widget, void *user) {
    prefsgui_main (gui->prefsgui, 0);
}

/*******************************************************************************
 * VIEW MENU                                                                   *
 ******************************************************************************/

G_MODULE_EXPORT
void on_menu_statusbar_toggled (GtkWidget *widget, void *user) {
    if (gtk_check_menu_item_get_active (GTK_CHECK_MENU_ITEM (widget))) {
        gtk_widget_show (GTK_WIDGET (gui->statusbar));
        config_set_boolean ("Interface", "statusbar", TRUE);
    } else {
        gtk_widget_hide (GTK_WIDGET (gui->statusbar));
        config_set_boolean ("Interface", "statusbar", FALSE);
    }
}

G_MODULE_EXPORT
void on_menu_toolbar_toggled (GtkWidget *widget, void *user) {
    if (gtk_check_menu_item_get_active (GTK_CHECK_MENU_ITEM (widget))) {
        gtk_widget_show (gui->toolbar);
        config_set_boolean ("Interface", "toolbar", TRUE);
    } else {
        gtk_widget_hide (gui->toolbar);
        config_set_boolean ("Interface", "toolbar", FALSE);
    }
}

G_MODULE_EXPORT
void on_menu_rightpane_toggled (GtkWidget *widget, void *user) {
    if (gtk_check_menu_item_get_active (GTK_CHECK_MENU_ITEM (widget))) {
        gtk_widget_show (GTK_WIDGET (gui->rightpane));
        config_set_boolean ("Interface", "rightpane", TRUE);
        gtk_toggle_tool_button_set_active (gui->previewgui->preview_pause, FALSE);
    } else {
        gtk_widget_hide (GTK_WIDGET (gui->rightpane));
        config_set_boolean ("Interface", "rightpane", FALSE);
        gtk_toggle_tool_button_set_active (gui->previewgui->preview_pause, TRUE);
    }
}

G_MODULE_EXPORT
void on_menu_fullscreen_toggled (GtkWidget *widget, void *user) {
    if (gtk_check_menu_item_get_active (GTK_CHECK_MENU_ITEM (widget)))
        gtk_window_fullscreen (gui->mainwindow);
    else
        gtk_window_unfullscreen (gui->mainwindow);
}

/*******************************************************************************
 * SEARCH MENU                                                                 *
 ******************************************************************************/

G_MODULE_EXPORT
void on_menu_find_activate (GtkWidget *widget, void* user) {
    searchgui_main (gui->searchgui);
}

G_MODULE_EXPORT
void on_menu_findnext_activate (GtkWidget *widget, void *user) {
    editor_jumpto_search_result (g_active_editor, 1);
}

G_MODULE_EXPORT
void on_menu_findprev_activate (GtkWidget *widget, void *user) {
    editor_jumpto_search_result (g_active_editor, -1);
}

/*******************************************************************************
 * DOCUMENT MENU                                                               *
 ******************************************************************************/

G_MODULE_EXPORT
void on_menu_pdfcompile_activate (GtkWidget *widget, void* user) {
    motion_force_compile (gummi->motion);
    previewgui_update_status_label (gui->previewgui);
}

G_MODULE_EXPORT
void on_menu_compileopts_activate (GtkWidget* widget, void* user) {
    prefsgui_main(gui->prefsgui, 4);
}

G_MODULE_EXPORT
void on_menu_cleanup_activate (GtkWidget *widget, void *user) {
    int result = latex_remove_auxfile (g_active_editor);

    if (result == 0) {
        statusbar_set_message (_("Successfully removed build files.."));
    }
    else {
        statusbar_set_message (_("Error removing build files.."));
    }
}

G_MODULE_EXPORT
void on_menu_purgecache_activate (GtkWidget *widget, void *user) {
    motion_kill_typesetter (gummi->motion);
    gdk_threads_leave ();
    g_mutex_lock (&gummi->motion->compile_mutex);
    gint removed = latex_purge_cache ();
    g_mutex_unlock (&gummi->motion->compile_mutex);
    gdk_threads_enter ();

    previewgui_clear_cache (gui->previewgui);

    if (removed > 0) {
        gchar* msg = g_strdup_printf (_("Cache purged (%d item(s) removed)."),
                                      removed);
        statusbar_set_message (msg);
        g_free (msg);
    } else if (removed == 0) {
        statusbar_set_message (_("Cache is already empty."));
    } else {
        statusbar_set_message (_("Error purging cache.."));
    }
}

G_MODULE_EXPORT
void on_menu_runmakeindex_activate (GtkWidget *widget, void *user) {
    if (latex_run_makeindex (g_active_editor)) {
        statusbar_set_message (_("Running Makeindex.."));
    }
    else {
        statusbar_set_message (_("Error running Makeindex.."));
    }
    motion_force_compile (gummi->motion);
}

G_MODULE_EXPORT
void on_menu_runbibtex_activate (GtkWidget *widget, void *user) {
    on_button_biblio_compile_clicked (widget, user);
}

static gchar* get_active_document_dir (void) {
    if (g_active_editor != NULL && g_active_editor->filename != NULL) {
        return g_path_get_dirname (g_active_editor->filename);
    }
    return g_get_current_dir ();
}

G_MODULE_EXPORT
void on_menu_document_activate (GtkWidget *widget, void *user) {
    (void)widget;
    (void)user;
    if (gui == NULL || gui->menugui == NULL || gui->menugui->menu_gitdiff == NULL) {
        return;
    }

    gchar* dir = get_active_document_dir ();
    gchar* repo = gitdiff_get_repo_root (dir);
    g_free (dir);

    gboolean enabled = (repo != NULL || gui->git_diff_rev != NULL);
    gtk_widget_set_sensitive (GTK_WIDGET (gui->menugui->menu_gitdiff), enabled);
    if (repo != NULL) {
        if (gui->git_diff_rev_short != NULL) {
            gchar* tip = g_strdup_printf (
                _("Highlight text added or changed since a Git commit (active: %s)."),
                gui->git_diff_rev_short);
            gtk_widget_set_tooltip_text (GTK_WIDGET (gui->menugui->menu_gitdiff), tip);
            g_free (tip);
        } else {
            gtk_widget_set_tooltip_text (GTK_WIDGET (gui->menugui->menu_gitdiff),
                _("Highlight text added or changed since a selected Git commit."));
        }
    } else if (gui->git_diff_rev != NULL) {
        gtk_widget_set_tooltip_text (GTK_WIDGET (gui->menugui->menu_gitdiff),
            _("Current document is not in a Git repository; open to clear active highlight."));
    } else {
        gtk_widget_set_tooltip_text (GTK_WIDGET (gui->menugui->menu_gitdiff),
            _("Current directory is not part of a Git repository."));
    }
    g_free (repo);
}

static void on_gitdiff_row_activated (GtkTreeView* tree_view,
                                      GtkTreePath* path,
                                      GtkTreeViewColumn* column,
                                      gpointer user_data) {
    (void)tree_view;
    (void)path;
    (void)column;
    gtk_dialog_response (GTK_DIALOG (user_data), GTK_RESPONSE_OK);
}

G_MODULE_EXPORT
void on_menu_gitdiff_activate (GtkWidget *widget, void *user) {
    (void)widget;
    (void)user;

    gchar* dir = get_active_document_dir ();
    gchar* repo_root = gitdiff_get_repo_root (dir);
    g_free (dir);

    if (repo_root == NULL) {
        if (gui->git_diff_rev != NULL) {
            gui_set_git_diff_revision (NULL, NULL, NULL);
        } else {
            statusbar_set_message (_("Current directory is not part of a Git repository."));
        }
        return;
    }

    GList* revisions = gitdiff_list_revisions (repo_root, 200);
    if (revisions == NULL) {
        statusbar_set_message (_("No Git commits found in repository."));
        g_free (repo_root);
        return;
    }

    GtkWidget* dialog = gtk_dialog_new_with_buttons (
        _("Select Git Revision"),
        gui->mainwindow,
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        _("_Clear Highlight"), GTK_RESPONSE_REJECT,
        _("_Cancel"), GTK_RESPONSE_CANCEL,
        _("_Highlight Changes"), GTK_RESPONSE_OK,
        NULL);
    gtk_window_set_default_size (GTK_WINDOW (dialog), 740, 420);
    gtk_dialog_set_default_response (GTK_DIALOG (dialog), GTK_RESPONSE_OK);
    gtk_dialog_set_response_sensitive (GTK_DIALOG (dialog),
                                       GTK_RESPONSE_REJECT,
                                       gui->git_diff_rev != NULL);

    GtkWidget* content = gtk_dialog_get_content_area (GTK_DIALOG (dialog));
    gtk_container_set_border_width (GTK_CONTAINER (content), 10);
    gtk_box_set_spacing (GTK_BOX (content), 8);

    gchar* info_text = NULL;
    if (gui->git_diff_rev_short != NULL) {
        info_text = g_strdup_printf (
            _("Repository: %s  (active comparison: %s)"),
            repo_root, gui->git_diff_rev_short);
    } else {
        info_text = g_strdup_printf (
            _("Repository: %s  — choose a commit to highlight added or changed text:"),
            repo_root);
    }
    GtkWidget* info_label = gtk_label_new (info_text);
    gtk_label_set_xalign (GTK_LABEL (info_label), 0.0);
    gtk_label_set_ellipsize (GTK_LABEL (info_label), PANGO_ELLIPSIZE_MIDDLE);
    gtk_box_pack_start (GTK_BOX (content), info_label, FALSE, FALSE, 0);
    g_free (info_text);

    GtkListStore* store = gtk_list_store_new (4,
                                              G_TYPE_STRING,  /* full SHA */
                                              G_TYPE_STRING,  /* short SHA */
                                              G_TYPE_STRING,  /* date */
                                              G_TYPE_STRING); /* subject */
    GtkTreeIter iter;
    GtkTreePath* select_path = NULL;
    gint row_idx = 0;
    for (GList* it = revisions; it != NULL; it = it->next, ++row_idx) {
        GuGitRevision* rev = (GuGitRevision*)it->data;
        gtk_list_store_append (store, &iter);
        gtk_list_store_set (store, &iter,
                            0, rev->full_sha,
                            1, rev->short_sha,
                            2, rev->date,
                            3, rev->subject,
                            -1);
        if (gui->git_diff_rev != NULL &&
            g_strcmp0 (gui->git_diff_rev, rev->full_sha) == 0) {
            select_path = gtk_tree_path_new_from_indices (row_idx, -1);
        }
    }
    g_list_free_full (revisions, (GDestroyNotify)gitdiff_revision_free);

    GtkWidget* tree = gtk_tree_view_new_with_model (GTK_TREE_MODEL (store));
    g_object_unref (store);
    gtk_tree_view_set_headers_visible (GTK_TREE_VIEW (tree), TRUE);
    gtk_tree_view_set_search_column (GTK_TREE_VIEW (tree), 3);

    GtkCellRenderer* mono_renderer = gtk_cell_renderer_text_new ();
    g_object_set (mono_renderer, "family", "Monospace", NULL);
    GtkTreeViewColumn* col_sha = gtk_tree_view_column_new_with_attributes (
        _("Commit"), mono_renderer, "text", 1, NULL);
    gtk_tree_view_append_column (GTK_TREE_VIEW (tree), col_sha);

    GtkCellRenderer* date_renderer = gtk_cell_renderer_text_new ();
    GtkTreeViewColumn* col_date = gtk_tree_view_column_new_with_attributes (
        _("Date"), date_renderer, "text", 2, NULL);
    gtk_tree_view_append_column (GTK_TREE_VIEW (tree), col_date);

    GtkCellRenderer* msg_renderer = gtk_cell_renderer_text_new ();
    g_object_set (msg_renderer, "ellipsize", PANGO_ELLIPSIZE_END, NULL);
    GtkTreeViewColumn* col_msg = gtk_tree_view_column_new_with_attributes (
        _("Message"), msg_renderer, "text", 3, NULL);
    gtk_tree_view_column_set_expand (col_msg, TRUE);
    gtk_tree_view_append_column (GTK_TREE_VIEW (tree), col_msg);

    GtkTreeSelection* sel = gtk_tree_view_get_selection (GTK_TREE_VIEW (tree));
    gtk_tree_selection_set_mode (sel, GTK_SELECTION_SINGLE);

    if (select_path == NULL) {
        select_path = gtk_tree_path_new_from_indices (0, -1);
    }
    gtk_tree_selection_select_path (sel, select_path);
    gtk_tree_view_scroll_to_cell (GTK_TREE_VIEW (tree), select_path, NULL,
                                  TRUE, 0.2, 0.0);
    gtk_tree_path_free (select_path);

    g_signal_connect (tree, "row-activated",
                      G_CALLBACK (on_gitdiff_row_activated), dialog);

    GtkWidget* scrolled = gtk_scrolled_window_new (NULL, NULL);
    gtk_scrolled_window_set_shadow_type (GTK_SCROLLED_WINDOW (scrolled),
                                         GTK_SHADOW_ETCHED_IN);
    gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scrolled),
                                    GTK_POLICY_AUTOMATIC,
                                    GTK_POLICY_AUTOMATIC);
    gtk_container_add (GTK_CONTAINER (scrolled), tree);
    gtk_box_pack_start (GTK_BOX (content), scrolled, TRUE, TRUE, 0);

    gtk_widget_show_all (dialog);
    gint resp = gtk_dialog_run (GTK_DIALOG (dialog));

    if (resp == GTK_RESPONSE_OK) {
        GtkTreeModel* model = NULL;
        GtkTreeIter chosen;
        if (gtk_tree_selection_get_selected (sel, &model, &chosen)) {
            gchar* full_sha = NULL;
            gchar* short_sha = NULL;
            gtk_tree_model_get (model, &chosen,
                                0, &full_sha,
                                1, &short_sha,
                                -1);
            if (full_sha != NULL) {
                gui_set_git_diff_revision (repo_root, full_sha, short_sha);
            }
            g_free (full_sha);
            g_free (short_sha);
        }
    } else if (resp == GTK_RESPONSE_REJECT) {
        gui_set_git_diff_revision (NULL, NULL, NULL);
    }

    gtk_widget_destroy (dialog);
    g_free (repo_root);
}

G_MODULE_EXPORT
void on_menu_docstat_activate (GtkWidget *widget, void *user) {
    gint i = 0;
    gchar* cmd = NULL;
    gchar** matched = NULL;
    GError* err = NULL;
    GMatchInfo* match_info = NULL;
    GRegex* regexs[TEXCOUNT_OUTPUT_LINES] = { 0 };
    gchar* res[TEXCOUNT_OUTPUT_LINES] = { 0 };

    if (g_active_editor == NULL || g_active_editor->fdname == NULL) {
        return;
    }

    /* TODO: can we deprecate this? */
    const gchar* terms[] = {
        _("Words in text"),
        _("Words in headers"),
        _("Words in float captions"),
        _("Number of headers"),
        _("Number of floats"),
        _("Number of math inlines"),
        _("Number of math displayed")
    };

    const gchar* terms_regex[] = {
        "Words in text: ([0-9]*)",
        "Words in headers: ([0-9]*)",
        "Words in float captions: ([0-9]*)",
        "Number of headers: ([0-9]*)",
        "Number of floats: ([0-9]*)",
        "Number of math inlines: ([0-9]*)",
        "Number of math displayed: ([0-9]*)"
    };


    /* TODO: move to non gui class (latex perhaps) */
    if (external_exists ("texcount")) {
        /* Copy workfile to /tmp to remove any spaces in filename to avoid
         * segfaults */
        gchar* tmpfile = g_strdup_printf ("%s.state", g_active_editor->fdname);
        if (!utils_copy_file (g_active_editor->workfile, tmpfile, &err)) {
            slog (L_G_ERROR, "utils_copy_file (): %s\n", err ? err->message : "unknown error");
            g_free (tmpfile);
            if (err) g_error_free (err);
            goto cleanup;
        }

        gchar* quoted_tmp = g_shell_quote (tmpfile);
        cmd = g_strdup_printf ("texcount %s", quoted_tmp);
        g_free (quoted_tmp);
        Tuple2 result = utils_popen_r (cmd, NULL);

        for (i = 0; i < TEXCOUNT_OUTPUT_LINES; ++i)
            if (! (regexs[i] = g_regex_new (terms_regex[i], 0, 0, &err))) {
                slog (L_G_ERROR, "g_regex_new (): %s\n", err ? err->message : "unknown error");
                g_free (tmpfile);
                g_free (result.second);
                if (err) g_error_free (err);
                goto cleanup;
            }

        for (i = 0; i < TEXCOUNT_OUTPUT_LINES; ++i) {
            if (result.second != NULL) {
                match_info = NULL;
                if (g_regex_match (regexs[i], result.second, 0, &match_info)) {
                    matched = g_match_info_fetch_all (match_info);
                    if (NULL == matched[1]) {
                        slog (L_WARNING, "can't extract info: %s\n", terms[i]);
                        res[i] = g_strdup ("N/A");
                    } else {
                        res[i] = g_strdup (matched[1]);
                    }
                    g_strfreev (matched);
                }
                if (match_info != NULL) g_match_info_free (match_info);
            }
        }
        g_free (result.second);
        g_free (tmpfile);
    }
    else {
        slog (L_G_ERROR, "The 'texcount' utility could not be found.\n");
        return;
    }

    gchararray items[6] = {"stats_words", "stats_head", "stats_float",
                           "stats_nrhead", "stats_nrfloat", "stats_nrmath"};
    int j = 0;
    GtkLabel *tmp;

    for (j = 0; j < 6; j++) {
        gchar *value = items[j];
        tmp = GTK_LABEL(gtk_builder_get_object (gui->builder, value));
        gtk_label_set_text (tmp, res[j]);
    }


    gtk_label_set_text (GTK_LABEL (gtk_builder_get_object (gui->builder,
                    "stats_filename")), tabmanagergui_get_labeltext (g_active_tab->page));
    gtk_widget_show (gui->docstatswindow);

cleanup:
    for (i = 0; i < TEXCOUNT_OUTPUT_LINES; ++i) {
        if (regexs[i] != NULL) g_regex_unref (regexs[i]);
        g_free (res[i]);
    }
    g_free (cmd);
}

G_MODULE_EXPORT
void on_menu_spelling_toggled (GtkWidget *widget, void *user) {
    GList *editors;
    GuEditor* ec;
    int ectotal, i;

    gboolean active_status = gtk_check_menu_item_get_active
                             (GTK_CHECK_MENU_ITEM (widget));

    editors = gummi_get_all_editors ();
    ectotal = g_list_length (editors);

    for (i=0; i<ectotal; i++) {
        ec = g_list_nth_data (editors, i);
        if (active_status) {
            editor_activate_spellchecking (ec, TRUE);
        }
        else {
            editor_activate_spellchecking (ec, FALSE);
        }
    }
    config_set_boolean ("Editor", "spelling", active_status);
}

G_MODULE_EXPORT
void on_menu_snippets_toggled (GtkWidget *widget, void *user) {
    if (gtk_check_menu_item_get_active (GTK_CHECK_MENU_ITEM (widget))) {
        slog(L_INFO, "Snippets activated\n");
        config_set_boolean ("Interface", "snippets", TRUE);
    } else {
        slog(L_INFO, "Snippets deactivated\n");
        config_set_boolean ("Interface", "snippets", FALSE);
    }
}

/*******************************************************************************
 * PROJECT MENU                                                                *
 ******************************************************************************/

G_MODULE_EXPORT
void on_menu_project_activate (GtkWidget *widget, void *user) {
    // TODO: perhaps use buffer to run pre compile check */

    if (g_active_editor == NULL) {
		gtk_widget_set_tooltip_text (GTK_WIDGET
					 (gui->menugui->menu_projcreate),
					_("This function requires an active document"));
		return;
	}

    if (!gummi_project_active()) {
        gtk_widget_set_sensitive (GTK_WIDGET
                                 (gui->menugui->menu_projopen), TRUE);
        // TODO we should probably have functions for calls like this:
        if (g_active_editor->filename != NULL) {
            gtk_widget_set_sensitive (GTK_WIDGET
                                 (gui->menugui->menu_projcreate), TRUE);
        }
        else {
			gtk_widget_set_tooltip_text (GTK_WIDGET
					 (gui->menugui->menu_projcreate),
					_("This function requires the current\n"
					  "active document to be saved. "));
		}
    }
    else {
        gtk_widget_set_sensitive (GTK_WIDGET
                                 (gui->menugui->menu_projclose), TRUE);
    }
}

G_MODULE_EXPORT
void on_menu_project_deselect (GtkWidget *widget, void *user) {
     gtk_widget_set_sensitive (GTK_WIDGET(
                               gui->menugui->menu_projcreate), FALSE);
     gtk_widget_set_sensitive (GTK_WIDGET(
                               gui->menugui->menu_projopen), FALSE);
     gtk_widget_set_sensitive (GTK_WIDGET(
                               gui->menugui->menu_projclose), FALSE);
}

G_MODULE_EXPORT
void on_menu_projcreate_activate (GtkWidget *widget, void *user) {

    gchar* filename = get_save_filename (TYPE_PROJECT);
    if (!filename) return;

    if (project_create_new (filename)) {
        projectgui_enable (gummi->project, gui->projectgui);
        projectgui_list_projfiles (gummi->project->projfile);
    }
}

G_MODULE_EXPORT
void on_menu_projopen_activate (GtkWidget *widget, void *user) {

    gchar* filename = get_open_filename (TYPE_PROJECT);
    if (!filename) return;

    if (project_open_existing (filename)) {
        statusbar_set_message (g_strdup_printf("Loading project %s", filename));
        projectgui_enable (gummi->project, gui->projectgui);
        projectgui_list_projfiles (gummi->project->projfile);
    }
    else {
        statusbar_set_message (g_strdup_printf("An error occurred while "
                                               "loading project %s", filename));
    }
    g_free (filename);
}

G_MODULE_EXPORT
void on_menu_projclose_activate (GtkWidget *widget, void *user) {

    if (!gummi->project->projfile) return;

    if (project_close ()) {
        projectgui_disable (gummi->project, gui->projectgui);
    }


}

/*******************************************************************************
 * HELP MENU                                                                   *
 ******************************************************************************/

G_MODULE_EXPORT
void on_menu_guide_activate (GtkWidget *widget, void *user) {
    GError *error = NULL;

    gtk_show_uri_on_window (GTK_WINDOW (gui->mainwindow),
                            C_PACKAGE_GUIDE, GDK_CURRENT_TIME, &error);

    if (error) {
        slog (L_ERROR, "Can't open user guide: %s\n", error->message);
    }
}

G_MODULE_EXPORT
void on_menu_about_activate (GtkWidget *widget, void *user) {
    GError* err = NULL;
    gchar* icon_file = g_build_filename (GUMMI_DATA, "icons", "gummi.png", NULL);
    GdkPixbuf* icon = gdk_pixbuf_new_from_file_at_size (icon_file, 80, 80, &err);
    g_free (icon_file);

    const gchar* developers[]  = {C_CREDITS_DEVELOPERS, NULL};
    const gchar* documenters[] = {C_CREDITS_DOCUMENTERS, NULL};
    const gchar* translators   = C_CREDITS_TRANSLATORS;

    GtkAboutDialog* dialog = GTK_ABOUT_DIALOG (gtk_about_dialog_new ());
    gtk_window_set_transient_for (GTK_WINDOW (dialog), gui->mainwindow);
    gtk_window_set_destroy_with_parent (GTK_WINDOW (dialog), TRUE);
    gtk_about_dialog_set_authors (dialog, developers);
    gtk_about_dialog_set_program_name (dialog, C_PACKAGE_NAME);
    gtk_about_dialog_set_version (dialog, C_PACKAGE_VERSION);
    gtk_about_dialog_set_website (dialog, C_PACKAGE_URL);
    gtk_about_dialog_set_copyright (dialog, C_PACKAGE_COPYRIGHT);
    gtk_about_dialog_set_license (dialog, C_PACKAGE_LICENSE);
    gtk_about_dialog_set_logo (dialog, icon);
    gtk_about_dialog_set_comments (dialog, C_PACKAGE_COMMENTS);
    gtk_about_dialog_set_translator_credits (dialog, translators);
    gtk_about_dialog_set_documenters (dialog, documenters);
    gtk_dialog_run (GTK_DIALOG (dialog));
    gtk_widget_destroy (GTK_WIDGET (dialog));
}
