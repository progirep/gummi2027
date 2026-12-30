/**
 * @file   latexmk.c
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

#include "latexmk.h"

#include "configfile.h"
#include "constants.h"
#include "external.h"
#include "utils.h"

gboolean lmk_detected = FALSE;

void latexmk_init (void) {

    if (external_exists (C_LATEXMK)) {
        // TODO: check if supported version
        slog (L_INFO, "Typesetter detected: Latexmk %s\n",
                       external_version (C_LATEXMK));
        lmk_detected = TRUE;
    }
}

gboolean latexmk_active (void) {
    if (config_value_as_str_equals ("Compile", "typesetter", C_LATEXMK)) {
        return TRUE;
    }
    return FALSE;
}

gboolean latexmk_detected (void) {
    return lmk_detected;
}

gchar* latexmk_get_command (const gchar* method, gchar* workfile, gchar* basename, const gchar* cachedir) {
    gchar* tmpdir = (cachedir != NULL) ? g_strdup (cachedir) : C_TMPDIR;
    gchar* wfdir = g_path_get_dirname (workfile);
    gchar* outdir = g_strdup("");

    // reroute output files to our temp directory
    if (!STR_EQU (tmpdir, wfdir)) {
        gchar* base = g_path_get_basename (basename);
        g_free (outdir);
        outdir = g_strdup_printf ("-jobname=\"%s/%s\"", tmpdir, base);
        g_free (base);
    }

    gchar* flags = latexmk_get_flags (method);
    gchar* lmkcmd = g_strdup_printf("latexmk %s %s \"%s\"", flags, outdir, workfile);
    g_free (flags);
    g_free (outdir);
    g_free (wfdir);
    g_free (tmpdir);
    return lmkcmd;
}


gchar* latexmk_get_flags (const gchar *method) {
    gchar* lmkwithoutput;
    gchar* lmkflags;

    if (config_get_boolean ("Compile", "synctex")) {
        if (STR_EQU (method, "texpdf")) {
            lmkflags = g_strdup_printf("-e \"\\$pdflatex = 'pdflatex -synctex=1'\" -silent");
        }
        else {
            lmkflags = g_strdup_printf("-e \"\\$latex = 'latex -synctex=1'\" -silent");
        }
    }
    else {
        if (STR_EQU (method, "texpdf")) {
            lmkflags = g_strdup_printf("-e \"\\$pdflatex = 'pdflatex -synctex=0'\" -silent");
        }
        else {
            lmkflags = g_strdup_printf("-e \"\\$latex = 'latex -synctex=0'\" -silent");
        }
    }

    if (STR_EQU (method, "texpdf")) {
        lmkwithoutput = g_strconcat (lmkflags, " -pdf", NULL);
    }
    else if (STR_EQU (method, "texdvipdf")) {
        lmkwithoutput = g_strconcat (lmkflags, " -pdfdvi", NULL);
    }
    else {
        lmkwithoutput = g_strconcat (lmkflags, " -pdfps", NULL);
    }

    g_free (lmkflags);
    return lmkwithoutput;
}




