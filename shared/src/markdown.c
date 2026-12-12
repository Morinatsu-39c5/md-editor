/*
 * markdown.c — GitHub-flavoured Markdown to HTML, in plain C99.
 *
 * Blocks:  ATX / setext headings, paragraphs, fenced & indented code,
 *          block quotes (incl. GitHub alerts "> [!NOTE]"), bullet / ordered /
 *          task lists (nested, tight / loose), tables with alignment, raw HTML
 *          blocks, thematic breaks, footnote definitions, link reference
 *          definitions, [TOC].
 * Inlines: emphasis, strong, ~~strike~~, ==mark==, `code`, links & images
 *          (inline, reference, collapsed, shortcut), <autolinks>, bare URLs,
 *          raw inline HTML, entities, backslash escapes, hard breaks,
 *          footnote references, $inline$ and $$display$$ LaTeX math (as MathML).
 *
 * Parsing happens in two passes: lines are first grouped into a block tree
 * (collecting reference and footnote definitions), then the tree is rendered
 * and inline content is parsed with a CommonMark-style delimiter algorithm.
 */
#include "markdown.h"
#include "buf.h"
#include "texmath.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_BLOCK_DEPTH 40
#define MAX_INLINE_DEPTH 12

#define GROW(arr, n, cap)                                                      \
    do {                                                                       \
        if ((n) >= (cap)) {                                                    \
            (cap) = (cap) ? (cap) * 2 : 16;                                    \
            (arr) = realloc((arr), sizeof(*(arr)) * (size_t)(cap));            \
        }                                                                      \
    } while (0)

typedef struct {
    const char *s;
    int len;
    int no; /* source line number */
} Line;

typedef enum {
    B_DOC, B_PARA, B_HEADING, B_CODE, B_HTML, B_HR,
    B_QUOTE, B_LIST, B_ITEM, B_TABLE, B_TOC, B_MATH
} BType;

typedef struct Block Block;
struct Block {
    BType type;
    Block *child, *last, *next;
    int line, end_line;
    int level;                 /* heading level */
    Buf text;                  /* raw inline / literal content */
    char *info;                /* code fence info string */
    char *html, *id;           /* heading: rendered inline + anchor */
    int ordered, start, tight; /* list */
    int task;                  /* item: 0 none, 1 open, 2 done */
    int ncols, nrows;          /* table */
    char *align;
    char **cells;
    int *row_lines;
};

typedef struct {
    char *label, *url, *title;
} Ref;

typedef struct {
    char *label;
    Block *body;
    int num;
} Note;

typedef struct {
    const char *id; /* owned by the heading block */
    int next_suffix;
} Slug;

typedef struct {
    int flags;
    Ref *refs;
    int nrefs, caprefs;
    Note *notes;
    int nnotes, capnotes;
    int note_count, collecting_headings;
    MdHeading *heads;
    int nheads, capheads;
    Slug *slugs;
    int nslugs, capslugs;
    int depth, idepth;
} Parser;

/* ------------------------------------------------------------------ */
/* helpers                                                            */
/* ------------------------------------------------------------------ */

static char *xstrndup(const char *s, int n) {
    char *r = malloc((size_t)n + 1);
    if (n > 0) memcpy(r, s, (size_t)n);
    r[n] = 0;
    return r;
}

static int is_wsc(int c) {
    return c == 0 || c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
           c == '\f' || c == '\v';
}

static int is_punct(int c) { return c > 0 && c < 128 && ispunct(c); }

static int is_space_run(const char *s, int n) {
    for (int i = 0; i < n; i++)
        if (s[i] != ' ' && s[i] != '\t') return 0;
    return 1;
}

static int is_blank(const Line *l) { return is_space_run(l->s, l->len); }

static int indent_of(const Line *l) {
    int i = 0;
    while (i < l->len && l->s[i] == ' ') i++;
    return i;
}

static void esc_char(Buf *o, char c) {
    switch (c) {
    case '&': buf_puts(o, "&amp;"); break;
    case '<': buf_puts(o, "&lt;"); break;
    case '>': buf_puts(o, "&gt;"); break;
    case '"': buf_puts(o, "&quot;"); break;
    default: buf_putc(o, c);
    }
}

static void esc_html(Buf *o, const char *s, int n) {
    int start = 0;
    for (int i = 0; i < n; i++) {
        char c = s[i];
        if (c == '&' || c == '<' || c == '>' || c == '"') {
            buf_put(o, s + start, (size_t)(i - start));
            esc_char(o, c);
            start = i + 1;
        }
    }
    buf_put(o, s + start, (size_t)(n - start));
}

static int entity_len(const char *s, int n, int i) {
    int j = i + 1;
    if (j < n && s[j] == '#') {
        j++;
        int hex = 0;
        if (j < n && (s[j] == 'x' || s[j] == 'X')) { hex = 1; j++; }
        int st = j;
        while (j < n && j - st < 8 &&
               (hex ? isxdigit((unsigned char)s[j]) : isdigit((unsigned char)s[j])))
            j++;
        if (j == st || j >= n || s[j] != ';') return 0;
        return j + 1 - i;
    }
    int st = j;
    while (j < n && j - st < 32 && isalnum((unsigned char)s[j])) j++;
    if (j == st || j >= n || s[j] != ';') return 0;
    return j + 1 - i;
}

/* HTML-escape while resolving backslash escapes (titles). */
static void esc_bs(Buf *o, const char *s, int n) {
    for (int i = 0; i < n; i++) {
        if (s[i] == '\\' && i + 1 < n && is_punct((unsigned char)s[i + 1])) i++;
        esc_char(o, s[i]);
    }
}

static void url_out(Buf *o, const char *u, int n) {
    for (int i = 0; i < n; i++) {
        char c = u[i];
        if (c == '\\' && i + 1 < n && is_punct((unsigned char)u[i + 1])) c = u[++i];
        else if (c == '&') {
            int e = entity_len(u, n, i);
            if (e > 0) { buf_put(o, u + i, (size_t)e); i += e - 1; continue; }
        }
        switch (c) {
        case '&': buf_puts(o, "&amp;"); break;
        case '"': buf_puts(o, "%22"); break;
        case ' ': buf_puts(o, "%20"); break;
        case '<': buf_puts(o, "%3C"); break;
        case '>': buf_puts(o, "%3E"); break;
        case '\n': break;
        default: buf_putc(o, c);
        }
    }
}

/* Case-fold and collapse whitespace for reference / footnote labels. */
static char *norm_label(const char *s, int n) {
    Buf b;
    buf_init(&b);
    int sp = 0;
    for (int i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == ' ' || c == '\t' || c == '\n') { sp = 1; continue; }
        if (sp && b.len) buf_putc(&b, ' ');
        sp = 0;
        buf_putc(&b, (char)(c < 128 ? tolower(c) : c));
    }
    return buf_detach(&b);
}

static Ref *find_ref(Parser *P, const char *label) {
    for (int i = 0; i < P->nrefs; i++)
        if (!strcmp(P->refs[i].label, label)) return &P->refs[i];
    return NULL;
}

static Note *find_note(Parser *P, const char *label) {
    for (int i = 0; i < P->nnotes; i++)
        if (!strcmp(P->notes[i].label, label)) return &P->notes[i];
    return NULL;
}

/* Strip tags and decode the basic entities from rendered inline HTML. */
static char *strip_tags(const char *h, size_t n) {
    static const struct { const char *e; char c; } E[] = {
        {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&#39;", '\''}};
    Buf b;
    buf_init(&b);
    for (size_t i = 0; i < n; i++) {
        if (h[i] == '<') {
            if (!strncmp(h + i, "<annotation", 11)) { /* math: keep the rendered text, not the TeX source */
                const char *e = strstr(h + i, "</annotation>");
                i = e ? (size_t)(e - h) + 12 : n;
                continue;
            }
            while (i < n && h[i] != '>') i++;
            continue;
        }
        if (h[i] == '&') {
            int done = 0;
            for (size_t k = 0; k < sizeof E / sizeof E[0]; k++) {
                size_t L = strlen(E[k].e);
                if (i + L <= n && !memcmp(h + i, E[k].e, L)) {
                    buf_putc(&b, E[k].c);
                    i += L - 1;
                    done = 1;
                    break;
                }
            }
            if (done) continue;
        }
        buf_putc(&b, h[i]);
    }
    return buf_detach(&b);
}

static unsigned utf8_decode(const unsigned char *p, int available, int *len) {
    unsigned cp = p[0];
    *len = 1;
    if (cp < 0xC2 || cp > 0xF4) return cp;
    int width = cp < 0xE0 ? 2 : cp < 0xF0 ? 3 : 4;
    if (width > available) return cp;
    cp &= 0x7Fu >> width;
    for (int i = 1; i < width; i++) {
        if ((p[i] & 0xC0) != 0x80) return p[0];
        cp = (cp << 6) | (p[i] & 0x3Fu);
    }
    *len = width;
    return cp;
}

static int is_cjk_punct(unsigned cp) {
    return (cp >= 0x3000 && cp <= 0x303F) || (cp >= 0xFF01 && cp <= 0xFF0F) ||
           (cp >= 0xFF1A && cp <= 0xFF20) || (cp >= 0xFF3B && cp <= 0xFF40) ||
           (cp >= 0xFF5B && cp <= 0xFF65) || (cp >= 0x2010 && cp <= 0x205E);
}

static int is_inline_space(unsigned cp) {
    return (cp < 0x80 && is_wsc((int)cp)) || cp == 0xA0 || cp == 0x1680 ||
           (cp >= 0x2000 && cp <= 0x200A) || cp == 0x2028 || cp == 0x2029 ||
           cp == 0x202F || cp == 0x205F || cp == 0x3000;
}

static int is_inline_punct(unsigned cp) {
    return (cp < 0x80 && is_punct((int)cp)) || (cp != 0x3000 && is_cjk_punct(cp));
}

static int is_cjk_text(unsigned cp) {
    return (cp >= 0x3041 && cp <= 0x30FA) || (cp >= 0x3400 && cp <= 0x9FFF) ||
           (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0x20000 && cp <= 0x323AF);
}

static Slug *slug_slot(Parser *P, const char *id) {
    unsigned hash = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)id; *p; p++)
        hash = (hash ^ *p) * 16777619u;
    unsigned mask = (unsigned)P->capslugs - 1;
    unsigned i = hash & mask;
    while (P->slugs[i].id && strcmp(P->slugs[i].id, id)) i = (i + 1) & mask;
    return &P->slugs[i];
}

static void reserve_slug(Parser *P) {
    if (P->nslugs < P->capslugs / 2) return;
    Slug *old = P->slugs;
    int cap = P->capslugs;
    P->capslugs = cap ? 2 * cap : 32;
    P->slugs = calloc((size_t)P->capslugs, sizeof *P->slugs);
    for (int i = 0; i < cap; i++)
        if (old[i].id) *slug_slot(P, old[i].id) = old[i];
    free(old);
}

/* GitHub-style anchor ids, de-duplicated with -1, -2 ... */
static char *make_slug(Parser *P, const char *plain) {
    Buf b;
    buf_init(&b);
    const unsigned char *p = (const unsigned char *)plain;
    int remaining = (int)strlen(plain);
    while (remaining > 0) {
        int n;
        unsigned cp = utf8_decode(p, remaining, &n);
        if (cp >= 0x80) {
            if (!is_cjk_punct(cp)) buf_put(&b, (const char *)p, (size_t)n);
        } else if (isalnum((int)cp) || cp == '_' || cp == '-') {
            buf_putc(&b, (char)tolower((int)cp));
        } else if (cp == ' ') {
            buf_putc(&b, '-');
        }
        p += n;
        remaining -= n;
    }
    if (b.len == 0) buf_puts(&b, "section");
    reserve_slug(P);
    Slug *base = slug_slot(P, buf_cstr(&b)), *slot = base;
    size_t len = b.len;
    while (slot->id) {
        b.len = len;
        buf_printf(&b, "-%d", base->next_suffix++);
        slot = slug_slot(P, buf_cstr(&b));
    }
    char *slug = buf_detach(&b);
    *slot = (Slug){slug, 1};
    P->nslugs++;
    return slug;
}

/* ------------------------------------------------------------------ */
/* block tree                                                         */
/* ------------------------------------------------------------------ */

static Block *new_block(BType t, int line) {
    Block *b = calloc(1, sizeof *b);
    b->type = t;
    b->line = b->end_line = line;
    b->start = 1;
    return b;
}

static void add_child(Block *p, Block *c) {
    if (p->last) p->last->next = c;
    else p->child = c;
    p->last = c;
    if (c->end_line > p->end_line) p->end_line = c->end_line;
}

static void free_blocks(Block *b) {
    while (b) {
        Block *n = b->next;
        free_blocks(b->child);
        buf_free(&b->text);
        free(b->info);
        free(b->html);
        free(b->id);
        free(b->align);
        if (b->cells) {
            for (int i = 0; i < b->nrows * b->ncols; i++) free(b->cells[i]);
            free(b->cells);
        }
        free(b->row_lines);
        free(b);
        b = n;
    }
}

/* ---- line classifiers (t = text after indentation) ---- */

static int atx_level(const char *t, int tl) {
    int n = 0;
    while (n < tl && t[n] == '#') n++;
    if (n < 1 || n > 6) return 0;
    if (n < tl && t[n] != ' ') return 0;
    return n;
}

static int is_hr(const char *t, int tl) {
    if (tl < 3) return 0;
    char c = t[0];
    if (c != '-' && c != '*' && c != '_') return 0;
    int cnt = 0;
    for (int i = 0; i < tl; i++) {
        if (t[i] == c) cnt++;
        else if (t[i] != ' ') return 0;
    }
    return cnt >= 3;
}

static int fence_open(const char *t, int tl, char *ch, int *n) {
    if (tl < 3 || (t[0] != '`' && t[0] != '~')) return 0;
    int k = 0;
    while (k < tl && t[k] == t[0]) k++;
    if (k < 3) return 0;
    if (t[0] == '`')
        for (int j = k; j < tl; j++)
            if (t[j] == '`') return 0;
    *ch = t[0];
    *n = k;
    return 1;
}

static int setext_level(const char *t, int tl) {
    if (tl < 1 || (t[0] != '=' && t[0] != '-')) return 0;
    char c = t[0];
    int i = 0;
    while (i < tl && t[i] == c) i++;
    while (i < tl && t[i] == ' ') i++;
    return i == tl ? (c == '=' ? 1 : 2) : 0;
}

static const char *const RAW_TAGS[] = {"script", "pre", "style", "textarea", NULL};
static const char *const BLOCK_TAGS[] = {
    "address", "article", "aside", "base", "basefont", "blockquote", "body",
    "caption", "center", "col", "colgroup", "dd", "details", "dialog", "dir",
    "div", "dl", "dt", "fieldset", "figcaption", "figure", "footer", "form",
    "frame", "frameset", "h1", "h2", "h3", "h4", "h5", "h6", "head", "header",
    "hr", "html", "iframe", "legend", "li", "link", "main", "menu", "menuitem",
    "nav", "noframes", "ol", "optgroup", "option", "p", "param", "search",
    "section", "summary", "table", "tbody", "td", "tfoot", "th", "thead",
    "title", "tr", "track", "ul", NULL};

static int tag_eq(const char *s, int n, const char *tag) {
    if ((size_t)n != strlen(tag)) return 0;
    for (int i = 0; i < n; i++)
        if (tolower((unsigned char)s[i]) != tag[i]) return 0;
    return 1;
}

/* CommonMark HTML block start conditions 1-7 (0 = not HTML). */
static int html_block_type(const char *t, int tl) {
    if (tl < 2 || t[0] != '<') return 0;
    if (tl >= 4 && !memcmp(t, "<!--", 4)) return 2;
    if (t[1] == '?') return 3;
    if (tl >= 9 && !memcmp(t, "<![CDATA[", 9)) return 5;
    if (t[1] == '!' && tl > 2 && isalpha((unsigned char)t[2])) return 4;
    int p = 1, closing = 0;
    if (t[p] == '/') { p++; closing = 1; }
    if (p >= tl || !isalpha((unsigned char)t[p])) return 0;
    int q = p;
    while (q < tl && (isalnum((unsigned char)t[q]) || t[q] == '-')) q++;
    int endok = q == tl || t[q] == ' ' || t[q] == '>' ||
                (t[q] == '/' && q + 1 < tl && t[q + 1] == '>');
    if (endok && !closing)
        for (int k = 0; RAW_TAGS[k]; k++)
            if (tag_eq(t + p, q - p, RAW_TAGS[k])) return 1;
    if (endok)
        for (int k = 0; BLOCK_TAGS[k]; k++)
            if (tag_eq(t + p, q - p, BLOCK_TAGS[k])) return 6;
    char quote = 0;
    int k = q;
    for (; k < tl; k++) {
        char c = t[k];
        if (quote) { if (c == quote) quote = 0; }
        else if (c == '"' || c == '\'') quote = c;
        else if (c == '>') break;
        else if (c == '<') return 0;
    }
    if (k < tl && is_space_run(t + k + 1, tl - k - 1)) return 7;
    return 0;
}

static int contains_ci(const char *s, int n, const char *needle) {
    int m = (int)strlen(needle);
    for (int i = 0; i + m <= n; i++) {
        int j = 0;
        while (j < m && tolower((unsigned char)s[i + j]) == needle[j]) j++;
        if (j == m) return 1;
    }
    return 0;
}

static int html_block_ends(int type, const Line *l) {
    switch (type) {
    case 1:
        return contains_ci(l->s, l->len, "</script>") || contains_ci(l->s, l->len, "</pre>") ||
               contains_ci(l->s, l->len, "</style>") || contains_ci(l->s, l->len, "</textarea>");
    case 2: return contains_ci(l->s, l->len, "-->");
    case 3: return contains_ci(l->s, l->len, "?>");
    case 4: return contains_ci(l->s, l->len, ">");
    case 5: return contains_ci(l->s, l->len, "]]>");
    }
    return 0;
}

typedef struct {
    int ordered;
    char ch;
    int start;
    int col; /* column where item content begins */
    int empty;
} Marker;

static int parse_marker(const Line *l, Marker *m) {
    int ind = indent_of(l);
    if (ind >= 4 || ind >= l->len) return 0;
    const char *t = l->s + ind;
    int tl = l->len - ind, p;
    memset(m, 0, sizeof *m);
    if (t[0] == '-' || t[0] == '*' || t[0] == '+') {
        m->ch = t[0];
        p = 1;
    } else {
        int d = 0;
        long v = 0;
        while (d < tl && d < 9 && isdigit((unsigned char)t[d])) v = v * 10 + (t[d++] - '0');
        if (d == 0 || d >= tl || (t[d] != '.' && t[d] != ')')) return 0;
        m->ordered = 1;
        m->ch = t[d];
        m->start = (int)v;
        p = d + 1;
    }
    /* The renderer expands leading tabs. The editor uses the raw line. */
    if (p < tl && t[p] != ' ' && t[p] != '\t') return 0;
    int sp = 0;
    while (p + sp < tl && (t[p + sp] == ' ' || t[p + sp] == '\t')) sp++;
    if (p + sp >= tl) {
        m->empty = 1;
        m->col = ind + p + 1;
    } else if (sp > 4) {
        m->col = ind + p + 1;
    } else {
        m->col = ind + p + sp;
    }
    return 1;
}

/* A display-math block starts with a line that is just "$$", or is "$$…$$". */
static int math_block_start(const char *t, int tl) {
    while (tl > 0 && (t[tl - 1] == ' ' || t[tl - 1] == '\t')) tl--;
    if (tl < 2 || t[0] != '$' || t[1] != '$') return 0;
    return tl == 2 || (tl > 4 && t[tl - 1] == '$' && t[tl - 2] == '$');
}

static int is_footnote_start(const char *t, int tl) {
    if (tl < 5 || t[0] != '[' || t[1] != '^') return 0;
    int k = 2;
    while (k < tl && t[k] != ']' && !is_wsc((unsigned char)t[k])) k++;
    return k > 2 && k + 1 < tl && t[k] == ']' && t[k + 1] == ':';
}

static int interrupts_para(const Line *l) {
    int ind = indent_of(l);
    if (ind >= 4 || ind >= l->len) return 0;
    const char *t = l->s + ind;
    int tl = l->len - ind, fn;
    char fc;
    Marker m;
    if (atx_level(t, tl) || is_hr(t, tl) || fence_open(t, tl, &fc, &fn) || t[0] == '>') return 1;
    if (is_footnote_start(t, tl)) return 1;
    if (math_block_start(t, tl)) return 1;
    int h = html_block_type(t, tl);
    if (h >= 1 && h <= 6) return 1;
    if (parse_marker(l, &m) && !m.empty && (!m.ordered || m.start == 1)) return 1;
    return 0;
}

/* Could a following lazy line continue this line's paragraph? */
static int para_like(const Line *l) {
    int ind = indent_of(l);
    if (ind >= l->len || ind >= 4) return 0;
    const char *t = l->s + ind;
    int tl = l->len - ind, fn;
    char fc;
    if (atx_level(t, tl) || is_hr(t, tl) || fence_open(t, tl, &fc, &fn)) return 0;
    if (html_block_type(t, tl)) return 0;
    return 1;
}

typedef struct {
    int in;
    char ch;
    int n;
} Fence;

static void fence_track(Fence *f, const Line *l) {
    int ind = indent_of(l);
    if (ind >= 4 || ind >= l->len) return;
    const char *t = l->s + ind;
    int tl = l->len - ind;
    if (!f->in) {
        char c;
        int n;
        if (fence_open(t, tl, &c, &n)) { f->in = 1; f->ch = c; f->n = n; }
    } else if (t[0] == f->ch) {
        int k = 0;
        while (k < tl && t[k] == f->ch) k++;
        if (k >= f->n && is_space_run(t + k, tl - k)) f->in = 0;
    }
}

static int find_code_close(const char *s, int n, int from, int run) {
    for (int j = from; j < n;) {
        if (s[j] == '`') {
            int k = j;
            while (k < n && s[k] == '`') k++;
            if (k - j == run) return j;
            j = k;
        } else {
            j++;
        }
    }
    return -1;
}

/* ---- tables ---- */

static int split_cells(const char *s, int n, char ***out) {
    int a = 0, b = n;
    while (a < b && s[a] == ' ') a++;
    while (b > a && s[b - 1] == ' ') b--;
    if (a < b && s[a] == '|') a++;
    if (b > a && s[b - 1] == '|' && !(b - 2 >= a && s[b - 2] == '\\')) b--;
    char **cells = NULL;
    int nc = 0, cap = 0, start = a, j = a;
    for (;;) {
        if (j >= b || s[j] == '|') {
            int x = start, y = j;
            while (x < y && s[x] == ' ') x++;
            while (y > x && s[y - 1] == ' ') y--;
            Buf c;
            buf_init(&c);
            for (int k = x; k < y; k++) {
                if (s[k] == '\\' && k + 1 < y && s[k + 1] == '|') { buf_putc(&c, '|'); k++; }
                else buf_putc(&c, s[k]);
            }
            GROW(cells, nc, cap);
            cells[nc++] = buf_detach(&c);
            if (j >= b) break;
            start = ++j;
            continue;
        }
        if (s[j] == '\\' && j + 1 < b) { j += 2; continue; }
        if (s[j] == '`') {
            int r = 0;
            while (j + r < b && s[j + r] == '`') r++;
            int cl = find_code_close(s, b, j + r, r);
            j = cl >= 0 ? cl + r : j + r;
            continue;
        }
        j++;
    }
    *out = cells;
    return nc;
}

static void free_cells(char **c, int n) {
    for (int i = 0; i < n; i++) free(c[i]);
    free(c);
}

static int parse_align_row(const Line *l, char **align_out) {
    if (indent_of(l) >= 4 || !memchr(l->s, '|', (size_t)l->len)) return 0;
    char **cells;
    int nc = split_cells(l->s, l->len, &cells), ok = 1;
    char *al = malloc((size_t)nc + 1);
    for (int i = 0; i < nc && ok; i++) {
        const char *c = cells[i];
        int L = (int)strlen(c);
        if (L == 0) { ok = 0; break; }
        int left = c[0] == ':', right = L > 1 && c[L - 1] == ':';
        int k = left, dashes = 0;
        while (k < L - right && c[k] == '-') { k++; dashes++; }
        if (k != L - right || dashes == 0) ok = 0;
        al[i] = left && right ? 'c' : right ? 'r' : left ? 'l' : 0;
    }
    free_cells(cells, nc);
    if (!ok) { free(al); return 0; }
    *align_out = al;
    return nc;
}

/* ------------------------------------------------------------------ */
/* block parsing                                                      */
/* ------------------------------------------------------------------ */

static void parse_blocks(Parser *P, Line *L, int n, Block *parent);

static void put_trimmed(Buf *b, const Line *l) {
    int i = indent_of(l);
    buf_put(b, l->s + i, (size_t)(l->len - i));
}

static void rstrip(Buf *b) {
    while (b->len && (b->data[b->len - 1] == ' ' || b->data[b->len - 1] == '\n' ||
                      b->data[b->len - 1] == '\t'))
        b->len--;
}

static int parse_indented(Line *L, int n, int i, Block *parent) {
    Block *b = new_block(B_CODE, L[i].no);
    int j = i, last = i;
    while (j < n) {
        if (!is_blank(&L[j])) {
            if (indent_of(&L[j]) < 4) break;
            last = j;
        }
        j++;
    }
    for (int k = i; k <= last; k++) {
        int s = L[k].len < 4 ? L[k].len : 4;
        buf_put(&b->text, L[k].s + s, (size_t)(L[k].len - s));
        buf_putc(&b->text, '\n');
    }
    b->end_line = L[last].no;
    add_child(parent, b);
    return last + 1;
}

static int parse_fence(Line *L, int n, int i, int ind, char fch, int flen, Block *parent) {
    const char *t = L[i].s + ind;
    int tl = L[i].len - ind;
    Block *b = new_block(B_CODE, L[i].no);
    int a = flen, e = tl;
    while (a < e && t[a] == ' ') a++;
    while (e > a && t[e - 1] == ' ') e--;
    b->info = xstrndup(t + a, e - a);
    b->level = 1; /* fenced */
    int j = i + 1;
    while (j < n) {
        Line *c = &L[j];
        int ci = indent_of(c);
        b->end_line = c->no;
        j++;
        if (ci < 4 && ci < c->len && c->s[ci] == fch) {
            int k = ci;
            while (k < c->len && c->s[k] == fch) k++;
            if (k - ci >= flen && is_space_run(c->s + k, c->len - k)) break;
        }
        int strip = ci < ind ? ci : ind;
        buf_put(&b->text, c->s + strip, (size_t)(c->len - strip));
        buf_putc(&b->text, '\n');
    }
    add_child(parent, b);
    return j;
}

static int parse_math_block(Line *L, int n, int i, int ind, Block *parent) {
    const char *t = L[i].s + ind;
    int tl = L[i].len - ind;
    while (tl > 0 && (t[tl - 1] == ' ' || t[tl - 1] == '\t')) tl--;
    Block *b = new_block(B_MATH, L[i].no);
    if (tl > 4) { /* $$ … $$ on one line */
        buf_put(&b->text, t + 2, (size_t)(tl - 4));
        add_child(parent, b);
        return i + 1;
    }
    int j = i + 1;
    while (j < n) {
        Line *c = &L[j];
        int cl = c->len;
        while (cl > 0 && (c->s[cl - 1] == ' ' || c->s[cl - 1] == '\t')) cl--;
        b->end_line = c->no;
        j++;
        if (cl >= 2 && c->s[cl - 1] == '$' && c->s[cl - 2] == '$') {
            buf_put(&b->text, c->s, (size_t)(cl - 2));
            break;
        }
        buf_put(&b->text, c->s, (size_t)c->len);
        buf_putc(&b->text, '\n');
    }
    add_child(parent, b);
    return j;
}

static int parse_quote(Parser *P, Line *L, int n, int i, Block *parent) {
    Block *b = new_block(B_QUOTE, L[i].no);
    Line *sub = malloc(sizeof(Line) * (size_t)(n - i));
    int m = 0, j = i;
    Fence f = {0};
    while (j < n) {
        Line *c = &L[j];
        int ci = indent_of(c);
        if (!is_blank(c) && ci < 4 && c->s[ci] == '>') {
            int off = ci + 1;
            if (off < c->len && c->s[off] == ' ') off++;
            sub[m] = (Line){c->s + off, c->len - off, c->no};
        } else if (!is_blank(c) && m > 0 && !f.in && para_like(&sub[m - 1]) && !interrupts_para(c)) {
            sub[m] = *c;
        } else {
            break;
        }
        fence_track(&f, &sub[m]);
        m++;
        b->end_line = c->no;
        j++;
    }
    parse_blocks(P, sub, m, b);
    free(sub);
    add_child(parent, b);
    return j;
}

static int parse_html(Line *L, int n, int i, int type, Block *parent) {
    Block *b = new_block(B_HTML, L[i].no);
    int j = i;
    while (j < n) {
        Line *c = &L[j];
        if ((type == 6 || type == 7) && is_blank(c)) break;
        buf_put(&b->text, c->s, (size_t)c->len);
        buf_putc(&b->text, '\n');
        b->end_line = c->no;
        j++;
        if (type <= 5 && html_block_ends(type, c)) break;
    }
    add_child(parent, b);
    return j;
}

static int task_box(const char *s, int n) {
    return n >= 3 && s[0] == '[' && s[2] == ']' &&
           (s[1] == ' ' || s[1] == 'x' || s[1] == 'X') && (n == 3 || s[3] == ' ');
}

int md_task_offset(const char *line) {
    const char *end = line + strcspn(line, "\r\n");
    const char *p = line;
    while (p < end && (*p == ' ' || *p == '\t' || *p == '>')) p++;
    Line l = {p, (int)(end - p), 0};
    Marker m;
    if (!parse_marker(&l, &m) || m.empty) return -1;
    p += m.col;
    return task_box(p, (int)(end - p)) ? (int)(p - line) + 1 : -1;
}

static int parse_list(Parser *P, Line *L, int n, int i, Block *parent) {
    Marker first;
    parse_marker(&L[i], &first);
    Block *list = new_block(B_LIST, L[i].no);
    list->ordered = first.ordered;
    list->start = first.start;
    int loose = 0, j = i;
    Line *sub = malloc(sizeof(Line) * (size_t)(n - i + 1));
    while (j < n) {
        Marker mk, tmp;
        Line *ln = &L[j];
        if (!parse_marker(ln, &mk) || mk.ordered != first.ordered || mk.ch != first.ch) break;
        int ind = indent_of(ln);
        if (is_hr(ln->s + ind, ln->len - ind)) break;

        Block *item = new_block(B_ITEM, ln->no);
        int W = mk.col, m = 0;
        int c0 = W < ln->len ? W : ln->len;
        sub[m++] = (Line){ln->s + c0, ln->len - c0, ln->no};
        Fence f = {0};
        fence_track(&f, &sub[0]);
        j++;
        while (j < n) {
            Line *c = &L[j];
            if (is_blank(c)) {
                if (mk.empty && m == 1) break; /* empty item followed by blank */
                sub[m++] = (Line){c->s + c->len, 0, c->no};
                j++;
                continue;
            }
            int ci = indent_of(c);
            if (ci >= W) {
                sub[m] = (Line){c->s + W, c->len - W, c->no};
                fence_track(&f, &sub[m++]);
                j++;
                continue;
            }
            if (!f.in && !is_blank(&sub[m - 1]) && para_like(&sub[m - 1]) && !interrupts_para(c) &&
                !parse_marker(c, &tmp)) {
                sub[m++] = (Line){c->s + ci, c->len - ci, c->no};
                j++;
                continue;
            }
            break;
        }
        int trailing = 0;
        while (m > 1 && is_blank(&sub[m - 1])) { m--; trailing = 1; }

        /* task list item */
        Line *h = &sub[0];
        if (task_box(h->s, h->len)) {
            item->task = h->s[1] == ' ' ? 1 : 2;
            int skip = h->len > 3 ? 4 : 3;
            h->s += skip;
            h->len -= skip;
        }

        parse_blocks(P, sub, m, item);
        item->end_line = sub[m - 1].no;
        for (Block *c = item->child; c && c->next; c = c->next)
            if (c->next->line > c->end_line + 1) loose = 1;
        add_child(list, item);

        int k = j;
        while (k < n && is_blank(&L[k])) k++;
        int blank_after = trailing || k > j;
        if (k < n && parse_marker(&L[k], &tmp) && tmp.ordered == first.ordered && tmp.ch == first.ch &&
            !is_hr(L[k].s + indent_of(&L[k]), L[k].len - indent_of(&L[k]))) {
            if (blank_after) loose = 1;
            j = k;
        } else {
            break;
        }
    }
    free(sub);
    list->tight = !loose;
    add_child(parent, list);
    return j;
}

static int parse_table(Line *L, int n, int i, char *align, int ncols, Block *parent) {
    Block *b = new_block(B_TABLE, L[i].no);
    b->ncols = ncols;
    b->align = align;
    int cap = 0;
    int j = i;
    while (j < n) {
        if (j == i + 1) { j++; continue; } /* delimiter row */
        Line *c = &L[j];
        if (j > i + 1 && (is_blank(c) || interrupts_para(c))) break;
        char **cells;
        int nc = split_cells(c->s, c->len, &cells);
        if (b->nrows + 1 > cap) {
            cap = cap ? cap * 2 : 8;
            b->cells = realloc(b->cells, sizeof(char *) * (size_t)(cap * ncols));
            b->row_lines = realloc(b->row_lines, sizeof(int) * (size_t)cap);
        }
        for (int k = 0; k < ncols; k++)
            b->cells[b->nrows * ncols + k] = k < nc ? cells[k] : strdup("");
        for (int k = ncols; k < nc; k++) free(cells[k]);
        free(cells);
        b->row_lines[b->nrows++] = c->no;
        b->end_line = c->no;
        j++;
    }
    add_child(parent, b);
    return j;
}

static int parse_footnote_def(Parser *P, Line *L, int n, int i) {
    Line *ln = &L[i];
    int ind = indent_of(ln);
    const char *t = ln->s + ind;
    int tl = ln->len - ind, k = 2;
    while (k < tl && t[k] != ']' && !is_wsc((unsigned char)t[k])) k++;
    if (k >= tl || k == 2 || k + 1 >= tl || t[k] != ']' || t[k + 1] != ':') return i;
    char *label = norm_label(t + 2, k - 2);
    int a = k + 2;
    while (a < tl && t[a] == ' ') a++;
    Line *sub = malloc(sizeof(Line) * (size_t)(n - i));
    int m = 0, j = i + 1;
    sub[m++] = (Line){t + a, tl - a, ln->no};
    Fence f = {0};
    fence_track(&f, &sub[0]);
    while (j < n) {
        Line *c = &L[j];
        if (is_blank(c)) { sub[m++] = (Line){c->s + c->len, 0, c->no}; j++; continue; }
        int ci = indent_of(c);
        if (ci >= 4) { sub[m] = (Line){c->s + 4, c->len - 4, c->no}; fence_track(&f, &sub[m++]); j++; continue; }
        if (!f.in && !is_blank(&sub[m - 1]) && para_like(&sub[m - 1]) && !interrupts_para(c)) {
            sub[m++] = *c;
            j++;
            continue;
        }
        break;
    }
    while (m > 1 && is_blank(&sub[m - 1])) m--;
    Block *body = new_block(B_DOC, ln->no);
    parse_blocks(P, sub, m, body);
    free(sub);
    if (find_note(P, label)) {
        free(label);
        free_blocks(body);
    } else {
        GROW(P->notes, P->nnotes, P->capnotes);
        P->notes[P->nnotes++] = (Note){label, body, 0};
    }
    return j;
}

/* [label]: url "title"  — single-line reference definitions. */
static int parse_ref_def(Parser *P, const char *t, int tl) {
    if (tl < 4 || t[0] != '[' || t[1] == '^') return 0;
    int k = 1;
    while (k < tl && t[k] != ']') {
        if (t[k] == '\\') k++;
        else if (t[k] == '[') return 0;
        k++;
    }
    if (k >= tl || k == 1 || k + 1 >= tl || t[k + 1] != ':') return 0;
    int p = k + 2;
    while (p < tl && t[p] == ' ') p++;
    if (p >= tl) return 0;
    int us, ul;
    if (t[p] == '<') {
        int q = p + 1;
        while (q < tl && t[q] != '>') q++;
        if (q >= tl) return 0;
        us = p + 1;
        ul = q - p - 1;
        p = q + 1;
    } else {
        int q = p;
        while (q < tl && t[q] != ' ') q++;
        us = p;
        ul = q - p;
        p = q;
    }
    int sp = p;
    while (p < tl && t[p] == ' ') p++;
    int ts = 0, tlen = -1;
    if (p < tl && p > sp && (t[p] == '"' || t[p] == '\'' || t[p] == '(')) {
        char close = t[p] == '(' ? ')' : t[p];
        int q = p + 1;
        while (q < tl && t[q] != close) {
            if (t[q] == '\\') q++;
            q++;
        }
        if (q >= tl) return 0;
        ts = p + 1;
        tlen = q - p - 1;
        p = q + 1;
        while (p < tl && t[p] == ' ') p++;
    }
    if (p != tl) return 0;
    char *label = norm_label(t + 1, k - 1);
    if (find_ref(P, label)) {
        free(label);
        return 1;
    }
    GROW(P->refs, P->nrefs, P->caprefs);
    P->refs[P->nrefs++] = (Ref){label, xstrndup(t + us, ul), tlen >= 0 ? xstrndup(t + ts, tlen) : NULL};
    return 1;
}

static int is_toc(const char *t, int tl) {
    while (tl > 0 && t[tl - 1] == ' ') tl--;
    return (tl == 5 && contains_ci(t, tl, "[toc]")) || (tl == 7 && contains_ci(t, tl, "[[toc]]"));
}

static int parse_para(Line *L, int n, int i, Block *parent) {
    Block *b = new_block(B_PARA, L[i].no);
    put_trimmed(&b->text, &L[i]);
    int j = i + 1;
    while (j < n) {
        Line *c = &L[j];
        if (is_blank(c)) break;
        int ci = indent_of(c);
        if (ci < 4) {
            int sl = setext_level(c->s + ci, c->len - ci);
            if (sl) {
                b->type = B_HEADING;
                b->level = sl;
                b->end_line = c->no;
                j++;
                break;
            }
            if (interrupts_para(c)) break;
        }
        buf_putc(&b->text, '\n');
        put_trimmed(&b->text, c);
        b->end_line = c->no;
        j++;
    }
    rstrip(&b->text);
    add_child(parent, b);
    return j;
}

static void parse_blocks(Parser *P, Line *L, int n, Block *parent) {
    P->depth++;
    int nested_ok = P->depth < MAX_BLOCK_DEPTH;
    int i = 0;
    while (i < n) {
        Line *ln = &L[i];
        if (is_blank(ln)) { i++; continue; }
        int ind = indent_of(ln);
        const char *t = ln->s + ind;
        int tl = ln->len - ind, flen, lvl, ht;
        char fch;
        Marker mk;
        char *align;

        if (ind >= 4) { i = parse_indented(L, n, i, parent); continue; }
        if (fence_open(t, tl, &fch, &flen)) { i = parse_fence(L, n, i, ind, fch, flen, parent); continue; }
        if (math_block_start(t, tl)) { i = parse_math_block(L, n, i, ind, parent); continue; }
        if ((lvl = atx_level(t, tl))) {
            Block *b = new_block(B_HEADING, ln->no);
            b->level = lvl;
            int a = lvl, e = tl;
            while (a < e && t[a] == ' ') a++;
            while (e > a && t[e - 1] == ' ') e--;
            int h = e;
            while (h > a && t[h - 1] == '#') h--;
            if (h == a || t[h - 1] == ' ') {
                e = h;
                while (e > a && t[e - 1] == ' ') e--;
            }
            buf_put(&b->text, t + a, (size_t)(e - a));
            add_child(parent, b);
            i++;
            continue;
        }
        if (is_hr(t, tl)) {
            add_child(parent, new_block(B_HR, ln->no));
            i++;
            continue;
        }
        if (nested_ok && t[0] == '>') { i = parse_quote(P, L, n, i, parent); continue; }
        if (nested_ok && tl > 3 && t[0] == '[' && t[1] == '^') {
            int r = parse_footnote_def(P, L, n, i);
            if (r > i) { i = r; continue; }
        }
        if ((ht = html_block_type(t, tl))) { i = parse_html(L, n, i, ht, parent); continue; }
        if (nested_ok && parse_marker(ln, &mk)) { i = parse_list(P, L, n, i, parent); continue; }
        if (i + 1 < n && memchr(t, '|', (size_t)tl)) {
            int nc = parse_align_row(&L[i + 1], &align);
            if (nc > 0) {
                char **hc;
                int nh = split_cells(t, tl, &hc);
                free_cells(hc, nh);
                if (nh == nc) { i = parse_table(L, n, i, align, nc, parent); continue; }
                free(align);
            }
        }
        if (t[0] == '[' && parse_ref_def(P, t, tl)) { i++; continue; }
        if (is_toc(t, tl)) {
            add_child(parent, new_block(B_TOC, ln->no));
            i++;
            continue;
        }
        i = parse_para(L, n, i, parent);
    }
    P->depth--;
}

/* ------------------------------------------------------------------ */
/* inline parsing                                                     */
/* ------------------------------------------------------------------ */

typedef struct {
    int delim;
    Buf text; /* finished HTML for text nodes */
    char ch;
    int count, orig, can_open, can_close;
    Buf open, close;
} INode;

typedef struct {
    INode *v;
    int n, cap;
} INodes;

static Buf *itext(INodes *ns) {
    if (ns->n == 0 || ns->v[ns->n - 1].delim) {
        GROW(ns->v, ns->n, ns->cap);
        memset(&ns->v[ns->n], 0, sizeof(INode));
        ns->n++;
    }
    return &ns->v[ns->n - 1].text;
}

static void inline_render(Parser *P, const char *s, int len, Buf *out, int no_links);

static int match_bracket(const char *s, int n, int i) {
    int depth = 0;
    for (int j = i; j < n; j++) {
        char c = s[j];
        if (c == '\\' && j + 1 < n) { j++; continue; }
        if (c == '`') {
            int r = 0;
            while (j + r < n && s[j + r] == '`') r++;
            int cl = find_code_close(s, n, j + r, r);
            j = (cl >= 0 ? cl + r : j + r) - 1;
            continue;
        }
        if (c == '[') depth++;
        else if (c == ']' && --depth == 0) return j;
    }
    return -1;
}

static int skip_ws(const char *s, int n, int i) {
    while (i < n && (s[i] == ' ' || s[i] == '\n' || s[i] == '\t')) i++;
    return i;
}

/* Parses "(dest "title")" starting at s[p] == '('. */
static int parse_link_tail(const char *s, int n, int p, int *ds, int *dl, int *ts, int *tl, int *end) {
    int i = skip_ws(s, n, p + 1);
    if (i < n && s[i] == '<') {
        int j = i + 1;
        while (j < n && s[j] != '>' && s[j] != '\n' && s[j] != '<') {
            if (s[j] == '\\' && j + 1 < n) j++;
            j++;
        }
        if (j >= n || s[j] != '>') return 0;
        *ds = i + 1;
        *dl = j - i - 1;
        i = j + 1;
    } else {
        int depth = 0, j = i;
        while (j < n) {
            char c = s[j];
            if (c == '\\' && j + 1 < n && is_punct((unsigned char)s[j + 1])) { j += 2; continue; }
            if (c == '(') depth++;
            else if (c == ')') {
                if (depth == 0) break;
                depth--;
            } else if (is_wsc((unsigned char)c)) break;
            j++;
        }
        *ds = i;
        *dl = j - i;
        i = j;
    }
    int before = i;
    i = skip_ws(s, n, i);
    *tl = -1;
    if (i < n && i > before && (s[i] == '"' || s[i] == '\'' || s[i] == '(')) {
        char close = s[i] == '(' ? ')' : s[i];
        int j = i + 1;
        while (j < n && s[j] != close) {
            if (s[j] == '\\' && j + 1 < n) j++;
            j++;
        }
        if (j >= n) return 0;
        *ts = i + 1;
        *tl = j - i - 1;
        i = skip_ws(s, n, j + 1);
    }
    if (i < n && s[i] == ')') {
        *end = i + 1;
        return 1;
    }
    return 0;
}

/* s[i] == '[' ; returns end index or 0. */
static int try_link(Parser *P, const char *s, int n, int i, int image, Buf *b) {
    int close = match_bracket(s, n, i);
    if (close < 0) return 0;
    const char *text = s + i + 1;
    int tlen = close - i - 1;
    const char *url, *title = NULL;
    int ulen, titlen = 0, end;
    int ds, dl, ts = 0, tl;
    if (close + 1 < n && s[close + 1] == '(' && parse_link_tail(s, n, close + 1, &ds, &dl, &ts, &tl, &end)) {
        url = s + ds;
        ulen = dl;
        if (tl >= 0) { title = s + ts; titlen = tl; }
    } else {
        const char *lab = text;
        int llen = tlen;
        end = close + 1;
        if (close + 1 < n && s[close + 1] == '[') {
            int k = close + 2;
            while (k < n && s[k] != ']' && s[k] != '[') k++;
            if (k < n && s[k] == ']') {
                if (k > close + 2) { lab = s + close + 2; llen = k - close - 2; }
                end = k + 1;
            }
        }
        if (llen <= 0 || lab[0] == '^') return 0;
        char *nl = norm_label(lab, llen);
        Ref *r = find_ref(P, nl);
        free(nl);
        if (!r) return 0;
        url = r->url;
        ulen = (int)strlen(r->url);
        if (r->title) { title = r->title; titlen = (int)strlen(r->title); }
    }
    if (image) {
        Buf alt;
        buf_init(&alt);
        inline_render(P, text, tlen, &alt, 1);
        char *plain = strip_tags(alt.data ? alt.data : "", alt.len);
        buf_puts(b, "<img src=\"");
        url_out(b, url, ulen);
        buf_puts(b, "\" alt=\"");
        esc_html(b, plain, (int)strlen(plain));
        buf_putc(b, '"');
        if (title) { buf_puts(b, " title=\""); esc_bs(b, title, titlen); buf_putc(b, '"'); }
        buf_puts(b, " />");
        free(plain);
        buf_free(&alt);
    } else {
        buf_puts(b, "<a href=\"");
        url_out(b, url, ulen);
        buf_putc(b, '"');
        if (title) { buf_puts(b, " title=\""); esc_bs(b, title, titlen); buf_putc(b, '"'); }
        buf_putc(b, '>');
        inline_render(P, text, tlen, b, 1);
        buf_puts(b, "</a>");
    }
    return end;
}

static int try_footnote_ref(Parser *P, const char *s, int n, int i, Buf *b) {
    int k = i + 2;
    while (k < n && s[k] != ']' && s[k] != '[' && !is_wsc((unsigned char)s[k])) k++;
    if (k >= n || s[k] != ']' || k == i + 2) return 0;
    char *lab = norm_label(s + i + 2, k - i - 2);
    Note *nt = find_note(P, lab);
    free(lab);
    if (!nt) return 0;
    /* The outline and TOC omit note markers. Number them in reading order. */
    if (P->collecting_headings) return k + 1;
    if (!nt->num) {
        nt->num = ++P->note_count;
        buf_printf(b, "<sup class=\"footnote-ref\"><a href=\"#fn-%d\" id=\"fnref-%d\">%d</a></sup>",
                   nt->num, nt->num, nt->num);
    } else {
        buf_printf(b, "<sup class=\"footnote-ref\"><a href=\"#fn-%d\">%d</a></sup>", nt->num, nt->num);
    }
    return k + 1;
}

/* <scheme:...>, <user@host>, or raw inline HTML. */
static int try_angle(const char *s, int n, int i, Buf *b, int no_links) {
    int j = i + 1;
    if (j < n && isalpha((unsigned char)s[j])) {
        int k = j;
        while (k < n && (isalnum((unsigned char)s[k]) || s[k] == '+' || s[k] == '.' || s[k] == '-')) k++;
        if (k < n && s[k] == ':' && k - j >= 2 && k - j <= 32) {
            int e = k + 1;
            while (e < n && s[e] != '>' && s[e] != '<' && !is_wsc((unsigned char)s[e])) e++;
            if (e < n && s[e] == '>') {
                if (!no_links) {
                    buf_puts(b, "<a href=\"");
                    url_out(b, s + j, e - j);
                    buf_puts(b, "\">");
                }
                esc_html(b, s + j, e - j);
                if (!no_links) buf_puts(b, "</a>");
                return e + 1;
            }
        }
        int e = j;
        while (e < n && (isalnum((unsigned char)s[e]) || strchr(".!#$%&'*+/=?^_`{|}~-", s[e]))) e++;
        if (e < n && s[e] == '@') {
            int f = e + 1;
            while (f < n && (isalnum((unsigned char)s[f]) || s[f] == '-' || s[f] == '.')) f++;
            if (f < n && s[f] == '>' && f > e + 1) {
                if (!no_links) {
                    buf_puts(b, "<a href=\"mailto:");
                    url_out(b, s + j, f - j);
                    buf_puts(b, "\">");
                }
                esc_html(b, s + j, f - j);
                if (!no_links) buf_puts(b, "</a>");
                return f + 1;
            }
        }
    }
    if (j + 2 < n && s[j] == '!' && s[j + 1] == '-' && s[j + 2] == '-') {
        for (int k = j + 3; k + 2 < n; k++)
            if (s[k] == '-' && s[k + 1] == '-' && s[k + 2] == '>') {
                buf_put(b, s + i, (size_t)(k + 3 - i));
                return k + 3;
            }
        return 0;
    }
    int k = j;
    if (k < n && s[k] == '/') k++;
    if (k < n && isalpha((unsigned char)s[k])) {
        while (k < n && (isalnum((unsigned char)s[k]) || s[k] == '-')) k++;
        if (k < n && !(is_wsc((unsigned char)s[k]) || s[k] == '>' || s[k] == '/')) return 0;
        char q = 0;
        while (k < n) {
            char c = s[k];
            if (q) { if (c == q) q = 0; }
            else if (c == '"' || c == '\'') q = c;
            else if (c == '>') break;
            else if (c == '<') return 0;
            k++;
        }
        if (k < n && s[k] == '>') {
            buf_put(b, s + i, (size_t)(k + 1 - i));
            return k + 1;
        }
    }
    return 0;
}

/* GFM extended autolinks: http://, https://, www. */
static int try_bare_url(const char *s, int n, int i, Buf *b) {
    unsigned char prev = i > 0 ? (unsigned char)s[i - 1] : 0;
    if (!(prev == 0 || prev >= 0x80 || is_wsc(prev) || strchr("*_~(\"'", prev))) return 0;
    int pre, www = 0;
    if (n - i > 8 && !strncmp(s + i, "https://", 8)) pre = 8;
    else if (n - i > 7 && !strncmp(s + i, "http://", 7)) pre = 7;
    else if (n - i > 4 && !strncmp(s + i, "www.", 4)) { pre = 4; www = 1; }
    else return 0;
    int j = i + pre;
    while (j < n && !is_wsc((unsigned char)s[j]) && s[j] != '<' && (unsigned char)s[j] < 0x80) j++;
    while (j > i + pre && strchr("?!.,:*_~'\";", s[j - 1])) j--;
    if (j > i + pre && s[j - 1] == ')') {
        int open = 0, cl = 0;
        for (int k = i; k < j; k++) {
            if (s[k] == '(') open++;
            else if (s[k] == ')') cl++;
        }
        while (j > i + pre && s[j - 1] == ')' && cl > open) { j--; cl--; }
    }
    if (j <= i + pre) return 0;
    if (www && !memchr(s + i + pre, '.', (size_t)(j - i - pre))) return 0;
    buf_puts(b, "<a href=\"");
    if (www) buf_puts(b, "http://");
    url_out(b, s + i, j - i);
    buf_puts(b, "\">");
    esc_html(b, s + i, j - i);
    buf_puts(b, "</a>");
    return j;
}

/* $…$ (inline) and $$…$$ (display) math, with Pandoc's rules so that prices
   like "$5 and $10" stay text: the opening $ is not followed by a space, the
   closing $ is not preceded by a space nor followed by a digit. */
static int try_math(const char *s, int n, int i, Buf *b) {
    int dbl = i + 1 < n && s[i + 1] == '$';
    int a = i + (dbl ? 2 : 1);
    if (a >= n) return 0;
    if (!dbl && (s[a] == ' ' || s[a] == '\t' || s[a] == '\n')) return 0;
    for (int j = a; j < n; j++) {
        if (s[j] == '\\' && j + 1 < n) {
            j++;
            continue;
        }
        if (s[j] != '$') continue;
        if (dbl) {
            if (j + 1 < n && s[j + 1] == '$' && j > a) {
                tex_to_mathml(s + a, (size_t)(j - a), 1, b);
                return j + 2;
            }
            continue;
        }
        if (j == a) return 0;
        if (s[j - 1] == ' ' || s[j - 1] == '\t' || s[j - 1] == '\n') continue;
        if (j + 1 < n && isdigit((unsigned char)s[j + 1])) continue;
        tex_to_mathml(s + a, (size_t)(j - a), 0, b);
        return j + 1;
    }
    return 0;
}

static void emit_code_span(Buf *b, const char *s, int n) {
    Buf t;
    buf_init(&t);
    for (int k = 0; k < n; k++) buf_putc(&t, s[k] == '\n' ? ' ' : s[k]);
    const char *c = t.data ? t.data : "";
    int a = 0, e = (int)t.len;
    if (e >= 2 && c[0] == ' ' && c[e - 1] == ' ' && !is_space_run(c, e)) { a = 1; e--; }
    buf_puts(b, "<code>");
    esc_html(b, c + a, e - a);
    buf_puts(b, "</code>");
    buf_free(&t);
}

static int chidx(char c) { return c == '*' ? 0 : c == '_' ? 1 : c == '~' ? 2 : 3; }

static void process_emphasis(INode *v, int n) {
    int bottom[4][3][2];
    for (int a = 0; a < 4; a++)
        for (int b = 0; b < 3; b++) bottom[a][b][0] = bottom[a][b][1] = -1;
    for (int c = 0; c < n; c++) {
        INode *C = &v[c];
        if (!C->delim || !C->can_close) continue;
        int ci = chidx(C->ch);
        while (C->count > 0) {
            int *bot = &bottom[ci][C->orig % 3][C->can_open ? 1 : 0];
            int found = -1;
            for (int o = c - 1; o > *bot; o--) {
                INode *O = &v[o];
                if (!O->delim || O->ch != C->ch || !O->can_open || O->count == 0) continue;
                if ((C->ch == '*' || C->ch == '_') && (O->can_close || C->can_open) &&
                    (O->orig + C->orig) % 3 == 0 && !(O->orig % 3 == 0 && C->orig % 3 == 0))
                    continue;
                found = o;
                break;
            }
            if (found < 0) { *bot = c - 1; break; }
            INode *O = &v[found];
            int use = (C->ch == '*' || C->ch == '_') ? (O->count >= 2 && C->count >= 2 ? 2 : 1) : 2;
            const char *tag = C->ch == '~' ? "del" : C->ch == '=' ? "mark" : use == 2 ? "strong" : "em";
            Buf nb;
            buf_init(&nb);
            buf_printf(&nb, "<%s>", tag);
            if (O->open.len) buf_put(&nb, O->open.data, O->open.len);
            buf_free(&O->open);
            O->open = nb;
            buf_printf(&C->close, "</%s>", tag);
            O->count -= use;
            C->count -= use;
            for (int k = found + 1; k < c; k++)
                if (v[k].delim) v[k].can_open = v[k].can_close = 0;
        }
    }
}

static void inline_render(Parser *P, const char *s, int len, Buf *out, int no_links) {
    INodes ns = {0};
    P->idepth++;
    int deep = P->idepth >= MAX_INLINE_DEPTH;
    int i = 0;
    while (i < len) {
        unsigned char c = (unsigned char)s[i];
        int e;
        switch (c) {
        case '\\':
            if (i + 1 < len && s[i + 1] == '\n') {
                Buf *b = itext(&ns);
                while (b->len && b->data[b->len - 1] == ' ') b->len--;
                buf_puts(b, "<br />\n");
                i += 2;
                while (i < len && s[i] == ' ') i++;
                continue;
            }
            if (i + 1 < len && is_punct((unsigned char)s[i + 1])) {
                esc_char(itext(&ns), s[i + 1]);
                i += 2;
                continue;
            }
            buf_putc(itext(&ns), '\\');
            i++;
            continue;
        case '`': {
            int r = 0;
            while (i + r < len && s[i + r] == '`') r++;
            int cl = find_code_close(s, len, i + r, r);
            if (cl < 0) {
                buf_put(itext(&ns), s + i, (size_t)r);
                i += r;
                continue;
            }
            emit_code_span(itext(&ns), s + i + r, cl - i - r);
            i = cl + r;
            continue;
        }
        case '*': case '_': case '~': case '=': {
            int r = 0;
            while (i + r < len && s[i + r] == (char)c) r++;
            if ((c == '~' || c == '=') && r != 2) {
                buf_put(itext(&ns), s + i, (size_t)r);
                i += r;
                continue;
            }
            const unsigned char *bytes = (const unsigned char *)s;
            int start = i - 1, width;
            while (start > 0 && i - start < 4 && (bytes[start] & 0xC0) == 0x80) start--;
            unsigned prev = i > 0 ? utf8_decode(bytes + start, i - start, &width) : 0;
            unsigned next = i + r < len ? utf8_decode(bytes + i + r, len - i - r, &width) : 0;
            int prev_punct = is_inline_punct(prev), next_punct = is_inline_punct(next);
            /* CJK prose can use emphasis around quotes without spaces on either side. */
            int lf = !is_inline_space(next) &&
                     (!next_punct || is_inline_space(prev) || prev_punct || is_cjk_text(prev));
            int rf = !is_inline_space(prev) &&
                     (!prev_punct || is_inline_space(next) || next_punct || is_cjk_text(next));
            GROW(ns.v, ns.n, ns.cap);
            INode *d = &ns.v[ns.n++];
            memset(d, 0, sizeof *d);
            d->delim = 1;
            d->ch = (char)c;
            d->count = d->orig = r;
            if (c == '_') {
                d->can_open = lf && (!rf || prev_punct);
                d->can_close = rf && (!lf || next_punct);
            } else {
                d->can_open = lf;
                d->can_close = rf;
            }
            i += r;
            continue;
        }
        case '!':
            if (!deep && i + 1 < len && s[i + 1] == '[' && (e = try_link(P, s, len, i + 1, 1, itext(&ns))) > 0) {
                i = e;
                continue;
            }
            buf_putc(itext(&ns), '!');
            i++;
            continue;
        case '[':
            if (i + 1 < len && s[i + 1] == '^' && (e = try_footnote_ref(P, s, len, i, itext(&ns))) > 0) {
                i = e;
                continue;
            }
            if (!no_links && !deep && (e = try_link(P, s, len, i, 0, itext(&ns))) > 0) {
                i = e;
                continue;
            }
            buf_putc(itext(&ns), '[');
            i++;
            continue;
        case '$':
            if ((e = try_math(s, len, i, itext(&ns))) > 0) { i = e; continue; }
            buf_putc(itext(&ns), '$');
            i++;
            continue;
        case '<':
            if ((e = try_angle(s, len, i, itext(&ns), no_links)) > 0) { i = e; continue; }
            buf_puts(itext(&ns), "&lt;");
            i++;
            continue;
        case '&':
            if ((e = entity_len(s, len, i)) > 0) {
                buf_put(itext(&ns), s + i, (size_t)e);
                i += e;
                continue;
            }
            buf_puts(itext(&ns), "&amp;");
            i++;
            continue;
        case '\n': {
            Buf *b = itext(&ns);
            int sp = 0;
            while (b->len && b->data[b->len - 1] == ' ') { b->len--; sp++; }
            buf_puts(b, sp >= 2 ? "<br />\n" : "\n");
            i++;
            while (i < len && s[i] == ' ') i++;
            continue;
        }
        case 'h': case 'w':
            if (!no_links && (e = try_bare_url(s, len, i, itext(&ns))) > 0) {
                i = e;
                continue;
            }
            /* fall through */
        default:
            esc_char(itext(&ns), (char)c);
            i++;
        }
    }

    process_emphasis(ns.v, ns.n);
    for (int k = 0; k < ns.n; k++) {
        INode *x = &ns.v[k];
        if (!x->delim) {
            if (x->text.len) buf_put(out, x->text.data, x->text.len);
        } else {
            if (x->close.len) buf_put(out, x->close.data, x->close.len);
            for (int r = 0; r < x->count; r++) buf_putc(out, x->ch);
            if (x->open.len) buf_put(out, x->open.data, x->open.len);
        }
        buf_free(&x->text);
        buf_free(&x->open);
        buf_free(&x->close);
    }
    free(ns.v);
    P->idepth--;
}

static void render_inline(Parser *P, Block *b, Buf *o) {
    inline_render(P, b->text.data ? b->text.data : "", (int)b->text.len, o, 0);
}

/* ------------------------------------------------------------------ */
/* rendering                                                          */
/* ------------------------------------------------------------------ */

static void attr_line(Parser *P, Buf *o, int line) {
    if (P->flags & MD_SOURCE_LINES) buf_printf(o, " data-line=\"%d\"", line);
}

static void collect_headings(Parser *P, Block *b) {
    for (; b; b = b->next) {
        if (b->type == B_HEADING) {
            Buf h;
            buf_init(&h);
            render_inline(P, b, &h);
            b->html = buf_detach(&h);
            char *plain = strip_tags(b->html, strlen(b->html));
            if (P->nnotes) {
                free(b->html);
                b->html = NULL; /* render with numbered notes in the main pass */
            }
            b->id = make_slug(P, plain);
            GROW(P->heads, P->nheads, P->capheads);
            P->heads[P->nheads++] = (MdHeading){b->level, b->line, plain, strdup(b->id)};
        }
        collect_headings(P, b->child);
    }
}

/* ```math always holds a formula. ```latex / ```tex usually do too, but may
   also hold LaTeX document source, which is left as a code block. */
static int fence_is_math(const Block *b) {
    static const char *const langs[] = {"math", "latex", "tex", "katex"};
    static const char *const doc_cmds[] = {"\\documentclass", "\\usepackage", "\\begin{document}", "\\section",
                                           "\\chapter", "\\newcommand", "\\def\\", "\\input{", "\\include{"};
    if (!b->info) return 0;
    int k = 0;
    while (b->info[k] && b->info[k] != ' ' && b->info[k] != '{') k++;
    int lang = -1;
    for (int j = 0; j < (int)(sizeof langs / sizeof *langs); j++)
        if ((int)strlen(langs[j]) == k && !strncasecmp(b->info, langs[j], k)) lang = j;
    if (lang < 0) return 0;
    if (lang == 0) return 1;
    for (int j = 0; j < (int)(sizeof doc_cmds / sizeof *doc_cmds); j++)
        if (b->text.data && memmem(b->text.data, b->text.len, doc_cmds[j], strlen(doc_cmds[j]))) return 0;
    return 1;
}

static void render_block(Parser *P, Block *b, Buf *o, int tight);

static void render_children(Parser *P, Block *b, Buf *o, int tight) {
    for (Block *c = b->child; c; c = c->next) render_block(P, c, o, tight);
}

static void nl_if_needed(Buf *o) {
    if (o->len && o->data[o->len - 1] != '\n') buf_putc(o, '\n');
}

static void render_checkbox(Parser *P, Block *item, Buf *o) {
    buf_puts(o, "<input type=\"checkbox\" class=\"task-list-item-checkbox\"");
    if (P->flags & MD_SOURCE_LINES) buf_printf(o, " data-line=\"%d\"", item->line);
    else buf_puts(o, " disabled=\"\"");
    if (item->task == 2) buf_puts(o, " checked=\"\"");
    buf_puts(o, " /> ");
}

static void render_item(Parser *P, Block *b, Buf *o, int tight) {
    buf_puts(o, "<li");
    if (b->task) buf_puts(o, " class=\"task-list-item\"");
    attr_line(P, o, b->line);
    buf_putc(o, '>');
    int first = 1;
    for (Block *c = b->child; c; c = c->next, first = 0) {
        if (c->type == B_PARA) {
            if (!tight) {
                nl_if_needed(o);
                buf_puts(o, "<p");
                attr_line(P, o, c->line);
                buf_putc(o, '>');
            }
            if (first && b->task) render_checkbox(P, b, o);
            render_inline(P, c, o);
            if (!tight) buf_puts(o, "</p>\n");
        } else {
            if (first && b->task) render_checkbox(P, b, o);
            nl_if_needed(o);
            render_block(P, c, o, 0);
        }
    }
    if (!b->child && b->task) render_checkbox(P, b, o);
    buf_puts(o, "</li>\n");
}

static const char *alert_kind(Block *quote, int *skip) {
    static const char *kinds[] = {"note", "tip", "important", "warning", "caution", NULL};
    Block *f = quote->child;
    if (!f || f->type != B_PARA || f->text.len < 4) return NULL;
    const char *t = f->text.data;
    int n = (int)f->text.len;
    if (t[0] != '[' || t[1] != '!') return NULL;
    int k = 2;
    while (k < n && isalpha((unsigned char)t[k])) k++;
    if (k >= n || t[k] != ']') return NULL;
    for (int i = 0; kinds[i]; i++) {
        if (tag_eq(t + 2, k - 2, kinds[i])) {
            int e = k + 1;
            while (e < n && t[e] == ' ') e++;
            if (e < n && t[e] != '\n') return NULL;
            *skip = e < n ? e + 1 : n;
            return kinds[i];
        }
    }
    return NULL;
}

static void render_quote(Parser *P, Block *b, Buf *o) {
    int skip = 0;
    const char *kind = alert_kind(b, &skip);
    if (!kind) {
        buf_puts(o, "<blockquote");
        attr_line(P, o, b->line);
        buf_puts(o, ">\n");
        render_children(P, b, o, 0);
        buf_puts(o, "</blockquote>\n");
        return;
    }
    buf_printf(o, "<div class=\"markdown-alert markdown-alert-%s\"", kind);
    attr_line(P, o, b->line);
    buf_printf(o, ">\n<p class=\"markdown-alert-title\">%c%s</p>\n", toupper((unsigned char)kind[0]), kind + 1);
    Block *f = b->child;
    if ((size_t)skip < f->text.len) {
        buf_puts(o, "<p>");
        inline_render(P, f->text.data + skip, (int)f->text.len - skip, o, 0);
        buf_puts(o, "</p>\n");
    }
    for (Block *c = f->next; c; c = c->next) render_block(P, c, o, 0);
    buf_puts(o, "</div>\n");
}

static void render_table(Parser *P, Block *b, Buf *o) {
    buf_puts(o, "<table");
    attr_line(P, o, b->line);
    buf_puts(o, ">\n<thead>\n");
    for (int r = 0; r < b->nrows; r++) {
        if (r == 1) buf_puts(o, "<tbody>\n");
        buf_puts(o, "<tr");
        attr_line(P, o, b->row_lines[r]);
        buf_puts(o, ">\n");
        for (int c = 0; c < b->ncols; c++) {
            const char *tag = r == 0 ? "th" : "td";
            char al = b->align[c];
            buf_printf(o, "<%s", tag);
            if (al) buf_printf(o, " style=\"text-align: %s\"", al == 'l' ? "left" : al == 'c' ? "center" : "right");
            buf_putc(o, '>');
            const char *cell = b->cells[r * b->ncols + c];
            inline_render(P, cell, (int)strlen(cell), o, 0);
            buf_printf(o, "</%s>\n", tag);
        }
        buf_puts(o, "</tr>\n");
        if (r == 0) buf_puts(o, "</thead>\n");
    }
    if (b->nrows > 1) buf_puts(o, "</tbody>\n");
    buf_puts(o, "</table>\n");
}

static void render_toc(Parser *P, Block *b, Buf *o) {
    buf_puts(o, "<nav class=\"toc\"");
    attr_line(P, o, b->line);
    buf_puts(o, ">\n<ul>\n");
    for (int i = 0; i < P->nheads; i++) {
        MdHeading *h = &P->heads[i];
        buf_printf(o, "<li class=\"toc-h%d\"><a href=\"#", h->level);
        esc_html(o, h->id, (int)strlen(h->id));
        buf_puts(o, "\">");
        esc_html(o, h->text, (int)strlen(h->text));
        buf_puts(o, "</a></li>\n");
    }
    buf_puts(o, "</ul>\n</nav>\n");
}

static void render_block(Parser *P, Block *b, Buf *o, int tight) {
    switch (b->type) {
    case B_DOC:
        render_children(P, b, o, 0);
        break;
    case B_PARA:
        if (tight) {
            render_inline(P, b, o);
        } else {
            buf_puts(o, "<p");
            attr_line(P, o, b->line);
            buf_putc(o, '>');
            render_inline(P, b, o);
            buf_puts(o, "</p>\n");
        }
        break;
    case B_HEADING:
        if (!b->id) { /* headings inside footnotes are not pre-collected */
            Buf h;
            buf_init(&h);
            render_inline(P, b, &h);
            b->html = buf_detach(&h);
            char *plain = strip_tags(b->html, strlen(b->html));
            b->id = make_slug(P, plain);
            free(plain);
        }
        buf_printf(o, "<h%d id=\"", b->level);
        esc_html(o, b->id, (int)strlen(b->id));
        buf_putc(o, '"');
        attr_line(P, o, b->line);
        buf_putc(o, '>');
        if (b->html) buf_puts(o, b->html);
        else render_inline(P, b, o);
        buf_printf(o, "</h%d>\n", b->level);
        break;
    case B_MATH:
        buf_puts(o, "<div class=\"math-display\"");
        attr_line(P, o, b->line);
        buf_putc(o, '>');
        tex_to_mathml(b->text.data ? b->text.data : "", b->text.len, 1, o);
        buf_puts(o, "</div>\n");
        break;
    case B_CODE: {
        if (fence_is_math(b)) { /* ```math, or ```latex / ```tex holding a formula */
            buf_puts(o, "<div class=\"math-display\"");
            attr_line(P, o, b->line);
            buf_putc(o, '>');
            tex_to_mathml(b->text.data ? b->text.data : "", b->text.len, 1, o);
            buf_puts(o, "</div>\n");
            break;
        }
        buf_puts(o, "<pre");
        attr_line(P, o, b->line);
        buf_puts(o, "><code");
        if (b->info && b->info[0]) {
            int k = 0;
            while (b->info[k] && b->info[k] != ' ' && b->info[k] != '{') k++;
            if (k) {
                buf_puts(o, " class=\"language-");
                esc_bs(o, b->info, k);
                buf_putc(o, '"');
            }
        }
        buf_putc(o, '>');
        esc_html(o, b->text.data ? b->text.data : "", (int)b->text.len);
        buf_puts(o, "</code></pre>\n");
        break;
    }
    case B_HTML:
        if (b->text.len) buf_put(o, b->text.data, b->text.len);
        break;
    case B_HR:
        buf_puts(o, "<hr");
        attr_line(P, o, b->line);
        buf_puts(o, " />\n");
        break;
    case B_QUOTE:
        render_quote(P, b, o);
        break;
    case B_LIST: {
        int has_task = 0;
        for (Block *c = b->child; c; c = c->next) has_task |= c->task != 0;
        if (b->ordered) {
            buf_puts(o, "<ol");
            if (b->start != 1) buf_printf(o, " start=\"%d\"", b->start);
        } else {
            buf_puts(o, "<ul");
        }
        if (has_task) buf_puts(o, " class=\"contains-task-list\"");
        attr_line(P, o, b->line);
        buf_puts(o, ">\n");
        for (Block *c = b->child; c; c = c->next) render_item(P, c, o, b->tight);
        buf_puts(o, b->ordered ? "</ol>\n" : "</ul>\n");
        break;
    }
    case B_ITEM:
        render_item(P, b, o, tight);
        break;
    case B_TABLE:
        render_table(P, b, o);
        break;
    case B_TOC:
        render_toc(P, b, o);
        break;
    }
}

static void render_footnotes(Parser *P, Buf *o) {
    if (!P->note_count) return;
    buf_puts(o, "<section class=\"footnotes\">\n<ol>\n");
    for (int num = 1; num <= P->note_count; num++) { /* note_count may grow */
        Note *nt = NULL;
        for (int k = 0; k < P->nnotes; k++)
            if (P->notes[k].num == num) nt = &P->notes[k];
        if (!nt) continue;
        buf_printf(o, "<li id=\"fn-%d\">\n", num);
        Buf body;
        buf_init(&body);
        render_children(P, nt->body, &body, 0);
        char back[96];
        snprintf(back, sizeof back, " <a href=\"#fnref-%d\" class=\"footnote-backref\">&#8617;</a>", num);
        if (body.len >= 5 && !memcmp(body.data + body.len - 5, "</p>\n", 5)) {
            buf_put(o, body.data, body.len - 5);
            buf_puts(o, back);
            buf_puts(o, "</p>\n");
        } else {
            buf_put(o, body.data, body.len);
            buf_puts(o, back + 1);
            buf_putc(o, '\n');
        }
        buf_free(&body);
        buf_puts(o, "</li>\n");
    }
    buf_puts(o, "</ol>\n</section>\n");
}

/* ------------------------------------------------------------------ */
/* entry points                                                       */
/* ------------------------------------------------------------------ */

static void normalize(const char *src, size_t len, Buf *o) {
    size_t i = 0;
    if (len >= 3 && (unsigned char)src[0] == 0xEF && (unsigned char)src[1] == 0xBB &&
        (unsigned char)src[2] == 0xBF)
        i = 3;
    int col = 0, leading = 1;
    buf_reserve(o, len + 16);
    for (; i < len; i++) {
        char c = src[i];
        if (c == '\r' || c == '\n') {
            buf_putc(o, '\n');
            if (c == '\r' && i + 1 < len && src[i + 1] == '\n') i++;
            col = 0;
            leading = 1;
            continue;
        }
        if (c == '\t' && leading) {
            int sp = 4 - col % 4;
            while (sp--) { buf_putc(o, ' '); col++; }
            continue;
        }
        if (c == 0) {
            buf_puts(o, "\xEF\xBF\xBD");
            col++;
            leading = 0;
            continue;
        }
        if (!strchr(" >-*+.)0123456789", c)) leading = 0;
        buf_putc(o, c);
        col++;
    }
}

void md_render(const char *src, size_t len, int flags, MdResult *res) {
    Parser P;
    memset(&P, 0, sizeof P);
    P.flags = flags;

    Buf norm;
    buf_init(&norm);
    normalize(src ? src : "", src ? len : 0, &norm);
    const char *s = buf_cstr(&norm);
    int slen = (int)norm.len;

    int nl = 1;
    for (int k = 0; k < slen; k++)
        if (s[k] == '\n') nl++;
    Line *L = malloc(sizeof(Line) * (size_t)nl);
    int n = 0, st = 0;
    for (int k = 0; k <= slen; k++) {
        if (k == slen || s[k] == '\n') {
            if (k == slen && k == st && n > 0) break;
            L[n] = (Line){s + st, k - st, n};
            n++;
            st = k + 1;
        }
    }

    Block *doc = new_block(B_DOC, 0);
    parse_blocks(&P, L, n, doc);
    P.collecting_headings = 1;
    collect_headings(&P, doc->child);
    P.collecting_headings = 0;

    Buf o;
    buf_init(&o);
    buf_reserve(&o, (size_t)slen + slen / 4);
    render_children(&P, doc, &o, 0);
    render_footnotes(&P, &o);

    res->html = buf_detach(&o);
    res->headings = P.heads;
    res->nheadings = P.nheads;

    free_blocks(doc);
    free(L);
    buf_free(&norm);
    for (int k = 0; k < P.nrefs; k++) {
        free(P.refs[k].label);
        free(P.refs[k].url);
        free(P.refs[k].title);
    }
    free(P.refs);
    for (int k = 0; k < P.nnotes; k++) {
        free(P.notes[k].label);
        free_blocks(P.notes[k].body);
    }
    free(P.notes);
    free(P.slugs);
}

void md_result_free(MdResult *r) {
    free(r->html);
    for (int i = 0; i < r->nheadings; i++) {
        free(r->headings[i].text);
        free(r->headings[i].id);
    }
    free(r->headings);
    memset(r, 0, sizeof *r);
}

char *md_to_html(const char *src, size_t len, int flags) {
    MdResult r;
    md_render(src, len, flags, &r);
    char *h = r.html;
    r.html = NULL;
    md_result_free(&r);
    return h;
}
