/*
 * app.c — MD Editor: a native macOS Markdown editor/reader written in plain C.
 *
 * The Cocoa UI is driven entirely through the Objective-C runtime
 * (objc_msgSend / objc_allocateClassPair); no Objective-C source is involved.
 *
 * Window layout:  [outline | editor (NSTextView) | live preview (WKWebView)]
 *                 [status bar                                            ]
 */
#include "buf.h"
#include "highlight.h"
#include "i18n.h"

#define N_(s) (s) /* marked for translation; T() is applied where it is used */
#include "markdown.h"
#include "page_zoom.h"

#include <CoreGraphics/CoreGraphics.h>
#include <CoreServices/CoreServices.h>
#include <dirent.h>
#include <dispatch/dispatch.h>
#include <limits.h>
#include <sys/stat.h>
#include <ctype.h>
#include <float.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* runtime plumbing                                                   */
/* ------------------------------------------------------------------ */

typedef struct {
    unsigned long location, length;
} NSRange;

#define S(name) sel_registerName(name)
#define C(name) ((id)objc_getClass(name))
#define MSG(RET, ...) ((RET(*)(id, SEL, ##__VA_ARGS__))objc_msgSend)
#if defined(__x86_64__)
#define MSG_STRET(RET, ...) ((RET(*)(id, SEL, ##__VA_ARGS__))objc_msgSend_stret)
#else
#define MSG_STRET MSG
#endif
#define SUPER(RET, ...) ((RET(*)(struct objc_super *, SEL, ##__VA_ARGS__))objc_msgSendSuper)

extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *);
extern id NSApp;
extern void NSBeep(void);
extern id NSRunLoopCommonModes;
extern id NSTemporaryDirectory(void);
extern id NSFontAttributeName, NSForegroundColorAttributeName, NSBackgroundColorAttributeName, NSStrikethroughStyleAttributeName,
    NSUnderlineStyleAttributeName, NSObliquenessAttributeName, NSParagraphStyleAttributeName;
extern id NSViewBoundsDidChangeNotification;
extern id NSPrintJobSavingURL, NSPrintSaveJob;
extern id NSPasteboardTypeString, NSPasteboardTypePNG, NSPasteboardTypeTIFF, NSPasteboardTypeFileURL;
extern id NSPasteboardURLReadingFileURLsOnlyKey;

static id send(id o, const char *sel) { return MSG(id)(o, S(sel)); }
static id send1(id o, const char *sel, id a) { return MSG(id, id)(o, S(sel), a); }
static id send2(id o, const char *sel, id a, id b) { return MSG(id, id, id)(o, S(sel), a, b); }
static void sendL(id o, const char *sel, long v) { MSG(void, long)(o, S(sel), v); }
static void sendB(id o, const char *sel, BOOL v) { MSG(void, BOOL)(o, S(sel), v); }
static void sendD(id o, const char *sel, double v) { MSG(void, double)(o, S(sel), v); }
static void sendR(id o, const char *sel, CGRect r) { MSG(void, CGRect)(o, S(sel), r); }
static long getL(id o, const char *sel) { return MSG(long)(o, S(sel)); }
static BOOL getB(id o, const char *sel) { return MSG(BOOL)(o, S(sel)); }
static double getD(id o, const char *sel) { return MSG(double)(o, S(sel)); }
static CGRect getRect(id o, const char *sel) { return MSG_STRET(CGRect)(o, S(sel)); }
static id alloc_init(const char *cls) { return send(send(C(cls), "alloc"), "init"); }
static void release(id o) { if (o) send(o, "release"); }

static id NSS(const char *s) {
    id r = MSG(id, const char *)(C("NSString"), S("stringWithUTF8String:"), s ? s : "");
    return r ? r : MSG(id, const char *)(C("NSString"), S("stringWithUTF8String:"), "");
}
static const char *UTF8(id s) {
    const char *r = s ? MSG(const char *)(s, S("UTF8String")) : NULL;
    return r ? r : "";
}
static unsigned long slen(id s) { return MSG(unsigned long)(s, S("length")); }
static id substr(id s, NSRange r) { return MSG(id, NSRange)(s, S("substringWithRange:"), r); }
static id concat(id a, id b) { return send1(a, "stringByAppendingString:", b); }
static BOOL str_eq(id a, id b) { return MSG(BOOL, id)(a, S("isEqualToString:"), b); }
static id num_d(double v) { return MSG(id, double)(C("NSNumber"), S("numberWithDouble:"), v); }
static id num_l(long v) { return MSG(id, long)(C("NSNumber"), S("numberWithLong:"), v); }
static id array(id *objs, unsigned long n) {
    return MSG(id, id *, unsigned long)(C("NSArray"), S("arrayWithObjects:count:"), objs, n);
}
static id dict(id *keys, id *vals, unsigned long n) {
    return MSG(id, id *, id *, unsigned long)(C("NSDictionary"), S("dictionaryWithObjects:forKeys:count:"), vals, keys, n);
}
static unsigned long acount(id a) { return a ? MSG(unsigned long)(a, S("count")) : 0; }
static id aget(id a, unsigned long i) { return MSG(id, unsigned long)(a, S("objectAtIndex:"), i); }
static id color(const char *name) { return send(C("NSColor"), name); }
static id with_alpha(id c, double a) { return MSG(id, double)(c, S("colorWithAlphaComponent:"), a); }
static id file_url(id path) { return send1(C("NSURL"), "fileURLWithPath:", path); }
static id defaults(void) { return send(C("NSUserDefaults"), "standardUserDefaults"); }
static id symbol(const char *name, const char *label) {
    return MSG(id, id, id)(C("NSImage"), S("imageWithSystemSymbolName:accessibilityDescription:"), NSS(name), NSS(label));
}

static void add_method(Class c, const char *sel, void *imp, const char *types) {
    class_addMethod(c, S(sel), (IMP)imp, types);
}

/* ------------------------------------------------------------------ */
/* document state                                                     */
/* ------------------------------------------------------------------ */

enum { MODE_EDITOR = 0, MODE_SPLIT = 1, MODE_PREVIEW = 2 };

/* Folder tree: directories and Markdown files of an opened folder. */
typedef struct FNode FNode;
struct FNode {
    char *path, *name; /* NFC-normalised */
    int is_dir;
    FNode **kids;
    int nkids, cap;
    id item; /* NSValue wrapping this node, the NSOutlineView item */
};

typedef struct {
    int active, hover, pressed; /* row indices, -1 = none */
    int first_click; /* track activation clicks until mouseUp */
} RowState;

struct FSpan {
    unsigned long a, b; /* [a, b), markers included */
    int kind;           /* HL_STRONG / HL_EMPH / HL_STRIKE / HL_CODE */
    int marker;         /* length of the marker on each side */
};

/* The marker a span of `kind` opens with, from its actual characters: ** or __
   for bold, * or _ for italic, ~ or ~~ for strikethrough, a run of backticks for
   code; 0 when they don't match (the highlighter also colours ==highlight== as code). */
static int span_marker(const char *s, int len, int kind) {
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

/* Inline formats whose toolbar buttons show a pressed state, in toolbar order. */
static const int FMT_KINDS[4] = {HL_STRONG, HL_EMPH, HL_STRIKE, HL_CODE};
static const char *const FMT_ACTIONS[4] = {"fmtBold:", "fmtItalic:", "fmtStrike:", "fmtCode:"};

typedef struct Doc Doc;
struct Doc {
    id window, ctrl, split, editor_view, tv, web, status, seg;
    id zoom_slider, zoom_percent;
    int zoom_gesture_base;
    double zoom_wheel;
    id sidebar, side_split, files_section, outline_section, files_title; /* left sidebar */
    id table, tree;                                                     /* outline table, file tree */
    id storage; /* not retained by the text view; kept alive for the app's lifetime */
    id path; /* NSString (retained) or nil when untitled */
    id remote; /* NSString URL a document was downloaded from (until it is saved locally), or nil */
    id downloading; /* retained NSURLSessionDataTask, also identifies the current request */
    char *html;
    MdHeading *heads;
    int nheads;
    long words, chars, lines;
    int dirty, loaded, mode, outline;
    RowState head_rs, file_rs; /* outline / file tree row states */
    id folder;                 /* NSString: opened folder, or nil */
    char *path_nfc;            /* NFC form of path, for tree matching */
    FNode *root;
    FSEventStreamRef fsstream;
    unsigned long *ls; /* cached UTF-16 offsets of line starts */
    long nls;
    unsigned long ls_len;
    int ls_valid;
    int from_preview; /* editor is being scrolled to follow the preview */
    int live_resize, relayout_pending; /* window live resize: wrapping is updated at most every 0.1 s */
    double resize_top;
    int resize_bottom;
    double pv_top;          /* source line at the top of the preview (last known) */
    int pv_bottom;          /* preview scrolled to the very end */
    int shown_e, shown_p;   /* panes visible after the last layout */
    int *blines, nblines;   /* sorted source lines that start a preview block */
    int sel_from_preview;   /* editor selection is being set to mirror the preview */
    int sel_pending, pv_sel; /* selection sync queued / preview shows a mirrored selection */
    struct FSpan *fsp;       /* bold / italic / strikethrough / code spans (UTF-16), from the last highlight */
    int nfsp;
    unsigned long fsp_len;   /* text length they were computed for */
    id fmt_btn[4];           /* toolbar toggle buttons, indexed like FMT_KINDS */
    /* find & replace bar */
    id find_bar, find_field, repl_field, find_count, find_opt[3], repl_btns[2];
    int find_shown, find_replace; /* bar visible / replace row visible */
    NSRange *hits;                /* matches in the source */
    id regex_matches;             /* nonempty NSTextCheckingResults in hits order */
    long nhits, hit;              /* count, current (-1 = none) */
    int find_bad;                 /* the regular expression does not compile */
    id activity;                  /* Handoff (iCloud Drive files only), or nil */
    int handoff_pending;          /* a reading-position update is queued */
    int has_goto;                 /* goto_line is to be applied to the preview once it has loaded */
    double goto_line;
    char tmp[1024];
    Doc *next;
};

static Doc *g_docs;
static Ivar g_doc_ivar;
static Class g_tv_super;
/* Text settings: editor, preview body, headings (preview) and code blocks. */
enum { PF_EDITOR, PF_BODY, PF_HEAD, PF_CODE, PF_COUNT };
enum { TEXT_LIGHT, TEXT_DARK, TEXT_APPEARANCES };
static const char *const TEXT_SCHEMES[] = {"light", "dark"};
typedef struct {
    char family[256]; /* "" = default */
    double size;      /* pt; for headings a percentage of the default sizes */
    char color[TEXT_APPEARANCES][8]; /* "#rrggbb", "" = default */
} FontPref;
static const double FP_DEFAULT_SIZE[PF_COUNT] = {14, 16, 100, 14};
static FontPref g_fp[PF_COUNT] = {{.size = 14}, {.size = 16}, {.size = 100}, {.size = 14}};
/* Appearance */
enum { THEME_SYSTEM, THEME_LIGHT, THEME_DARK };
static int g_theme;
static double g_transparency;        /* of the window background, 0 … 0.7 */
static char g_bg_color[8], g_accent[8]; /* "" = default */
static int g_lang_pref = -1;         /* LANG_*, or -1 to follow the system */
static int g_sync = 1;
static int g_page_zoom = PAGE_ZOOM_DEFAULT;
static char *g_css, *g_js;
static id g_recent_menu, g_app_delegate;
static id g_base_attrs, g_kind_attrs[HL_COUNT];
static CGPoint g_cascade;

static Doc *DOC(id self) {
    return self ? *(Doc **)((char *)self + ivar_getOffset(g_doc_ivar)) : NULL;
}
static void set_doc(id self, Doc *d) { *(Doc **)((char *)self + ivar_getOffset(g_doc_ivar)) = d; }

#define DOC_OR_RETURN(...)          \
    Doc *d = DOC(self);             \
    if (!d) return __VA_ARGS__;

static Doc *doc_for_window(id w) {
    for (Doc *d = g_docs; d; d = d->next)
        if (d->window == w) return d;
    return NULL;
}
static Doc *doc_for_tv(id tv) {
    for (Doc *d = g_docs; d; d = d->next)
        if (d->tv == tv) return d;
    return NULL;
}
static Doc *key_doc(void) {
    Doc *d = doc_for_window(send(NSApp, "keyWindow"));
    return d ? d : doc_for_window(send(NSApp, "mainWindow"));
}

static long run_alert(const char *msg, const char *info, const char *b1, const char *b2, const char *b3) {
    id a = alloc_init("NSAlert");
    send1(a, "setMessageText:", NSS(msg));
    if (info) send1(a, "setInformativeText:", NSS(info));
    if (b1) send1(a, "addButtonWithTitle:", NSS(b1));
    if (b2) send1(a, "addButtonWithTitle:", NSS(b2));
    if (b3) {
        id btn = send1(a, "addButtonWithTitle:", NSS(b3));
        send1(btn, "setKeyEquivalent:", NSS("d"));
        sendL(btn, "setKeyEquivalentModifierMask:", 1L << 20);
    }
    long r = getL(a, "runModal");
    release(a);
    return r;
}

static char *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    Buf b;
    buf_init(&b);
    char tmp[65536];
    size_t n;
    while ((n = fread(tmp, 1, sizeof tmp, f)) > 0) buf_put(&b, tmp, n);
    fclose(f);
    if (len) *len = b.len;
    return buf_detach(&b);
}

static int write_file(const char *path, const char *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    int ok = fwrite(data, 1, len, f) == len;
    return fclose(f) == 0 && ok;
}

static char *read_resource(const char *name, const char *ext) {
    id bundle = send(C("NSBundle"), "mainBundle");
    id path = send2(bundle, "pathForResource:ofType:", NSS(name), NSS(ext));
    char *s = path ? read_file(UTF8(path), NULL) : NULL;
    return s ? s : strdup("");
}

/* JavaScript string literal (also valid JSON). */
static void js_str(Buf *b, const char *s) {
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

static void run_js(Doc *d, const char *js) {
    MSG(void, id, void *)(d->web, S("evaluateJavaScript:completionHandler:"), NSS(js), NULL);
}

/* UTF-16 contents of an NSString (caller frees). */
static unsigned short *get_chars(id s, unsigned long *len) {
    *len = slen(s);
    unsigned short *buf = malloc((*len + 1) * sizeof *buf);
    MSG(void, unsigned short *, NSRange)(s, S("getCharacters:range:"), buf, (NSRange){0, *len});
    return buf;
}

static int has_ext(const char *path, const char *const *exts) {
    const char *dot = strrchr(path, '.');
    if (!dot || strchr(dot, '/')) return 0;
    for (int i = 0; exts[i]; i++)
        if (!strcasecmp(dot + 1, exts[i])) return 1;
    return 0;
}
static const char *const MD_EXTS[] = {"md", "markdown", "mdown", "mkd", "mkdn", "mdwn", "mdtext", NULL};
static const char *const IMG_EXTS[] = {"png", "jpg", "jpeg", "gif", "webp", "svg", "bmp", "tif", "tiff", "heic", "avif", "ico", NULL};

static char *relpath(const char *from_dir, const char *to) {
    char *a = strdup(from_dir), *b = strdup(to);
    char *A[256], *B[256], *save;
    int na = 0, nb = 0;
    for (char *t = strtok_r(a, "/", &save); t && na < 256; t = strtok_r(NULL, "/", &save)) A[na++] = t;
    for (char *t = strtok_r(b, "/", &save); t && nb < 256; t = strtok_r(NULL, "/", &save)) B[nb++] = t;
    int k = 0;
    while (k < na && k < nb - 1 && !strcmp(A[k], B[k])) k++;
    char *res;
    if (k < 2 || na - k > 4) {
        res = strdup(to);
    } else {
        Buf r;
        buf_init(&r);
        for (int i = k; i < na; i++) buf_puts(&r, "../");
        for (int i = k; i < nb; i++) {
            buf_puts(&r, B[i]);
            if (i < nb - 1) buf_putc(&r, '/');
        }
        res = buf_detach(&r);
    }
    free(a);
    free(b);
    return res;
}

/* Markdown link destination for a file, relative to the document if saved. */
static void put_dest(Buf *o, Doc *d, const char *path) {
    char *rel = NULL;
    if (d->path) {
        id dir = send(d->path, "stringByDeletingLastPathComponent");
        rel = relpath(UTF8(dir), path);
    } else {
        rel = strdup(path);
    }
    if (strpbrk(rel, " ()<>")) {
        buf_putc(o, '<');
        buf_puts(o, rel);
        buf_putc(o, '>');
    } else {
        buf_puts(o, rel);
    }
    free(rel);
}

/* ------------------------------------------------------------------ */
/* preferences & editor styling                                       */
/* ------------------------------------------------------------------ */

static id mono_font(double size, double weight) {
    return MSG(id, double, double)(C("NSFont"), S("monospacedSystemFontOfSize:weight:"), size, weight);
}

/* "#rrggbb" ↔ NSColor (sRGB). */
static id hex_color(const char *hex) {
    unsigned r, g, b;
    if (!hex || hex[0] != '#' || sscanf(hex + 1, "%2x%2x%2x", &r, &g, &b) != 3) return nil;
    return MSG(id, double, double, double, double)(C("NSColor"), S("colorWithSRGBRed:green:blue:alpha:"), r / 255.0, g / 255.0, b / 255.0, 1.0);
}

static void color_hex(id c, char out[8]) {
    id rgb = send1(c, "colorUsingColorSpace:", send(C("NSColorSpace"), "sRGBColorSpace"));
    out[0] = 0;
    if (!rgb) return;
    int v[3];
    const char *comp[3] = {"redComponent", "greenComponent", "blueComponent"};
    for (int i = 0; i < 3; i++) {
        double x = getD(rgb, comp[i]);
        v[i] = (int)(x < 0 ? 0 : x > 1 ? 255 : x * 255 + 0.5);
    }
    snprintf(out, 8, "#%02x%02x%02x", v[0], v[1], v[2]);
}

/* A user color, or the named system color when it is unset. */
static id pref_color(const char *hex, const char *system_name) {
    id c = hex_color(hex);
    return c ? c : color(system_name);
}

static id accent_color(void) { return pref_color(g_accent, "controlAccentColor"); }

static id appearance_for_text(int scheme) {
    return send1(C("NSAppearance"), "appearanceNamed:",
                 NSS(scheme == TEXT_DARK ? "NSAppearanceNameDarkAqua" : "NSAppearanceNameAqua"));
}

static id resolve_color(id c, id appearance) {
    __block id rgb = nil;
    MSG(void, void (^)(void))(appearance, S("performAsCurrentDrawingAppearance:"), ^{
        rgb = send1(c, "colorUsingColorSpace:", send(C("NSColorSpace"), "sRGBColorSpace"));
    });
    return rgb ? rgb : c;
}

static id text_color(int kind, const char *system_name) {
    struct { char colors[TEXT_APPEARANCES][8], fallback[8]; } values = {0};
    memcpy(values.colors, g_fp[kind].color, sizeof values.colors);
    if (kind == PF_HEAD) memcpy(values.fallback, g_accent, sizeof values.fallback);
    if (!values.colors[TEXT_LIGHT][0] && !values.colors[TEXT_DARK][0])
        return pref_color(values.fallback, system_name);
    return MSG(id, id, id (^)(id))(C("NSColor"), S("colorWithName:dynamicProvider:"), nil, ^id(id appearance) {
        id names[] = {NSS("NSAppearanceNameAqua"), NSS("NSAppearanceNameDarkAqua")};
        id match = send1(appearance, "bestMatchFromAppearancesWithNames:", array(names, 2));
        id custom = hex_color(values.colors[str_eq(match, names[1]) ? TEXT_DARK : TEXT_LIGHT]);
        return custom ? custom : resolve_color(pref_color(values.fallback, system_name), appearance);
    });
}

/* A font of `family` ("" = the system monospaced font), regular or bold. */
static id family_font(const char *family, double size, int bold) {
    if (family[0]) {
        id fm = send(C("NSFontManager"), "sharedFontManager");
        for (int b = bold; b >= 0; b--) {
            id f = MSG(id, id, unsigned long, long, double)(fm, S("fontWithFamily:traits:weight:size:"), NSS(family),
                                                            b ? 2 /* NSBoldFontMask */ : 0, b ? 9 : 5, size);
            if (f) return f;
        }
    }
    return mono_font(size, bold ? 0.4 : 0.0);
}

static id editor_font(void) { return family_font(g_fp[PF_EDITOR].family, g_fp[PF_EDITOR].size, 0); }

static void build_attrs(void) {
    release(g_base_attrs);
    for (int i = 0; i < HL_COUNT; i++) release(g_kind_attrs[i]);

    double fs = g_fp[PF_EDITOR].size;
    id font = family_font(g_fp[PF_EDITOR].family, fs, 0), bold = family_font(g_fp[PF_EDITOR].family, fs, 1);
    id ps = alloc_init("NSMutableParagraphStyle");
    sendD(ps, "setLineSpacing:", fs * 0.3);

    id bk[] = {NSFontAttributeName, NSForegroundColorAttributeName, NSParagraphStyleAttributeName};
    id bv[] = {font, text_color(PF_EDITOR, "textColor"), ps};
    g_base_attrs = send(dict(bk, bv, 3), "retain");
    release(ps);

    id F = NSFontAttributeName, FG = NSForegroundColorAttributeName;
#define KIND(k, n, ...)                                                                                      \
    do {                                                                                                    \
        id kv_[] = {__VA_ARGS__};                                                                           \
        id keys_[n], vals_[n];                                                                              \
        for (int i_ = 0; i_ < n; i_++) { keys_[i_] = kv_[2 * i_]; vals_[i_] = kv_[2 * i_ + 1]; }            \
        g_kind_attrs[k] = send(dict(keys_, vals_, n), "retain");                                            \
    } while (0)
    id link = pref_color(g_accent, "systemBlueColor");
    KIND(HL_HEADING, 2, F, bold, FG, text_color(PF_HEAD, "systemBlueColor"));
    KIND(HL_STRONG, 1, F, bold);
    KIND(HL_EMPH, 1, NSObliquenessAttributeName, num_d(0.18));
    KIND(HL_STRIKE, 2, NSStrikethroughStyleAttributeName, num_l(1), FG, color("secondaryLabelColor"));
    KIND(HL_CODE, 1, FG, text_color(PF_CODE, "systemPinkColor"));
    KIND(HL_CODEBLOCK, 2, F, family_font(g_fp[PF_CODE].family, g_fp[PF_CODE].size, 0), FG, text_color(PF_CODE, "systemTealColor"));
    KIND(HL_LINK, 1, FG, link);
    KIND(HL_URL, 2, FG, color("secondaryLabelColor"), NSUnderlineStyleAttributeName, num_l(1));
    KIND(HL_QUOTE, 1, FG, color("secondaryLabelColor"));
    KIND(HL_LIST, 2, F, bold, FG, color("systemOrangeColor"));
    KIND(HL_HR, 1, FG, color("tertiaryLabelColor"));
    KIND(HL_HTML, 1, FG, color("systemPurpleColor"));
    KIND(HL_TABLE, 1, FG, color("tertiaryLabelColor"));
    KIND(HL_MATH, 1, FG, color("systemIndigoColor"));
    KIND(HL_MARKER, 1, FG, color("tertiaryLabelColor"));
#undef KIND
}

static void update_format_state(Doc *d);

static void highlight_doc(Doc *d) {
    if (getB(d->tv, "hasMarkedText")) return; /* never restyle an IME composition */
    id ts = send(d->tv, "textStorage");
    id str = send(ts, "string");
    const char *u = UTF8(str);
    int blen = (int)strlen(u);
    unsigned long ulen = slen(str);

    int *map = malloc(sizeof(int) * (size_t)(blen + 1));
    int k = 0;
    for (int i = 0; i < blen;) {
        unsigned char c = (unsigned char)u[i];
        int L = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        for (int j = 0; j < L && i + j < blen; j++) map[i + j] = k;
        k += L == 4 ? 2 : 1;
        i += L;
    }
    map[blen] = k;

    HlSpan *sp;
    int n = hl_scan(u, blen, &sp);
    d->nfsp = 0;
    d->fsp = realloc(d->fsp, sizeof *d->fsp * (size_t)(n + 1));
    for (int i = 0; i < n; i++) {
        if (sp[i].kind != HL_STRONG && sp[i].kind != HL_EMPH && sp[i].kind != HL_STRIKE && sp[i].kind != HL_CODE) continue;
        int m = span_marker(u + sp[i].start, sp[i].len, sp[i].kind); /* markers are ASCII: bytes = UTF-16 units */
        if (m && 2 * m <= sp[i].len)
            d->fsp[d->nfsp++] = (struct FSpan){(unsigned long)map[sp[i].start], (unsigned long)map[sp[i].start + sp[i].len], sp[i].kind, m};
    }
    d->fsp_len = ulen;
    send(ts, "beginEditing");
    MSG(void, id, NSRange)(ts, S("setAttributes:range:"), g_base_attrs, (NSRange){0, ulen});
    for (int i = 0; i < n; i++) {
        unsigned long a = (unsigned long)map[sp[i].start];
        unsigned long b = (unsigned long)map[sp[i].start + sp[i].len];
        if (b > ulen) b = ulen;
        if (a >= b) continue;
        MSG(void, id, NSRange)(ts, S("addAttributes:range:"), g_kind_attrs[sp[i].kind], (NSRange){a, b - a});
    }
    send(ts, "endEditing");
    free(sp);
    free(map);
    MSG(void, id)(d->tv, S("setTypingAttributes:"), g_base_attrs);
    update_format_state(d);
}

/* ------------------------------------------------------------------ */
/* preview                                                            */
/* ------------------------------------------------------------------ */

static const char *base_href(Doc *d, Buf *tmp) {
    if (!d->path && d->remote) { /* relative images and links resolve on the web */
        id dir = send(send1(C("NSURL"), "URLWithString:", d->remote), "URLByDeletingLastPathComponent");
        if (dir) {
            buf_puts(tmp, UTF8(send(dir, "absoluteString")));
            return buf_cstr(tmp);
        }
    }
    id path = d->path ? send(d->path, "stringByDeletingLastPathComponent") : NSS(getenv("HOME") ? getenv("HOME") : "/");
    id url = MSG(id, id, BOOL)(C("NSURL"), S("fileURLWithPath:isDirectory:"), path, YES);
    buf_puts(tmp, UTF8(send(url, "absoluteString")));
    return buf_cstr(tmp);
}

/* The preview's font settings, as CSS custom properties used by preview.css. */
static void css_family(Buf *b, const char *fam) {
    if (!fam[0]) return;
    buf_putc(b, '"');
    for (const char *p = fam; *p; p++)
        if (*p != '"' && *p != '\\' && *p != '<' && *p != '>' && *p != ';' && *p != '}') buf_putc(b, *p);
    buf_puts(b, "\", ");
}

#define BODY_STACK "-apple-system, BlinkMacSystemFont, \"PingFang SC\", \"Hiragino Sans GB\", \"Helvetica Neue\", sans-serif"

/* The preview's text and appearance settings, as CSS custom properties used by
   preview.css. Exports are never see-through. */
static void style_css(Buf *b, int for_export) {
    buf_puts(b, ":root{--body-font:");
    css_family(b, g_fp[PF_BODY].family);
    buf_puts(b, BODY_STACK ";--heading-font:");
    css_family(b, g_fp[PF_HEAD].family);
    css_family(b, g_fp[PF_BODY].family);
    buf_puts(b, BODY_STACK ";--code-font:");
    css_family(b, g_fp[PF_CODE].family);
    buf_printf(b, "\"SF Mono\", ui-monospace, Menlo, Consolas, monospace;--body-size:%gpx;--code-size:%gpx;--heading-scale:%g;",
               g_fp[PF_BODY].size, g_fp[PF_CODE].size, g_fp[PF_HEAD].size / 100.0);
    if (g_accent[0]) buf_printf(b, "--link:%s;", g_accent);
    unsigned r, g, bl;
    if (g_bg_color[0] && sscanf(g_bg_color + 1, "%2x%2x%2x", &r, &g, &bl) == 3)
        buf_printf(b, "--bg:%s;--bg-rgb:%u, %u, %u;", g_bg_color, r, g, bl);
    buf_printf(b, "--bg-alpha:%g}", for_export ? 1.0 : 1.0 - g_transparency);
    static const char *const props[PF_COUNT] = {NULL, "--fg", "--heading", "--code-fg"};
    for (int a = 0; a < TEXT_APPEARANCES; a++) {
        buf_printf(b, "@media(prefers-color-scheme:%s){:root{", TEXT_SCHEMES[a]);
        for (int k = PF_BODY; k < PF_COUNT; k++)
            if (g_fp[k].color[a][0]) buf_printf(b, "%s:%s;", props[k], g_fp[k].color[a]);
        buf_puts(b, "}}");
    }
}

static void load_preview_shell(Doc *d) {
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
    write_file(d->tmp, h.data, h.len);
    buf_free(&h);
    buf_free(&base);
    d->loaded = 0;
    id url = file_url(NSS(d->tmp));
    id root = MSG(id, id, BOOL)(C("NSURL"), S("fileURLWithPath:isDirectory:"), NSS("/"), YES);
    send2(d->web, "loadFileURL:allowingReadAccessToURL:", url, root);
}

static void sync_preview(Doc *d);
static void follow_editor(Doc *d);

static void find_push_preview(Doc *d);

static void push_preview(Doc *d) {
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
    if (g_sync && d->mode == MODE_SPLIT) sync_preview(d);
}

static void fmt_num(char *out, size_t n, long v) {
    char tmp[32];
    snprintf(tmp, sizeof tmp, "%ld", v);
    int len = (int)strlen(tmp), o = 0;
    for (int i = 0; i < len && o + 2 < (int)n; i++) {
        if (i && (len - i) % 3 == 0) out[o++] = ',';
        out[o++] = tmp[i];
    }
    out[o] = 0;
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
        int cjk = (cp >= 0x3040 && cp <= 0x30FF) || (cp >= 0x3400 && cp <= 0x4DBF) ||
                  (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xAC00 && cp <= 0xD7AF);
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

static void update_status(Doc *d) {
    id s = send(d->tv, "string");
    NSRange r = MSG(NSRange)(d->tv, S("selectedRange"));
    unsigned long n;
    unsigned short *c = get_chars(s, &n);
    long line = 1, col = 1;
    for (unsigned long i = 0; i < r.location && i < n; i++) {
        if (c[i] == '\n') { line++; col = 1; }
        else col++;
    }
    free(c);
    char w[32], ch[32], buf[256];
    fmt_num(w, sizeof w, d->words);
    fmt_num(ch, sizeof ch, d->chars);
    int o = snprintf(buf, sizeof buf, T("第 %ld 行，第 %ld 列      字数 %s      字符 %s      共 %ld 行"), line, col, w, ch, d->lines);
    if (r.length) snprintf(buf + o, sizeof buf - (size_t)o, T("      已选 %lu 个字符"), r.length);
    send1(d->status, "setStringValue:", NSS(buf));
}

static int cmp_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

/* Source lines that start a preview block: the data-line values in the HTML. */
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

static void anchor_outline(Doc *d);

static void render_doc(Doc *d) {
    const char *u = UTF8(send(d->tv, "string"));
    MdResult r;
    md_render(u, strlen(u), MD_SOURCE_LINES, &r);
    for (int i = 0; i < d->nheads; i++) {
        free(d->heads[i].text);
        free(d->heads[i].id);
    }
    free(d->heads);
    free(d->html);
    d->html = r.html;
    collect_block_lines(d);
    int old_count = d->nheads;
    d->heads = r.headings;
    d->nheads = r.nheadings;
    send(d->table, "reloadData");
    if (d->head_rs.active >= d->nheads) d->head_rs.active = -1;
    if (d->head_rs.hover >= d->nheads) d->head_rs.hover = -1;
    follow_editor(d);
    if (d->nheads != old_count) anchor_outline(d);
    count_text(d, u);
    update_status(d);
    push_preview(d);
}

/* Cached line starts (UTF-16 offsets), rebuilt lazily after edits, so scroll
   handling never copies the whole text. */
static void ensure_lines(Doc *d) {
    if (d->ls_valid) return;
    unsigned long n;
    unsigned short *c = get_chars(send(d->tv, "string"), &n);
    long cnt = 1;
    for (unsigned long i = 0; i < n; i++) cnt += c[i] == '\n';
    d->ls = realloc(d->ls, sizeof *d->ls * (size_t)cnt);
    d->nls = 0;
    d->ls[d->nls++] = 0;
    for (unsigned long i = 0; i < n; i++)
        if (c[i] == '\n') d->ls[d->nls++] = i + 1;
    d->ls_len = n;
    d->ls_valid = 1;
    free(c);
}

static long line_of_char(Doc *d, unsigned long ci) {
    ensure_lines(d);
    long lo = 0, hi = d->nls - 1;
    while (lo < hi) {
        long mid = (lo + hi + 1) / 2;
        if (d->ls[mid] <= ci) lo = mid;
        else hi = mid - 1;
    }
    return lo;
}

static unsigned long doc_line_start(Doc *d, long line) {
    ensure_lines(d);
    if (line < 0) line = 0;
    if (line >= d->nls) line = d->nls - 1;
    return d->ls[line];
}

static unsigned long doc_line_end(Doc *d, long line) { /* excluding the newline */
    ensure_lines(d);
    return line + 1 < d->nls ? d->ls[line + 1] - 1 : d->ls_len;
}

/* Rectangle of a whole source line (wrapped lines included), in container coordinates. */
static CGRect line_rect(Doc *d, long line) {
    id lm = send(d->tv, "layoutManager"), tc = send(d->tv, "textContainer");
    unsigned long a = doc_line_start(d, line), b = doc_line_end(d, line);
    NSRange gr = MSG(NSRange, NSRange, void *)(lm, S("glyphRangeForCharacterRange:actualCharacterRange:"),
                                               (NSRange){a, b - a}, NULL);
    if (gr.length == 0) { /* empty line: use the line fragment at its position */
        unsigned long gi = gr.location;
        unsigned long ng = MSG(unsigned long)(lm, S("numberOfGlyphs"));
        if (ng == 0) return (CGRect){{0, 0}, {0, 0}};
        if (gi >= ng) return MSG_STRET(CGRect)(lm, S("extraLineFragmentRect"));
        return MSG_STRET(CGRect, unsigned long, void *)(lm, S("lineFragmentRectForGlyphAtIndex:effectiveRange:"), gi, NULL);
    }
    return MSG_STRET(CGRect, NSRange, id)(lm, S("boundingRectForGlyphRange:inTextContainer:"), gr, tc);
}

/* Source line shown `offset` px below the top of the editor viewport, plus the
   fraction of that (possibly wrapped) line above the point. */
static long editor_top_line(Doc *d, double offset, double *frac, long *total, int *at_bottom) {
    id tv = d->tv, lm = send(tv, "layoutManager"), tc = send(tv, "textContainer");
    CGRect vis = getRect(tv, "visibleRect");
    CGRect bounds = getRect(tv, "bounds");
    *at_bottom = vis.origin.y > 1 && vis.origin.y + vis.size.height >= bounds.size.height - 2;
    CGPoint org = MSG(CGPoint)(tv, S("textContainerOrigin"));
    CGPoint p = {0, vis.origin.y + offset - org.y};
    if (p.y < 0) p.y = 0;
    unsigned long gi = MSG(unsigned long, CGPoint, id)(lm, S("glyphIndexForPoint:inTextContainer:"), p, tc);
    unsigned long ci = MSG(unsigned long, unsigned long)(lm, S("characterIndexForGlyphAtIndex:"), gi);
    long line = line_of_char(d, ci);
    *total = d->nls;
    *frac = 0;
    CGRect lr = line_rect(d, line);
    if (lr.size.height > 0) *frac = (p.y - lr.origin.y) / lr.size.height;
    if (*frac < 0) *frac = 0;
    if (*frac > 1) *frac = 1;
    return line;
}

static CGRect scroll_target_rect(Doc *d, long line) {
    id tv = d->tv;
    if (d->live_resize) return line_rect(d, line);
    unsigned long loc = doc_line_start(d, line);
    id lm = send(tv, "layoutManager");
    MSG(void, NSRange)(lm, S("ensureLayoutForCharacterRange:"), (NSRange){0, loc + 1 <= slen(send(tv, "string")) ? loc + 1 : loc});
    CGRect r = line_rect(d, line);
    /* Non-contiguous layout can leave the document height at the end
       of the heading. Lay out the viewport too, before AppKit clamps y. */
    CGRect page = getRect(tv, "visibleRect");
    page.origin.y = r.origin.y;
    MSG(void, CGRect, id)(lm, S("ensureLayoutForBoundingRect:inTextContainer:"), page, send(tv, "textContainer"));
    return line_rect(d, line);
}

/* Scroll the editor so that fractional source line `fline` is at the top
   (preview → editor sync). */
static void scroll_editor_to(Doc *d, double fline, int bottom) {
    id tv = d->tv;
    CGRect vis = getRect(tv, "visibleRect"), bounds = getRect(tv, "bounds");
    double y;
    if (bottom) {
        y = bounds.size.height - vis.size.height;
    } else {
        ensure_lines(d);
        long line = (long)fline;
        if (line < 0) line = 0;
        if (line >= d->nls) line = d->nls - 1;
        double frac = fline - (double)line;
        if (frac < 0) frac = 0;
        CGRect r = scroll_target_rect(d, line);
        CGPoint org = MSG(CGPoint)(tv, S("textContainerOrigin"));
        y = r.origin.y + frac * r.size.height + org.y;
    }
    if (y < 0) y = 0;
    if (y - vis.origin.y < 0.5 && vis.origin.y - y < 0.5) return;
    d->from_preview = 1;
    MSG(void, CGPoint)(tv, S("scrollPoint:"), (CGPoint){vis.origin.x, y});
    d->from_preview = 0;
}

/* Scroll the preview so fractional source line `fline` is at its top. */
static void preview_to(Doc *d, double fline, int bottom) {
    d->pv_top = fline;
    d->pv_bottom = bottom;
    if (bottom) {
        run_js(d, "mdScrollToBottom()");
        return;
    }
    ensure_lines(d);
    char js[96];
    snprintf(js, sizeof js, "mdScrollToLine(%.3f,%ld)", fline, d->nls);
    run_js(d, js);
}

/* Scroll the preview so it shows what is at the top of the editor. */
static void sync_preview(Doc *d) {
    double frac;
    long total;
    int bottom;
    long line = editor_top_line(d, 0, &frac, &total, &bottom);
    preview_to(d, (double)line + frac, bottom);
}

/* ---- outline: current-section tracking ---- */

static void anchor_outline(Doc *d) {
    int row = d->head_rs.active;
    if (!d->outline || row < 0 || row >= d->nheads) return;
    id table = d->table, scroll = send(table, "enclosingScrollView");
    CGRect viewport = getRect(scroll, "documentVisibleRect");
    if (viewport.size.height <= 0) return;
    CGRect target = MSG_STRET(CGRect, long)(table, S("rectOfRow:"), row);
    double y = CGRectGetMidY(target) - viewport.size.height * 0.618;
    CGRect bounds = getRect(table, "bounds");
    double upper = CGRectGetMaxY(bounds) - viewport.size.height;
    if (y > upper) y = upper;
    if (y < bounds.origin.y) y = bounds.origin.y;
    MSG(void, CGPoint)(table, S("scrollPoint:"), (CGPoint){viewport.origin.x, y});
}

static void ctrl_outlineResized(id self, SEL _cmd, id note) {
    DOC_OR_RETURN();
    anchor_outline(d);
}

static void set_active_heading(Doc *d, int idx) {
    if (idx >= d->nheads) idx = d->nheads - 1;
    if (idx == d->head_rs.active) return;
    d->head_rs.active = idx;
    sendB(d->table, "setNeedsDisplay:", YES);
    anchor_outline(d);
}

static int heading_for_line(Doc *d, long line, int bottom) {
    if (bottom && d->nheads) return d->nheads - 1;
    int idx = -1;
    for (int i = 0; i < d->nheads && d->heads[i].line <= line; i++) idx = i;
    return idx;
}

/* Highlight the section at the top of the editor (a little below the edge,
   so a heading scrolled exactly to the top counts as current). */
static void follow_editor(Doc *d) {
    if (d->mode == MODE_PREVIEW) return;
    double frac;
    long total;
    int bottom;
    long line = editor_top_line(d, 24, &frac, &total, &bottom);
    set_active_heading(d, heading_for_line(d, line, bottom));
}

static void go_to_line(Doc *d, long line) {
    id tv = d->tv;
    unsigned long loc = doc_line_start(d, line);
    MSG(void, NSRange)(tv, S("setSelectedRange:"), (NSRange){loc, 0});
    if (d->mode != MODE_PREVIEW) {
        CGRect r = scroll_target_rect(d, line);
        CGPoint org = MSG(CGPoint)(tv, S("textContainerOrigin"));
        MSG(void, CGPoint)(tv, S("scrollPoint:"), (CGPoint){0, r.origin.y + org.y - 8 > 0 ? r.origin.y + org.y - 8 : 0});
        send1(d->window, "makeFirstResponder:", tv);
    }
    if (d->loaded) preview_to(d, (double)line, 0);
    set_active_heading(d, heading_for_line(d, line, 0));
}

/* ------------------------------------------------------------------ */
/* layout, titles, recent files                                       */
/* ------------------------------------------------------------------ */

/* Only the visible panes live inside a split view: NSSplitView draws a divider
   after every subview, so hidden panes would leave stray divider lines behind. */
static void set_split_views(id split, id *want, int n) {
    id cur = send(send(split, "subviews"), "copy");
    int same = (int)acount(cur) == n;
    for (int i = 0; same && i < n; i++) same = aget(cur, (unsigned long)i) == want[i];
    if (!same) {
        for (unsigned long i = 0; i < acount(cur); i++) send(aget(cur, i), "removeFromSuperview");
        for (int i = 0; i < n; i++) send1(split, "addSubview:", want[i]);
    }
    release(cur);
}

/* Sidebar: [explorer (when a folder is open) / outline], stacked vertically. */
static void apply_sidebar(Doc *d) {
    id want[2];
    int n = 0;
    if (d->folder) want[n++] = d->files_section;
    want[n++] = d->outline_section;
    set_split_views(d->side_split, want, n);
    CGRect b = getRect(d->side_split, "bounds");
    double W = b.size.width, H = b.size.height, dv = getD(d->side_split, "dividerThickness");
    if (n == 2) {
        double h1 = (double)(long)((H - dv) * 0.62);
        sendR(d->files_section, "setFrame:", (CGRect){{0, 0}, {W, h1}});
        sendR(d->outline_section, "setFrame:", (CGRect){{0, h1 + dv}, {W, H - h1 - dv}});
        send1(d->files_title, "setStringValue:", send(d->folder, "lastPathComponent"));
        send1(d->files_title, "setToolTip:", send(d->folder, "stringByAbbreviatingWithTildeInPath"));
    } else {
        sendR(d->outline_section, "setFrame:", (CGRect){{0, 0}, {W, H}});
    }
    sendB(d->side_split, "setNeedsDisplay:", YES);
}

static void push_selection(Doc *d);

static void apply_layout(Doc *d) {
    int s = d->outline, e = d->mode != MODE_PREVIEW, p = d->mode != MODE_EDITOR;
    /* Where the panes are now: a pane that stays keeps its own position (it
       re-wraps at the new width, which would otherwise shift it), and a pane
       that appears takes the position of the one that was showing. */
    int had_e = d->shown_e, had_p = d->shown_p;
    double etop = d->pv_top;
    int ebottom = d->pv_bottom;
    if (had_e) {
        double frac;
        long total;
        etop = (double)editor_top_line(d, 0, &frac, &total, &ebottom) + frac;
    }
    double ptop = had_p ? d->pv_top : etop;
    int pbottom = had_p ? d->pv_bottom : ebottom;
    if (!had_e) etop = ptop, ebottom = pbottom;
    id want[3];
    int n = 0;
    if (s) want[n++] = d->sidebar;
    if (e) want[n++] = d->editor_view;
    if (p) want[n++] = d->web;

    set_split_views(d->split, want, n);
    if (e) sendB(d->tv, "setNeedsDisplay:", YES); /* text may have changed while detached */

    CGRect b = getRect(d->split, "bounds");
    double W = b.size.width, H = b.size.height, dv = getD(d->split, "dividerThickness");
    double avail = W - dv * (n - 1);
    double sw = s ? 240 : 0, rest = avail - sw;
    double ew = e && p ? (rest / 2) : e ? rest : 0, pw = rest - ew;
    double x = 0;
    if (s) { sendR(d->sidebar, "setFrame:", (CGRect){{x, 0}, {sw, H}}); x += sw + dv; }
    if (e) { sendR(d->editor_view, "setFrame:", (CGRect){{x, 0}, {ew, H}}); x += ew + dv; }
    if (p) sendR(d->web, "setFrame:", (CGRect){{x, 0}, {pw, H}});
    /* keep the outline's width when the window is resized */
    for (int i = 0; i < n; i++)
        MSG(void, float, long)(d->split, S("setHoldingPriority:forSubviewAtIndex:"), (s && i == 0) ? 260.0f : 250.0f, i);
    sendB(d->split, "setNeedsDisplay:", YES);
    if (d->seg) sendL(d->seg, "setSelectedSegment:", d->mode);
    send1(d->window, "makeFirstResponder:", e ? d->tv : d->web);
    send(d->split, "layoutSubtreeIfNeeded");
    if (had_e || had_p) {
        if (e) scroll_editor_to(d, etop, ebottom);
        if (p && d->loaded) preview_to(d, ptop, pbottom);
    }
    d->shown_e = e;
    d->shown_p = p;
    if (p) push_selection(d);
    if (e) follow_editor(d);
    else if (d->loaded) run_js(d, "mdReportScroll()");
    if (s) anchor_outline(d);
}

/* The file name of a downloaded document ("README.md"), or its host. */
static id remote_name(Doc *d) {
    id url = send1(C("NSURL"), "URLWithString:", d->remote);
    id name = url ? send(url, "lastPathComponent") : nil;
    if (!name || !slen(name) || str_eq(name, NSS("/"))) name = url ? send(url, "host") : nil;
    return name ? name : NSS(T("未命名"));
}

/* The name shown for a document: its file name, the downloaded file's name, or 未命名. */
static const char *doc_name(Doc *d) {
    return d->path ? UTF8(send(d->path, "lastPathComponent")) : d->remote ? UTF8(remote_name(d)) : T("未命名");
}

static void update_title(Doc *d) {
    id w = d->window;
    if (!d->path && d->remote) {
        send1(w, "setTitle:", remote_name(d));
        send1(w, "setRepresentedFilename:", NSS(""));
        send1(w, "setSubtitle:", d->remote);
    } else if (d->path) {
        send1(w, "setTitle:", send(d->path, "lastPathComponent"));
        send1(w, "setRepresentedFilename:", d->path);
        send1(w, "setSubtitle:", send(send(d->path, "stringByDeletingLastPathComponent"), "stringByAbbreviatingWithTildeInPath"));
    } else if (d->folder) {
        send1(w, "setTitle:", send(d->folder, "lastPathComponent"));
        send1(w, "setSubtitle:", send(d->folder, "stringByAbbreviatingWithTildeInPath"));
    } else {
        send1(w, "setTitle:", NSS(T("未命名")));
        send1(w, "setSubtitle:", NSS(""));
    }
    sendB(w, "setDocumentEdited:", d->dirty);
}

static void rebuild_recent_menu(void) {
    if (!g_recent_menu) return;
    send(g_recent_menu, "removeAllItems");
    id list = send1(defaults(), "arrayForKey:", NSS("RecentFiles"));
    unsigned long n = acount(list);
    for (unsigned long i = 0; i < n; i++) {
        id path = aget(list, i);
        id item = MSG(id, id, SEL, id)(send(C("NSMenuItem"), "alloc"), S("initWithTitle:action:keyEquivalent:"),
                                       send(path, "lastPathComponent"), S("openRecent:"), NSS(""));
        send1(item, "setRepresentedObject:", path);
        send1(item, "setToolTip:", send(path, "stringByAbbreviatingWithTildeInPath"));
        send1(item, "setTarget:", g_app_delegate);
        id icon = send(send1(send(C("NSWorkspace"), "sharedWorkspace"), "iconForFile:", path), "copy");
        MSG(void, CGSize)(icon, S("setSize:"), (CGSize){16, 16});
        send1(item, "setImage:", icon);
        release(icon);
        send1(g_recent_menu, "addItem:", item);
        release(item);
    }
    if (n) send1(g_recent_menu, "addItem:", send(C("NSMenuItem"), "separatorItem"));
    id clear = MSG(id, id, SEL, id)(send(C("NSMenuItem"), "alloc"), S("initWithTitle:action:keyEquivalent:"),
                                    NSS(T("清除菜单")), n ? S("clearRecent:") : (SEL)0, NSS(""));
    send1(clear, "setTarget:", g_app_delegate);
    send1(g_recent_menu, "addItem:", clear);
    release(clear);
}

static void recent_add(id path) {
    id list = send(send1(defaults(), "arrayForKey:", NSS("RecentFiles")), "mutableCopy");
    if (!list) list = alloc_init("NSMutableArray");
    send1(list, "removeObject:", path);
    MSG(void, id, unsigned long)(list, S("insertObject:atIndex:"), path, 0);
    while (acount(list) > 12) send(list, "removeLastObject");
    send2(defaults(), "setObject:forKey:", list, NSS("RecentFiles"));
    release(list);
    rebuild_recent_menu();
}

/* ------------------------------------------------------------------ */
/* editing helpers                                                    */
/* ------------------------------------------------------------------ */

static NSRange sel_range(Doc *d) { return MSG(NSRange)(d->tv, S("selectedRange")); }
static id text_of(Doc *d) { return send(d->tv, "string"); }

static void set_sel(Doc *d, NSRange r) {
    MSG(void, NSRange)(d->tv, S("setSelectedRange:"), r);
    MSG(void, NSRange)(d->tv, S("scrollRangeToVisible:"), r);
}

static void replace_text(Doc *d, NSRange r, id s) {
    id tv = d->tv;
    send(tv, "breakUndoCoalescing");
    if (!MSG(BOOL, NSRange, id)(tv, S("shouldChangeTextInRange:replacementString:"), r, s)) return;
    MSG(void, NSRange, id)(send(tv, "textStorage"), S("replaceCharactersInRange:withString:"), r, s);
    send(tv, "didChangeText");
}

/* The innermost span of `kind` that holds the selection (or, for a caret, has
   it strictly inside). Returns 0 when there is none or the spans are out of date. */
static int format_span(Doc *d, int kind, NSRange r, unsigned long *a, unsigned long *b, int *marker) {
    if (d->fsp_len != slen(text_of(d))) return 0;
    int found = 0, m = 0;
    unsigned long e = r.location + r.length;
    for (int i = 0; i < d->nfsp; i++) {
        struct FSpan *f = &d->fsp[i];
        if (f->kind != kind || r.location < f->a || e > f->b) continue;
        if (!r.length && (r.location == f->a || r.location == f->b)) continue;
        if (!found || f->b - f->a < *b - *a) *a = f->a, *b = f->b, m = f->marker;
        found = 1;
    }
    if (marker) *marker = m;
    return found;
}

static int spans_fresh(Doc *d) { return d->fsp_len == slen(text_of(d)); }

/* Toolbar buttons and menu checkmarks follow the formatting at the selection. */
static void update_format_state(Doc *d) {
    if (!spans_fresh(d)) return; /* refreshed again after the next highlight */
    NSRange r = sel_range(d);
    for (int k = 0; k < 4; k++) {
        unsigned long a, b;
        if (d->fmt_btn[k])
            MSG(void, BOOL, long)(d->fmt_btn[k], S("setSelected:forSegment:"), format_span(d, FMT_KINDS[k], r, &a, &b, NULL), 0);
    }
}

/* Remove the markers of the `kind` span around the selection, keeping the selected text selected. */
static int unwrap_span(Doc *d, int kind) {
    NSRange r = sel_range(d);
    unsigned long a, b;
    int marker;
    if (!format_span(d, kind, r, &a, &b, &marker)) return 0;
    id s = text_of(d);
    unsigned long L = (unsigned long)marker;
    if (!L || b - a < 2 * L) return 0;
    unsigned long lo = r.location, hi = r.location + r.length;
    lo = lo < a + L ? a + L : lo > b - L ? b - L : lo;
    hi = hi < a + L ? a + L : hi > b - L ? b - L : hi;
    replace_text(d, (NSRange){a, b - a}, substr(s, (NSRange){a + L, b - a - 2 * L}));
    set_sel(d, (NSRange){lo - L, hi - lo});
    return 1;
}

/* Toggle inline markup around the selection. `kind` is the highlighter's span
   kind for it (-1 if it has none): inside such a span the markers are removed. */
static void wrap_action(Doc *d, const char *pre, const char *post, const char *placeholder, int kind) {
    if (kind >= 0 && spans_fresh(d)) {
        if (!unwrap_span(d, kind)) {
            NSRange r = sel_range(d);
            id s = text_of(d), inner = r.length ? substr(s, r) : NSS(placeholder);
            replace_text(d, r, concat(concat(NSS(pre), inner), NSS(post)));
            set_sel(d, (NSRange){r.location + strlen(pre), slen(inner)});
        }
        return;
    }
    NSRange r = sel_range(d);
    id s = text_of(d), P = NSS(pre), Q = NSS(post);
    unsigned long L = slen(s), pl = strlen(pre), ql = strlen(post);
    if (r.location >= pl && r.location + r.length + ql <= L &&
        str_eq(substr(s, (NSRange){r.location - pl, pl}), P) &&
        str_eq(substr(s, (NSRange){r.location + r.length, ql}), Q)) {
        replace_text(d, (NSRange){r.location - pl, r.length + pl + ql}, substr(s, r));
        set_sel(d, (NSRange){r.location - pl, r.length});
        return;
    }
    if (r.length >= pl + ql) {
        id sel = substr(s, r);
        if (MSG(BOOL, id)(sel, S("hasPrefix:"), P) && MSG(BOOL, id)(sel, S("hasSuffix:"), Q)) {
            id inner = substr(sel, (NSRange){pl, r.length - pl - ql});
            replace_text(d, r, inner);
            set_sel(d, (NSRange){r.location, slen(inner)});
            return;
        }
    }
    id inner = r.length ? substr(s, r) : NSS(placeholder);
    replace_text(d, r, concat(concat(P, inner), Q));
    set_sel(d, (NSRange){r.location + pl, slen(inner)});
}

static void insert_block(Doc *d, const char *text, long caret_from_start, long sel_len) {
    NSRange r = sel_range(d);
    id s = text_of(d);
    Buf b;
    buf_init(&b);
    int lead = 0;
    if (r.location > 0 && MSG(unsigned short, unsigned long)(s, S("characterAtIndex:"), r.location - 1) != '\n') {
        buf_puts(&b, "\n\n");
        lead = 2;
    }
    buf_puts(&b, text);
    id ins = NSS(buf_cstr(&b));
    replace_text(d, r, ins);
    if (caret_from_start >= 0) set_sel(d, (NSRange){r.location + (unsigned long)lead + (unsigned long)caret_from_start, (unsigned long)sel_len});
    buf_free(&b);
}

typedef enum { LINE_HEADING, LINE_QUOTE, LINE_UL, LINE_OL, LINE_TASK, LINE_INDENT, LINE_OUTDENT } LineOp;

/* Length of a list marker (incl. task box) at p, or 0. */
static int list_marker_len(const char *p, int *kind) {
    int k = 0;
    if ((p[0] == '-' || p[0] == '*' || p[0] == '+') && p[1] == ' ') { k = 2; *kind = LINE_UL; }
    else {
        while (p[k] >= '0' && p[k] <= '9' && k < 9) k++;
        if (k && (p[k] == '.' || p[k] == ')') && p[k + 1] == ' ') { k += 2; *kind = LINE_OL; }
        else return 0;
    }
    if (p[k] == '[' && (p[k + 1] == ' ' || p[k + 1] == 'x' || p[k + 1] == 'X') && p[k + 2] == ']' && p[k + 3] == ' ') {
        k += 4;
        *kind = LINE_TASK;
    }
    return k;
}

static void line_op(Doc *d, LineOp op, int level) {
    NSRange r = sel_range(d);
    id s = text_of(d);
    NSRange lr = MSG(NSRange, NSRange)(s, S("lineRangeForRange:"), r);
    char *blk = strdup(UTF8(substr(s, lr)));
    size_t bl = strlen(blk);
    int trailing_nl = bl && blk[bl - 1] == '\n';
    if (trailing_nl) blk[--bl] = 0;

    /* split into lines */
    size_t count = 1;
    for (size_t i = 0; i < bl; i++) count += blk[i] == '\n';
    char **lines = malloc(count * sizeof *lines);
    if (!lines) { free(blk); NSBeep(); return; }
    int n = 0;
    for (char *p = blk;;) {
        lines[n++] = p;
        char *nl = strchr(p, '\n');
        if (!nl) break;
        *nl = 0;
        p = nl + 1;
    }
    /* does every non-empty line already have this formatting? (toggle off) */
    int all = 1, any = 0;
    for (int i = 0; i < n; i++) {
        const char *t = lines[i];
        while (*t == ' ') t++;
        if (!*t) continue;
        any = 1;
        int kind = -1;
        if (op == LINE_QUOTE) { if (*t != '>') all = 0; }
        else if (op == LINE_UL || op == LINE_OL || op == LINE_TASK) {
            if (!list_marker_len(t, &kind) || kind != (int)op) all = 0;
        }
    }
    if (!any) all = 0;

    Buf o;
    buf_init(&o);
    int num = 1;
    for (int i = 0; i < n; i++) {
        const char *line = lines[i];
        const char *t = line;
        while (*t == ' ') t++;
        int ind = (int)(t - line);
        int empty = !*t;
        switch (op) {
        case LINE_HEADING: {
            int h = 0;
            while (t[h] == '#') h++;
            const char *body = t;
            int had = 0;
            if (h >= 1 && h <= 6 && (t[h] == ' ' || !t[h])) {
                body = t + h;
                while (*body == ' ') body++;
                had = h;
            }
            buf_put(&o, line, (size_t)ind);
            if (level > 0 && had != level && !(empty && n > 1)) {
                for (int k = 0; k < level; k++) buf_putc(&o, '#');
                buf_putc(&o, ' ');
            }
            buf_puts(&o, body);
            break;
        }
        case LINE_QUOTE:
            if (all) {
                const char *b = t;
                if (*b == '>') b++;
                if (*b == ' ') b++;
                buf_put(&o, line, (size_t)ind);
                buf_puts(&o, b);
            } else if (empty && n > 1) {
                buf_puts(&o, ">");
            } else {
                buf_puts(&o, "> ");
                buf_puts(&o, line);
            }
            break;
        case LINE_UL: case LINE_OL: case LINE_TASK: {
            int kind = 0, ml = list_marker_len(t, &kind);
            buf_put(&o, line, (size_t)ind);
            if (empty && n > 1) break;
            if (!all) {
                if (op == LINE_UL) buf_puts(&o, "- ");
                else if (op == LINE_OL) buf_printf(&o, "%d. ", num++);
                else buf_puts(&o, "- [ ] ");
            }
            buf_puts(&o, t + ml);
            break;
        }
        case LINE_INDENT:
            if (!empty) buf_puts(&o, "    ");
            buf_puts(&o, line);
            break;
        case LINE_OUTDENT:
            buf_puts(&o, line + (ind < 4 ? ind : 4));
            break;
        }
        if (i < n - 1) buf_putc(&o, '\n');
    }
    id out = NSS(buf_cstr(&o));
    unsigned long out_len = slen(out);
    if (trailing_nl) out = concat(out, NSS("\n"));
    replace_text(d, lr, out);
    if (r.length == 0 && n == 1) {
        /* keep the caret at the same spot relative to the line end */
        unsigned long old_tail = lr.location + (lr.length - (trailing_nl ? 1 : 0)) - r.location;
        unsigned long pos = lr.location + (out_len > old_tail ? out_len - old_tail : 0);
        set_sel(d, (NSRange){pos, 0});
    } else {
        set_sel(d, (NSRange){lr.location, out_len});
    }
    buf_free(&o);
    free(lines);
    free(blk);
}

/* Return key inside lists / quotes: continue the list or end it. */
static BOOL handle_newline(Doc *d) {
    NSRange r = sel_range(d);
    if (r.length || getB(d->tv, "hasMarkedText")) return NO;
    id s = text_of(d);
    NSRange lr = MSG(NSRange, NSRange)(s, S("lineRangeForRange:"), (NSRange){r.location, 0});
    const char *u = UTF8(substr(s, (NSRange){lr.location, r.location - lr.location}));
    int p = 0;
    while (u[p] == ' ') p++;
    int qs = p;
    while (u[p] == '>') {
        p++;
        if (u[p] == ' ') p++;
    }
    int quoted = p > qs;
    int kind = 0, ml = list_marker_len(u + p, &kind);
    if (!ml && !quoted) return NO;
    const char *rest = u + p + ml;
    while (*rest == ' ') rest++;
    unsigned long line_end = lr.location + lr.length;
    if (line_end > lr.location && MSG(unsigned short, unsigned long)(s, S("characterAtIndex:"), line_end - 1) == '\n') line_end--;
    if (!*rest && r.location == line_end) {
        /* empty item: end the list */
        replace_text(d, (NSRange){lr.location, r.location - lr.location}, NSS(""));
        return YES;
    }
    Buf b;
    buf_init(&b);
    buf_putc(&b, '\n');
    buf_put(&b, u, (size_t)p);
    if (ml) {
        const char *m = u + p;
        if (kind == LINE_OL || (kind == LINE_TASK && m[0] >= '0' && m[0] <= '9')) {
            buf_printf(&b, "%ld%c ", strtol(m, NULL, 10) + 1, m[strspn(m, "0123456789")]);
        } else {
            buf_putc(&b, m[0]);
            buf_putc(&b, ' ');
        }
        if (kind == LINE_TASK) buf_puts(&b, "[ ] ");
    }
    replace_text(d, r, NSS(buf_cstr(&b)));
    buf_free(&b);
    return YES;
}

static BOOL handle_tab(Doc *d, int indent) {
    NSRange r = sel_range(d);
    id s = text_of(d);
    NSRange lr = MSG(NSRange, NSRange)(s, S("lineRangeForRange:"), r);
    id block = substr(s, lr);
    const char *u = UTF8(block);
    const char *nl = strchr(u, '\n');
    int multi = nl && nl[1];
    const char *t = u;
    while (*t == ' ') t++;
    int kind;
    if (multi || list_marker_len(t, &kind) || !indent) {
        line_op(d, indent ? LINE_INDENT : LINE_OUTDENT, 0);
        return YES;
    }
    replace_text(d, r, NSS("    "));
    return YES;
}

/* ------------------------------------------------------------------ */
/* documents                                                          */
/* ------------------------------------------------------------------ */

static void schedule_render(Doc *d, double delay) {
    MSG(void, id, SEL, id)(C("NSObject"), S("cancelPreviousPerformRequestsWithTarget:selector:object:"), d->ctrl,
                           S("renderTimer:"), nil);
    MSG(void, SEL, id, double)(d->ctrl, S("performSelector:withObject:afterDelay:"), S("renderTimer:"), nil, delay);
}

static void find_compute(Doc *d);

static void set_text(Doc *d, id text) {
    send1(d->tv, "setString:", text);
    d->ls_valid = 0;
    send(send(d->tv, "undoManager"), "removeAllActions");
    MSG(void, NSRange)(d->tv, S("setSelectedRange:"), (NSRange){0, 0});
    MSG(void, NSRange)(d->tv, S("scrollRangeToVisible:"), (NSRange){0, 0});
    highlight_doc(d);
    render_doc(d);
    if (d->find_shown) find_compute(d);
}

static char *nfc(const char *s) {
    id str = MSG(id, const char *)(C("NSString"), S("stringWithUTF8String:"), s);
    return strdup(str ? UTF8(send(str, "precomposedStringWithCanonicalMapping")) : s);
}

static void handoff_update(Doc *d);

static void set_path(Doc *d, id path) {
    send(path, "retain");
    release(d->path);
    d->path = path;
    free(d->path_nfc);
    d->path_nfc = path ? nfc(UTF8(path)) : NULL;
    handoff_update(d);
}

static void clear_remote(Doc *d) {
    if (d->downloading) {
        send(d->downloading, "cancel");
        release(d->downloading);
        d->downloading = nil;
        sendB(d->tv, "setEditable:", YES);
        d->has_goto = 0;
    }
    release(d->remote);
    d->remote = nil;
}

static int doc_load(Doc *d, const char *path) {
    id p = NSS(path), err = nil;
    unsigned long enc = 0;
    id s = MSG(id, id, unsigned long *, id *)(C("NSString"), S("stringWithContentsOfFile:usedEncoding:error:"), p, &enc, &err);
    if (!s) s = MSG(id, id, unsigned long, id *)(C("NSString"), S("stringWithContentsOfFile:encoding:error:"), p, 4, &err);
    if (!s) s = MSG(id, id, unsigned long, id *)(C("NSString"), S("stringWithContentsOfFile:encoding:error:"), p, 0x80000632UL, &err);
    if (!s) {
        char msg[1200];
        snprintf(msg, sizeof msg, T("无法打开“%s”。"), UTF8(send(p, "lastPathComponent")));
        run_alert(msg, err ? UTF8(send(err, "localizedDescription")) : NULL, T("好"), NULL, NULL);
        return 0;
    }
    clear_remote(d);
    set_path(d, p);
    d->dirty = 0;
    if (d->loaded) load_preview_shell(d); /* new base directory */
    set_text(d, s);
    update_title(d);
    recent_add(p);
    return 1;
}

static id content_types(const char *const *exts) {
    id out = alloc_init("NSMutableArray");
    for (int i = 0; exts[i]; i++) {
        id t = send1(C("UTType"), "typeWithFilenameExtension:", NSS(exts[i]));
        if (t) send1(out, "addObject:", t);
    }
    return send(out, "autorelease");
}

static id run_save_panel(Doc *d, const char *ext, const char *const *exts) {
    id panel = send(C("NSSavePanel"), "savePanel");
    send1(panel, "setAllowedContentTypes:", content_types(exts));
    sendB(panel, "setCanCreateDirectories:", YES);
    sendB(panel, "setAllowsOtherFileTypes:", YES);
    id base = send(NSS(doc_name(d)), "stringByDeletingPathExtension");
    send1(panel, "setNameFieldStringValue:", concat(concat(base, NSS(".")), NSS(ext)));
    if (d->path) send1(panel, "setDirectoryURL:", file_url(send(d->path, "stringByDeletingLastPathComponent")));
    else if (d->folder) send1(panel, "setDirectoryURL:", file_url(d->folder));
    if (getL(panel, "runModal") != 1) return nil;
    return send(send(panel, "URL"), "path");
}

static void rescan_folder(Doc *d);
static void reveal_current(Doc *d);

static int doc_write(Doc *d, id path);

/* Save; a document without a local file (untitled, or downloaded) asks where. */
static int doc_save(Doc *d, int save_as) {
    if (d->downloading) { NSBeep(); return 0; }
    id path = d->path;
    if (!path || save_as) {
        path = run_save_panel(d, "md", MD_EXTS);
        if (!path) return 0;
    }
    return doc_write(d, path);
}

static int doc_write(Doc *d, id path) {
    id err = nil;
    BOOL ok = MSG(BOOL, id, BOOL, unsigned long, id *)(text_of(d), S("writeToFile:atomically:encoding:error:"), path, YES, 4, &err);
    if (!ok) {
        run_alert(T("无法存储文稿。"), err ? UTF8(send(err, "localizedDescription")) : NULL, T("好"), NULL, NULL);
        return 0;
    }
    int moved = !d->path || !str_eq(path, d->path);
    clear_remote(d);
    set_path(d, path);
    d->dirty = 0;
    update_title(d);
    recent_add(path);
    if (moved && d->loaded) load_preview_shell(d);
    if (moved && d->folder) {
        rescan_folder(d);
        reveal_current(d);
    }
    return 1;
}

static int confirm_close(Doc *d) {
    if (!d->dirty) return 1;
    send1(d->window, "makeKeyAndOrderFront:", nil);
    char msg[1200];
    snprintf(msg, sizeof msg, T("是否要存储对“%s”所做的更改？"), doc_name(d));
    long r = run_alert(msg, T("如果不存储，你的更改将会丢失。"), T("存储"), T("取消"), T("不存储"));
    if (r == 1000) return doc_save(d, 0);
    return r == 1002;
}

/* ------------------------------------------------------------------ */
/* sidebar building blocks & folder tree model                        */
/* ------------------------------------------------------------------ */

static id menu_item(id menu, const char *title, const char *action, const char *key, unsigned long mods, long tag);

struct HeaderButton {
    const char *sym, *tip, *action;
};

/* Common look of the outline table and the file tree. */
static void setup_sidebar_table(id table, id ctrl, const char *action) {
    sendL(table, "setFocusRingType:", 1);           /* NSFocusRingTypeNone: no blue box when clicked */
    sendB(table, "setRefusesFirstResponder:", YES); /* keep keyboard focus in the editor */
    id ta = MSG(id, CGRect, unsigned long, id, id)(send(C("NSTrackingArea"), "alloc"), S("initWithRect:options:owner:userInfo:"),
                                                   (CGRect){{0, 0}, {0, 0}}, 0x01 | 0x02 | 0x40 | 0x200, table, nil);
    send1(table, "addTrackingArea:", ta);
    release(ta);
    id col = send1(send(C("NSTableColumn"), "alloc"), "initWithIdentifier:", NSS("c"));
    id cell = alloc_init("MDCenteredCell");
    sendL(cell, "setLineBreakMode:", 4);
    send1(col, "setDataCell:", cell);
    release(cell);
    sendD(col, "setWidth:", 220);
    sendL(col, "setResizingMask:", 1);
    send1(table, "addTableColumn:", col);
    release(col);
    send1(table, "setHeaderView:", nil);
    sendL(table, "setStyle:", 3);
    sendD(table, "setRowHeight:", 26);
    MSG(void, CGSize)(table, S("setIntercellSpacing:"), (CGSize){0, 2});
    sendL(table, "setColumnAutoresizingStyle:", 5);
    send1(table, "setBackgroundColor:", color("clearColor"));
    send1(table, "setTarget:", ctrl);
    MSG(void, SEL)(table, S("setAction:"), S(action));
}

/* A titled sidebar section: small header (with optional buttons) above a scrolling table. */
static id make_section(const char *title, id table, id *title_out, double H, const struct HeaderButton *buttons, int nb,
                       id target) {
    double W = 240, HH = 30;
    id v = MSG(id, CGRect)(send(C("NSView"), "alloc"), S("initWithFrame:"), (CGRect){{0, 0}, {W, H}});
    id lbl = send1(C("NSTextField"), "labelWithString:", NSS(title));
    send1(lbl, "setFont:", MSG(id, double, double)(C("NSFont"), S("systemFontOfSize:weight:"), 11, 0.3));
    send1(lbl, "setTextColor:", color("secondaryLabelColor"));
    sendL(lbl, "setLineBreakMode:", 4);
    sendR(lbl, "setFrame:", (CGRect){{16, H - HH + 7}, {W - 32 - nb * 24, 16}});
    sendL(lbl, "setAutoresizingMask:", 2 | 8);
    send1(v, "addSubview:", lbl);
    *title_out = lbl;
    for (int i = 0; i < nb; i++) {
        id img = symbol(buttons[i].sym, buttons[i].tip);
        id b = MSG(id, id, id, SEL)(C("NSButton"), S("buttonWithImage:target:action:"), img ? img : symbol("plus", ""),
                                    target, S(buttons[i].action));
        sendB(b, "setBordered:", NO);
        send1(b, "setTitle:", NSS("")); /* image only; AppKit would otherwise title it "Button" */
        send1(b, "setToolTip:", NSS(T(buttons[i].tip)));
        send1(b, "setContentTintColor:", color("secondaryLabelColor"));
        sendR(b, "setFrame:", (CGRect){{W - 10 - (nb - i) * 24, H - HH + 5}, {22, 20}});
        sendL(b, "setAutoresizingMask:", 1 | 8);
        send1(v, "addSubview:", b);
    }
    id scroll = MSG(id, CGRect)(send(C("NSScrollView"), "alloc"), S("initWithFrame:"), (CGRect){{0, 0}, {W, H - HH}});
    sendB(scroll, "setHasVerticalScroller:", YES);
    sendB(scroll, "setAutohidesScrollers:", YES);
    sendL(scroll, "setBorderType:", 0);
    sendB(scroll, "setDrawsBackground:", NO);
    sendL(scroll, "setAutoresizingMask:", 2 | 16);
    send1(scroll, "setDocumentView:", table);
    send1(v, "addSubview:", scroll);
    release(scroll);
    return v;
}

static id tree_menu(id ctrl) {
    id m = send1(send(C("NSMenu"), "alloc"), "initWithTitle:", NSS(""));
    send1(menu_item(m, T("新建 Markdown 文件…"), "filesNewFile:", NULL, 0, 0), "setTarget:", ctrl);
    send1(menu_item(m, T("新建文件夹…"), "filesNewFolder:", NULL, 0, 0), "setTarget:", ctrl);
    send1(m, "addItem:", send(C("NSMenuItem"), "separatorItem"));
    send1(menu_item(m, T("重命名…"), "filesRename:", NULL, 0, 0), "setTarget:", ctrl);
    send1(menu_item(m, T("在访达中显示"), "filesReveal:", NULL, 0, 0), "setTarget:", ctrl);
    send1(m, "addItem:", send(C("NSMenuItem"), "separatorItem"));
    send1(menu_item(m, T("移到废纸篓"), "filesTrash:", NULL, 0, 0), "setTarget:", ctrl);
    return send(m, "autorelease");
}

static FNode *fnode_new(const char *path, const char *name, int is_dir) {
    FNode *n = calloc(1, sizeof *n);
    n->path = strdup(path);
    n->name = strdup(name);
    n->is_dir = is_dir;
    n->item = send(MSG(id, void *)(C("NSValue"), S("valueWithPointer:"), n), "retain");
    return n;
}

static void fnode_free(FNode *n) {
    if (!n) return;
    for (int i = 0; i < n->nkids; i++) fnode_free(n->kids[i]);
    free(n->kids);
    free(n->path);
    free(n->name);
    release(n->item);
    free(n);
}

static void fnode_add(FNode *p, FNode *k) {
    if (p->nkids == p->cap) {
        p->cap = p->cap ? p->cap * 2 : 8;
        p->kids = realloc(p->kids, sizeof *p->kids * (size_t)p->cap);
    }
    p->kids[p->nkids++] = k;
}

/* Finder-like ordering: case-insensitive, digit runs compared by value. */
static int natural_cmp(const char *a, const char *b) {
    while (*a && *b) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            while (*a == '0' && isdigit((unsigned char)a[1])) a++;
            while (*b == '0' && isdigit((unsigned char)b[1])) b++;
            const char *ea = a, *eb = b;
            while (isdigit((unsigned char)*ea)) ea++;
            while (isdigit((unsigned char)*eb)) eb++;
            if (ea - a != eb - b) return ea - a < eb - b ? -1 : 1;
            int c = strncmp(a, b, (size_t)(ea - a));
            if (c) return c;
            a = ea;
            b = eb;
            continue;
        }
        int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
        a++;
        b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static int fnode_cmp(const void *a, const void *b) {
    const FNode *x = *(FNode *const *)a, *y = *(FNode *const *)b;
    if (x->is_dir != y->is_dir) return y->is_dir - x->is_dir;
    return natural_cmp(x->name, y->name);
}

static int skipped_dir(const char *name) {
    static const char *const bundles[] = {"app", "bundle", "framework", "xcodeproj", "xcworkspace", NULL};
    return !strcmp(name, "node_modules") || !strcmp(name, "__pycache__") || has_ext(name, bundles);
}

/* Directories and Markdown files below `path`. Folders without Markdown are
   left out unless they are empty (so a freshly created folder still shows). */
static FNode *scan_dir(const char *path, const char *name, int depth, int *budget) {
    DIR *dir = opendir(path);
    if (!dir) return NULL;
    FNode *n = fnode_new(path, name, 1);
    int entries = 0;
    struct dirent *e;
    while ((e = readdir(dir)) && *budget > 0) {
        if (e->d_name[0] == '.') continue;
        (*budget)--;
        entries++;
        char *nm = nfc(e->d_name);
        char child[PATH_MAX];
        snprintf(child, sizeof child, "%s/%s", path, nm);
        int type = e->d_type;
        if (type == DT_LNK || type == DT_UNKNOWN) {
            struct stat st;
            if (stat(child, &st) != 0) type = -1;
            else if (S_ISREG(st.st_mode)) type = DT_REG;
            else if (S_ISDIR(st.st_mode) && e->d_type == DT_UNKNOWN) type = DT_DIR;
            else type = -1; /* symlinked folders could loop */
        }
        if (type == DT_DIR) {
            if (depth < 12 && !skipped_dir(nm)) {
                FNode *k = scan_dir(child, nm, depth + 1, budget);
                if (k) fnode_add(n, k);
            }
        } else if (type == DT_REG && has_ext(nm, MD_EXTS)) {
            fnode_add(n, fnode_new(child, nm, 0));
        }
        free(nm);
    }
    closedir(dir);
    if (depth > 0 && n->nkids == 0 && entries > 0) {
        fnode_free(n);
        return NULL;
    }
    qsort(n->kids, (size_t)n->nkids, sizeof *n->kids, fnode_cmp);
    return n;
}

static FNode *node_at_row(Doc *d, long row) {
    if (row < 0 || !d->root) return NULL;
    id item = MSG(id, long)(d->tree, S("itemAtRow:"), row);
    return item ? MSG(void *)(item, S("pointerValue")) : NULL;
}

static int in_folder(Doc *d, const char *p) {
    if (!d->root || !p) return 0;
    size_t rl = strlen(d->root->path);
    return !strncmp(p, d->root->path, rl) && p[rl] == '/';
}

static int under(const char *p, const char *dir) {
    size_t l = strlen(dir);
    return !strncmp(p, dir, l) && (p[l] == 0 || p[l] == '/');
}

static int is_expanded(Doc *d, FNode *n) { return MSG(BOOL, id)(d->tree, S("isItemExpanded:"), n->item); }

static void collect_expanded(Doc *d, FNode *n, char ***list, int *cnt, int *cap) {
    for (int i = 0; i < n->nkids; i++) {
        FNode *k = n->kids[i];
        if (!k->is_dir || !is_expanded(d, k)) continue;
        if (*cnt == *cap) {
            *cap = *cap ? *cap * 2 : 16;
            *list = realloc(*list, sizeof **list * (size_t)*cap);
        }
        (*list)[(*cnt)++] = strdup(k->path);
        collect_expanded(d, k, list, cnt, cap);
    }
}

static void restore_expanded(Doc *d, FNode *n, char **list, int cnt) {
    for (int i = 0; i < n->nkids; i++) {
        FNode *k = n->kids[i];
        if (!k->is_dir) continue;
        for (int j = 0; j < cnt; j++)
            if (!strcmp(list[j], k->path)) {
                send1(d->tree, "expandItem:", k->item);
                restore_expanded(d, k, list, cnt);
                break;
            }
    }
}

/* Re-read the folder, keeping expanded folders expanded. */
static void rescan_folder(Doc *d) {
    if (!d->folder) return;
    char **exp = NULL;
    int ne = 0, cap = 0;
    if (d->root) {
        collect_expanded(d, d->root, &exp, &ne, &cap);
        MSG(void, id, BOOL)(d->tree, S("collapseItem:collapseChildren:"), nil, YES);
    }
    int budget = 20000;
    char *rp = nfc(UTF8(d->folder));
    FNode *nr = scan_dir(rp, "", 0, &budget);
    if (!nr) nr = fnode_new(rp, "", 1);
    free(rp);
    FNode *old = d->root;
    d->root = nr;
    d->file_rs.hover = d->file_rs.pressed = -1;
    send(d->tree, "reloadData");
    restore_expanded(d, nr, exp, ne);
    for (int i = 0; i < ne; i++) free(exp[i]);
    free(exp);
    fnode_free(old);
}

/* Expand the folders leading to `p` and scroll it into view. */
static void reveal_path(Doc *d, const char *p) {
    if (!in_folder(d, p)) return;
    FNode *n = d->root;
    for (;;) {
        FNode *next = NULL;
        for (int i = 0; i < n->nkids && !next; i++)
            if (under(p, n->kids[i]->path)) next = n->kids[i];
        if (!next) break;
        if (next->is_dir && strcmp(next->path, p)) {
            send1(d->tree, "expandItem:", next->item);
            n = next;
            continue;
        }
        long row = MSG(long, id)(d->tree, S("rowForItem:"), next->item);
        if (row >= 0) sendL(d->tree, "scrollRowToVisible:", row);
        break;
    }
    sendB(d->tree, "setNeedsDisplay:", YES);
}

static void reveal_current(Doc *d) { reveal_path(d, d->path_nfc); }

static void fs_changed(ConstFSEventStreamRef stream, void *info, size_t n, void *paths,
                       const FSEventStreamEventFlags *flags, const FSEventStreamEventId *ids) {
    for (Doc *d = g_docs; d; d = d->next)
        if (d == info) {
            MSG(void, id, SEL, id)(C("NSObject"), S("cancelPreviousPerformRequestsWithTarget:selector:object:"), d->ctrl,
                                   S("rescanTimer:"), nil);
            MSG(void, SEL, id, double)(d->ctrl, S("performSelector:withObject:afterDelay:"), S("rescanTimer:"), nil, 0.15);
        }
}

static void stop_watching(Doc *d) {
    if (!d->fsstream) return;
    FSEventStreamStop(d->fsstream);
    FSEventStreamInvalidate(d->fsstream);
    FSEventStreamRelease(d->fsstream);
    d->fsstream = NULL;
}

static void start_watching(Doc *d) {
    stop_watching(d);
    CFStringRef p = CFStringCreateWithCString(NULL, UTF8(d->folder), kCFStringEncodingUTF8);
    CFArrayRef paths = CFArrayCreate(NULL, (const void **)&p, 1, &kCFTypeArrayCallBacks);
    FSEventStreamContext ctx = {0, d, NULL, NULL, NULL};
    d->fsstream = FSEventStreamCreate(NULL, fs_changed, &ctx, paths, kFSEventStreamEventIdSinceNow, 0.2,
                                      kFSEventStreamCreateFlagNoDefer);
    FSEventStreamSetDispatchQueue(d->fsstream, dispatch_get_main_queue());
    FSEventStreamStart(d->fsstream);
    CFRelease(paths);
    CFRelease(p);
}

static id make_toolbar(Doc *d);
static void make_page_zoom_bar(Doc *d, id content, double width);
static void apply_page_zoom(Doc *d);

static void add_page_zoom_gesture(id view, id target) {
    id gesture = MSG(id, id, SEL)(send(C("NSMagnificationGestureRecognizer"), "alloc"),
                                  S("initWithTarget:action:"), target, S("pageZoomGesture:"));
    send1(view, "addGestureRecognizer:", gesture);
    release(gesture);
}

static void apply_window_style(Doc *d);

static Doc *doc_new(int show) {
    Doc *d = calloc(1, sizeof *d);
    static int counter;
    snprintf(d->tmp, sizeof d->tmp, "%smdeditor-%d-%d.html", UTF8(NSTemporaryDirectory()), (int)getpid(), ++counter);
    d->head_rs = d->file_rs = (RowState){-1, -1, -1, 0};
    d->ctrl = alloc_init("MDController");
    set_doc(d->ctrl, d);
    d->mode = (int)MSG(long, id)(defaults(), S("integerForKey:"), NSS("ViewMode"));
    d->outline = MSG(BOOL, id)(defaults(), S("boolForKey:"), NSS("ShowOutline"));

    CGRect frame = {{0, 0}, {1200, 760}};
    id win = MSG(id, CGRect, unsigned long, unsigned long, BOOL)(send(C("NSWindow"), "alloc"),
                                                                 S("initWithContentRect:styleMask:backing:defer:"),
                                                                 frame, 15, 2, NO);
    d->window = win;
    sendB(win, "setReleasedWhenClosed:", NO);
    send1(win, "setDelegate:", d->ctrl);
    MSG(void, CGSize)(win, S("setMinSize:"), (CGSize){560, 360});
    send1(win, "setTabbingIdentifier:", NSS("MDEditorDocument"));
    sendB(win, "setRestorable:", NO);

    id content = send(win, "contentView");
    CGRect cb = getRect(content, "bounds");
    double W = cb.size.width, H = cb.size.height, SB = 24;

    /* status bar */
    id status = send1(C("NSTextField"), "labelWithString:", NSS(""));
    sendR(status, "setFrame:", (CGRect){{14, 4}, {W - 246, 16}});
    sendL(status, "setAutoresizingMask:", 2 | 32);
    send1(status, "setFont:", MSG(id, double, double)(C("NSFont"), S("monospacedDigitSystemFontOfSize:weight:"), 11, 0));
    send1(status, "setTextColor:", color("secondaryLabelColor"));
    sendL(send(status, "cell"), "setLineBreakMode:", 4); /* truncate the tail */
    d->status = status;
    id sep = MSG(id, CGRect)(send(C("NSBox"), "alloc"), S("initWithFrame:"), (CGRect){{0, SB}, {W, 1}});
    sendL(sep, "setBoxType:", 2);
    sendL(sep, "setAutoresizingMask:", 2 | 32);

    /* split view */
    id split = MSG(id, CGRect)(send(C("NSSplitView"), "alloc"), S("initWithFrame:"), (CGRect){{0, SB + 1}, {W, H - SB - 1}});
    sendB(split, "setVertical:", YES);
    sendL(split, "setDividerStyle:", 2);
    sendL(split, "setAutoresizingMask:", 2 | 16);
    d->split = split;

    /* sidebar: vibrant container holding [explorer / outline] */
    id sidebar = MSG(id, CGRect)(send(C("NSVisualEffectView"), "alloc"), S("initWithFrame:"), (CGRect){{0, 0}, {240, H}});
    sendL(sidebar, "setMaterial:", 7); /* NSVisualEffectMaterialSidebar */
    sendL(sidebar, "setBlendingMode:", 0);
    id side_split = MSG(id, CGRect)(send(C("NSSplitView"), "alloc"), S("initWithFrame:"), (CGRect){{0, 0}, {240, H}});
    sendB(side_split, "setVertical:", NO);
    sendL(side_split, "setDividerStyle:", 2);
    sendL(side_split, "setAutoresizingMask:", 2 | 16);
    send1(sidebar, "addSubview:", side_split);
    release(side_split);
    d->sidebar = sidebar;
    d->side_split = side_split;

    /* outline of the current document */
    id table = MSG(id, CGRect)(send(C("MDOutlineTable"), "alloc"), S("initWithFrame:"), (CGRect){{0, 0}, {240, H}});
    setup_sidebar_table(table, d->ctrl, "outlineClicked:");
    send1(table, "setDataSource:", d->ctrl);
    send1(table, "setDelegate:", d->ctrl);
    d->table = table;
    id title;
    d->outline_section = make_section(T("大纲"), table, &title, H, NULL, 0, nil);
    id outline_clip = send(send(table, "enclosingScrollView"), "contentView");
    sendB(outline_clip, "setPostsFrameChangedNotifications:", YES);
    MSG(void, id, SEL, id, id)(send(C("NSNotificationCenter"), "defaultCenter"),
                               S("addObserver:selector:name:object:"), d->ctrl, S("outlineResized:"),
                               NSS("NSViewFrameDidChangeNotification"), outline_clip);
    release(table);

    /* explorer for an opened folder */
    id tree = MSG(id, CGRect)(send(C("MDFileTree"), "alloc"), S("initWithFrame:"), (CGRect){{0, 0}, {240, H}});
    setup_sidebar_table(tree, d->ctrl, "treeClicked:");
    send1(tree, "setOutlineTableColumn:", aget(send(tree, "tableColumns"), 0));
    sendD(tree, "setIndentationPerLevel:", 12);
    sendB(tree, "setAutoresizesOutlineColumn:", NO);
    send1(tree, "setDataSource:", d->ctrl);
    send1(tree, "setDelegate:", d->ctrl);
    send1(tree, "setMenu:", tree_menu(d->ctrl));
    d->tree = tree;
    static const struct HeaderButton files_buttons[] = {
        {"doc.badge.plus", N_("新建 Markdown 文件"), "filesNewFile:"},
        {"folder.badge.plus", N_("新建文件夹"), "filesNewFolder:"},
        {"rectangle.compress.vertical", N_("全部折叠"), "filesCollapse:"},
    };
    d->files_section = make_section("", tree, &d->files_title, H, files_buttons, 3, d->ctrl);
    release(tree);

    /* editor (TextKit 1 for glyph geometry APIs) */
    id escroll = MSG(id, CGRect)(send(C("NSScrollView"), "alloc"), S("initWithFrame:"), (CGRect){{0, 0}, {500, H}});
    sendB(escroll, "setHasVerticalScroller:", YES);
    sendL(escroll, "setBorderType:", 0);
    sendD(escroll, "setMinMagnification:", PAGE_ZOOM_MIN / 100.0);
    sendD(escroll, "setMaxMagnification:", PAGE_ZOOM_MAX / 100.0);
    CGSize cs = MSG(CGSize)(escroll, S("contentSize"));
    id storage = alloc_init("NSTextStorage");
    d->storage = storage;
    id lm = alloc_init("NSLayoutManager");
    sendB(lm, "setAllowsNonContiguousLayout:", YES); /* re-wrap only what is visible while resizing */
    send1(storage, "addLayoutManager:", lm);
    id tc = MSG(id, CGSize)(send(C("NSTextContainer"), "alloc"), S("initWithContainerSize:"), (CGSize){cs.width, FLT_MAX});
    sendB(tc, "setWidthTracksTextView:", YES);
    send1(lm, "addTextContainer:", tc);
    id tv = MSG(id, CGRect, id)(send(C("MDTextView"), "alloc"), S("initWithFrame:textContainer:"), (CGRect){{0, 0}, cs}, tc);
    release(tc);
    release(lm);
    MSG(void, CGSize)(tv, S("setMinSize:"), (CGSize){0, cs.height});
    MSG(void, CGSize)(tv, S("setMaxSize:"), (CGSize){FLT_MAX, FLT_MAX});
    sendB(tv, "setVerticallyResizable:", YES);
    sendB(tv, "setHorizontallyResizable:", NO);
    sendL(tv, "setAutoresizingMask:", 2);
    sendB(tv, "setRichText:", NO);
    sendB(tv, "setImportsGraphics:", NO);
    sendB(tv, "setAllowsUndo:", YES);
    sendB(tv, "setUsesFindBar:", NO); /* our own find & replace bar works in every view mode */
    sendB(tv, "setAutomaticQuoteSubstitutionEnabled:", NO);
    sendB(tv, "setAutomaticDashSubstitutionEnabled:", NO);
    sendB(tv, "setAutomaticTextReplacementEnabled:", NO);
    sendB(tv, "setAutomaticSpellingCorrectionEnabled:", NO);
    sendB(tv, "setContinuousSpellCheckingEnabled:", NO);
    sendB(tv, "setSmartInsertDeleteEnabled:", NO);
    sendB(tv, "setUsesFontPanel:", NO);
    MSG(void, CGSize)(tv, S("setTextContainerInset:"), (CGSize){18, 16});
    send1(tv, "setFont:", editor_font());
    send1(tv, "setTypingAttributes:", g_base_attrs);
    send1(tv, "setDelegate:", d->ctrl);
    id types = send(tv, "acceptableDragTypes");
    send1(tv, "registerForDraggedTypes:", send1(types, "arrayByAddingObject:", NSPasteboardTypeFileURL));
    send1(escroll, "setDocumentView:", tv);
    d->tv = tv;
    d->editor_view = escroll;

    /* preview */
    id cfg = alloc_init("WKWebViewConfiguration");
    send2(send(cfg, "userContentController"), "addScriptMessageHandler:name:", d->ctrl, NSS("md"));
    id web = MSG(id, CGRect, id)(send(C("WKWebView"), "alloc"), S("initWithFrame:configuration:"),
                                 (CGRect){{0, 0}, {500, H}}, cfg);
    release(cfg);
    send1(web, "setNavigationDelegate:", d->ctrl);
    d->web = web;
    add_page_zoom_gesture(escroll, d->ctrl);
    add_page_zoom_gesture(web, d->ctrl);

    /* escroll and web stay owned by the Doc */
    release(tv);
    send1(content, "addSubview:", split);
    send1(content, "addSubview:", sep);
    send1(content, "addSubview:", status);
    make_page_zoom_bar(d, content, W);
    release(split);
    release(sep);

    send1(win, "setToolbar:", make_toolbar(d));
    sendL(win, "setToolbarStyle:", 3);
    apply_window_style(d);

    id clip = send(escroll, "contentView");
    sendB(clip, "setPostsBoundsChangedNotifications:", YES);
    MSG(void, id, SEL, id, id)(send(C("NSNotificationCenter"), "defaultCenter"),
                               S("addObserver:selector:name:object:"), d->ctrl, S("editorScrolled:"),
                               NSViewBoundsDidChangeNotification, clip);

    d->next = g_docs;
    g_docs = d;

    update_title(d);
    apply_sidebar(d);
    apply_layout(d);
    apply_page_zoom(d);
    load_preview_shell(d);
    render_doc(d);

    if (g_cascade.x == 0 && g_cascade.y == 0) {
        send(win, "center");
        CGRect f = getRect(win, "frame");
        g_cascade = (CGPoint){f.origin.x, f.origin.y + f.size.height};
    }
    g_cascade = MSG(CGPoint, CGPoint)(win, S("cascadeTopLeftFromPoint:"), g_cascade);
    if (show) send1(win, "makeKeyAndOrderFront:", nil);
    send1(win, "makeFirstResponder:", tv);
    return d;
}

static void doc_destroy(Doc *d) {
    id ctrl = d->ctrl;
    clear_remote(d);
    MSG(void, id)(C("NSObject"), S("cancelPreviousPerformRequestsWithTarget:"), ctrl);
    send1(send(C("NSNotificationCenter"), "defaultCenter"), "removeObserver:", ctrl);
    send1(send(send(d->web, "configuration"), "userContentController"), "removeScriptMessageHandlerForName:", NSS("md"));
    send1(d->web, "setNavigationDelegate:", nil);
    send1(d->tv, "setDelegate:", nil);
    send1(d->table, "setDataSource:", nil);
    send1(d->table, "setDelegate:", nil);
    send1(d->table, "setTarget:", nil);
    send1(d->tree, "setDataSource:", nil);
    send1(d->tree, "setDelegate:", nil);
    send1(d->tree, "setTarget:", nil);
    stop_watching(d);
    fnode_free(d->root);
    release(d->folder);
    free(d->path_nfc);
    send1(send(d->window, "toolbar"), "setDelegate:", nil);
    send1(d->window, "setDelegate:", nil);
    unlink(d->tmp);
    for (Doc **pp = &g_docs; *pp; pp = &(*pp)->next)
        if (*pp == d) { *pp = d->next; break; }
    set_doc(ctrl, NULL);
    send(d->window, "autorelease");
    send(d->sidebar, "autorelease");
    send(d->files_section, "autorelease");
    send(d->outline_section, "autorelease");
    send(d->editor_view, "autorelease");
    send(d->web, "autorelease");
    send1(send(d->storage, "mutableString"), "setString:", NSS(""));
    release(d->path);
    for (int i = 0; i < d->nheads; i++) {
        free(d->heads[i].text);
        free(d->heads[i].id);
    }
    free(d->heads);
    free(d->html);
    free(d->ls);
    release(d->regex_matches);
    free(d->blines);
    free(d->hits);
    free(d->fsp);
    for (int k = 0; k < 4; k++) release(d->fmt_btn[k]);
    free(d);
    /* the controller is intentionally leaked: AppKit may still message it */
}

static void open_folder(const char *cpath);
static int in_folder(Doc *d, const char *path_nfc);

static int doc_empty(Doc *d) {
    return d && !d->path && !d->remote && !d->downloading && !d->dirty && !slen(text_of(d));
}

static void open_path(const char *cpath) {
    struct stat st;
    if (stat(cpath, &st) == 0 && S_ISDIR(st.st_mode)) {
        open_folder(cpath);
        return;
    }
    id path = send(NSS(cpath), "stringByResolvingSymlinksInPath");
    for (Doc *d = g_docs; d; d = d->next)
        if (d->path && str_eq(d->path, path)) {
            send1(d->window, "makeKeyAndOrderFront:", nil);
            return;
        }
    char *pn = nfc(UTF8(path));
    for (Doc *d = g_docs; d; d = d->next)
        if (in_folder(d, pn) && !d->dirty && !d->downloading) {
            free(pn);
            send1(d->window, "makeKeyAndOrderFront:", nil);
            doc_load(d, UTF8(path));
            reveal_current(d);
            return;
        }
    free(pn);
    Doc *d = key_doc();
    if (!doc_empty(d)) d = doc_new(1);
    else send1(d->window, "makeKeyAndOrderFront:", nil);
    doc_load(d, UTF8(path));
}

/* ---- documents from the web ---- */

enum { REMOTE_MAX = 20 << 20 };

/* A file page on GitHub or GitLab → the raw file. */
static id raw_url(id url) {
    const char *u = UTF8(send(url, "absoluteString"));
    char buf[4096];
    static const char gh[] = "https://github.com/";
    const char *b;
    if (!strncmp(u, gh, sizeof gh - 1) && (b = strstr(u + sizeof gh - 1, "/blob/")) != NULL) {
        const char *rest = u + sizeof gh - 1;
        int slashes = 0;
        for (const char *p = rest; p < b; p++) slashes += *p == '/';
        if (slashes == 1) { /* github.com/user/repo/blob/ref/path → raw.githubusercontent.com/user/repo/ref/path */
            snprintf(buf, sizeof buf, "https://raw.githubusercontent.com/%.*s/%s", (int)(b - rest), rest, b + 6);
            char *q = strchr(buf, '?'); /* ?plain=1 and the like */
            if (q) *q = 0;
            id raw = send1(C("NSURL"), "URLWithString:", NSS(buf));
            if (raw) return raw;
        }
    }
    if ((b = strstr(u, "/-/blob/")) != NULL) { /* GitLab */
        snprintf(buf, sizeof buf, "%.*s/-/raw/%s", (int)(b - u), u, b + 8);
        id raw = send1(C("NSURL"), "URLWithString:", NSS(buf));
        if (raw) return raw;
    }
    return url;
}

/* What the user typed → an http(s) URL (https:// is added when there is no scheme), or nil. */
static id parse_remote(const char *text) {
    while (*text == ' ' || *text == '\t' || *text == '\n') text++;
    char buf[4096];
    snprintf(buf, sizeof buf, "%s%s", strstr(text, "://") ? "" : "https://", text);
    size_t n = strlen(buf);
    while (n && (buf[n - 1] == ' ' || buf[n - 1] == '\n' || buf[n - 1] == '\t')) buf[--n] = 0;
    id url = send1(C("NSURL"), "URLWithString:", NSS(buf));
    if (!url) url = send1(C("NSURL"), "URLWithString:", MSG(id, id)(NSS(buf), S("stringByAddingPercentEncodingWithAllowedCharacters:"),
                                                                     send(C("NSCharacterSet"), "URLFragmentAllowedCharacterSet")));
    const char *scheme = url ? UTF8(send(send(url, "scheme"), "lowercaseString")) : "";
    if (!url || (strcmp(scheme, "http") && strcmp(scheme, "https")) || !send(url, "host") || !slen(send(url, "host"))) return nil;
    return raw_url(url);
}

/* A failed download: say why in a sheet, then close the window it was opened in. */
static void remote_failed(Doc *d, const char *why) {
    char msg[1200];
    snprintf(msg, sizeof msg, T("无法下载“%s”。"), doc_name(d));
    id a = alloc_init("NSAlert");
    send1(a, "setMessageText:", NSS(msg));
    if (why) send1(a, "setInformativeText:", NSS(why));
    send1(a, "addButtonWithTitle:", NSS(T("好")));
    id ctrl = d->ctrl;
    void (^done)(long) = ^(long r) {
        if (DOC(ctrl) == d && !d->path && d->remote && !d->dirty) send(d->window, "close");
        release(a);
    };
    MSG(void, id, void *)(a, S("beginSheetModalForWindow:completionHandler:"), d->window, (void *)done);
}

static void doc_show_line(Doc *d, double fline);

static void remote_done(Doc *d, id data, id resp, id err) {
    release(d->downloading);
    d->downloading = nil;
    sendB(d->tv, "setEditable:", YES);
    long code = resp && MSG(BOOL, Class)(resp, S("isKindOfClass:"), objc_getClass("NSHTTPURLResponse")) ? getL(resp, "statusCode") : 200;
    char why[300];
    if (err || !data) {
        remote_failed(d, err ? UTF8(send(err, "localizedDescription")) : NULL);
        return;
    }
    if (code >= 400) {
        snprintf(why, sizeof why, T("服务器返回了错误 %ld。"), code);
        remote_failed(d, why);
        return;
    }
    unsigned long n = getL(data, "length");
    if (n > REMOTE_MAX) {
        remote_failed(d, T("文件太大（超过 20 MB）。"));
        return;
    }
    const unsigned char *bytes = MSG(const void *)(data, S("bytes"));
    for (unsigned long i = 0; i < n && i < 8192; i++)
        if (!bytes[i]) {
            remote_failed(d, T("这不是文本文件。"));
            return;
        }
    id str = send(MSG(id, id, unsigned long)(send(C("NSString"), "alloc"), S("initWithData:encoding:"), data, 4), "autorelease");
    if (!str) { /* not UTF-8: let Foundation detect the encoding */
        id conv = nil;
        BOOL lossy = NO;
        MSG(unsigned long, id, id, id *, BOOL *)(C("NSString"), S("stringEncodingForData:encodingOptions:convertedString:usedLossyConversion:"),
                                               data, nil, &conv, &lossy);
        str = conv;
    }
    if (!str) {
        remote_failed(d, T("这不是文本文件。"));
        return;
    }
    d->dirty = 0;
    if (d->loaded) load_preview_shell(d); /* base URL for relative images */
    set_text(d, str);
    update_title(d);
    if (d->has_goto) doc_show_line(d, d->goto_line); /* handed off from another device */
    handoff_update(d);
}

/* Open a Markdown file from the web in a window. It stays unsaved: saving asks where to put it. */
static void open_remote(id url) {
    id key = send(url, "absoluteString");
    for (Doc *d = g_docs; d; d = d->next)
        if (d->remote && str_eq(d->remote, key) && !d->dirty) {
            send1(d->window, "makeKeyAndOrderFront:", nil);
            return;
        }
    Doc *d = key_doc();
    if (!doc_empty(d) || d->folder) d = doc_new(1);
    else send1(d->window, "makeKeyAndOrderFront:", nil);
    d->remote = send(key, "retain");
    sendB(d->tv, "setEditable:", NO);
    update_title(d);
    send1(d->status, "setStringValue:", NSS(T("正在下载…")));
    id req = MSG(id, id, unsigned long, double)(C("NSURLRequest"), S("requestWithURL:cachePolicy:timeoutInterval:"), url,
                                                1 /* ignore the local cache */, 30);
    id ctrl = d->ctrl;
    __block id task = nil;
    void (^handler)(id, id, id) = ^(id data, id resp, id err) {
        send(data, "retain");
        send(resp, "retain");
        send(err, "retain");
        dispatch_async(dispatch_get_main_queue(), ^{
            if (DOC(ctrl) == d && d->downloading == task) remote_done(d, data, resp, err);
            release(data);
            release(resp);
            release(err);
        });
    };
    task = MSG(id, id, void *)(send(C("NSURLSession"), "sharedSession"), S("dataTaskWithRequest:completionHandler:"), req, (void *)handler);
    d->downloading = send(task, "retain");
    send(task, "resume");
}

static id ask_name(const char *msg, const char *info, const char *initial, const char *ok);

/* 文件 → 打开网址… : ask for the address (a URL on the clipboard is offered first). */
static void app_openURL(id self, SEL _cmd, id sender) {
    id clip = send1(send(C("NSPasteboard"), "generalPasteboard"), "stringForType:", NSS("public.utf8-plain-text"));
    const char *c = clip ? UTF8(clip) : "";
    int is_url = !strncmp(c, "http://", 7) || !strncmp(c, "https://", 8);
    for (;;) {
        id v = ask_name(T("打开网址"), T("输入 Markdown 文件的网址。GitHub 和 GitLab 的文件页面会自动换成原始文件。"),
                        is_url && !strchr(c, '\n') ? c : "https://", T("打开"));
        if (!v) return;
        id url = parse_remote(UTF8(v));
        if (url) {
            open_remote(url);
            return;
        }
        run_alert(T("网址无效。"), T("请输入以 http:// 或 https:// 开头的网址。"), T("好"), NULL, NULL);
        c = UTF8(v);
        is_url = 1;
    }
}

/* ------------------------------------------------------------------ */
/* folders: open, explorer data source, file actions                  */
/* ------------------------------------------------------------------ */

static void set_folder(Doc *d, const char *path) {
    id p = send(NSS(path), "stringByResolvingSymlinksInPath");
    send(p, "retain");
    release(d->folder);
    d->folder = p;
    fnode_free(d->root);
    d->root = NULL;
    send(d->tree, "reloadData");
    rescan_folder(d);
    start_watching(d);
    d->outline = 1;
    apply_sidebar(d);
    apply_layout(d);
    update_title(d);
    recent_add(p);
}

static void open_folder(const char *path) {
    id p = send(NSS(path), "stringByResolvingSymlinksInPath");
    for (Doc *d = g_docs; d; d = d->next)
        if (d->folder && str_eq(d->folder, p)) {
            send1(d->window, "makeKeyAndOrderFront:", nil);
            return;
        }
    Doc *d = key_doc();
    if (!doc_empty(d) || d->folder) d = doc_new(1);
    else send1(d->window, "makeKeyAndOrderFront:", nil);
    set_folder(d, UTF8(p));
    for (int i = 0; d->root && i < d->root->nkids; i++) {
        FNode *k = d->root->kids[i];
        if (!k->is_dir && (!strcasecmp(k->name, "README.md") || !strcasecmp(k->name, "index.md"))) {
            if (doc_load(d, k->path)) reveal_current(d);
            break;
        }
    }
}

/* Open a file of the explorer in this window (asking to save changes first). */
static void open_in_window(Doc *d, const char *path) {
    if (d->path_nfc && !strcmp(d->path_nfc, path)) return;
    for (Doc *o = g_docs; o; o = o->next)
        if (o != d && o->path_nfc && !strcmp(o->path_nfc, path)) {
            send1(o->window, "makeKeyAndOrderFront:", nil);
            return;
        }
    /* Saving can rebuild the folder tree and free the original node. */
    char *target = strdup(path);
    if (d->dirty && !confirm_close(d)) { free(target); return; }
    if (doc_load(d, target)) reveal_current(d);
    free(target);
    sendB(d->tree, "setNeedsDisplay:", YES);
    if (d->mode != MODE_PREVIEW) send1(d->window, "makeFirstResponder:", d->tv);
}

static FNode *item_node(Doc *d, id item) { return item ? MSG(void *)(item, S("pointerValue")) : d->root; }

static long ctrl_treeCount(id self, SEL _cmd, id ov, id item) {
    DOC_OR_RETURN(0);
    FNode *n = item_node(d, item);
    return n ? n->nkids : 0;
}

static id ctrl_treeChild(id self, SEL _cmd, id ov, long i, id item) {
    DOC_OR_RETURN(nil);
    FNode *n = item_node(d, item);
    return n && i >= 0 && i < n->nkids ? n->kids[i]->item : nil;
}

static BOOL ctrl_treeExpandable(id self, SEL _cmd, id ov, id item) {
    DOC_OR_RETURN(NO);
    FNode *n = item_node(d, item);
    return item && n && n->is_dir;
}

static id g_icon_folder, g_icon_doc;

static id make_icon(const char *sym, const char *col) {
    id img = symbol(sym, "");
    id cfg = send1(C("NSImageSymbolConfiguration"), "configurationWithHierarchicalColor:", color(col));
    id size = MSG(id, double, double)(C("NSImageSymbolConfiguration"), S("configurationWithPointSize:weight:"), 13, 0);
    img = send1(img, "imageWithSymbolConfiguration:", send1(cfg, "configurationByApplyingConfiguration:", size));
    id att = alloc_init("NSTextAttachment");
    send1(att, "setImage:", img);
    CGSize sz = MSG(CGSize)(img, S("size"));
    MSG(void, CGRect)(att, S("setBounds:"), (CGRect){{0, -3}, sz});
    id s = send1(C("NSAttributedString"), "attributedStringWithAttachment:", att);
    release(att);
    return send(s, "retain");
}

static id ctrl_treeValue(id self, SEL _cmd, id ov, id col, id item) {
    DOC_OR_RETURN(nil);
    FNode *n = item ? MSG(void *)(item, S("pointerValue")) : NULL;
    if (!n) return nil;
    if (!g_icon_folder) {
        g_icon_folder = make_icon("folder.fill", "systemBlueColor");
        g_icon_doc = make_icon("doc.text", "secondaryLabelColor");
    }
    int cur = !n->is_dir && d->path_nfc && !strcmp(n->path, d->path_nfc);
    id m = send1(send(C("NSMutableAttributedString"), "alloc"), "initWithAttributedString:", n->is_dir ? g_icon_folder : g_icon_doc);
    id ps = alloc_init("NSMutableParagraphStyle");
    sendL(ps, "setLineBreakMode:", 4);
    id tab = MSG(id, long, double, id)(send(C("NSTextTab"), "alloc"), S("initWithTextAlignment:location:options:"), 0, 22,
                                       send(C("NSDictionary"), "dictionary"));
    id tabs[1] = {tab};
    send1(ps, "setTabStops:", array(tabs, 1));
    release(tab);
    id font = MSG(id, double, double)(C("NSFont"), S("systemFontOfSize:weight:"), 13, cur ? 0.23 : 0);
    id keys[] = {NSFontAttributeName, NSForegroundColorAttributeName};
    id vals[] = {font, cur ? accent_color() : color("labelColor")};
    id text = send2(send(C("NSAttributedString"), "alloc"), "initWithString:attributes:", concat(NSS("\t"), NSS(n->name)),
                    dict(keys, vals, 2));
    send1(m, "appendAttributedString:", text);
    release(text);
    MSG(void, id, id, NSRange)(m, S("addAttribute:value:range:"), NSParagraphStyleAttributeName, ps, (NSRange){0, slen(send(m, "string"))});
    release(ps);
    return send(m, "autorelease");
}

static BOOL ctrl_treeShouldSelect(id self, SEL _cmd, id ov, id item) { return NO; }
static BOOL ctrl_treeShouldEdit(id self, SEL _cmd, id ov, id col, id item) { return NO; }

static void open_tree_row(Doc *d, long row) {
    FNode *n = node_at_row(d, row);
    if (!n) return;
    if (n->is_dir) send1(d->tree, is_expanded(d, n) ? "collapseItem:" : "expandItem:", n->item);
    else open_in_window(d, n->path);
}

static void ctrl_treeClicked(id self, SEL _cmd, id sender) {
    DOC_OR_RETURN();
    open_tree_row(d, getL(d->tree, "clickedRow"));
}

static void ctrl_rescanTimer(id self, SEL _cmd, id arg) {
    DOC_OR_RETURN();
    rescan_folder(d);
}

/* ---- file actions (explorer header buttons and context menu) ---- */

static FNode *menu_node(Doc *d, id sender) {
    if (!MSG(BOOL, Class)(sender, S("isKindOfClass:"), objc_getClass("NSMenuItem"))) return NULL;
    return node_at_row(d, getL(d->tree, "clickedRow"));
}

/* Where new items go: the right-clicked folder (or its parent), else the
   current document's folder, else the root. */
static char *target_dir(Doc *d, FNode *n) {
    const char *base = n ? n->path : in_folder(d, d->path_nfc) ? d->path_nfc : d->root->path;
    char *dir = strdup(base);
    if (!(n ? n->is_dir : !in_folder(d, d->path_nfc))) *strrchr(dir, '/') = 0;
    return dir;
}

static id ask_name(const char *msg, const char *info, const char *initial, const char *ok) {
    id a = alloc_init("NSAlert");
    send1(a, "setMessageText:", NSS(msg));
    send1(a, "setInformativeText:", NSS(info));
    send1(a, "addButtonWithTitle:", NSS(ok));
    send1(a, "addButtonWithTitle:", NSS(T("取消")));
    id f = MSG(id, CGRect)(send(C("NSTextField"), "alloc"), S("initWithFrame:"), (CGRect){{0, 0}, {300, 24}});
    send1(f, "setStringValue:", NSS(initial));
    send1(a, "setAccessoryView:", f);
    send(a, "layout");
    send1(send(a, "window"), "setInitialFirstResponder:", f);
    id v = getL(a, "runModal") == 1000 ? send(send(send(f, "stringValue"), "copy"), "autorelease") : nil;
    release(f);
    release(a);
    if (v) v = send1(v, "stringByTrimmingCharactersInSet:", send(C("NSCharacterSet"), "whitespaceAndNewlineCharacterSet"));
    return v;
}

static int valid_name(const char *n) {
    return n[0] && n[0] != '.' && !strchr(n, '/') && !strchr(n, ':');
}

static void unique_name(char *out, size_t sz, const char *dir, const char *stem, const char *ext) {
    snprintf(out, sz, "%s%s", stem, ext);
    char full[PATH_MAX];
    snprintf(full, sizeof full, "%s/%s", dir, out);
    for (int k = 2; access(full, F_OK) == 0; k++) {
        snprintf(out, sz, "%s %d%s", stem, k, ext);
        snprintf(full, sizeof full, "%s/%s", dir, out);
    }
}

static void fs_error(const char *msg, id err) {
    run_alert(msg, err ? UTF8(send(err, "localizedDescription")) : NULL, T("好"), NULL, NULL);
}

/* Creates `name` (".md" added if missing) in dir; returns the new path or NULL. */
static char *fs_new_file(Doc *d, const char *dir, const char *name) {
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/%s%s", dir, name, has_ext(name, MD_EXTS) ? "" : ".md");
    if (access(path, F_OK) == 0) {
        fs_error(T("已存在同名文件。"), nil);
        return NULL;
    }
    if (!write_file(path, "", 0)) {
        fs_error(T("无法创建文件。"), nil);
        return NULL;
    }
    rescan_folder(d);
    return nfc(path);
}

static char *fs_new_folder(Doc *d, const char *dir, const char *name) {
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    if (mkdir(path, 0755) != 0) {
        fs_error(access(path, F_OK) == 0 ? T("已存在同名文件夹。") : T("无法创建文件夹。"), nil);
        return NULL;
    }
    rescan_folder(d);
    reveal_path(d, path);
    return nfc(path);
}

/* After `from` moved to `to` (or was deleted when to == NULL), fix open documents. */
static void retarget_docs(const char *from, const char *to) {
    for (Doc *o = g_docs; o; o = o->next) {
        if (!o->path_nfc || !under(o->path_nfc, from)) continue;
        if (to) {
            char np[PATH_MAX];
            snprintf(np, sizeof np, "%s%s", to, o->path_nfc + strlen(from));
            set_path(o, NSS(np));
            if (o->loaded) load_preview_shell(o);
        } else {
            set_path(o, nil);
            o->dirty = 1; /* the text is still here, now unsaved */
        }
        update_title(o);
    }
}

static int fs_rename(Doc *d, FNode *n, const char *newname) {
    char dir[PATH_MAX], np[PATH_MAX];
    snprintf(dir, sizeof dir, "%s", n->path);
    *strrchr(dir, '/') = 0;
    snprintf(np, sizeof np, "%s/%s", dir, newname);
    if (!strcmp(np, n->path)) return 1;
    if (access(np, F_OK) == 0 && strcasecmp(np, n->path)) {
        fs_error(T("已存在同名项目。"), nil);
        return 0;
    }
    id err = nil;
    if (!MSG(BOOL, id, id, id *)(send(C("NSFileManager"), "defaultManager"), S("moveItemAtPath:toPath:error:"),
                                 NSS(n->path), NSS(np), &err)) {
        fs_error(T("无法重命名。"), err);
        return 0;
    }
    char *from = strdup(n->path), *to = nfc(np);
    retarget_docs(from, to);
    rescan_folder(d); /* frees n */
    reveal_path(d, to);
    free(from);
    free(to);
    return 1;
}

static void ctrl_filesNewFile(id self, SEL _cmd, id sender) {
    DOC_OR_RETURN();
    if (!d->root) return;
    char *dir = target_dir(d, menu_node(d, sender)), def[NAME_MAX + 1], info[PATH_MAX + 32];
    unique_name(def, sizeof def, dir, T("未命名"), ".md");
    snprintf(info, sizeof info, T("位置：%s"), strrchr(dir, '/') + 1);
    id name = ask_name(T("新建 Markdown 文件"), info, def, T("创建"));
    if (name && valid_name(UTF8(name))) {
        char *p = fs_new_file(d, dir, UTF8(name));
        if (p) open_in_window(d, p);
        free(p);
    }
    free(dir);
}

static void ctrl_filesNewFolder(id self, SEL _cmd, id sender) {
    DOC_OR_RETURN();
    if (!d->root) return;
    char *dir = target_dir(d, menu_node(d, sender)), def[NAME_MAX + 1], info[PATH_MAX + 32];
    unique_name(def, sizeof def, dir, T("新建文件夹"), "");
    snprintf(info, sizeof info, T("位置：%s"), strrchr(dir, '/') + 1);
    id name = ask_name(T("新建文件夹"), info, def, T("创建"));
    if (name && valid_name(UTF8(name))) free(fs_new_folder(d, dir, UTF8(name)));
    free(dir);
}

static void ctrl_filesRename(id self, SEL _cmd, id sender) {
    DOC_OR_RETURN();
    FNode *n = menu_node(d, sender);
    if (!n) return;
    char info[PATH_MAX + 32];
    snprintf(info, sizeof info, T("将“%s”重命名为："), n->name);
    id name = ask_name(T("重命名"), info, n->name, T("重命名"));
    if (name && valid_name(UTF8(name))) fs_rename(d, n, UTF8(name));
}

static void ctrl_filesReveal(id self, SEL _cmd, id sender) {
    DOC_OR_RETURN();
    FNode *n = menu_node(d, sender);
    if (!n) return;
    id urls[1] = {file_url(NSS(n->path))};
    send1(send(C("NSWorkspace"), "sharedWorkspace"), "activateFileViewerSelectingURLs:", array(urls, 1));
}

static void ctrl_filesTrash(id self, SEL _cmd, id sender) {
    DOC_OR_RETURN();
    FNode *n = menu_node(d, sender);
    if (!n) return;
    char msg[PATH_MAX + 64];
    snprintf(msg, sizeof msg, T("要将“%s”移到废纸篓吗？"), n->name);
    if (run_alert(msg, T("之后可以在废纸篓中找回。"), T("移到废纸篓"), T("取消"), NULL) != 1000) return;
    id err = nil;
    if (!MSG(BOOL, id, id *, id *)(send(C("NSFileManager"), "defaultManager"), S("trashItemAtURL:resultingItemURL:error:"),
                                   file_url(NSS(n->path)), NULL, &err)) {
        fs_error(T("无法移到废纸篓。"), err);
        return;
    }
    char *from = strdup(n->path);
    retarget_docs(from, NULL);
    rescan_folder(d);
    free(from);
}

static void ctrl_filesCollapse(id self, SEL _cmd, id sender) {
    DOC_OR_RETURN();
    MSG(void, id, BOOL)(d->tree, S("collapseItem:collapseChildren:"), nil, YES);
}

/* ------------------------------------------------------------------ */
/* toolbar                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *ident, *label, *sym, *action, *tip;
} ToolDef;

static const ToolDef TOOLS[] = {
    {"outline", N_("侧边栏"), "sidebar.left", "toggleOutline:", N_("显示/隐藏侧边栏")},
    {"bold", N_("粗体"), "bold", "fmtBold:", N_("粗体")},
    {"italic", N_("斜体"), "italic", "fmtItalic:", N_("斜体")},
    {"strike", N_("删除线"), "strikethrough", "fmtStrike:", N_("删除线")},
    {"code", N_("行内代码"), "chevron.left.forwardslash.chevron.right", "fmtCode:", N_("行内代码")},
    {"heading", N_("标题"), "number", NULL, N_("标题")},
    {"link", N_("链接"), "link", "fmtLink:", N_("链接")},
    {"image", N_("图片"), "photo", "fmtImage:", N_("插入图片")},
    {"ul", N_("无序列表"), "list.bullet", "fmtUL:", N_("无序列表")},
    {"ol", N_("有序列表"), "list.number", "fmtOL:", N_("有序列表")},
    {"task", N_("任务列表"), "checklist", "fmtTask:", N_("任务列表")},
    {"quote", N_("引用"), "text.quote", "fmtQuote:", N_("引用")},
    {"codeblock", N_("代码块"), "curlybraces", "fmtCodeBlock:", N_("代码块")},
    {"table", N_("表格"), "tablecells", "fmtTable:", N_("插入表格…")},
    {NULL, NULL, NULL, NULL, NULL},
};

static id toolbar_ids(void) {
    id ids[32];
    int n = 0;
    ids[n++] = NSS("outline");
    ids[n++] = NSS("NSToolbarSpaceItem");
    for (int i = 1; TOOLS[i].ident; i++) ids[n++] = NSS(TOOLS[i].ident);
    ids[n++] = NSS("NSToolbarFlexibleSpaceItem");
    ids[n++] = NSS("mode");
    return array(ids, (unsigned long)n);
}

static id menu_item(id menu, const char *title, const char *action, const char *key, unsigned long mods, long tag) {
    id it = MSG(id, id, SEL, id)(send(C("NSMenuItem"), "alloc"), S("initWithTitle:action:keyEquivalent:"), NSS(title),
                                 action ? S(action) : (SEL)0, NSS(key ? key : ""));
    if (mods) sendL(it, "setKeyEquivalentModifierMask:", (long)mods);
    sendL(it, "setTag:", tag);
    send1(menu, "addItem:", it);
    release(it);
    return it;
}

static id tool_tip(const char *label, const char *action, long tag);

static id ctrl_toolbarItem(id self, SEL _cmd, id tb, id ident, BOOL flag) {
    Doc *d = DOC(self);
    const char *name = UTF8(ident);
    if (!strcmp(name, "mode")) {
        id imgs[3] = {symbol("doc.plaintext", T("编辑器")), symbol("rectangle.split.2x1", T("分栏")), symbol("eye", T("预览"))};
        id seg = MSG(id, id, unsigned long, id, SEL)(C("NSSegmentedControl"),
                                                     S("segmentedControlWithImages:trackingMode:target:action:"),
                                                     array(imgs, 3), 0, self, S("modeSegment:"));
        static const char *const tips[3] = {N_("仅编辑器"), N_("分栏"), N_("仅预览（阅读模式）")};
        for (int k = 0; k < 3; k++) MSG(void, id, long)(seg, S("setToolTip:forSegment:"), tool_tip(tips[k], "setViewMode:", k), k);
        if (d) sendL(seg, "setSelectedSegment:", d->mode);
        if (d) d->seg = seg;
        id item = send(send1(send(C("NSToolbarItem"), "alloc"), "initWithItemIdentifier:", ident), "autorelease");
        send1(item, "setView:", seg);
        send1(item, "setLabel:", NSS(T("视图")));
        return item;
    }
    for (int i = 0; TOOLS[i].ident; i++) {
        if (strcmp(name, TOOLS[i].ident)) continue;
        const ToolDef *t = &TOOLS[i];
        id item;
        if (!t->action) {
            item = send(send1(send(C("NSMenuToolbarItem"), "alloc"), "initWithItemIdentifier:", ident), "autorelease");
            id menu = send1(send(C("NSMenu"), "alloc"), "initWithTitle:", NSS(T("标题")));
            static const char *names[] = {N_("正文"), N_("标题 1"), N_("标题 2"), N_("标题 3"), N_("标题 4"), N_("标题 5"), N_("标题 6")};
            for (int k = 1; k <= 7; k++) {
                id it = menu_item(menu, T(names[k % 7]), "fmtHeading:", NULL, 0, k % 7);
                send1(it, "setTarget:", self);
            }
            send1(item, "setMenu:", menu);
            release(menu);
            sendB(item, "setShowsIndicator:", YES);
        } else {
            item = send(send1(send(C("NSToolbarItem"), "alloc"), "initWithItemIdentifier:", ident), "autorelease");
            send1(item, "setTarget:", self);
            MSG(void, SEL)(item, S("setAction:"), S(t->action));
            sendB(item, "setBordered:", YES);
        }
        id img = symbol(t->sym, t->label);
        int fk = -1;
        for (int k = 0; k < 4 && t->action; k++)
            if (!strcmp(t->action, FMT_ACTIONS[k])) fk = k;
        if (fk >= 0) {
            /* bold / italic / … are toggles: a one-segment control shows them pressed,
               drawn like the selected view mode next to them */
            id imgs[1] = {img};
            id btn = MSG(id, id, unsigned long, id, SEL)(C("NSSegmentedControl"),
                                                         S("segmentedControlWithImages:trackingMode:target:action:"),
                                                         array(imgs, 1), 1 /* select any */, self, S(t->action));
            MSG(void, double, long)(btn, S("setWidth:forSegment:"), 32, 0);
            MSG(void, id, long)(btn, S("setToolTip:forSegment:"), tool_tip(t->tip, t->action, 0), 0);
            send1(item, "setView:", btn);
            id mf = MSG(id, id, SEL, id)(send(C("NSMenuItem"), "alloc"), S("initWithTitle:action:keyEquivalent:"), NSS(T(t->label)),
                                         S(t->action), NSS(""));
            send1(mf, "setTarget:", self);
            send1(item, "setMenuFormRepresentation:", mf);
            release(mf);
            if (d && flag) { /* retained: the button outlives its item if the toolbar is customized */
                release(d->fmt_btn[fk]);
                d->fmt_btn[fk] = send(btn, "retain");
                update_format_state(d);
            }
        }
        if (img) send1(item, "setImage:", img);
        send1(item, "setLabel:", NSS(T(t->label)));
        send1(item, "setPaletteLabel:", NSS(T(t->label)));
        send1(item, "setToolTip:", tool_tip(t->tip, t->action, 0));
        return item;
    }
    return nil;
}

static id ctrl_toolbarDefault(id self, SEL _cmd, id tb) { return toolbar_ids(); }

static id ctrl_toolbarAllowed(id self, SEL _cmd, id tb) {
    id m = send(toolbar_ids(), "mutableCopy");
    send1(m, "addObject:", NSS("NSToolbarSpaceItem"));
    return send(m, "autorelease");
}

static id make_toolbar(Doc *d) {
    id tb = send1(send(C("NSToolbar"), "alloc"), "initWithIdentifier:", NSS("MDEditorToolbar"));
    send1(tb, "setDelegate:", d->ctrl);
    sendL(tb, "setDisplayMode:", 2);
    sendB(tb, "setAllowsUserCustomization:", YES);
    sendB(tb, "setAutosavesConfiguration:", YES);
    return send(tb, "autorelease");
}

/* ------------------------------------------------------------------ */
/* controller methods                                                 */
/* ------------------------------------------------------------------ */


static BOOL ctrl_windowShouldClose(id self, SEL _cmd, id sender) {
    DOC_OR_RETURN(YES);
    return confirm_close(d) ? YES : NO;
}

/* ---- Handoff (Mac → iPad) ----
   A document is offered to the user's other devices as activity
   "local.mdeditor.document" with userInfo {path or url, line, v}:
   - path: for a file in iCloud Drive, the part after ".../Library/Mobile Documents/"
     (real path, not percent-encoded);
   - url: for a document opened from the web and not saved locally yet, the
     http(s) address it was downloaded from (after raw_url);
   line is the 0-based source line at the top of the window (fractional), v = 1.
   Only the key window's activity is current; other documents are not offered. */

#define HANDOFF_TYPE "local.mdeditor.document"

/* "com~apple~CloudDocs/笔记/a.md" for a file in iCloud Drive, else nil */
static id icloud_rel_path(id path) {
    if (!path) return nil;
    const char *p = UTF8(send(path, "stringByResolvingSymlinksInPath"));
    const char *k = strstr(p, "/Library/Mobile Documents/");
    if (!k || !k[26]) return nil;
    return NSS(k + 26);
}

/* the 0-based source line at the top of whatever the window shows */
static double handoff_line(Doc *d) {
    if (d->mode == MODE_PREVIEW) return d->pv_top;
    double frac;
    long total;
    int bottom;
    return (double)editor_top_line(d, 0, &frac, &total, &bottom) + frac;
}

/* what the window offers: its iCloud path ("path"), its web address ("url"), or nil */
static id handoff_target(Doc *d, const char **key) {
    if (d->path) {
        *key = "path";
        return icloud_rel_path(d->path);
    }
    *key = "url";
    return d->remote && !d->downloading ? d->remote : nil;
}

static void handoff_fill(Doc *d) {
    const char *key;
    id target = d->activity ? handoff_target(d, &key) : nil;
    if (!target) return;
    id keys[3] = {NSS(key), NSS("line"), NSS("v")};
    id vals[3] = {target, num_d(handoff_line(d)), num_l(1)};
    send1(d->activity, "setUserInfo:", dict(keys, vals, 3));
    sendB(d->activity, "setNeedsSave:", YES);
}

/* (re)create or drop the window's activity after its file changed; current if the window is key */
static void handoff_update(Doc *d) {
    const char *key;
    if (!handoff_target(d, &key)) {
        if (d->activity) {
            send(d->activity, "invalidate");
            release(d->activity);
            d->activity = nil;
        }
        return;
    }
    if (!d->activity) {
        d->activity = send1(send(C("NSUserActivity"), "alloc"), "initWithActivityType:", NSS(HANDOFF_TYPE));
        sendB(d->activity, "setEligibleForHandoff:", YES);
        sendB(d->activity, "setEligibleForSearch:", NO);
        sendB(d->activity, "setEligibleForPublicIndexing:", NO);
    }
    send1(d->activity, "setTitle:", d->path ? send(d->path, "lastPathComponent") : remote_name(d));
    handoff_fill(d);
    if (getB(d->window, "isKeyWindow")) send(d->activity, "becomeCurrent");
}

static void ctrl_handoffTimer(id self, SEL _cmd, id arg) {
    DOC_OR_RETURN();
    d->handoff_pending = 0;
    handoff_fill(d);
}

/* the reading position moved: update at most every 0.5 s */
static void handoff_scrolled(Doc *d) {
    if (!d->activity || d->handoff_pending) return;
    d->handoff_pending = 1;
    id modes[1] = {NSRunLoopCommonModes};
    MSG(void, SEL, id, double, id)(d->ctrl, S("performSelector:withObject:afterDelay:inModes:"), S("handoffTimer:"), nil, 0.5, array(modes, 1));
}

static void ctrl_windowDidBecomeKey(id self, SEL _cmd, id note) {
    DOC_OR_RETURN();
    if (d->activity) {
        handoff_fill(d);
        send(d->activity, "becomeCurrent");
    }
}

static void ctrl_windowWillClose(id self, SEL _cmd, id note) {
    DOC_OR_RETURN();
    if (d->activity) {
        send(d->activity, "invalidate");
        release(d->activity);
        d->activity = nil;
    }
    doc_destroy(d);
}

static void find_text_changed(Doc *d);

static void ctrl_textDidChange(id self, SEL _cmd, id note) {
    DOC_OR_RETURN();
    d->ls_valid = 0;
    if (!d->dirty) {
        d->dirty = 1;
        sendB(d->window, "setDocumentEdited:", YES);
    }
    if (slen(text_of(d)) < 300000) highlight_doc(d);
    schedule_render(d, 0.12);
    find_text_changed(d);
}

static void ctrl_renderTimer(id self, SEL _cmd, id arg) {
    DOC_OR_RETURN();
    if (getB(d->tv, "hasMarkedText")) {
        schedule_render(d, 0.3);
        return;
    }
    if (slen(text_of(d)) >= 300000) highlight_doc(d);
    render_doc(d);
}

static void ctrl_selectionChanged(id self, SEL _cmd, id note) {
    DOC_OR_RETURN();
    update_status(d);
    update_format_state(d);
    /* mirror the selection in the preview, at most every 30 ms while dragging */
    if (d->sel_from_preview || d->sel_pending || d->mode != MODE_SPLIT || !d->loaded) return;
    d->sel_pending = 1;
    id modes[1] = {NSRunLoopCommonModes};
    MSG(void, SEL, id, double, id)(self, S("performSelector:withObject:afterDelay:inModes:"), S("selSyncTimer:"), nil, 0.03,
                                   array(modes, 1));
}

static void ctrl_selSyncTimer(id self, SEL _cmd, id arg) {
    DOC_OR_RETURN();
    d->sel_pending = 0;
    if (d->mode == MODE_SPLIT) push_selection(d);
}

static BOOL ctrl_doCommand(id self, SEL _cmd, id tv, SEL cmd) {
    DOC_OR_RETURN(NO);
    if (cmd == S("insertNewline:")) return handle_newline(d);
    if (cmd == S("insertTab:")) return handle_tab(d, 1);
    if (cmd == S("insertBacktab:")) return handle_tab(d, 0);
    return NO;
}

static long ctrl_numberOfRows(id self, SEL _cmd, id table) {
    DOC_OR_RETURN(0);
    return d->nheads;
}

static id ctrl_objectValue(id self, SEL _cmd, id table, id col, long row) {
    DOC_OR_RETURN(nil);
    if (row < 0 || row >= d->nheads) return nil;
    int lvl = d->heads[row].level;
    char buf[1024];
    snprintf(buf, sizeof buf, "%*s%s", (lvl - 1) * 3, "", d->heads[row].text);
    int active = row == d->head_rs.active;
    id font = MSG(id, double, double)(C("NSFont"), S("systemFontOfSize:weight:"), lvl <= 2 ? 13 : 12,
                                      lvl == 1 ? 0.4 : lvl == 2 || active ? 0.23 : 0);
    id ps = alloc_init("NSMutableParagraphStyle");
    sendL(ps, "setLineBreakMode:", 4);
    id keys[] = {NSFontAttributeName, NSForegroundColorAttributeName, NSParagraphStyleAttributeName};
    id vals[] = {font, active ? accent_color() : color(lvl <= 2 ? "labelColor" : "secondaryLabelColor"), ps};
    id str = send2(send(C("NSAttributedString"), "alloc"), "initWithString:attributes:", NSS(buf), dict(keys, vals, 3));
    release(ps);
    return send(str, "autorelease");
}

static BOOL ctrl_shouldEdit(id self, SEL _cmd, id table, id col, long row) { return NO; }
static BOOL ctrl_shouldSelectRow(id self, SEL _cmd, id table, long row) { return NO; } /* click = navigate */

static void ctrl_outlineClicked(id self, SEL _cmd, id sender) {
    DOC_OR_RETURN();
    long row = getL(d->table, "clickedRow");
    if (row >= 0 && row < d->nheads) go_to_line(d, d->heads[row].line);
}

static void ctrl_editorScrolled(id self, SEL _cmd, id note) {
    DOC_OR_RETURN();
    if (d->from_preview) return;                         /* we are following the preview */
    if (d->live_resize || getB(d->window, "inLiveResize")) return; /* synced once when the resize ends */
    if (d->loaded && g_sync && d->mode == MODE_SPLIT) sync_preview(d);
    follow_editor(d);
    handoff_scrolled(d);
}

/* ---- live resize ----
   Re-wrapping a long document on every resize step is what makes dragging the
   window edge slow (NSTextView recomputes the layout height and scrolls to the
   caret each time). While the user drags, keep the wrap width and re-wrap at
   most every 0.1 s, always keeping the same line at the top. */

static void relayout_editor(Doc *d) {
    id tc = send(d->tv, "textContainer");
    CGSize sz = MSG(CGSize)(tc, S("containerSize"));
    CGSize inset = MSG(CGSize)(d->tv, S("textContainerInset"));
    double w = getRect(d->tv, "frame").size.width - 2 * inset.width;
    if (w > 0 && (w - sz.width > 0.5 || sz.width - w > 0.5))
        MSG(void, CGSize)(tc, S("setContainerSize:"), (CGSize){w, sz.height});
    scroll_editor_to(d, d->resize_top, d->resize_bottom);
}

static void ctrl_willStartLiveResize(id self, SEL _cmd, id note) {
    DOC_OR_RETURN();
    double frac;
    long total;
    d->resize_top = (double)editor_top_line(d, 0, &frac, &total, &d->resize_bottom) + frac;
    sendB(send(d->tv, "textContainer"), "setWidthTracksTextView:", NO);
    d->live_resize = 1;
}

static void ctrl_relayoutTimer(id self, SEL _cmd, id arg) {
    DOC_OR_RETURN();
    d->relayout_pending = 0;
    if (d->live_resize && d->mode != MODE_PREVIEW) relayout_editor(d);
}

static void ctrl_windowDidResize(id self, SEL _cmd, id note) {
    DOC_OR_RETURN();
    if (!d->live_resize || d->relayout_pending) return;
    d->relayout_pending = 1; /* throttle, not debounce: keeps re-wrapping while dragging */
    id modes[1] = {NSRunLoopCommonModes};
    MSG(void, SEL, id, double, id)(self, S("performSelector:withObject:afterDelay:inModes:"), S("relayoutTimer:"), nil, 0.1,
                                   array(modes, 1));
}

static void ctrl_didEndLiveResize(id self, SEL _cmd, id note) {
    DOC_OR_RETURN();
    if (d->live_resize) {
        d->live_resize = 0;
        relayout_editor(d);
        sendB(send(d->tv, "textContainer"), "setWidthTracksTextView:", YES);
        scroll_editor_to(d, d->resize_top, d->resize_bottom);
    }
    if (d->loaded && g_sync && d->mode == MODE_SPLIT) sync_preview(d);
    follow_editor(d);
}

static void push_style(Doc *d);

static void ctrl_didFinishNavigation(id self, SEL _cmd, id web, id nav) {
    DOC_OR_RETURN();
    d->loaded = 1;
    push_style(d); /* the settings may have changed while the page was loading */
    push_preview(d);
    if (d->has_goto) { /* a Handoff reading position that arrived before the preview */
        d->has_goto = 0;
        preview_to(d, d->goto_line, 0);
    }
}

static void ctrl_webProcessTerminated(id self, SEL _cmd, id web) {
    DOC_OR_RETURN();
    load_preview_shell(d);
}

static void open_link(Doc *d, id href) {
    id url = send1(C("NSURL"), "URLWithString:", href);
    if (!url) return;
    const char *scheme = UTF8(send(send(url, "scheme"), "lowercaseString"));
    id ws = send(C("NSWorkspace"), "sharedWorkspace");
    if ((!strcmp(scheme, "http") || !strcmp(scheme, "https")) && has_ext(UTF8(send(url, "path")), MD_EXTS)) {
        open_remote(raw_url(url)); /* another Markdown file: read it here */
    } else if (!strcmp(scheme, "http") || !strcmp(scheme, "https") || !strcmp(scheme, "mailto")) {
        send1(ws, "openURL:", url);
    } else if (!strcmp(scheme, "file")) {
        const char *path = UTF8(send(url, "path"));
        if (has_ext(path, MD_EXTS)) {
            if (access(path, R_OK) == 0) open_path(path);
            else {
                char msg[1200];
                snprintf(msg, sizeof msg, T("找不到文件“%s”。"), path);
                run_alert(msg, NULL, T("好"), NULL, NULL);
            }
        } else if (access(path, F_OK) == 0) {
            id urls[1] = {url};
            send1(ws, "activateFileViewerSelectingURLs:", array(urls, 1));
        }
    }
}

static void toggle_task(Doc *d, long line) {
    id s = text_of(d);
    ensure_lines(d);
    if (line < 0 || line >= d->nls) return;
    unsigned long ls = doc_line_start(d, line);
    NSRange lr = MSG(NSRange, NSRange)(s, S("lineRangeForRange:"), (NSRange){ls, 0});
    const char *u = UTF8(substr(s, lr));
    int box = md_task_offset(u);
    if (box < 0) return;
    replace_text(d, (NSRange){lr.location + (unsigned long)box, 1}, NSS(u[box] == ' ' ? "x" : " "));
}

static int map_preview_selection(Doc *d, id text, long line, long end_line, long occ, NSRange *out);

static void ctrl_scriptMessage(id self, SEL _cmd, id ucc, id msg) {
    DOC_OR_RETURN();
    id body = send(msg, "body");
    if (!MSG(BOOL, Class)(body, S("isKindOfClass:"), objc_getClass("NSDictionary"))) return;
    const char *type = UTF8(send1(body, "objectForKey:", NSS("type")));
    if (!strcmp(type, "task")) toggle_task(d, getL(send1(body, "objectForKey:", NSS("line")), "integerValue"));
    else if (!strcmp(type, "link")) open_link(d, send1(body, "objectForKey:", NSS("href")));
    else if (!strcmp(type, "select") && d->mode != MODE_EDITOR) {
        NSRange r;
        if (map_preview_selection(d, send1(body, "objectForKey:", NSS("text")),
                                  getL(send1(body, "objectForKey:", NSS("line")), "integerValue"),
                                  getL(send1(body, "objectForKey:", NSS("endLine")), "integerValue"),
                                  getL(send1(body, "objectForKey:", NSS("occ")), "integerValue"), &r)) {
            d->sel_from_preview = 1;
            MSG(void, NSRange)(d->tv, S("setSelectedRange:"), r);
            d->sel_from_preview = 0;
            d->pv_sel = 1;
        }
    } else if (!strcmp(type, "scroll") && d->mode != MODE_EDITOR) {
        long line = getL(send1(body, "objectForKey:", NSS("line")), "integerValue");
        int bottom = getB(send1(body, "objectForKey:", NSS("bottom")), "boolValue");
        d->pv_top = getD(send1(body, "objectForKey:", NSS("top")), "doubleValue");
        handoff_scrolled(d);
        d->pv_bottom = bottom;
        set_active_heading(d, line < 0 && !bottom ? -1 : heading_for_line(d, line, bottom));
        if (d->mode == MODE_SPLIT && g_sync) scroll_editor_to(d, d->pv_top, bottom);
    }
}

static BOOL ctrl_validateMenuItem(id self, SEL _cmd, id item) {
    DOC_OR_RETURN(NO);
    SEL a = MSG(SEL)(item, S("action"));
    long state = -1;
    if (a == S("setViewMode:")) state = getL(item, "tag") == d->mode;
    else if (a == S("toggleOutline:")) state = d->outline;
    else if (a == S("toggleSync:")) state = g_sync;
    for (int k = 0; k < 4; k++) {
        unsigned long fa, fb;
        if (a == S(FMT_ACTIONS[k])) state = format_span(d, FMT_KINDS[k], sel_range(d), &fa, &fb, NULL);
    }
    if (state >= 0) sendL(item, "setState:", state);
    if (a == S("toggleSync:")) return d->mode == MODE_SPLIT;
    if (a == S("filesRename:") || a == S("filesReveal:") || a == S("filesTrash:"))
        return getL(d->tree, "clickedRow") >= 0;
    if (d->mode == MODE_PREVIEW && (a == S("fmtImage:") || a == S("fmtTable:") || a == S("fmtHR:") || a == S("fmtTOC:")))
        return NO; /* insertions need a caret; the editor is hidden in reading mode */
    return YES;
}

static BOOL ctrl_validateToolbarItem(id self, SEL _cmd, id item) {
    DOC_OR_RETURN(NO);
    SEL a = MSG(SEL)(item, S("action"));
    return !(d->mode == MODE_PREVIEW && (a == S("fmtImage:") || a == S("fmtTable:")));
}

/* ---- actions ---- */

static void ctrl_save(id self, SEL _cmd, id sender) { DOC_OR_RETURN(); doc_save(d, 0); }
static void ctrl_saveAs(id self, SEL _cmd, id sender) { DOC_OR_RETURN(); doc_save(d, 1); }

static void ctrl_revert(id self, SEL _cmd, id sender) {
    DOC_OR_RETURN();
    if (!d->path) return;
    if (d->dirty && run_alert(T("要复原到上次存储的版本吗？"), T("当前的更改将会丢失。"), T("复原"), T("取消"), NULL) != 1000) return;
    id p = send(d->path, "retain");
    doc_load(d, UTF8(p));
    release(p);
}

static void build_export_html(Doc *d, Buf *h) {
    const char *u = UTF8(text_of(d));
    MdResult r;
    md_render(u, strlen(u), 0, &r);
    const char *title = r.nheadings ? r.headings[0].text
                                    : d->path ? UTF8(send(send(d->path, "lastPathComponent"), "stringByDeletingPathExtension"))
                                              : T("未命名");
    buf_puts(h, "<!DOCTYPE html>\n<html lang=\"zh-CN\">\n<head>\n<meta charset=\"utf-8\">\n"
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
}

static void ctrl_exportHTML(id self, SEL _cmd, id sender) {
    DOC_OR_RETURN();
    static const char *const exts[] = {"html", "htm", NULL};
    id path = run_save_panel(d, "html", exts);
    if (!path) return;
    Buf h;
    buf_init(&h);
    build_export_html(d, &h);
    if (!write_file(UTF8(path), h.data, h.len)) run_alert(T("导出失败。"), T("无法写入文件。"), T("好"), NULL, NULL);
    buf_free(&h);
}

static void print_preview(Doc *d, id save_url) {
    id info = send(send(C("NSPrintInfo"), "sharedPrintInfo"), "copy");
    sendD(info, "setTopMargin:", 40);
    sendD(info, "setBottomMargin:", 40);
    sendD(info, "setLeftMargin:", 40);
    sendD(info, "setRightMargin:", 40);
    sendL(info, "setHorizontalPagination:", 1);
    sendL(info, "setVerticalPagination:", 0);
    sendB(info, "setHorizontallyCentered:", NO);
    sendB(info, "setVerticallyCentered:", NO);
    if (save_url) {
        send2(send(info, "dictionary"), "setObject:forKey:", save_url, NSPrintJobSavingURL);
        send1(info, "setJobDisposition:", NSPrintSaveJob);
    }
    id op = send1(d->web, "printOperationWithPrintInfo:", info);
    release(info);
    sendB(op, "setShowsPrintPanel:", save_url == nil);
    sendB(op, "setShowsProgressPanel:", YES);
    if (d->path) send1(op, "setJobTitle:", send(send(d->path, "lastPathComponent"), "stringByDeletingPathExtension"));
    CGRect wb = getRect(d->web, "bounds");
    if (wb.size.width < 200 || wb.size.height < 200) wb = (CGRect){{0, 0}, {800, 1000}};
    sendR(send(op, "view"), "setFrame:", wb);
    MSG(void, id, id, SEL, void *)(op, S("runOperationModalForWindow:delegate:didRunSelector:contextInfo:"), d->window,
                                   nil, (SEL)0, NULL);
}

static void ctrl_exportPDF(id self, SEL _cmd, id sender) {
    DOC_OR_RETURN();
    static const char *const exts[] = {"pdf", NULL};
    id path = run_save_panel(d, "pdf", exts);
    if (path) print_preview(d, file_url(path));
}

static void ctrl_print(id self, SEL _cmd, id sender) {
    DOC_OR_RETURN();
    print_preview(d, nil);
}

/* ---- formatting text selected in the preview (reading mode) ---- */

static int is_markup16(unsigned short c) { return c == '*' || c == '_' || c == '~' || c == '=' || c == '`' || c == '\\'; }
static int is_space16(unsigned short c) { return c == ' ' || c == '\n' || c == '\t' || c == '\r' || c == 0xA0 || c == 0x3000; }

/* Drop Markdown markup characters and collapse whitespace; idx[] maps back to the source. */
static unsigned long squash16(const unsigned short *s, unsigned long n, unsigned short *out, unsigned long *idx,
                              unsigned long base) {
    unsigned long m = 0;
    int ws = 0;
    for (unsigned long i = 0; i < n; i++) {
        unsigned short c = s[i];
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

/* Find the source range of text selected in the preview: the selection's
   block starts at source line `line`; `occ` says which occurrence of the text
   inside that block was selected. */
static int map_preview_selection(Doc *d, id text, long line, long end_line, long occ, NSRange *out) {
    ensure_lines(d);
    if (line < 0 || line >= d->nls) return 0;
    unsigned long n;
    unsigned short *c = get_chars(text_of(d), &n);
    long last = end_line > line ? end_line : line;
    if (last >= d->nls) last = d->nls - 1;
    while (last + 1 < d->nls) { /* extend to the end of the paragraph */
        unsigned long a = d->ls[last + 1], b = doc_line_end(d, last + 1);
        int blank = 1;
        for (unsigned long i = a; i < b; i++) blank &= is_space16(c[i]);
        if (blank) break;
        last++;
    }
    unsigned long a = d->ls[line], b = doc_line_end(d, last);
    unsigned long tn;
    unsigned short *t = get_chars(text, &tn);
    unsigned short *hay = malloc(sizeof *hay * (b - a + 1)), *needle = malloc(sizeof *needle * (tn + 1));
    unsigned long *idx = malloc(sizeof *idx * (b - a + 1));
    unsigned long hn = squash16(c + a, b - a, hay, idx, a);
    unsigned long nn = squash16(t, tn, needle, NULL, 0);
    unsigned long skip = 0;
    while (skip < nn && needle[skip] == ' ') skip++;
    int found = 0;
    long seen = 0;
    for (unsigned long i = 0; nn > skip && i + (nn - skip) <= hn; i++) {
        if (memcmp(hay + i, needle + skip, (nn - skip) * sizeof *hay)) continue;
        if (!found || seen <= occ) { /* the occ-th match, or the last one before it */
            out->location = idx[i];
            out->length = idx[i + nn - skip - 1] + 1 - idx[i];
            found = 1;
        }
        if (seen++ == occ) break;
    }
    free(c);
    free(t);
    free(hay);
    free(needle);
    free(idx);
    return found;
}

/* ---- editor selection → preview ----
   The preview has no character-level source map, so each end of the selection
   is located by a short anchor: a few characters of rendered text next to it
   (markup squashed out), the source line of the preview block it is in, and
   which occurrence of the anchor after that block's start it is. */

/* Where a line's text starts, after quote, list, task, heading and table markers. */
static unsigned long content_start(const unsigned short *c, unsigned long a, unsigned long b) {
    unsigned long i = a;
    for (;;) {
        while (i < b && (c[i] == ' ' || c[i] == '\t')) i++;
        if (i < b && c[i] == '>') { i++; continue; }
        break;
    }
    if (i + 1 < b && (c[i] == '-' || c[i] == '*' || c[i] == '+') && c[i + 1] == ' ') {
        i += 2;
    } else {
        unsigned long j = i;
        while (j < b && j - i < 9 && c[j] >= '0' && c[j] <= '9') j++;
        if (j > i && j + 1 < b && (c[j] == '.' || c[j] == ')') && c[j + 1] == ' ') i = j + 2;
    }
    while (i < b && c[i] == ' ') i++;
    if (i + 3 < b && c[i] == '[' && (c[i + 1] == ' ' || c[i + 1] == 'x' || c[i + 1] == 'X') && c[i + 2] == ']' && c[i + 3] == ' ')
        i += 4;
    unsigned long h = i;
    while (h < b && h - i < 6 && c[h] == '#') h++;
    if (h > i && (h == b || c[h] == ' ')) i = h;
    if (i < b && c[i] == '|') i++;
    while (i < b && c[i] == ' ') i++;
    return i;
}

/* Characters that are never part of an anchor: link brackets, table pipes, HTML, math. */
static int is_stop16(unsigned short c) { return c == '[' || c == ']' || c == '|' || c == '<' || c == '>' || c == '$'; }

/* c[q-1] is ')': if it closes a link's "](url)", the index of the ']', else 0. */
static unsigned long link_tail(const unsigned short *c, unsigned long cs, unsigned long q) {
    unsigned long j = q - 1;
    while (j > cs && c[j] != '(') j--;
    return c[j] == '(' && j > cs && c[j - 1] == ']' ? j - 1 : 0;
}

/* The preview block containing source line `line`: the greatest block start <= line. */
static long block_line(Doc *d, long line) {
    long lo = 0, hi = d->nblines - 1, ans = 0;
    while (lo <= hi) {
        long mid = (lo + hi) / 2;
        if (d->blines[mid] <= line) { ans = d->blines[mid]; lo = mid + 1; }
        else hi = mid - 1;
    }
    return ans;
}

/* Writes {line, occ, text} for the anchor c[a..b) (text null when empty); `end`
   counts the anchor ending at b itself, so occ is that match's index. */
static void put_anchor(Doc *d, Buf *js, const unsigned short *c, long line, unsigned long a, unsigned long b, int end) {
    long blk = block_line(d, line);
    unsigned long base = d->ls[blk], stop = end ? b : a;
    if (stop < base) base = stop;
    unsigned short *hay = malloc(sizeof *hay * (stop - base + 1)), *nd = malloc(sizeof *nd * (b - a + 1));
    unsigned long hn = squash16(c + base, stop - base, hay, NULL, 0), nn = squash16(c + a, b - a, nd, NULL, 0);
    long occ = 0;
    for (unsigned long i = 0; nn && i + nn <= hn; i++) occ += !memcmp(hay + i, nd, nn * sizeof *nd);
    if (end) occ--;
    buf_printf(js, "{\"line\":%ld,\"occ\":%ld,\"text\":", blk, occ < 0 ? 0 : occ);
    if (nn) {
        id str = MSG(id, const unsigned short *, unsigned long)(send(C("NSString"), "alloc"), S("initWithCharacters:length:"), nd, nn);
        js_str(js, UTF8(str));
        release(str);
    } else {
        buf_puts(js, "null");
    }
    buf_putc(js, '}');
    free(hay);
    free(nd);
}

/* Select in the preview what is selected in the editor (or clear it). */
static void push_selection(Doc *d) {
    if (!d->loaded) return;
    NSRange r = sel_range(d);
    if (!r.length) {
        if (d->pv_sel) run_js(d, "mdSelectSource(null)");
        d->pv_sel = 0;
        return;
    }
    ensure_lines(d);
    unsigned long n;
    unsigned short *c = get_chars(text_of(d), &n);
    unsigned long s0 = r.location, e0 = r.location + r.length > n ? n : r.location + r.length;
    long sl = line_of_char(d, s0), el = line_of_char(d, e0);

    /* start: the first selected character of rendered text, then up to 12 characters after it */
    unsigned long p = s0, le, cs;
    for (;;) {
        le = doc_line_end(d, sl);
        cs = content_start(c, d->ls[sl], le);
        if (p < cs) p = cs;
        while (p < le && (is_markup16(c[p]) || is_space16(c[p]) || c[p] == '[' || c[p] == '$' ||
                          (c[p] == '!' && p + 1 < le && c[p + 1] == '[')))
            p++;
        if (p < le || sl >= el) break;
        p = d->ls[++sl];
    }
    unsigned long q = p;
    for (int kept = 0; q < le && kept < 12 && !is_stop16(c[q]); q++) kept += !is_markup16(c[q]) && !is_space16(c[q]);

    /* end: the last selected character of rendered text, then up to 12 characters before it */
    long l2 = el;
    unsigned long q2 = e0, cs2;
    for (;;) {
        unsigned long le2 = doc_line_end(d, l2);
        cs2 = content_start(c, d->ls[l2], le2);
        if (q2 > le2) q2 = le2;
        while (q2 > cs2) {
            unsigned short ch = c[q2 - 1];
            unsigned long lt;
            if (is_markup16(ch) || is_space16(ch) || ch == ']' || ch == '$') q2--;
            else if (ch == ')' && (lt = link_tail(c, cs2, q2)) != 0) q2 = lt;
            else break;
        }
        if (q2 > cs2 || l2 <= sl) break;
        l2--;
        q2 = doc_line_end(d, l2);
    }
    unsigned long p2 = q2;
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
    free(c);
    d->pv_sel = 1;
}

/* In reading mode the editor is hidden: first select, in the source, the text
   the user selected in the preview, then run the formatting action on it. */
static void with_preview_selection(Doc *d, void (^action)(void)) {
    if (d->mode != MODE_PREVIEW || !d->loaded) {
        action();
        return;
    }
    void (^done)(id, id) = ^(id info, id err) {
        int alive = 0;
        for (Doc *x = g_docs; x; x = x->next) alive |= x == d;
        if (!alive) return;
        NSRange r;
        if (info && MSG(BOOL, Class)(info, S("isKindOfClass:"), objc_getClass("NSDictionary")) &&
            map_preview_selection(d, send1(info, "objectForKey:", NSS("text")),
                                  getL(send1(info, "objectForKey:", NSS("line")), "integerValue"),
                                  getL(send1(info, "objectForKey:", NSS("endLine")), "integerValue"),
                                  getL(send1(info, "objectForKey:", NSS("occ")), "integerValue"), &r)) {
            MSG(void, NSRange)(d->tv, S("setSelectedRange:"), r);
            action();
        } else {
            NSBeep();
        }
    };
    MSG(void, id, void *)(d->web, S("evaluateJavaScript:completionHandler:"), NSS("mdSelectionInfo()"), (void *)done);
}

#define FMT_ACTION(name, ...)                                                           \
    static void name(id self, SEL _cmd, id sender) {                                    \
        DOC_OR_RETURN();                                                                \
        with_preview_selection(d, ^{ __VA_ARGS__; });                                   \
        update_format_state(d); /* a toggle flips itself even if nothing changed */        \
    }

static void link_action(Doc *d);
FMT_ACTION(ctrl_fmtBold, wrap_action(d, "**", "**", T("粗体文本"), HL_STRONG))
FMT_ACTION(ctrl_fmtItalic, wrap_action(d, "*", "*", T("斜体文本"), HL_EMPH))
FMT_ACTION(ctrl_fmtStrike, wrap_action(d, "~~", "~~", T("删除线文本"), HL_STRIKE))
FMT_ACTION(ctrl_fmtMark, wrap_action(d, "==", "==", T("高亮文本"), -1))
FMT_ACTION(ctrl_fmtCode, wrap_action(d, "`", "`", "code", HL_CODE))
FMT_ACTION(ctrl_fmtLink, link_action(d))

static void link_action(Doc *d) {
    NSRange r = sel_range(d);
    id sel = substr(text_of(d), r);
    const char *u = UTF8(sel);
    if (r.length && (!strncmp(u, "http://", 7) || !strncmp(u, "https://", 8))) {
        replace_text(d, r, concat(concat(NSS(T("[链接文本](")), sel), NSS(")")));
        set_sel(d, (NSRange){r.location + 1, slen(NSS(T("链接文本")))});
        return;
    }
    id text = r.length ? sel : NSS(T("链接文本"));
    replace_text(d, r, concat(concat(NSS("["), text), NSS("](https://)")));
    set_sel(d, (NSRange){r.location + 1 + slen(text) + 2, 8});
}

static void insert_file_links(Doc *d, NSRange at, id urls) {
    Buf b;
    buf_init(&b);
    for (unsigned long i = 0; i < acount(urls); i++) {
        const char *path = UTF8(send(aget(urls, i), "path"));
        if (has_ext(path, MD_EXTS)) {
            open_path(path);
            continue;
        }
        const char *name = strrchr(path, '/');
        name = name ? name + 1 : path;
        int img = has_ext(path, IMG_EXTS);
        if (b.len) buf_putc(&b, '\n');
        buf_puts(&b, img ? "![" : "[");
        const char *dot = strrchr(name, '.');
        buf_put(&b, name, img && dot ? (size_t)(dot - name) : strlen(name));
        buf_puts(&b, "](");
        put_dest(&b, d, path);
        buf_putc(&b, ')');
    }
    if (b.len) {
        id s = NSS(buf_cstr(&b));
        replace_text(d, at, s);
        set_sel(d, (NSRange){at.location + slen(s), 0});
    }
    buf_free(&b);
}

static void ctrl_fmtImage(id self, SEL _cmd, id sender) {
    DOC_OR_RETURN();
    id panel = send(C("NSOpenPanel"), "openPanel");
    send1(panel, "setAllowedContentTypes:", content_types(IMG_EXTS));
    sendB(panel, "setAllowsMultipleSelection:", YES);
    send1(panel, "setMessage:", NSS(T("选择要插入的图片")));
    if (d->path) send1(panel, "setDirectoryURL:", file_url(send(d->path, "stringByDeletingLastPathComponent")));
    if (getL(panel, "runModal") != 1) return;
    insert_file_links(d, sel_range(d), send(panel, "URLs"));
}

static void ctrl_fmtHeading(id self, SEL _cmd, id sender) {
    DOC_OR_RETURN();
    int level = (int)getL(sender, "tag");
    with_preview_selection(d, ^{ line_op(d, LINE_HEADING, level); });
}
FMT_ACTION(ctrl_fmtQuote, line_op(d, LINE_QUOTE, 0))
FMT_ACTION(ctrl_fmtUL, line_op(d, LINE_UL, 0))
FMT_ACTION(ctrl_fmtOL, line_op(d, LINE_OL, 0))
FMT_ACTION(ctrl_fmtTask, line_op(d, LINE_TASK, 0))
FMT_ACTION(ctrl_indent, line_op(d, LINE_INDENT, 0))
FMT_ACTION(ctrl_outdent, line_op(d, LINE_OUTDENT, 0))

static void codeblock_action(Doc *d);
FMT_ACTION(ctrl_fmtCodeBlock, codeblock_action(d))

static void codeblock_action(Doc *d) {
    NSRange r = sel_range(d);
    if (r.length) {
        id s = text_of(d);
        NSRange lr = MSG(NSRange, NSRange)(s, S("lineRangeForRange:"), r);
        id blk = substr(s, lr);
        if (!MSG(BOOL, id)(blk, S("hasSuffix:"), NSS("\n"))) blk = concat(blk, NSS("\n"));
        replace_text(d, lr, concat(concat(NSS("```\n"), blk), NSS("```\n")));
        set_sel(d, (NSRange){lr.location + 3, 0});
        return;
    }
    insert_block(d, "```\n\n```\n", 3, 0);
}

enum { TABLE_MAX_COLS = 30, TABLE_MAX_ROWS = 200 };

/* A table with a header row ("列 1" …) and `rows` empty body rows; the first header cell is selected. */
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
    char first[64]; /* select the first header cell's text, whatever the language */
    snprintf(first, sizeof first, T("| 列 %ld "), 1L);
    insert_block(d, buf_cstr(&b), 2, (long)slen(NSS(first)) - 3);
    buf_free(&b);
}

static id g_table_alert; /* the open "插入表格" sheet, if any */

/* A number field with a stepper; the two keep each other in sync. */
static id table_field(id view, const char *label, double y, long value, long max) {
    id l = send1(C("NSTextField"), "labelWithString:", NSS(label));
    sendR(l, "setFrame:", (CGRect){{0, y + 3}, {110, 17}});
    sendL(l, "setAlignment:", 1); /* right */
    send1(view, "addSubview:", l);
    id f = MSG(id, CGRect)(send(C("NSTextField"), "alloc"), S("initWithFrame:"), (CGRect){{118, y}, {60, 22}});
    sendL(f, "setIntegerValue:", value);
    sendL(f, "setAlignment:", 2);
    id st = MSG(id, CGRect)(send(C("NSStepper"), "alloc"), S("initWithFrame:"), (CGRect){{181, y - 2}, {19, 27}});
    sendD(st, "setMinValue:", 1);
    sendD(st, "setMaxValue:", (double)max);
    sendL(st, "setIntegerValue:", value);
    send1(st, "setTarget:", f);
    MSG(void, SEL)(st, S("setAction:"), S("takeIntegerValueFrom:"));
    send1(f, "setTarget:", st);
    MSG(void, SEL)(f, S("setAction:"), S("takeIntegerValueFrom:"));
    sendB(send(f, "cell"), "setSendsActionOnEndEditing:", YES);
    send1(view, "addSubview:", f);
    send1(view, "addSubview:", st);
    release(f);
    release(st);
    return f;
}

/* Ask for the number of columns and rows (remembered for next time), then insert. */
static void ctrl_fmtTable(id self, SEL _cmd, id sender) {
    DOC_OR_RETURN();
    if (g_table_alert) return;
    long cols = getL(send1(defaults(), "objectForKey:", NSS("TableColumns")), "integerValue");
    long rows = getL(send1(defaults(), "objectForKey:", NSS("TableRows")), "integerValue");
    id a = alloc_init("NSAlert");
    send1(a, "setMessageText:", NSS(T("插入表格")));
    send1(a, "setInformativeText:", NSS(T("第一行为表头，不计入行数。")));
    send1(a, "addButtonWithTitle:", NSS(T("插入")));
    send1(a, "addButtonWithTitle:", NSS(T("取消")));
    id view = MSG(id, CGRect)(send(C("NSView"), "alloc"), S("initWithFrame:"), (CGRect){{0, 0}, {220, 64}});
    id fc = table_field(view, T("列数"), 38, cols > 0 ? cols : 3, TABLE_MAX_COLS);
    id fr = table_field(view, T("行数"), 4, rows > 0 ? rows : 2, TABLE_MAX_ROWS);
    send1(a, "setAccessoryView:", view);
    release(view);
    send(a, "layout");
    send1(send(a, "window"), "setInitialFirstResponder:", fc);
    g_table_alert = a;
    void (^done)(long) = ^(long resp) {
        g_table_alert = nil;
        int alive = 0;
        for (Doc *x = g_docs; x; x = x->next) alive |= x == d;
        if (resp == 1000 && alive) {
            send1(send(a, "window"), "makeFirstResponder:", nil); /* commit a number being typed */
            long c = getL(fc, "integerValue"), r = getL(fr, "integerValue");
            c = c < 1 ? 1 : c > TABLE_MAX_COLS ? TABLE_MAX_COLS : c;
            r = r < 1 ? 1 : r > TABLE_MAX_ROWS ? TABLE_MAX_ROWS : r;
            MSG(void, long, id)(defaults(), S("setInteger:forKey:"), c, NSS("TableColumns"));
            MSG(void, long, id)(defaults(), S("setInteger:forKey:"), r, NSS("TableRows"));
            insert_table(d, c, r);
        }
        release(a);
    };
    MSG(void, id, void *)(a, S("beginSheetModalForWindow:completionHandler:"), d->window, (void *)done);
}

static void ctrl_fmtHR(id self, SEL _cmd, id sender) { DOC_OR_RETURN(); insert_block(d, "---\n\n", 5, 0); }
static void ctrl_fmtTOC(id self, SEL _cmd, id sender) { DOC_OR_RETURN(); insert_block(d, "[TOC]\n\n", 7, 0); }

static void set_mode(Doc *d, int mode) {
    d->mode = mode;
    MSG(void, long, id)(defaults(), S("setInteger:forKey:"), mode, NSS("ViewMode"));
    apply_layout(d);
}

static void ctrl_setViewMode(id self, SEL _cmd, id sender) { DOC_OR_RETURN(); set_mode(d, (int)getL(sender, "tag")); }
static void ctrl_modeSegment(id self, SEL _cmd, id sender) { DOC_OR_RETURN(); set_mode(d, (int)getL(sender, "selectedSegment")); }

static void ctrl_toggleOutline(id self, SEL _cmd, id sender) {
    DOC_OR_RETURN();
    d->outline = !d->outline;
    MSG(void, BOOL, id)(defaults(), S("setBool:forKey:"), d->outline, NSS("ShowOutline"));
    apply_layout(d);
}

static void ctrl_toggleSync(id self, SEL _cmd, id sender) {
    g_sync = !g_sync;
    MSG(void, BOOL, id)(defaults(), S("setBool:forKey:"), g_sync, NSS("SyncScroll"));
    Doc *d = DOC(self);
    if (d && g_sync && d->loaded) sync_preview(d);
}

/* ---- find & replace ----
   A bar above the panes (like Safari's or VS Code's) that searches the Markdown
   source in every view mode: matches are highlighted in the editor and the
   preview, the current one is selected in both. */

enum { FIND_CASE, FIND_WORD, FIND_REGEX };
enum { FIND_ROW = 34 };

static int find_opt_on(Doc *d, int k) { return d->find_opt[k] && getL(d->find_opt[k], "state") != 0; }

/* the search as a regular expression, or nil (empty query, or a bad pattern) */
static id find_regex(Doc *d) {
    id q = send(d->find_field, "stringValue");
    d->find_bad = 0;
    if (!q || !slen(q)) return nil;
    id pat = find_opt_on(d, FIND_REGEX) ? q : send1(C("NSRegularExpression"), "escapedPatternForString:", q);
    if (find_opt_on(d, FIND_WORD)) pat = concat(concat(NSS("\\b(?:"), pat), NSS(")\\b"));
    unsigned long opts = (find_opt_on(d, FIND_CASE) ? 0 : 1 /* case insensitive */) | 16 /* ^ $ match at lines */;
    id err = nil;
    id re = MSG(id, id, unsigned long, id *)(C("NSRegularExpression"), S("regularExpressionWithPattern:options:error:"), pat, opts, &err);
    if (!re) d->find_bad = 1;
    return re;
}

static void find_label(Doc *d) {
    char buf[64];
    if (d->find_bad) {
        send1(d->find_count, "setStringValue:", NSS(T("正则表达式无效")));
        send1(d->find_count, "setTextColor:", color("systemRedColor"));
        return;
    }
    send1(d->find_count, "setTextColor:", color("secondaryLabelColor"));
    if (!slen(send(d->find_field, "stringValue"))) buf[0] = 0;
    else if (!d->nhits) snprintf(buf, sizeof buf, "%s", T("无结果"));
    else if (d->hit >= 0) snprintf(buf, sizeof buf, "%ld / %ld", d->hit + 1, d->nhits);
    else snprintf(buf, sizeof buf, "%ld", d->nhits);
    send1(d->find_count, "setStringValue:", NSS(buf));
}

/* highlight every match in the preview (CSS Custom Highlights; ignored where unsupported) */
static void find_push_preview(Doc *d) {
    if (!d->loaded) return;
    id q = d->find_shown ? send(d->find_field, "stringValue") : nil;
    if (!q || !slen(q) || d->find_bad) {
        run_js(d, "mdFindHighlight(null)");
        return;
    }
    Buf js;
    buf_init(&js);
    buf_puts(&js, "mdFindHighlight({q:");
    js_str(&js, UTF8(q));
    buf_printf(&js, ",matchCase:%d,word:%d,regex:%d})", find_opt_on(d, FIND_CASE), find_opt_on(d, FIND_WORD), find_opt_on(d, FIND_REGEX));
    run_js(d, buf_cstr(&js));
    buf_free(&js);
}

/* Recompute the matches. The current one becomes the first at or after `from`
   (-1: the one holding the caret, without moving anything). */
static void find_compute(Doc *d) {
    MSG(void, id, SEL, id)(C("NSObject"), S("cancelPreviousPerformRequestsWithTarget:selector:object:"), d->ctrl, S("findRefresh:"), nil);
    release(d->regex_matches);
    d->regex_matches = nil;
    id lm = send(d->tv, "layoutManager"), text = text_of(d);
    unsigned long len = slen(text);
    MSG(void, id, NSRange)(lm, S("removeTemporaryAttribute:forCharacterRange:"), NSBackgroundColorAttributeName, (NSRange){0, len});
    d->nhits = 0;
    d->hit = -1;
    id re = d->find_shown ? find_regex(d) : nil;
    if (re) {
        id ms = MSG(id, id, unsigned long, NSRange)(re, S("matchesInString:options:range:"), text, 0, (NSRange){0, len});
        unsigned long n = acount(ms);
        if (find_opt_on(d, FIND_REGEX)) d->regex_matches = alloc_init("NSMutableArray");
        d->hits = realloc(d->hits, sizeof *d->hits * (n + 1));
        id hl = with_alpha(color("findHighlightColor"), 0.45);
        for (unsigned long i = 0; i < n; i++) {
            NSRange r = MSG(NSRange)(aget(ms, i), S("range"));
            if (!r.length) continue; /* e.g. ^ or a* */
            d->hits[d->nhits++] = r;
            send1(d->regex_matches, "addObject:", aget(ms, i));
            MSG(void, id, id, NSRange)(lm, S("addTemporaryAttribute:value:forCharacterRange:"), NSBackgroundColorAttributeName, hl, r);
        }
    }
    find_label(d);
    find_push_preview(d);
}

static long find_index_from(Doc *d, unsigned long loc) {
    for (long i = 0; i < d->nhits; i++)
        if (d->hits[i].location >= loc) return i;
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
    NSRange r = d->hits[i];
    MSG(void, NSRange)(d->tv, S("setSelectedRange:"), r);
    if (d->mode != MODE_PREVIEW) {
        MSG(void, NSRange)(d->tv, S("scrollRangeToVisible:"), r);
        if (getB(d->tv, "window") && d->find_shown) MSG(void, NSRange)(d->tv, S("showFindIndicatorForRange:"), r);
    }
    if (d->mode != MODE_EDITOR && d->loaded) {
        push_selection(d);
        run_js(d, "mdRevealSelection()");
    }
    find_label(d);
}

static void layout_find_bar(Doc *d) {
    id content = send(d->window, "contentView");
    CGRect b = getRect(content, "bounds");
    double SB = 24, bar = d->find_shown ? (d->find_replace ? 2 * FIND_ROW : FIND_ROW) + 1 : 0;
    sendR(d->split, "setFrame:", (CGRect){{0, SB + 1}, {b.size.width, b.size.height - SB - 1 - bar}});
    sendB(d->find_bar, "setHidden:", !d->find_shown);
    sendR(d->find_bar, "setFrame:", (CGRect){{0, b.size.height - bar}, {b.size.width, bar}});
    sendB(d->repl_field, "setHidden:", !d->find_replace);
    for (int k = 0; k < 2; k++) sendB(d->repl_btns[k], "setHidden:", !d->find_replace);
    apply_layout(d);
}

static id find_button(id bar, const char *sym, const char *tip, const char *action, id target, CGRect fr, unsigned long mask) {
    id b = MSG(id, id, id, SEL)(C("NSButton"), S("buttonWithImage:target:action:"), symbol(sym, tip), target, S(action));
    sendL(b, "setBezelStyle:", 10); /* NSBezelStyleRecessed: flat until hovered or on */
    sendB(b, "setShowsBorderOnlyWhileMouseInside:", YES);
    send1(b, "setTitle:", NSS(""));
    send1(b, "setToolTip:", NSS(tip));
    sendR(b, "setFrame:", fr);
    sendL(b, "setAutoresizingMask:", mask);
    send1(bar, "addSubview:", b);
    return b;
}

static id find_text_button(id bar, const char *title, const char *tip, const char *action, id target, CGRect fr, int toggle) {
    id b = MSG(id, id, id, SEL)(C("NSButton"), S("buttonWithTitle:target:action:"), NSS(title), target, S(action));
    if (toggle) {
        sendL(b, "setButtonType:", 1); /* push on / push off */
        sendL(b, "setBezelStyle:", 10);
        send1(b, "setFont:", MSG(id, double, double)(C("NSFont"), S("monospacedSystemFontOfSize:weight:"), 12, 0.3));
    } else {
        sendL(b, "setControlSize:", 1); /* small */
        send1(b, "setFont:", MSG(id, double)(C("NSFont"), S("systemFontOfSize:"), 12));
    }
    if (tip) send1(b, "setToolTip:", NSS(tip));
    sendR(b, "setFrame:", fr);
    sendL(b, "setAutoresizingMask:", 1); /* stays at the right */
    send1(bar, "addSubview:", b);
    return b;
}

static void make_find_bar(Doc *d) {
    id content = send(d->window, "contentView");
    double W = getRect(content, "bounds").size.width, H = 2 * FIND_ROW + 1, R = 330; /* width of the controls on the right */
    id bar = MSG(id, CGRect)(send(C("NSView"), "alloc"), S("initWithFrame:"), (CGRect){{0, 0}, {W, H}});
    sendL(bar, "setAutoresizingMask:", 2 | 8); /* full width, stays at the top */
    id sep = MSG(id, CGRect)(send(C("NSBox"), "alloc"), S("initWithFrame:"), (CGRect){{0, 0}, {W, 1}});
    sendL(sep, "setBoxType:", 2);
    sendL(sep, "setAutoresizingMask:", 2 | 32);
    send1(bar, "addSubview:", sep);
    release(sep);
    double y1 = FIND_ROW + 1 + 6, y2 = 1 + 6;
    id f = MSG(id, CGRect)(send(C("NSSearchField"), "alloc"), S("initWithFrame:"), (CGRect){{12, y1}, {W - 12 - R, 22}});
    sendL(f, "setAutoresizingMask:", 2 | 8);
    send1(f, "setPlaceholderString:", NSS(T("查找")));
    sendB(f, "setSendsSearchStringImmediately:", YES);
    sendB(f, "setSendsWholeSearchString:", NO);
    send1(f, "setTarget:", d->ctrl);
    MSG(void, SEL)(f, S("setAction:"), S("findFieldChanged:"));
    send1(f, "setDelegate:", d->ctrl);
    send1(bar, "addSubview:", f);
    release(f);
    d->find_field = f;
    id r = MSG(id, CGRect)(send(C("NSTextField"), "alloc"), S("initWithFrame:"), (CGRect){{12, y2}, {W - 12 - R, 22}});
    sendL(r, "setAutoresizingMask:", 2 | 32);
    send1(r, "setPlaceholderString:", NSS(T("替换")));
    sendL(r, "setBezelStyle:", 1); /* rounded, like the search field */
    send1(r, "setDelegate:", d->ctrl);
    send1(bar, "addSubview:", r);
    release(r);
    d->repl_field = r;
    double x = W - R + 8;
    id cnt = send1(C("NSTextField"), "labelWithString:", NSS(""));
    send1(cnt, "setFont:", MSG(id, double, double)(C("NSFont"), S("monospacedDigitSystemFontOfSize:weight:"), 11, 0));
    send1(cnt, "setTextColor:", color("secondaryLabelColor"));
    sendR(cnt, "setFrame:", (CGRect){{x, y1 + 3}, {96, 16}});
    sendL(cnt, "setAutoresizingMask:", 1 | 8);
    send1(bar, "addSubview:", cnt);
    d->find_count = cnt;
    x += 100;
    find_button(bar, "chevron.up", T("上一个"), "mdFindPrevious:", d->ctrl, (CGRect){{x, y1 - 1}, {26, 24}}, 1 | 8);
    find_button(bar, "chevron.down", T("下一个"), "mdFindNext:", d->ctrl, (CGRect){{x + 28, y1 - 1}, {26, 24}}, 1 | 8);
    x += 64;
    static const char *const opt_title[3] = {"Aa", "ab", ".*"};
    static const char *const opt_tip[3] = {N_("区分大小写"), N_("全字匹配"), N_("正则表达式")};
    static const char *const opt_key[3] = {"FindMatchCase", "FindWholeWord", "FindRegex"};
    for (int k = 0; k < 3; k++) {
        d->find_opt[k] = find_text_button(bar, opt_title[k], T(opt_tip[k]), "findOption:", d->ctrl, (CGRect){{x + k * 34, y1 - 1}, {32, 24}}, 1);
        sendL(d->find_opt[k], "setAutoresizingMask:", 1 | 8);
        sendL(d->find_opt[k], "setState:", MSG(BOOL, id)(defaults(), S("boolForKey:"), NSS(opt_key[k])));
    }
    x += 3 * 34 + 6;
    find_button(bar, "xmark", T("关闭"), "mdHideFind:", d->ctrl, (CGRect){{x, y1 - 1}, {24, 24}}, 1 | 8);
    d->repl_btns[0] = find_text_button(bar, T("替换"), NULL, "mdReplace:", d->ctrl, (CGRect){{W - R + 8, y2 - 2}, {100, 26}}, 0);
    d->repl_btns[1] = find_text_button(bar, T("全部替换"), NULL, "mdReplaceAll:", d->ctrl, (CGRect){{W - R + 112, y2 - 2}, {120, 26}}, 0);
    for (int k = 0; k < 2; k++) sendL(d->repl_btns[k], "setAutoresizingMask:", 1 | 32);
    send1(f, "setNextKeyView:", r);
    send1(r, "setNextKeyView:", f);
    send1(content, "addSubview:", bar);
    release(bar);
    d->find_bar = bar;
}

/* Show the bar (with or without the replace row) and focus the search field. */
static void show_find(Doc *d, int replace) {
    if (!d->find_bar) make_find_bar(d);
    int was = d->find_shown;
    d->find_shown = 1;
    d->find_replace = replace || (was && d->find_replace);
    if (!was && !slen(send(d->find_field, "stringValue"))) { /* start from the shared find pasteboard */
        id fp = send1(C("NSPasteboard"), "pasteboardWithName:", NSS("Apple CFPasteboard find"));
        id s = send1(fp, "stringForType:", NSS("public.utf8-plain-text"));
        if (s && slen(s) && !MSG(BOOL, id)(s, S("containsString:"), NSS("\n"))) send1(d->find_field, "setStringValue:", s);
    }
    layout_find_bar(d);
    send1(d->window, "makeFirstResponder:", d->find_field);
    send(send(d->find_field, "currentEditor"), "selectAll:");
    find_compute(d);
    if (!was) find_select(d, find_index_from(d, sel_range(d).location));
}

static void hide_find(Doc *d) {
    if (!d->find_shown) return;
    d->find_shown = 0;
    find_compute(d); /* clears the highlights */
    layout_find_bar(d);
    send1(d->window, "makeFirstResponder:", d->mode == MODE_PREVIEW ? d->web : d->tv);
}

static void find_step(Doc *d, int dir) {
    if (!d->find_shown) {
        show_find(d, 0);
        return;
    }
    if (!d->nhits) {
        NSBeep();
        return;
    }
    NSRange sel = sel_range(d);
    long i;
    if (d->hit >= 0 && d->hits[d->hit].location == sel.location && d->hits[d->hit].length == sel.length)
        i = (d->hit + dir + d->nhits) % d->nhits;
    else if (dir > 0)
        i = find_index_from(d, sel.location + (sel.length ? 1 : 0));
    else {
        i = d->nhits - 1;
        for (long k = d->nhits - 1; k >= 0; k--)
            if (d->hits[k].location < sel.location) {
                i = k;
                break;
            }
    }
    find_select(d, i);
}

/* the replacement for match r ($1 … in regular-expression mode, literal otherwise) */
static id find_replacement(Doc *d, long i) {
    id tmpl = send(d->repl_field, "stringValue");
    if (!d->regex_matches) return tmpl;
    /* Re-matching within just the hit loses lookaround and anchor context. */
    id m = aget(d->regex_matches, (unsigned long)i);
    id re = send(m, "regularExpression");
    return MSG(id, id, id, long, id)(re, S("replacementStringForResult:inString:offset:template:"), m, text_of(d), 0, tmpl);
}

/* Replace the current match (the first press only selects it), then go to the next one. */
static void find_replace_one(Doc *d) {
    if (!d->find_shown) {
        show_find(d, 1);
        return;
    }
    NSRange sel = sel_range(d);
    if (d->hit < 0 || d->hits[d->hit].location != sel.location || d->hits[d->hit].length != sel.length) {
        find_step(d, 1);
        return;
    }
    id rep = find_replacement(d, d->hit);
    if (!rep) { NSBeep(); return; }
    replace_text(d, sel, rep);
    find_compute(d);
    find_select(d, find_index_from(d, sel.location + slen(rep)));
}

/* Replace every match as one undoable change. */
static long find_replace_all(Doc *d) {
    if (!d->find_shown) show_find(d, 1);
    find_compute(d);
    if (!d->nhits) {
        NSBeep();
        return 0;
    }
    long n = d->nhits;
    id ranges = alloc_init("NSMutableArray"), reps = alloc_init("NSMutableArray");
    for (long i = 0; i < n; i++) {
        send1(ranges, "addObject:", MSG(id, NSRange)(C("NSValue"), S("valueWithRange:"), d->hits[i]));
        id rep = find_replacement(d, i);
        if (!rep) { release(ranges); release(reps); NSBeep(); return 0; }
        send1(reps, "addObject:", rep);
    }
    id tv = d->tv, ts = send(tv, "textStorage");
    send(tv, "breakUndoCoalescing");
    if (MSG(BOOL, id, id)(tv, S("shouldChangeTextInRanges:replacementStrings:"), ranges, reps)) {
        send(ts, "beginEditing");
        for (long i = n - 1; i >= 0; i--)
            MSG(void, NSRange, id)(ts, S("replaceCharactersInRange:withString:"), d->hits[i], aget(reps, (unsigned long)i));
        send(ts, "endEditing");
        send(tv, "didChangeText");
    }
    release(ranges);
    release(reps);
    find_compute(d);
    char buf[64];
    snprintf(buf, sizeof buf, T("已替换 %ld 处"), n);
    send1(d->find_count, "setStringValue:", NSS(buf));
    return n;
}

static void ctrl_showFind(id self, SEL _cmd, id s) { DOC_OR_RETURN(); show_find(d, 0); }
static void ctrl_showFindReplace(id self, SEL _cmd, id s) { DOC_OR_RETURN(); show_find(d, 1); }
static void ctrl_hideFind(id self, SEL _cmd, id s) { DOC_OR_RETURN(); hide_find(d); }
static void ctrl_findNext(id self, SEL _cmd, id s) { DOC_OR_RETURN(); find_step(d, 1); }
static void ctrl_findPrevious(id self, SEL _cmd, id s) { DOC_OR_RETURN(); find_step(d, -1); }
static void ctrl_replaceOne(id self, SEL _cmd, id s) { DOC_OR_RETURN(); find_replace_one(d); }
static void ctrl_replaceAll(id self, SEL _cmd, id s) { DOC_OR_RETURN(); find_replace_all(d); }

static void ctrl_findFieldChanged(id self, SEL _cmd, id s) {
    DOC_OR_RETURN();
    id q = send(d->find_field, "stringValue");
    id fp = send1(C("NSPasteboard"), "pasteboardWithName:", NSS("Apple CFPasteboard find"));
    send(fp, "clearContents");
    MSG(BOOL, id, id)(fp, S("setString:forType:"), q, NSS("public.utf8-plain-text"));
    find_compute(d); /* incremental: the first match from the caret */
    find_select(d, find_index_from(d, sel_range(d).location));
}

static void ctrl_findOption(id self, SEL _cmd, id s) {
    DOC_OR_RETURN();
    static const char *const keys[3] = {"FindMatchCase", "FindWholeWord", "FindRegex"};
    for (int k = 0; k < 3; k++) MSG(void, BOOL, id)(defaults(), S("setBool:forKey:"), find_opt_on(d, k), NSS(keys[k]));
    find_compute(d);
    find_select(d, find_index_from(d, sel_range(d).location));
}

/* ⌘E: search for the selected text */
static void ctrl_useSelectionForFind(id self, SEL _cmd, id s) {
    DOC_OR_RETURN();
    NSRange r = sel_range(d);
    if (!r.length) {
        NSBeep();
        return;
    }
    if (!d->find_bar) make_find_bar(d);
    send1(d->find_field, "setStringValue:", substr(text_of(d), r));
    show_find(d, d->find_replace);
    ctrl_findFieldChanged(self, _cmd, s);
}

/* Return = next (⇧ = previous) in the search field, replace in the replace field; Esc closes. */
static BOOL ctrl_findCommand(id self, SEL _cmd, id control, id tv, SEL cmd) {
    DOC_OR_RETURN(NO);
    if (cmd == S("cancelOperation:")) {
        hide_find(d);
        return YES;
    }
    if (cmd == S("insertNewline:")) {
        unsigned long mods = getL(send(NSApp, "currentEvent"), "modifierFlags");
        if (control == d->repl_field) find_replace_one(d);
        else find_step(d, (mods & (1UL << 17)) ? -1 : 1);
        return YES;
    }
    return NO;
}

/* after edits, matches move: recompute shortly after typing stops */
static void ctrl_findRefresh(id self, SEL _cmd, id arg) {
    DOC_OR_RETURN();
    if (!d->find_shown) return;
    find_compute(d);
    NSRange sel = sel_range(d);
    for (long i = 0; i < d->nhits; i++)
        if (d->hits[i].location == sel.location && d->hits[i].length == sel.length) d->hit = i;
    find_label(d);
}

static void find_text_changed(Doc *d) {
    if (!d->find_shown) return;
    d->hit = -1;
    d->nhits = 0; /* never navigate or replace with pre-edit ranges during debounce */
    MSG(void, id, SEL, id)(C("NSObject"), S("cancelPreviousPerformRequestsWithTarget:selector:object:"), d->ctrl, S("findRefresh:"), nil);
    MSG(void, SEL, id, double)(d->ctrl, S("performSelector:withObject:afterDelay:"), S("findRefresh:"), nil, 0.15);
}

/* ---- settings: text, appearance, language ---- */

enum { FONT_MIN = 9, FONT_MAX = 48, HEAD_MIN = 50, HEAD_MAX = 200 };
static double clamp_size(double v) { return v < FONT_MIN ? FONT_MIN : v > FONT_MAX ? FONT_MAX : (double)(long)v; }
static double clamp_pref(int k, double v) {
    if (k != PF_HEAD) return clamp_size(v);
    return v < HEAD_MIN ? HEAD_MIN : v > HEAD_MAX ? HEAD_MAX : (double)(long)v;
}

/* defaults keys: font family, size, color */
static const char *const FP_KEYS[PF_COUNT][3] = {{"EditorFont", "FontSize", "EditorColor"},
                                                 {"PreviewFont", "PreviewFontSize", "PreviewColor"},
                                                 {"HeadingFont", "HeadingScale", "HeadingColor"},
                                                 {"CodeFont", "CodeFontSize", "CodeColor"}};

static id text_color_key(int kind, int scheme) {
    char key[32];
    snprintf(key, sizeof key, "%s.%s", FP_KEYS[kind][2], TEXT_SCHEMES[scheme]);
    return NSS(key);
}

static void read_str(const char *key, char *out, size_t n) {
    id v = send1(defaults(), "stringForKey:", NSS(key));
    snprintf(out, n, "%s", v ? UTF8(v) : "");
}

static void load_settings(void) {
    id ud = defaults();
    long zoom = MSG(long, id)(ud, S("integerForKey:"), NSS("PageZoom"));
    g_page_zoom = zoom >= PAGE_ZOOM_MIN && zoom <= PAGE_ZOOM_MAX ? (int)zoom : PAGE_ZOOM_DEFAULT;
    id dk[PF_COUNT + 3], dv[PF_COUNT + 3];
    for (int k = 0; k < PF_COUNT; k++) dk[k] = NSS(FP_KEYS[k][1]), dv[k] = num_d(FP_DEFAULT_SIZE[k]);
    dk[PF_COUNT] = NSS("Theme"), dv[PF_COUNT] = num_l(THEME_SYSTEM);
    dk[PF_COUNT + 1] = NSS("Transparency"), dv[PF_COUNT + 1] = num_d(0);
    dk[PF_COUNT + 2] = NSS("Language"), dv[PF_COUNT + 2] = num_l(-1);
    send1(ud, "registerDefaults:", dict(dk, dv, PF_COUNT + 3));
    for (int k = 0; k < PF_COUNT; k++) {
        read_str(FP_KEYS[k][0], g_fp[k].family, sizeof g_fp[k].family);
        g_fp[k].size = clamp_pref(k, MSG(double, id)(ud, S("doubleForKey:"), NSS(FP_KEYS[k][1])));
        id legacy = send1(ud, "stringForKey:", NSS(FP_KEYS[k][2]));
        for (int a = 0; a < TEXT_APPEARANCES; a++) {
            id value = send1(ud, "stringForKey:", text_color_key(k, a));
            const char *hex = UTF8(value ? value : legacy);
            g_fp[k].color[a][0] = 0;
            if (hex[0] == '#' && strlen(hex) == 7 && strspn(hex + 1, "0123456789abcdefABCDEF") == 6)
                memcpy(g_fp[k].color[a], hex, 8);
        }
    }
    g_theme = (int)MSG(long, id)(ud, S("integerForKey:"), NSS("Theme"));
    g_transparency = MSG(double, id)(ud, S("doubleForKey:"), NSS("Transparency"));
    read_str("BackgroundColor", g_bg_color, sizeof g_bg_color);
    read_str("AccentColor", g_accent, sizeof g_accent);
    g_lang_pref = (int)MSG(long, id)(ud, S("integerForKey:"), NSS("Language"));
}

static void save_settings(void) {
    id ud = defaults();
    for (int k = 0; k < PF_COUNT; k++) {
        send2(ud, "setObject:forKey:", NSS(g_fp[k].family), NSS(FP_KEYS[k][0]));
        MSG(void, double, id)(ud, S("setDouble:forKey:"), g_fp[k].size, NSS(FP_KEYS[k][1]));
        for (int a = 0; a < TEXT_APPEARANCES; a++)
            send2(ud, "setObject:forKey:", NSS(g_fp[k].color[a]), text_color_key(k, a));
    }
    MSG(void, long, id)(ud, S("setInteger:forKey:"), g_theme, NSS("Theme"));
    MSG(void, double, id)(ud, S("setDouble:forKey:"), g_transparency, NSS("Transparency"));
    send2(ud, "setObject:forKey:", NSS(g_bg_color), NSS("BackgroundColor"));
    send2(ud, "setObject:forKey:", NSS(g_accent), NSS("AccentColor"));
    MSG(void, long, id)(ud, S("setInteger:forKey:"), g_lang_pref, NSS("Language"));
}

static void prefs_refresh(void);

static void push_style(Doc *d) {
    if (!d->loaded) return;
    Buf css, js;
    buf_init(&css);
    buf_init(&js);
    style_css(&css, 0);
    buf_puts(&js, "mdSetFonts(");
    js_str(&js, buf_cstr(&css));
    buf_puts(&js, ")");
    run_js(d, buf_cstr(&js));
    buf_free(&css);
    buf_free(&js);
}

static void apply_theme(void) {
    id ap = g_theme == THEME_SYSTEM ? nil : appearance_for_text(g_theme == THEME_DARK ? TEXT_DARK : TEXT_LIGHT);
    send1(NSApp, "setAppearance:", ap);
}

/* Background color and see-through window background (the text stays opaque). */
static void apply_window_style(Doc *d) {
    double a = 1.0 - g_transparency;
    int see = a < 0.999;
    id win = d->window, wbg = color("windowBackgroundColor"), tbg = pref_color(g_bg_color, "textBackgroundColor");
    sendB(win, "setOpaque:", !see);
    send1(win, "setBackgroundColor:", see ? with_alpha(wbg, a) : wbg);
    sendB(d->editor_view, "setDrawsBackground:", NO); /* the text view paints its own background */
    send1(d->tv, "setBackgroundColor:", see ? with_alpha(tbg, a) : tbg);
    sendB(d->tv, "setDrawsBackground:", YES);
    if (MSG(BOOL, SEL)(d->web, S("respondsToSelector:"), S("_setDrawsBackground:")))
        MSG(void, id, id)(d->web, S("setValue:forKey:"), MSG(id, BOOL)(C("NSNumber"), S("numberWithBool:"), !see), NSS("drawsBackground"));
    send(win, "invalidateShadow");
}

/* Save the settings and restyle every window, keeping each pane's place. */
static void apply_settings(void) {
    for (int k = 0; k < PF_COUNT; k++) g_fp[k].size = clamp_pref(k, g_fp[k].size);
    if (g_transparency < 0) g_transparency = 0;
    if (g_transparency > 0.7) g_transparency = 0.7;
    if (g_theme < THEME_SYSTEM || g_theme > THEME_DARK) g_theme = THEME_SYSTEM;
    save_settings();
    apply_theme();
    build_attrs();
    for (Doc *d = g_docs; d; d = d->next) {
        double frac = 0, top = 0;
        long total;
        int bottom = 0;
        if (d->shown_e) top = (double)editor_top_line(d, 0, &frac, &total, &bottom) + frac;
        send1(d->tv, "setFont:", editor_font());
        highlight_doc(d);
        if (d->shown_e) scroll_editor_to(d, top, bottom);
        apply_window_style(d);
        push_style(d);
        sendB(d->table, "setNeedsDisplay:", YES);
        sendB(d->tree, "setNeedsDisplay:", YES);
    }
    prefs_refresh();
}

/* ---- language ---- */

/* The first language in the system settings (the app's own AppleLanguages
   override is ignored, since that is what we set when a language is chosen). */
static int system_lang(void) {
    id g = send1(defaults(), "persistentDomainForName:", NSS("NSGlobalDomain"));
    id langs = g ? send1(g, "objectForKey:", NSS("AppleLanguages")) : nil;
    if (!langs || !acount(langs)) langs = send(C("NSLocale"), "preferredLanguages");
    return i18n_lang_for_code(acount(langs) ? UTF8(aget(langs, 0)) : "en");
}

/* Live language switch: every UI string on screen is mapped back to its key
   in the old language and replaced by the new translation. Document text,
   file names and the preview are never touched. */
static id relocalized(id str, int old) {
    if (!str || !slen(str)) return nil;
    const char *k = i18n_key(UTF8(str), old);
    return k ? NSS(T(k)) : nil;
}

#define RELOC(obj, getter, setter)                                \
    do {                                                          \
        id n_ = relocalized(send(obj, getter), old);              \
        if (n_) send1(obj, setter, n_);                           \
    } while (0)

static int is_kind(id o, const char *cls) { return MSG(BOOL, Class)(o, S("isKindOfClass:"), objc_getClass(cls)); }

static void relocalize_menu(id m, int old) {
    if (!m) return;
    RELOC(m, "title", "setTitle:");
    for (long i = 0; i < getL(m, "numberOfItems"); i++) {
        id it = MSG(id, long)(m, S("itemAtIndex:"), i);
        RELOC(it, "title", "setTitle:");
        RELOC(it, "toolTip", "setToolTip:");
        relocalize_menu(send(it, "submenu"), old);
    }
}

static void relocalize_view(id v, int old) {
    if (!v || is_kind(v, "NSTextView") || is_kind(v, "WKWebView") || is_kind(v, "NSTableView")) return;
    for (Doc *d = g_docs; d; d = d->next)
        if (v == d->files_title || v == d->status) return; /* a folder name / regenerated below */
    RELOC(v, "toolTip", "setToolTip:");
    if (is_kind(v, "NSTextField")) {
        if (!getB(v, "isEditable")) RELOC(v, "stringValue", "setStringValue:");
        RELOC(v, "placeholderString", "setPlaceholderString:");
    } else if (is_kind(v, "NSPopUpButton")) {
        relocalize_menu(send(v, "menu"), old);
        send(v, "synchronizeTitleAndSelectedItem");
    } else if (is_kind(v, "NSButton")) {
        RELOC(v, "title", "setTitle:");
    } else if (is_kind(v, "NSSegmentedControl")) {
        for (long i = 0; i < getL(v, "segmentCount"); i++) {
            id n = relocalized(MSG(id, long)(v, S("labelForSegment:"), i), old);
            if (n) MSG(void, id, long)(v, S("setLabel:forSegment:"), n, i);
            n = relocalized(MSG(id, long)(v, S("toolTipForSegment:"), i), old);
            if (n) MSG(void, id, long)(v, S("setToolTip:forSegment:"), n, i);
        }
    } else if (is_kind(v, "NSTabView")) {
        id items = send(v, "tabViewItems");
        for (unsigned long i = 0; i < acount(items); i++) RELOC(aget(items, i), "label", "setLabel:");
    }
    id subs = send(v, "subviews");
    for (unsigned long i = 0; i < acount(subs); i++) relocalize_view(aget(subs, i), old);
}

static void refresh_tool_tips(Doc *d);
static void sc_layout(void);

static void relocalize(int old) {
    relocalize_menu(send(NSApp, "mainMenu"), old);
    id wins = send(NSApp, "windows");
    for (unsigned long i = 0; i < acount(wins); i++) {
        id w = aget(wins, i);
        RELOC(w, "title", "setTitle:");
        id vc = send(w, "contentViewController");
        if (vc && is_kind(vc, "NSTabViewController")) {
            id items = send(vc, "tabViewItems");
            for (unsigned long k = 0; k < acount(items); k++) {
                RELOC(aget(items, k), "label", "setLabel:");
                id cvc = send(aget(items, k), "viewController");
                if (cvc) RELOC(cvc, "title", "setTitle:");
                if (cvc) relocalize_view(send(cvc, "view"), old); /* pages not on screen are not in the window */
            }
        }
        id tb = send(w, "toolbar");
        id items = tb ? send(tb, "items") : nil;
        for (unsigned long k = 0; k < acount(items); k++) {
            id it = aget(items, k);
            RELOC(it, "label", "setLabel:");
            RELOC(it, "paletteLabel", "setPaletteLabel:");
            RELOC(it, "toolTip", "setToolTip:");
            id mf = send(it, "menuFormRepresentation");
            if (mf) RELOC(mf, "title", "setTitle:");
            if (is_kind(it, "NSMenuToolbarItem")) relocalize_menu(send(it, "menu"), old);
            relocalize_view(send(it, "view"), old);
        }
        relocalize_view(send(w, "contentView"), old);
    }
    for (Doc *d = g_docs; d; d = d->next) {
        update_status(d);
        update_title(d);
        refresh_tool_tips(d);
        if (d->find_shown) find_label(d);
    }
    sc_layout();
}

/* Switch to the chosen (or the system) language. AppKit's own text, such as
   file dialogs, follows AppleLanguages, which takes effect at the next launch. */
static void apply_language(void) {
    int old = i18n_lang();
    i18n_set(g_lang_pref >= 0 && g_lang_pref < LANG_COUNT ? g_lang_pref : system_lang());
    if (g_lang_pref >= 0 && g_lang_pref < LANG_COUNT) {
        id langs[1] = {NSS(i18n_code(g_lang_pref))};
        send2(defaults(), "setObject:forKey:", array(langs, 1), NSS("AppleLanguages"));
    } else {
        send1(defaults(), "removeObjectForKey:", NSS("AppleLanguages"));
    }
    if (old != i18n_lang()) relocalize(old);
}

static void ctrl_fontBigger(id self, SEL _cmd, id s) {
    g_fp[PF_EDITOR].size++, g_fp[PF_BODY].size++, g_fp[PF_CODE].size++;
    apply_settings();
}
static void ctrl_fontSmaller(id self, SEL _cmd, id s) {
    g_fp[PF_EDITOR].size--, g_fp[PF_BODY].size--, g_fp[PF_CODE].size--;
    apply_settings();
}
static void ctrl_fontReset(id self, SEL _cmd, id s) {
    g_fp[PF_EDITOR].size = FP_DEFAULT_SIZE[PF_EDITOR], g_fp[PF_BODY].size = FP_DEFAULT_SIZE[PF_BODY];
    g_fp[PF_CODE].size = FP_DEFAULT_SIZE[PF_CODE];
    apply_settings();
}

static void make_page_zoom_bar(Doc *d, id content, double width) {
    find_text_button(content, "−", T("缩小页面"), "pageZoomIncrement:", d->ctrl, (CGRect){{width - 224, 1}, {25, 22}}, 0);
    id slider = MSG(id, CGRect)(send(C("MDZoomSlider"), "alloc"), S("initWithFrame:"), (CGRect){{width - 197, 1}, {112, 22}});
    sendL(slider, "setAutoresizingMask:", 1);
    sendL(slider, "setControlSize:", 1);
    sendD(slider, "setMinValue:", 0);
    sendD(slider, "setMaxValue:", 1);
    sendL(slider, "setNumberOfTickMarks:", 3);
    sendB(slider, "setContinuous:", YES);
    send1(slider, "setToolTip:", NSS(T("页面缩放")));
    send1(slider, "setAccessibilityLabel:", NSS(T("页面缩放")));
    send1(slider, "setTarget:", d->ctrl);
    MSG(void, SEL)(slider, S("setAction:"), S("pageZoomSlider:"));
    send1(content, "addSubview:", slider);
    d->zoom_slider = slider;
    release(slider);
    id more = find_text_button(content, "+", T("放大页面"), "pageZoomIncrement:", d->ctrl, (CGRect){{width - 85, 1}, {25, 22}}, 0);
    sendL(more, "setTag:", 1);
    d->zoom_percent = find_text_button(content, "", T("页面缩放"), "pageZoomPresets:", d->ctrl,
                                       (CGRect){{width - 59, 1}, {55, 22}}, 0);
}

static void apply_page_zoom(Doc *d) {
    double factor = g_page_zoom / 100.0;
    d->from_preview = 1;
    sendD(d->editor_view, "setMagnification:", factor);
    if (d->shown_e) {
        CGRect clip = getRect(send(d->editor_view, "contentView"), "bounds");
        CGRect frame = getRect(d->tv, "frame");
        if (clip.size.width > 0 && frame.size.width != clip.size.width)
            MSG(void, CGSize)(d->tv, S("setFrameSize:"), (CGSize){clip.size.width, frame.size.height});
    }
    d->from_preview = 0;
    sendD(d->web, "setPageZoom:", factor);
    sendD(d->zoom_slider, "setDoubleValue:", page_zoom_slider_position(g_page_zoom));
    char label[16];
    snprintf(label, sizeof label, "%d%%", g_page_zoom);
    send1(d->zoom_percent, "setTitle:", NSS(label));
}

static void set_page_zoom(int zoom) {
    int value = page_zoom_clamp(zoom);
    if (value == g_page_zoom) return;
    g_page_zoom = value;
    MSG(void, long, id)(defaults(), S("setInteger:forKey:"), g_page_zoom, NSS("PageZoom"));
    for (Doc *d = g_docs; d; d = d->next) {
        double top = 0, frac;
        long total;
        int bottom;
        if (d->shown_e) {
            top = (double)editor_top_line(d, 0, &frac, &total, &bottom);
            top += frac;
        }
        apply_page_zoom(d);
        if (d->shown_e) scroll_editor_to(d, top, bottom);
        if (d->loaded) {
            run_js(d, "mdInvalidateLayout()");
            if (d->shown_p) preview_to(d, d->pv_top, d->pv_bottom);
        }
    }
}

static void ctrl_pageZoomStep(id self, SEL _cmd, id sender) {
    set_page_zoom(page_zoom_next(g_page_zoom, (int)getL(sender, "tag")));
}

static void ctrl_pageZoomIncrement(id self, SEL _cmd, id sender) {
    set_page_zoom(page_zoom_increment(g_page_zoom, getL(sender, "tag") ? 1 : -1));
}

static void ctrl_pageZoomSlider(id self, SEL _cmd, id slider) {
    set_page_zoom(page_zoom_from_slider(getD(slider, "doubleValue")));
    sendD(slider, "setDoubleValue:", page_zoom_slider_position(g_page_zoom));
}

static void ctrl_pageZoomSet(id self, SEL _cmd, id item) { set_page_zoom((int)getL(item, "tag")); }

static void ctrl_pageZoomCustom(id self, SEL _cmd, id item) {
    char current[16];
    snprintf(current, sizeof current, "%d", g_page_zoom);
    id result = ask_name(T("页面缩放"), T("输入 25 到 500 之间的百分比。"), current, T("好"));
    if (result) {
        char *end;
        long zoom = strtol(UTF8(result), &end, 10);
        if (!*end && zoom >= PAGE_ZOOM_MIN && zoom <= PAGE_ZOOM_MAX) set_page_zoom((int)zoom);
    }
}

static void ctrl_pageZoomPresets(id self, SEL _cmd, id button) {
    id menu = alloc_init("NSMenu");
    for (int i = page_zoom_level_count - 1; i >= 0; i--) {
        int zoom = page_zoom_levels[i];
        char label[16];
        snprintf(label, sizeof label, "%d%%", zoom);
        id it = menu_item(menu, label, "pageZoomSet:", NULL, 0, zoom);
        send1(it, "setTarget:", self);
        sendL(it, "setState:", zoom == g_page_zoom);
    }
    send1(menu, "addItem:", send(C("NSMenuItem"), "separatorItem"));
    id custom = menu_item(menu, T("自定义…"), "pageZoomCustom:", NULL, 0, 0);
    send1(custom, "setTarget:", self);
    MSG(BOOL, id, CGPoint, id)(menu, S("popUpMenuPositioningItem:atLocation:inView:"), nil, (CGPoint){0, 22}, button);
    release(menu);
}

static void ctrl_pageZoomGesture(id self, SEL _cmd, id sender) {
    DOC_OR_RETURN();
    long state = getL(sender, "state");
    if (state == 1) d->zoom_gesture_base = g_page_zoom; /* began */
    if (state >= 1 && state <= 3 && d->zoom_gesture_base) {
        double zoom = d->zoom_gesture_base * (1 + getD(sender, "magnification"));
        set_page_zoom(zoom >= PAGE_ZOOM_MAX ? PAGE_ZOOM_MAX : zoom <= PAGE_ZOOM_MIN ? PAGE_ZOOM_MIN : (int)(zoom + 0.5));
    }
    if (state >= 3) d->zoom_gesture_base = 0;
}

static void zoom_slider_mouseDown(id self, SEL _cmd, id event) {
    if (getL(event, "clickCount") == 2) {
        set_page_zoom(PAGE_ZOOM_DEFAULT);
        return;
    }
    struct objc_super sup = {self, objc_getClass("NSSlider")};
    SUPER(void, id)(&sup, _cmd, event);
}

static void zoom_slider_scrollWheel(id self, SEL _cmd, id event) {
    double delta = getD(event, "scrollingDeltaY");
    if (delta != 0) set_page_zoom(page_zoom_next(g_page_zoom, delta > 0 ? 1 : -1));
}

static void ctrl_newWindowForTab(id self, SEL _cmd, id sender) {
    DOC_OR_RETURN();
    Doc *n = doc_new(0);
    MSG(void, id, long)(d->window, S("addTabbedWindow:ordered:"), n->window, 1);
    send1(n->window, "makeKeyAndOrderFront:", nil);
}

/* ------------------------------------------------------------------ */
/* text view subclass: drag & drop and image paste                    */
/* ------------------------------------------------------------------ */

static id file_urls_on(id pb) {
    id classes[1] = {C("NSURL")};
    id keys[1] = {NSPasteboardURLReadingFileURLsOnlyKey}, vals[1] = {num_l(1)};
    return send2(pb, "readObjectsForClasses:options:", array(classes, 1), dict(keys, vals, 1));
}

static unsigned long tv_dragEntered(id self, SEL _cmd, id info) {
    if (acount(file_urls_on(send(info, "draggingPasteboard")))) return 1; /* copy */
    struct objc_super sup = {self, g_tv_super};
    return SUPER(unsigned long, id)(&sup, _cmd, info);
}

static BOOL tv_prepareDrag(id self, SEL _cmd, id info) {
    if (acount(file_urls_on(send(info, "draggingPasteboard")))) return YES;
    struct objc_super sup = {self, g_tv_super};
    return SUPER(BOOL, id)(&sup, _cmd, info);
}

static BOOL tv_performDrag(id self, SEL _cmd, id info) {
    id urls = file_urls_on(send(info, "draggingPasteboard"));
    Doc *d = doc_for_tv(self);
    if (d && acount(urls)) {
        CGPoint pt = MSG(CGPoint)(info, S("draggingLocation"));
        pt = MSG(CGPoint, CGPoint, id)(self, S("convertPoint:fromView:"), pt, nil);
        unsigned long idx = MSG(unsigned long, CGPoint)(self, S("characterIndexForInsertionAtPoint:"), pt);
        insert_file_links(d, (NSRange){idx, 0}, urls);
        return YES;
    }
    struct objc_super sup = {self, g_tv_super};
    return SUPER(BOOL, id)(&sup, _cmd, info);
}

static void tv_concludeDrag(id self, SEL _cmd, id info) {
    if (acount(file_urls_on(send(info, "draggingPasteboard")))) return;
    struct objc_super sup = {self, g_tv_super};
    SUPER(void, id)(&sup, _cmd, info);
}

static void tv_paste(id self, SEL _cmd, id sender) {
    Doc *d = doc_for_tv(self);
    id pb = send(C("NSPasteboard"), "generalPasteboard");
    id types = send(pb, "types");
    BOOL has_string = MSG(BOOL, id)(types, S("containsObject:"), NSPasteboardTypeString);
    id urls = file_urls_on(pb);
    if (d && acount(urls)) {
        insert_file_links(d, sel_range(d), urls);
        return;
    }
    BOOL has_png = MSG(BOOL, id)(types, S("containsObject:"), NSPasteboardTypePNG);
    BOOL has_tiff = MSG(BOOL, id)(types, S("containsObject:"), NSPasteboardTypeTIFF);
    if (d && !has_string && (has_png || has_tiff)) {
        if (!d->path) {
            run_alert(T("请先存储文稿。"), T("粘贴的图片会保存在文稿所在文件夹的 assets 目录中。"), T("好"), NULL, NULL);
            return;
        }
        id data = send1(pb, "dataForType:", NSPasteboardTypePNG);
        if (!data) {
            id rep = send1(C("NSBitmapImageRep"), "imageRepWithData:", send1(pb, "dataForType:", NSPasteboardTypeTIFF));
            data = rep ? MSG(id, unsigned long, id)(rep, S("representationUsingType:properties:"), 4,
                                                    send(C("NSDictionary"), "dictionary"))
                       : nil;
        }
        if (!data) return;
        id dir = send1(send(d->path, "stringByDeletingLastPathComponent"), "stringByAppendingPathComponent:", NSS("assets"));
        MSG(BOOL, id, BOOL, id, id *)(send(C("NSFileManager"), "defaultManager"),
                                      S("createDirectoryAtPath:withIntermediateDirectories:attributes:error:"), dir, YES,
                                      nil, NULL);
        char name[64], full[2048];
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        strftime(name, sizeof name, "image-%Y%m%d-%H%M%S", &tm);
        snprintf(full, sizeof full, "%s/%s.png", UTF8(dir), name);
        for (int k = 2; access(full, F_OK) == 0; k++) snprintf(full, sizeof full, "%s/%s-%d.png", UTF8(dir), name, k);
        if (!MSG(BOOL, id, BOOL)(data, S("writeToFile:atomically:"), NSS(full), YES)) {
            run_alert(T("无法保存图片。"), NULL, T("好"), NULL, NULL);
            return;
        }
        id u[1] = {file_url(NSS(full))};
        insert_file_links(d, sel_range(d), array(u, 1));
        return;
    }
    struct objc_super sup = {self, g_tv_super};
    SUPER(void, id)(&sup, _cmd, sender);
}

/* ------------------------------------------------------------------ */
/* outline table subclass: hover / pressed / current-section rows      */
/* ------------------------------------------------------------------ */

static Class g_table_super, g_tree_super, g_tree_cls, g_cell_super;

/* Sidebar rows are taller than one line of text: draw the content centred. */
static void cell_drawInterior(id self, SEL _cmd, CGRect frame, id view) {
    CGSize sz = MSG(CGSize, CGRect)(self, S("cellSizeForBounds:"), frame);
    CGRect r = frame;
    if (sz.height > 0 && sz.height < frame.size.height) {
        r.origin.y += (double)(long)((frame.size.height - sz.height) / 2);
        r.size.height = sz.height;
    }
    struct objc_super sup = {self, g_cell_super};
    SUPER(void, CGRect, id)(&sup, _cmd, r, view);
}

/* Row state of a sidebar table (outline or file tree), and its document. */
static RowState *row_state(id table, Doc **out) {
    for (Doc *d = g_docs; d; d = d->next) {
        if (d->table == table) { *out = d; return &d->head_rs; }
        if (d->tree == table) { *out = d; return &d->file_rs; }
    }
    return NULL;
}

static Class row_super(id self) {
    return MSG(BOOL, Class)(self, S("isKindOfClass:"), g_tree_cls) ? g_tree_super : g_table_super;
}

static int row_is_current(Doc *d, id table, long row) {
    if (table == d->table) return row == d->head_rs.active;
    FNode *n = node_at_row(d, row);
    return n && !n->is_dir && d->path_nfc && !strcmp(n->path, d->path_nfc);
}

static long row_at_event(id table, id ev) {
    CGPoint p = MSG(CGPoint)(ev, S("locationInWindow"));
    p = MSG(CGPoint, CGPoint, id)(table, S("convertPoint:fromView:"), p, nil);
    return MSG(long, CGPoint)(table, S("rowAtPoint:"), p);
}

/* Rounded row backgrounds: hover, pressed, and the current heading / file. */
static void ot_drawRow(id self, SEL _cmd, long row, CGRect clip) {
    Doc *d;
    RowState *rs = row_state(self, &d);
    if (rs && row >= 0) {
        int active = row_is_current(d, self, row), hover = row == rs->hover, pressed = row == rs->pressed;
        id base = active ? accent_color() : color("labelColor");
        double alpha = pressed ? (active ? 0.30 : 0.16) : active ? (hover ? 0.22 : 0.16) : hover ? 0.07 : 0;
        if (alpha > 0) {
            CGRect r = MSG_STRET(CGRect, long)(self, S("rectOfRow:"), row);
            r = CGRectInset(r, 8, 1);
            id path = MSG(id, CGRect, double, double)(C("NSBezierPath"), S("bezierPathWithRoundedRect:xRadius:yRadius:"), r, 6, 6);
            send(MSG(id, double)(base, S("colorWithAlphaComponent:"), alpha), "setFill");
            send(path, "fill");
        }
    }
    struct objc_super sup = {self, row_super(self)};
    SUPER(void, long, CGRect)(&sup, _cmd, row, clip);
}

static void ot_setHover(id self, long row) {
    Doc *d;
    RowState *rs = row_state(self, &d);
    if (!rs || rs->hover == row) return;
    rs->hover = (int)row;
    sendB(self, "setNeedsDisplay:", YES);
}

/* Clicking the sidebar of a background window acts right away. */
static BOOL ot_acceptsFirstMouse(id self, SEL _cmd, id ev) { return YES; }
static BOOL view_isFlipped(id self, SEL _cmd) { return YES; }

static void ot_mouseMoved(id self, SEL _cmd, id ev) { ot_setHover(self, row_at_event(self, ev)); }
static void ot_mouseEntered(id self, SEL _cmd, id ev) { ot_setHover(self, row_at_event(self, ev)); }
static void ot_mouseExited(id self, SEL _cmd, id ev) { ot_setHover(self, -1); }

static void ot_mouseDown(id self, SEL _cmd, id ev) {
    Doc *d;
    RowState *rs = row_state(self, &d);
    if (rs) {
        rs->pressed = (int)row_at_event(self, ev);
        send(self, "display"); /* show the pressed state before tracking starts */
        /* NSTableView may consume the first click just to activate the
           window, even with acceptsFirstMouse:. Track that click here. */
        rs->first_click = rs->pressed >= 0 && !getB(d->window, "isKeyWindow");
        if (rs->first_click) return;
    }
    struct objc_super sup = {self, row_super(self)};
    SUPER(void, id)(&sup, _cmd, ev); /* tracks until mouse-up, then sends the action */
    if ((rs = row_state(self, &d))) {
        rs->pressed = -1;
        sendB(self, "setNeedsDisplay:", YES);
    }
}

static void ot_mouseUp(id self, SEL _cmd, id ev) {
    Doc *d;
    RowState *rs = row_state(self, &d);
    if (!rs || !rs->first_click) {
        struct objc_super sup = {self, row_super(self)};
        SUPER(void, id)(&sup, _cmd, ev);
        return;
    }
    long row = rs->pressed;
    rs->first_click = 0;
    rs->pressed = -1;
    sendB(self, "setNeedsDisplay:", YES);
    if (row < 0 || row_at_event(self, ev) != row) return;
    if (self == d->tree) open_tree_row(d, row);
    else if (row < d->nheads) go_to_line(d, d->heads[row].line);
}

/* ------------------------------------------------------------------ */
/* application delegate                                               */
/* ------------------------------------------------------------------ */

static void app_newDocument(id self, SEL _cmd, id sender) { doc_new(1); }

static void app_openDocument(id self, SEL _cmd, id sender) {
    static const char *const exts[] = {"md", "markdown", "mdown", "mkd", "mkdn", "mdwn", "mdtext", "txt", "text", NULL};
    id panel = send(C("NSOpenPanel"), "openPanel");
    send1(panel, "setAllowedContentTypes:", content_types(exts));
    sendB(panel, "setAllowsMultipleSelection:", YES);
    if (getL(panel, "runModal") != 1) return;
    id urls = send(panel, "URLs");
    for (unsigned long i = 0; i < acount(urls); i++) open_path(UTF8(send(aget(urls, i), "path")));
}

static void app_openFolder(id self, SEL _cmd, id sender) {
    id panel = send(C("NSOpenPanel"), "openPanel");
    sendB(panel, "setCanChooseDirectories:", YES);
    sendB(panel, "setCanChooseFiles:", NO);
    sendB(panel, "setAllowsMultipleSelection:", NO);
    sendB(panel, "setCanCreateDirectories:", YES);
    send1(panel, "setPrompt:", NSS(T("打开")));
    send1(panel, "setMessage:", NSS(T("选择包含 Markdown 文档的文件夹")));
    if (getL(panel, "runModal") != 1) return;
    open_folder(UTF8(send(aget(send(panel, "URLs"), 0), "path")));
}

static void app_openRecent(id self, SEL _cmd, id sender) {
    id path = send(sender, "representedObject");
    if (access(UTF8(path), R_OK) != 0) {
        run_alert(T("文件已不存在。"), UTF8(path), T("好"), NULL, NULL);
        id list = send(send1(defaults(), "arrayForKey:", NSS("RecentFiles")), "mutableCopy");
        send1(list, "removeObject:", path);
        send2(defaults(), "setObject:forKey:", list, NSS("RecentFiles"));
        release(list);
        rebuild_recent_menu();
        return;
    }
    open_path(UTF8(path));
}

static void app_clearRecent(id self, SEL _cmd, id sender) {
    send1(defaults(), "removeObjectForKey:", NSS("RecentFiles"));
    rebuild_recent_menu();
}

static void app_showSample(id self, SEL _cmd, id sender) {
    static const char *const names[LANG_COUNT] = {"sample", "sample.zh-Hant", "sample.ja", "sample.en"};
    char *sample = read_resource(names[i18n_lang()], "md");
    if (!sample[0]) {
        free(sample);
        sample = read_resource("sample", "md");
    }
    Doc *d = key_doc();
    if (!doc_empty(d)) d = doc_new(1);
    set_text(d, NSS(sample));
    send1(d->window, "setTitle:", NSS(T("Markdown 语法示例")));
    free(sample);
}

/* ---- keyboard shortcuts ----
   Every command in the menus can get a different shortcut in 首选项 → 快捷键.
   The menus are the single source: the defaults are what build_menus assigns,
   changes are saved as {"action#tag": "modifiers:key"} (an empty key = none). */

enum { K_SHIFT = 1 << 17, K_CTRL = 1 << 18, K_OPT = 1 << 19, K_CMD = 1 << 20, K_MODS = K_SHIFT | K_CTRL | K_OPT | K_CMD };

static int zoom_wheel_event(id event) {
    Doc *d = doc_for_window(send(event, "window"));
    if (!d) return 0;
    if ((getL(event, "modifierFlags") & K_MODS) != K_CMD) {
        d->zoom_wheel = 0;
        return 0;
    }
    CGPoint p = MSG(CGPoint)(event, S("locationInWindow"));
    id hit = MSG(id, CGPoint)(send(d->split, "superview"), S("hitTest:"), p);
    if (!hit || (!MSG(BOOL, id)(hit, S("isDescendantOf:"), d->editor_view) &&
                 !MSG(BOOL, id)(hit, S("isDescendantOf:"), d->web))) return 0;
    long phase = getL(event, "phase");
    if (phase & (1 | 8 | 16)) d->zoom_wheel = 0; /* began, ended or cancelled */
    if (getL(event, "momentumPhase")) return 1;
    double delta = getD(event, "scrollingDeltaY");
    if (getB(event, "hasPreciseScrollingDeltas")) {
        d->zoom_wheel += delta;
        if (d->zoom_wheel > -40 && d->zoom_wheel < 40) return 1;
        delta = d->zoom_wheel;
        d->zoom_wheel = 0;
    }
    if (delta != 0) set_page_zoom(page_zoom_next(g_page_zoom, delta > 0 ? 1 : -1));
    return 1;
}

typedef struct {
    char id[96];
    id item, top;         /* the menu item, and the top-level menu it is in (retained) */
    char def_key[16];
    unsigned long def_mods;
} Cmd;
static Cmd *g_cmds;
static int g_ncmds;

/* uppercase letters are AppKit's shorthand for ⇧: store lowercase + K_SHIFT */
static void norm_key(const char *key, unsigned long mods, char *out, unsigned long *omods) {
    snprintf(out, 16, "%s", key);
    *omods = mods & K_MODS;
    if (out[0] >= 'A' && out[0] <= 'Z' && !out[1]) {
        out[0] = (char)(out[0] - 'A' + 'a');
        *omods |= K_SHIFT;
    }
}

static void item_key(id it, char *key, unsigned long *mods) {
    norm_key(UTF8(send(it, "keyEquivalent")), (unsigned long)getL(it, "keyEquivalentModifierMask"), key, mods);
}

static void shortcut_text(const char *key, unsigned long mods, char *out, size_t n) {
    out[0] = 0;
    if (!key[0]) return;
    snprintf(out, n, "%s%s%s%s", mods & K_CTRL ? "⌃" : "", mods & K_OPT ? "⌥" : "", mods & K_SHIFT ? "⇧" : "", mods & K_CMD ? "⌘" : "");
    size_t o = strlen(out);
    id ks = NSS(key);
    unsigned c = slen(ks) ? MSG(unsigned short, unsigned long)(ks, S("characterAtIndex:"), 0) : 0;
    static const struct { unsigned c; const char *s; } names[] = {
        {'\r', "↩"}, {'\t', "⇥"}, {' ', "Space"}, {0x1b, "⎋"}, {8, "⌫"}, {0x7f, "⌫"}, {0xF728, "⌦"}, {0xF700, "↑"}, {0xF701, "↓"},
        {0xF702, "←"}, {0xF703, "→"}, {0xF729, "↖"}, {0xF72B, "↘"}, {0xF72C, "⇞"}, {0xF72D, "⇟"}, {0, NULL}};
    for (int i = 0; names[i].s; i++)
        if (c == names[i].c) {
            snprintf(out + o, n - o, "%s", names[i].s);
            return;
        }
    if (c >= 0xF704 && c <= 0xF726) snprintf(out + o, n - o, "F%u", c - 0xF704 + 1);
    else snprintf(out + o, n - o, "%s", UTF8(send(ks, "uppercaseString")));
}

static void cmd_set(int i, const char *key, unsigned long mods) {
    send1(g_cmds[i].item, "setKeyEquivalent:", NSS(key));
    sendL(g_cmds[i].item, "setKeyEquivalentModifierMask:", (long)(key[0] ? mods : 0));
}

/* our commands only: titled by a translation key, not the window list, recent files or AppKit's additions */
static void collect_cmds(id menu, id top) {
    for (long i = 0; menu && i < getL(menu, "numberOfItems"); i++) {
        id it = MSG(id, long)(menu, S("itemAtIndex:"), i);
        id sub = send(it, "submenu");
        if (sub) {
            /* the Services menu is the system's; Open Recent is rebuilt whenever a file opens */
            if (sub != send(NSApp, "servicesMenu") && sub != g_recent_menu) collect_cmds(sub, top ? top : it);
            continue;
        }
        SEL a = MSG(SEL)(it, S("action"));
        if (!a || a == S("openRecent:") || getB(it, "isSeparatorItem") || !i18n_key(UTF8(send(it, "title")), i18n_lang())) continue;
        g_cmds = realloc(g_cmds, sizeof *g_cmds * (size_t)(g_ncmds + 1));
        Cmd *c = &g_cmds[g_ncmds++];
        snprintf(c->id, sizeof c->id, "%s#%ld", sel_getName(a), getL(it, "tag"));
        c->item = send(it, "retain");
        c->top = send(top, "retain");
        item_key(it, c->def_key, &c->def_mods);
    }
}

/* the saved shortcuts, over the menus' defaults */
static void shortcuts_apply_saved(void) {
    id saved = send1(defaults(), "dictionaryForKey:", NSS("Shortcuts"));
    for (int i = 0; i < g_ncmds && saved; i++) {
        id v = send1(saved, "objectForKey:", NSS(g_cmds[i].id));
        const char *s = v ? UTF8(v) : NULL, *colon = s ? strchr(s, ':') : NULL;
        if (colon) cmd_set(i, colon + 1, strtoul(s, NULL, 10));
    }
}

/* once, after build_menus: list the commands and their default shortcuts */
static void shortcuts_init(void) {
    id bar = send(NSApp, "mainMenu");
    for (long i = 0; i < getL(bar, "numberOfItems"); i++) {
        id top = MSG(id, long)(bar, S("itemAtIndex:"), i);
        collect_cmds(send(top, "submenu"), top);
    }
    shortcuts_apply_saved();
}

static void shortcut_save(int i) {
    char key[16];
    unsigned long mods;
    item_key(g_cmds[i].item, key, &mods);
    id dict = send(send1(defaults(), "dictionaryForKey:", NSS("Shortcuts")), "mutableCopy");
    if (!dict) dict = alloc_init("NSMutableDictionary");
    if (!strcmp(key, g_cmds[i].def_key) && (!key[0] || mods == g_cmds[i].def_mods)) {
        send1(dict, "removeObjectForKey:", NSS(g_cmds[i].id));
    } else {
        char v[64];
        snprintf(v, sizeof v, "%lu:%s", key[0] ? mods : 0, key);
        send2(dict, "setObject:forKey:", NSS(v), NSS(g_cmds[i].id));
    }
    send2(defaults(), "setObject:forKey:", dict, NSS("Shortcuts"));
    release(dict);
}

static int shortcut_owner(const char *key, unsigned long mods, int except) {
    for (int i = 0; i < g_ncmds; i++) {
        char k[16];
        unsigned long m;
        item_key(g_cmds[i].item, k, &m);
        if (i != except && k[0] && !strcmp(k, key) && m == mods) return i;
    }
    return -1;
}

static int cmd_index(const char *action, long tag) {
    for (int i = 0; i < g_ncmds; i++)
        if (MSG(SEL)(g_cmds[i].item, S("action")) == S(action) && getL(g_cmds[i].item, "tag") == tag) return i;
    return -1;
}

/* "粗体 (⌘B)": a toolbar tooltip with the command's current shortcut */
static id tool_tip(const char *label, const char *action, long tag) {
    int i = action ? cmd_index(action, tag) : -1;
    char sc[48] = "", buf[256];
    if (i >= 0) {
        char key[16];
        unsigned long mods;
        item_key(g_cmds[i].item, key, &mods);
        shortcut_text(key, mods, sc, sizeof sc);
    }
    if (sc[0]) snprintf(buf, sizeof buf, "%s (%s)", T(label), sc);
    else snprintf(buf, sizeof buf, "%s", T(label));
    return NSS(buf);
}

static void refresh_tool_tips(Doc *d) {
    id tb = send(d->window, "toolbar");
    id items = tb ? send(tb, "items") : nil;
    for (unsigned long k = 0; k < acount(items); k++) {
        id it = aget(items, k);
        const char *ident = UTF8(send(it, "itemIdentifier"));
        if (!strcmp(ident, "mode")) {
            static const char *const tips[3] = {N_("仅编辑器"), N_("分栏"), N_("仅预览（阅读模式）")};
            for (int m = 0; m < 3; m++) MSG(void, id, long)(send(it, "view"), S("setToolTip:forSegment:"), tool_tip(tips[m], "setViewMode:", m), m);
            continue;
        }
        for (int t = 0; TOOLS[t].ident; t++) {
            if (strcmp(ident, TOOLS[t].ident)) continue;
            id tip = tool_tip(TOOLS[t].tip, TOOLS[t].action, 0);
            send1(it, "setToolTip:", tip);
            id v = send(it, "view");
            if (v && is_kind(v, "NSSegmentedControl")) MSG(void, id, long)(v, S("setToolTip:forSegment:"), tip, 0);
        }
    }
}

/* ---- preferences window: 文字 / 外观 / 语言 ---- */

enum { PF_WELL_BG = TEXT_APPEARANCES * PF_COUNT, PF_WELL_ACCENT };
static id g_prefs, g_pf_pop[PF_COUNT], g_pf_field[PF_COUNT], g_pf_step[PF_COUNT];
static id g_pf_well[TEXT_APPEARANCES][PF_COUNT];
static id g_pf_theme, g_pf_transp, g_pf_transp_value, g_pf_bg_well, g_pf_accent_well, g_pf_lang;

/* what an unset color looks like, for the color wells */
static const char *const PF_DEFAULT_COLOR[PF_COUNT] = {"textColor", "labelColor", "labelColor", "labelColor"};

static id pf_label(id view, const char *text, CGRect fr, double size, double weight, const char *clr) {
    id l = send1(C("NSTextField"), "labelWithString:", NSS(text));
    send1(l, "setFont:", MSG(id, double, double)(C("NSFont"), S("systemFontOfSize:weight:"), size, weight));
    if (clr) send1(l, "setTextColor:", color(clr));
    sendR(l, "setFrame:", fr);
    send1(view, "addSubview:", l);
    return l;
}

/* a row label, right-aligned against the controls */
static id pf_row_label(id view, const char *text, double x, double w, double y) {
    id l = pf_label(view, text, (CGRect){{x, y}, {w, 17}}, 13, 0, NULL);
    sendL(l, "setAlignment:", 1);
    return l;
}

/* a note under a control, wrapping; tall enough for the longest translation */
static id pf_note(id view, const char *text, CGRect fr) {
    id l = send1(C("NSTextField"), "wrappingLabelWithString:", NSS(text));
    send1(l, "setFont:", MSG(id, double, double)(C("NSFont"), S("systemFontOfSize:weight:"), 11, 0));
    send1(l, "setTextColor:", color("secondaryLabelColor"));
    sendR(l, "setFrame:", fr);
    send1(view, "addSubview:", l);
    return l;
}

static void pf_target(id control, const char *action) {
    send1(control, "setTarget:", g_app_delegate);
    MSG(void, SEL)(control, S("setAction:"), S(action));
}

static void pf_add_item(id menu, const char *title, id family, int enabled) {
    id it = MSG(id, id, SEL, id)(send(C("NSMenuItem"), "alloc"), S("initWithTitle:action:keyEquivalent:"), NSS(title), (SEL)0,
                                 NSS(""));
    send1(it, "setRepresentedObject:", family);
    sendB(it, "setEnabled:", enabled);
    send1(menu, "addItem:", it);
    release(it);
}

/* Font family menu: the default first, then monospaced families (for the
   editor and code), then the rest. Titles are localized; items carry the family name. */
static id pf_popup(id view, CGRect fr, int mono_first, const char *def_title) {
    id pop = MSG(id, CGRect, BOOL)(send(C("NSPopUpButton"), "alloc"), S("initWithFrame:pullsDown:"), fr, NO);
    sendB(pop, "setAutoenablesItems:", NO);
    id menu = send(pop, "menu");
    pf_add_item(menu, def_title, nil, 1);
    id fm = send(C("NSFontManager"), "sharedFontManager");
    id fams = MSG(id, SEL)(send(fm, "availableFontFamilies"), S("sortedArrayUsingSelector:"), S("localizedCaseInsensitiveCompare:"));
    id mono = alloc_init("NSMutableSet");
    id names = MSG(id, unsigned long)(fm, S("availableFontNamesWithTraits:"), 0x400 /* NSFixedPitchFontMask */);
    for (unsigned long i = 0; i < acount(names); i++) {
        id f = MSG(id, id, double)(C("NSFont"), S("fontWithName:size:"), aget(names, i), 12);
        if (f) send1(mono, "addObject:", send(f, "familyName"));
    }
    for (int pass = mono_first ? 0 : 1; pass < 2; pass++) {
        send1(menu, "addItem:", send(C("NSMenuItem"), "separatorItem"));
        if (mono_first) pf_add_item(menu, pass == 0 ? T("等宽字体") : T("其他字体"), nil, 0);
        for (unsigned long i = 0; i < acount(fams); i++) {
            id fam = aget(fams, i);
            int is_mono = MSG(BOOL, id)(mono, S("containsObject:"), fam);
            if (mono_first && is_mono != (pass == 0)) continue;
            if (UTF8(fam)[0] == '.') continue; /* hidden system families */
            id title = MSG(id, id, id)(fm, S("localizedNameForFamily:face:"), fam, nil);
            pf_add_item(menu, UTF8(title ? title : fam), fam, 1);
        }
    }
    release(mono);
    pf_target(pop, "prefsChanged:");
    send1(view, "addSubview:", pop);
    release(pop);
    return pop;
}

static id pf_well(id view, CGRect fr, long tag) {
    id w = MSG(id, CGRect)(send(C("NSColorWell"), "alloc"), S("initWithFrame:"), fr);
    sendL(w, "setTag:", tag);
    pf_target(w, "prefsChanged:");
    send1(view, "addSubview:", w);
    release(w);
    id r = MSG(id, id, id, SEL)(C("NSButton"), S("buttonWithImage:target:action:"), symbol("arrow.counterclockwise", T("使用默认颜色")),
                                g_app_delegate, S("prefsResetColor:"));
    sendB(r, "setBordered:", NO);
    send1(r, "setTitle:", NSS(""));
    sendL(r, "setTag:", tag);
    send1(r, "setToolTip:", NSS(T("使用默认颜色")));
    send1(r, "setContentTintColor:", color("secondaryLabelColor"));
    sendR(r, "setFrame:", (CGRect){{fr.origin.x + fr.size.width + 4, fr.origin.y + 2}, {20, 20}});
    send1(view, "addSubview:", r);
    return w;
}

static id pf_reset_button(id view, double W, long tag) {
    id b = MSG(id, id, id, SEL)(C("NSButton"), S("buttonWithTitle:target:action:"), NSS(T("恢复默认")), g_app_delegate, S("prefsReset:"));
    sendL(b, "setTag:", tag);
    sendR(b, "setFrame:", (CGRect){{W - 20 - 150, 16}, {150, 32}});
    send1(view, "addSubview:", b);
    return b;
}

/* 文字: font, size and color for the editor, preview text, headings and code blocks */
static id pf_text_page(void) {
    const double W = 600, H = 300, LX = 16, LW = 110, PX = 132, SX = 367, CX = 460, CW = 68;
    id v = MSG(id, CGRect)(send(C("NSView"), "alloc"), S("initWithFrame:"), (CGRect){{0, 0}, {W, H}});
    double y = H - 36;
    pf_label(v, T("字体"), (CGRect){{PX + 2, y}, {200, 16}}, 11, 0.3, "secondaryLabelColor");
    pf_label(v, T("字号"), (CGRect){{SX, y}, {80, 16}}, 11, 0.3, "secondaryLabelColor");
    pf_label(v, T("浅色"), (CGRect){{CX, y}, {CW, 16}}, 11, 0.3, "secondaryLabelColor");
    pf_label(v, T("深色"), (CGRect){{CX + CW, y}, {CW, 16}}, 11, 0.3, "secondaryLabelColor");
    static const char *const rows[PF_COUNT] = {N_("编辑器"), N_("预览正文"), N_("标题"), N_("代码块")};
    static const char *const defs[PF_COUNT] = {N_("默认（系统等宽字体）"), N_("默认（系统字体）"), N_("默认（与正文相同）"),
                                               N_("默认（系统等宽字体）")};
    y -= 36;
    for (int k = 0; k < PF_COUNT; k++, y -= 38) {
        pf_row_label(v, T(rows[k]), LX, LW, y + 5);
        g_pf_pop[k] = pf_popup(v, (CGRect){{PX, y}, {219, 26}}, k == PF_EDITOR || k == PF_CODE, T(defs[k]));
        id f = MSG(id, CGRect)(send(C("NSTextField"), "alloc"), S("initWithFrame:"), (CGRect){{SX, y + 2}, {46, 22}});
        sendL(f, "setAlignment:", 2);
        sendB(send(f, "cell"), "setSendsActionOnEndEditing:", YES); /* apply when focus leaves, not only on Return */
        pf_target(f, "prefsChanged:");
        send1(v, "addSubview:", f);
        release(f);
        g_pf_field[k] = f;
        id st = MSG(id, CGRect)(send(C("NSStepper"), "alloc"), S("initWithFrame:"), (CGRect){{SX + 48, y}, {19, 27}});
        sendD(st, "setMinValue:", k == PF_HEAD ? HEAD_MIN : FONT_MIN);
        sendD(st, "setMaxValue:", k == PF_HEAD ? HEAD_MAX : FONT_MAX);
        sendD(st, "setIncrement:", k == PF_HEAD ? 10 : 1);
        sendB(st, "setValueWraps:", NO);
        pf_target(st, "prefsChanged:");
        send1(v, "addSubview:", st);
        release(st);
        g_pf_step[k] = st;
        pf_label(v, k == PF_HEAD ? "%" : "pt", (CGRect){{SX + 70, y + 5}, {24, 17}}, 13, 0, "secondaryLabelColor");
        for (int a = 0; a < TEXT_APPEARANCES; a++) {
            id well = pf_well(v, (CGRect){{CX + a * CW, y + 1}, {39, 24}}, a * PF_COUNT + k);
            g_pf_well[a][k] = well;
            const char *label = a == TEXT_LIGHT ? T("浅色模式文字颜色") : T("深色模式文字颜色");
            send1(well, "setToolTip:", NSS(label));
            send1(well, "setAccessibilityLabel:", concat(NSS(T(rows[k])), concat(NSS(" "), NSS(label))));
        }
    }
    pf_note(v, T("代码块的字体和颜色在编辑器和预览中都会使用；标题的字体和大小用于预览，颜色也用于编辑器。"),
            (CGRect){{PX, 56}, {W - PX - 20, 44}});
    pf_reset_button(v, W, 0);
    return v;
}

/* 外观: light / dark, background transparency, background and accent colors */
static id pf_appearance_page(void) {
    const double W = 600, H = 300, LX = 16, LW = 170, CX = 196;
    id v = MSG(id, CGRect)(send(C("NSView"), "alloc"), S("initWithFrame:"), (CGRect){{0, 0}, {W, H}});
    double y = H - 50;
    pf_row_label(v, T("主题"), LX, LW, y + 4);
    id labels[3] = {NSS(T("跟随系统")), NSS(T("浅色")), NSS(T("深色"))};
    g_pf_theme = MSG(id, id, unsigned long, id, SEL)(C("NSSegmentedControl"), S("segmentedControlWithLabels:trackingMode:target:action:"),
                                                     array(labels, 3), 0, g_app_delegate, S("prefsChanged:"));
    sendR(g_pf_theme, "setFrame:", (CGRect){{CX, y}, {330, 26}});
    for (int i = 0; i < 3; i++) MSG(void, double, long)(g_pf_theme, S("setWidth:forSegment:"), 108, i);
    send1(v, "addSubview:", g_pf_theme);
    y -= 44;
    pf_row_label(v, T("背景透明度"), LX, LW, y + 4);
    g_pf_transp = MSG(id, CGRect)(send(C("NSSlider"), "alloc"), S("initWithFrame:"), (CGRect){{CX, y}, {260, 24}});
    sendD(g_pf_transp, "setMinValue:", 0);
    sendD(g_pf_transp, "setMaxValue:", 70);
    sendB(g_pf_transp, "setContinuous:", YES);
    pf_target(g_pf_transp, "prefsChanged:");
    send1(v, "addSubview:", g_pf_transp);
    release(g_pf_transp);
    g_pf_transp_value = pf_label(v, "0%", (CGRect){{CX + 268, y + 4}, {50, 17}}, 13, 0, "secondaryLabelColor");
    pf_note(v, T("提高透明度后，可以透过窗口背景看到桌面。"), (CGRect){{CX, y - 30}, {W - CX - 20, 30}});
    y -= 76;
    pf_row_label(v, T("背景颜色"), LX, LW, y + 4);
    g_pf_bg_well = pf_well(v, (CGRect){{CX, y}, {44, 24}}, PF_WELL_BG);
    y -= 38;
    pf_row_label(v, T("强调色"), LX, LW, y + 4);
    g_pf_accent_well = pf_well(v, (CGRect){{CX, y}, {44, 24}}, PF_WELL_ACCENT);
    pf_note(v, T("强调色用于链接、编辑器中的标题和侧边栏的当前项。"), (CGRect){{CX, y - 32}, {W - CX - 20, 30}});
    pf_reset_button(v, W, 1);
    return v;
}

/* 语言: follow the system, or one of the four languages */
static id pf_language_page(void) {
    const double W = 600, H = 170, LX = 16, LW = 170, CX = 196;
    id v = MSG(id, CGRect)(send(C("NSView"), "alloc"), S("initWithFrame:"), (CGRect){{0, 0}, {W, H}});
    double y = H - 50;
    pf_row_label(v, T("语言"), LX, LW, y + 5);
    g_pf_lang = MSG(id, CGRect, BOOL)(send(C("NSPopUpButton"), "alloc"), S("initWithFrame:pullsDown:"), (CGRect){{CX, y}, {260, 26}}, NO);
    id menu = send(g_pf_lang, "menu");
    pf_add_item(menu, T("跟随系统"), nil, 1); /* titled with the system language in prefs_refresh */
    sendL(MSG(id, long)(menu, S("itemAtIndex:"), 0), "setTag:", -1);
    send1(menu, "addItem:", send(C("NSMenuItem"), "separatorItem"));
    for (int l = 0; l < LANG_COUNT; l++) {
        pf_add_item(menu, i18n_native_name(l), nil, 1);
        sendL(MSG(id, long)(menu, S("itemAtIndex:"), getL(menu, "numberOfItems") - 1), "setTag:", l);
    }
    pf_target(g_pf_lang, "prefsChanged:");
    send1(v, "addSubview:", g_pf_lang);
    release(g_pf_lang);
    pf_note(v, T("更改后立即生效。文件对话框等由系统提供的文字会在下次打开 App 时切换。"), (CGRect){{CX, y - 52}, {W - CX - 20, 44}});
    return v;
}

/* 快捷键: every command with its shortcut; click one and press the new keys */
static id g_sc_doc, g_sc_scroll, g_sc_search, g_sc_hint, *g_sc_rows, *g_sc_btns, *g_sc_heads;
static int g_sc_rec = -1; /* the command being recorded */
static int g_sc_n;        /* rows on the page (= g_ncmds when it was built) */
static id g_sc_monitor;

static void sc_hint(const char *text, int error) {
    send1(g_sc_hint, "setStringValue:", NSS(text));
    send1(g_sc_hint, "setTextColor:", color(error ? "systemRedColor" : "secondaryLabelColor"));
}

static void sc_refresh_buttons(void) {
    for (int i = 0; g_sc_btns && i < g_sc_n; i++) {
        char key[16], txt[48];
        unsigned long mods;
        item_key(g_cmds[i].item, key, &mods);
        shortcut_text(key, mods, txt, sizeof txt);
        send1(g_sc_btns[i], "setTitle:", NSS(i == g_sc_rec ? T("请按下快捷键…") : txt[0] ? txt : T("未设置")));
    }
}

/* show the commands whose name or shortcut contains the search text, grouped by menu */
static void sc_layout(void) {
    if (!g_sc_doc) return;
    id q = send(g_sc_search, "stringValue");
    double W = getRect(g_sc_doc, "frame").size.width, y = 4;
    for (int i = 0; i < g_sc_n; i++) {
        if (i == 0 || g_cmds[i].top != g_cmds[i - 1].top) { /* a new group: show its header if any row matches */
            int any = 0;
            for (int j = i; j < g_sc_n && g_cmds[j].top == g_cmds[i].top; j++) {
                char key[16], txt[48];
                unsigned long mods;
                item_key(g_cmds[j].item, key, &mods);
                shortcut_text(key, mods, txt, sizeof txt);
                any |= !slen(q) || MSG(BOOL, id)(send(g_cmds[j].item, "title"), S("localizedCaseInsensitiveContainsString:"), q) ||
                       MSG(BOOL, id)(NSS(txt), S("localizedCaseInsensitiveContainsString:"), q);
            }
            sendB(g_sc_heads[i], "setHidden:", !any);
            if (any) {
                if (y > 4) y += 8;
                sendR(g_sc_heads[i], "setFrame:", (CGRect){{6, y}, {W - 12, 20}});
                y += 24;
            }
        }
        char key[16], txt[48];
        unsigned long mods;
        item_key(g_cmds[i].item, key, &mods);
        shortcut_text(key, mods, txt, sizeof txt);
        int show = !slen(q) || MSG(BOOL, id)(send(g_cmds[i].item, "title"), S("localizedCaseInsensitiveContainsString:"), q) ||
                   MSG(BOOL, id)(NSS(txt), S("localizedCaseInsensitiveContainsString:"), q);
        sendB(g_sc_rows[i], "setHidden:", !show);
        if (!show) continue;
        sendR(g_sc_rows[i], "setFrame:", (CGRect){{0, y}, {W, 30}});
        y += 30;
    }
    double vh = getRect(send(g_sc_scroll, "contentView"), "bounds").size.height;
    sendR(g_sc_doc, "setFrame:", (CGRect){{0, 0}, {W, y + 6 > vh ? y + 6 : vh}});
}

static void sc_stop(void) {
    if (g_sc_monitor) {
        send1(C("NSEvent"), "removeMonitor:", g_sc_monitor);
        release(g_sc_monitor);
        g_sc_monitor = nil;
    }
    g_sc_rec = -1;
    sc_refresh_buttons();
}

static void shortcuts_changed(void) {
    sc_refresh_buttons();
    for (Doc *d = g_docs; d; d = d->next) refresh_tool_tips(d);
}

/* Give command i the shortcut key+mods ("" clears it); a command already using it loses it. */
static void sc_assign(int i, const char *key, unsigned long mods) {
    int j = key[0] ? shortcut_owner(key, mods, i) : -1;
    if (j >= 0) {
        char txt[48], msg[512];
        shortcut_text(key, mods, txt, sizeof txt);
        snprintf(msg, sizeof msg, T("%s 原来属于“%s”，已从那里移除。"), txt, UTF8(send(g_cmds[j].item, "title")));
        cmd_set(j, "", 0);
        shortcut_save(j);
        sc_hint(msg, 0);
    } else {
        sc_hint(T("点按快捷键后按下新的组合键；按 Delete 清除，按 Esc 取消。"), 0);
    }
    cmd_set(i, key, mods);
    shortcut_save(i);
    shortcuts_changed();
}

/* A key press while recording: Esc cancels, Delete clears, anything with ⌘ or ⌃ (or an F key) is the new shortcut. */
static int sc_key(int i, unsigned short code, unsigned long flags, id chars, id plain) {
    unsigned long mods = flags & K_MODS;
    if (code == 53 && !mods) return 1; /* Esc */
    if ((code == 51 || code == 117) && !mods) { /* Delete / forward delete */
        sc_assign(i, "", 0);
        return 1;
    }
    unsigned c = chars && slen(chars) ? MSG(unsigned short, unsigned long)(chars, S("characterAtIndex:"), 0) : 0;
    int fkey = c >= 0xF704 && c <= 0xF726;
    if (!(mods & (K_CMD | K_CTRL)) && !fkey) {
        sc_hint(T("快捷键需要包含 ⌘ 或 ⌃。"), 1);
        return 0;
    }
    id k = c >= 0xF700 && c <= 0xF8FF ? chars : send(plain && slen(plain) ? plain : chars, "lowercaseString");
    if (!k || !slen(k)) return 0;
    if (code == 36) k = NSS("\r"); /* Return */
    if (code == 48) k = NSS("\t");
    char key[16];
    snprintf(key, sizeof key, "%s", UTF8(k));
    sc_assign(i, key, mods);
    return 1;
}

static void app_scRecord(id self, SEL _cmd, id sender) {
    int i = (int)getL(sender, "tag");
    sc_stop();
    g_sc_rec = i;
    sc_refresh_buttons();
    sc_hint(T("点按快捷键后按下新的组合键；按 Delete 清除，按 Esc 取消。"), 0);
    id (^handler)(id) = ^id(id ev) {
        if (g_sc_rec < 0) return ev;
        unsigned long type = (unsigned long)getL(ev, "type");
        if (type == 1 /* left mouse down */) { /* a click anywhere else ends recording */
            id hit = nil;
            if (send(ev, "window") == g_prefs)
                hit = MSG(id, CGPoint)(send(send(g_prefs, "contentView"), "superview"), S("hitTest:"), MSG(CGPoint)(ev, S("locationInWindow")));
            if (hit != g_sc_btns[g_sc_rec]) sc_stop();
            return ev;
        }
        id plain = MSG(BOOL, SEL)(ev, S("respondsToSelector:"), S("charactersByApplyingModifiers:"))
                       ? MSG(id, unsigned long)(ev, S("charactersByApplyingModifiers:"), 0)
                       : send(ev, "charactersIgnoringModifiers");
        if (sc_key(g_sc_rec, (unsigned short)getL(ev, "keyCode"), (unsigned long)getL(ev, "modifierFlags"),
                   send(ev, "charactersIgnoringModifiers"), plain))
            sc_stop();
        return nil; /* never type or trigger a menu while recording */
    };
    g_sc_monitor = send(MSG(id, unsigned long long, void *)(C("NSEvent"), S("addLocalMonitorForEventsMatchingMask:handler:"),
                                                            (1ULL << 10) | (1ULL << 1), (void *)handler),
                        "retain");
}

static void app_scSearch(id self, SEL _cmd, id sender) { sc_layout(); }

static id pf_shortcuts_page(void) {
    const double W = 600, H = 470;
    id v = MSG(id, CGRect)(send(C("NSView"), "alloc"), S("initWithFrame:"), (CGRect){{0, 0}, {W, H}});
    g_sc_search = MSG(id, CGRect)(send(C("NSSearchField"), "alloc"), S("initWithFrame:"), (CGRect){{20, H - 46}, {W - 40, 24}});
    send1(g_sc_search, "setPlaceholderString:", NSS(T("搜索命令")));
    sendB(g_sc_search, "setSendsSearchStringImmediately:", YES);
    pf_target(g_sc_search, "scSearch:");
    send1(v, "addSubview:", g_sc_search);
    release(g_sc_search);
    g_sc_scroll = MSG(id, CGRect)(send(C("NSScrollView"), "alloc"), S("initWithFrame:"), (CGRect){{20, 74}, {W - 40, H - 46 - 74 - 10}});
    sendB(g_sc_scroll, "setHasVerticalScroller:", YES);
    sendL(g_sc_scroll, "setBorderType:", 2); /* bezel */
    double DW = W - 40 - 18;
    g_sc_doc = MSG(id, CGRect)(send(C("MDFlippedView"), "alloc"), S("initWithFrame:"), (CGRect){{0, 0}, {DW, 100}});
    send1(g_sc_scroll, "setDocumentView:", g_sc_doc);
    release(g_sc_doc);
    send1(v, "addSubview:", g_sc_scroll);
    release(g_sc_scroll);
    free(g_sc_rows);
    free(g_sc_btns);
    free(g_sc_heads);
    g_sc_rows = calloc((size_t)g_ncmds + 1, sizeof *g_sc_rows);
    g_sc_btns = calloc((size_t)g_ncmds + 1, sizeof *g_sc_btns);
    g_sc_heads = calloc((size_t)g_ncmds + 1, sizeof *g_sc_heads);
    g_sc_n = g_ncmds;
    for (int i = 0; i < g_ncmds; i++) {
        if (i == 0 || g_cmds[i].top != g_cmds[i - 1].top) {
            id h = send1(C("NSTextField"), "labelWithString:", send(g_cmds[i].top, "title"));
            send1(h, "setFont:", MSG(id, double, double)(C("NSFont"), S("systemFontOfSize:weight:"), 12, 0.4));
            send1(h, "setTextColor:", color("secondaryLabelColor"));
            send1(g_sc_doc, "addSubview:", h);
            g_sc_heads[i] = h;
        }
        id row = MSG(id, CGRect)(send(C("NSView"), "alloc"), S("initWithFrame:"), (CGRect){{0, 0}, {DW, 30}});
        id l = send1(C("NSTextField"), "labelWithString:", send(g_cmds[i].item, "title"));
        sendR(l, "setFrame:", (CGRect){{18, 6}, {DW - 200, 18}});
        sendL(l, "setLineBreakMode:", 4);
        send1(row, "addSubview:", l);
        id b = MSG(id, id, id, SEL)(C("NSButton"), S("buttonWithTitle:target:action:"), NSS(""), g_app_delegate, S("scRecord:"));
        sendL(b, "setTag:", i);
        sendR(b, "setFrame:", (CGRect){{DW - 176, 1}, {168, 28}});
        send1(row, "addSubview:", b);
        g_sc_btns[i] = b;
        send1(g_sc_doc, "addSubview:", row);
        release(row);
        g_sc_rows[i] = row;
    }
    g_sc_hint = send1(C("NSTextField"), "wrappingLabelWithString:", NSS(T("点按快捷键后按下新的组合键；按 Delete 清除，按 Esc 取消。")));
    send1(g_sc_hint, "setFont:", MSG(id, double, double)(C("NSFont"), S("systemFontOfSize:weight:"), 11, 0));
    send1(g_sc_hint, "setTextColor:", color("secondaryLabelColor"));
    sendR(g_sc_hint, "setFrame:", (CGRect){{20, 18}, {W - 20 - 190, 44}});
    send1(v, "addSubview:", g_sc_hint);
    pf_reset_button(v, W, 2);
    sc_refresh_buttons();
    sc_layout();
    return v;
}

static void pf_add_tab(id tabvc, id view, const char *title, const char *sym) {
    id vc = MSG(id, id, id)(send(C("NSViewController"), "alloc"), S("initWithNibName:bundle:"), nil, nil);
    send1(vc, "setView:", view);
    MSG(void, CGSize)(vc, S("setPreferredContentSize:"), getRect(view, "frame").size);
    send1(vc, "setTitle:", NSS(title));
    id item = send1(C("NSTabViewItem"), "tabViewItemWithViewController:", vc);
    send1(item, "setLabel:", NSS(title));
    id img = symbol(sym, title);
    if (img) send1(item, "setImage:", img);
    send1(tabvc, "addTabViewItem:", item);
    release(vc);
    release(view);
}

static void prefs_refresh(void) {
    if (!g_prefs) return;
    sc_refresh_buttons();
    for (int k = 0; k < PF_COUNT; k++) {
        long i = g_fp[k].family[0] ? MSG(long, id)(g_pf_pop[k], S("indexOfItemWithRepresentedObject:"), NSS(g_fp[k].family)) : 0;
        sendL(g_pf_pop[k], "selectItemAtIndex:", i < 0 ? 0 : i);
        sendL(g_pf_field[k], "setIntegerValue:", (long)g_fp[k].size);
        sendD(g_pf_step[k], "setDoubleValue:", g_fp[k].size);
        for (int a = 0; a < TEXT_APPEARANCES; a++) {
            id c = pref_color(g_fp[k].color[a], PF_DEFAULT_COLOR[k]);
            send1(g_pf_well[a][k], "setColor:", resolve_color(c, appearance_for_text(a)));
        }
    }
    sendL(g_pf_theme, "setSelectedSegment:", g_theme);
    sendD(g_pf_transp, "setDoubleValue:", g_transparency * 100);
    char pct[16];
    snprintf(pct, sizeof pct, "%d%%", (int)(g_transparency * 100 + 0.5));
    send1(g_pf_transp_value, "setStringValue:", NSS(pct));
    send1(g_pf_bg_well, "setColor:", pref_color(g_bg_color, "textBackgroundColor"));
    send1(g_pf_accent_well, "setColor:", accent_color());
    char sys[128];
    snprintf(sys, sizeof sys, T("跟随系统（%s）"), i18n_native_name(system_lang()));
    send1(MSG(id, long)(send(g_pf_lang, "menu"), S("itemAtIndex:"), 0), "setTitle:", NSS(sys));
    MSG(BOOL, long)(g_pf_lang, S("selectItemWithTag:"), g_lang_pref >= 0 && g_lang_pref < LANG_COUNT ? g_lang_pref : -1);
}

static void build_prefs(void) {
    id tabvc = alloc_init("NSTabViewController");
    sendL(tabvc, "setTabStyle:", 2); /* toolbar, like System Settings panes of old */
    pf_add_tab(tabvc, pf_text_page(), T("文字"), "text.alignleft");
    pf_add_tab(tabvc, pf_appearance_page(), T("外观"), "paintpalette");
    pf_add_tab(tabvc, pf_language_page(), T("语言"), "globe");
    pf_add_tab(tabvc, pf_shortcuts_page(), T("快捷键"), "keyboard");
    g_prefs = send(send1(C("NSWindow"), "windowWithContentViewController:", tabvc), "retain");
    release(tabvc);
    sendL(g_prefs, "setStyleMask:", 1 | 2 | 4); /* titled, closable, miniaturizable: not resizable */
    if (MSG(BOOL, SEL)(g_prefs, S("respondsToSelector:"), S("setToolbarStyle:"))) sendL(g_prefs, "setToolbarStyle:", 2);
    sendB(g_prefs, "setReleasedWhenClosed:", NO);
    send(g_prefs, "center");
    send1(g_prefs, "setFrameAutosaveName:", NSS("Preferences")); /* restores the saved position, if any */
}

static void app_showPreferences(id self, SEL _cmd, id sender) {
    if (!g_prefs) build_prefs();
    prefs_refresh();
    send1(g_prefs, "makeKeyAndOrderFront:", nil);
}

static void app_prefsChanged(id self, SEL _cmd, id sender) {
    for (int k = 0; k < PF_COUNT; k++) {
        if (sender == g_pf_step[k]) g_fp[k].size = getD(sender, "doubleValue");
        else if (sender == g_pf_field[k]) g_fp[k].size = (double)getL(sender, "integerValue");
        else if (sender == g_pf_pop[k]) {
            id fam = send(send(sender, "selectedItem"), "representedObject");
            snprintf(g_fp[k].family, sizeof g_fp[k].family, "%s", fam ? UTF8(fam) : "");
        }
        for (int a = 0; a < TEXT_APPEARANCES; a++)
            if (sender == g_pf_well[a][k]) color_hex(send(sender, "color"), g_fp[k].color[a]);
    }
    if (sender == g_pf_theme) g_theme = (int)getL(sender, "selectedSegment");
    else if (sender == g_pf_transp) g_transparency = getD(sender, "doubleValue") / 100.0;
    else if (sender == g_pf_bg_well) color_hex(send(sender, "color"), g_bg_color);
    else if (sender == g_pf_accent_well) color_hex(send(sender, "color"), g_accent);
    else if (sender == g_pf_lang) {
        g_lang_pref = (int)getL(send(sender, "selectedItem"), "tag");
        apply_language();
    }
    apply_settings(); /* clamps, saves and refreshes the controls */
}

static void app_prefsResetColor(id self, SEL _cmd, id sender) {
    long tag = getL(sender, "tag");
    if (tag >= 0 && tag < PF_WELL_BG) g_fp[tag % PF_COUNT].color[tag / PF_COUNT][0] = 0;
    else if (tag == PF_WELL_BG) g_bg_color[0] = 0;
    else if (tag == PF_WELL_ACCENT) g_accent[0] = 0;
    apply_settings();
}

/* 恢复默认 on the 文字 page (tag 0), the 外观 page (tag 1) or the 快捷键 page (tag 2) */
static void app_prefsReset(id self, SEL _cmd, id sender) {
    if (getL(sender, "tag") == 2) {
        sc_stop();
        for (int i = 0; i < g_ncmds; i++) cmd_set(i, g_cmds[i].def_key, g_cmds[i].def_mods);
        send1(defaults(), "removeObjectForKey:", NSS("Shortcuts"));
        sc_hint(T("点按快捷键后按下新的组合键；按 Delete 清除，按 Esc 取消。"), 0);
        shortcuts_changed();
        sc_layout();
        return;
    }
    if (getL(sender, "tag") == 1) {
        g_theme = THEME_SYSTEM;
        g_transparency = 0;
        g_bg_color[0] = g_accent[0] = 0;
    } else {
        for (int k = 0; k < PF_COUNT; k++) {
            g_fp[k].family[0] = 0;
            for (int a = 0; a < TEXT_APPEARANCES; a++) g_fp[k].color[a][0] = 0;
            g_fp[k].size = FP_DEFAULT_SIZE[k];
        }
    }
    apply_settings();
}

static void app_openURLs(id self, SEL _cmd, id app, id urls) {
    for (unsigned long i = 0; i < acount(urls); i++) {
        id u = aget(urls, i);
        if (getB(u, "isFileURL")) open_path(UTF8(send(u, "path")));
    }
}

/* ---- Handoff, iPad → Mac ----
   The iPad app offers the same activity (local.mdeditor.document, {path, line, v}).
   Continuing it opens the file in iCloud Drive (downloading it first if it is only
   in the cloud) and shows the same source line at the top. */

static char g_mobile_docs[1024]; /* the iCloud root; "" = ~/Library/Mobile Documents (the self-test points it elsewhere) */

static id mobile_docs_root(void) {
    return g_mobile_docs[0] ? NSS(g_mobile_docs) : send(NSS("~/Library/Mobile Documents"), "stringByExpandingTildeInPath");
}

/* the local file for a Handoff path such as "com~apple~CloudDocs/笔记/a.md"; nil unless it is a plain relative path */
static id handoff_local_path(const char *rel) {
    if (!rel || !rel[0] || rel[0] == '/') return nil;
    for (const char *p = rel; *p;) { /* no ".." components */
        const char *e = strchr(p, '/');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        if (n == 2 && p[0] == '.' && p[1] == '.') return nil;
        p += n + (e ? 1 : 0);
    }
    return send1(mobile_docs_root(), "stringByAppendingPathComponent:", NSS(rel));
}

static Doc *doc_with_path(id path) {
    id real = send(path, "stringByResolvingSymlinksInPath");
    for (Doc *d = g_docs; d; d = d->next)
        if (d->path && str_eq(send(d->path, "stringByResolvingSymlinksInPath"), real)) return d;
    return NULL;
}

/* put fractional source line fline at the top of the editor and the preview */
static void doc_show_line(Doc *d, double fline) {
    if (fline < 0) fline = 0;
    d->pv_top = fline;
    d->pv_bottom = 0;
    if (d->shown_e) scroll_editor_to(d, fline, 0);
    d->has_goto = !d->loaded; /* else applied when the preview has loaded */
    d->goto_line = fline;
    if (d->loaded) preview_to(d, fline, 0);
    follow_editor(d);
}

static void handoff_open_now(id path, double line) {
    open_path(UTF8(path));
    Doc *d = doc_with_path(path);
    if (!d) return;
    send1(d->window, "makeKeyAndOrderFront:", nil);
    doc_show_line(d, line);
}

static void handoff_failed(const char *fmt, id path) {
    char msg[1200];
    snprintf(msg, sizeof msg, fmt, UTF8(send(path, "lastPathComponent")));
    run_alert(msg, NULL, T("好"), NULL, NULL);
}

/* wait for iCloud to download the file (up to 60 s), then open it */
static void handoff_wait(id path, double line, int tries) {
    if (MSG(BOOL, id)(send(C("NSFileManager"), "defaultManager"), S("fileExistsAtPath:"), path)) {
        handoff_open_now(path, line);
        release(path);
        return;
    }
    if (tries <= 0) {
        handoff_failed(T("无法从 iCloud 云盘下载“%s”。"), path);
        release(path);
        return;
    }
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 500 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ handoff_wait(path, line, tries - 1); });
}

enum { HO_OPENED, HO_DOWNLOADING, HO_MISSING, HO_BAD };

/* Open what another device handed off: relative iCloud path + 0-based line. */
static int handoff_receive(const char *rel, double line) {
    id path = handoff_local_path(rel);
    if (!path || !has_ext(rel, MD_EXTS)) return HO_BAD;
    if (MSG(BOOL, id)(send(C("NSFileManager"), "defaultManager"), S("fileExistsAtPath:"), path)) {
        handoff_open_now(path, line);
        return HO_OPENED;
    }
    /* only in the cloud so far: ask iCloud for it */
    id err = nil;
    if (!MSG(BOOL, id, id *)(send(C("NSFileManager"), "defaultManager"), S("startDownloadingUbiquitousItemAtURL:error:"), file_url(path), &err))
        return HO_MISSING;
    handoff_wait(send(path, "retain"), line, 120);
    return HO_DOWNLOADING;
}

/* A document handed off by web address: reuse an unchanged window that has it,
   else download it; either way show line `line` (once downloaded). Returns 0 for
   anything but an http(s) address with a host. */
static int handoff_receive_url(const char *text, double line) {
    id url = send1(C("NSURL"), "URLWithString:", NSS(text));
    const char *scheme = url ? UTF8(send(send(url, "scheme"), "lowercaseString")) : "";
    if (!url || (strcmp(scheme, "http") && strcmp(scheme, "https")) || !send(url, "host") || !slen(send(url, "host"))) return 0;
    url = raw_url(url);
    id key = send(url, "absoluteString");
    open_remote(url); /* shows the window that already has it, or starts the download */
    for (Doc *d = g_docs; d; d = d->next) {
        if (!d->remote || !str_eq(d->remote, key)) continue;
        send1(d->window, "makeKeyAndOrderFront:", nil);
        if (d->downloading) d->has_goto = 1, d->goto_line = line < 0 ? 0 : line; /* applied in remote_done */
        else doc_show_line(d, line);
        break;
    }
    return 1;
}

static BOOL app_willContinueActivity(id self, SEL _cmd, id app, id type) { return str_eq(type, NSS(HANDOFF_TYPE)); }

static BOOL app_continueActivity(id self, SEL _cmd, id app, id activity, id handler) {
    if (!str_eq(send(activity, "activityType"), NSS(HANDOFF_TYPE))) return NO;
    id info = send(activity, "userInfo");
    id rel = send1(info, "objectForKey:", NSS("path")), line = send1(info, "objectForKey:", NSS("line"));
    id web = send1(info, "objectForKey:", NSS("url"));
    Class str = objc_getClass("NSString");
    if (!rel || !MSG(BOOL, Class)(rel, S("isKindOfClass:"), str)) { /* no iCloud path: a document from the web? */
        if (!web || !MSG(BOOL, Class)(web, S("isKindOfClass:"), str)) return NO;
        sendB(NSApp, "activateIgnoringOtherApps:", YES);
        return handoff_receive_url(UTF8(web), line ? getD(line, "doubleValue") : 0) ? YES : NO;
    }
    sendB(NSApp, "activateIgnoringOtherApps:", YES);
    int r = handoff_receive(UTF8(rel), line ? getD(line, "doubleValue") : 0);
    if (r == HO_MISSING) handoff_failed(T("在 iCloud 云盘中找不到“%s”。"), NSS(UTF8(rel)));
    return r != HO_BAD;
}

/* ---- default app for Markdown files ---- */

static id markdown_type(void) { return send1(C("UTType"), "typeWithIdentifier:", NSS("net.daringfireball.markdown")); }

static int is_default_markdown_app(void) {
    id url = send1(send(C("NSWorkspace"), "sharedWorkspace"), "URLForApplicationToOpenContentType:", markdown_type());
    return url && str_eq(send(send(url, "URLByResolvingSymlinksInPath"), "path"),
                         send(send(send(send(C("NSBundle"), "mainBundle"), "bundleURL"), "URLByResolvingSymlinksInPath"), "path"));
}

/* 设为 Markdown 文件的默认应用: so that double-clicking in Finder opens this app (macOS may ask to confirm) */
static void app_makeDefault(id self, SEL _cmd, id sender) {
    void (^done)(id) = ^(id err) {
        send(err, "retain");
        dispatch_async(dispatch_get_main_queue(), ^{
            if (err) run_alert(T("无法设为默认应用。"), UTF8(send(err, "localizedDescription")), T("好"), NULL, NULL);
            else run_alert(T("MD Editor 已是 Markdown 文件的默认应用。"), NULL, T("好"), NULL, NULL);
            release(err);
        });
    };
    MSG(void, id, id, void *)(send(C("NSWorkspace"), "sharedWorkspace"), S("setDefaultApplicationAtURL:toOpenContentType:completionHandler:"),
                              send(send(C("NSBundle"), "mainBundle"), "bundleURL"), markdown_type(), (void *)done);
}

static BOOL app_validateMenuItem(id self, SEL _cmd, id item) {
    if (MSG(SEL)(item, S("action")) == S("makeDefaultApp:")) sendL(item, "setState:", is_default_markdown_app());
    return YES;
}

#ifdef MD_SELFTEST
#include "tests/selftest.inc"
#endif

static void app_didFinishLaunching(id self, SEL _cmd, id note) {
#ifdef MD_SELFTEST
    if (getenv("MD_SELFTEST_DOC")) {
        sendB(NSApp, "activateIgnoringOtherApps:", YES);
        st_run();
        return;
    }
#endif
    if (!g_docs) doc_new(1);
    sendB(NSApp, "activateIgnoringOtherApps:", YES);
}

static unsigned long app_shouldTerminate(id self, SEL _cmd, id app) {
    for (Doc *d = g_docs; d; d = d->next)
        if (!confirm_close(d)) return 0;
    return 1;
}

static BOOL app_shouldReopen(id self, SEL _cmd, id app, BOOL visible) {
    if (!visible && !g_docs) doc_new(1);
    return YES;
}

static BOOL app_secureRestorable(id self, SEL _cmd, id app) { return YES; }

/* ------------------------------------------------------------------ */
/* menus                                                              */
/* ------------------------------------------------------------------ */

enum { CMD = 1 << 20, SHIFT = 1 << 17, OPT = 1 << 19, CTRL = 1 << 18 };

static id submenu(id bar, const char *title) {
    id item = menu_item(bar, title, NULL, NULL, 0, 0);
    id m = send1(send(C("NSMenu"), "alloc"), "initWithTitle:", NSS(title));
    send1(item, "setSubmenu:", m);
    release(m);
    return m;
}

static void sep(id m) { send1(m, "addItem:", send(C("NSMenuItem"), "separatorItem")); }

static void build_menus(void) {
    id bar = alloc_init("NSMenu");

    id app = submenu(bar, "MD Editor");
    menu_item(app, T("关于 MD Editor"), "orderFrontStandardAboutPanel:", NULL, 0, 0);
    sep(app);
    menu_item(app, T("首选项…"), "showPreferences:", ",", 0, 0);
    menu_item(app, T("设为 Markdown 文件的默认应用"), "makeDefaultApp:", NULL, 0, 0);
    sep(app);
    id services = submenu(app, T("服务"));
    send1(NSApp, "setServicesMenu:", services);
    sep(app);
    menu_item(app, T("隐藏 MD Editor"), "hide:", "h", 0, 0);
    menu_item(app, T("隐藏其他"), "hideOtherApplications:", "h", CMD | OPT, 0);
    menu_item(app, T("全部显示"), "unhideAllApplications:", NULL, 0, 0);
    sep(app);
    menu_item(app, T("退出 MD Editor"), "terminate:", "q", 0, 0);

    id file = submenu(bar, T("文件"));
    menu_item(file, T("新建"), "newDocument:", "n", 0, 0);
    menu_item(file, T("打开…"), "openDocument:", "o", 0, 0);
    menu_item(file, T("打开文件夹…"), "openFolder:", "O", CMD | SHIFT, 0);
    menu_item(file, T("打开网址…"), "openURL:", "l", 0, 0);
    g_recent_menu = submenu(file, T("打开最近使用"));
    rebuild_recent_menu();
    sep(file);
    menu_item(file, T("关闭"), "performClose:", "w", 0, 0);
    menu_item(file, T("存储…"), "saveDocument:", "s", 0, 0);
    menu_item(file, T("存储为…"), "saveDocumentAs:", "S", CMD | SHIFT, 0);
    menu_item(file, T("复原到上次存储的版本"), "revertDocumentToSaved:", NULL, 0, 0);
    sep(file);
    menu_item(file, T("导出 HTML…"), "exportHTML:", "E", CMD | SHIFT, 0);
    menu_item(file, T("导出 PDF…"), "exportPDF:", "e", CMD | OPT, 0);
    sep(file);
    menu_item(file, T("打印…"), "printDocument:", "p", 0, 0);

    id edit = submenu(bar, T("编辑"));
    menu_item(edit, T("撤销"), "undo:", "z", 0, 0);
    menu_item(edit, T("重做"), "redo:", "Z", CMD | SHIFT, 0);
    sep(edit);
    menu_item(edit, T("剪切"), "cut:", "x", 0, 0);
    menu_item(edit, T("拷贝"), "copy:", "c", 0, 0);
    menu_item(edit, T("粘贴"), "paste:", "v", 0, 0);
    menu_item(edit, T("粘贴并匹配样式"), "pasteAsPlainText:", "V", CMD | OPT | SHIFT, 0);
    menu_item(edit, T("删除"), "delete:", NULL, 0, 0);
    menu_item(edit, T("全选"), "selectAll:", "a", 0, 0);
    sep(edit);
    id find = submenu(edit, T("查找"));
    menu_item(find, T("查找…"), "mdShowFind:", "f", 0, 0);
    menu_item(find, T("查找并替换…"), "mdShowFindReplace:", "f", CMD | OPT, 0);
    menu_item(find, T("查找下一个"), "mdFindNext:", "g", 0, 0);
    menu_item(find, T("查找上一个"), "mdFindPrevious:", "G", CMD | SHIFT, 0);
    menu_item(find, T("替换"), "mdReplace:", "r", CMD | OPT, 0);
    menu_item(find, T("全部替换"), "mdReplaceAll:", "R", CMD | OPT | SHIFT, 0);
    menu_item(find, T("使用所选内容查找"), "mdUseSelectionForFind:", "e", 0, 0);
    menu_item(find, T("跳到所选内容"), "centerSelectionInVisibleArea:", "j", 0, 0);

    id fmt = submenu(bar, T("格式"));
    menu_item(fmt, T("粗体"), "fmtBold:", "b", 0, 0);
    menu_item(fmt, T("斜体"), "fmtItalic:", "i", 0, 0);
    menu_item(fmt, T("删除线"), "fmtStrike:", "X", CMD | SHIFT, 0);
    menu_item(fmt, T("高亮"), "fmtMark:", "H", CMD | SHIFT, 0);
    menu_item(fmt, T("行内代码"), "fmtCode:", "C", CMD | SHIFT, 0);
    sep(fmt);
    menu_item(fmt, T("链接"), "fmtLink:", "k", 0, 0);
    menu_item(fmt, T("图片…"), "fmtImage:", "I", CMD | SHIFT, 0);
    sep(fmt);
    id head = submenu(fmt, T("标题"));
    menu_item(head, T("正文"), "fmtHeading:", "0", CMD | OPT, 0);
    for (int i = 1; i <= 6; i++) {
        char t[16], k[2] = {(char)('0' + i), 0};
        snprintf(t, sizeof t, T("标题 %d"), i);
        menu_item(head, t, "fmtHeading:", k, 0, i);
    }
    menu_item(fmt, T("引用"), "fmtQuote:", "q", CMD | OPT, 0);
    menu_item(fmt, T("无序列表"), "fmtUL:", "u", CMD | OPT, 0);
    menu_item(fmt, T("有序列表"), "fmtOL:", "o", CMD | OPT, 0);
    menu_item(fmt, T("任务列表"), "fmtTask:", "x", CMD | OPT, 0);
    menu_item(fmt, T("代码块"), "fmtCodeBlock:", "c", CMD | OPT, 0);
    menu_item(fmt, T("表格…"), "fmtTable:", "t", CMD | OPT, 0);
    menu_item(fmt, T("分隔线"), "fmtHR:", "-", CMD | OPT, 0);
    menu_item(fmt, T("目录 [TOC]"), "fmtTOC:", "t", CMD | CTRL, 0);
    sep(fmt);
    menu_item(fmt, T("增加缩进"), "fmtIndent:", "]", 0, 0);
    menu_item(fmt, T("减少缩进"), "fmtOutdent:", "[", 0, 0);

    id view = submenu(bar, T("显示"));
    menu_item(view, T("仅编辑器"), "setViewMode:", "1", CMD | OPT, MODE_EDITOR);
    menu_item(view, T("分栏"), "setViewMode:", "2", CMD | OPT, MODE_SPLIT);
    menu_item(view, T("仅预览（阅读模式）"), "setViewMode:", "3", CMD | OPT, MODE_PREVIEW);
    sep(view);
    menu_item(view, T("显示侧边栏"), "toggleOutline:", "s", CMD | CTRL, 0);
    menu_item(view, T("同步滚动"), "toggleSync:", "y", CMD | OPT, 0);
    sep(view);
    id text_size = submenu(view, T("文字大小"));
    menu_item(text_size, T("放大"), "fontBigger:", "=", 0, 0);
    menu_item(text_size, T("缩小"), "fontSmaller:", "-", 0, 0);
    menu_item(text_size, T("实际大小"), "fontReset:", "0", 0, 0);
    id page_zoom = submenu(view, T("页面缩放"));
    menu_item(page_zoom, T("放大页面"), "pageZoomStep:", "=", CMD | CTRL, 1);
    menu_item(page_zoom, T("缩小页面"), "pageZoomStep:", "-", CMD | CTRL, -1);
    menu_item(page_zoom, T("重置页面缩放"), "pageZoomStep:", "0", CMD | CTRL, 0);
    sep(view);
    menu_item(view, T("显示工具栏"), "toggleToolbarShown:", "t", CMD | OPT | SHIFT, 0);
    menu_item(view, T("进入全屏幕"), "toggleFullScreen:", "f", CMD | CTRL, 0);

    id win = submenu(bar, T("窗口"));
    menu_item(win, T("最小化"), "performMiniaturize:", "m", 0, 0);
    menu_item(win, T("缩放"), "performZoom:", NULL, 0, 0);
    sep(win);
    menu_item(win, T("前置全部窗口"), "arrangeInFront:", NULL, 0, 0);
    send1(NSApp, "setWindowsMenu:", win);

    id help = submenu(bar, T("帮助"));
    menu_item(help, T("Markdown 语法示例"), "showSample:", "/", CMD | SHIFT, 0);
    send1(NSApp, "setHelpMenu:", help);

    send1(NSApp, "setMainMenu:", bar);
    release(bar);
}

/* ------------------------------------------------------------------ */
/* class registration & main                                          */
/* ------------------------------------------------------------------ */

static void add_protocol(Class c, const char *name) {
    Protocol *p = objc_getProtocol(name);
    if (p) class_addProtocol(c, p);
}

static void register_classes(void) {
    Class ctrl = objc_allocateClassPair(objc_getClass("NSObject"), "MDController", 0);
    class_addIvar(ctrl, "_doc", sizeof(void *), 3, "^v");
    const char *protos[] = {"NSWindowDelegate", "NSTextViewDelegate", "NSTableViewDataSource", "NSTableViewDelegate",
                            "WKNavigationDelegate", "WKScriptMessageHandler", "NSToolbarDelegate", "NSMenuItemValidation"};
    for (size_t i = 0; i < sizeof protos / sizeof protos[0]; i++) add_protocol(ctrl, protos[i]);

    add_method(ctrl, "windowShouldClose:", ctrl_windowShouldClose, "B@:@");
    add_method(ctrl, "windowWillClose:", ctrl_windowWillClose, "v@:@");
    add_method(ctrl, "windowDidBecomeKey:", ctrl_windowDidBecomeKey, "v@:@");
    add_method(ctrl, "handoffTimer:", ctrl_handoffTimer, "v@:@");
    add_method(ctrl, "windowDidEndLiveResize:", ctrl_didEndLiveResize, "v@:@");
    add_method(ctrl, "windowWillStartLiveResize:", ctrl_willStartLiveResize, "v@:@");
    add_method(ctrl, "windowDidResize:", ctrl_windowDidResize, "v@:@");
    add_method(ctrl, "outlineResized:", ctrl_outlineResized, "v@:@");
    add_method(ctrl, "relayoutTimer:", ctrl_relayoutTimer, "v@:@");
    add_method(ctrl, "selSyncTimer:", ctrl_selSyncTimer, "v@:@");
    add_method(ctrl, "validateToolbarItem:", ctrl_validateToolbarItem, "B@:@");
    add_method(ctrl, "textDidChange:", ctrl_textDidChange, "v@:@");
    add_method(ctrl, "textViewDidChangeSelection:", ctrl_selectionChanged, "v@:@");
    add_method(ctrl, "textView:doCommandBySelector:", ctrl_doCommand, "B@:@:");
    add_method(ctrl, "control:textView:doCommandBySelector:", ctrl_findCommand, "B@:@@:");
    add_method(ctrl, "mdShowFind:", ctrl_showFind, "v@:@");
    add_method(ctrl, "mdShowFindReplace:", ctrl_showFindReplace, "v@:@");
    add_method(ctrl, "mdHideFind:", ctrl_hideFind, "v@:@");
    add_method(ctrl, "mdFindNext:", ctrl_findNext, "v@:@");
    add_method(ctrl, "mdFindPrevious:", ctrl_findPrevious, "v@:@");
    add_method(ctrl, "mdReplace:", ctrl_replaceOne, "v@:@");
    add_method(ctrl, "mdReplaceAll:", ctrl_replaceAll, "v@:@");
    add_method(ctrl, "mdUseSelectionForFind:", ctrl_useSelectionForFind, "v@:@");
    add_method(ctrl, "findFieldChanged:", ctrl_findFieldChanged, "v@:@");
    add_method(ctrl, "findOption:", ctrl_findOption, "v@:@");
    add_method(ctrl, "findRefresh:", ctrl_findRefresh, "v@:@");
    add_method(ctrl, "renderTimer:", ctrl_renderTimer, "v@:@");
    add_method(ctrl, "numberOfRowsInTableView:", ctrl_numberOfRows, "q@:@");
    add_method(ctrl, "tableView:objectValueForTableColumn:row:", ctrl_objectValue, "@@:@@q");
    add_method(ctrl, "tableView:shouldEditTableColumn:row:", ctrl_shouldEdit, "B@:@@q");
    add_method(ctrl, "tableView:shouldSelectRow:", ctrl_shouldSelectRow, "B@:@q");
    add_method(ctrl, "outlineClicked:", ctrl_outlineClicked, "v@:@");
    add_method(ctrl, "editorScrolled:", ctrl_editorScrolled, "v@:@");
    add_method(ctrl, "webView:didFinishNavigation:", ctrl_didFinishNavigation, "v@:@@");
    add_method(ctrl, "webViewWebContentProcessDidTerminate:", ctrl_webProcessTerminated, "v@:@");
    add_method(ctrl, "userContentController:didReceiveScriptMessage:", ctrl_scriptMessage, "v@:@@");
    add_method(ctrl, "toolbar:itemForItemIdentifier:willBeInsertedIntoToolbar:", ctrl_toolbarItem, "@@:@@B");
    add_method(ctrl, "toolbarDefaultItemIdentifiers:", ctrl_toolbarDefault, "@@:@");
    add_method(ctrl, "toolbarAllowedItemIdentifiers:", ctrl_toolbarAllowed, "@@:@");
    add_method(ctrl, "validateMenuItem:", ctrl_validateMenuItem, "B@:@");
    add_method(ctrl, "saveDocument:", ctrl_save, "v@:@");
    add_method(ctrl, "saveDocumentAs:", ctrl_saveAs, "v@:@");
    add_method(ctrl, "revertDocumentToSaved:", ctrl_revert, "v@:@");
    add_method(ctrl, "exportHTML:", ctrl_exportHTML, "v@:@");
    add_method(ctrl, "exportPDF:", ctrl_exportPDF, "v@:@");
    add_method(ctrl, "printDocument:", ctrl_print, "v@:@");
    add_method(ctrl, "fmtBold:", ctrl_fmtBold, "v@:@");
    add_method(ctrl, "fmtItalic:", ctrl_fmtItalic, "v@:@");
    add_method(ctrl, "fmtStrike:", ctrl_fmtStrike, "v@:@");
    add_method(ctrl, "fmtMark:", ctrl_fmtMark, "v@:@");
    add_method(ctrl, "fmtCode:", ctrl_fmtCode, "v@:@");
    add_method(ctrl, "fmtLink:", ctrl_fmtLink, "v@:@");
    add_method(ctrl, "fmtImage:", ctrl_fmtImage, "v@:@");
    add_method(ctrl, "fmtHeading:", ctrl_fmtHeading, "v@:@");
    add_method(ctrl, "fmtQuote:", ctrl_fmtQuote, "v@:@");
    add_method(ctrl, "fmtUL:", ctrl_fmtUL, "v@:@");
    add_method(ctrl, "fmtOL:", ctrl_fmtOL, "v@:@");
    add_method(ctrl, "fmtTask:", ctrl_fmtTask, "v@:@");
    add_method(ctrl, "fmtCodeBlock:", ctrl_fmtCodeBlock, "v@:@");
    add_method(ctrl, "fmtTable:", ctrl_fmtTable, "v@:@");
    add_method(ctrl, "fmtHR:", ctrl_fmtHR, "v@:@");
    add_method(ctrl, "fmtTOC:", ctrl_fmtTOC, "v@:@");
    add_method(ctrl, "fmtIndent:", ctrl_indent, "v@:@");
    add_method(ctrl, "fmtOutdent:", ctrl_outdent, "v@:@");
    add_method(ctrl, "setViewMode:", ctrl_setViewMode, "v@:@");
    add_method(ctrl, "modeSegment:", ctrl_modeSegment, "v@:@");
    add_method(ctrl, "toggleOutline:", ctrl_toggleOutline, "v@:@");
    add_method(ctrl, "toggleSync:", ctrl_toggleSync, "v@:@");
    add_method(ctrl, "fontBigger:", ctrl_fontBigger, "v@:@");
    add_method(ctrl, "fontSmaller:", ctrl_fontSmaller, "v@:@");
    add_method(ctrl, "fontReset:", ctrl_fontReset, "v@:@");
    add_method(ctrl, "pageZoomStep:", ctrl_pageZoomStep, "v@:@");
    add_method(ctrl, "pageZoomIncrement:", ctrl_pageZoomIncrement, "v@:@");
    add_method(ctrl, "pageZoomSlider:", ctrl_pageZoomSlider, "v@:@");
    add_method(ctrl, "pageZoomSet:", ctrl_pageZoomSet, "v@:@");
    add_method(ctrl, "pageZoomCustom:", ctrl_pageZoomCustom, "v@:@");
    add_method(ctrl, "pageZoomPresets:", ctrl_pageZoomPresets, "v@:@");
    add_method(ctrl, "pageZoomGesture:", ctrl_pageZoomGesture, "v@:@");
    add_method(ctrl, "newWindowForTab:", ctrl_newWindowForTab, "v@:@");
    add_method(ctrl, "outlineView:numberOfChildrenOfItem:", ctrl_treeCount, "q@:@@");
    add_method(ctrl, "outlineView:child:ofItem:", ctrl_treeChild, "@@:@q@");
    add_method(ctrl, "outlineView:isItemExpandable:", ctrl_treeExpandable, "B@:@@");
    add_method(ctrl, "outlineView:objectValueForTableColumn:byItem:", ctrl_treeValue, "@@:@@@");
    add_method(ctrl, "outlineView:shouldSelectItem:", ctrl_treeShouldSelect, "B@:@@");
    add_method(ctrl, "outlineView:shouldEditTableColumn:item:", ctrl_treeShouldEdit, "B@:@@@");
    add_method(ctrl, "treeClicked:", ctrl_treeClicked, "v@:@");
    add_method(ctrl, "rescanTimer:", ctrl_rescanTimer, "v@:@");
    add_method(ctrl, "filesNewFile:", ctrl_filesNewFile, "v@:@");
    add_method(ctrl, "filesNewFolder:", ctrl_filesNewFolder, "v@:@");
    add_method(ctrl, "filesRename:", ctrl_filesRename, "v@:@");
    add_method(ctrl, "filesReveal:", ctrl_filesReveal, "v@:@");
    add_method(ctrl, "filesTrash:", ctrl_filesTrash, "v@:@");
    add_method(ctrl, "filesCollapse:", ctrl_filesCollapse, "v@:@");
    objc_registerClassPair(ctrl);
    g_doc_ivar = class_getInstanceVariable(ctrl, "_doc");

    g_tv_super = objc_getClass("NSTextView");
    Class tv = objc_allocateClassPair(g_tv_super, "MDTextView", 0);
    add_method(tv, "draggingEntered:", tv_dragEntered, "Q@:@");
    add_method(tv, "draggingUpdated:", tv_dragEntered, "Q@:@");
    add_method(tv, "prepareForDragOperation:", tv_prepareDrag, "B@:@");
    add_method(tv, "performDragOperation:", tv_performDrag, "B@:@");
    add_method(tv, "concludeDragOperation:", tv_concludeDrag, "v@:@");
    add_method(tv, "paste:", tv_paste, "v@:@");
    objc_registerClassPair(tv);

    Class slider = objc_allocateClassPair(objc_getClass("NSSlider"), "MDZoomSlider", 0);
    add_method(slider, "mouseDown:", zoom_slider_mouseDown, "v@:@");
    add_method(slider, "scrollWheel:", zoom_slider_scrollWheel, "v@:@");
    objc_registerClassPair(slider);

    g_table_super = objc_getClass("NSTableView");
    Class ot = objc_allocateClassPair(g_table_super, "MDOutlineTable", 0);
    add_method(ot, "drawRow:clipRect:", ot_drawRow, "v@:q{CGRect={CGPoint=dd}{CGSize=dd}}");
    add_method(ot, "mouseMoved:", ot_mouseMoved, "v@:@");
    add_method(ot, "mouseEntered:", ot_mouseEntered, "v@:@");
    add_method(ot, "mouseExited:", ot_mouseExited, "v@:@");
    add_method(ot, "mouseDown:", ot_mouseDown, "v@:@");
    add_method(ot, "mouseUp:", ot_mouseUp, "v@:@");
    add_method(ot, "acceptsFirstMouse:", ot_acceptsFirstMouse, "B@:@");
    objc_registerClassPair(ot);

    g_cell_super = objc_getClass("NSTextFieldCell");
    Class cc = objc_allocateClassPair(g_cell_super, "MDCenteredCell", 0);
    add_method(cc, "drawInteriorWithFrame:inView:", cell_drawInterior, "v@:{CGRect={CGPoint=dd}{CGSize=dd}}@");
    objc_registerClassPair(cc);

    g_tree_super = objc_getClass("NSOutlineView");
    Class ft = objc_allocateClassPair(g_tree_super, "MDFileTree", 0);
    add_method(ft, "drawRow:clipRect:", ot_drawRow, "v@:q{CGRect={CGPoint=dd}{CGSize=dd}}");
    add_method(ft, "mouseMoved:", ot_mouseMoved, "v@:@");
    add_method(ft, "mouseEntered:", ot_mouseEntered, "v@:@");
    add_method(ft, "mouseExited:", ot_mouseExited, "v@:@");
    add_method(ft, "mouseDown:", ot_mouseDown, "v@:@");
    add_method(ft, "mouseUp:", ot_mouseUp, "v@:@");
    add_method(ft, "acceptsFirstMouse:", ot_acceptsFirstMouse, "B@:@");
    objc_registerClassPair(ft);
    g_tree_cls = ft;

    Class flipped = objc_allocateClassPair(objc_getClass("NSView"), "MDFlippedView", 0); /* top-down layout for lists */
    add_method(flipped, "isFlipped", view_isFlipped, "B@:");
    objc_registerClassPair(flipped);

    Class app = objc_allocateClassPair(objc_getClass("NSObject"), "MDAppDelegate", 0);
    add_protocol(app, "NSApplicationDelegate");
    add_method(app, "applicationDidFinishLaunching:", app_didFinishLaunching, "v@:@");
    add_method(app, "application:openURLs:", app_openURLs, "v@:@@");
    add_method(app, "applicationShouldTerminate:", app_shouldTerminate, "Q@:@");
    add_method(app, "applicationShouldHandleReopen:hasVisibleWindows:", app_shouldReopen, "B@:@B");
    add_method(app, "application:willContinueUserActivityWithType:", app_willContinueActivity, "B@:@@");
    add_method(app, "application:continueUserActivity:restorationHandler:", app_continueActivity, "B@:@@@?");
    add_method(app, "makeDefaultApp:", app_makeDefault, "v@:@");
    add_method(app, "validateMenuItem:", app_validateMenuItem, "B@:@");
    add_method(app, "applicationSupportsSecureRestorableState:", app_secureRestorable, "B@:@");
    add_method(app, "newDocument:", app_newDocument, "v@:@");
    add_method(app, "openDocument:", app_openDocument, "v@:@");
    add_method(app, "openFolder:", app_openFolder, "v@:@");
    add_method(app, "openURL:", app_openURL, "v@:@");
    add_method(app, "openRecent:", app_openRecent, "v@:@");
    add_method(app, "clearRecent:", app_clearRecent, "v@:@");
    add_method(app, "showSample:", app_showSample, "v@:@");
    add_method(app, "showPreferences:", app_showPreferences, "v@:@");
    add_method(app, "prefsChanged:", app_prefsChanged, "v@:@");
    add_method(app, "prefsReset:", app_prefsReset, "v@:@");
    add_method(app, "prefsResetColor:", app_prefsResetColor, "v@:@");
    add_method(app, "scRecord:", app_scRecord, "v@:@");
    add_method(app, "scSearch:", app_scSearch, "v@:@");
    objc_registerClassPair(app);
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    void *pool = objc_autoreleasePoolPush();
    register_classes();
    send(C("NSApplication"), "sharedApplication");
    sendL(NSApp, "setActivationPolicy:", 0);

    id dk[] = {NSS("ViewMode"), NSS("ShowOutline"), NSS("SyncScroll")};
    id dv[] = {num_l(MODE_SPLIT), num_l(1), num_l(1)};
    send1(defaults(), "registerDefaults:", dict(dk, dv, 3));
    load_settings();
    i18n_set(g_lang_pref >= 0 && g_lang_pref < LANG_COUNT ? g_lang_pref : system_lang());
    apply_theme();
    g_sync = MSG(BOOL, id)(defaults(), S("boolForKey:"), NSS("SyncScroll"));
    g_css = read_resource("preview", "css");
    g_js = read_resource("preview", "js");
    build_attrs();

    g_app_delegate = alloc_init("MDAppDelegate");
    send1(NSApp, "setDelegate:", g_app_delegate);
    build_menus();
    shortcuts_init();
    id (^wheel_monitor)(id) = ^id(id event) { return zoom_wheel_event(event) ? nil : event; };
    MSG(id, unsigned long long, void *)(C("NSEvent"), S("addLocalMonitorForEventsMatchingMask:handler:"),
                                        1ULL << 22, (void *)wheel_monitor); /* NSScrollWheelMask */
    send(NSApp, "run");
    objc_autoreleasePoolPop(pool);
    return 0;
}
