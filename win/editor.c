/* editor.c — the Markdown source editor (RichEdit) and the live preview:
 * syntax colouring with the shared highlighter, list continuation, formatting
 * commands, two-way scroll sync and selection mirroring. The editing logic is
 * a port of the macOS app's (mac/app.c), working on UTF-16 text. */
#include "app.h"

#include <commdlg.h>
#include <dwmapi.h>
#include <ctype.h>
#include <math.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#ifndef INTERNET_MAX_URL_LENGTH
#define INTERNET_MAX_URL_LENGTH 2084
#endif

static const IID MD_IID_ITextDocument = {0x8CC497C0, 0xA1DF, 0x11CE, {0x80, 0x98, 0x00, 0xAA, 0x00, 0x47, 0xBE, 0x5D}};

/* ------------------------------------------------------------------ */
/* wide string builder                                                 */
/* ------------------------------------------------------------------ */

typedef struct {
    wchar_t *s;
    int n, cap;
} WBuf;

static void wb_put(WBuf *b, const wchar_t *s, int n) {
    if (n < 0) n = (int)wcslen(s);
    if (b->n + n + 1 > b->cap) {
        b->cap = (b->n + n + 1) * 2 + 64;
        b->s = realloc(b->s, sizeof *b->s * (size_t)b->cap);
    }
    memcpy(b->s + b->n, s, sizeof *s * (size_t)n);
    b->n += n;
    b->s[b->n] = 0;
}
static void wb_puts(WBuf *b, const wchar_t *s) { wb_put(b, s, -1); }
static void wb_putc(WBuf *b, wchar_t c) { wb_put(b, &c, 1); }
static void wb_putu(WBuf *b, const char *u) {
    wchar_t *w = wide(u);
    wb_puts(b, w);
    free(w);
}
static const wchar_t *wb_str(WBuf *b) { return b->s ? b->s : L""; }

/* ------------------------------------------------------------------ */
/* text access                                                         */
/* ------------------------------------------------------------------ */

const wchar_t *doc_text(Doc *d, int *len) {
    if (!d->text_valid) {
        GETTEXTLENGTHEX gl = {GTL_NUMCHARS | GTL_PRECISE, 1200};
        int n = (int)SendMessageW(d->editor, EM_GETTEXTLENGTHEX, (WPARAM)&gl, 0);
        if (n < 0) n = 0;
        free(d->text);
        d->text = malloc(sizeof(wchar_t) * (size_t)(n + 1));
        GETTEXTEX gt = {(DWORD)(sizeof(wchar_t) * (size_t)(n + 1)), GT_DEFAULT, 1200, NULL, NULL};
        n = (int)SendMessageW(d->editor, EM_GETTEXTEX, (WPARAM)&gt, (LPARAM)d->text);
        if (n < 0) n = 0;
        d->text[n] = 0;
        for (int i = 0; i < n; i++)
            if (d->text[i] == L'\r') d->text[i] = L'\n';
        d->len = n;
        d->text_valid = 1;
    }
    if (len) *len = d->len;
    return d->text;
}

/* UTF-8 copy of the text, plus (optionally) a byte → UTF-16 index map */
static char *text_utf8(Doc *d, int *blen, int **map) {
    int n;
    const wchar_t *t = doc_text(d, &n);
    int bn = WideCharToMultiByte(CP_UTF8, 0, t, n, NULL, 0, NULL, NULL);
    char *u = malloc((size_t)bn + 1);
    WideCharToMultiByte(CP_UTF8, 0, t, n, u, bn, NULL, NULL);
    u[bn] = 0;
    if (blen) *blen = bn;
    if (map) {
        int *m = malloc(sizeof *m * (size_t)(bn + 1)), k = 0;
        for (int i = 0; i < bn;) {
            unsigned char c = (unsigned char)u[i];
            int L = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
            for (int j = 0; j < L && i + j < bn; j++) m[i + j] = k;
            k += L == 4 ? 2 : 1;
            i += L;
        }
        m[bn] = k;
        *map = m;
    }
    return u;
}

char *doc_text_utf8(Doc *d, size_t *len) {
    int bn;
    char *u = text_utf8(d, &bn, NULL);
    if (len) *len = (size_t)bn;
    return u;
}

void ensure_lines(Doc *d) {
    if (d->ls_valid && d->text_valid) return;
    int n;
    const wchar_t *t = doc_text(d, &n);
    int cnt = 1;
    for (int i = 0; i < n; i++) cnt += t[i] == '\n';
    d->ls = realloc(d->ls, sizeof *d->ls * (size_t)cnt);
    d->nls = 0;
    d->ls[d->nls++] = 0;
    for (int i = 0; i < n; i++)
        if (t[i] == '\n') d->ls[d->nls++] = i + 1;
    d->ls_valid = 1;
}

int line_of_char(Doc *d, int ci) {
    ensure_lines(d);
    int lo = 0, hi = d->nls - 1;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (d->ls[mid] <= ci) lo = mid;
        else hi = mid - 1;
    }
    return lo;
}

int doc_line_start(Doc *d, int line) {
    ensure_lines(d);
    if (line < 0) line = 0;
    if (line >= d->nls) line = d->nls - 1;
    return d->ls[line];
}

int doc_line_end(Doc *d, int line) {
    ensure_lines(d);
    if (line < 0) line = 0;
    return line + 1 < d->nls ? d->ls[line + 1] - 1 : d->len;
}

/* [start, end) of the whole lines holding a..b (end after the last newline) */
static void line_range(Doc *d, int a, int b, int *ls, int *le) {
    int n;
    const wchar_t *t = doc_text(d, &n);
    int s = a;
    while (s > 0 && t[s - 1] != '\n') s--;
    int e = b > a ? b - 1 : a;
    if (e > n) e = n;
    while (e < n && t[e] != '\n') e++;
    if (e < n) e++;
    *ls = s;
    *le = e;
}

void get_sel(Doc *d, int *a, int *b) {
    CHARRANGE cr;
    SendMessageW(d->editor, EM_EXGETSEL, 0, (LPARAM)&cr);
    *a = cr.cpMin;
    *b = cr.cpMax;
}

void set_sel(Doc *d, int a, int b) {
    CHARRANGE cr = {a, b};
    SendMessageW(d->editor, EM_EXSETSEL, 0, (LPARAM)&cr);
    SendMessageW(d->editor, EM_SCROLLCARET, 0, 0);
}

/* '\n' → '\r' for RichEdit (CRLF collapsed) */
static wchar_t *to_re(const wchar_t *s) {
    size_t n = wcslen(s);
    wchar_t *o = malloc(sizeof *o * (n + 1)), *p = o;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\r' && s[i + 1] == '\n') continue;
        *p++ = s[i] == '\n' ? L'\r' : s[i];
    }
    *p = 0;
    return o;
}

void replace_text(Doc *d, int a, int b, const wchar_t *s) {
    if (d->downloading) return;
    SendMessageW(d->editor, EM_STOPGROUPTYPING, 0, 0);
    CHARRANGE cr = {a, b};
    SendMessageW(d->editor, EM_EXSETSEL, 0, (LPARAM)&cr);
    wchar_t *r = to_re(s);
    SendMessageW(d->editor, EM_REPLACESEL, TRUE, (LPARAM)r);
    free(r);
    SendMessageW(d->editor, EM_STOPGROUPTYPING, 0, 0);
}

/* ------------------------------------------------------------------ */
/* styling & highlighting                                              */
/* ------------------------------------------------------------------ */

static const wchar_t *editor_face(void) {
    static wchar_t face[LF_FACESIZE];
    if (!face[0]) {
        HDC dc = GetDC(NULL);
        HFONT f = CreateFontW(-14, 0, 0, 0, 0, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"Cascadia Mono"), of = SelectObject(dc, f);
        GetTextFaceW(dc, LF_FACESIZE, face);
        SelectObject(dc, of);
        DeleteObject(f);
        ReleaseDC(NULL, dc);
        if (_wcsicmp(face, L"Cascadia Mono")) wcscpy(face, L"Consolas");
    }
    return face;
}

static void editor_padding(Doc *d) {
    RECT r;
    GetClientRect(d->editor, &r);
    r.left += dpi_scale(d, 22);
    r.right -= dpi_scale(d, 16);
    r.top += dpi_scale(d, 14);
    if (r.right < r.left + 20) r.right = r.left + 20;
    SendMessageW(d->editor, EM_SETRECT, 1, (LPARAM)&r);
}

static void suspend(Doc *d, int on) {
    long n;
    if (!d->tom) return;
    if (on) {
        ITextDocument_Undo(d->tom, tomSuspend, NULL);
        ITextDocument_Freeze(d->tom, &n);
    } else {
        ITextDocument_Unfreeze(d->tom, &n);
        ITextDocument_Undo(d->tom, tomResume, NULL);
    }
}

void editor_style(Doc *d) {
    if (!d->editor) return;
    SendMessageW(d->editor, EM_SETBKGNDCOLOR, 0, (LPARAM)P.bg);
    DWORD mask = (DWORD)SendMessageW(d->editor, EM_GETEVENTMASK, 0, 0);
    SendMessageW(d->editor, EM_SETEVENTMASK, 0, 0);
    d->composing |= 2; /* not a user change */
    CHARFORMAT2W cf = {sizeof cf};
    cf.dwMask = CFM_FACE | CFM_SIZE | CFM_COLOR | CFM_BOLD | CFM_ITALIC | CFM_STRIKEOUT | CFM_UNDERLINE | CFM_CHARSET;
    cf.yHeight = S.editor_size * 15; /* px → twips */
    cf.crTextColor = P.editor_fg;
    cf.bCharSet = DEFAULT_CHARSET;
    wcscpy(cf.szFaceName, editor_face());
    suspend(d, 1);
    SendMessageW(d->editor, EM_SETCHARFORMAT, SCF_DEFAULT, (LPARAM)&cf);
    SendMessageW(d->editor, EM_SETCHARFORMAT, SCF_ALL, (LPARAM)&cf);
    if (d->tom) { /* comfortable line spacing, like the Mac editor */
        ITextRange *r = NULL;
        if (SUCCEEDED(ITextDocument_Range(d->tom, 0, 0x7FFFFFFF, &r)) && r) {
            ITextPara *p = NULL;
            if (SUCCEEDED(ITextRange_GetPara(r, &p)) && p) {
                ITextPara_SetLineSpacing(p, tomLineSpaceMultiple, 1.25f);
                ITextPara_Release(p);
            }
            ITextRange_Release(r);
        }
    }
    suspend(d, 0);
    d->composing &= ~2;
    SendMessageW(d->editor, EM_SETEVENTMASK, 0, mask);
    editor_padding(d);
    { /* one line of text, for wheel scrolling */
        HDC dc = GetDC(d->editor);
        HFONT f = CreateFontW(-MulDiv(S.editor_size, d->dpi ? d->dpi : 96, 96), 0, 0, 0, 0, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, editor_face());
        HFONT of = SelectObject(dc, f);
        TEXTMETRICW tm;
        GetTextMetricsW(dc, &tm);
        SelectObject(dc, of);
        DeleteObject(f);
        ReleaseDC(d->editor, dc);
        d->line_px = (tm.tmHeight + tm.tmExternalLeading) * 1.25;
    }
    free(d->hl_text);
    d->hl_text = NULL;
    highlight(d, 1);
    InvalidateRect(d->editor, NULL, TRUE);
}

static void apply_kind(ITextFont *f, int kind) {
    switch (kind) {
    case HL_HEADING:
    case HL_LIST:
        ITextFont_SetBold(f, tomTrue);
        ITextFont_SetForeColor(f, (long)P.k[kind]);
        break;
    case HL_STRONG:
        ITextFont_SetBold(f, tomTrue);
        break;
    case HL_EMPH:
        ITextFont_SetItalic(f, tomTrue);
        break;
    case HL_STRIKE:
        ITextFont_SetStrikeThrough(f, tomTrue);
        ITextFont_SetForeColor(f, (long)P.k[kind]);
        break;
    case HL_URL:
        ITextFont_SetUnderline(f, tomSingle);
        ITextFont_SetForeColor(f, (long)P.k[kind]);
        break;
    default:
        ITextFont_SetForeColor(f, (long)P.k[kind]);
    }
}

/* The marker a span of `kind` opens with: ** or __ for bold, * or _ for italic,
   ~ or ~~ for strikethrough, a run of backticks for code; 0 when they don't
   match (the highlighter also colours ==highlight== as code). */
static int span_marker(const wchar_t *s, int len, int kind) {
    int n = 0;
    switch (kind) {
    case HL_STRONG: return len >= 2 && (s[0] == '*' || s[0] == '_') && s[1] == s[0] ? 2 : 0;
    case HL_EMPH: return len >= 1 && (s[0] == '*' || s[0] == '_') ? 1 : 0;
    case HL_STRIKE:
        while (n < len && n < 2 && s[n] == '~') n++;
        return n;
    case HL_CODE:
        while (n < len && s[n] == '`') n++;
        return n;
    }
    return 0;
}

static int same_span(const Span *a, const Span *b) { return a->a == b->a && a->b == b->b && a->kind == b->kind; }

/* old position → new position after the edit old[p, oe) → new[p, ne) */
static int shift_pos(int x, int p, int oe, int ne, int is_end) {
    if (x < p || (x == p && is_end && p != oe)) return x;
    if (x >= oe) return x + (ne - oe);
    return is_end ? ne : p;
}

/* Colour the source. Only the part that changed since the last pass is
   restyled: the edit itself plus every span that differs. */
void highlight(Doc *d, int full) {
    if (d->composing & 1) return;
    int n, blen, *map;
    const wchar_t *t = doc_text(d, &n);
    char *u = text_utf8(d, &blen, &map);
    HlSpan *sp;
    int ns = hl_scan(u, blen, &sp);
    Span *nw = malloc(sizeof *nw * (size_t)(ns + 1));
    int nn = 0;
    d->nfsp = 0;
    d->fsp = realloc(d->fsp, sizeof *d->fsp * (size_t)(ns + 1));
    for (int i = 0; i < ns; i++) {
        int a = map[sp[i].start], b = map[sp[i].start + sp[i].len];
        if (b > n) b = n;
        if (a >= b) continue;
        nw[nn++] = (Span){a, b, sp[i].kind};
        int k = sp[i].kind;
        if (k == HL_STRONG || k == HL_EMPH || k == HL_STRIKE || k == HL_CODE) {
            int m = span_marker(t + a, b - a, k);
            if (m && 2 * m <= b - a) d->fsp[d->nfsp++] = (FSpan){a, b, k, m};
        }
    }
    d->fsp_len = n;
    free(sp);
    free(map);
    free(u);

    int da = 0, db = n;
    if (!full && d->hl_text) {
        int ol = d->hl_len, p = 0, s = 0;
        const wchar_t *o = d->hl_text;
        while (p < ol && p < n && o[p] == t[p]) p++;
        while (s < ol - p && s < n - p && o[ol - 1 - s] == t[n - 1 - s]) s++;
        int oe = ol - s, ne = n - s;
        da = p;
        db = ne;
        /* shifted old spans vs new spans: common head and tail are unchanged */
        int no = d->nhl, i = 0, j;
        Span *sh = malloc(sizeof *sh * (size_t)(no + 1));
        for (int k = 0; k < no; k++)
            sh[k] = (Span){shift_pos(d->hl[k].a, p, oe, ne, 0), shift_pos(d->hl[k].b, p, oe, ne, 1), d->hl[k].kind};
        while (i < no && i < nn && same_span(&sh[i], &nw[i])) i++;
        int ti = no - 1;
        j = nn - 1;
        while (ti >= i && j >= i && same_span(&sh[ti], &nw[j])) ti--, j--;
        for (int k = i; k <= ti; k++) {
            if (sh[k].a < da) da = sh[k].a;
            if (sh[k].b > db) db = sh[k].b;
        }
        for (int k = i; k <= j; k++) {
            if (nw[k].a < da) da = nw[k].a;
            if (nw[k].b > db) db = nw[k].b;
        }
        free(sh);
        if (da < 0) da = 0;
        if (db > n) db = n;
    }

    if (d->tom && db > da) {
        DWORD mask = (DWORD)SendMessageW(d->editor, EM_GETEVENTMASK, 0, 0);
        SendMessageW(d->editor, EM_SETEVENTMASK, 0, 0);
        suspend(d, 1);
        ITextRange *r = NULL;
        ITextFont *f = NULL;
        if (SUCCEEDED(ITextDocument_Range(d->tom, da, db, &r)) && r && SUCCEEDED(ITextRange_GetFont(r, &f)) && f) {
            static BSTR face;
            if (!face) face = SysAllocString(editor_face());
            ITextFont_SetName(f, face); /* typing with an East Asian keyboard would switch fonts */
            ITextFont_SetForeColor(f, (long)P.editor_fg);
            ITextFont_SetBold(f, tomFalse);
            ITextFont_SetItalic(f, tomFalse);
            ITextFont_SetStrikeThrough(f, tomFalse);
            ITextFont_SetUnderline(f, tomNone);
            for (int k = 0; k < nn; k++) {
                int a = nw[k].a < da ? da : nw[k].a, b = nw[k].b > db ? db : nw[k].b;
                if (a >= b) continue;
                ITextRange_SetRange(r, a, b);
                apply_kind(f, nw[k].kind);
            }
        }
        if (f) ITextFont_Release(f);
        if (r) ITextRange_Release(r);
        suspend(d, 0);
        SendMessageW(d->editor, EM_SETEVENTMASK, 0, mask);
    }
    free(d->hl);
    d->hl = nw;
    d->nhl = nn;
    d->hl_text = realloc(d->hl_text, sizeof(wchar_t) * (size_t)(n + 1));
    memcpy(d->hl_text, t, sizeof(wchar_t) * (size_t)(n + 1));
    d->hl_len = n;
    update_toolbar_state(d);
}

/* ------------------------------------------------------------------ */
/* preview                                                             */
/* ------------------------------------------------------------------ */

/* JavaScript string literal (also valid JSON). */
void js_str(Buf *b, const char *s) {
    buf_putc(b, '"');
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        switch (*p) {
        case '"': buf_puts(b, "\\\""); break;
        case '\\': buf_puts(b, "\\\\"); break;
        case '\n': buf_puts(b, "\\n"); break;
        case '\r': buf_puts(b, "\\r"); break;
        case '\t': buf_puts(b, "\\t"); break;
        case '<': buf_puts(b, "\\u003c"); break;
        default:
            if (*p < 0x20) buf_printf(b, "\\u%04x", *p);
            else if (p[0] == 0xE2 && p[1] == 0x80 && (p[2] == 0xA8 || p[2] == 0xA9)) {
                buf_puts(b, p[2] == 0xA8 ? "\\u2028" : "\\u2029");
                p += 2;
            } else buf_putc(b, (char)*p);
        }
    }
    buf_putc(b, '"');
}

void run_js(Doc *d, const char *js) {
    if (d->wv) wv_eval(d->wv, js);
}

static void file_url(const wchar_t *path, int dir, Buf *out) {
    wchar_t url[4096];
    DWORD n = 4096;
    if (FAILED(UrlCreateFromPathW(path, url, &n, 0))) {
        buf_puts(out, "file:///");
        return;
    }
    char *u = utf8(url);
    buf_puts(out, u);
    if (dir && u[0] && u[strlen(u) - 1] != '/') buf_putc(out, '/');
    free(u);
}

static const char *base_href(Doc *d, Buf *tmp) {
    if (!d->path && d->remote) { /* relative images and links resolve on the web */
        const char *slash = strrchr(d->remote, '/');
        const char *scheme = strstr(d->remote, "://");
        if (slash && scheme && slash > scheme + 2) {
            buf_put(tmp, d->remote, (size_t)(slash - d->remote + 1));
            return buf_cstr(tmp);
        }
    }
    wchar_t dir[MAX_PATH * 2];
    if (d->path) {
        wcsncpy(dir, d->path, MAX_PATH * 2 - 1);
        dir[MAX_PATH * 2 - 1] = 0;
        wchar_t *s = wcsrchr(dir, L'\\');
        if (s) s[1] = 0;
    } else if (d->folder) {
        wcsncpy(dir, d->folder, MAX_PATH * 2 - 1);
        dir[MAX_PATH * 2 - 1] = 0;
    } else if (!GetEnvironmentVariableW(L"USERPROFILE", dir, MAX_PATH * 2)) {
        wcscpy(dir, L"C:\\");
    }
    file_url(dir, 1, tmp);
    return buf_cstr(tmp);
}

static void css_family(Buf *b, const char *fam) {
    if (!fam || !fam[0]) return;
    buf_putc(b, '"');
    for (const char *p = fam; *p; p++)
        if (*p != '"' && *p != '\\' && *p != '<' && *p != '>' && *p != ';' && *p != '}') buf_putc(b, *p);
    buf_puts(b, "\", ");
}

/* The preview's text settings, as CSS custom properties used by preview.css.
   The CJK fonts follow the interface language (Japanese, Simplified or
   Traditional Chinese glyph forms). */
void style_css(Buf *b, int for_export) {
    const char *cjk = i18n_lang() == LANG_JA     ? "\"Yu Gothic UI\", \"Meiryo UI\", \"Microsoft YaHei UI\""
                      : i18n_lang() == LANG_HANT ? "\"Microsoft JhengHei UI\", \"Microsoft YaHei UI\", \"Yu Gothic UI\""
                                                 : "\"Microsoft YaHei UI\", \"Microsoft JhengHei UI\", \"Yu Gothic UI\"";
    buf_puts(b, ":root{--body-font:");
    css_family(b, "Segoe UI");
    buf_printf(b, "%s, system-ui, sans-serif;--heading-font:", cjk);
    css_family(b, "Segoe UI");
    buf_printf(b, "%s, system-ui, sans-serif;--code-font:", cjk);
    buf_printf(b, "\"Cascadia Mono\", Consolas, %s, monospace;--body-size:%dpx;--code-size:%dpx;--heading-scale:1;", cjk, S.body_size,
               S.code_size);
    buf_puts(b, "--bg-alpha:1}");
    static const char *const props[TEXT_PARTS] = {NULL, "--fg", "--heading", "--code-fg"};
    for (int dark = 0; dark < 2; dark++) {
        buf_printf(b, "@media(prefers-color-scheme:%s){:root{", dark ? "dark" : "light");
        for (int part = TEXT_BODY; part < TEXT_PARTS; part++) {
            COLORREF c = S.text_colors[dark][part];
            if (c != CLR_INVALID)
                buf_printf(b, "%s:#%02x%02x%02x;", props[part], (unsigned)GetRValue(c),
                           (unsigned)GetGValue(c), (unsigned)GetBValue(c));
        }
        buf_puts(b, "}}");
    }
    (void)for_export;
}

void load_preview_shell(Doc *d) {
    if (!d->wv) return;
    Buf h, base;
    buf_init(&h);
    buf_init(&base);
    buf_puts(&h, "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><base id=\"base\" href=\"");
    buf_puts(&h, base_href(d, &base));
    buf_puts(&h, "\"><style>");
    buf_puts(&h, g_css);
    buf_puts(&h, "</style><style id=\"fonts\">");
    style_css(&h, 0);
    buf_puts(&h, "</style><script>");
    buf_puts(&h, g_js);
    buf_puts(&h, "</script></head><body><article id=\"content\" class=\"markdown-body\"></article></body></html>");
    write_file(d->shell, h.data, h.len);
    buf_free(&h);
    buf_free(&base);
    d->loaded = 0;
    Buf url;
    buf_init(&url);
    file_url(d->shell, 0, &url);
    wchar_t *w = wide(buf_cstr(&url));
    wv_navigate(d->wv, w);
    free(w);
    buf_free(&url);
}

void push_preview(Doc *d) {
    if (!d->loaded || !d->html) return;
    Buf js, base;
    buf_init(&js);
    buf_init(&base);
    buf_puts(&js, "mdUpdate(");
    js_str(&js, d->html);
    buf_putc(&js, ',');
    js_str(&js, base_href(d, &base));
    buf_puts(&js, ");");
    run_js(d, buf_cstr(&js));
    buf_free(&js);
    buf_free(&base);
    if (d->find_shown) find_push_preview(d);
    if (S.sync && d->mode == MODE_SPLIT) sync_preview(d);
}

static void count_text(Doc *d, const char *u) {
    long words = 0, chars = 0, lines = 1;
    int in_word = 0;
    const unsigned char *p = (const unsigned char *)u;
    while (*p) {
        unsigned cp;
        int L;
        if (*p < 0x80) { cp = *p; L = 1; }
        else if (*p < 0xE0) { cp = ((p[0] & 0x1Fu) << 6) | (p[1] & 0x3Fu); L = 2; }
        else if (*p < 0xF0) { cp = ((p[0] & 0x0Fu) << 12) | ((p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu); L = 3; }
        else { cp = 0x10000; L = 4; }
        if (cp == '\n') lines++;
        else chars++;
        int cjk = (cp >= 0x3040 && cp <= 0x30FF) || (cp >= 0x3400 && cp <= 0x4DBF) || (cp >= 0x4E00 && cp <= 0x9FFF) ||
                  (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xAC00 && cp <= 0xD7AF);
        int alnum = (cp < 0x80 && (isalnum((int)cp) || cp == '\'')) || (cp >= 0xC0 && !cjk && cp < 0x3000);
        if (cjk) { words++; in_word = 0; }
        else if (alnum) { if (!in_word) words++; in_word = 1; }
        else in_word = 0;
        for (int i = 0; i < L && *p; i++) p++;
    }
    d->words = words;
    d->chars = chars;
    d->lines = lines;
}

static int cmp_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

static void collect_block_lines(Doc *d) {
    int cap = 0, n = 0;
    free(d->blines);
    d->blines = NULL;
    for (const char *q = d->html; q && (q = strstr(q, "data-line=\"")) != NULL;) {
        q += 11;
        if (n == cap) d->blines = realloc(d->blines, sizeof *d->blines * (size_t)(cap = cap ? cap * 2 : 256));
        d->blines[n++] = atoi(q);
    }
    if (n) qsort(d->blines, (size_t)n, sizeof *d->blines, cmp_int);
    int u = 0;
    for (int i = 0; i < n; i++)
        if (!u || d->blines[u - 1] != d->blines[i]) d->blines[u++] = d->blines[i];
    d->nblines = u;
}

void render_doc(Doc *d) {
    int bn;
    char *u = text_utf8(d, &bn, NULL);
    MdResult r;
    md_render(u, (size_t)bn, MD_SOURCE_LINES, &r);
    for (int i = 0; i < d->nheads; i++) free(d->heads[i].text), free(d->heads[i].id);
    free(d->heads);
    free(d->html);
    d->html = r.html;
    collect_block_lines(d);
    d->heads = r.headings;
    d->nheads = r.nheadings;
    if (d->head_active >= d->nheads) d->head_active = -1;
    outline_reload(d);
    follow_editor(d);
    count_text(d, u);
    free(u);
    update_status(d);
    push_preview(d);
}

/* ------------------------------------------------------------------ */
/* scrolling                                                           */
/* ------------------------------------------------------------------ */

static int char_y(Doc *d, int ci) {
    POINTL p = {0, 0};
    SendMessageW(d->editor, EM_POSFROMCHAR, (WPARAM)&p, ci);
    return p.y;
}

static int at_bottom(Doc *d) {
    SCROLLINFO si = {sizeof si, SIF_ALL};
    if (!GetScrollInfo(d->editor, SB_VERT, &si)) return 0;
    return si.nPos > 0 && si.nPos + (int)si.nPage >= si.nMax;
}

/* The fractional source line shown `offset` px below the top of the editor. */
double editor_top(Doc *d, int offset, int *bottom) {
    *bottom = at_bottom(d);
    RECT fr;
    SendMessageW(d->editor, EM_GETRECT, 0, (LPARAM)&fr);
    int y = fr.top + offset;
    POINTL pl = {fr.left + 2, y};
    int ci = (int)SendMessageW(d->editor, EM_CHARFROMPOS, 0, (LPARAM)&pl);
    int n;
    doc_text(d, &n);
    if (ci < 0) ci = 0;
    if (ci > n) ci = n;
    int line = line_of_char(d, ci);
    int y0 = char_y(d, doc_line_start(d, line));
    double frac = 0;
    if (line + 1 < d->nls) {
        int y1 = char_y(d, doc_line_start(d, line + 1));
        if (y1 > y0) frac = (double)(y - y0) / (double)(y1 - y0);
    }
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    return line + frac;
}

/* Scroll the editor so that fractional source line `fline` is at the top. */
void scroll_editor_to(Doc *d, double fline, int bottom) {
    POINT sp;
    SendMessageW(d->editor, EM_GETSCROLLPOS, 0, (LPARAM)&sp);
    int target;
    if (bottom) {
        d->from_preview = 1;
        SendMessageW(d->editor, WM_VSCROLL, SB_BOTTOM, 0);
        d->from_preview = 0;
        SendMessageW(d->editor, EM_GETSCROLLPOS, 0, (LPARAM)&d->last_scroll);
        return;
    }
    ensure_lines(d);
    int line = (int)fline;
    if (line < 0) line = 0;
    if (line >= d->nls) line = d->nls - 1;
    double frac = fline - line;
    RECT fr;
    SendMessageW(d->editor, EM_GETRECT, 0, (LPARAM)&fr);
    int y0 = char_y(d, d->ls[line]), y1 = line + 1 < d->nls ? char_y(d, d->ls[line + 1]) : y0;
    target = sp.y + (int)(y0 + frac * (y1 - y0)) - fr.top;
    if (target < 0) target = 0;
    if (abs(target - sp.y) < 1) return;
    POINT np = {sp.x, target};
    d->from_preview = 1;
    SendMessageW(d->editor, EM_SETSCROLLPOS, 0, (LPARAM)&np);
    d->from_preview = 0;
    SendMessageW(d->editor, EM_GETSCROLLPOS, 0, (LPARAM)&d->last_scroll);
    find_view_changed(d);
}

void preview_to(Doc *d, double fline, int bottom) {
    d->pv_top = fline;
    d->pv_bottom = bottom;
    if (!d->loaded) return;
    if (bottom) {
        run_js(d, "mdScrollToBottom()");
        return;
    }
    ensure_lines(d);
    char js[96];
    snprintf(js, sizeof js, "mdScrollToLine(%.3f,%d)", fline, d->nls);
    run_js(d, js);
}

void sync_preview(Doc *d) {
    int bottom;
    double top = editor_top(d, 0, &bottom);
    preview_to(d, top, bottom);
}

void set_active_heading(Doc *d, int idx) {
    if (idx >= d->nheads) idx = d->nheads - 1;
    if (idx == d->head_active) return;
    d->head_active = idx;
    InvalidateRect(d->outline, NULL, FALSE);
    outline_anchor(d);
}

int heading_for_line(Doc *d, int line, int bottom) {
    if (bottom && d->nheads) return d->nheads - 1;
    int idx = -1;
    for (int i = 0; i < d->nheads && d->heads[i].line <= line; i++) idx = i;
    return idx;
}

void follow_editor(Doc *d) {
    if (d->mode == MODE_PREVIEW) return;
    int bottom;
    double top = editor_top(d, dpi_scale(d, 24), &bottom);
    set_active_heading(d, heading_for_line(d, (int)top, bottom));
}

void editor_scrolled(Doc *d) {
    POINT sp;
    SendMessageW(d->editor, EM_GETSCROLLPOS, 0, (LPARAM)&sp);
    if (sp.x == d->last_scroll.x && sp.y == d->last_scroll.y) return;
    d->last_scroll = sp;
    find_view_changed(d);
    if (d->from_preview) return;
    if (d->mode == MODE_SPLIT && S.sync) sync_preview(d);
    follow_editor(d);
}

void go_to_line(Doc *d, int line) {
    int loc = doc_line_start(d, line);
    CHARRANGE cr = {loc, loc};
    SendMessageW(d->editor, EM_EXSETSEL, 0, (LPARAM)&cr);
    if (d->mode != MODE_PREVIEW) {
        POINT sp;
        SendMessageW(d->editor, EM_GETSCROLLPOS, 0, (LPARAM)&sp);
        RECT fr;
        SendMessageW(d->editor, EM_GETRECT, 0, (LPARAM)&fr);
        POINT np = {sp.x, sp.y + char_y(d, loc) - fr.top - dpi_scale(d, 8)};
        if (np.y < 0) np.y = 0;
        SendMessageW(d->editor, EM_SETSCROLLPOS, 0, (LPARAM)&np);
        SetFocus(d->editor);
    }
    preview_to(d, (double)line, 0);
}

/* ------------------------------------------------------------------ */
/* selection: preview ↔ editor                                         */
/* ------------------------------------------------------------------ */

static int is_markup16(wchar_t c) { return c == '*' || c == '_' || c == '~' || c == '=' || c == '`' || c == '\\'; }
static int is_space16(wchar_t c) { return c == ' ' || c == '\n' || c == '\t' || c == '\r' || c == 0xA0 || c == 0x3000; }

/* Drop Markdown markup characters and collapse whitespace; idx[] maps back to the source. */
static int squash16(const wchar_t *s, int n, wchar_t *out, int *idx, int base) {
    int m = 0, ws = 0;
    for (int i = 0; i < n; i++) {
        wchar_t c = s[i];
        if (is_markup16(c)) continue;
        if (is_space16(c)) {
            if (m && !ws) {
                out[m] = ' ';
                if (idx) idx[m] = base + i;
                m++;
            }
            ws = 1;
            continue;
        }
        ws = 0;
        out[m] = c;
        if (idx) idx[m] = base + i;
        m++;
    }
    while (m && out[m - 1] == ' ') m--;
    return m;
}

/* The source range of text selected in the preview: the selection's block
   starts at source line `line`; `occ` says which occurrence of the text inside
   that block was selected. */
int map_preview_selection(Doc *d, const wchar_t *text, int line, int end_line, int occ, int *oa, int *ob) {
    ensure_lines(d);
    if (line < 0 || line >= d->nls) return 0;
    int n;
    const wchar_t *c = doc_text(d, &n);
    int last = end_line > line ? end_line : line;
    if (last >= d->nls) last = d->nls - 1;
    while (last + 1 < d->nls) { /* extend to the end of the paragraph */
        int a = d->ls[last + 1], b = doc_line_end(d, last + 1), blank = 1;
        for (int i = a; i < b; i++) blank &= is_space16(c[i]);
        if (blank) break;
        last++;
    }
    int a = d->ls[line], b = doc_line_end(d, last);
    int tn = (int)wcslen(text);
    wchar_t *hay = malloc(sizeof *hay * (size_t)(b - a + 1)), *needle = malloc(sizeof *needle * (size_t)(tn + 1));
    int *idx = malloc(sizeof *idx * (size_t)(b - a + 1));
    int hn = squash16(c + a, b - a, hay, idx, a), nn = squash16(text, tn, needle, NULL, 0), skip = 0;
    while (skip < nn && needle[skip] == ' ') skip++;
    int found = 0, seen = 0;
    for (int i = 0; nn > skip && i + (nn - skip) <= hn; i++) {
        if (memcmp(hay + i, needle + skip, sizeof *hay * (size_t)(nn - skip))) continue;
        if (!found || seen <= occ) {
            *oa = idx[i];
            *ob = idx[i + nn - skip - 1] + 1;
            found = 1;
        }
        if (seen++ == occ) break;
    }
    free(hay);
    free(needle);
    free(idx);
    return found;
}

/* Where a line's text starts, after quote, list, task, heading and table markers. */
static int content_start(const wchar_t *c, int a, int b) {
    int i = a;
    for (;;) {
        while (i < b && (c[i] == ' ' || c[i] == '\t')) i++;
        if (i < b && c[i] == '>') { i++; continue; }
        break;
    }
    if (i + 1 < b && (c[i] == '-' || c[i] == '*' || c[i] == '+') && c[i + 1] == ' ') {
        i += 2;
    } else {
        int j = i;
        while (j < b && j - i < 9 && c[j] >= '0' && c[j] <= '9') j++;
        if (j > i && j + 1 < b && (c[j] == '.' || c[j] == ')') && c[j + 1] == ' ') i = j + 2;
    }
    while (i < b && c[i] == ' ') i++;
    if (i + 3 < b && c[i] == '[' && (c[i + 1] == ' ' || c[i + 1] == 'x' || c[i + 1] == 'X') && c[i + 2] == ']' && c[i + 3] == ' ') i += 4;
    int h = i;
    while (h < b && h - i < 6 && c[h] == '#') h++;
    if (h > i && (h == b || c[h] == ' ')) i = h;
    if (i < b && c[i] == '|') i++;
    while (i < b && c[i] == ' ') i++;
    return i;
}

static int is_stop16(wchar_t c) { return c == '[' || c == ']' || c == '|' || c == '<' || c == '>' || c == '$'; }

static int link_tail(const wchar_t *c, int cs, int q) {
    int j = q - 1;
    while (j > cs && c[j] != '(') j--;
    return c[j] == '(' && j > cs && c[j - 1] == ']' ? j - 1 : 0;
}

static int block_line(Doc *d, int line) {
    int lo = 0, hi = d->nblines - 1, ans = 0;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (d->blines[mid] <= line) { ans = d->blines[mid]; lo = mid + 1; }
        else hi = mid - 1;
    }
    return ans;
}

static void put_anchor(Doc *d, Buf *js, const wchar_t *c, int line, int a, int b, int end) {
    int blk = block_line(d, line);
    int base = d->ls[blk < d->nls ? blk : d->nls - 1], stop = end ? b : a;
    if (stop < base) base = stop;
    wchar_t *hay = malloc(sizeof *hay * (size_t)(stop - base + 1)), *nd = malloc(sizeof *nd * (size_t)(b - a + 1));
    int hn = squash16(c + base, stop - base, hay, NULL, 0), nn = squash16(c + a, b - a, nd, NULL, 0), occ = 0;
    for (int i = 0; nn && i + nn <= hn; i++) occ += !memcmp(hay + i, nd, sizeof *nd * (size_t)nn);
    if (end) occ--;
    buf_printf(js, "{\"line\":%d,\"occ\":%d,\"text\":", blk, occ < 0 ? 0 : occ);
    if (nn) {
        nd[nn] = 0;
        char *u = utf8(nd);
        js_str(js, u);
        free(u);
    } else {
        buf_puts(js, "null");
    }
    buf_putc(js, '}');
    free(hay);
    free(nd);
}

/* Select in the preview what is selected in the editor (or clear it). */
void push_selection(Doc *d) {
    if (!d->loaded) return;
    int s0, e0, n;
    get_sel(d, &s0, &e0);
    if (e0 <= s0) {
        if (d->pv_sel) run_js(d, "mdSelectSource(null)");
        d->pv_sel = 0;
        return;
    }
    ensure_lines(d);
    const wchar_t *c = doc_text(d, &n);
    if (e0 > n) e0 = n;
    int sl = line_of_char(d, s0), el = line_of_char(d, e0);
    int p = s0, le, cs;
    for (;;) {
        le = doc_line_end(d, sl);
        cs = content_start(c, d->ls[sl], le);
        if (p < cs) p = cs;
        while (p < le && (is_markup16(c[p]) || is_space16(c[p]) || c[p] == '[' || c[p] == '$' || (c[p] == '!' && p + 1 < le && c[p + 1] == '[')))
            p++;
        if (p < le || sl >= el) break;
        p = d->ls[++sl];
    }
    int q = p;
    for (int kept = 0; q < le && kept < 12 && !is_stop16(c[q]); q++) kept += !is_markup16(c[q]) && !is_space16(c[q]);

    int l2 = el, q2 = e0, cs2;
    for (;;) {
        int le2 = doc_line_end(d, l2);
        cs2 = content_start(c, d->ls[l2], le2);
        if (q2 > le2) q2 = le2;
        while (q2 > cs2) {
            wchar_t ch = c[q2 - 1];
            int lt;
            if (is_markup16(ch) || is_space16(ch) || ch == ']' || ch == '$') q2--;
            else if (ch == ')' && (lt = link_tail(c, cs2, q2)) != 0) q2 = lt;
            else break;
        }
        if (q2 > cs2 || l2 <= sl) break;
        l2--;
        q2 = doc_line_end(d, l2);
    }
    int p2 = q2;
    for (int kept = 0; p2 > cs2 && kept < 12 && !is_stop16(c[p2 - 1]) && !(c[p2 - 1] == ')' && link_tail(c, cs2, p2)); p2--)
        kept += !is_markup16(c[p2 - 1]) && !is_space16(c[p2 - 1]);

    Buf js;
    buf_init(&js);
    buf_puts(&js, "mdSelectSource({\"s\":");
    put_anchor(d, &js, c, sl, p, q, 0);
    buf_puts(&js, ",\"e\":");
    put_anchor(d, &js, c, l2, p2, q2, 1);
    buf_puts(&js, "})");
    run_js(d, buf_cstr(&js));
    buf_free(&js);
    d->pv_sel = 1;
}

/* ------------------------------------------------------------------ */
/* a little JSON reading (messages from the preview)                   */
/* ------------------------------------------------------------------ */

static const char *jskip_ws(const char *p) {
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
    return p;
}

static const char *jskip_value(const char *p) {
    p = jskip_ws(p);
    if (*p == '"') {
        for (p++; *p && *p != '"'; p++)
            if (*p == '\\' && p[1]) p++;
        return *p ? p + 1 : p;
    }
    if (*p == '{' || *p == '[') {
        int depth = 0;
        for (; *p; p++) {
            if (*p == '"') {
                p = jskip_value(p) - 1;
                continue;
            }
            if (*p == '{' || *p == '[') depth++;
            else if (*p == '}' || *p == ']') {
                if (--depth == 0) return p + 1;
            }
        }
        return p;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']') p++;
    return p;
}

/* the value of a top-level key, or NULL */
static const char *jget(const char *js, const char *key) {
    const char *p = jskip_ws(js);
    if (*p != '{') return NULL;
    p++;
    size_t kl = strlen(key);
    for (;;) {
        p = jskip_ws(p);
        if (*p != '"') return NULL;
        const char *k = p + 1, *ke = jskip_value(p) - 1;
        p = jskip_ws(ke + 1);
        if (*p != ':') return NULL;
        p = jskip_ws(p + 1);
        if ((size_t)(ke - k) == kl && !strncmp(k, key, kl)) return p;
        p = jskip_ws(jskip_value(p));
        if (*p != ',') return NULL;
        p++;
    }
}

static double jnum(const char *js, const char *key, double def) {
    const char *v = jget(js, key);
    return v && (*v == '-' || (*v >= '0' && *v <= '9')) ? atof(v) : def;
}

static int jbool(const char *js, const char *key) {
    const char *v = jget(js, key);
    return v && !strncmp(v, "true", 4);
}

/* malloc'd UTF-8 string value, or NULL */
static char *jstr(const char *js, const char *key) {
    const char *v = jget(js, key);
    if (!v || *v != '"') return NULL;
    Buf b;
    buf_init(&b);
    for (const char *p = v + 1; *p && *p != '"'; p++) {
        if (*p != '\\') {
            buf_putc(&b, *p);
            continue;
        }
        p++;
        switch (*p) {
        case 'n': buf_putc(&b, '\n'); break;
        case 't': buf_putc(&b, '\t'); break;
        case 'r': buf_putc(&b, '\r'); break;
        case 'b': buf_putc(&b, '\b'); break;
        case 'f': buf_putc(&b, '\f'); break;
        case 'u': {
            unsigned cp = 0;
            sscanf(p + 1, "%4x", &cp);
            p += 4;
            if (cp >= 0xD800 && cp < 0xDC00 && p[1] == '\\' && p[2] == 'u') {
                unsigned lo = 0;
                sscanf(p + 3, "%4x", &lo);
                if (lo >= 0xDC00 && lo < 0xE000) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    p += 6;
                }
            }
            char o[4];
            int L = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
            if (L == 1) o[0] = (char)cp;
            else if (L == 2) o[0] = (char)(0xC0 | (cp >> 6)), o[1] = (char)(0x80 | (cp & 0x3F));
            else if (L == 3) o[0] = (char)(0xE0 | (cp >> 12)), o[1] = (char)(0x80 | ((cp >> 6) & 0x3F)), o[2] = (char)(0x80 | (cp & 0x3F));
            else o[0] = (char)(0xF0 | (cp >> 18)), o[1] = (char)(0x80 | ((cp >> 12) & 0x3F)), o[2] = (char)(0x80 | ((cp >> 6) & 0x3F)),
                 o[3] = (char)(0x80 | (cp & 0x3F));
            buf_put(&b, o, (size_t)L);
            break;
        }
        default: buf_putc(&b, *p);
        }
        if (!*p) break;
    }
    return buf_detach(&b);
}

void preview_message(Doc *d, const char *json) {
    char *type = jstr(json, "type");
    if (!type) return;
    if (!strcmp(type, "task")) {
        toggle_task(d, (int)jnum(json, "line", -1));
    } else if (!strcmp(type, "link")) {
        char *href = jstr(json, "href");
        if (href) open_link(d, href);
        free(href);
    } else if (!strcmp(type, "select") && d->mode != MODE_EDITOR) {
        char *text = jstr(json, "text");
        int a, b;
        if (text) {
            wchar_t *w = wide(text);
            if (map_preview_selection(d, w, (int)jnum(json, "line", -1), (int)jnum(json, "endLine", -1), (int)jnum(json, "occ", 0), &a, &b)) {
                d->sel_from_preview = 1;
                CHARRANGE cr = {a, b};
                SendMessageW(d->editor, EM_EXSETSEL, 0, (LPARAM)&cr);
                d->sel_from_preview = 0;
                d->pv_sel = 1;
            }
            free(w);
        }
        free(text);
    } else if (!strcmp(type, "scroll") && d->mode != MODE_EDITOR) {
        int line = (int)jnum(json, "line", -1), bottom = jbool(json, "bottom");
        d->pv_top = jnum(json, "top", 0);
        d->pv_bottom = bottom;
        set_active_heading(d, line < 0 && !bottom ? -1 : heading_for_line(d, line, bottom));
        if (d->mode == MODE_SPLIT && S.sync) scroll_editor_to(d, d->pv_top, bottom);
    }
    free(type);
}

/* ------------------------------------------------------------------ */
/* formatting                                                          */
/* ------------------------------------------------------------------ */

static int spans_fresh(Doc *d) {
    int n;
    doc_text(d, &n);
    return d->fsp_len == n;
}

/* The innermost span of `kind` that holds the selection (or, for a caret, has
   it strictly inside). Returns 0 when there is none or the spans are out of date. */
static int format_span(Doc *d, int kind, int ra, int rb, int *a, int *b, int *marker) {
    if (!spans_fresh(d)) return 0;
    int found = 0, m = 0;
    for (int i = 0; i < d->nfsp; i++) {
        FSpan *f = &d->fsp[i];
        if (f->kind != kind || ra < f->a || rb > f->b) continue;
        if (ra == rb && (ra == f->a || ra == f->b)) continue;
        if (!found || f->b - f->a < *b - *a) *a = f->a, *b = f->b, m = f->marker;
        found = 1;
    }
    if (marker) *marker = m;
    return found;
}

int format_state(Doc *d, int kind) {
    int ra, rb, a, b;
    get_sel(d, &ra, &rb);
    return format_span(d, kind, ra, rb, &a, &b, NULL);
}

static int unwrap_span(Doc *d, int kind) {
    int ra, rb, a, b, marker;
    get_sel(d, &ra, &rb);
    if (!format_span(d, kind, ra, rb, &a, &b, &marker)) return 0;
    int L = marker;
    if (!L || b - a < 2 * L) return 0;
    int lo = ra < a + L ? a + L : ra > b - L ? b - L : ra;
    int hi = rb < a + L ? a + L : rb > b - L ? b - L : rb;
    int n;
    const wchar_t *t = doc_text(d, &n);
    wchar_t *inner = malloc(sizeof *inner * (size_t)(b - a - 2 * L + 1));
    memcpy(inner, t + a + L, sizeof *inner * (size_t)(b - a - 2 * L));
    inner[b - a - 2 * L] = 0;
    replace_text(d, a, b, inner);
    free(inner);
    set_sel(d, lo - L, hi - L);
    return 1;
}

static wchar_t *substr(Doc *d, int a, int b) {
    int n;
    const wchar_t *t = doc_text(d, &n);
    if (b > n) b = n;
    if (a > b) a = b;
    wchar_t *s = malloc(sizeof *s * (size_t)(b - a + 1));
    memcpy(s, t + a, sizeof *s * (size_t)(b - a));
    s[b - a] = 0;
    return s;
}

/* Toggle inline markup around the selection. `kind` is the highlighter's span
   kind for it (-1 if it has none): inside such a span the markers are removed. */
static void wrap_action(Doc *d, const wchar_t *pre, const wchar_t *post, const char *placeholder, int kind) {
    int ra, rb;
    get_sel(d, &ra, &rb);
    int pl = (int)wcslen(pre), ql = (int)wcslen(post);
    wchar_t *ph = wide(placeholder);
    WBuf o = {0};
    if (kind >= 0 && spans_fresh(d)) {
        if (!unwrap_span(d, kind)) {
            wchar_t *inner = rb > ra ? substr(d, ra, rb) : wdup(ph);
            wb_puts(&o, pre);
            wb_puts(&o, inner);
            wb_puts(&o, post);
            replace_text(d, ra, rb, wb_str(&o));
            set_sel(d, ra + pl, ra + pl + (int)wcslen(inner));
            free(inner);
        }
        free(ph);
        free(o.s);
        return;
    }
    int n;
    const wchar_t *t = doc_text(d, &n);
    if (ra >= pl && rb + ql <= n && !wcsncmp(t + ra - pl, pre, (size_t)pl) && !wcsncmp(t + rb, post, (size_t)ql)) {
        wchar_t *inner = substr(d, ra, rb);
        replace_text(d, ra - pl, rb + ql, inner);
        set_sel(d, ra - pl, rb - pl);
        free(inner);
    } else if (rb - ra >= pl + ql && !wcsncmp(t + ra, pre, (size_t)pl) && !wcsncmp(t + rb - ql, post, (size_t)ql)) {
        wchar_t *inner = substr(d, ra + pl, rb - ql);
        replace_text(d, ra, rb, inner);
        set_sel(d, ra, ra + (int)wcslen(inner));
        free(inner);
    } else {
        wchar_t *inner = rb > ra ? substr(d, ra, rb) : wdup(ph);
        wb_puts(&o, pre);
        wb_puts(&o, inner);
        wb_puts(&o, post);
        replace_text(d, ra, rb, wb_str(&o));
        set_sel(d, ra + pl, ra + pl + (int)wcslen(inner));
        free(inner);
    }
    free(ph);
    free(o.s);
}

static void insert_block(Doc *d, const wchar_t *text, int caret, int sel_len) {
    int ra, rb, n;
    get_sel(d, &ra, &rb);
    const wchar_t *t = doc_text(d, &n);
    WBuf b = {0};
    int lead = 0;
    if (ra > 0 && t[ra - 1] != '\n') {
        wb_puts(&b, L"\n\n");
        lead = 2;
    }
    wb_puts(&b, text);
    replace_text(d, ra, rb, wb_str(&b));
    if (caret >= 0) set_sel(d, ra + lead + caret, ra + lead + caret + sel_len);
    free(b.s);
}

typedef enum { LINE_HEADING, LINE_QUOTE, LINE_UL, LINE_OL, LINE_TASK, LINE_INDENT, LINE_OUTDENT } LineOp;

/* Length of a list marker (incl. task box) at p, or 0. */
static int list_marker_len(const wchar_t *p, int *kind) {
    int k = 0;
    if ((p[0] == '-' || p[0] == '*' || p[0] == '+') && p[1] == ' ') {
        k = 2;
        *kind = LINE_UL;
    } else {
        while (p[k] >= '0' && p[k] <= '9' && k < 9) k++;
        if (k && (p[k] == '.' || p[k] == ')') && p[k + 1] == ' ') {
            k += 2;
            *kind = LINE_OL;
        } else return 0;
    }
    if (p[k] == '[' && (p[k + 1] == ' ' || p[k + 1] == 'x' || p[k + 1] == 'X') && p[k + 2] == ']' && p[k + 3] == ' ') {
        k += 4;
        *kind = LINE_TASK;
    }
    return k;
}

static void line_op(Doc *d, LineOp op, int level) {
    int ra, rb, la, lb;
    get_sel(d, &ra, &rb);
    line_range(d, ra, rb, &la, &lb);
    wchar_t *blk = substr(d, la, lb);
    int bl = (int)wcslen(blk), trailing_nl = bl && blk[bl - 1] == '\n';
    if (trailing_nl) blk[--bl] = 0;

    int cap = 64, n = 0;
    wchar_t **lines = malloc(sizeof *lines * (size_t)cap);
    for (wchar_t *p = blk;;) {
        if (n == cap) lines = realloc(lines, sizeof *lines * (size_t)(cap *= 2));
        lines[n++] = p;
        wchar_t *nl = wcschr(p, '\n');
        if (!nl) break;
        *nl = 0;
        p = nl + 1;
    }
    int all = 1, any = 0;
    for (int i = 0; i < n; i++) {
        const wchar_t *t = lines[i];
        while (*t == ' ') t++;
        if (!*t) continue;
        any = 1;
        int kind = -1;
        if (op == LINE_QUOTE) {
            if (*t != '>') all = 0;
        } else if (op == LINE_UL || op == LINE_OL || op == LINE_TASK) {
            if (!list_marker_len(t, &kind) || kind != (int)op) all = 0;
        }
    }
    if (!any) all = 0;

    WBuf o = {0};
    int num = 1;
    for (int i = 0; i < n; i++) {
        const wchar_t *line = lines[i], *t = line;
        while (*t == ' ') t++;
        int ind = (int)(t - line), empty = !*t;
        switch (op) {
        case LINE_HEADING: {
            int h = 0, had = 0;
            while (t[h] == '#') h++;
            const wchar_t *body = t;
            if (h >= 1 && h <= 6 && (t[h] == ' ' || !t[h])) {
                body = t + h;
                while (*body == ' ') body++;
                had = h;
            }
            wb_put(&o, line, ind);
            if (level > 0 && had != level && !(empty && n > 1)) {
                for (int k = 0; k < level; k++) wb_putc(&o, '#');
                wb_putc(&o, ' ');
            }
            wb_puts(&o, body);
            break;
        }
        case LINE_QUOTE:
            if (all) {
                const wchar_t *b = t;
                if (*b == '>') b++;
                if (*b == ' ') b++;
                wb_put(&o, line, ind);
                wb_puts(&o, b);
            } else if (empty && n > 1) {
                wb_puts(&o, L">");
            } else {
                wb_puts(&o, L"> ");
                wb_puts(&o, line);
            }
            break;
        case LINE_UL:
        case LINE_OL:
        case LINE_TASK: {
            int kind = 0, ml = list_marker_len(t, &kind);
            wb_put(&o, line, ind);
            if (empty && n > 1) break;
            if (!all) {
                if (op == LINE_UL) wb_puts(&o, L"- ");
                else if (op == LINE_OL) {
                    wchar_t nb[16];
                    swprintf(nb, 16, L"%d. ", num++);
                    wb_puts(&o, nb);
                } else wb_puts(&o, L"- [ ] ");
            }
            wb_puts(&o, t + ml);
            break;
        }
        case LINE_INDENT:
            if (!empty) wb_puts(&o, L"    ");
            wb_puts(&o, line);
            break;
        case LINE_OUTDENT:
            wb_puts(&o, line + (ind < 4 ? ind : 4));
            break;
        }
        if (i < n - 1) wb_putc(&o, '\n');
    }
    int out_len = o.n;
    if (trailing_nl) wb_putc(&o, '\n');
    replace_text(d, la, lb, wb_str(&o));
    if (ra == rb && n == 1) {
        int old_tail = la + (lb - la - (trailing_nl ? 1 : 0)) - ra;
        int pos = la + (out_len > old_tail ? out_len - old_tail : 0);
        set_sel(d, pos, pos);
    } else {
        set_sel(d, la, la + out_len);
    }
    free(o.s);
    free(lines);
    free(blk);
}

/* Return key inside lists / quotes: continue the list or end it. */
static int handle_newline(Doc *d) {
    int ra, rb, n;
    get_sel(d, &ra, &rb);
    if (rb > ra || (d->composing & 1)) return 0;
    const wchar_t *t = doc_text(d, &n);
    int la = ra;
    while (la > 0 && t[la - 1] != '\n') la--;
    wchar_t *u = substr(d, la, ra);
    int p = 0;
    while (u[p] == ' ') p++;
    int qs = p;
    while (u[p] == '>') {
        p++;
        if (u[p] == ' ') p++;
    }
    int quoted = p > qs, kind = 0, ml = list_marker_len(u + p, &kind);
    if (!ml && !quoted) {
        free(u);
        return 0;
    }
    const wchar_t *rest = u + p + ml;
    while (*rest == ' ') rest++;
    int line_end = ra;
    while (line_end < n && t[line_end] != '\n') line_end++;
    if (!*rest && ra == line_end) { /* empty item: end the list */
        replace_text(d, la, ra, L"");
        free(u);
        return 1;
    }
    WBuf b = {0};
    wb_putc(&b, '\n');
    wb_put(&b, u, p);
    if (ml) {
        const wchar_t *m = u + p;
        if (kind == LINE_OL || (kind == LINE_TASK && m[0] >= '0' && m[0] <= '9')) {
            int k = 0;
            while (m[k] >= '0' && m[k] <= '9') k++;
            wchar_t nb[24];
            swprintf(nb, 24, L"%ld%c ", wcstol(m, NULL, 10) + 1, m[k]);
            wb_puts(&b, nb);
        } else {
            wb_putc(&b, m[0]);
            wb_putc(&b, ' ');
        }
        if (kind == LINE_TASK) wb_puts(&b, L"[ ] ");
    }
    replace_text(d, ra, rb, wb_str(&b));
    set_sel(d, ra + b.n, ra + b.n);
    free(b.s);
    free(u);
    return 1;
}

static int handle_tab(Doc *d, int indent) {
    int ra, rb, la, lb;
    get_sel(d, &ra, &rb);
    line_range(d, ra, rb, &la, &lb);
    wchar_t *u = substr(d, la, lb);
    wchar_t *nl = wcschr(u, '\n');
    int multi = nl && nl[1];
    const wchar_t *t = u;
    while (*t == ' ') t++;
    int kind;
    if (multi || list_marker_len(t, &kind) || !indent) line_op(d, indent ? LINE_INDENT : LINE_OUTDENT, 0);
    else {
        replace_text(d, ra, rb, L"    ");
        set_sel(d, ra + 4, ra + 4);
    }
    free(u);
    return 1;
}

void toggle_task(Doc *d, int line) {
    ensure_lines(d);
    if (line < 0 || line >= d->nls) return;
    int ls = doc_line_start(d, line), le = doc_line_end(d, line);
    wchar_t *u = substr(d, ls, le);
    char *source = utf8(u);
    int box = md_task_offset(source);
    free(source);
    if (box >= 0) {
        int a, b;
        get_sel(d, &a, &b);
        replace_text(d, ls + box, ls + box + 1, u[box] == ' ' ? L"x" : L" ");
        set_sel(d, a, b);
    }
    free(u);
}

static void link_action(Doc *d) {
    int ra, rb;
    get_sel(d, &ra, &rb);
    wchar_t *sel = substr(d, ra, rb);
    WBuf o = {0};
    if (rb > ra && (!wcsncmp(sel, L"http://", 7) || !wcsncmp(sel, L"https://", 8))) {
        wchar_t *lt = wide(T("链接文本"));
        wb_putc(&o, '[');
        wb_puts(&o, lt);
        wb_puts(&o, L"](");
        wb_puts(&o, sel);
        wb_putc(&o, ')');
        replace_text(d, ra, rb, wb_str(&o));
        set_sel(d, ra + 1, ra + 1 + (int)wcslen(lt));
        free(lt);
    } else {
        wchar_t *text = rb > ra ? wdup(sel) : wide(T("链接文本"));
        wb_putc(&o, '[');
        wb_puts(&o, text);
        wb_puts(&o, L"](https://)");
        replace_text(d, ra, rb, wb_str(&o));
        int at = ra + 1 + (int)wcslen(text) + 2;
        set_sel(d, at, at + 8);
        free(text);
    }
    free(o.s);
    free(sel);
}

static void codeblock_action(Doc *d) {
    int ra, rb;
    get_sel(d, &ra, &rb);
    if (rb > ra) {
        int la, lb;
        line_range(d, ra, rb, &la, &lb);
        wchar_t *blk = substr(d, la, lb);
        WBuf o = {0};
        wb_puts(&o, L"```\n");
        wb_puts(&o, blk);
        if (!o.n || o.s[o.n - 1] != '\n') wb_putc(&o, '\n');
        wb_puts(&o, L"```\n");
        replace_text(d, la, lb, wb_str(&o));
        set_sel(d, la + 3, la + 3);
        free(o.s);
        free(blk);
        return;
    }
    insert_block(d, L"```\n\n```\n", 3, 0);
}

enum { TABLE_MAX_COLS = 30, TABLE_MAX_ROWS = 200 };

static void insert_table(Doc *d, long cols, long rows) {
    if (cols < 1) cols = 1;
    if (cols > TABLE_MAX_COLS) cols = TABLE_MAX_COLS;
    if (rows < 1) rows = 1;
    if (rows > TABLE_MAX_ROWS) rows = TABLE_MAX_ROWS;
    Buf b;
    buf_init(&b);
    for (long c = 0; c < cols; c++) buf_printf(&b, T("| 列 %ld "), c + 1);
    buf_puts(&b, "|\n");
    for (long c = 0; c < cols; c++) buf_puts(&b, "| --- ");
    buf_puts(&b, "|\n");
    for (long r = 0; r < rows; r++) {
        for (long c = 0; c < cols; c++) buf_puts(&b, "|     ");
        buf_puts(&b, "|\n");
    }
    char first[64];
    snprintf(first, sizeof first, T("| 列 %ld "), 1L);
    wchar_t *w = wide(buf_cstr(&b)), *f = wide(first);
    insert_block(d, w, 2, (int)wcslen(f) - 3);
    free(w);
    free(f);
    buf_free(&b);
}

static void table_dialog(Doc *d) {
    static long cols = 3, rows = 2;
    wchar_t c[16], r[16];
    swprintf(c, 16, L"%ld", cols);
    swprintf(r, 16, L"%ld", rows);
    wchar_t *vals[2] = {wdup(c), wdup(r)};
    const char *labels[2] = {T("列数"), T("行数")};
    if (prompt(d->hwnd, T("插入表格"), T("第一行为表头，不计入行数。"), 2, labels, vals, T("插入"), 1)) {
        cols = wcstol(vals[0], NULL, 10);
        rows = wcstol(vals[1], NULL, 10);
        if (cols < 1) cols = 1;
        if (cols > TABLE_MAX_COLS) cols = TABLE_MAX_COLS;
        if (rows < 1) rows = 1;
        if (rows > TABLE_MAX_ROWS) rows = TABLE_MAX_ROWS;
        insert_table(d, cols, rows);
    }
    free(vals[0]);
    free(vals[1]);
}

static void do_format(Doc *d, int cmd) {
    switch (cmd) {
    case CMD_BOLD: wrap_action(d, L"**", L"**", T("粗体文本"), HL_STRONG); break;
    case CMD_ITALIC: wrap_action(d, L"*", L"*", T("斜体文本"), HL_EMPH); break;
    case CMD_STRIKE: wrap_action(d, L"~~", L"~~", T("删除线文本"), HL_STRIKE); break;
    case CMD_MARK: wrap_action(d, L"==", L"==", T("高亮文本"), -1); break;
    case CMD_CODE: wrap_action(d, L"`", L"`", "code", HL_CODE); break;
    case CMD_LINK: link_action(d); break;
    case CMD_H0: case CMD_H1: case CMD_H2: case CMD_H3: case CMD_H4: case CMD_H5: case CMD_H6:
        line_op(d, LINE_HEADING, cmd - CMD_H0);
        break;
    case CMD_QUOTE: line_op(d, LINE_QUOTE, 0); break;
    case CMD_UL: line_op(d, LINE_UL, 0); break;
    case CMD_OL: line_op(d, LINE_OL, 0); break;
    case CMD_TASK: line_op(d, LINE_TASK, 0); break;
    case CMD_CODEBLOCK: codeblock_action(d); break;
    case CMD_INDENT: line_op(d, LINE_INDENT, 0); break;
    case CMD_OUTDENT: line_op(d, LINE_OUTDENT, 0); break;
    }
    update_toolbar_state(d);
}

typedef struct {
    Doc *d;
    int cmd;
} PendingFormat;

static void with_selection_done(void *ctx, const char *json) {
    PendingFormat *pf = ctx;
    Doc *d = pf->d;
    int cmd = pf->cmd;
    free(pf);
    if (!doc_alive(d)) return;
    int a, b, ok = 0;
    char *text = json ? jstr(json, "text") : NULL;
    if (text) {
        wchar_t *w = wide(text);
        if (map_preview_selection(d, w, (int)jnum(json, "line", -1), (int)jnum(json, "endLine", -1), (int)jnum(json, "occ", 0), &a, &b)) {
            CHARRANGE cr = {a, b};
            SendMessageW(d->editor, EM_EXSETSEL, 0, (LPARAM)&cr);
            ok = 1;
        }
        free(w);
        free(text);
    }
    if (ok) do_format(d, cmd);
    else MessageBeep(MB_OK);
}

/* In reading mode the editor is hidden: first select, in the source, the text
   the user selected in the preview, then format it. */
void format_command(Doc *d, int cmd) {
    if (cmd == CMD_TABLE) {
        table_dialog(d);
        return;
    }
    if (cmd == CMD_HR) {
        insert_block(d, L"---\n\n", 5, 0);
        return;
    }
    if (cmd == CMD_TOC) {
        insert_block(d, L"[TOC]\n\n", 7, 0);
        return;
    }
    if (d->mode != MODE_PREVIEW || !d->loaded) {
        do_format(d, cmd);
        return;
    }
    PendingFormat *pf = malloc(sizeof *pf);
    pf->d = d;
    pf->cmd = cmd;
    wv_eval_cb(d->wv, "mdSelectionInfo()", with_selection_done, pf);
}

/* ------------------------------------------------------------------ */
/* files dropped or pasted into the editor                             */
/* ------------------------------------------------------------------ */

/* a/b/c relative to the folder of the document, with forward slashes */
static wchar_t *relpath(const wchar_t *from_dir, const wchar_t *to) {
    wchar_t *a = wdup(from_dir), *b = wdup(to), *A[256], *B[256], *ctx;
    int na = 0, nb = 0;
    for (wchar_t *t = wcstok(a, L"\\/", &ctx); t && na < 256; t = wcstok(NULL, L"\\/", &ctx)) A[na++] = t;
    for (wchar_t *t = wcstok(b, L"\\/", &ctx); t && nb < 256; t = wcstok(NULL, L"\\/", &ctx)) B[nb++] = t;
    int k = 0;
    while (k < na && k < nb - 1 && !_wcsicmp(A[k], B[k])) k++;
    WBuf r = {0};
    if (k < 2 || na - k > 4) {
        Buf u;
        buf_init(&u);
        file_url(to, 0, &u);
        wb_putu(&r, buf_cstr(&u));
        buf_free(&u);
    } else {
        for (int i = k; i < na; i++) wb_puts(&r, L"../");
        for (int i = k; i < nb; i++) {
            wb_puts(&r, B[i]);
            if (i < nb - 1) wb_putc(&r, '/');
        }
    }
    free(a);
    free(b);
    return r.s ? r.s : wdup(L"");
}

void insert_file_links(Doc *d, int at_a, int at_b, wchar_t **paths, int n) {
    WBuf b = {0};
    wchar_t dir[MAX_PATH * 2] = L"";
    if (d->path) {
        wcsncpy(dir, d->path, MAX_PATH * 2 - 1);
        wchar_t *s = wcsrchr(dir, L'\\');
        if (s) *s = 0;
    }
    for (int i = 0; i < n; i++) {
        const wchar_t *path = paths[i];
        if (has_ext(path, MD_EXTS)) {
            open_path(d, path);
            continue;
        }
        const wchar_t *name = base_name(path);
        int img = has_ext(path, IMG_EXTS);
        if (b.n) wb_putc(&b, '\n');
        wb_puts(&b, img ? L"![" : L"[");
        const wchar_t *dot = wcsrchr(name, '.');
        wb_put(&b, name, img && dot ? (int)(dot - name) : (int)wcslen(name));
        wb_puts(&b, L"](");
        wchar_t *rel = dir[0] ? relpath(dir, path) : NULL;
        if (!rel) {
            Buf u;
            buf_init(&u);
            file_url(path, 0, &u);
            rel = wide(buf_cstr(&u));
            buf_free(&u);
        }
        if (wcspbrk(rel, L" ()<>")) {
            wb_putc(&b, '<');
            wb_puts(&b, rel);
            wb_putc(&b, '>');
        } else {
            wb_puts(&b, rel);
        }
        free(rel);
        wb_putc(&b, ')');
    }
    if (b.n) {
        replace_text(d, at_a, at_b, b.s);
        set_sel(d, at_a + b.n, at_a + b.n);
    }
    free(b.s);
}

static void insert_hdrop(Doc *d, HDROP drop, int at_a, int at_b) {
    UINT n = DragQueryFileW(drop, 0xFFFFFFFF, NULL, 0);
    wchar_t **paths = calloc(n + 1, sizeof *paths);
    for (UINT i = 0; i < n; i++) {
        UINT len = DragQueryFileW(drop, i, NULL, 0);
        paths[i] = malloc(sizeof(wchar_t) * (len + 1));
        DragQueryFileW(drop, i, paths[i], len + 1);
    }
    insert_file_links(d, at_a, at_b, paths, (int)n);
    for (UINT i = 0; i < n; i++) free(paths[i]);
    free(paths);
}

/* GDI+ flat API, for turning a pasted bitmap into a PNG */
typedef struct {
    UINT32 GdiplusVersion;
    void *DebugEventCallback;
    BOOL SuppressBackgroundThread, SuppressExternalCodecs;
} GdipStartupInput;
int WINAPI GdiplusStartup(ULONG_PTR *token, const GdipStartupInput *input, void *output);
int WINAPI GdipCreateBitmapFromGdiDib(const BITMAPINFO *info, void *bits, void **bitmap);
int WINAPI GdipSaveImageToFile(void *image, const WCHAR *file, const CLSID *encoder, const void *params);
int WINAPI GdipDisposeImage(void *image);

static int save_dib_png(HGLOBAL h, const wchar_t *path) {
    static ULONG_PTR token;
    if (!token) {
        GdipStartupInput in = {1, NULL, FALSE, FALSE};
        if (GdiplusStartup(&token, &in, NULL)) return 0;
    }
    BITMAPINFO *bi = GlobalLock(h);
    if (!bi) return 0;
    BITMAPINFOHEADER *hd = &bi->bmiHeader;
    DWORD colors = hd->biClrUsed ? hd->biClrUsed : (hd->biBitCount <= 8 ? 1u << hd->biBitCount : 0);
    size_t off = hd->biSize + colors * sizeof(RGBQUAD);
    if (hd->biCompression == BI_BITFIELDS && hd->biSize == sizeof(BITMAPINFOHEADER)) off += 12;
    void *bmp = NULL;
    int ok = 0;
    static const CLSID png = {0x557CF406, 0x1A04, 0x11D3, {0x9A, 0x73, 0x00, 0x00, 0xF8, 0x1E, 0xF3, 0x2E}};
    if (!GdipCreateBitmapFromGdiDib(bi, (char *)bi + off, &bmp) && bmp) {
        ok = !GdipSaveImageToFile(bmp, path, &png, NULL);
        GdipDisposeImage(bmp);
    }
    GlobalUnlock(h);
    return ok;
}

/* Ctrl+V: files become links, a screenshot is saved next to the document,
   text is pasted without formatting. */
void paste_image(Doc *d) {
    int a, b;
    get_sel(d, &a, &b);
    if (!OpenClipboard(d->hwnd)) return;
    UINT png_fmt = RegisterClipboardFormatW(L"PNG");
    HANDLE h;
    if ((h = GetClipboardData(CF_HDROP)) != NULL) {
        insert_hdrop(d, (HDROP)h, a, b);
        CloseClipboard();
        return;
    }
    int has_text = IsClipboardFormatAvailable(CF_UNICODETEXT);
    int has_img = IsClipboardFormatAvailable(png_fmt) || IsClipboardFormatAvailable(CF_DIB);
    if (!has_text && has_img) {
        if (!d->path) {
            CloseClipboard();
            alert(d->hwnd, T("请先存储文稿。"), T("粘贴的图片会保存在文稿所在文件夹的 assets 目录中。"), T("好"), NULL, NULL);
            return;
        }
        wchar_t dir[MAX_PATH * 2], full[MAX_PATH * 2], name[64];
        wcsncpy(dir, d->path, MAX_PATH * 2 - 1);
        dir[MAX_PATH * 2 - 1] = 0;
        wchar_t *s = wcsrchr(dir, L'\\');
        if (s) *s = 0;
        wcscat(dir, L"\\assets");
        CreateDirectoryW(dir, NULL);
        time_t now = time(NULL);
        struct tm tm;
        localtime_s(&tm, &now);
        wcsftime(name, 64, L"image-%Y%m%d-%H%M%S", &tm);
        swprintf(full, MAX_PATH * 2, L"%s\\%s.png", dir, name);
        for (int k = 2; GetFileAttributesW(full) != INVALID_FILE_ATTRIBUTES; k++) swprintf(full, MAX_PATH * 2, L"%s\\%s-%d.png", dir, name, k);
        int ok = 0;
        if ((h = GetClipboardData(png_fmt)) != NULL) {
            void *p = GlobalLock(h);
            if (p) {
                ok = write_file(full, p, GlobalSize(h));
                GlobalUnlock(h);
            }
        } else if ((h = GetClipboardData(CF_DIB)) != NULL) {
            ok = save_dib_png(h, full);
        }
        CloseClipboard();
        if (!ok) {
            alert(d->hwnd, T("无法保存图片。"), NULL, T("好"), NULL, NULL);
            return;
        }
        wchar_t *paths[1] = {full};
        insert_file_links(d, a, b, paths, 1);
        return;
    }
    CloseClipboard();
    if (has_text) SendMessageW(d->editor, EM_PASTESPECIAL, CF_UNICODETEXT, 0);
}

/* ------------------------------------------------------------------ */
/* export                                                              */
/* ------------------------------------------------------------------ */

void build_export_html(Doc *d, Buf *h) {
    size_t n;
    char *u = doc_text_utf8(d, &n);
    MdResult r;
    md_render(u, n, 0, &r);
    wchar_t nb[MAX_PATH];
    char *fallback = NULL;
    if (!r.nheadings) {
        doc_name(d, nb, MAX_PATH);
        wchar_t *dot = wcsrchr(nb, '.');
        if (dot && d->path) *dot = 0;
        fallback = utf8(nb);
    }
    const char *title = r.nheadings ? r.headings[0].text : fallback;
    buf_puts(h, "<!DOCTYPE html>\n<html>\n<head>\n<meta charset=\"utf-8\">\n"
                "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n<title>");
    for (const char *p = title; *p; p++) {
        if (*p == '<') buf_puts(h, "&lt;");
        else if (*p == '&') buf_puts(h, "&amp;");
        else buf_putc(h, *p);
    }
    buf_puts(h, "</title>\n<style>\n");
    buf_puts(h, g_css);
    style_css(h, 1);
    buf_puts(h, "\n</style>\n</head>\n<body>\n<article class=\"markdown-body export\">\n");
    buf_puts(h, r.html);
    buf_puts(h, "</article>\n<script>\n");
    buf_puts(h, g_js);
    buf_puts(h, "</script>\n</body>\n</html>\n");
    md_result_free(&r);
    free(fallback);
    free(u);
}

/* ------------------------------------------------------------------ */
/* the RichEdit control                                                */
/* ------------------------------------------------------------------ */

/* IRichEditOleCallback: dragged-in text arrives as plain text */
typedef struct {
    IRichEditOleCallbackVtbl *lpVtbl;
    LONG ref;
} OleCb;

static HRESULT STDMETHODCALLTYPE cb_qi(IRichEditOleCallback *self, REFIID riid, void **out) {
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IRichEditOleCallback)) {
        *out = self;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE cb_addref(IRichEditOleCallback *self) { return 2; }
static ULONG STDMETHODCALLTYPE cb_release(IRichEditOleCallback *self) { return 1; }
static HRESULT STDMETHODCALLTYPE cb_storage(IRichEditOleCallback *self, LPSTORAGE *s) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE cb_inplace(IRichEditOleCallback *self, LPOLEINPLACEFRAME *f, LPOLEINPLACEUIWINDOW *w,
                                            LPOLEINPLACEFRAMEINFO i) {
    return E_NOTIMPL;
}
static HRESULT STDMETHODCALLTYPE cb_showcont(IRichEditOleCallback *self, BOOL show) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE cb_insertobj(IRichEditOleCallback *self, LPCLSID c, LPSTORAGE s, LONG cp) { return E_FAIL; }
static HRESULT STDMETHODCALLTYPE cb_delobj(IRichEditOleCallback *self, LPOLEOBJECT o) { return S_OK; }
static HRESULT STDMETHODCALLTYPE cb_accept(IRichEditOleCallback *self, LPDATAOBJECT data, CLIPFORMAT *fmt, DWORD reco, BOOL really,
                                           HGLOBAL pict) {
    FORMATETC fe = {CF_UNICODETEXT, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    if (data && IDataObject_QueryGetData(data, &fe) == S_OK) {
        *fmt = CF_UNICODETEXT;
        return S_OK;
    }
    FORMATETC fd = {CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    if (data && IDataObject_QueryGetData(data, &fd) == S_OK) return S_OK; /* EN_DROPFILES handles it */
    return E_FAIL;
}
static HRESULT STDMETHODCALLTYPE cb_ctxsens(IRichEditOleCallback *self, BOOL enter) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE cb_clip(IRichEditOleCallback *self, CHARRANGE *r, DWORD op, LPDATAOBJECT *data) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE cb_drageffect(IRichEditOleCallback *self, BOOL drag, DWORD keys, LPDWORD effect) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE cb_menu(IRichEditOleCallback *self, WORD type, LPOLEOBJECT o, CHARRANGE *r, HMENU *m) {
    return E_NOTIMPL;
}
static IRichEditOleCallbackVtbl g_cb_vt = {cb_qi, cb_addref, cb_release, cb_storage, cb_inplace, cb_showcont, cb_insertobj,
                                           cb_delobj, cb_accept, cb_ctxsens, cb_clip, cb_drageffect, cb_menu};
static OleCb g_cb = {&g_cb_vt, 1};

/* ---- smooth wheel scrolling ----
   RichEdit scrolls whole lines per wheel notch with no animation (about 120 px
   at 150 %), and ignores a touchpad's small steps until they add up to a notch.
   Instead: pixel scrolling with an ease-out. The frames are paced by the
   display (a helper thread waits for each DWM composition and pokes the
   editor), positions come from the elapsed time, and every frame is painted
   at once, so the motion is as even as the compositor-scrolled preview. */
enum { WM_WHEEL_FRAME = WM_APP + 40 };

static volatile HWND g_anim_target; /* the editor being animated, or NULL */
static HANDLE g_anim_wake;           /* auto-reset: an animation started */

/* Sleeps while nothing animates; otherwise pokes the animating editor once
   per displayed frame (DwmFlush returns at the next composition). */
static DWORD WINAPI anim_thread(void *arg) {
    (void)arg;
    for (;;) {
        WaitForSingleObject(g_anim_wake, INFINITE);
        while (g_anim_target) {
            if (FAILED(DwmFlush())) Sleep(8);
            HWND h = g_anim_target;
            if (h) PostMessageW(h, WM_WHEEL_FRAME, 0, 0);
        }
    }
}

static void ensure_clock(void) {
    if (!g_anim_wake) {
        g_anim_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
        HANDLE t = CreateThread(NULL, 0, anim_thread, NULL, 0, NULL);
        if (t) CloseHandle(t);
    }
    SetEvent(g_anim_wake);
}

static double now_s(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}

static int scroll_max(Doc *d) {
    SCROLLINFO si = {sizeof si, SIF_RANGE | SIF_PAGE};
    if (!GetScrollInfo(d->editor, SB_VERT, &si)) return 0;
    int m = si.nMax - (int)si.nPage + 1;
    return m > 0 ? m : 0;
}

static void wheel_set(Doc *d, double y) {
    POINT sp;
    SendMessageW(d->editor, EM_GETSCROLLPOS, 0, (LPARAM)&sp);
    LONG ny = (LONG)(y + 0.5);
    if (ny == sp.y) return;
    POINT np = {sp.x, ny};
    SendMessageW(d->editor, EM_SETSCROLLPOS, 0, (LPARAM)&np);
    UpdateWindow(d->editor); /* show this frame now, not whenever WM_PAINT comes round */
    editor_scrolled(d);
}

static void wheel_stop(Doc *d) {
    d->wheel_anim = 0;
    if (g_anim_target == d->editor) g_anim_target = NULL;
}

static void wheel(Doc *d, int delta) {
    UINT lines = 3;
    SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
    RECT r;
    GetClientRect(d->editor, &r);
    double step = lines == WHEEL_PAGESCROLL ? (r.bottom - r.top) * 0.9
                                            : lines * (d->line_px > 0 ? d->line_px : 24) * S.page_zoom / 100.0;
    double px = -(double)delta / WHEEL_DELTA * step;
    if (!d->wheel_anim) {
        POINT sp;
        SendMessageW(d->editor, EM_GETSCROLLPOS, 0, (LPARAM)&sp);
        d->wheel_y = d->wheel_target = sp.y;
    }
    double max = scroll_max(d);
    d->wheel_target += px;
    if (d->wheel_target < 0) d->wheel_target = 0;
    if (d->wheel_target > max) d->wheel_target = max;
    if (abs(delta) < WHEEL_DELTA && !d->wheel_anim) { /* touchpad: follow the fingers */
        d->wheel_y = d->wheel_target;
        wheel_set(d, d->wheel_y);
        return;
    }
    d->wheel_t = now_s();
    if (!d->wheel_anim) {
        d->wheel_anim = 1;
        g_anim_target = d->editor;
        ensure_clock();
        PostMessageW(d->editor, WM_WHEEL_FRAME, 0, 0); /* first step right away */
    }
}

/* one displayed frame: ease towards the target, by elapsed time (about 90 %
   of the way in 110 ms, whatever the refresh rate) */
static void wheel_frame(Doc *d) {
    if (!d->wheel_anim) return;
    double t = now_s(), dt = t - d->wheel_t;
    d->wheel_t = t;
    if (dt > 0.05) dt = 0.05;
    double diff = d->wheel_target - d->wheel_y;
    d->wheel_y += diff * (1.0 - exp(-dt / 0.048));
    if (fabs(d->wheel_target - d->wheel_y) < 3.0) { /* no 1-px crawl at the end */
        d->wheel_y = d->wheel_target;
        wheel_stop(d);
    }
    wheel_set(d, d->wheel_y);
}

static LRESULT CALLBACK editor_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref) {
    Doc *d = (Doc *)ref;
    switch (msg) {
    case WM_CHAR:
        if (wp == '\r' && GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_SHIFT) >= 0) {
            if (handle_newline(d)) return 0;
        } else if (wp == '\t' && GetKeyState(VK_CONTROL) >= 0) {
            handle_tab(d, GetKeyState(VK_SHIFT) >= 0);
            return 0;
        } else if (wp < 0x20 && wp != '\r' && wp != '\b' && wp != '\t' && GetKeyState(VK_CONTROL) < 0) {
            return 0; /* Ctrl+letter control characters */
        }
        break;
    case WM_KEYDOWN: {
        if (d->wheel_anim) wheel_stop(d); /* keys take over from a wheel scroll in progress */
        int ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0, alt = GetKeyState(VK_MENU) < 0;
        if (wp == VK_ESCAPE && d->find_shown) {
            hide_find(d);
            return 0;
        }
        if ((ctrl && !alt && wp == 'V') || (shift && !ctrl && wp == VK_INSERT)) {
            paste_image(d);
            return 0;
        }
        if (ctrl && !alt) {
            /* RichEdit's own formatting shortcuts (Ctrl+L/E/R/J, Ctrl+1/2/5, Ctrl+U …) would add rich text */
            int allowed = wp == 'A' || wp == 'C' || wp == 'X' || wp == 'Z' || wp == 'Y' || wp == VK_LEFT || wp == VK_RIGHT ||
                          wp == VK_UP || wp == VK_DOWN || wp == VK_HOME || wp == VK_END || wp == VK_PRIOR || wp == VK_NEXT ||
                          wp == VK_BACK || wp == VK_DELETE || wp == VK_INSERT || wp == VK_CONTROL || wp == VK_SHIFT || wp == VK_TAB;
            if (wp == 'Z' && shift) {
                SendMessageW(h, EM_REDO, 0, 0);
                return 0;
            }
            if (!allowed) return 0;
        }
        break;
    }
    case WM_PASTE:
        paste_image(d);
        return 0;
    case WM_MOUSEWHEEL:
        if (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) { /* page zoom, like Ctrl+wheel in the preview */
            d->zoom_wheel += GET_WHEEL_DELTA_WPARAM(wp);
            while (d->zoom_wheel >= WHEEL_DELTA) d->zoom_wheel -= WHEEL_DELTA, page_zoom_step(1);
            while (d->zoom_wheel <= -WHEEL_DELTA) d->zoom_wheel += WHEEL_DELTA, page_zoom_step(-1);
            return 0;
        }
        wheel(d, GET_WHEEL_DELTA_WPARAM(wp));
        return 0;
    case WM_WHEEL_FRAME:
        wheel_frame(d);
        return 0;
    case WM_VSCROLL:
        if (d->wheel_anim) wheel_stop(d); /* the scrollbar takes over */
        break;
    case WM_CONTEXTMENU:
        editor_context_menu(d, (short)LOWORD(lp), (short)HIWORD(lp));
        return 0;
    case WM_IME_STARTCOMPOSITION:
        d->composing |= 1;
        break;
    case WM_IME_ENDCOMPOSITION: {
        LRESULT r = DefSubclassProc(h, msg, wp, lp);
        d->composing &= ~1;
        text_changed(d);
        return r;
    }
    case WM_SIZE: {
        LRESULT r = DefSubclassProc(h, msg, wp, lp);
        editor_padding(d);
        editor_scrolled(d);
        find_view_changed(d);
        return r;
    }
    case WM_NCDESTROY:
        if (g_anim_target == h) g_anim_target = NULL;
        RemoveWindowSubclass(h, editor_proc, id);
        break;
    }
    LRESULT r = DefSubclassProc(h, msg, wp, lp);
    switch (msg) { /* anything that may have scrolled */
    case WM_VSCROLL:
    case WM_MOUSEWHEEL:
    case WM_KEYDOWN:
    case WM_CHAR:
    case WM_LBUTTONUP:
    case WM_TIMER:
    case EM_SCROLLCARET:
    case EM_REPLACESEL:
        editor_scrolled(d);
        break;
    case WM_MOUSEMOVE:
        if (wp & MK_LBUTTON) editor_scrolled(d);
        break;
    }
    return r;
}

void editor_create(Doc *d) {
    d->editor = CreateWindowExW(0, MSFTEDIT_CLASS, L"",
                                WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL | ES_NOHIDESEL |
                                    ES_WANTRETURN,
                                0, 0, 100, 100, d->hwnd, (HMENU)10, g_inst, NULL);
    HWND e = d->editor;
    SendMessageW(e, EM_SETTEXTMODE, TM_RICHTEXT | TM_MULTILEVELUNDO | TM_MULTICODEPAGE, 0);
    SendMessageW(e, EM_EXLIMITTEXT, 0, 0x7FFFFFFE);
    SendMessageW(e, EM_SETUNDOLIMIT, 1000, 0);
    SendMessageW(e, EM_SETTARGETDEVICE, 0, 0); /* wrap at the window edge */
    SendMessageW(e, EM_SETTYPOGRAPHYOPTIONS, TO_ADVANCEDTYPOGRAPHY, TO_ADVANCEDTYPOGRAPHY);
    LRESULT lang = SendMessageW(e, EM_GETLANGOPTIONS, 0, 0);
    SendMessageW(e, EM_SETLANGOPTIONS, 0, (lang | IMF_AUTOFONT) & ~(IMF_AUTOKEYBOARD | IMF_DUALFONT));
    SendMessageW(e, EM_SETOLECALLBACK, 0, (LPARAM)&g_cb);
    SendMessageW(e, EM_SETEVENTMASK, 0, ENM_CHANGE | ENM_SELCHANGE | ENM_DROPFILES | ENM_SCROLL);
    DragAcceptFiles(e, TRUE);
    IRichEditOle *ole = NULL;
    if (SendMessageW(e, EM_GETOLEINTERFACE, 0, (LPARAM)&ole) && ole) {
        ole->lpVtbl->QueryInterface(ole, &MD_IID_ITextDocument, (void **)&d->tom);
        ole->lpVtbl->Release(ole);
    }
    SetWindowSubclass(e, editor_proc, 1, (DWORD_PTR)d);
    editor_style(d);
}

void set_text(Doc *d, const wchar_t *text) {
    wchar_t *r = to_re(text);
    DWORD mask = (DWORD)SendMessageW(d->editor, EM_GETEVENTMASK, 0, 0);
    SendMessageW(d->editor, EM_SETEVENTMASK, 0, 0);
    SETTEXTEX st = {ST_DEFAULT | ST_UNICODE, 1200};
    SendMessageW(d->editor, EM_SETTEXTEX, (WPARAM)&st, (LPARAM)r);
    SendMessageW(d->editor, EM_EMPTYUNDOBUFFER, 0, 0);
    free(r);
    SendMessageW(d->editor, EM_SETEVENTMASK, 0, mask);
    d->text_valid = d->ls_valid = 0;
    CHARRANGE cr = {0, 0};
    SendMessageW(d->editor, EM_EXSETSEL, 0, (LPARAM)&cr);
    POINT top = {0, 0};
    SendMessageW(d->editor, EM_SETSCROLLPOS, 0, (LPARAM)&top);
    d->last_scroll = top;
    editor_style(d); /* fonts, spacing, and a full highlight */
    render_doc(d);
    find_text_changed(d);
}

void text_changed(Doc *d) {
    if (d->composing & 2) return;
    d->text_valid = d->ls_valid = 0;
    if (!d->dirty) {
        d->dirty = 1;
        update_title(d);
    }
    int n;
    doc_text(d, &n);
    if (n < 300000) highlight(d, 0);
    SetTimer(d->hwnd, TIMER_RENDER, 120, NULL);
    find_text_changed(d);
}

void editor_command(Doc *d, int code) {
    if (code == EN_CHANGE) text_changed(d);
    else if (code == EN_VSCROLL) editor_scrolled(d);
    else if (code == EN_SETFOCUS) d->last_focus = d->editor;
}

LRESULT editor_notify(Doc *d, NMHDR *nm) {
    if (nm->code == EN_SELCHANGE) {
        update_status(d);
        update_toolbar_state(d);
        if (!d->sel_from_preview && d->mode == MODE_SPLIT && d->loaded) SetTimer(d->hwnd, TIMER_SELSYNC, 30, NULL);
        if (!d->sel_from_preview) d->pv_sel = d->pv_sel; /* unchanged */
        return 0;
    }
    if (nm->code == EN_DROPFILES) {
        ENDROPFILES *ed = (ENDROPFILES *)nm;
        insert_hdrop(d, (HDROP)ed->hDrop, (int)ed->cp, (int)ed->cp);
        return 0;
    }
    return 0;
}
