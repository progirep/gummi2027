/**
 * @file   latex.c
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

#include "latex.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <gtk/gtk.h>
#include <glib.h>
#include <glib/gstdio.h>

#include "configfile.h"
#include "constants.h"
#include "editor.h"
#include "environment.h"
#include "external.h"
#include "gui/gui-preview.h"
#include "utils.h"

#include "compile/rubber.h"
#include "compile/latexmk.h"
#include "compile/texlive.h"

extern Gummi* gummi;

GuLatex* latex_init (void) {
    GuLatex* l = g_new0 (GuLatex, 1);
    l->compilelog = NULL;
    l->modified_since_compile = FALSE;

    l->tex_version = texlive_init ();
    rubber_init ();
    latexmk_init ();
    return l;
}



gboolean latex_method_active (gchar* method) {
    return config_value_as_str_equals ("Compile", "steps", method);
}

gchar* latex_update_workfile (GuEditor* ec) {
    gchar *text;

    text = editor_grab_buffer (ec);

    // bit of a dirty hack, but only write the buffer content when
    // there is not a recovery in progress, otherwise the workfile
    // will be overwritten with empty text
    if (!STR_EQU (text, "")) {
        utils_set_file_contents (ec->workfile, text, -1);
    }
    return text;
}

gchar* latex_set_compile_cmd (GuEditor* ec) {

    const gchar* method = config_get_string ("Compile", "steps");
    gchar* combined = NULL;
    gchar* texcmd = NULL;

    if (rubber_active()) {
        texcmd = rubber_get_command (method, ec->workfile);
    }
    else if (latexmk_active()) {
        texcmd = latexmk_get_command (method, ec->workfile, ec->basename);
    }
    else {
        texcmd = texlive_get_command (method, ec->workfile, ec->basename);
    }

    combined = g_strdup_printf("%s %s", C_TEXSEC, texcmd);
    g_free(texcmd);

    return combined;
}

gchar* latex_analyse_log (gchar* log, gchar* filename, gchar* basename) {
    /* Rubber does not post the pdftex compilation output to tty, so we will
     * have to open the log file and retrieve it I guess */
    if (rubber_active()) {
        gchar* logpath = NULL;
        if (filename == NULL) {
            logpath = g_strconcat (basename, ".log", NULL);
        }
        else {
            logpath = g_strconcat (C_TMPDIR, C_DIRSEP,
                                   g_path_get_basename(basename), ".log", NULL);
        }
        g_file_get_contents (logpath, &log, NULL, NULL);
    }
    return log;
}




void latex_analyse_errors (GuLatex* lc) {
    gchar* result = NULL;
    GError* err = NULL;
    GRegex* match_str = NULL;
    GMatchInfo* match_info;

    if (! (match_str = g_regex_new (":(\\d+):", G_REGEX_DOTALL, 0, &err))) {
        slog (L_ERROR, "g_regex_new (): %s\n", err->message);
        g_error_free (err);
        return;
    }

    if (lc->compilelog == NULL) printf("null\n");

    if (g_regex_match (match_str, lc->compilelog, 0, &match_info)) {
        gint count = 0;
        while (g_match_info_matches (match_info)) {
            if (count + 1 == BUFSIZ) break;
            result = g_match_info_fetch (match_info, 1);
            lc->errorlines[count++] = atoi (result);
            g_free (result);
            g_match_info_next (match_info, NULL);
        }
    }
    if (!lc->errorlines[0])
        lc->errorlines[0] = -1;
    g_match_info_free (match_info);
    g_regex_unref (match_str);
}

gboolean latex_update_pdffile (GuLatex* lc, GuEditor* ec) {
    static glong cerrors = 0;
    gchar* basename = ec->basename;
    gchar* filename = ec->filename;

    if (!lc->modified_since_compile) return cerrors == 0;

    const gchar* typesetter = config_get_string ("Compile", "typesetter");
    if (!external_exists (typesetter)) {
        // Set to default first detected typesetter
        config_set_string ("Compile", "typesetter", "pdflatex");
    }

    /* create compile command */
    gchar* curdir = g_path_get_dirname (ec->workfile);
    gchar *command = latex_set_compile_cmd (ec);

    g_free (lc->compilelog);
    memset (lc->errorlines, 0, BUFSIZ * sizeof(gint));

    /* run pdf compilation */
    Tuple2 cresult = utils_popen_r (command, curdir);
    cerrors = (glong)cresult.first;
    gchar* coutput = (gchar*)cresult.second;

    lc->compilelog = latex_analyse_log (coutput, filename, basename);
    lc->modified_since_compile = FALSE;

    /* find error line */
    if (cerrors && (g_utf8_strlen (lc->compilelog, -1) != 0)) {
        latex_analyse_errors (lc);
    }

    g_free (command);

    return cerrors == 0;
}

void latex_update_auxfile (GuEditor* ec) {
    gchar* dirname = g_path_get_dirname (ec->workfile);
    gchar* command = g_strdup_printf ("%s %s "
                                      "--draftmode "
                                      "-interaction=nonstopmode "
                                      "--output-directory=\"%s\" \"%s\"",
                                      C_TEXSEC,
                                      config_get_string ("Compile", "typesetter"),
                                      C_TMPDIR,
                                      ec->workfile);
    Tuple2 res = utils_popen_r (command, dirname);
    g_free (dirname);
    g_free (res.second);
    g_free (command);
}

int latex_remove_auxfile (GuEditor* ec) {
    gchar* auxfile = NULL;
    int res = -1;
    // TODO: merge this into function with several other instances.
    // for instance the lines in analyse_log
    if (ec->filename == NULL) {
        auxfile = g_strconcat (ec->basename, ".aux", NULL);
    }
    else {
        auxfile = g_strconcat (C_TMPDIR, C_DIRSEP,
                  g_path_get_basename(ec->basename), ".aux", NULL);
        }

    // TODO: extend for other build files
    if (g_file_test (auxfile, G_FILE_TEST_EXISTS)) {
        res = g_remove (auxfile);
    }
    g_free (auxfile);
    return res;
}

static gint remove_dir_contents_recursive (const gchar* dirpath, gboolean remove_self) {
    GDir* dir = g_dir_open (dirpath, 0, NULL);
    if (dir == NULL) {
        return -1;
    }

    gint removed = 0;
    const gchar* name = NULL;
    while ((name = g_dir_read_name (dir)) != NULL) {
        gchar* child = g_build_filename (dirpath, name, NULL);
        if (g_file_test (child, G_FILE_TEST_IS_SYMLINK)) {
            if (g_remove (child) == 0) removed++;
        } else if (g_file_test (child, G_FILE_TEST_IS_DIR)) {
            gint sub = remove_dir_contents_recursive (child, TRUE);
            if (sub > 0) removed += sub;
        } else {
            if (g_remove (child) == 0) removed++;
        }
        g_free (child);
    }
    g_dir_close (dir);

    if (remove_self) {
        if (g_rmdir (dirpath) == 0) removed++;
    }
    return removed;
}

gint latex_purge_cache (void) {
    gchar* tmpdir = C_TMPDIR;
    gint removed = 0;

    if (g_file_test (tmpdir, G_FILE_TEST_IS_DIR)) {
        removed = remove_dir_contents_recursive (tmpdir, FALSE);
    } else {
        g_mkdir_with_parents (tmpdir, DIR_PERMS);
    }

    g_free (tmpdir);
    return removed;
}

static gchar* resolve_latex_include_path (const gchar* raw_target,
                                          const gchar* main_dir,
                                          const gchar* current_dir) {
    gchar* trimmed = g_strdup (raw_target);
    g_strstrip (trimmed);

    if (trimmed[0] == '\0' || trimmed[0] == '\\') {
        g_free (trimmed);
        return NULL;
    }

    const gchar* base_dirs[2] = { main_dir, current_dir };
    gchar* found = NULL;
    gboolean has_tex_ext = g_str_has_suffix (trimmed, ".tex");

    if (g_path_is_absolute (trimmed)) {
        if (g_file_test (trimmed, G_FILE_TEST_IS_REGULAR)) {
            found = utils_canonical_path (trimmed);
        } else if (!has_tex_ext) {
            gchar* with_ext = g_strconcat (trimmed, ".tex", NULL);
            if (g_file_test (with_ext, G_FILE_TEST_IS_REGULAR)) {
                found = utils_canonical_path (with_ext);
            }
            g_free (with_ext);
        }
    } else {
        gint i;
        for (i = 0; i < 2 && found == NULL; i++) {
            if (base_dirs[i] == NULL) continue;
            if (i == 1 && STR_EQU (base_dirs[0], base_dirs[1])) continue;

            gchar* candidate = g_build_filename (base_dirs[i], trimmed, NULL);
            if (g_file_test (candidate, G_FILE_TEST_IS_REGULAR)) {
                found = utils_canonical_path (candidate);
            } else if (!has_tex_ext) {
                gchar* with_ext = g_strconcat (candidate, ".tex", NULL);
                if (g_file_test (with_ext, G_FILE_TEST_IS_REGULAR)) {
                    found = utils_canonical_path (with_ext);
                }
                g_free (with_ext);
            }
            g_free (candidate);
        }
    }

    g_free (trimmed);
    return found;
}

static gchar* strip_latex_comment (const gchar* line) {
    const gchar* p = line;
    while (*p != '\0') {
        if (*p == '\\' && *(p + 1) != '\0') {
            p += 2;
            continue;
        }
        if (*p == '%') {
            return g_strndup (line, p - line);
        }
        p++;
    }
    return g_strdup (line);
}

static void collect_included_files_recursive (const gchar* file_path,
                                              const gchar* main_dir,
                                              GRegex* regex,
                                              GHashTable* visited,
                                              GList** out_list) {
    gchar* content = NULL;
    GError* err = NULL;

    if (!g_file_get_contents (file_path, &content, NULL, &err)) {
        slog (L_WARNING, "Could not read '%s' while scanning includes: %s\n",
              file_path, err ? err->message : "unknown error");
        if (err) g_error_free (err);
        return;
    }

    gchar* current_dir = g_path_get_dirname (file_path);
    gchar** lines = g_strsplit (content, "\n", -1);
    gint i;

    for (i = 0; lines[i] != NULL; i++) {
        gchar* uncommented = strip_latex_comment (lines[i]);
        GMatchInfo* match_info = NULL;

        if (g_regex_match (regex, uncommented, 0, &match_info)) {
            while (g_match_info_matches (match_info)) {
                gchar* raw_target = g_match_info_fetch (match_info, 1);
                gchar* resolved = resolve_latex_include_path (raw_target,
                                                              main_dir,
                                                              current_dir);
                g_free (raw_target);

                if (resolved != NULL) {
                    if (!g_hash_table_contains (visited, resolved)) {
                        g_hash_table_add (visited, g_strdup (resolved));
                        *out_list = g_list_append (*out_list, resolved);
                        collect_included_files_recursive (resolved,
                                                          main_dir,
                                                          regex,
                                                          visited,
                                                          out_list);
                    } else {
                        g_free (resolved);
                    }
                }
                g_match_info_next (match_info, NULL);
            }
        }

        if (match_info) g_match_info_free (match_info);
        g_free (uncommented);
    }

    g_strfreev (lines);
    g_free (current_dir);
    g_free (content);
}

GList* latex_find_included_files (const gchar* main_file) {
    GList* includes = NULL;
    if (main_file == NULL) return NULL;

    gchar* canonical_main = utils_canonical_path (main_file);
    if (canonical_main == NULL) return NULL;

    GError* err = NULL;
    GRegex* regex = g_regex_new ("\\\\(?:input|include)\\s*\\{([^}]+)\\}",
                                 0, 0, &err);
    if (regex == NULL) {
        slog (L_ERROR, "g_regex_new (): %s\n", err ? err->message : "error");
        if (err) g_error_free (err);
        g_free (canonical_main);
        return NULL;
    }

    GHashTable* visited = g_hash_table_new_full (g_str_hash, g_str_equal,
                                                 g_free, NULL);
    g_hash_table_add (visited, g_strdup (canonical_main));

    gchar* main_dir = g_path_get_dirname (canonical_main);
    collect_included_files_recursive (canonical_main, main_dir, regex,
                                      visited, &includes);

    g_free (main_dir);
    g_hash_table_destroy (visited);
    g_regex_unref (regex);
    g_free (canonical_main);

    return includes;
}

void latex_ensure_cache_subdir (const gchar* main_file, const gchar* child_file) {
    if (main_file == NULL || child_file == NULL) return;

    gchar* main_dir = g_path_get_dirname (main_file);
    gchar* child_dir = g_path_get_dirname (child_file);
    gchar* main_prefix = g_strdup_printf ("%s%s", main_dir, C_DIRSEP);

    if (g_str_has_prefix (child_dir, main_prefix)) {
        const gchar* rel_dir = child_dir + strlen (main_prefix);
        if (rel_dir[0] != '\0') {
            gchar* tmpdir = C_TMPDIR;
            gchar* cache_sub = g_build_filename (tmpdir, rel_dir, NULL);
            if (!g_file_test (cache_sub, G_FILE_TEST_IS_DIR)) {
                g_mkdir_with_parents (cache_sub, DIR_PERMS);
            }
            g_free (cache_sub);
            g_free (tmpdir);
        }
    }

    g_free (main_prefix);
    g_free (child_dir);
    g_free (main_dir);
}

gboolean latex_precompile_check (gchar* editortext) {
    /* both documentclass and documentstyle appear to be valid.
     * http://pangea.stanford.edu/computing/unix/formatting/parts.php
     * TOD: Improve and add document scan tags and make compatible with
     * upcoming master/slave document system */

    // TODO: see issue #269

    gboolean class = utils_subinstr("\\documentclass", editortext, FALSE);
    gboolean style = utils_subinstr("\\documentstyle", editortext, FALSE);
    gboolean input = utils_subinstr("\\input", editortext, FALSE);

    return (class || style || input);
}

void latex_export_pdffile (GuLatex* lc, GuEditor* ec, const gchar* path,
        gboolean prompt_overrite) {
    gchar* savepath = NULL;
    GError* err = NULL;
    gint ret = 0;

    if (!STR_EQU (path + strlen (path) -4, ".pdf"))
        savepath = g_strdup_printf ("%s.pdf", path);
    else
        savepath = g_strdup (path);

    if (prompt_overrite && utils_path_exists (savepath)) {
        ret = utils_yes_no_dialog (_("The file already exists. Overwrite?"));
        if (GTK_RESPONSE_YES != ret) {
            g_free (savepath);
            return;
        }
    }
    if (!utils_copy_file (ec->pdffile, savepath, &err)) {
        slog (L_G_ERROR, _("Unable to export PDF file: %s\n"),
                            err->message);
        g_error_free (err);
    }

    g_free (savepath);
}

gboolean latex_run_makeindex (GuEditor* ec) {
    int retcode = 1;

    if (g_find_program_in_path ("makeindex")) {

        gchar* command = g_strdup_printf ("%s makeindex \"%s.idx\"",
                                          C_TEXSEC,
                                          g_path_get_basename(ec->basename));

        Tuple2 res = utils_popen_r (command, C_TMPDIR);
        retcode = (glong)res.first;
        g_free (command);
    }
    if (retcode == 0) return TRUE;
    return FALSE;
}

gboolean latex_can_synctex (void) {
    if (gummi->latex->tex_version >= 2008) {
        return TRUE;
    }
    return FALSE;
}


gboolean latex_use_synctex (void) {
    return (config_get_boolean ("Compile", "synctex") &&
            config_get_boolean ("Preview", "autosync"));
}

gboolean latex_use_shellescaping (void) {
    return config_get_boolean ("Compile", "shellescape");
}
