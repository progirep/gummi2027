/**
 * @file   motion.c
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

#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>

#ifndef WIN32
    #include <sys/types.h>
    #include <sys/wait.h>
#endif

#ifdef WIN32
    #include <windows.h>
#endif

#include <glib.h>
#include <gtk/gtk.h>

#include "configfile.h"
#include "editor.h"
#include "environment.h"
#include "gui/gui-main.h"
#include "gui/gui-preview.h"
#include "latex.h"
#include "snippets.h"
#include "utils.h"

extern GummiGui* gui;
extern Gummi* gummi;

/* Typesetter pid */
pid_t typesetter_pid = 0;

GuMotion* motion_init (void) {
    GuMotion* m = g_new0 (GuMotion, 1);

    m->key_press_timer = 0;
    g_mutex_init(&m->signal_mutex);
    g_mutex_init(&m->compile_mutex);
    g_mutex_init(&m->state_mutex);
    g_cond_init(&m->compile_cv);
    m->keep_running = FALSE;
    m->signal_pending = FALSE;
    m->pause = config_get_boolean ("Compile", "pause");
    m->is_compiling = FALSE;
    m->pending_rebuild = FALSE;
    m->needs_rebuild = FALSE;
    m->last_compile_error = FALSE;
    m->typesetter_pid = &typesetter_pid;

    return m;
}

void motion_start_compile_thread (GuMotion* m) {
    g_mutex_lock (&m->signal_mutex);
    m->keep_running = TRUE;
    m->signal_pending = FALSE;
    g_mutex_unlock (&m->signal_mutex);
    m->compile_thread = g_thread_new ("motion", motion_compile_thread, m);
}

void motion_stop_compile_thread (GuMotion* m) {
    L_F_DEBUG;
    if (m->compile_thread == NULL) return;

    g_mutex_lock (&m->signal_mutex);
    m->keep_running = FALSE;
    m->signal_pending = TRUE;
    g_cond_signal (&m->compile_cv);
    g_mutex_unlock (&m->signal_mutex);

    g_thread_join (m->compile_thread);
    m->compile_thread = NULL;
}

void motion_pause_compile_thread (GuMotion* m) {
    L_F_DEBUG;

    g_mutex_lock (&m->signal_mutex);
    m->pause = TRUE;
    m->signal_pending = TRUE;
    g_cond_signal (&m->compile_cv);
    g_mutex_unlock (&m->signal_mutex);
}

void motion_resume_compile_thread (GuMotion* m) {
    L_F_DEBUG;

    g_mutex_lock (&m->signal_mutex);
    m->pause = FALSE;
    m->signal_pending = TRUE;
    g_cond_signal (&m->compile_cv);
    g_mutex_unlock (&m->signal_mutex);
}

gboolean motion_is_paused (GuMotion* m) {
    if (m == NULL) return FALSE;
    g_mutex_lock (&m->signal_mutex);
    gboolean paused = m->pause;
    g_mutex_unlock (&m->signal_mutex);
    return paused;
}

void motion_kill_typesetter (GuMotion* m) {
    GPid pid = utils_take_typesetter_pid ();
    if (pid > 0) {
        /* Kill children spawned by typesetter command/script, don't know
         * how to do this programatically yet(glib doesn't not provides any
         * function for killing a process), so use pkill for now. For
         * win32 there's currently nothing we can do about it. */
#ifndef WIN32
        gchar* command = g_strdup_printf("pkill -15 -P %d", (int)pid);
        (void)system(command);
        g_free(command);

        /* Make sure typesetter command is terminated */
        if (kill(pid, 15) && errno != ESRCH) {
            slog(L_ERROR, "Could not kill process: %s\n",
                                    g_strerror(errno));
        }
#else
        if (!TerminateProcess(pid, 0)) {
            gchar *msg = g_win32_error_message(GetLastError());
            slog (L_ERROR, "Could not kill process: %s\n",
                                    msg ? msg : "(null)");
            g_free(msg);
        }

#endif

        slog(L_DEBUG, "Typesetter[pid=%d]: Killed\n", (int)pid);

        /* XXX: Ugly hack: delay compile signal */
        motion_start_timer (m);
    }
}

gboolean motion_do_compile (gpointer user) {
    L_F_DEBUG;
    GuMotion* mc = GU_MOTION (user);

    g_mutex_lock (&mc->signal_mutex);
    if (!mc->pause && mc->keep_running) {
        mc->signal_pending = TRUE;
        g_cond_signal (&mc->compile_cv);
    }
    g_mutex_unlock (&mc->signal_mutex);

    return (config_value_as_str_equals ("Compile", "scheme", "real_time"));
}

static void clear_compile_snapshot (GuEditor* snap) {
    g_free (snap->filename);
    g_free (snap->basename);
    g_free (snap->workfile);
    g_free (snap->pdffile);
    memset (snap, 0, sizeof (*snap));
}

gpointer motion_compile_thread (gpointer data) {
    L_F_DEBUG;
    GuMotion* mc = GU_MOTION (data);
    GuEditor* active = NULL;
    GuEditor* editor = NULL;
    GuLatex* latex = NULL;
    gboolean precompile_ok = FALSE;
    gboolean compile_ok = FALSE;
    gboolean rerun = FALSE;
    gboolean keep_running = TRUE;
    gboolean paused = FALSE;
    gchar *editortext = NULL;
    GuEditor snap;

    latex = gummi_get_latex ();

    while (TRUE) {
        g_mutex_lock (&mc->signal_mutex);
        while (!mc->signal_pending && mc->keep_running) {
            slog (L_DEBUG, "Compile thread sleeping...\n");
            g_cond_wait (&mc->compile_cv, &mc->signal_mutex);
        }
        slog (L_DEBUG, "Compile thread awoke.\n");
        mc->signal_pending = FALSE;
        keep_running = mc->keep_running;
        paused = mc->pause;
        g_mutex_unlock (&mc->signal_mutex);

        if (!keep_running) {
            g_mutex_lock (&mc->state_mutex);
            mc->is_compiling = FALSE;
            mc->pending_rebuild = FALSE;
            mc->needs_rebuild = FALSE;
            g_mutex_unlock (&mc->state_mutex);
            g_thread_exit (NULL);
        }

        if (paused) {
            continue;
        }

        g_mutex_lock (&mc->compile_mutex);

        gdk_threads_enter ();
        active = gummi_get_active_editor ();
        editor = tabmanager_get_compile_editor (active);
        if (!editor) {
            editor = active;
        }
        gdk_threads_leave ();

        if (!editor) {
            g_mutex_unlock (&mc->compile_mutex);
            continue;
        }

        g_mutex_lock (&mc->state_mutex);
        mc->is_compiling = TRUE;
        mc->pending_rebuild = FALSE;
        mc->needs_rebuild = FALSE;
        g_mutex_unlock (&mc->state_mutex);
        previewgui_schedule_status_update ();

        do {
            rerun = FALSE;

            g_mutex_lock (&mc->signal_mutex);
            keep_running = mc->keep_running;
            paused = mc->pause;
            g_mutex_unlock (&mc->signal_mutex);
            if (!keep_running || paused) {
                break;
            }

            memset (&snap, 0, sizeof (snap));
            gdk_threads_enter ();
            if (!tabmanager_has_editor (editor)) {
                gdk_threads_leave ();
                break;
            }
            editortext = latex_update_workfile_and_shadows (editor);
            precompile_ok = latex_precompile_check (editortext);
            g_free (editortext);
            snap.filename = g_strdup (editor->filename);
            snap.basename = g_strdup (editor->basename);
            snap.workfile = g_strdup (editor->workfile);
            snap.pdffile = g_strdup (editor->pdffile);
            gdk_threads_leave ();

            if (!precompile_ok) {
                g_mutex_lock (&mc->signal_mutex);
                keep_running = mc->keep_running;
                paused = mc->pause;
                g_mutex_unlock (&mc->signal_mutex);

                g_mutex_lock (&mc->state_mutex);
                mc->last_compile_error = TRUE;
                rerun = mc->needs_rebuild && !paused && keep_running;
                if (rerun) {
                    mc->needs_rebuild = FALSE;
                    mc->pending_rebuild = FALSE;
                    mc->is_compiling = TRUE;
                    latex->modified_since_compile = TRUE;
                } else {
                    mc->is_compiling = FALSE;
                    mc->pending_rebuild = FALSE;
                    mc->needs_rebuild = FALSE;
                }
                g_mutex_unlock (&mc->state_mutex);

                clear_compile_snapshot (&snap);
                if (keep_running) {
                    gdk_threads_add_idle (on_document_error, "document_error");
                    previewgui_schedule_status_update ();
                }
                continue;
            }

            compile_ok = latex_update_pdffile (latex, &snap);
            if (compile_ok) {
                latex_save_last_good_pdf (&snap);
            }
            clear_compile_snapshot (&snap);

            g_mutex_lock (&mc->signal_mutex);
            keep_running = mc->keep_running;
            paused = mc->pause;
            g_mutex_unlock (&mc->signal_mutex);

            g_mutex_lock (&mc->state_mutex);
            mc->last_compile_error = !compile_ok;
            rerun = mc->needs_rebuild && !paused && keep_running;
            if (rerun) {
                mc->needs_rebuild = FALSE;
                mc->pending_rebuild = FALSE;
                mc->is_compiling = TRUE;
                latex->modified_since_compile = TRUE;
            } else {
                mc->is_compiling = FALSE;
                mc->pending_rebuild = FALSE;
                mc->needs_rebuild = FALSE;
            }
            g_mutex_unlock (&mc->state_mutex);

            if (keep_running) {
                gdk_threads_add_idle (on_document_compiled, editor);
                previewgui_schedule_status_update ();
            }
        } while (rerun);

        g_mutex_lock (&mc->state_mutex);
        mc->is_compiling = FALSE;
        mc->pending_rebuild = FALSE;
        mc->needs_rebuild = FALSE;
        g_mutex_unlock (&mc->state_mutex);

        g_mutex_unlock (&mc->compile_mutex);

        g_mutex_lock (&mc->signal_mutex);
        keep_running = mc->keep_running;
        g_mutex_unlock (&mc->signal_mutex);
        if (!keep_running)
            g_thread_exit (NULL);

        previewgui_schedule_status_update ();
        continue;
    }
}

void motion_mark_dirty (GuMotion *mc) {
    gboolean schedule = FALSE;
    if (mc == NULL) return;

    g_mutex_lock (&mc->state_mutex);
    if (mc->is_compiling) {
        if (!mc->needs_rebuild) {
            mc->needs_rebuild = TRUE;
            schedule = TRUE;
        }
    } else if (!mc->pending_rebuild) {
        mc->pending_rebuild = TRUE;
        schedule = TRUE;
    }
    g_mutex_unlock (&mc->state_mutex);

    if (schedule) {
        previewgui_schedule_status_update ();
    }
}

void motion_reset_compile_state (GuMotion *mc) {
    if (mc == NULL) return;

    g_mutex_lock (&mc->state_mutex);
    mc->last_compile_error = FALSE;
    mc->pending_rebuild = FALSE;
    mc->needs_rebuild = FALSE;
    g_mutex_unlock (&mc->state_mutex);

    previewgui_schedule_status_update ();
}

void motion_get_compile_state (GuMotion *mc, gboolean* is_compiling,
                               gboolean* pending_rebuild,
                               gboolean* needs_rebuild,
                               gboolean* last_compile_error) {
    if (mc == NULL) {
        if (is_compiling) *is_compiling = FALSE;
        if (pending_rebuild) *pending_rebuild = FALSE;
        if (needs_rebuild) *needs_rebuild = FALSE;
        if (last_compile_error) *last_compile_error = FALSE;
        return;
    }
    g_mutex_lock (&mc->state_mutex);
    if (is_compiling) *is_compiling = mc->is_compiling;
    if (pending_rebuild) *pending_rebuild = mc->pending_rebuild;
    if (needs_rebuild) *needs_rebuild = mc->needs_rebuild;
    if (last_compile_error) *last_compile_error = mc->last_compile_error;
    g_mutex_unlock (&mc->state_mutex);
}

void motion_force_compile (GuMotion *mc) {
    /* sort-of signal to force a compile run after certain actions that
     * don't trigger the regular editor content change signals */
    gummi->latex->modified_since_compile = TRUE;
    motion_mark_dirty (mc);
    motion_do_compile (mc);
}

gboolean motion_idle_cb (gpointer user) {
    GU_MOTION(user)->key_press_timer = 0;
    if (gui->previewgui->preview_on_idle)
        motion_do_compile (GU_MOTION (user));
    return FALSE;
}

void motion_start_timer (GuMotion* mc) {
    motion_stop_timer (mc);
    mc->key_press_timer = g_timeout_add_seconds (
                                config_get_integer ("Compile", "timer"),
                                motion_idle_cb, mc);
}

void motion_stop_timer (GuMotion* mc) {
    if (mc->key_press_timer > 0) {
        g_source_remove (mc->key_press_timer);
        mc->key_press_timer = 0;
    }
}

gboolean on_key_press_cb (GtkWidget* widget, GdkEventKey* event, void* user) {
    if (!event->is_modifier) {
        motion_stop_timer (GU_MOTION (user));
    }
    if (config_get_boolean ("Interface", "snippets") &&
        snippets_key_press_cb (gummi_get_snippets (),
                               gummi_get_active_editor (), event))
        return TRUE;
    return FALSE;
}

gboolean on_key_release_cb (GtkWidget* widget, GdkEventKey* event, void* user) {
    if (!event->is_modifier) {
        motion_start_timer (GU_MOTION (user));
    }
    if (config_get_boolean ("Interface", "snippets") &&
        snippets_key_release_cb (gummi_get_snippets (),
                                 gummi_get_active_editor (), event))
        return TRUE;
    return FALSE;
}
