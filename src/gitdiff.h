/**
 * @file    gitdiff.h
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

#ifndef __GUMMI_GITDIFF_H__
#define __GUMMI_GITDIFF_H__

#include <glib.h>

typedef struct _GuGitRevision {
    gchar* full_sha;
    gchar* short_sha;
    gchar* date;
    gchar* subject;
} GuGitRevision;

typedef struct _GuGitDiffRange {
    gsize start_byte;
    gsize end_byte;
} GuGitDiffRange;

typedef enum _GuGitFileStatus {
    GIT_FILE_OK = 0,
    GIT_FILE_MISSING,
    GIT_FILE_OUTSIDE_REPO,
    GIT_FILE_ERROR
} GuGitFileStatus;

void gitdiff_revision_free (GuGitRevision* rev);

/* Returns newly allocated canonical repo root path, or NULL if not in a repo
 * or if git is not installed. */
gchar* gitdiff_get_repo_root (const gchar* dir);

/* Returns GList of GuGitRevision* (free with g_list_free_full + gitdiff_revision_free). */
GList* gitdiff_list_revisions (const gchar* repo_root, gint max_count);

/* Retrieves the content of file_path as it existed at revision in repo_root.
 * On GIT_FILE_OK, *out_content receives newly allocated UTF-8/raw bytes and
 * *out_len receives its byte length (if non-NULL). */
GuGitFileStatus gitdiff_get_file_at_revision (const gchar* repo_root,
                                              const gchar* revision,
                                              const gchar* file_path,
                                              gchar** out_content,
                                              gsize* out_len);

/* Computes byte ranges [start_byte, end_byte) in new_text representing text
 * that was added or changed compared to old_text. Removed text is NOT marked.
 * Returns GArray of GuGitDiffRange (caller must g_array_unref). */
GArray* gitdiff_compute_changed_ranges (const gchar* old_text,
                                        gsize old_len,
                                        const gchar* new_text,
                                        gsize new_len);

#endif /* __GUMMI_GITDIFF_H__ */
