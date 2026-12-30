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
#include "tabmanager.h"

extern Gummi* gummi;

static gchar* resolve_latex_include_path (const gchar* raw_target,
                                          const gchar* main_dir,
                                          const gchar* current_dir);
static gchar* strip_latex_comment (const gchar* line);
static gint remove_dir_contents_recursive (const gchar* dirpath, gboolean remove_self);

GuLatex* latex_init (void) {
    GuLatex* l = g_new0 (GuLatex, 1);
    l->compilelog = NULL;
    l->modified_since_compile = FALSE;
    l->last_cerrors = 0;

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

gchar* latex_get_last_good_pdf (GuEditor* ec) {
    if (ec == NULL || ec->pdffile == NULL) return NULL;
    if (g_str_has_suffix (ec->pdffile, ".pdf")) {
        gchar* stem = g_strndup (ec->pdffile, strlen (ec->pdffile) - 4);
        gchar* res = g_strconcat (stem, ".lastgood.pdf", NULL);
        g_free (stem);
        return res;
    }
    return g_strconcat (ec->pdffile, ".lastgood.pdf", NULL);
}

static gchar* latex_get_synctex_path_for_pdf (const gchar* pdf_path) {
    if (pdf_path == NULL) return NULL;
    if (g_str_has_suffix (pdf_path, ".pdf")) {
        gchar* stem = g_strndup (pdf_path, strlen (pdf_path) - 4);
        gchar* res = g_strconcat (stem, ".synctex.gz", NULL);
        g_free (stem);
        return res;
    }
    return g_strconcat (pdf_path, ".synctex.gz", NULL);
}

gchar* latex_get_cache_dir_for_file (const gchar* filename) {
    gchar* tmpdir = C_TMPDIR;
    if (filename == NULL) {
        return tmpdir;
    }

    gchar* canon = utils_canonical_path (filename);
    if (canon == NULL) {
        return tmpdir;
    }

    gchar* dir = g_path_get_dirname (canon);
    gchar* md5 = g_compute_checksum_for_string (G_CHECKSUM_MD5, dir, -1);
    gchar* short_hash = g_strndup (md5, 12);
    gchar* subname = g_strconcat ("doc_", short_hash, NULL);
    gchar* cachedir = g_build_filename (tmpdir, subname, NULL);

    g_free (subname);
    g_free (short_hash);
    g_free (md5);
    g_free (dir);
    g_free (canon);
    g_free (tmpdir);
    return cachedir;
}

gchar* latex_get_cache_dir (GuEditor* ec) {
    if (ec != NULL && ec->pdffile != NULL) {
        return g_path_get_dirname (ec->pdffile);
    }
    if (ec != NULL && ec->filename != NULL) {
        return latex_get_cache_dir_for_file (ec->filename);
    }
    return C_TMPDIR;
}

static gboolean copy_file_to_tmp (const gchar* src, const gchar* dest, gchar** out_tmp) {
    if (src == NULL || dest == NULL || out_tmp == NULL) return FALSE;
    *out_tmp = NULL;
    if (!g_file_test (src, G_FILE_TEST_IS_REGULAR)) return FALSE;

    gchar* tmp = g_strconcat (dest, ".tmp", NULL);
    GError* err = NULL;
    if (!utils_copy_file (src, tmp, &err)) {
        slog (L_WARNING, "Could not copy '%s' to '%s': %s\n",
              src, tmp, err ? err->message : "unknown error");
        if (err) g_error_free (err);
        g_remove (tmp);
        g_free (tmp);
        return FALSE;
    }
    *out_tmp = tmp;
    return TRUE;
}

gboolean latex_save_last_good_pdf (GuEditor* ec) {
    if (ec == NULL || ec->pdffile == NULL) return FALSE;

    gchar* last_good_pdf = latex_get_last_good_pdf (ec);
    gchar* src_sync = latex_get_synctex_path_for_pdf (ec->pdffile);
    gchar* dst_sync = latex_get_synctex_path_for_pdf (last_good_pdf);

    gchar* tmp_pdf = NULL;
    gchar* tmp_sync = NULL;
    gboolean ok = copy_file_to_tmp (ec->pdffile, last_good_pdf, &tmp_pdf);
    gboolean sync_ok = FALSE;
    if (ok && src_sync != NULL && dst_sync != NULL &&
        g_file_test (src_sync, G_FILE_TEST_IS_REGULAR)) {
        sync_ok = copy_file_to_tmp (src_sync, dst_sync, &tmp_sync);
    }

    /* Perform both renames back-to-back to minimize any PDF/SyncTeX mismatch window */
    if (ok && tmp_pdf != NULL) {
        if (g_rename (tmp_pdf, last_good_pdf) != 0) {
            slog (L_WARNING, "Could not rename '%s' to '%s'\n",
                  tmp_pdf, last_good_pdf);
            g_remove (tmp_pdf);
            ok = FALSE;
        }
    }
    if (ok && sync_ok && tmp_sync != NULL) {
        if (g_rename (tmp_sync, dst_sync) != 0) {
            slog (L_WARNING, "Could not rename '%s' to '%s'\n",
                  tmp_sync, dst_sync);
            g_remove (tmp_sync);
        }
    } else if (tmp_sync != NULL) {
        g_remove (tmp_sync);
    }

    g_free (tmp_sync);
    g_free (tmp_pdf);
    g_free (src_sync);
    g_free (dst_sync);
    g_free (last_good_pdf);
    return ok;
}

gchar* latex_get_shadow_dir (GuEditor* root) {
    if (root == NULL || root->filename == NULL) return NULL;
    gchar* canon = utils_canonical_path (root->filename);
    if (canon == NULL) return NULL;

    gchar* hash = g_compute_checksum_for_string (G_CHECKSUM_MD5, canon, -1);
    gchar* tmpdir = C_TMPDIR;
    gchar* shadow_dir = g_build_filename (tmpdir, "shadow", hash, NULL);

    g_free (tmpdir);
    g_free (hash);
    g_free (canon);
    return shadow_dir;
}

void latex_remove_shadow_dir (GuEditor* root) {
    gchar* shadow_dir = latex_get_shadow_dir (root);
    if (shadow_dir != NULL) {
        if (g_file_test (shadow_dir, G_FILE_TEST_IS_DIR)) {
            remove_dir_contents_recursive (shadow_dir, TRUE);
        }
        g_free (shadow_dir);
    }
}

static gchar* ext_shadow_id_for_dir (const gchar* dir_path) {
    gchar* md5 = g_compute_checksum_for_string (G_CHECKSUM_MD5, dir_path, -1);
    gchar* short_id = g_strndup (md5, 12);
    g_free (md5);
    return short_id;
}

gchar* latex_get_shadow_path (GuEditor* root, const gchar* child_filename) {
    if (root == NULL || root->filename == NULL || child_filename == NULL) {
        return NULL;
    }

    gchar* main_canon = utils_canonical_path (root->filename);
    gchar* child_canon = utils_canonical_path (child_filename);
    if (main_canon == NULL || child_canon == NULL) {
        g_free (main_canon);
        g_free (child_canon);
        return NULL;
    }

    gchar* main_dir = g_path_get_dirname (main_canon);
    gchar* prefix = g_strdup_printf ("%s%s", main_dir, C_DIRSEP);
    gchar* shadow_dir = latex_get_shadow_dir (root);
    gchar* result = NULL;

    if (shadow_dir != NULL) {
        if (g_str_has_prefix (child_canon, prefix)) {
            const gchar* rel = child_canon + strlen (prefix);
            if (rel[0] != '\0') {
                result = g_build_filename (shadow_dir, rel, NULL);
            }
        } else {
            gchar* child_dir = g_path_get_dirname (child_canon);
            gchar* child_base = g_path_get_basename (child_canon);
            gchar* ext_id = ext_shadow_id_for_dir (child_dir);
            result = g_build_filename (shadow_dir, "_ext", ext_id, child_base, NULL);
            g_free (ext_id);
            g_free (child_base);
            g_free (child_dir);
        }
        g_free (shadow_dir);
    }

    g_free (prefix);
    g_free (main_dir);
    g_free (child_canon);
    g_free (main_canon);
    return result;
}

gchar* latex_map_shadow_to_source (GuEditor* root, const gchar* path) {
    if (root == NULL || root->filename == NULL || path == NULL) return NULL;

    gchar* shadow_dir = latex_get_shadow_dir (root);
    if (shadow_dir == NULL) return NULL;

    gchar* canon_path = utils_canonical_path (path);
    gchar* shadow_prefix = g_strdup_printf ("%s%s", shadow_dir, C_DIRSEP);
    gchar* mapped = NULL;

    if (canon_path != NULL && g_str_has_prefix (canon_path, shadow_prefix)) {
        const gchar* rel = canon_path + strlen (shadow_prefix);
        if (g_str_has_prefix (rel, "_ext" C_DIRSEP)) {
            const gchar* after_ext = rel + strlen ("_ext" C_DIRSEP);
            const gchar* slash = strchr (after_ext, G_DIR_SEPARATOR);
            if (slash != NULL && slash[1] != '\0') {
                gchar* ext_id = g_strndup (after_ext, slash - after_ext);
                gchar* origin_file = g_build_filename (shadow_dir, "_ext", ext_id, ".origin", NULL);
                gchar* origin_dir = NULL;
                if (g_file_get_contents (origin_file, &origin_dir, NULL, NULL)) {
                    g_strstrip (origin_dir);
                    if (origin_dir[0] != '\0') {
                        gchar* joined = g_build_filename (origin_dir, slash + 1, NULL);
                        mapped = utils_canonical_path (joined);
                        g_free (joined);
                    }
                    g_free (origin_dir);
                }
                g_free (origin_file);
                g_free (ext_id);
            }
        } else {
            gchar* main_canon = utils_canonical_path (root->filename);
            if (main_canon != NULL && rel[0] != '\0') {
                gchar* main_dir = g_path_get_dirname (main_canon);
                gchar* joined = g_build_filename (main_dir, rel, NULL);
                mapped = utils_canonical_path (joined);
                g_free (joined);
                g_free (main_dir);
            }
            g_free (main_canon);
        }
    }

    g_free (shadow_prefix);
    g_free (canon_path);
    g_free (shadow_dir);
    return mapped;
}

/* Rewrite \input/\include targets for dirty shadowed files while preserving
 * line numbers 1:1 and skipping LaTeX % comments.
 *  - Strips leading "./" when the target matches an in-tree dirty shadow.
 *  - Rewrites external dirty targets (outside main_dir) to _ext/<id>/<base>. */
static gchar* normalize_include_targets (const gchar* text,
                                         const gchar* main_dir,
                                         const gchar* current_dir,
                                         GHashTable* dirty_rel_targets,
                                         GHashTable* dirty_ext_targets) {
    if (text == NULL) return g_strdup ("");
    gboolean has_rel = (dirty_rel_targets != NULL && g_hash_table_size (dirty_rel_targets) > 0);
    gboolean has_ext = (dirty_ext_targets != NULL && g_hash_table_size (dirty_ext_targets) > 0);
    if (!has_rel && !has_ext) {
        return g_strdup (text);
    }

    GError* err = NULL;
    GRegex* regex = g_regex_new ("(\\\\(?:input|include)\\s*\\{\\s*)([^}]+)(\\})",
                                 0, 0, &err);
    if (regex == NULL) {
        if (err) g_error_free (err);
        return g_strdup (text);
    }

    GString* out = g_string_sized_new (strlen (text) + 16);
    gchar** lines = g_strsplit (text, "\n", -1);
    gint i;

    for (i = 0; lines[i] != NULL; i++) {
        if (i > 0) g_string_append_c (out, '\n');

        const gchar* line = lines[i];
        gchar* code_part = strip_latex_comment (line);
        gsize code_len = strlen (code_part);
        GMatchInfo* mi = NULL;

        if (!g_regex_match (regex, code_part, 0, &mi)) {
            g_string_append (out, line);
            if (mi) g_match_info_free (mi);
            g_free (code_part);
            continue;
        }

        gint pos = 0;
        while (g_match_info_matches (mi)) {
            gint s_all = 0, e_all = 0;
            gint s_tgt = 0, e_tgt = 0;
            g_match_info_fetch_pos (mi, 0, &s_all, &e_all);
            g_match_info_fetch_pos (mi, 2, &s_tgt, &e_tgt);

            g_string_append_len (out, code_part + pos, s_all - pos);

            gchar* raw_target = g_strndup (code_part + s_tgt, e_tgt - s_tgt);
            gchar* trimmed = g_strdup (raw_target);
            g_strstrip (trimmed);
            gboolean replaced = FALSE;

            if (has_rel && g_str_has_prefix (trimmed, "./")) {
                const gchar* stripped = trimmed + 2;
                gchar* with_tex = g_str_has_suffix (stripped, ".tex")
                                  ? g_strdup (stripped)
                                  : g_strconcat (stripped, ".tex", NULL);
                if (g_hash_table_contains (dirty_rel_targets, stripped) ||
                    g_hash_table_contains (dirty_rel_targets, with_tex)) {
                    gchar* prefix = g_match_info_fetch (mi, 1);
                    gchar* suffix = g_match_info_fetch (mi, 3);
                    g_string_append (out, prefix);
                    g_string_append (out, stripped);
                    g_string_append (out, suffix);
                    g_free (prefix);
                    g_free (suffix);
                    replaced = TRUE;
                }
                g_free (with_tex);
            }

            if (!replaced && has_ext && main_dir != NULL) {
                gchar* resolved = resolve_latex_include_path (trimmed, main_dir,
                                                              current_dir ? current_dir : main_dir);
                if (resolved != NULL) {
                    const gchar* ext_rel = g_hash_table_lookup (dirty_ext_targets, resolved);
                    if (ext_rel != NULL) {
                        gchar* prefix = g_match_info_fetch (mi, 1);
                        gchar* suffix = g_match_info_fetch (mi, 3);
                        g_string_append (out, prefix);
                        g_string_append (out, ext_rel);
                        g_string_append (out, suffix);
                        g_free (prefix);
                        g_free (suffix);
                        replaced = TRUE;
                    }
                    g_free (resolved);
                }
            }

            if (!replaced) {
                g_string_append_len (out, code_part + s_all, e_all - s_all);
            }

            g_free (trimmed);
            g_free (raw_target);

            pos = e_all;
            g_match_info_next (mi, NULL);
        }
        g_string_append (out, code_part + pos);
        /* Append untouched comment suffix (if any) */
        if (strlen (line) > code_len) {
            g_string_append (out, line + code_len);
        }
        g_match_info_free (mi);
        g_free (code_part);
    }

    g_strfreev (lines);
    g_regex_unref (regex);
    return g_string_free (out, FALSE);
}

typedef struct {
    gchar* shadow_path;
    gchar* child_dir;
    gchar* text;
} DirtyShadowItem;

gchar* latex_update_workfile_and_shadows (GuEditor* root) {
    if (root == NULL) return g_strdup ("");

    gchar* root_text = editor_grab_buffer (root);
    GHashTable* dirty_rel = g_hash_table_new_full (g_str_hash, g_str_equal,
                                                   g_free, NULL);
    GHashTable* dirty_ext = g_hash_table_new_full (g_str_hash, g_str_equal,
                                                   g_free, g_free);
    GList* dirty_shadows = NULL;
    gchar* main_canon = NULL;
    gchar* main_dir = NULL;
    gchar* main_prefix = NULL;

    if (root->filename != NULL) {
        main_canon = utils_canonical_path (root->filename);
        if (main_canon != NULL) {
            main_dir = g_path_get_dirname (main_canon);
            main_prefix = g_strdup_printf ("%s%s", main_dir, C_DIRSEP);
        }
    }

    if (main_canon != NULL && gummi != NULL && gummi->tabmanager != NULL) {
        GList* tabs = g_tabs;
        for (; tabs != NULL; tabs = tabs->next) {
            GuTabContext* tc = GU_TAB_CONTEXT (tabs->data);
            GuEditor* ec = tc ? tc->editor : NULL;
            if (ec == NULL || ec == root || ec->filename == NULL || ec->rootfile == NULL) {
                continue;
            }

            /* Compare canonical rootfile directly instead of O(N^2) tab scans */
            gchar* ec_root_canon = utils_canonical_path (ec->rootfile);
            gboolean belongs = STR_EQU (ec_root_canon, main_canon);
            g_free (ec_root_canon);
            if (!belongs) continue;

            latex_ensure_cache_subdir (root->filename, ec->filename);

            gchar* shadow_path = latex_get_shadow_path (root, ec->filename);
            if (shadow_path == NULL) continue;

            if (editor_buffer_changed (ec)) {
                gchar* child_canon = utils_canonical_path (ec->filename);
                gchar* child_dir = (child_canon != NULL) ? g_path_get_dirname (child_canon) : NULL;
                if (child_canon != NULL) {
                    if (g_str_has_prefix (child_canon, main_prefix)) {
                        g_hash_table_add (dirty_rel,
                                          g_strdup (child_canon + strlen (main_prefix)));
                    } else {
                        gchar* child_base = g_path_get_basename (child_canon);
                        gchar* ext_id = ext_shadow_id_for_dir (child_dir);
                        gchar* ext_rel = g_build_filename ("_ext", ext_id, child_base, NULL);
                        gchar* shadow_parent = g_path_get_dirname (shadow_path);
                        gchar* origin_file = g_build_filename (shadow_parent, ".origin", NULL);
                        g_mkdir_with_parents (shadow_parent, DIR_PERMS);
                        utils_set_file_contents (origin_file, child_dir, -1);
                        g_free (origin_file);
                        g_free (shadow_parent);
                        g_hash_table_replace (dirty_ext, g_strdup (child_canon), ext_rel);
                        g_free (ext_id);
                        g_free (child_base);
                    }
                    g_free (child_canon);
                }

                DirtyShadowItem* item = g_new0 (DirtyShadowItem, 1);
                item->shadow_path = shadow_path;
                item->child_dir = child_dir;
                item->text = editor_grab_buffer (ec);
                dirty_shadows = g_list_append (dirty_shadows, item);
            } else {
                if (g_file_test (shadow_path, G_FILE_TEST_EXISTS)) {
                    g_remove (shadow_path);
                }
                g_free (shadow_path);
            }
        }
    }

    /* Write dirty shadow buffers */
    GList* it;
    for (it = dirty_shadows; it != NULL; it = it->next) {
        DirtyShadowItem* item = (DirtyShadowItem*)it->data;
        gchar* shadow_parent = g_path_get_dirname (item->shadow_path);
        g_mkdir_with_parents (shadow_parent, DIR_PERMS);
        g_free (shadow_parent);

        gchar* normalized = normalize_include_targets (item->text, main_dir,
                                                       item->child_dir,
                                                       dirty_rel, dirty_ext);
        utils_set_file_contents (item->shadow_path, normalized, -1);
        g_free (normalized);
        g_free (item->text);
        g_free (item->child_dir);
        g_free (item->shadow_path);
        g_free (item);
    }
    g_list_free (dirty_shadows);

    /* Write root workfile; allow writing empty buffer when user edited it */
    if (!STR_EQU (root_text, "") || editor_buffer_changed (root)) {
        gchar* normalized_root = normalize_include_targets (root_text, main_dir,
                                                            main_dir, dirty_rel,
                                                            dirty_ext);
        utils_set_file_contents (root->workfile, normalized_root, -1);
        g_free (normalized_root);
    }

    g_hash_table_destroy (dirty_ext);
    g_hash_table_destroy (dirty_rel);
    g_free (main_prefix);
    g_free (main_dir);
    g_free (main_canon);
    return root_text;
}

gchar* latex_set_compile_cmd (GuEditor* ec) {

    const gchar* method = config_get_string ("Compile", "steps");
    gchar* combined = NULL;
    gchar* texcmd = NULL;
    gchar* cachedir = latex_get_cache_dir (ec);

    if (rubber_active()) {
        texcmd = rubber_get_command (method, ec->workfile, cachedir);
    }
    else if (latexmk_active()) {
        texcmd = latexmk_get_command (method, ec->workfile, ec->basename, cachedir);
    }
    else {
        texcmd = texlive_get_command (method, ec->workfile, ec->basename, cachedir);
    }

    gchar* shadow_dir = latex_get_shadow_dir (ec);
    if (shadow_dir != NULL && g_file_test (shadow_dir, G_FILE_TEST_IS_DIR)) {
        const gchar* existing = g_getenv ("TEXINPUTS");
        gchar* texinputs_val = NULL;
        if (existing != NULL && existing[0] != '\0') {
            texinputs_val = g_strdup_printf ("%s:%s:", shadow_dir, existing);
        } else {
            texinputs_val = g_strdup_printf ("%s:", shadow_dir);
        }
        gchar* quoted_val = g_shell_quote (texinputs_val);
        combined = g_strdup_printf ("%s TEXINPUTS=%s %s",
                                    C_TEXSEC, quoted_val, texcmd);
        g_free (quoted_val);
        g_free (texinputs_val);
    } else {
        combined = g_strdup_printf ("%s %s", C_TEXSEC, texcmd);
    }

    g_free (cachedir);
    g_free (shadow_dir);
    g_free (texcmd);

    return combined;
}

static gchar* latex_analyse_log (gchar* log, gchar* filename, gchar* basename,
                                 const gchar* cachedir) {
    /* Rubber does not post the pdftex compilation output to tty, so we will
     * have to open the log file and retrieve it I guess */
    if (rubber_active()) {
        gchar* logpath = NULL;
        if (filename == NULL) {
            logpath = g_strconcat (basename, ".log", NULL);
        }
        else {
            gchar* base = g_path_get_basename (basename);
            gchar* dir = (cachedir != NULL) ? g_strdup (cachedir) : C_TMPDIR;
            logpath = g_strconcat (dir, C_DIRSEP, base, ".log", NULL);
            g_free (dir);
            g_free (base);
        }
        gchar* file_log = NULL;
        if (g_file_get_contents (logpath, &file_log, NULL, NULL)) {
            g_free (log);
            log = file_log;
        }
        g_free (logpath);
    }
    return log;
}




void latex_analyse_errors (GuLatex* lc) {
    gchar* result = NULL;
    GError* err = NULL;
    GRegex* match_str = NULL;
    GMatchInfo* match_info = NULL;

    if (lc == NULL || lc->compilelog == NULL) {
        return;
    }

    if (! (match_str = g_regex_new (":(\\d+):", G_REGEX_DOTALL, 0, &err))) {
        slog (L_ERROR, "g_regex_new (): %s\n", err->message);
        g_error_free (err);
        return;
    }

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
    gchar* basename = ec->basename;
    gchar* filename = ec->filename;

    if (!lc->modified_since_compile) return lc->last_cerrors == 0;

    const gchar* typesetter = config_get_string ("Compile", "typesetter");
    if (!external_exists (typesetter)) {
        // Set to default first detected typesetter
        config_set_string ("Compile", "typesetter", "pdflatex");
    }

    /* create compile command */
    gchar* curdir = g_path_get_dirname (ec->workfile);
    gchar* cachedir = latex_get_cache_dir (ec);
    gchar* command = latex_set_compile_cmd (ec);

    g_free (lc->compilelog);
    lc->compilelog = NULL;
    memset (lc->errorlines, 0, BUFSIZ * sizeof(gint));

    /* run pdf compilation */
    Tuple2 cresult = utils_popen_r (command, curdir);
    lc->last_cerrors = (glong)cresult.first;
    gchar* coutput = (gchar*)cresult.second;

    lc->compilelog = latex_analyse_log (coutput, filename, basename, cachedir);
    lc->modified_since_compile = FALSE;

    /* find error line */
    if (lc->last_cerrors) {
        if (lc->compilelog != NULL && g_utf8_strlen (lc->compilelog, -1) != 0) {
            latex_analyse_errors (lc);
        }
        if (!lc->errorlines[0]) {
            lc->errorlines[0] = -1;
        }
    }

    g_free (cachedir);
    g_free (curdir);
    g_free (command);

    return lc->last_cerrors == 0;
}

void latex_update_auxfile (GuEditor* ec) {
    gchar* dirname = g_path_get_dirname (ec->workfile);
    gchar* cachedir = latex_get_cache_dir (ec);
    gchar* command = g_strdup_printf ("%s %s "
                                      "--draftmode "
                                      "-interaction=nonstopmode "
                                      "--output-directory=\"%s\" \"%s\"",
                                      C_TEXSEC,
                                      config_get_string ("Compile", "typesetter"),
                                      cachedir,
                                      ec->workfile);
    Tuple2 res = utils_popen_r (command, dirname);
    g_free (cachedir);
    g_free (dirname);
    g_free (res.second);
    g_free (command);
}

int latex_remove_auxfile (GuEditor* ec) {
    gchar* auxfile = NULL;
    int res = -1;
    if (ec->filename == NULL) {
        auxfile = g_strconcat (ec->basename, ".aux", NULL);
    }
    else {
        gchar* cachedir = latex_get_cache_dir (ec);
        gchar* base = g_path_get_basename (ec->basename);
        auxfile = g_strconcat (cachedir, C_DIRSEP, base, ".aux", NULL);
        g_free (base);
        g_free (cachedir);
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
            gchar* cachedir = latex_get_cache_dir_for_file (main_file);
            gchar* cache_sub = g_build_filename (cachedir, rel_dir, NULL);
            if (!g_file_test (cache_sub, G_FILE_TEST_IS_DIR)) {
                g_mkdir_with_parents (cache_sub, DIR_PERMS);
            }
            g_free (cache_sub);
            g_free (cachedir);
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

    gsize plen = strlen (path);
    if (plen < 4 || !STR_EQU (path + plen - 4, ".pdf"))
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
    gchar* src_pdf = ec->pdffile;
    gchar* last_good = NULL;
    if (src_pdf == NULL || !g_file_test (src_pdf, G_FILE_TEST_IS_REGULAR)) {
        last_good = latex_get_last_good_pdf (ec);
        if (last_good != NULL && g_file_test (last_good, G_FILE_TEST_IS_REGULAR)) {
            src_pdf = last_good;
        }
    }
    if (src_pdf == NULL) {
        slog (L_G_ERROR, _("Unable to export PDF file: no PDF available yet.\n"));
    } else if (!utils_copy_file (src_pdf, savepath, &err)) {
        slog (L_G_ERROR, _("Unable to export PDF file: %s\n"),
                            err ? err->message : "unknown error");
        if (err) g_error_free (err);
    }
    g_free (last_good);

    g_free (savepath);
}

gboolean latex_run_makeindex (GuEditor* ec) {
    int retcode = 1;

    if (g_find_program_in_path ("makeindex")) {
        gchar* cachedir = latex_get_cache_dir (ec);
        gchar* base = g_path_get_basename (ec->basename);
        gchar* command = g_strdup_printf ("%s makeindex \"%s.idx\"",
                                          C_TEXSEC,
                                          base);

        Tuple2 res = utils_popen_r (command, cachedir);
        retcode = (glong)res.first;
        g_free (res.second);
        g_free (command);
        g_free (base);
        g_free (cachedir);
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
