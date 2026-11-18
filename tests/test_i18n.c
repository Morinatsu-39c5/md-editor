/* test_i18n.c — translation table checks:
 *   - every entry has all four languages, the same printf conversions, and no
 *     two entries share a translation in one language (live switching maps a
 *     shown string back to its key, so that must be unambiguous);
 *   - every T("…") in src/app.c (and in the files given on the command line,
 *     e.g. the Windows front end) has an entry, and those files have no Chinese
 *     string literal outside T(…), so no UI text is left untranslated. */
#include "../src/i18n.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, total;

static void expect(int ok, const char *what) {
    total++;
    if (!ok) {
        failures++;
        printf("FAIL %s\n", what);
    }
}

static int has_cjk(const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c >= 0xE3 && c <= 0xE9) return 1; /* U+3000–U+9FFF: CJK punctuation, kana, ideographs */
        if (c == 0xEF && i + 1 < n && ((unsigned char)s[i + 1] == 0xBC || (unsigned char)s[i + 1] == 0xBD)) return 1; /* fullwidth */
    }
    return 0;
}

static void scan_source(const char *path, int min_keys) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        char what[300];
        snprintf(what, sizeof what, "read %s", path);
        expect(0, what);
        return;
    }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *s = malloc((size_t)len + 1);
    len = (long)fread(s, 1, (size_t)len, f);
    s[len] = 0;
    fclose(f);
    int line = 1, keys = 0, missing = 0, bare = 0;
    for (long i = 0; i < len; i++) {
        if (s[i] == '\n') { line++; continue; }
        if (s[i] == '/' && s[i + 1] == '*') { /* skip comments */
            for (i += 2; i < len && !(s[i] == '*' && s[i + 1] == '/'); i++) line += s[i] == '\n';
            i++;
            continue;
        }
        if (s[i] == '/' && s[i + 1] == '/') {
            while (i < len && s[i] != '\n') i++;
            i--;
            continue;
        }
        if (s[i] == '\'') { /* character literal */
            i++;
            if (s[i] == '\\') i++;
            while (i < len && s[i] != '\'') i++;
            continue;
        }
        if (s[i] != '"') continue;
        long a = i + 1, b = a;
        while (b < len && s[b] != '"') b += s[b] == '\\' ? 2 : 1;
        /* T("…"), or N_("…") for strings in static tables that get T() where they are used */
        int wrapped = (a >= 3 && s[a - 3] == 'T' && s[a - 2] == '(' &&
                       (a < 4 || !(s[a - 4] == '_' || (s[a - 4] >= 'a' && s[a - 4] <= 'z') || (s[a - 4] >= 'A' && s[a - 4] <= 'Z')))) ||
                      (a >= 4 && s[a - 4] == 'N' && s[a - 3] == '_' && s[a - 2] == '(');
        /* "…" "…" string concatenation after T( is not used in app.c */
        char lit[1024];
        size_t n = (size_t)(b - a) < sizeof lit - 1 ? (size_t)(b - a) : sizeof lit - 1;
        size_t o = 0;
        for (size_t k = 0; k < n; k++) { /* undo the escapes used in UI strings */
            char c = s[a + (long)k];
            if (c == '\\' && k + 1 < n) {
                char e = s[a + (long)++k];
                lit[o++] = e == 'n' ? '\n' : e == 't' ? '\t' : e;
            } else lit[o++] = c;
        }
        lit[o] = 0;
        if (wrapped) {
            keys++;
            if (!i18n_has(lit)) {
                missing++;
                printf("  %s:%d: no translation for T(\"%s\")\n", path, line, lit);
            }
        } else if (has_cjk(lit, o)) {
            bare++;
            printf("  %s:%d: Chinese text outside T(): \"%s\"\n", path, line, lit);
        }
        i = b;
    }
    free(s);
    char what[160];
    snprintf(what, sizeof what, "all %d T() strings in %s have translations (%d missing)", keys, path, missing);
    expect(keys >= min_keys && !missing, what);
    snprintf(what, sizeof what, "no Chinese string literal in %s outside T() (%d found)", path, bare);
    expect(!bare, what);
}

int main(int argc, char **argv) {
    char err[512];
    int bad = i18n_check(err, sizeof err);
    char what[700];
    snprintf(what, sizeof what, "translation table is consistent (%d problems%s%s)", bad, bad ? ": " : "", err);
    expect(!bad, what);

    i18n_set(LANG_EN);
    expect(!strcmp(T("粗体"), "Bold"), "English lookup");
    expect(!strcmp(T("没有这个词"), "没有这个词"), "unknown strings pass through");
    expect(i18n_key("Bold", LANG_EN) && !strcmp(i18n_key("Bold", LANG_EN), "粗体"), "reverse lookup");
    i18n_set(LANG_JA);
    expect(!strcmp(T("文件"), "ファイル"), "Japanese lookup");
    i18n_set(LANG_HANT);
    expect(!strcmp(T("文件"), "檔案"), "Traditional Chinese lookup");
    i18n_set(LANG_HANS);
    expect(!strcmp(T("文件"), "文件"), "Simplified Chinese is the key itself");

    expect(i18n_lang_for_code("zh-Hans-CN") == LANG_HANS, "zh-Hans-CN → 简体");
    expect(i18n_lang_for_code("zh-Hant-TW") == LANG_HANT, "zh-Hant-TW → 繁體");
    expect(i18n_lang_for_code("zh-HK") == LANG_HANT, "zh-HK → 繁體");
    expect(i18n_lang_for_code("zh-Hans-HK") == LANG_HANS, "zh-Hans-HK → 简体");
    expect(i18n_lang_for_code("ja-JP") == LANG_JA, "ja-JP → 日本語");
    expect(i18n_lang_for_code("en-GB") == LANG_EN && i18n_lang_for_code("fr-FR") == LANG_EN, "others → English");

    if (argc > 1)
        for (int i = 1; i < argc; i++) scan_source(argv[i], !strcmp(argv[i], "src/app.c") ? 150 : 1);
    else
        scan_source("src/app.c", 150);
    printf("%d/%d passed\n", total - failures, total);
    return failures != 0;
}
