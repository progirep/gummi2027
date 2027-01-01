/**
 * @file   tabmanager.c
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

#include "tabmanager.h"
#include "environment.h"

extern Gummi* gummi;
extern GummiGui* gui;

static gboolean current_tab_replaceable (OpenAct act);

GuTabmanager* tabmanager_init (void) {
    GuTabmanager* tm = g_new0 (GuTabmanager, 1);

    tm->tabs = NULL;
    tm->active_editor = NULL;
    tm->active_tab = NULL;
    tm->loading_batch = FALSE;

    return tm;
}

void tabmanager_foreach_editor (GFunc func, gpointer user_data) {
    GList* tabs = g_tabs;
    while (tabs) {
        GList *next = tabs->next;
        (*func) (GU_TAB_CONTEXT (tabs->data)->editor, user_data);
        tabs = next;
    }
}

static gboolean current_tab_replaceable (OpenAct act) {
    if ((act == A_LOAD || act == A_LOAD_OPT))
        if (g_active_editor && !g_active_editor->filename)
            if (!editor_buffer_changed (g_active_editor))
                return TRUE;
    return FALSE;
}

gchar* tabmanager_get_tabname (GuTabContext* tc) {
    gchar* labeltext;
    gchar* filetext;
    gboolean modified;

    if (tc->editor->filename) {
        filetext = g_path_get_basename (tc->editor->filename);
    } else {
        filetext = g_strdup_printf (_("Unsaved Document %d"),
                                       tc->page->unsavednr);
    }

    modified = editor_buffer_changed (tc->editor);

    labeltext = g_strdup_printf ("%s%s", (modified? "*": ""), filetext);
    g_free (filetext);
    return labeltext;
}

gint tabmanager_remove_tab (GuTabContext* tab) {
    if (tab == NULL) return tabmanagergui_get_n_pages ();
    gint position = g_list_index (g_tabs, tab);
    gint total = tabmanagergui_get_n_pages ();

    if (total == 0 || position < 0) return total;

    g_tabs = g_list_remove (g_tabs, tab);
    if (total == 1) {
        tabmanager_set_active_tab (-1);
    } else {
        gint next_pos = (position >= total - 1) ? (total - 2) : position;
        tabmanager_set_active_tab (next_pos);
    }

    editor_destroy (tab->editor);
    gtk_notebook_remove_page (g_tabnotebook, position);
    g_free (tab->page);
    g_free (tab);
    return (total - 1); // return number of remaining tabs
}

/*--------------------------------------------------------------------------*/


void tabmanager_set_active_tab (int position) {
    if (position < 0) {
        g_active_tab = NULL;
        g_active_editor = NULL;
    } else {
        GuTabContext* tc = GU_TAB_CONTEXT (g_list_nth_data (g_tabs, position));
        if (tc != NULL) {
            g_active_tab = tc;
            g_active_editor = tc->editor;
        } else {
            g_active_tab = NULL;
            g_active_editor = NULL;
        }
    }
}


void tabmanager_create_tab (OpenAct act, const gchar* filename, gchar* opt) {
    gint pos = 0;

    GuEditor* editor = gummi_new_environment (filename);

    if (current_tab_replaceable (act)) {
        pos = tabmanagergui_replace_page (g_active_tab, editor);
    }
    else {
        GuTabContext* tc = g_new0(GuTabContext, 1);
        tc->editor = editor;
        g_tabs = g_list_append(g_tabs, tc);
        pos = tabmanagergui_create_page (tc, tc->editor);
        tabmanagergui_set_current_page (pos);
    }

    tabmanager_set_active_tab (pos);

    if (iofunctions_has_swapfile (filename)) {
        gui_recovery_mode_enable (g_active_tab, filename);
        // signal handles tabmanager_set_content in this case..
    }
    else {
        tabmanager_set_content (act, filename, opt);
    }

    gui_set_filename_display (g_active_tab, TRUE, TRUE);
    add_to_recent_list (editor->filename);

    if (!gummi->tabmanager->loading_batch) {
        previewgui_reset (gui->previewgui);
    }

    if (gui != NULL && gui->git_diff_rev != NULL) {
        editor_apply_gitdiff (editor, gui->git_diff_repo, gui->git_diff_rev);
    }
}

void tabmanager_set_content (OpenAct act, const gchar* filename, gchar* opt) {
    // Loads the appropriate content in the editor. Separated from
    // tab creation function to allow calling it from recovery mode
    switch (act) {
        case A_NONE:
            break;
        case A_DEFAULT:
            iofunctions_load_default_text (FALSE);
            break;
        case A_LOAD:
            iofunctions_load_file (gummi->io, filename);
            break;
        case A_LOAD_OPT:
            iofunctions_load_file (gummi->io, opt);
            break;
        default:
            slog(L_FATAL, "can't happen bug\n");
    }
}

void tabmanager_update_tab (const gchar* filename) {
    /* this function is called when the document is saved. no new editor
     * or tab object has to be initialised, but we'll need a fileinfo env
     * to match the new filename and its location and a gui update*/

    gui_set_filename_display (g_active_tab, TRUE, TRUE);

    editor_fileinfo_update (g_active_tab->editor, filename);
    editor_invalidate_gitdiff_cache (g_active_tab->editor);

    // Add full filepath to recent list
    add_to_recent_list (g_active_tab->editor->filename);

    if (gui != NULL && gui->git_diff_rev != NULL) {
        editor_apply_gitdiff (g_active_tab->editor,
                              gui->git_diff_repo,
                              gui->git_diff_rev);
    }

    slog (L_INFO, "Environment updated for %s\n",
            g_active_tab->editor->filename);
    previewgui_reset (gui->previewgui);
}

gboolean tabmanager_has_tabs (void) {
    if (g_list_length (g_tabs) == 0) {
        if (g_active_editor != NULL) {
            slog (L_ERROR, "Something went terribly wrong in has_tabs\n");
        }
        return FALSE;
    }
    return TRUE;
}

gboolean tabmanager_has_editor (GuEditor* editor) {
    if (editor == NULL || gummi == NULL || gummi->tabmanager == NULL) {
        return FALSE;
    }
    GList* it;
    for (it = g_tabs; it != NULL; it = it->next) {
        GuTabContext* tc = GU_TAB_CONTEXT (it->data);
        if (tc != NULL && tc->editor == editor) {
            return TRUE;
        }
    }
    return FALSE;
}

gint tabmanager_find_tab_by_filename (const gchar* filename) {
    if (filename == NULL) return -1;

    gchar* target = utils_canonical_path (filename);
    if (target == NULL) return -1;

    GList* tabs = g_tabs;
    gint index = 0;
    while (tabs != NULL) {
        GuEditor* ec = GU_TAB_CONTEXT (tabs->data)->editor;
        if (ec != NULL) {
            if (ec->filename != NULL) {
                gchar* ec_canon = utils_canonical_path (ec->filename);
                gboolean match = STR_EQU (ec_canon, target);
                g_free (ec_canon);
                if (match) {
                    g_free (target);
                    return index;
                }
            }
            if (ec->workfile != NULL) {
                gchar* wf_canon = utils_canonical_path (ec->workfile);
                gboolean match = STR_EQU (wf_canon, target);
                g_free (wf_canon);
                if (match) {
                    g_free (target);
                    return index;
                }
            }
        }
        tabs = tabs->next;
        index++;
    }

    g_free (target);
    return -1;
}

GuEditor* tabmanager_get_compile_editor (GuEditor* editor) {
    if (editor == NULL) return NULL;
    if (editor->rootfile == NULL) return editor;

    gint pos = tabmanager_find_tab_by_filename (editor->rootfile);
    if (pos >= 0) {
        GuTabContext* tc = GU_TAB_CONTEXT (g_list_nth_data (g_tabs, pos));
        if (tc != NULL && tc->editor != NULL) {
            return tc->editor;
        }
    }
    return editor;
}

gboolean tabmanager_check_exists (const gchar* filename) {
    return (tabmanager_find_tab_by_filename (filename) >= 0);
}
