/* highlight.c — line-oriented Markdown tokenizer for editor syntax colouring.
 * It is deliberately forgiving: exact semantics live in markdown.c, this only
 * needs to look right while typing. */
#include "highlight.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    HlSpan *v;
    int n, cap;
} Spans;

static void add(Spans *sp, int start, int len, HlKind k) {
    if (len <= 0) return;
    if (sp->n == sp->cap) {
        sp->cap = sp->cap ? sp->cap * 2 : 256;
        sp->v = realloc(sp->v, sizeof(HlSpan) * (size_t)sp->cap);
    }
    sp->v[sp->n++] = (HlSpan){start, len, k};
}

static int run_of(const char *s, int i, int end, char c) {
    int n = 0;
    while (i + n < end && s[i + n] == c) n++;
    return n;
}

static int is_hr_line(const char *l, int ll) {
    int cnt = 0;
    char c = 0;
    for (int i = 0; i < ll; i++) {
        if (l[i] == ' ') continue;
        if (!c) {
            if (l[i] != '-' && l[i] != '*' && l[i] != '_') return 0;
            c = l[i];
        }
        if (l[i] != c) return 0;
        cnt++;
    }
    return cnt >= 3;
}

static int starts(const char *s, int j, int end, const char *pre) {
    int n = (int)strlen(pre);
    return end - j > n && !strncmp(s + j, pre, (size_t)n);
}

static void scan_inline(const char *s, int start, int end, Spans *sp, int depth) {
    int j = start;
    while (j < end) {
        char c = s[j];
        if (c == '\\') { j += 2; continue; }
        if (c == '`') {
            int n = run_of(s, j, end, '`');
            int k = j + n, found = -1;
            while (k < end) {
                if (s[k] == '`') {
                    int m = run_of(s, k, end, '`');
                    if (m == n) { found = k; break; }
                    k += m;
                } else {
                    k++;
                }
            }
            if (found >= 0) {
                add(sp, j, found + n - j, HL_CODE);
                add(sp, j, n, HL_MARKER);
                add(sp, found, n, HL_MARKER);
                j = found + n;
            } else {
                j += n;
            }
            continue;
        }
        if (c == '$') { /* inline math: no other markup inside */
            int dbl = j + 1 < end && s[j + 1] == '$';
            int a = j + (dbl ? 2 : 1), k = a, found = -1;
            if (a < end && (dbl || s[a] != ' ')) {
                for (; k < end; k++) {
                    if (s[k] == '\\') { k++; continue; }
                    if (s[k] != '$') continue;
                    if (dbl ? (k + 1 < end && s[k + 1] == '$' && k > a) : (k > a && s[k - 1] != ' ')) { found = k; break; }
                }
            }
            if (found < 0) { j = a; continue; }
            int stop = found + (dbl ? 2 : 1);
            add(sp, j, stop - j, HL_MATH);
            add(sp, j, dbl ? 2 : 1, HL_MARKER);
            add(sp, found, dbl ? 2 : 1, HL_MARKER);
            j = stop;
            continue;
        }
        if (c == '*' || c == '_' || c == '~' || c == '=') {
            int n = run_of(s, j, end, c);
            int prev_alnum = j > start && isalnum((unsigned char)s[j - 1]);
            if (n > 3 || j + n >= end || s[j + n] == ' ' || (c == '_' && prev_alnum) ||
                ((c == '~' || c == '=') && n != 2)) {
                j += n;
                continue;
            }
            int k = j + n, found = -1;
            while (k < end) {
                if (s[k] == '`') { /* skip code spans */
                    int m = run_of(s, k, end, '`');
                    int q = k + m;
                    while (q < end && !(s[q] == '`' && run_of(s, q, end, '`') == m)) q++;
                    k = q < end ? q + m : k + m;
                    continue;
                }
                if (s[k] == c) {
                    int m = run_of(s, k, end, c);
                    if (m == n && s[k - 1] != ' ' && !(c == '_' && k + m < end && isalnum((unsigned char)s[k + m]))) {
                        found = k;
                        break;
                    }
                    k += m;
                    continue;
                }
                k++;
            }
            if (found < 0) { j += n; continue; }
            HlKind kind = c == '~' ? HL_STRIKE : c == '=' ? HL_CODE : n == 1 ? HL_EMPH : HL_STRONG;
            add(sp, j, found + n - j, kind);
            if (n == 3) add(sp, j, found + n - j, HL_EMPH);
            if (depth < 4) scan_inline(s, j + n, found, sp, depth + 1);
            add(sp, j, n, HL_MARKER);
            add(sp, found, n, HL_MARKER);
            j = found + n;
            continue;
        }
        if (c == '[' || (c == '!' && j + 1 < end && s[j + 1] == '[')) {
            int b = c == '!' ? j + 1 : j;
            int depthb = 0, k = b, close = -1;
            for (; k < end; k++) {
                if (s[k] == '\\') { k++; continue; }
                if (s[k] == '[') depthb++;
                else if (s[k] == ']' && --depthb == 0) { close = k; break; }
            }
            if (close > 0 && close + 1 < end && (s[close + 1] == '(' || s[close + 1] == '[' || s[close + 1] == ':')) {
                int ue = close + 1;
                if (s[close + 1] == ':') {
                    ue = end;
                } else {
                    char want = s[close + 1] == '(' ? ')' : ']';
                    int pd = 0;
                    for (ue = close + 1; ue < end; ue++) {
                        if (s[ue] == '(' && want == ')') pd++;
                        else if (s[ue] == want && (want == ']' || --pd == 0)) { ue++; break; }
                    }
                }
                add(sp, j, close + 1 - j, HL_LINK);
                if (depth < 4) scan_inline(s, b + 1, close, sp, depth + 1);
                add(sp, j, b + 1 - j, HL_MARKER);
                add(sp, close, 1, HL_MARKER);
                add(sp, close + 1, ue - close - 1, HL_URL);
                j = ue;
                continue;
            }
            j++;
            continue;
        }
        if (c == '<') {
            int k = j + 1;
            while (k < end && s[k] != '>' && s[k] != '<') k++;
            if (k < end && s[k] == '>' && k > j + 1 &&
                (isalpha((unsigned char)s[j + 1]) || s[j + 1] == '/' || s[j + 1] == '!')) {
                int is_url = 0;
                for (int q = j + 1; q < k; q++) {
                    if (s[q] == ' ') { is_url = 0; break; }
                    if (s[q] == ':' || s[q] == '@') is_url = 1;
                }
                add(sp, j, k + 1 - j, is_url ? HL_URL : HL_HTML);
                j = k + 1;
                continue;
            }
            j++;
            continue;
        }
        if ((c == 'h' || c == 'w') && (starts(s, j, end, "https://") || starts(s, j, end, "http://") ||
                                       starts(s, j, end, "www."))) {
            int k = j;
            while (k < end && s[k] != ' ' && s[k] != '\t' && s[k] != '<' && (unsigned char)s[k] < 0x80) k++;
            while (k > j && strchr(".,:;!?)\"'", s[k - 1])) k--;
            add(sp, j, k - j, HL_URL);
            j = k > j ? k : j + 1;
            continue;
        }
        j++;
    }
}

int hl_scan(const char *s, int len, HlSpan **out) {
    Spans sp = {0};
    int i = 0, in_fence = 0, fence_n = 0, in_math = 0;
    int prev_start = 0, prev_len = 0, prev_para = 0; /* previous line could be a setext heading */
    char fence_c = 0;
    while (i < len) {
        int e = i;
        while (e < len && s[e] != '\n') e++;
        const char *l = s + i;
        int ll = e - i, ind = 0;
        while (ind < ll && (l[ind] == ' ' || l[ind] == '\t')) ind++;
        const char *t = l + ind;
        int tl = ll - ind;
        int para = 0;

        int tl2 = tl;
        while (tl2 > 0 && (t[tl2 - 1] == ' ' || t[tl2 - 1] == '\t')) tl2--;
        int dd_open = !in_fence && ind < 4 && tl2 >= 2 && t[0] == '$' && t[1] == '$';
        int dd_close = tl2 >= 2 && t[tl2 - 1] == '$' && t[tl2 - 2] == '$';
        if (in_math || (dd_open && (tl2 == 2 || (tl2 > 4 && dd_close)))) { /* $$ display math block */
            add(&sp, i, ll, HL_MATH);
            if (in_math ? dd_close : tl2 == 2) in_math = !in_math;
            prev_start = i;
            prev_len = ll;
            prev_para = 0;
            i = e + 1;
            continue;
        }
        if (!in_fence && prev_para && ind < 4 && tl > 0 && (t[0] == '=' || t[0] == '-') &&
            run_of(t, 0, tl, t[0]) == tl) {
            add(&sp, prev_start, prev_len, HL_HEADING);
            add(&sp, i, ll, HL_MARKER);
        } else if (in_fence) {
            add(&sp, i, ll, HL_CODEBLOCK);
            if (tl >= fence_n && run_of(t, 0, tl, fence_c) >= fence_n) {
                int r = run_of(t, 0, tl, fence_c);
                int only = 1;
                for (int q = r; q < tl; q++)
                    if (t[q] != ' ') only = 0;
                if (only) {
                    in_fence = 0;
                    add(&sp, i + ind, r, HL_MARKER);
                }
            }
        } else if (ind < 4 && tl >= 3 && (t[0] == '`' || t[0] == '~') && run_of(t, 0, tl, t[0]) >= 3 &&
                   /* a backtick fence's info string has no backticks (CommonMark): ```` `x` ```` is inline code */
                   !(t[0] == '`' && memchr(t + run_of(t, 0, tl, '`'), '`', (size_t)(tl - run_of(t, 0, tl, '`'))))) {
            in_fence = 1;
            fence_c = t[0];
            fence_n = run_of(t, 0, tl, t[0]);
            add(&sp, i, ll, HL_CODEBLOCK);
            add(&sp, i + ind, fence_n, HL_MARKER);
        } else if (ind < 4 && tl > 0 && t[0] == '#' && run_of(t, 0, tl, '#') <= 6 &&
                   (run_of(t, 0, tl, '#') == tl || t[run_of(t, 0, tl, '#')] == ' ')) {
            int h = run_of(t, 0, tl, '#');
            add(&sp, i, ll, HL_HEADING);
            scan_inline(s, i + ind + h, e, &sp, 0);
            add(&sp, i + ind, h, HL_MARKER);
        } else if (ind < 4 && is_hr_line(t, tl)) {
            add(&sp, i, ll, HL_HR);
        } else if (ind < 4 && tl > 0 && t[0] == '=' && run_of(t, 0, tl, '=') == tl) {
            add(&sp, i, ll, HL_MARKER);
        } else {
            int p = i + ind;
            if (ind < 4 && p < e && s[p] == '>') {
                add(&sp, i, ll, HL_QUOTE);
                while (p < e && (s[p] == '>' || s[p] == ' ')) {
                    if (s[p] == '>') add(&sp, p, 1, HL_MARKER);
                    p++;
                }
            }
            /* list marker */
            int q = p;
            if (q < e && (s[q] == '-' || s[q] == '*' || s[q] == '+') && (q + 1 == e || s[q + 1] == ' ')) {
                add(&sp, q, 1, HL_LIST);
                q += 2;
            } else {
                int d = q;
                while (d < e && d - q < 9 && isdigit((unsigned char)s[d])) d++;
                if (d > q && d < e && (s[d] == '.' || s[d] == ')') && (d + 1 == e || s[d + 1] == ' ')) {
                    add(&sp, q, d + 1 - q, HL_LIST);
                    q = d + 2;
                }
            }
            if (q > p && q + 3 <= e && s[q] == '[' && s[q + 2] == ']' && strchr(" xX", s[q + 1])) {
                add(&sp, q, 3, HL_LIST);
            }
            /* table rows */
            if (memchr(s + p, '|', (size_t)(e - p))) {
                int code = 0;
                for (int k = p; k < e; k++) {
                    if (s[k] == '`') code = !code;
                    if (s[k] == '|' && !code && (k == p || s[k - 1] != '\\')) add(&sp, k, 1, HL_TABLE);
                }
            }
            if (q < e) scan_inline(s, q < p ? p : q, e, &sp, 0);
            para = q == p && p == i + ind && ind < 4 && tl > 0;
        }
        prev_start = i;
        prev_len = ll;
        prev_para = para;
        i = e + 1;
    }
    *out = sp.v;
    return sp.n;
}
