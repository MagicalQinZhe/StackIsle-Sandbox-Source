/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <glib.h>

#define DSH_UI_LANGUAGE_FILE "/run/dsh-user/ui-language"

static gint dsh_chinese = -1;

static inline void dsh_reload_language(void) {
    g_autofree char *language = NULL;
    gsize length = 0;
    g_file_get_contents(DSH_UI_LANGUAGE_FILE, &language, &length, NULL);
    g_atomic_int_set(&dsh_chinese, length == 2 && language[0] == 'z' && language[1] == 'h');
}

static inline gboolean dsh_ui_chinese(void) {
    if (g_atomic_int_get(&dsh_chinese) < 0)
        dsh_reload_language();
    return g_atomic_int_get(&dsh_chinese) == 1;
}

static inline const char *dsh_text(const char *chinese, const char *english) {
    return dsh_ui_chinese() ? chinese : english;
}
