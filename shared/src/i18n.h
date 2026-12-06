/* i18n.h — UI translations. Strings are looked up by their Simplified Chinese
   source text, so the code stays readable and untranslated text shows as is. */
#ifndef MD_I18N_H
#define MD_I18N_H

#include <stddef.h>

enum { LANG_HANS, LANG_HANT, LANG_JA, LANG_EN, LANG_COUNT };

void i18n_set(int lang);
int i18n_lang(void);

/* The current language's version of a Simplified Chinese UI string (the
   string itself when it has no entry). */
const char *T(const char *zh);

/* The key (Simplified Chinese text) whose translation in `lang` is `s`, or NULL. */
const char *i18n_key(const char *s, int lang);

/* Language for a BCP 47 code such as "zh-Hant-TW", "ja-JP" or "en-US"; English for anything else. */
int i18n_lang_for_code(const char *code);

/* The bundle localization name of a language ("zh-Hans", "zh-Hant", "ja", "en"). */
const char *i18n_code(int lang);

/* The language's own name ("简体中文", "繁體中文", "日本語", "English"). */
const char *i18n_native_name(int lang);

/* Table checks for the tests: every row complete, no two keys with the same
   translation in one language, the same printf conversions in every language.
   Returns the number of problems and describes the first one in `err`. */
int i18n_check(char *err, size_t n);

/* Whether `zh` has an entry. */
int i18n_has(const char *zh);

#endif
