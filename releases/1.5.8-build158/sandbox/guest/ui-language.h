/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <glib.h>
#include <stdlib.h>
#include <string.h>

#ifndef DSH_UI_LANGUAGE_FILE
#define DSH_UI_LANGUAGE_FILE "/run/dsh-user/ui-language"
#endif

typedef enum {
    DSH_LOCALE_EN, DSH_LOCALE_ZH, DSH_LOCALE_DE, DSH_LOCALE_ES, DSH_LOCALE_FR,
    DSH_LOCALE_JA, DSH_LOCALE_KO, DSH_LOCALE_ZH_HANT, DSH_LOCALE_COUNT
} DshLocale;

typedef struct {
    const char *english;
    const char *translations[DSH_LOCALE_COUNT];
} DshTranslation;

#include "ui-translations.h"

static const char *const dsh_language_tags[] = {"en", "zh-Hans", "de", "es", "fr", "ja", "ko", "zh-Hant"};
static const char *const dsh_desktop_locales[] = {"en", "zh_CN", "de", "es", "fr", "ja", "ko", "zh_TW"};
static gint dsh_language = -1;

static inline void dsh_reload_language(void) {
    g_autofree char *language = NULL;
    DshLocale selected = DSH_LOCALE_EN;
    if (g_file_get_contents(DSH_UI_LANGUAGE_FILE, &language, NULL, NULL)) {
        g_strstrip(language);
        if (g_str_equal(language, "zh"))
            selected = DSH_LOCALE_ZH;
        for (guint i = 0; i < G_N_ELEMENTS(dsh_language_tags); i++) {
            if (g_str_equal(language, dsh_language_tags[i])) {
                selected = (DshLocale)i;
                break;
            }
        }
    }
    g_atomic_int_set(&dsh_language, selected);
}

static inline DshLocale dsh_ui_locale(void) {
    if (g_atomic_int_get(&dsh_language) < 0)
        dsh_reload_language();
    return (DshLocale)g_atomic_int_get(&dsh_language);
}

static inline const char *dsh_desktop_locale(void) {
    return dsh_desktop_locales[dsh_ui_locale()];
}

static inline int dsh_translation_compare(const void *english, const void *row) {
    return strcmp(english, ((const DshTranslation *)row)->english);
}

static inline const char *dsh_text(const char *chinese, const char *english) {
    DshLocale locale = dsh_ui_locale();
    if (locale == DSH_LOCALE_ZH)
        return chinese;
    if (locale == DSH_LOCALE_EN)
        return english;
    const DshTranslation *row = bsearch(english, dsh_translations, G_N_ELEMENTS(dsh_translations),
                                       sizeof(dsh_translations[0]), dsh_translation_compare);
    return row && row->translations[locale] ? row->translations[locale] : english;
}
