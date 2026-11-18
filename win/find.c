/* find.c — the find & replace bar. It searches the Markdown source in every
 * view mode: matches are highlighted in the editor and the preview, and the
 * current one is selected in both (like the macOS app). */
#include "app.h"

#include <stdio.h>
#include <wchar.h>
#include <stdlib.h>
#include <windowsx.h>

enum { FIND_CASE, FIND_WORD, FIND_REGEX };
enum { FB_PREV, FB_NEXT, FB_CLOSE };

int find_height(Doc *d) {
    if (!d->find_shown) return 0;
    return dpi_scale(d, d->find_replace ? 76 : 40);
}

static wchar_t *field_text(HWND h) {
    int n = GetWindowTextLengthW(h);
    wchar_t *s = malloc(sizeof *s * (size_t)(n + 1));
    GetWindowTextW(h, s, n + 1);
    return s;
}

static void find_label(Doc *d) {
    char buf[64];
    if (d->find_bad) snprintf(buf, sizeof buf, "%s", T("正则表达式无效"));
    else if (!GetWindowTextLengthW(d->find_edit)) buf[0] = 0;
    else if (!d->nhits) snprintf(buf, sizeof buf, "%s", T("无结果"));
    else if (d->hit >= 0) snprintf(buf, sizeof buf, "%ld / %ld", d->hit + 1, d->nhits);
    else snprintf(buf, sizeof buf, "%ld", d->nhits);
    wchar_t *w = wide(buf);
    SetWindowTextW(d->find_count, w);
    free(w);
    RECT r;
    GetWindowRect(d->find_edit, &r);
    MapWindowPoints(NULL, d->hwnd, (POINT *)&r, 2);
    InflateRect(&r, dpi_scale(d, 8), dpi_scale(d, 6));
    InvalidateRect(d->hwnd, &r, FALSE); /* the field's frame turns red for a bad pattern */
}

void find_push_preview(Doc *d) {
    if (!d->loaded) return;
    wchar_t *q = d->find_shown ? field_text(d->find_edit) : NULL;
    if (!q || !q[0] || d->find_bad) {
        run_js(d, "mdFindHighlight(null)");
        free(q);
        return;
    }
    char *u = utf8(q);
    Buf js;
    buf_init(&js);
    buf_puts(&js, "mdFindHighlight({q:");
    js_str(&js, u);
    buf_printf(&js, ",matchCase:%d,word:%d,regex:%d})", d->find_opts[FIND_CASE], d->find_opts[FIND_WORD], d->find_opts[FIND_REGEX]);
    run_js(d, buf_cstr(&js));
    buf_free(&js);
    free(u);
    free(q);
}

static int word_char(wchar_t c) { return c == '_' || IsCharAlphaNumericW(c); }

/* editor highlights of the matches (background colour, outside the undo history) */
static void paint_hits(Doc *d) {
    if (!d->tom) return;
    if (!d->find_painted && !d->nhits) return;
    long n;
    ITextDocument_Undo(d->tom, tomSuspend, NULL);
    ITextDocument_Freeze(d->tom, &n);
    ITextRange *r = NULL;
    ITextFont *f = NULL;
    if (SUCCEEDED(ITextDocument_Range(d->tom, 0, 0x7FFFFFFF, &r)) && r && SUCCEEDED(ITextRange_GetFont(r, &f)) && f) {
        if (d->find_painted) ITextFont_SetBackColor(f, tomAutoColor);
        for (long i = 0; i < d->nhits && i < 20000; i++) {
            ITextRange_SetRange(r, d->hits[i].a, d->hits[i].a + d->hits[i].n);
            ITextFont_SetBackColor(f, (long)P.find_hl);
        }
    }
    if (f) ITextFont_Release(f);
    if (r) ITextRange_Release(r);
    ITextDocument_Unfreeze(d->tom, &n);
    ITextDocument_Undo(d->tom, tomResume, NULL);
    d->find_painted = d->nhits > 0;
}

/* Recompute the matches (none is current afterwards). */
static void find_compute(Doc *d) {
    d->nhits = 0;
    d->hit = -1;
    d->find_bad = 0;
    wchar_t *q = d->find_shown ? field_text(d->find_edit) : NULL;
    int n;
    const wchar_t *t = doc_text(d, &n);
    if (q && q[0]) {
        long cap = 0;
        if (d->find_opts[FIND_REGEX]) {
            wchar_t *pat = q;
            wchar_t *wrapped = NULL;
            if (d->find_opts[FIND_WORD]) {
                size_t L = wcslen(q) + 16;
                wrapped = malloc(sizeof *wrapped * L);
                swprintf(wrapped, L, L"\\b(?:%s)\\b", q);
                pat = wrapped;
            }
            long *m = NULL;
            long k = rx_find_all(t, n, pat, !d->find_opts[FIND_CASE], 20000, &m);
            free(wrapped);
            if (k < 0) d->find_bad = 1;
            else {
                d->hits = realloc(d->hits, sizeof *d->hits * (size_t)(k + 1));
                for (long i = 0; i < k; i++) d->hits[d->nhits++] = (Hit){(int)m[2 * i], (int)m[2 * i + 1]};
            }
            free(m);
        } else {
            int qn = (int)wcslen(q);
            wchar_t *hay = NULL, *needle = q;
            const wchar_t *h = t;
            if (!d->find_opts[FIND_CASE]) {
                hay = malloc(sizeof *hay * (size_t)(n + 1));
                memcpy(hay, t, sizeof *hay * (size_t)(n + 1));
                CharLowerBuffW(hay, (DWORD)n);
                CharLowerBuffW(needle, (DWORD)qn);
                h = hay;
            }
            int wb = d->find_opts[FIND_WORD], ws = wb && word_char(q[0]), we = wb && word_char(q[qn - 1]);
            for (int i = 0; i + qn <= n && d->nhits < 20000; i++) {
                if (h[i] != needle[0] || wmemcmp(h + i, needle, (size_t)qn)) continue;
                if (ws && i > 0 && word_char(t[i - 1])) continue;
                if (we && i + qn < n && word_char(t[i + qn])) continue;
                if (d->nhits == cap) d->hits = realloc(d->hits, sizeof *d->hits * (size_t)(cap = cap ? cap * 2 : 64));
                d->hits[d->nhits++] = (Hit){i, qn};
                i += qn - 1;
            }
            free(hay);
        }
    }
    free(q);
    paint_hits(d);
    find_label(d);
    find_push_preview(d);
}

static long find_index_from(Doc *d, int loc) {
    for (long i = 0; i < d->nhits; i++)
        if (d->hits[i].a >= loc) return i;
    return d->nhits ? 0 : -1; /* wrap around */
}

/* make match i current: select it in the editor (and so in the preview) and show it */
static void find_select(Doc *d, long i) {
    if (i < 0 || i >= d->nhits) {
        d->hit = -1;
        find_label(d);
        return;
    }
    d->hit = i;
    Hit h = d->hits[i];
    d->sel_from_preview = 1; /* no extra selection sync: it is pushed below */
    CHARRANGE cr = {h.a, h.a + h.n};
    SendMessageW(d->editor, EM_EXSETSEL, 0, (LPARAM)&cr);
    SendMessageW(d->editor, EM_SCROLLCARET, 0, 0);
    d->sel_from_preview = 0;
    if (d->mode != MODE_EDITOR && d->loaded) {
        push_selection(d);
        run_js(d, "mdRevealSelection()");
    }
    find_label(d);
}

static void find_step(Doc *d, int dir) {
    if (!d->find_shown) {
        show_find(d, 0);
        return;
    }
    if (!d->nhits) {
        MessageBeep(MB_OK);
        return;
    }
    int a, b;
    get_sel(d, &a, &b);
    long i;
    if (d->hit >= 0 && d->hits[d->hit].a == a && d->hits[d->hit].a + d->hits[d->hit].n == b)
        i = (d->hit + dir + d->nhits) % d->nhits;
    else if (dir > 0)
        i = find_index_from(d, a + (b > a ? 1 : 0));
    else {
        i = d->nhits - 1;
        for (long k = d->nhits - 1; k >= 0; k--)
            if (d->hits[k].a < a) {
                i = k;
                break;
            }
    }
    find_select(d, i);
}

/* the replacement for a match ($1 … in regular-expression mode, literal otherwise) */
static wchar_t *replacement(Doc *d, Hit h) {
    wchar_t *tmpl = field_text(d->repl_edit);
    if (!d->find_opts[FIND_REGEX]) return tmpl;
    wchar_t *q = field_text(d->find_edit), *pat = q, *wrapped = NULL;
    if (d->find_opts[FIND_WORD]) {
        size_t L = wcslen(q) + 16;
        wrapped = malloc(sizeof *wrapped * L);
        swprintf(wrapped, L, L"\\b(?:%s)\\b", q);
        pat = wrapped;
    }
    int n;
    const wchar_t *t = doc_text(d, &n);
    wchar_t *r = rx_replacement(t, n, h.a, h.n, pat, !d->find_opts[FIND_CASE], tmpl);
    free(wrapped);
    free(q);
    if (!r) return tmpl;
    free(tmpl);
    return r;
}

static void find_replace_one(Doc *d) {
    if (!d->find_shown) {
        show_find(d, 1);
        return;
    }
    int a, b;
    get_sel(d, &a, &b);
    if (d->find_bad || d->hit < 0 || d->hits[d->hit].a != a || d->hits[d->hit].a + d->hits[d->hit].n != b) {
        find_step(d, 1);
        return;
    }
    wchar_t *rep = replacement(d, d->hits[d->hit]);
    replace_text(d, a, b, rep);
    int after = a + (int)wcslen(rep);
    free(rep);
    find_compute(d);
    find_select(d, find_index_from(d, after));
}

/* Replace every match as one undoable change. */
static void find_replace_all(Doc *d) {
    if (!d->find_shown) show_find(d, 1);
    find_compute(d);
    if (d->find_bad || !d->nhits) {
        MessageBeep(MB_OK);
        return;
    }
    long n = d->nhits;
    int tn;
    const wchar_t *t = doc_text(d, &tn);
    int first = d->hits[0].a, last = d->hits[n - 1].a + d->hits[n - 1].n;
    /* one replacement of the whole span [first match, last match) */
    size_t cap = (size_t)(last - first) + 64, len = 0;
    wchar_t *out = malloc(sizeof *out * cap);
    int pos = first;
    for (long i = 0; i < n; i++) {
        Hit h = d->hits[i];
        wchar_t *rep = replacement(d, h);
        t = doc_text(d, &tn);
        size_t need = len + (size_t)(h.a - pos) + wcslen(rep) + 1;
        if (need > cap) out = realloc(out, sizeof *out * (cap = need * 2));
        memcpy(out + len, t + pos, sizeof *out * (size_t)(h.a - pos));
        len += (size_t)(h.a - pos);
        memcpy(out + len, rep, sizeof *out * wcslen(rep));
        len += wcslen(rep);
        pos = h.a + h.n;
        free(rep);
    }
    out[len] = 0;
    replace_text(d, first, last, out);
    free(out);
    find_compute(d);
    char buf[64];
    snprintf(buf, sizeof buf, T("已替换 %ld 处"), n);
    wchar_t *w = wide(buf);
    SetWindowTextW(d->find_count, w);
    free(w);
}

void find_text_changed(Doc *d) {
    if (!d->find_shown) return;
    find_compute(d);
}

static void sync_option_buttons(Doc *d) {
    for (int k = 0; k < 3; k++) flat_set(d->find_opt[k], d->find_opts[k]);
}

void show_find(Doc *d, int replace) {
    int was = d->find_shown, rep_was = d->find_replace;
    d->find_shown = 1;
    if (replace) d->find_replace = 1;
    else if (!was) d->find_replace = 0;
    int a, b;
    get_sel(d, &a, &b);
    if (b > a && b - a < 200) { /* a short one-line selection becomes the search */
        int n;
        const wchar_t *t = doc_text(d, &n);
        int nl = 0;
        for (int i = a; i < b; i++) nl |= t[i] == '\n';
        if (!nl) {
            wchar_t *s = malloc(sizeof *s * (size_t)(b - a + 1));
            memcpy(s, t + a, sizeof *s * (size_t)(b - a));
            s[b - a] = 0;
            SetWindowTextW(d->find_edit, s);
            free(s);
        }
    }
    if (!was || rep_was != d->find_replace) layout(d);
    ShowWindow(d->find_edit, SW_SHOW);
    SetFocus(replace && was ? d->repl_edit : d->find_edit);
    SendMessageW(d->find_edit, EM_SETSEL, 0, -1);
    find_compute(d);
    /* the match at or after the caret is current */
    if (d->nhits) {
        long i = find_index_from(d, a);
        d->hit = -1;
        if (i >= 0 && d->hits[i].a == a && d->hits[i].a + d->hits[i].n == b) d->hit = i;
        find_label(d);
    }
}

void hide_find(Doc *d) {
    if (!d->find_shown) return;
    d->find_shown = 0;
    d->nhits = 0;
    d->hit = -1;
    paint_hits(d);
    find_push_preview(d);
    layout(d);
    if (d->mode != MODE_PREVIEW) SetFocus(d->editor);
    else if (d->wv) wv_focus(d->wv);
}

void find_layout(Doc *d, RECT r) {
    int show = d->find_shown;
    int row = dpi_scale(d, 36), pad = dpi_scale(d, 10), bs = dpi_scale(d, 26), gap = dpi_scale(d, 2);
    int y = r.top + (row - bs) / 2 + dpi_scale(d, 2), fh = dpi_scale(d, 22);
    int right = r.right - pad;
    /* row 1, from the right: close, options, prev / next, count */
    int x = right - bs;
    SetWindowPos(d->find_btn[FB_CLOSE], NULL, x, y, bs, bs, SWP_NOZORDER | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    x -= dpi_scale(d, 10);
    for (int k = 2; k >= 0; k--) {
        x -= bs + gap;
        SetWindowPos(d->find_opt[k], NULL, x, y, bs, bs, SWP_NOZORDER | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    }
    x -= dpi_scale(d, 10);
    x -= bs;
    SetWindowPos(d->find_btn[FB_NEXT], NULL, x, y, bs, bs, SWP_NOZORDER | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    x -= bs + gap;
    SetWindowPos(d->find_btn[FB_PREV], NULL, x, y, bs, bs, SWP_NOZORDER | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    int cw = dpi_scale(d, 110);
    x -= cw + dpi_scale(d, 6);
    SetWindowPos(d->find_count, NULL, x, y + (bs - fh) / 2, cw, fh, SWP_NOZORDER | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    int fx = r.left + pad + dpi_scale(d, 6), fw = x - fx - dpi_scale(d, 16);
    if (fw > dpi_scale(d, 520)) fw = dpi_scale(d, 520);
    if (fw < dpi_scale(d, 60)) fw = dpi_scale(d, 60);
    SetWindowPos(d->find_edit, NULL, fx, y + (bs - fh) / 2, fw, fh, SWP_NOZORDER | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    /* row 2: replacement and its buttons */
    int show2 = show && d->find_replace;
    int y2 = y + row;
    SetWindowPos(d->repl_edit, NULL, fx, y2 + (bs - fh) / 2, fw, fh, SWP_NOZORDER | (show2 ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    int bx = fx + fw + dpi_scale(d, 16);
    for (int k = 0; k < 2; k++) {
        FlatBtn *fb = flat_get(d->repl_btn[k]);
        (void)fb;
        int w = dpi_scale(d, k ? 96 : 72);
        SetWindowPos(d->repl_btn[k], NULL, bx, y2, w, bs, SWP_NOZORDER | (show2 ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
        bx += w + dpi_scale(d, 6);
    }
}

/* keys in the two fields: Enter = next (Shift: previous), Esc = close, Tab = the other field */
static LRESULT CALLBACK field_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref) {
    Doc *d = (Doc *)ref;
    if (msg == WM_KEYDOWN) {
        int shift = GetKeyState(VK_SHIFT) < 0, ctrl = GetKeyState(VK_CONTROL) < 0;
        if (wp == VK_RETURN && !ctrl) {
            if (h == d->repl_edit) find_replace_one(d);
            else find_step(d, shift ? -1 : 1);
            return 0;
        }
        if (wp == VK_ESCAPE) {
            hide_find(d);
            return 0;
        }
        if (wp == VK_TAB) {
            if (d->find_replace) SetFocus(h == d->find_edit ? d->repl_edit : d->find_edit);
            else if (d->mode != MODE_PREVIEW) SetFocus(d->editor);
            return 0;
        }
        if (ctrl && wp == 'A') {
            SendMessageW(h, EM_SETSEL, 0, -1);
            return 0;
        }
    }
    if (msg == WM_CHAR && (wp == '\r' || wp == '\t' || wp == 27 || wp == 1)) return 0; /* no beep */
    if (msg == WM_SETFOCUS) d->last_focus = h;
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(h, field_proc, id);
    return DefSubclassProc(h, msg, wp, lp);
}

void find_create(Doc *d) {
    d->find_edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 10, 10, d->hwnd, (HMENU)13, g_inst, NULL);
    d->repl_edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 10, 10, d->hwnd, (HMENU)14, g_inst, NULL);
    d->find_count = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | SS_RIGHT | SS_CENTERIMAGE | SS_NOPREFIX, 0, 0, 10, 10, d->hwnd, NULL, g_inst, NULL);
    SetWindowSubclass(d->find_edit, field_proc, 1, (DWORD_PTR)d);
    SetWindowSubclass(d->repl_edit, field_proc, 1, (DWORD_PTR)d);
    d->find_btn[FB_PREV] = flat_new(d, d->hwnd, CMD_FIND_PREV, L"\xE70E", -1, NULL);
    d->find_btn[FB_NEXT] = flat_new(d, d->hwnd, CMD_FIND_NEXT, L"\xE70D", -1, NULL);
    d->find_btn[FB_CLOSE] = flat_new(d, d->hwnd, CMD_FIND_CLOSE, L"\xE711", -1, NULL);
    d->find_opt[FIND_CASE] = flat_new(d, d->hwnd, CMD_FIND_OPT_CASE, L"Aa", 0, NULL);
    d->find_opt[FIND_WORD] = flat_new(d, d->hwnd, CMD_FIND_OPT_WORD, L"ab", 0, NULL);
    d->find_opt[FIND_REGEX] = flat_new(d, d->hwnd, CMD_FIND_OPT_REGEX, L".*", 0, NULL);
    d->repl_btn[0] = flat_new(d, d->hwnd, CMD_REPLACE, L"", 0, NULL);
    d->repl_btn[1] = flat_new(d, d->hwnd, CMD_REPLACE_ALL, L"", 0, NULL);
    HWND all[] = {d->find_edit, d->repl_edit, d->find_count, d->find_btn[0], d->find_btn[1], d->find_btn[2], d->find_opt[0],
                  d->find_opt[1], d->find_opt[2], d->repl_btn[0], d->repl_btn[1]};
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) ShowWindow(all[i], SW_HIDE);
}

/* labels, tooltips and colours (also after a language change) */
void find_style(Doc *d) {
    if (!d->find_edit) return;
    wchar_t *w;
    w = wide(T("查找"));
    SendMessageW(d->find_edit, EM_SETCUEBANNER, TRUE, (LPARAM)w);
    free(w);
    w = wide(T("替换"));
    SendMessageW(d->repl_edit, EM_SETCUEBANNER, TRUE, (LPARAM)w);
    flat_text(d->repl_btn[0], w);
    free(w);
    w = wide(T("全部替换"));
    flat_text(d->repl_btn[1], w);
    free(w);
    flat_tip(d, d->find_btn[FB_PREV], T("上一个"));
    flat_tip(d, d->find_btn[FB_NEXT], T("下一个"));
    flat_tip(d, d->find_btn[FB_CLOSE], T("关闭"));
    flat_tip(d, d->find_opt[FIND_CASE], T("区分大小写"));
    flat_tip(d, d->find_opt[FIND_WORD], T("全字匹配"));
    flat_tip(d, d->find_opt[FIND_REGEX], T("正则表达式"));
    SendMessageW(d->find_edit, WM_SETFONT, (WPARAM)d->f_ui, TRUE);
    SendMessageW(d->repl_edit, WM_SETFONT, (WPARAM)d->f_ui, TRUE);
    SendMessageW(d->find_count, WM_SETFONT, (WPARAM)d->f_small, TRUE);
    sync_option_buttons(d);
    if (d->find_shown) find_label(d);
}

void find_command(Doc *d, int cmd) {
    switch (cmd) {
    case CMD_FIND: show_find(d, 0); break;
    case CMD_FIND_REPLACE: show_find(d, 1); break;
    case CMD_FIND_NEXT: find_step(d, 1); break;
    case CMD_FIND_PREV: find_step(d, -1); break;
    case CMD_REPLACE: find_replace_one(d); break;
    case CMD_REPLACE_ALL: find_replace_all(d); break;
    case CMD_FIND_CLOSE: hide_find(d); break;
    case CMD_FIND_SEL: {
        int a, b, n;
        get_sel(d, &a, &b);
        if (b <= a) break;
        const wchar_t *t = doc_text(d, &n);
        wchar_t *s = malloc(sizeof *s * (size_t)(b - a + 1));
        memcpy(s, t + a, sizeof *s * (size_t)(b - a));
        s[b - a] = 0;
        int was = d->find_shown;
        d->find_shown = 1;
        if (!was) {
            d->find_replace = 0;
            layout(d);
        }
        SetWindowTextW(d->find_edit, s); /* EN_CHANGE recomputes */
        free(s);
        find_compute(d);
        break;
    }
    case CMD_FIND_OPT_CASE:
    case CMD_FIND_OPT_WORD:
    case CMD_FIND_OPT_REGEX: {
        int k = cmd - CMD_FIND_OPT_CASE;
        d->find_opts[k] = !d->find_opts[k];
        sync_option_buttons(d);
        find_compute(d);
        SetFocus(d->find_edit);
        break;
    }
    }
}
