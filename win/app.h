/* app.h — MD Editor for Windows: shared state of the Win32 front end.
 * The Markdown renderer, the TeX converter, the editor highlighter and the
 * translations are the same C files as the macOS app (../src). */
#ifndef MD_WIN_APP_H
#define MD_WIN_APP_H

#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <commctrl.h>
#include <richedit.h>
#include <richole.h>
#include <tom.h>

#include "../shared/src/buf.h"
#include "../shared/src/highlight.h"
#include "../shared/src/i18n.h"
#include "../shared/src/markdown.h"
#include "../shared/src/page_zoom.h"
#include "webview.h"

#define N_(s) (s) /* marked for translation; T() is applied where it is used */

enum { MODE_EDITOR = 0, MODE_SPLIT = 1, MODE_PREVIEW = 2 };
enum { THEME_SYSTEM, THEME_LIGHT, THEME_DARK };
enum { TEXT_EDITOR, TEXT_BODY, TEXT_HEADING, TEXT_CODE, TEXT_PARTS };

/* ---- commands (menu items, toolbar buttons, shortcuts) ---- */
enum {
    CMD_NONE = 0,
    CMD_NEW = 100, CMD_OPEN, CMD_OPEN_FOLDER, CMD_OPEN_URL, CMD_CLOSE, CMD_SAVE, CMD_SAVE_AS, CMD_REVERT,
    CMD_EXPORT_HTML, CMD_EXPORT_PDF, CMD_PRINT, CMD_EXIT, CMD_CLEAR_RECENT,
    CMD_UNDO, CMD_REDO, CMD_CUT, CMD_COPY, CMD_PASTE, CMD_DELETE, CMD_SELECT_ALL,
    CMD_FIND, CMD_FIND_REPLACE, CMD_FIND_NEXT, CMD_FIND_PREV, CMD_REPLACE, CMD_REPLACE_ALL, CMD_FIND_SEL, CMD_FIND_CLOSE,
    CMD_BOLD, CMD_ITALIC, CMD_STRIKE, CMD_MARK, CMD_CODE, CMD_LINK, CMD_IMAGE,
    CMD_H0, CMD_H1, CMD_H2, CMD_H3, CMD_H4, CMD_H5, CMD_H6,
    CMD_QUOTE, CMD_UL, CMD_OL, CMD_TASK, CMD_CODEBLOCK, CMD_TABLE, CMD_HR, CMD_TOC, CMD_INDENT, CMD_OUTDENT,
    CMD_MODE_EDITOR, CMD_MODE_SPLIT, CMD_MODE_PREVIEW, CMD_SIDEBAR, CMD_SYNC, CMD_ZOOM_IN, CMD_ZOOM_OUT, CMD_ZOOM_RESET,
    CMD_PAGE_ZOOM_IN, CMD_PAGE_ZOOM_OUT, CMD_PAGE_ZOOM_RESET,
    CMD_TOOLBAR, CMD_FULLSCREEN, CMD_THEME_SYSTEM, CMD_THEME_LIGHT, CMD_THEME_DARK,
    CMD_LANG_SYSTEM, CMD_LANG_0, /* … CMD_LANG_0 + LANG_COUNT - 1 */
    CMD_SAMPLE = CMD_LANG_0 + 8, CMD_ABOUT, CMD_HEADING_MENU,
    CMD_FILES_NEW_FILE, CMD_FILES_NEW_FOLDER, CMD_FILES_COLLAPSE, CMD_FILES_RENAME, CMD_FILES_REVEAL, CMD_FILES_TRASH,
    CMD_FIND_OPT_CASE, CMD_FIND_OPT_WORD, CMD_FIND_OPT_REGEX, CMD_TEXT_COLORS,
    CMD_RECENT_0 = 400, /* … */
    CMD_RECENT_END = CMD_RECENT_0 + 20,
};

/* window messages of our own */
enum {
    WM_APP_FSCHANGED = WM_APP + 1, /* lParam: Doc* (the folder changed on disk) */
    WM_APP_DOWNLOADED,             /* lParam: Download* */
    WM_APP_REPAINT_TB,
};

/* timers */
enum { TIMER_RENDER = 1, TIMER_RESCAN, TIMER_SELSYNC, TIMER_RELAYOUT, TIMER_FIND_PAINT };

/* ---- folder tree ---- */
typedef struct FNode FNode;
struct FNode {
    wchar_t *path, *name;
    int is_dir;
    FNode **kids;
    int nkids, cap;
    HTREEITEM item;
};

typedef struct { int a, b, kind; } Span;              /* highlight span, UTF-16 offsets [a, b) */
typedef struct { int a, b, kind, marker; } FSpan;     /* bold / italic / strike / code spans with their markers */
typedef struct { int a, n; } Hit;                     /* a find match */

typedef struct FlatBtn FlatBtn;

typedef struct Doc Doc;
struct Doc {
    HWND hwnd, editor, tree, outline, status, tip;
    HWND tb[24]; /* toolbar buttons */
    int ntb;
    HWND files_title, files_btn[3], outline_title;
    HWND find_edit, repl_edit, find_btn[6], find_opt[3], find_count, repl_btn[2];
    WV *wv;
    int loaded; /* the preview page has finished loading */
    wchar_t shell[MAX_PATH];

    wchar_t *path;   /* the file, or NULL */
    char *remote;    /* the URL a document was downloaded from (until saved locally), or NULL */
    struct Download *downloading; /* active request, owned by worker until completion */
    int crlf;        /* the file used CRLF line breaks: keep them */
    int dirty, mode, sidebar, composing;

    /* rendered preview */
    char *html;
    MdHeading *heads;
    int nheads;
    long words, chars, lines;
    int *blines, nblines; /* sorted source lines that start a preview block */

    /* the editor text (RichEdit '\r' turned into '\n'), cached until the next change */
    wchar_t *text;
    int len, text_valid;
    int *ls, nls, ls_valid; /* line starts */

    /* syntax highlighting: spans last applied, and the text they were applied to */
    Span *hl;
    int nhl;
    wchar_t *hl_text;
    int hl_len;
    FSpan *fsp;
    int nfsp, fsp_len;
    ITextDocument *tom;

    /* scrolling & selection sync */
    int from_preview, sel_from_preview, pv_sel;
    double pv_top;
    int pv_bottom, shown_e, shown_p;
    POINT last_scroll;
    int head_active, head_hover;

    /* folder */
    wchar_t *folder;
    FNode *root;
    HANDLE watch_thread, watch_stop;
    int file_hover;

    /* find & replace */
    int find_shown, find_replace, find_bad, find_opts[3];
    Hit *hits;
    long nhits, hit;
    int find_painted; /* the editor has find highlights to clear */

    /* layout */
    double split;      /* editor share of editor + preview */
    double side_split; /* explorer share of the sidebar */
    int side_w;
    int drag;          /* 0 none, 1 sidebar edge, 2 editor | preview, 3 explorer | outline */
    int drag_off;
    RECT r_side, r_files, r_outline, r_editor, r_preview, r_find, r_status, r_toolbar;
    int dpi;
    HFONT f_ui, f_ui_bold, f_icon, f_small, f_title;
    int has_goto;
    /* smooth wheel scrolling of the editor */
    double wheel_y, wheel_target, wheel_t, line_px;
    int wheel_anim, wheel_rest;
    int zoom_wheel; /* Ctrl+wheel delta not yet turned into a zoom step */
    double goto_line;
    HWND last_focus;
    HWND zoombar; /* the zoom slider at the right of the status bar */
    wchar_t status_text[512];
    Doc *next;
};

/* ---- global state ---- */
typedef struct {
    int theme, lang_pref, sync, mode, sidebar, toolbar;
    int editor_size, body_size, code_size; /* px, like the Mac app's points */
    int side_w;
    int page_zoom; /* percent: scales everything in the editor and the preview */
    int dark; /* resolved */
    COLORREF text_colors[2][TEXT_PARTS]; /* light, dark; CLR_INVALID uses the default */
} Settings;

typedef struct {
    COLORREF bg, fg, muted, faint, border, side_bg, side_fg, accent, sel, hover, press, bar_bg, field_bg, red;
    COLORREF k[HL_COUNT]; /* editor highlight colours */
    COLORREF find_hl;
    COLORREF editor_fg;
} Palette;

extern Settings S;
extern Palette P;
extern Doc *g_docs;
extern HINSTANCE g_inst;
extern char *g_css, *g_js;
extern wchar_t g_exe_dir[MAX_PATH];
extern HACCEL g_accel;
extern HBRUSH g_br_bg, g_br_side, g_br_bar, g_br_field;

/* ---- main.c ---- */
Doc *doc_new(void);
void doc_close(Doc *d);
Doc *doc_from_hwnd(HWND h);
int doc_alive(Doc *d);
Doc *active_doc(void);
void layout(Doc *d);
void apply_layout(Doc *d); /* view mode / sidebar changed */
void update_title(Doc *d);
void update_status(Doc *d);
void update_toolbar_state(Doc *d);
void set_mode(Doc *d, int mode);
void rebuild_menus(void);
void save_settings(void);
void recent_add(const wchar_t *path, int folder);
int command(Doc *d, int cmd);
int dpi_scale(Doc *d, int v);
int alert(HWND owner, const char *msg, const char *info, const char *b1, const char *b2, const char *b3);
int prompt(HWND owner, const char *title, const char *msg, int nfields, const char *const *labels, wchar_t **values,
           const char *ok, int numeric);
FlatBtn *flat_get(HWND h);
HWND flat_new(Doc *d, HWND parent, int cmd, const wchar_t *glyph, int icon, const char *tip);
void flat_set(HWND h, int checked);
void flat_text(HWND h, const wchar_t *text);
void flat_tip(Doc *d, HWND h, const char *tip);

void editor_context_menu(Doc *d, int x, int y);
int handle_key(Doc *d, UINT vk, int down);
void theme_control(HWND h);
void page_zoom_step(int dir); /* +1 / -1, or 0 for 100 % */
void set_page_zoom(int z, int save);
void apply_page_zoom(Doc *d);

/* ---- editor.c ---- */
void editor_create(Doc *d);
void editor_style(Doc *d); /* fonts and colours changed */
const wchar_t *doc_text(Doc *d, int *len);
char *doc_text_utf8(Doc *d, size_t *len);
void set_text(Doc *d, const wchar_t *text);
void text_changed(Doc *d);
void highlight(Doc *d, int full);
void render_doc(Doc *d);
void push_preview(Doc *d);
void load_preview_shell(Doc *d);
void ensure_lines(Doc *d);
int line_of_char(Doc *d, int ci);
int doc_line_start(Doc *d, int line);
int doc_line_end(Doc *d, int line);
void get_sel(Doc *d, int *a, int *b);
void set_sel(Doc *d, int a, int b);
void replace_text(Doc *d, int a, int b, const wchar_t *s);
void editor_scrolled(Doc *d);
void sync_preview(Doc *d);
void preview_to(Doc *d, double fline, int bottom);
void scroll_editor_to(Doc *d, double fline, int bottom);
double editor_top(Doc *d, int offset, int *bottom);
void follow_editor(Doc *d);
void set_active_heading(Doc *d, int idx);
int heading_for_line(Doc *d, int line, int bottom);
void go_to_line(Doc *d, int line);
void push_selection(Doc *d);
int map_preview_selection(Doc *d, const wchar_t *text, int line, int end_line, int occ, int *a, int *b);
void format_command(Doc *d, int cmd);
int format_state(Doc *d, int kind);
void toggle_task(Doc *d, int line);
void insert_file_links(Doc *d, int a, int b, wchar_t **paths, int n);
void preview_message(Doc *d, const char *json);
void style_css(Buf *b, int for_export);
void build_export_html(Doc *d, Buf *h);
void js_str(Buf *b, const char *s);
void run_js(Doc *d, const char *js);
void paste_image(Doc *d);

/* ---- files.c ---- */
wchar_t *wide(const char *s);
char *utf8(const wchar_t *w);
wchar_t *wdup(const wchar_t *s);
const wchar_t *base_name(const wchar_t *path);
int has_ext(const wchar_t *path, const char *const *exts);
extern const char *const MD_EXTS[];
extern const char *const IMG_EXTS[];
char *read_file(const wchar_t *path, size_t *len);
int write_file(const wchar_t *path, const char *data, size_t len);
wchar_t *decode_text(const char *data, size_t len, int *crlf);
int doc_load(Doc *d, const wchar_t *path);
int doc_save(Doc *d, int save_as);
int confirm_close(Doc *d);
void doc_revert(Doc *d);
const wchar_t *doc_name(Doc *d, wchar_t *buf, size_t n);
void open_path(Doc *from, const wchar_t *path);
void open_folder(Doc *d, const wchar_t *path);
void open_remote(Doc *from, const char *url);
void open_url_dialog(Doc *d);
void open_link(Doc *d, const char *href);
char *raw_url(const char *url);
void export_html(Doc *d);
void export_pdf(Doc *d);
wchar_t *save_dialog(Doc *d, const char *ext, int kind);
void sidebar_create(Doc *d);
void sidebar_style(Doc *d);
void outline_reload(Doc *d);
void outline_anchor(Doc *d);
void rescan_folder(Doc *d);
void reveal_current(Doc *d);
void stop_watching(Doc *d);
void files_command(Doc *d, int cmd);
LRESULT sidebar_notify(Doc *d, NMHDR *nm);
void fnode_free(FNode *n);
void insert_image_dialog(Doc *d);
void show_sample(Doc *d);

/* ---- find.c ---- */
void find_create(Doc *d);
void find_style(Doc *d);
void show_find(Doc *d, int replace);
void hide_find(Doc *d);
void find_layout(Doc *d, RECT r);
int find_height(Doc *d);
void find_text_changed(Doc *d);
void find_view_changed(Doc *d);
void find_repaint(Doc *d);
void find_command(Doc *d, int cmd);
void find_push_preview(Doc *d);

/* regex.cpp */
#ifdef __cplusplus
extern "C" {
#endif
/* All matches of `pat` in text[0..n): count, -1 for a bad pattern, -2 on allocation failure.
   *out gets (start, length) pairs. */
long rx_find_all(const wchar_t *text, long n, const wchar_t *pat, int icase, long **out);
/* The replacement for all matches spanning text[a..a+len) ($1 … expanded); caller frees. */
wchar_t *rx_replacement(const wchar_t *text, long n, long a, long len, const wchar_t *pat, int icase, const wchar_t *fmt);
#ifdef __cplusplus
}
#endif

#endif
