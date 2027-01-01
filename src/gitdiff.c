/**
 * @file    gitdiff.c
 * @brief   Git repository history and diff range calculation helpers
 *
 * Copyright (C) 2027 Gummi2027 Developers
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

#include "gitdiff.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <glib/gstdio.h>

#include "utils.h"

void gitdiff_revision_free (GuGitRevision* rev) {
    if (rev == NULL) {
        return;
    }
    g_free (rev->full_sha);
    g_free (rev->short_sha);
    g_free (rev->date);
    g_free (rev->subject);
    g_free (rev);
}

static gboolean git_is_available (void) {
    gchar* path = g_find_program_in_path ("git");
    if (path == NULL) {
        return FALSE;
    }
    g_free (path);
    return TRUE;
}

static gboolean run_git_sync (const gchar* const* argv,
                              gchar** out_stdout,
                              gsize* out_stdout_len,
                              gchar** out_stderr,
                              gint* out_exit_status) {
    gchar* std_out = NULL;
    gchar* std_err = NULL;
    gint wait_status = 0;
    GError* err = NULL;

    if (out_stdout) *out_stdout = NULL;
    if (out_stdout_len) *out_stdout_len = 0;
    if (out_stderr) *out_stderr = NULL;
    if (out_exit_status) *out_exit_status = -1;

    gboolean ok = g_spawn_sync (NULL,
                                (gchar**)argv,
                                NULL,
                                G_SPAWN_SEARCH_PATH,
                                NULL,
                                NULL,
                                &std_out,
                                &std_err,
                                &wait_status,
                                &err);
    if (!ok) {
        if (err) {
            g_error_free (err);
        }
        g_free (std_out);
        g_free (std_err);
        return FALSE;
    }

    gint exit_code = -1;
#if GLIB_CHECK_VERSION(2, 70, 0)
    if (g_spawn_check_wait_status (wait_status, NULL)) {
#else
    if (g_spawn_check_exit_status (wait_status, NULL)) {
#endif
        exit_code = 0;
    } else if (WIFEXITED (wait_status)) {
        exit_code = WEXITSTATUS (wait_status);
    }

    if (out_exit_status) *out_exit_status = exit_code;
    if (out_stdout_len && std_out) *out_stdout_len = strlen (std_out);
    if (out_stdout) {
        *out_stdout = std_out;
    } else {
        g_free (std_out);
    }
    if (out_stderr) {
        *out_stderr = std_err;
    } else {
        g_free (std_err);
    }
    return TRUE;
}

gchar* gitdiff_get_repo_root (const gchar* dir) {
    if (dir == NULL || dir[0] == '\0' || !git_is_available ()) {
        return NULL;
    }
    if (!g_file_test (dir, G_FILE_TEST_IS_DIR)) {
        return NULL;
    }

    const gchar* argv[] = {
        "git", "-C", dir, "rev-parse", "--show-toplevel", NULL
    };

    gchar* out = NULL;
    gint exit_code = -1;
    if (!run_git_sync (argv, &out, NULL, NULL, &exit_code) ||
        exit_code != 0 || out == NULL) {
        g_free (out);
        return NULL;
    }

    g_strchomp (out);
    if (out[0] == '\0') {
        g_free (out);
        return NULL;
    }

    gchar* canon = utils_canonical_path (out);
    g_free (out);
    return canon;
}

GList* gitdiff_list_revisions (const gchar* repo_root, gint max_count) {
    if (repo_root == NULL || repo_root[0] == '\0' || !git_is_available ()) {
        return NULL;
    }
    if (max_count <= 0) {
        max_count = 200;
    }

    gchar* count_str = g_strdup_printf ("%d", max_count);
    const gchar* argv[] = {
        "git", "-C", repo_root, "log", "-n", count_str,
        "--pretty=format:%H%x09%h%x09%cs%x09%s", NULL
    };

    gchar* out = NULL;
    gint exit_code = -1;
    gboolean ok = run_git_sync (argv, &out, NULL, NULL, &exit_code);
    g_free (count_str);

    if (!ok || exit_code != 0 || out == NULL) {
        g_free (out);
        return NULL;
    }

    GList* list = NULL;
    gchar** lines = g_strsplit (out, "\n", -1);
    for (gint i = 0; lines[i] != NULL; ++i) {
        if (lines[i][0] == '\0') {
            continue;
        }
        gchar** parts = g_strsplit (lines[i], "\t", 4);
        if (parts[0] && parts[1] && parts[2]) {
            GuGitRevision* rev = g_new0 (GuGitRevision, 1);
            rev->full_sha = g_strdup (parts[0]);
            rev->short_sha = g_strdup (parts[1]);
            rev->date = g_strdup (parts[2]);
            rev->subject = g_strdup (parts[3] ? parts[3] : "");
            list = g_list_prepend (list, rev);
        }
        g_strfreev (parts);
    }
    g_strfreev (lines);
    g_free (out);

    return g_list_reverse (list);
}

static gchar* compute_relative_repo_path (const gchar* repo_root,
                                          const gchar* file_path) {
    if (repo_root == NULL || file_path == NULL) {
        return NULL;
    }

    gchar* canon_root = utils_canonical_path (repo_root);
    gchar* canon_file = utils_canonical_path (file_path);
    if (canon_root == NULL || canon_file == NULL) {
        g_free (canon_root);
        g_free (canon_file);
        return NULL;
    }

    gsize root_len = strlen (canon_root);
    while (root_len > 1 && canon_root[root_len - 1] == G_DIR_SEPARATOR) {
        canon_root[--root_len] = '\0';
    }

    gchar* rel = NULL;
    if (root_len == 1 && canon_root[0] == G_DIR_SEPARATOR) {
        if (canon_file[0] == G_DIR_SEPARATOR && canon_file[1] != '\0') {
            rel = g_strdup (canon_file + 1);
        }
    } else if (g_str_has_prefix (canon_file, canon_root) &&
               canon_file[root_len] == G_DIR_SEPARATOR) {
        rel = g_strdup (canon_file + root_len + 1);
    }

    g_free (canon_root);
    g_free (canon_file);
    return rel;
}

GuGitFileStatus gitdiff_get_file_at_revision (const gchar* repo_root,
                                              const gchar* revision,
                                              const gchar* file_path,
                                              gchar** out_content,
                                              gsize* out_len) {
    if (out_content) *out_content = NULL;
    if (out_len) *out_len = 0;

    if (repo_root == NULL || revision == NULL || file_path == NULL ||
        !git_is_available ()) {
        return GIT_FILE_ERROR;
    }

    gchar* rel = compute_relative_repo_path (repo_root, file_path);
    if (rel == NULL) {
        return GIT_FILE_OUTSIDE_REPO;
    }

    /* Check whether the object exists in the revision first so we can cleanly
     * distinguish a newly added file from other git errors. */
    gchar* spec = g_strdup_printf ("%s:%s", revision, rel);
    g_free (rel);

    const gchar* cat_argv[] = {
        "git", "-C", repo_root, "cat-file", "-e", spec, NULL
    };
    gint cat_exit = -1;
    if (!run_git_sync (cat_argv, NULL, NULL, NULL, &cat_exit)) {
        g_free (spec);
        return GIT_FILE_ERROR;
    }
    if (cat_exit != 0) {
        g_free (spec);
        return GIT_FILE_MISSING;
    }

    const gchar* show_argv[] = {
        "git", "-C", repo_root, "show", spec, NULL
    };

    gchar* std_out = NULL;
    gsize std_out_len = 0;
    gint exit_code = -1;
    gboolean ok = run_git_sync (show_argv, &std_out, &std_out_len, NULL, &exit_code);
    g_free (spec);

    if (!ok || exit_code != 0) {
        g_free (std_out);
        return GIT_FILE_ERROR;
    }

    if (out_content) {
        *out_content = std_out ? std_out : g_strdup ("");
    } else {
        g_free (std_out);
    }
    if (out_len) {
        *out_len = std_out_len;
    }
    return GIT_FILE_OK;
}

static gboolean parse_hunk_new_range (const gchar* line,
                                      gsize line_len,
                                      gint* out_start,
                                      gint* out_count) {
    /* Format: @@ -old_start[,old_count] +new_start[,new_count] @@ ... */
    const gchar* p = g_strstr_len (line, (gssize)line_len, " +");
    if (p == NULL) {
        return FALSE;
    }
    p += 2;
    gchar* endptr = NULL;
    long start = strtol (p, &endptr, 10);
    if (endptr == p || start < 0) {
        return FALSE;
    }
    long count = 1;
    if (*endptr == ',') {
        const gchar* q = endptr + 1;
        count = strtol (q, &endptr, 10);
        if (endptr == q || count < 0) {
            return FALSE;
        }
    }
    *out_start = (gint)start;
    *out_count = (gint)count;
    return TRUE;
}

static const gchar* find_bytes (const gchar* haystack,
                                gsize haystack_len,
                                const gchar* needle,
                                gsize needle_len) {
    if (needle_len == 0) {
        return haystack;
    }
    if (needle_len > haystack_len) {
        return NULL;
    }
    return g_strstr_len (haystack, (gssize)haystack_len, needle);
}

static void append_or_merge_range (GArray* ranges, gsize start, gsize end) {
    if (end <= start) {
        return;
    }
    if (ranges->len > 0) {
        GuGitDiffRange* last = &g_array_index (ranges, GuGitDiffRange, ranges->len - 1);
        if (start <= last->end_byte) {
            if (end > last->end_byte) {
                last->end_byte = end;
            }
            return;
        }
    }
    GuGitDiffRange r;
    r.start_byte = start;
    r.end_byte = end;
    g_array_append_val (ranges, r);
}

static gboolean write_temp_bytes (const gchar* data, gsize len, gchar** out_path) {
    *out_path = NULL;
    GError* err = NULL;
    gchar* tmppath = NULL;
    gint fd = g_file_open_tmp ("gummi_gitdiff_XXXXXX", &tmppath, &err);
    if (fd == -1) {
        if (err) g_error_free (err);
        return FALSE;
    }
    close (fd);

    if (!g_file_set_contents (tmppath, data ? data : "", (gssize)len, &err)) {
        if (err) g_error_free (err);
        g_unlink (tmppath);
        g_free (tmppath);
        return FALSE;
    }
    *out_path = tmppath;
    return TRUE;
}

GArray* gitdiff_compute_changed_ranges (const gchar* old_text,
                                        gsize old_len,
                                        const gchar* new_text,
                                        gsize new_len) {
    GArray* ranges = g_array_new (FALSE, FALSE, sizeof (GuGitDiffRange));
    if (new_text == NULL || new_len == 0) {
        return ranges;
    }
    if (old_text == NULL) {
        old_text = "";
        old_len = 0;
    }
    if (old_len == new_len && memcmp (old_text, new_text, new_len) == 0) {
        return ranges;
    }
    if (!git_is_available ()) {
        return ranges;
    }

    gchar* old_path = NULL;
    gchar* new_path = NULL;
    if (!write_temp_bytes (old_text, old_len, &old_path) ||
        !write_temp_bytes (new_text, new_len, &new_path)) {
        if (old_path) { g_unlink (old_path); g_free (old_path); }
        if (new_path) { g_unlink (new_path); g_free (new_path); }
        return ranges;
    }

    const gchar* argv[] = {
        "git", "diff",
        "--no-index", "--no-color", "--no-ext-diff", "--no-textconv",
        "-U0", "--word-diff=porcelain",
        "--", old_path, new_path, NULL
    };

    gchar* diff_out = NULL;
    gsize diff_len = 0;
    gint exit_code = -1;
    gboolean ok = run_git_sync (argv, &diff_out, &diff_len, NULL, &exit_code);

    g_unlink (old_path);
    g_unlink (new_path);
    g_free (old_path);
    g_free (new_path);

    /* git diff --no-index returns 0 (identical) or 1 (differences found) */
    if (!ok || (exit_code != 0 && exit_code != 1) || diff_out == NULL || diff_len == 0) {
        g_free (diff_out);
        return ranges;
    }

    /* Build 0-based line start byte offset table for new_text */
    GArray* line_starts = g_array_new (FALSE, FALSE, sizeof (gsize));
    gsize zero = 0;
    g_array_append_val (line_starts, zero);
    for (gsize i = 0; i < new_len; ++i) {
        if (new_text[i] == '\n') {
            gsize next_start = i + 1;
            g_array_append_val (line_starts, next_start);
        }
    }

    gboolean in_hunk = FALSE;
    gboolean skip_hunk = FALSE;
    gsize cur = 0;

    const gchar* p = diff_out;
    const gchar* end = diff_out + diff_len;
    while (p < end) {
        const gchar* nl = memchr (p, '\n', (gsize)(end - p));
        const gchar* line_end = nl ? nl : end;
        gsize line_len = (gsize)(line_end - p);

        if (line_len >= 3 && p[0] == '@' && p[1] == '@' && p[2] == ' ') {
            gint new_start = 0;
            gint new_count = 0;
            if (parse_hunk_new_range (p, line_len, &new_start, &new_count)) {
                in_hunk = TRUE;
                if (new_count == 0) {
                    skip_hunk = TRUE;
                } else {
                    skip_hunk = FALSE;
                    gint idx = new_start - 1;
                    if (idx < 0) idx = 0;
                    if ((guint)idx >= line_starts->len) {
                        cur = new_len;
                    } else {
                        cur = g_array_index (line_starts, gsize, (guint)idx);
                    }
                }
            }
        } else if (in_hunk && !skip_hunk && line_len > 0) {
            gchar tag = p[0];
            const gchar* payload = p + 1;
            gsize payload_len = line_len - 1;

            if (tag == ' ') {
                if (cur + payload_len <= new_len &&
                    memcmp (new_text + cur, payload, payload_len) == 0) {
                    cur += payload_len;
                } else if (payload_len > 0) {
                    gchar* needle = g_strndup (payload, payload_len);
                    const gchar* found = find_bytes (new_text + cur, new_len - cur,
                                                     needle, payload_len);
                    g_free (needle);
                    if (found != NULL) {
                        cur = (gsize)(found - new_text) + payload_len;
                    }
                }
            } else if (tag == '+') {
                if (cur + payload_len <= new_len &&
                    memcmp (new_text + cur, payload, payload_len) == 0) {
                    append_or_merge_range (ranges, cur, cur + payload_len);
                    cur += payload_len;
                } else if (payload_len > 0) {
                    gchar* needle = g_strndup (payload, payload_len);
                    const gchar* found = find_bytes (new_text + cur, new_len - cur,
                                                     needle, payload_len);
                    g_free (needle);
                    if (found != NULL) {
                        gsize pos = (gsize)(found - new_text);
                        append_or_merge_range (ranges, pos, pos + payload_len);
                        cur = pos + payload_len;
                    }
                }
            } else if (tag == '~') {
                if (cur < new_len && new_text[cur] == '\r') {
                    cur++;
                }
                if (cur < new_len && new_text[cur] == '\n') {
                    cur++;
                }
            }
            /* tag == '-': removed text is intentionally ignored. */
        }

        p = nl ? (nl + 1) : end;
    }

    g_array_unref (line_starts);
    g_free (diff_out);
    return ranges;
}
