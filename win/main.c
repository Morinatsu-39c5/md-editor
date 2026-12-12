/* main.c — MD Editor for Windows: windows, layout, menus, shortcuts, settings,
 * theming, and the small custom widgets (flat buttons, prompt dialogs). */
#include "app.h"
#include "resource.h"

#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <uxtheme.h>
#include <windowsx.h>

Settings S;
Palette P;
Doc *g_docs;
HINSTANCE g_inst;
char *g_css, *g_js;
wchar_t g_exe_dir[MAX_PATH];
HBRUSH g_br_bg, g_br_side, g_br_bar, g_br_field;
static wchar_t g_icon_face[LF_FACESIZE] = L"Segoe MDL2 Assets";
static HICON g_icon, g_icon_sm;

#define WIN_CLASS L"MDEditorWindow"
#define FLAT_CLASS L"MDFlatButton"
#define PROMPT_CLASS L"MDPrompt"
#define ZOOMBAR_CLASS L"MDZoomBar"

/* ------------------------------------------------------------------ */
/* settings (HKCU\Software\MDEditor)                                   */
/* ------------------------------------------------------------------ */

#define REG_KEY L"Software\\MDEditor"

static DWORD reg_get(const wchar_t *name, DWORD def) {
    DWORD v, sz = sizeof v;
    if (RegGetValueW(HKEY_CURRENT_USER, REG_KEY, name, RRF_RT_REG_DWORD, NULL, &v, &sz) == ERROR_SUCCESS) return v;
    return def;
}

static void reg_set(HKEY k, const wchar_t *name, DWORD v) { RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE *)&v, sizeof v); }

static const wchar_t *const color_keys[2][TEXT_PARTS] = {
    {L"EditorColor.light", L"PreviewColor.light", L"HeadingColor.light", L"CodeColor.light"},
    {L"EditorColor.dark", L"PreviewColor.dark", L"HeadingColor.dark", L"CodeColor.dark"},
};

/* recent documents and folders, most recent first */
typedef struct {
    wchar_t *path;
    int folder;
} Recent;
static Recent g_recent[10];
static int g_nrecent;

static void load_settings(void) {
    S.theme = (int)reg_get(L"Theme", THEME_SYSTEM);
    S.lang_pref = (int)reg_get(L"Language", (DWORD)-1);
    S.sync = (int)reg_get(L"SyncScroll", 1);
    S.mode = (int)reg_get(L"ViewMode", MODE_SPLIT);
    S.sidebar = (int)reg_get(L"ShowSidebar", 1);
    S.toolbar = (int)reg_get(L"ShowToolbar", 1);
    S.editor_size = (int)reg_get(L"EditorSize", 14);
    S.body_size = (int)reg_get(L"BodySize", 16);
    S.code_size = (int)reg_get(L"CodeSize", 14);
    S.side_w = (int)reg_get(L"SidebarWidth", 240);
    DWORD zoom = reg_get(L"PageZoom", PAGE_ZOOM_DEFAULT);
    S.page_zoom = zoom >= PAGE_ZOOM_MIN && zoom <= PAGE_ZOOM_MAX ? (int)zoom : PAGE_ZOOM_DEFAULT;
    for (int dark = 0; dark < 2; dark++)
        for (int part = 0; part < TEXT_PARTS; part++) {
            DWORD value = reg_get(color_keys[dark][part], CLR_INVALID);
            S.text_colors[dark][part] = value <= 0xFFFFFF ? value : CLR_INVALID;
        }
    if (S.mode < 0 || S.mode > 2) S.mode = MODE_SPLIT;
    if (S.theme < 0 || S.theme > 2) S.theme = THEME_SYSTEM;
    if (S.lang_pref >= LANG_COUNT) S.lang_pref = -1;
    if (S.editor_size < 8 || S.editor_size > 48) S.editor_size = 14;
    if (S.body_size < 8 || S.body_size > 48) S.body_size = 16;
    if (S.code_size < 8 || S.code_size > 48) S.code_size = 14;
    if (S.side_w < 120 || S.side_w > 800) S.side_w = 240;

    DWORD sz = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, REG_KEY, L"Recent", RRF_RT_REG_MULTI_SZ, NULL, NULL, &sz) == ERROR_SUCCESS && sz) {
        wchar_t *buf = malloc(sz + 4);
        if (RegGetValueW(HKEY_CURRENT_USER, REG_KEY, L"Recent", RRF_RT_REG_MULTI_SZ, NULL, buf, &sz) == ERROR_SUCCESS) {
            for (wchar_t *p = buf; *p && g_nrecent < 10; p += wcslen(p) + 1) {
                if (wcslen(p) < 3 || p[1] != L'|') continue;
                g_recent[g_nrecent].folder = p[0] == L'F';
                g_recent[g_nrecent++].path = wdup(p + 2);
            }
        }
        free(buf);
    }
}

void save_settings(void) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_KEY, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    reg_set(k, L"Theme", (DWORD)S.theme);
    reg_set(k, L"Language", (DWORD)S.lang_pref);
    reg_set(k, L"SyncScroll", (DWORD)S.sync);
    reg_set(k, L"ViewMode", (DWORD)S.mode);
    reg_set(k, L"ShowSidebar", (DWORD)S.sidebar);
    reg_set(k, L"ShowToolbar", (DWORD)S.toolbar);
    reg_set(k, L"EditorSize", (DWORD)S.editor_size);
    reg_set(k, L"BodySize", (DWORD)S.body_size);
    reg_set(k, L"CodeSize", (DWORD)S.code_size);
    reg_set(k, L"SidebarWidth", (DWORD)S.side_w);
    reg_set(k, L"PageZoom", (DWORD)S.page_zoom);
    for (int dark = 0; dark < 2; dark++)
        for (int part = 0; part < TEXT_PARTS; part++)
            reg_set(k, color_keys[dark][part], S.text_colors[dark][part]);
    size_t n = 1;
    for (int i = 0; i < g_nrecent; i++) n += wcslen(g_recent[i].path) + 3;
    wchar_t *buf = calloc(n + 1, sizeof *buf), *p = buf;
    for (int i = 0; i < g_nrecent; i++) {
        p += swprintf(p, n - (size_t)(p - buf), L"%c|%s", g_recent[i].folder ? L'F' : L'D', g_recent[i].path) + 1;
    }
    *p++ = 0;
    RegSetValueExW(k, L"Recent", 0, REG_MULTI_SZ, (const BYTE *)buf, (DWORD)((size_t)(p - buf) * sizeof *buf));
    free(buf);
    RegCloseKey(k);
}

void recent_add(const wchar_t *path, int folder) {
    if (!path) return;
    int i;
    for (i = 0; i < g_nrecent; i++)
        if (!_wcsicmp(g_recent[i].path, path)) break;
    Recent r;
    if (i < g_nrecent) {
        r = g_recent[i];
        memmove(g_recent + 1, g_recent, sizeof *g_recent * (size_t)i);
    } else {
        if (g_nrecent == 10) free(g_recent[--g_nrecent].path);
        memmove(g_recent + 1, g_recent, sizeof *g_recent * (size_t)g_nrecent);
        g_nrecent++;
        r.path = wdup(path);
    }
    r.folder = folder;
    g_recent[0] = r;
    save_settings();
    rebuild_menus();
    SHAddToRecentDocs(SHARD_PATHW, path);
}

/* ------------------------------------------------------------------ */
/* theme                                                               */
/* ------------------------------------------------------------------ */

static int system_dark(void) {
    DWORD v = 1, sz = sizeof v;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                 RRF_RT_REG_DWORD, NULL, &v, &sz);
    return v == 0;
}

static COLORREF mix(COLORREF a, COLORREF b, double t) {
    return RGB((int)(GetRValue(a) * (1 - t) + GetRValue(b) * t), (int)(GetGValue(a) * (1 - t) + GetGValue(b) * t),
               (int)(GetBValue(a) * (1 - t) + GetBValue(b) * t));
}

static COLORREF system_accent(int dark) {
    DWORD v, sz = sizeof v;
    COLORREF c = RGB(0, 103, 192);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent", L"AccentColorMenu",
                     RRF_RT_REG_DWORD, NULL, &v, &sz) == ERROR_SUCCESS)
        c = v & 0xFFFFFF; /* ABGR: the low three bytes are a COLORREF */
    return dark ? mix(c, RGB(255, 255, 255), 0.35) : c;
}

/* undocumented uxtheme entry points used by Explorer for dark menus and scrollbars */
typedef int(WINAPI *SetPreferredAppModeFn)(int);
typedef BOOL(WINAPI *AllowDarkModeForWindowFn)(HWND, BOOL);
typedef void(WINAPI *FlushMenuThemesFn)(void);
static SetPreferredAppModeFn pSetPreferredAppMode;
static AllowDarkModeForWindowFn pAllowDarkModeForWindow;
static FlushMenuThemesFn pFlushMenuThemes;

static void init_dark_api(void) {
    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    pSetPreferredAppMode = (SetPreferredAppModeFn)(void *)GetProcAddress(ux, MAKEINTRESOURCEA(135));
    pAllowDarkModeForWindow = (AllowDarkModeForWindowFn)(void *)GetProcAddress(ux, MAKEINTRESOURCEA(133));
    pFlushMenuThemes = (FlushMenuThemesFn)(void *)GetProcAddress(ux, MAKEINTRESOURCEA(136));
}

static const COLORREF default_text_colors[2][TEXT_PARTS] = {
    {RGB(31, 35, 40), RGB(31, 35, 40), RGB(9, 105, 218), RGB(17, 125, 115)},
    {RGB(230, 230, 230), RGB(240, 246, 252), RGB(68, 147, 248), RGB(78, 201, 176)},
};

static void build_text_palette(void) {
    const COLORREF *custom = S.text_colors[S.dark], *defaults = default_text_colors[S.dark];
    P.editor_fg = custom[TEXT_EDITOR] == CLR_INVALID ? defaults[TEXT_EDITOR] : custom[TEXT_EDITOR];
    P.k[HL_LINK] = defaults[TEXT_HEADING];
    P.k[HL_HEADING] = custom[TEXT_HEADING] == CLR_INVALID ? defaults[TEXT_HEADING] : custom[TEXT_HEADING];
    P.k[HL_CODEBLOCK] = custom[TEXT_CODE] == CLR_INVALID ? defaults[TEXT_CODE] : custom[TEXT_CODE];
    COLORREF inline_code = S.dark ? RGB(255, 123, 170) : RGB(196, 26, 107);
    P.k[HL_CODE] = custom[TEXT_CODE] == CLR_INVALID ? inline_code : custom[TEXT_CODE];
    P.k[HL_STRONG] = P.k[HL_EMPH] = P.editor_fg;
}

/* dark scrollbars and the like for a child control */
void theme_control(HWND h) {
    if (pAllowDarkModeForWindow) pAllowDarkModeForWindow(h, S.dark);
    SetWindowTheme(h, S.dark ? L"DarkMode_Explorer" : L"Explorer", NULL);
    SendMessageW(h, WM_THEMECHANGED, 0, 0);
}

static void build_palette(void) {
    int dark = S.theme == THEME_DARK || (S.theme == THEME_SYSTEM && system_dark());
    S.dark = dark;
    P.accent = system_accent(dark);
    if (dark) {
        P.bg = RGB(30, 30, 30);
        P.fg = default_text_colors[dark][TEXT_EDITOR];
        P.muted = RGB(155, 160, 168);
        P.faint = RGB(110, 118, 129);
        P.border = RGB(58, 58, 58);
        P.side_bg = RGB(37, 37, 38);
        P.side_fg = RGB(210, 210, 210);
        P.hover = RGB(55, 55, 58);
        P.press = RGB(70, 70, 74);
        P.bar_bg = RGB(43, 43, 43);
        P.field_bg = RGB(24, 24, 24);
        P.red = RGB(248, 81, 73);
        P.find_hl = RGB(97, 80, 25);
        P.k[HL_LIST] = RGB(240, 163, 94);
        P.k[HL_HTML] = RGB(199, 146, 234);
        P.k[HL_MATH] = RGB(157, 156, 255);
    } else {
        P.bg = RGB(255, 255, 255);
        P.fg = default_text_colors[dark][TEXT_EDITOR];
        P.muted = RGB(89, 99, 110);
        P.faint = RGB(150, 157, 166);
        P.border = RGB(224, 224, 224);
        P.side_bg = RGB(243, 243, 243);
        P.side_fg = RGB(31, 35, 40);
        P.hover = RGB(228, 228, 228);
        P.press = RGB(212, 212, 212);
        P.bar_bg = RGB(249, 249, 249);
        P.field_bg = RGB(255, 255, 255);
        P.red = RGB(209, 36, 47);
        P.find_hl = RGB(255, 233, 130);
        P.k[HL_LIST] = RGB(188, 76, 0);
        P.k[HL_HTML] = RGB(130, 80, 223);
        P.k[HL_MATH] = RGB(75, 73, 201);
    }
    build_text_palette();
    P.sel = mix(P.side_bg, P.accent, dark ? 0.35 : 0.18);
    P.k[HL_STRIKE] = P.k[HL_URL] = P.k[HL_QUOTE] = P.muted;
    P.k[HL_HR] = P.k[HL_TABLE] = P.k[HL_MARKER] = P.faint;
    if (g_br_bg) DeleteObject(g_br_bg), DeleteObject(g_br_side), DeleteObject(g_br_bar), DeleteObject(g_br_field);
    g_br_bg = CreateSolidBrush(P.bg);
    g_br_side = CreateSolidBrush(P.side_bg);
    g_br_bar = CreateSolidBrush(P.bar_bg);
    g_br_field = CreateSolidBrush(P.field_bg);
    if (pSetPreferredAppMode) pSetPreferredAppMode(dark ? 2 : 3);
    if (pFlushMenuThemes) pFlushMenuThemes();
}

static void theme_window(Doc *d) {
    BOOL dark = S.dark;
    DwmSetWindowAttribute(d->hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
    if (pAllowDarkModeForWindow) pAllowDarkModeForWindow(d->hwnd, dark);
    theme_control(d->tree);
    theme_control(d->outline);
    theme_control(d->editor);
    theme_control(d->tip);
    TreeView_SetBkColor(d->tree, P.side_bg);
    TreeView_SetTextColor(d->tree, P.side_fg);
    editor_style(d);
    sidebar_style(d);
    find_style(d);
    if (d->wv) {
        wv_color_scheme(d->wv, S.theme == THEME_SYSTEM ? 0 : S.theme == THEME_LIGHT ? 1 : 2);
        wv_background(d->wv, P.bg);
    }
    SetWindowPos(d->hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    DrawMenuBar(d->hwnd);
    InvalidateRect(d->hwnd, NULL, TRUE);
    RedrawWindow(d->hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME);
}

static void apply_theme_all(void) {
    build_palette();
    for (Doc *d = g_docs; d; d = d->next) theme_window(d);
}

/* ---- dark menu bar (the menu bar itself has no dark theme: draw it) ---- */

#define WM_UAHDRAWMENU 0x0091
#define WM_UAHDRAWMENUITEM 0x0092
typedef union {
    struct { DWORD cx, cy; } rgsizeBar[2];
    struct { DWORD cx, cy; } rgsizePopup[4];
} UAHMENUITEMMETRICS;
typedef struct {
    DWORD rgcx[4];
    DWORD fUpdateMaxWidths : 2;
} UAHMENUPOPUPMETRICS;
typedef struct {
    HMENU hmenu;
    HDC hdc;
    DWORD dwFlags;
} UAHMENU;
typedef struct {
    int iPosition;
    UAHMENUITEMMETRICS umim;
    UAHMENUPOPUPMETRICS umpm;
} UAHMENUITEM;
typedef struct {
    DRAWITEMSTRUCT dis;
    UAHMENU um;
    UAHMENUITEM umi;
} UAHDRAWMENUITEM;

static int dark_menubar(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, LRESULT *res) {
    if (!S.dark) return 0;
    switch (msg) {
    case WM_UAHDRAWMENU: {
        UAHMENU *m = (UAHMENU *)lp;
        MENUBARINFO mbi = {sizeof mbi};
        RECT wr;
        GetMenuBarInfo(hwnd, OBJID_MENU, 0, &mbi);
        GetWindowRect(hwnd, &wr);
        RECT r = mbi.rcBar;
        OffsetRect(&r, -wr.left, -wr.top);
        r.top -= 1;
        FillRect(m->hdc, &r, g_br_bar);
        *res = TRUE;
        return 1;
    }
    case WM_UAHDRAWMENUITEM: {
        UAHDRAWMENUITEM *u = (UAHDRAWMENUITEM *)lp;
        wchar_t text[256] = L"";
        MENUITEMINFOW mi = {sizeof mi, MIIM_STRING};
        mi.dwTypeData = text;
        mi.cch = 255;
        GetMenuItemInfoW(u->um.hmenu, (UINT)u->umi.iPosition, TRUE, &mi);
        UINT st = u->dis.itemState;
        COLORREF bg = (st & (ODS_HOTLIGHT | ODS_SELECTED)) ? P.hover : P.bar_bg;
        HBRUSH br = CreateSolidBrush(bg);
        FillRect(u->um.hdc, &u->dis.rcItem, br);
        DeleteObject(br);
        SetBkMode(u->um.hdc, TRANSPARENT);
        SetTextColor(u->um.hdc, (st & (ODS_INACTIVE | ODS_GRAYED)) ? P.faint : P.fg);
        DrawTextW(u->um.hdc, text, -1, &u->dis.rcItem,
                  DT_CENTER | DT_SINGLELINE | DT_VCENTER | ((st & ODS_NOACCEL) ? DT_HIDEPREFIX : 0));
        *res = TRUE;
        return 1;
    }
    case WM_NCPAINT:
    case WM_NCACTIVATE: {
        *res = DefWindowProcW(hwnd, msg, wp, lp);
        /* the 1-px light line below the menu bar */
        MENUBARINFO mbi = {sizeof mbi};
        if (!GetMenuBarInfo(hwnd, OBJID_MENU, 0, &mbi)) return 1;
        RECT cr, wr;
        GetClientRect(hwnd, &cr);
        MapWindowPoints(hwnd, NULL, (POINT *)&cr, 2);
        GetWindowRect(hwnd, &wr);
        OffsetRect(&cr, -wr.left, -wr.top);
        RECT line = {cr.left, cr.top - 1, cr.right, cr.top};
        HDC dc = GetWindowDC(hwnd);
        FillRect(dc, &line, g_br_bar);
        ReleaseDC(hwnd, dc);
        return 1;
    }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* shortcuts                                                           */
/* ------------------------------------------------------------------ */

enum { MC = 1, MS = 2, MA = 4 };
typedef struct {
    int cmd;
    UINT vk;
    int mods;
} Shortcut;

static const Shortcut KEYS[] = {
    {CMD_NEW, 'N', MC}, {CMD_OPEN, 'O', MC}, {CMD_OPEN_FOLDER, 'O', MC | MS}, {CMD_OPEN_URL, 'L', MC},
    {CMD_CLOSE, 'W', MC}, {CMD_SAVE, 'S', MC}, {CMD_SAVE_AS, 'S', MC | MS}, {CMD_EXPORT_HTML, 'E', MC | MS},
    {CMD_EXPORT_PDF, 'E', MC | MA}, {CMD_PRINT, 'P', MC},
    {CMD_FIND, 'F', MC}, {CMD_FIND_REPLACE, 'H', MC}, {CMD_FIND_NEXT, VK_F3, 0}, {CMD_FIND_PREV, VK_F3, MS},
    {CMD_FIND_NEXT, 'G', MC}, {CMD_FIND_PREV, 'G', MC | MS}, {CMD_REPLACE, '1', MC | MS}, {CMD_REPLACE_ALL, VK_RETURN, MC | MA},
    {CMD_FIND_SEL, 'E', MC},
    {CMD_BOLD, 'B', MC}, {CMD_ITALIC, 'I', MC}, {CMD_STRIKE, 'X', MC | MS}, {CMD_MARK, 'H', MC | MS}, {CMD_CODE, 'C', MC | MS},
    {CMD_LINK, 'K', MC}, {CMD_IMAGE, 'I', MC | MS},
    {CMD_H0, '0', MC | MA}, {CMD_H1, '1', MC}, {CMD_H2, '2', MC}, {CMD_H3, '3', MC}, {CMD_H4, '4', MC}, {CMD_H5, '5', MC},
    {CMD_H6, '6', MC}, {CMD_QUOTE, 'Q', MC | MA}, {CMD_UL, 'U', MC | MA}, {CMD_OL, 'O', MC | MA}, {CMD_TASK, 'X', MC | MA},
    {CMD_CODEBLOCK, 'C', MC | MA}, {CMD_TABLE, 'T', MC | MA}, {CMD_HR, VK_OEM_MINUS, MC | MA}, {CMD_TOC, 'T', MC | MS},
    {CMD_INDENT, VK_OEM_6, MC}, {CMD_OUTDENT, VK_OEM_4, MC},
    {CMD_MODE_EDITOR, '1', MC | MA}, {CMD_MODE_SPLIT, '2', MC | MA}, {CMD_MODE_PREVIEW, '3', MC | MA},
    {CMD_SIDEBAR, 'S', MC | MA}, {CMD_SYNC, 'Y', MC | MA}, {CMD_ZOOM_IN, VK_OEM_PLUS, MC}, {CMD_ZOOM_IN, VK_ADD, MC},
    {CMD_ZOOM_OUT, VK_OEM_MINUS, MC}, {CMD_ZOOM_OUT, VK_SUBTRACT, MC}, {CMD_ZOOM_RESET, '0', MC},
    {CMD_PAGE_ZOOM_IN, VK_OEM_PLUS, MC | MS}, {CMD_PAGE_ZOOM_IN, VK_ADD, MC | MS}, {CMD_PAGE_ZOOM_OUT, VK_OEM_MINUS, MC | MS},
    {CMD_PAGE_ZOOM_OUT, VK_SUBTRACT, MC | MS}, {CMD_PAGE_ZOOM_RESET, '0', MC | MS},
    {CMD_TOOLBAR, 'T', MC | MA | MS}, {CMD_FULLSCREEN, VK_F11, 0}, {CMD_SAMPLE, VK_F1, 0},
    {CMD_REDO, 'Z', MC | MS},
};

static int key_mods(void) {
    return (GetKeyState(VK_CONTROL) < 0 ? MC : 0) | (GetKeyState(VK_SHIFT) < 0 ? MS : 0) | (GetKeyState(VK_MENU) < 0 ? MA : 0);
}

static int shortcut_for(UINT vk, int mods) {
    for (size_t i = 0; i < sizeof KEYS / sizeof *KEYS; i++)
        if (KEYS[i].vk == vk && KEYS[i].mods == mods) return KEYS[i].cmd;
    return 0;
}

/* "Ctrl+Shift+S" for the first shortcut of a command */
static void shortcut_text(int cmd, wchar_t *out, size_t n) {
    out[0] = 0;
    for (size_t i = 0; i < sizeof KEYS / sizeof *KEYS; i++) {
        if (KEYS[i].cmd != cmd) continue;
        wchar_t key[16];
        UINT vk = KEYS[i].vk;
        if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) swprintf(key, 16, L"%c", vk);
        else if (vk >= VK_F1 && vk <= VK_F12) swprintf(key, 16, L"F%u", vk - VK_F1 + 1);
        else if (vk == VK_OEM_PLUS) wcscpy(key, L"=");
        else if (vk == VK_OEM_MINUS) wcscpy(key, L"-");
        else if (vk == VK_OEM_4) wcscpy(key, L"[");
        else if (vk == VK_OEM_6) wcscpy(key, L"]");
        else if (vk == VK_RETURN) wcscpy(key, L"Enter");
        else key[0] = 0;
        swprintf(out, n, L"%s%s%s%s", KEYS[i].mods & MC ? L"Ctrl+" : L"", KEYS[i].mods & MA ? L"Alt+" : L"",
                 KEYS[i].mods & MS ? L"Shift+" : L"", key);
        return;
    }
}

/* ------------------------------------------------------------------ */
/* menus                                                               */
/* ------------------------------------------------------------------ */

/* "文件(&F)", or "&File" in English */
static wchar_t *menu_title(const char *key, char letter, wchar_t *buf, size_t n) {
    wchar_t *t = wide(T(key));
    if (i18n_lang() == LANG_EN) {
        wchar_t *p = wcschr(t, (wchar_t)letter);
        if (!p) p = wcschr(t, (wchar_t)(letter + 32));
        if (p) swprintf(buf, n, L"%.*s&%s", (int)(p - t), t, p);
        else swprintf(buf, n, L"%s", t);
    } else {
        swprintf(buf, n, L"%s(&%c)", t, letter);
    }
    free(t);
    return buf;
}

static void item(HMENU m, int cmd, const char *label) {
    wchar_t sc[32], buf[300];
    wchar_t *t = wide(label);
    shortcut_text(cmd, sc, 32);
    if (cmd == CMD_UNDO) wcscpy(sc, L"Ctrl+Z");
    else if (cmd == CMD_REDO) wcscpy(sc, L"Ctrl+Y");
    else if (cmd == CMD_CUT) wcscpy(sc, L"Ctrl+X");
    else if (cmd == CMD_COPY) wcscpy(sc, L"Ctrl+C");
    else if (cmd == CMD_PASTE) wcscpy(sc, L"Ctrl+V");
    else if (cmd == CMD_DELETE) wcscpy(sc, L"Del");
    else if (cmd == CMD_SELECT_ALL) wcscpy(sc, L"Ctrl+A");
    swprintf(buf, 300, sc[0] ? L"%s\t%s" : L"%s", t, sc);
    AppendMenuW(m, MF_STRING, (UINT_PTR)cmd, buf);
    free(t);
}

static void sep(HMENU m) { AppendMenuW(m, MF_SEPARATOR, 0, NULL); }

static HMENU sub(HMENU bar, const char *key, char letter) {
    HMENU m = CreatePopupMenu();
    wchar_t buf[128];
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)m, menu_title(key, letter, buf, 128));
    return m;
}

static HMENU sub_plain(HMENU parent, const char *label) {
    HMENU m = CreatePopupMenu();
    wchar_t *t = wide(label);
    AppendMenuW(parent, MF_POPUP, (UINT_PTR)m, t);
    free(t);
    return m;
}

static void fill_recent(HMENU m) {
    while (GetMenuItemCount(m) > 0) DeleteMenu(m, 0, MF_BYPOSITION);
    for (int i = 0; i < g_nrecent; i++) {
        wchar_t buf[MAX_PATH + 16];
        swprintf(buf, MAX_PATH + 16, L"&%d  %s%s", (i + 1) % 10, g_recent[i].path, g_recent[i].folder ? L"\\" : L"");
        AppendMenuW(m, MF_STRING, (UINT_PTR)(CMD_RECENT_0 + i), buf);
    }
    if (g_nrecent) sep(m);
    wchar_t *t = wide(T("清除菜单"));
    AppendMenuW(m, MF_STRING | (g_nrecent ? 0 : MF_GRAYED), CMD_CLEAR_RECENT, t);
    free(t);
}

static HMENU build_menu(HMENU *recent) {
    HMENU bar = CreateMenu();

    HMENU file = sub(bar, N_("文件"), 'F');
    item(file, CMD_NEW, T("新建"));
    item(file, CMD_OPEN, T("打开…"));
    item(file, CMD_OPEN_FOLDER, T("打开文件夹…"));
    item(file, CMD_OPEN_URL, T("打开网址…"));
    *recent = sub_plain(file, T("打开最近使用"));
    fill_recent(*recent);
    sep(file);
    item(file, CMD_SAVE, T("存储…"));
    item(file, CMD_SAVE_AS, T("存储为…"));
    item(file, CMD_REVERT, T("复原到上次存储的版本"));
    sep(file);
    item(file, CMD_EXPORT_HTML, T("导出 HTML…"));
    item(file, CMD_EXPORT_PDF, T("导出 PDF…"));
    item(file, CMD_PRINT, T("打印…"));
    sep(file);
    item(file, CMD_CLOSE, T("关闭"));
    item(file, CMD_EXIT, T("退出 MD Editor"));

    HMENU edit = sub(bar, N_("编辑"), 'E');
    item(edit, CMD_UNDO, T("撤销"));
    item(edit, CMD_REDO, T("重做"));
    sep(edit);
    item(edit, CMD_CUT, T("剪切"));
    item(edit, CMD_COPY, T("拷贝"));
    item(edit, CMD_PASTE, T("粘贴"));
    item(edit, CMD_DELETE, T("删除"));
    item(edit, CMD_SELECT_ALL, T("全选"));
    sep(edit);
    item(edit, CMD_FIND, T("查找…"));
    item(edit, CMD_FIND_REPLACE, T("查找并替换…"));
    item(edit, CMD_FIND_NEXT, T("查找下一个"));
    item(edit, CMD_FIND_PREV, T("查找上一个"));
    item(edit, CMD_REPLACE, T("替换"));
    item(edit, CMD_REPLACE_ALL, T("全部替换"));
    item(edit, CMD_FIND_SEL, T("使用所选内容查找"));

    HMENU fmt = sub(bar, N_("格式"), 'O');
    item(fmt, CMD_BOLD, T("粗体"));
    item(fmt, CMD_ITALIC, T("斜体"));
    item(fmt, CMD_STRIKE, T("删除线"));
    item(fmt, CMD_MARK, T("高亮"));
    item(fmt, CMD_CODE, T("行内代码"));
    sep(fmt);
    item(fmt, CMD_LINK, T("链接"));
    item(fmt, CMD_IMAGE, T("图片…"));
    sep(fmt);
    HMENU head = sub_plain(fmt, T("标题"));
    item(head, CMD_H0, T("正文"));
    for (int i = 1; i <= 6; i++) {
        char t[32];
        snprintf(t, sizeof t, T("标题 %d"), i);
        item(head, CMD_H0 + i, t);
    }
    item(fmt, CMD_QUOTE, T("引用"));
    item(fmt, CMD_UL, T("无序列表"));
    item(fmt, CMD_OL, T("有序列表"));
    item(fmt, CMD_TASK, T("任务列表"));
    item(fmt, CMD_CODEBLOCK, T("代码块"));
    item(fmt, CMD_TABLE, T("表格…"));
    item(fmt, CMD_HR, T("分隔线"));
    item(fmt, CMD_TOC, T("目录 [TOC]"));
    sep(fmt);
    item(fmt, CMD_INDENT, T("增加缩进"));
    item(fmt, CMD_OUTDENT, T("减少缩进"));

    HMENU view = sub(bar, N_("显示"), 'V');
    item(view, CMD_MODE_EDITOR, T("仅编辑器"));
    item(view, CMD_MODE_SPLIT, T("分栏"));
    item(view, CMD_MODE_PREVIEW, T("仅预览（阅读模式）"));
    sep(view);
    item(view, CMD_SIDEBAR, T("显示侧边栏"));
    item(view, CMD_SYNC, T("同步滚动"));
    sep(view);
    HMENU text = sub_plain(view, T("文字大小"));
    item(text, CMD_ZOOM_IN, T("放大"));
    item(text, CMD_ZOOM_OUT, T("缩小"));
    item(text, CMD_ZOOM_RESET, T("实际大小"));
    HMENU page = sub_plain(view, T("页面缩放"));
    item(page, CMD_PAGE_ZOOM_IN, T("放大"));
    item(page, CMD_PAGE_ZOOM_OUT, T("缩小"));
    item(page, CMD_PAGE_ZOOM_RESET, T("实际大小"));
    item(view, CMD_TEXT_COLORS, T("文字颜色…"));
    sep(view);
    item(view, CMD_TOOLBAR, T("显示工具栏"));
    item(view, CMD_FULLSCREEN, T("进入全屏幕"));
    sep(view);
    HMENU theme = sub_plain(view, T("主题"));
    item(theme, CMD_THEME_SYSTEM, T("跟随系统"));
    item(theme, CMD_THEME_LIGHT, T("浅色"));
    item(theme, CMD_THEME_DARK, T("深色"));
    HMENU lang = sub_plain(view, T("语言"));
    item(lang, CMD_LANG_SYSTEM, T("跟随系统"));
    sep(lang);
    for (int i = 0; i < LANG_COUNT; i++) item(lang, CMD_LANG_0 + i, i18n_native_name(i));

    HMENU help = sub(bar, N_("帮助"), 'H');
    item(help, CMD_SAMPLE, T("Markdown 语法示例"));
    sep(help);
    item(help, CMD_ABOUT, T("关于 MD Editor"));
    return bar;
}

void rebuild_menus(void) {
    for (Doc *d = g_docs; d; d = d->next) {
        HMENU old = GetMenu(d->hwnd), recent;
        SetMenu(d->hwnd, build_menu(&recent));
        if (old) DestroyMenu(old);
        DrawMenuBar(d->hwnd);
    }
}

static void check(HMENU m, int cmd, int on) { CheckMenuItem(m, (UINT)cmd, MF_BYCOMMAND | (on ? MF_CHECKED : MF_UNCHECKED)); }
static void enable(HMENU m, int cmd, int on) { EnableMenuItem(m, (UINT)cmd, MF_BYCOMMAND | (on ? MF_ENABLED : MF_GRAYED)); }

static void init_menu(Doc *d, HMENU m) {
    check(m, CMD_MODE_EDITOR, d->mode == MODE_EDITOR);
    check(m, CMD_MODE_SPLIT, d->mode == MODE_SPLIT);
    check(m, CMD_MODE_PREVIEW, d->mode == MODE_PREVIEW);
    check(m, CMD_SIDEBAR, d->sidebar);
    check(m, CMD_SYNC, S.sync);
    check(m, CMD_TOOLBAR, S.toolbar);
    check(m, CMD_THEME_SYSTEM, S.theme == THEME_SYSTEM);
    check(m, CMD_THEME_LIGHT, S.theme == THEME_LIGHT);
    check(m, CMD_THEME_DARK, S.theme == THEME_DARK);
    check(m, CMD_LANG_SYSTEM, S.lang_pref < 0);
    for (int i = 0; i < LANG_COUNT; i++) check(m, CMD_LANG_0 + i, S.lang_pref == i);
    check(m, CMD_BOLD, format_state(d, HL_STRONG));
    check(m, CMD_ITALIC, format_state(d, HL_EMPH));
    check(m, CMD_STRIKE, format_state(d, HL_STRIKE));
    check(m, CMD_CODE, format_state(d, HL_CODE));
    enable(m, CMD_SAVE, !d->downloading);
    enable(m, CMD_SAVE_AS, !d->downloading);
    enable(m, CMD_REVERT, d->path && d->dirty);
    enable(m, CMD_UNDO, (BOOL)SendMessageW(d->editor, EM_CANUNDO, 0, 0));
    enable(m, CMD_REDO, (BOOL)SendMessageW(d->editor, EM_CANREDO, 0, 0));
    enable(m, CMD_EXPORT_PDF, wv_ok(d->wv));
    enable(m, CMD_PRINT, wv_ok(d->wv));
}

/* ------------------------------------------------------------------ */
/* flat buttons (toolbar, find bar, sidebar headers)                   */
/* ------------------------------------------------------------------ */

enum { ICON_NONE, ICON_SIDEBAR, ICON_SPLIT, ICON_COLLAPSE };

struct FlatBtn {
    Doc *d;
    int cmd, glyph_font, icon, checked, hover, pressed, text_style;
    wchar_t text[64];
};

FlatBtn *flat_get(HWND h) { return (FlatBtn *)GetWindowLongPtrW(h, GWLP_USERDATA); }

void flat_set(HWND h, int checked) {
    FlatBtn *b = flat_get(h);
    if (b && b->checked != checked) {
        b->checked = checked;
        InvalidateRect(h, NULL, FALSE);
    }
}

void flat_text(HWND h, const wchar_t *text) {
    FlatBtn *b = flat_get(h);
    if (!b) return;
    wcsncpy(b->text, text, 63);
    InvalidateRect(h, NULL, FALSE);
}

void flat_tip(Doc *d, HWND h, const char *tip) {
    wchar_t *t = wide(tip);
    TOOLINFOW ti = {sizeof ti, TTF_IDISHWND | TTF_SUBCLASS, GetParent(h), (UINT_PTR)h};
    ti.lpszText = t;
    SendMessageW(d->tip, TTM_DELTOOLW, 0, (LPARAM)&ti);
    SendMessageW(d->tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    free(t);
}

static void draw_icon(HDC dc, int icon, RECT r, COLORREF c, int s) {
    HPEN pen = CreatePen(PS_SOLID, s >= 2 ? 2 : 1, c), old = SelectObject(dc, pen);
    HBRUSH ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
    int cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2, w = 8 * s, h = 6 * s + s / 2;
    RECT b = {cx - w, cy - h, cx + w, cy + h};
    if (icon == ICON_SIDEBAR || icon == ICON_SPLIT) {
        RoundRect(dc, b.left, b.top, b.right, b.bottom, 3 * s, 3 * s);
        int x = icon == ICON_SIDEBAR ? b.left + (b.right - b.left) / 3 : cx;
        MoveToEx(dc, x, b.top, NULL);
        LineTo(dc, x, b.bottom);
    } else if (icon == ICON_COLLAPSE) {
        for (int k = 0; k < 2; k++) {
            int y = cy - 4 * s + k * 5 * s;
            MoveToEx(dc, cx - 4 * s, y + 3 * s, NULL);
            LineTo(dc, cx, y);
            LineTo(dc, cx + 4 * s + 1, y + 3 * s + 1);
        }
    }
    SelectObject(dc, ob);
    SelectObject(dc, old);
    DeleteObject(pen);
}

static LRESULT CALLBACK flat_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    FlatBtn *b = flat_get(h);
    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        break;
    }
    case WM_NCDESTROY:
        free(b);
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r;
        GetClientRect(h, &r);
        HWND parent = GetParent(h);
        Doc *d = b->d;
        /* the background of whatever the button sits on */
        COLORREF base = P.bar_bg;
        if (d && (h == d->files_btn[0] || h == d->files_btn[1] || h == d->files_btn[2])) base = P.side_bg;
        (void)parent;
        COLORREF bg = b->pressed ? P.press : b->checked ? P.press : b->hover ? P.hover : base;
        HBRUSH br = CreateSolidBrush(bg), bb = CreateSolidBrush(base);
        FillRect(dc, &r, bb);
        if (bg != base) {
            HBRUSH ob = SelectObject(dc, br);
            HPEN op = SelectObject(dc, GetStockObject(NULL_PEN));
            int rr = dpi_scale(d, 6);
            RoundRect(dc, r.left, r.top, r.right + 1, r.bottom + 1, rr, rr);
            SelectObject(dc, ob);
            SelectObject(dc, op);
        }
        DeleteObject(br);
        DeleteObject(bb);
        COLORREF fg = IsWindowEnabled(h) ? (b->checked && b->text_style == 3 ? P.accent : P.fg) : P.faint;
        if (b->icon) {
            draw_icon(dc, b->icon, r, fg, d ? (d->dpi + 48) / 96 : 1);
        } else {
            HFONT f = !d ? NULL : b->glyph_font ? d->f_icon : b->text_style == 1 ? d->f_title : d->f_ui;
            HFONT tmp = NULL;
            if (d && b->text_style >= 10) { /* B / I / S drawn in their own style */
                LOGFONTW lf;
                GetObjectW(d->f_title, sizeof lf, &lf);
                lf.lfWeight = b->text_style == 10 ? FW_BOLD : FW_NORMAL;
                lf.lfItalic = b->text_style == 11;
                lf.lfStrikeOut = b->text_style == 12;
                if (b->text_style == 13) wcscpy(lf.lfFaceName, L"Consolas");
                tmp = CreateFontIndirectW(&lf);
                f = tmp;
            }
            HFONT of = f ? SelectObject(dc, f) : NULL;
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, fg);
            DrawTextW(dc, b->text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            if (of) SelectObject(dc, of);
            if (tmp) DeleteObject(tmp);
        }
        EndPaint(h, &ps);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (!b->hover) {
            b->hover = 1;
            TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, h, 0};
            TrackMouseEvent(&t);
            InvalidateRect(h, NULL, FALSE);
        }
        return 0;
    case WM_MOUSELEAVE:
        b->hover = b->pressed = 0;
        InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        b->pressed = 1;
        SetCapture(h);
        InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        int was = b->pressed;
        b->pressed = 0;
        ReleaseCapture();
        InvalidateRect(h, NULL, FALSE);
        POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        RECT r;
        GetClientRect(h, &r);
        if (was && PtInRect(&r, pt)) PostMessageW(GetAncestor(h, GA_ROOT), WM_COMMAND, (WPARAM)b->cmd, (LPARAM)h);
        return 0;
    }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

/* glyph: text to draw; icon: ICON_* custom drawing, or -1 for a Segoe icon-font glyph */
HWND flat_new(Doc *d, HWND parent, int cmd, const wchar_t *glyph, int icon, const char *tip) {
    FlatBtn *b = calloc(1, sizeof *b);
    b->d = d;
    b->cmd = cmd;
    if (icon == -1) b->glyph_font = 1;
    else if (icon >= 10) b->text_style = icon;
    else b->icon = icon;
    if (glyph) wcsncpy(b->text, glyph, 63);
    HWND h = CreateWindowExW(0, FLAT_CLASS, L"", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, parent, (HMENU)(INT_PTR)cmd, g_inst, b);
    if (tip) flat_tip(d, h, tip);
    return h;
}

/* ------------------------------------------------------------------ */
/* dialogs                                                             */
/* ------------------------------------------------------------------ */

int alert(HWND owner, const char *msg, const char *info, const char *b1, const char *b2, const char *b3) {
    wchar_t *m = wide(msg), *in = info ? wide(info) : NULL, *t1 = wide(b1 ? b1 : T("好")), *t2 = b2 ? wide(b2) : NULL,
            *t3 = b3 ? wide(b3) : NULL;
    TASKDIALOG_BUTTON btn[3];
    int n = 0;
    btn[n++] = (TASKDIALOG_BUTTON){1000, t1};
    if (t3) btn[n++] = (TASKDIALOG_BUTTON){1002, t3};
    if (t2) btn[n++] = (TASKDIALOG_BUTTON){1001, t2};
    TASKDIALOGCONFIG c = {sizeof c};
    c.hwndParent = owner;
    c.hInstance = g_inst;
    c.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | (t2 ? TDF_ALLOW_DIALOG_CANCELLATION : TDF_ALLOW_DIALOG_CANCELLATION);
    c.pszWindowTitle = L"MD Editor";
    c.pszMainInstruction = m;
    c.pszContent = in;
    c.cButtons = (UINT)n;
    c.pButtons = btn;
    c.nDefaultButton = 1000;
    int res = 1001;
    if (FAILED(TaskDialogIndirect(&c, &res, NULL, NULL))) res = 1001;
    if (res == IDCANCEL) res = t2 ? 1001 : 1000;
    free(m), free(in), free(t1), free(t2), free(t3);
    return res;
}

typedef struct {
    HWND edits[4];
    int n, done, ok, numeric;
    wchar_t **values;
} Prompt;

static LRESULT CALLBACK prompt_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    Prompt *p = (Prompt *)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
    case WM_NCCREATE:
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lp)->lpCreateParams);
        break;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wp, P.fg);
        SetBkColor((HDC)wp, msg == WM_CTLCOLOREDIT ? P.field_bg : P.bg);
        return (LRESULT)(msg == WM_CTLCOLOREDIT ? g_br_field : g_br_bg);
    case WM_ERASEBKGND: {
        RECT r;
        GetClientRect(h, &r);
        FillRect((HDC)wp, &r, g_br_bg);
        return 1;
    }
    case DM_GETDEFID:
        return MAKELONG(IDOK, DC_HASDEFID);
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL) {
            p->ok = LOWORD(wp) == IDOK;
            if (p->ok)
                for (int i = 0; i < p->n; i++) {
                    int len = GetWindowTextLengthW(p->edits[i]);
                    free(p->values[i]);
                    p->values[i] = malloc(sizeof(wchar_t) * (size_t)(len + 1));
                    GetWindowTextW(p->edits[i], p->values[i], len + 1);
                }
            p->done = 1;
            return 0;
        }
        break;
    case WM_CLOSE:
        p->done = 1;
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

int prompt(HWND owner, const char *title, const char *msg, int nfields, const char *const *labels, wchar_t **values,
           const char *ok, int numeric) {
    UINT dpi = owner ? GetDpiForWindow(owner) : 96;
#define PX(v) MulDiv((v), (int)dpi, 96)
    NONCLIENTMETRICSW ncm = {sizeof ncm};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0, dpi);
    HFONT font = CreateFontIndirectW(&ncm.lfMessageFont);
    Prompt p = {{0}, nfields, 0, 0, numeric, values};
    int W = PX(440), pad = PX(20), y = pad;
    wchar_t *wt = wide(title);
    RECT orc = {0, 0, 800, 600};
    if (owner) GetWindowRect(owner, &orc);
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, PROMPT_CLASS, wt, WS_POPUP | WS_CAPTION | WS_SYSMENU, 0, 0, W, 100, owner, NULL,
                               g_inst, &p);
    free(wt);
    BOOL dark = S.dark;
    DwmSetWindowAttribute(dlg, 20, &dark, sizeof dark);
    HWND ctl[16];
    int nc = 0;
    if (msg && *msg) {
        wchar_t *wm = wide(msg);
        HDC dc = GetDC(dlg);
        HFONT of = SelectObject(dc, font);
        RECT tr = {0, 0, W - 2 * pad - PX(16), 0};
        DrawTextW(dc, wm, -1, &tr, DT_CALCRECT | DT_WORDBREAK);
        SelectObject(dc, of);
        ReleaseDC(dlg, dc);
        ctl[nc++] = CreateWindowExW(0, L"STATIC", wm, WS_CHILD | WS_VISIBLE, pad, y, W - 2 * pad - PX(16), tr.bottom, dlg, NULL, g_inst, NULL);
        y += tr.bottom + PX(12);
        free(wm);
    }
    int lw = 0;
    for (int i = 0; i < nfields; i++)
        if (labels && labels[i]) lw = PX(90);
    for (int i = 0; i < nfields; i++) {
        if (lw) {
            wchar_t *wl = wide(labels[i] ? labels[i] : "");
            ctl[nc++] = CreateWindowExW(0, L"STATIC", wl, WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, pad, y, lw - PX(8), PX(26), dlg, NULL,
                                        g_inst, NULL);
            free(wl);
        }
        p.edits[i] = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", values[i] ? values[i] : L"",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | (numeric ? ES_NUMBER : 0), pad + lw, y,
                                     W - 2 * pad - lw - PX(16), PX(26), dlg, (HMENU)(INT_PTR)(200 + i), g_inst, NULL);
        ctl[nc++] = p.edits[i];
        y += PX(34);
    }
    y += PX(8);
    int bw = PX(96), bh = PX(30);
    wchar_t *wok = wide(ok ? ok : T("好")), *wc = wide(T("取消"));
    HWND bok = CreateWindowExW(0, L"BUTTON", wok, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, W - pad - PX(16) - 2 * bw - PX(8), y,
                               bw, bh, dlg, (HMENU)IDOK, g_inst, NULL);
    HWND bc = CreateWindowExW(0, L"BUTTON", wc, WS_CHILD | WS_VISIBLE | WS_TABSTOP, W - pad - PX(16) - bw, y, bw, bh, dlg, (HMENU)IDCANCEL,
                              g_inst, NULL);
    free(wok), free(wc);
    ctl[nc++] = bok;
    ctl[nc++] = bc;
    for (int i = 0; i < nc; i++) {
        SendMessageW(ctl[i], WM_SETFONT, (WPARAM)font, TRUE);
        if (S.dark) {
            if (pAllowDarkModeForWindow) pAllowDarkModeForWindow(ctl[i], TRUE);
            SetWindowTheme(ctl[i], L"DarkMode_Explorer", NULL);
        }
    }
    y += bh + pad;
    RECT wr = {0, 0, W, y};
    AdjustWindowRectExForDpi(&wr, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME, dpi);
    int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
    SetWindowPos(dlg, NULL, (orc.left + orc.right - ww) / 2, orc.top + (orc.bottom - orc.top - wh) / 3, ww, wh, SWP_NOZORDER);
    if (owner) EnableWindow(owner, FALSE);
    ShowWindow(dlg, SW_SHOW);
    if (nfields) {
        SetFocus(p.edits[0]);
        SendMessageW(p.edits[0], EM_SETSEL, 0, -1);
    }
    MSG m;
    while (!p.done && GetMessageW(&m, NULL, 0, 0)) {
        if (m.message == WM_KEYDOWN && m.wParam == VK_ESCAPE) {
            p.done = 1;
            break;
        }
        if (!IsDialogMessageW(dlg, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    if (m.message == WM_QUIT) PostQuitMessage((int)m.wParam);
    if (owner) EnableWindow(owner, TRUE);
    DestroyWindow(dlg);
    if (owner) SetActiveWindow(owner);
    DeleteObject(font);
    return p.ok;
#undef PX
}

/* ------------------------------------------------------------------ */
/* windows                                                             */
/* ------------------------------------------------------------------ */

int dpi_scale(Doc *d, int v) { return MulDiv(v, d ? d->dpi : 96, 96); }

Doc *doc_from_hwnd(HWND h) {
    HWND root = GetAncestor(h, GA_ROOT);
    for (Doc *d = g_docs; d; d = d->next)
        if (d->hwnd == root) return d;
    return NULL;
}

int doc_alive(Doc *d) {
    for (Doc *x = g_docs; x; x = x->next)
        if (x == d) return 1;
    return 0;
}

Doc *active_doc(void) {
    Doc *d = doc_from_hwnd(GetActiveWindow());
    if (!d) d = doc_from_hwnd(GetForegroundWindow());
    return d ? d : g_docs;
}

static void make_fonts(Doc *d) {
    if (d->f_ui) DeleteObject(d->f_ui), DeleteObject(d->f_ui_bold), DeleteObject(d->f_icon), DeleteObject(d->f_small),
        DeleteObject(d->f_title);
    NONCLIENTMETRICSW ncm = {sizeof ncm};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0, (UINT)d->dpi);
    LOGFONTW lf = ncm.lfMessageFont;
    d->f_ui = CreateFontIndirectW(&lf);
    LOGFONTW lb = lf;
    lb.lfWeight = FW_SEMIBOLD;
    lb.lfHeight = -MulDiv(11, d->dpi, 96);
    d->f_ui_bold = CreateFontIndirectW(&lb);
    LOGFONTW ls = lf;
    ls.lfHeight = -MulDiv(12, d->dpi, 96);
    d->f_small = CreateFontIndirectW(&ls);
    LOGFONTW lt = lf;
    lt.lfHeight = -MulDiv(15, d->dpi, 96);
    lt.lfWeight = FW_SEMIBOLD;
    d->f_title = CreateFontIndirectW(&lt);
    LOGFONTW li = {0};
    li.lfHeight = -MulDiv(15, d->dpi, 96);
    li.lfCharSet = DEFAULT_CHARSET;
    wcscpy(li.lfFaceName, g_icon_face);
    d->f_icon = CreateFontIndirectW(&li);
}

static void set_fonts(Doc *d) {
    HWND kids[] = {d->find_edit, d->repl_edit, d->tree, d->find_count};
    for (size_t i = 0; i < sizeof kids / sizeof *kids; i++)
        if (kids[i]) SendMessageW(kids[i], WM_SETFONT, (WPARAM)d->f_ui, TRUE);
    SendMessageW(d->tip, WM_SETFONT, (WPARAM)d->f_ui, TRUE);
}

typedef struct {
    int cmd;
    const wchar_t *glyph;
    int icon;
    const char *tip;
} ToolDef;

/* toolbar buttons: Segoe Fluent Icons / MDL2 glyphs, or drawn text */
static const ToolDef TOOLS[] = {
    {CMD_SIDEBAR, NULL, ICON_SIDEBAR, N_("显示/隐藏侧边栏")},
    {0},
    {CMD_BOLD, L"B", 10, N_("粗体")},
    {CMD_ITALIC, L"I", 11, N_("斜体")},
    {CMD_STRIKE, L"S", 12, N_("删除线")},
    {CMD_CODE, L"\xE943", -1, N_("行内代码")},
    {CMD_HEADING_MENU, L"H", 10, N_("标题")},
    {0},
    {CMD_LINK, L"\xE71B", -1, N_("链接")},
    {CMD_IMAGE, L"\xE8B9", -1, N_("插入图片")},
    {0},
    {CMD_UL, L"\xE8FD", -1, N_("无序列表")},
    {CMD_OL, L"\xE9D5", -1, N_("有序列表")},
    {CMD_TASK, L"\xE73A", -1, N_("任务列表")},
    {CMD_QUOTE, L"\x201C", 14, N_("引用")},
    {CMD_CODEBLOCK, L"{ }", 13, N_("代码块")},
    {CMD_TABLE, L"\xE80A", -1, N_("插入表格…")},
    {-1},
    {CMD_MODE_EDITOR, L"\xE70F", -1, N_("仅编辑器")},
    {CMD_MODE_SPLIT, NULL, ICON_SPLIT, N_("分栏")},
    {CMD_MODE_PREVIEW, L"\xE7B3", -1, N_("仅预览（阅读模式）")},
};
#define NTOOLS ((int)(sizeof TOOLS / sizeof *TOOLS))

static void tooltip_text(Doc *d, HWND h, const char *label, int cmd) {
    wchar_t sc[32];
    char buf[256];
    shortcut_text(cmd, sc, 32);
    if (sc[0]) {
        char *u = utf8(sc);
        snprintf(buf, sizeof buf, "%s (%s)", label, u);
        free(u);
    } else {
        snprintf(buf, sizeof buf, "%s", label);
    }
    flat_tip(d, h, buf);
}

static void relocalize(Doc *d) {
    int k = 0;
    for (int i = 0; i < NTOOLS; i++) {
        if (TOOLS[i].cmd <= 0) continue;
        tooltip_text(d, d->tb[k++], T(TOOLS[i].tip), TOOLS[i].cmd);
    }
    flat_tip(d, d->files_btn[0], T("新建 Markdown 文件"));
    flat_tip(d, d->files_btn[1], T("新建文件夹"));
    flat_tip(d, d->files_btn[2], T("全部折叠"));
    find_style(d);
    update_title(d);
    update_status(d);
    InvalidateRect(d->hwnd, NULL, TRUE);
}

static void create_children(Doc *d) {
    HWND h = d->hwnd;
    d->tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, h, NULL, g_inst, NULL);
    SendMessageW(d->tip, TTM_SETMAXTIPWIDTH, 0, 400);
    for (int i = 0; i < NTOOLS; i++) {
        if (TOOLS[i].cmd <= 0) continue;
        d->tb[d->ntb++] = flat_new(d, h, TOOLS[i].cmd, TOOLS[i].glyph, TOOLS[i].icon, NULL);
    }
    sidebar_create(d);
    editor_create(d);
    find_create(d);
    d->zoombar = CreateWindowExW(0, ZOOMBAR_CLASS, L"", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, h, NULL, g_inst, d);
    flat_tip(d, d->zoombar, T("页面缩放"));
    relocalize(d);
    set_fonts(d);
}

/* positions every child for the current window size, mode and panes */
void layout(Doc *d) {
    RECT cr;
    GetClientRect(d->hwnd, &cr);
    int W = cr.right, H = cr.bottom;
    int tbh = S.toolbar ? dpi_scale(d, 44) : 0, sbh = dpi_scale(d, 24), gap = dpi_scale(d, 5);
    d->r_toolbar = (RECT){0, 0, W, tbh};
    d->r_status = (RECT){0, H - sbh, W, H};
    if (d->zoombar) {
        int zw = dpi_scale(d, 220);
        SetWindowPos(d->zoombar, NULL, W - zw - dpi_scale(d, 8), H - sbh + 1, zw, sbh - 1, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    int top = tbh, bottom = H - sbh;

    /* toolbar */
    int bs = dpi_scale(d, 30), x = dpi_scale(d, 8), y = (tbh - bs) / 2, k = 0, right_n = 0;
    for (int i = 0; i < NTOOLS; i++)
        if (TOOLS[i].cmd == -1) right_n = NTOOLS - i - 1;
    int rx = W - dpi_scale(d, 8) - right_n * (bs + dpi_scale(d, 2));
    int after_flex = 0;
    for (int i = 0; i < NTOOLS; i++) {
        if (TOOLS[i].cmd == 0) {
            x += dpi_scale(d, 10);
            continue;
        }
        if (TOOLS[i].cmd == -1) {
            after_flex = 1;
            x = rx;
            continue;
        }
        HWND b = d->tb[k++];
        int show = S.toolbar && (after_flex || x + bs <= rx - dpi_scale(d, 8));
        SetWindowPos(b, NULL, x, y, bs, bs, SWP_NOZORDER | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
        x += bs + dpi_scale(d, 2);
    }

    /* sidebar */
    int sw = d->sidebar ? dpi_scale(d, d->side_w) : 0;
    if (sw > W - dpi_scale(d, 200)) sw = W - dpi_scale(d, 200);
    if (sw < 0) sw = 0;
    d->r_side = (RECT){0, top, sw, bottom};
    int content_x = d->sidebar ? sw + gap : 0;

    /* find bar */
    int fh = find_height(d);
    d->r_find = (RECT){content_x, top, W, top + fh};
    find_layout(d, d->r_find);
    int ctop = top + fh;

    /* editor / preview */
    int e = d->mode != MODE_PREVIEW, p = d->mode != MODE_EDITOR;
    int avail = W - content_x;
    int ew = e && p ? (int)(avail * d->split) - gap / 2 : e ? avail : 0;
    if (e && p) {
        int mn = dpi_scale(d, 160);
        if (ew < mn) ew = mn;
        if (ew > avail - mn - gap) ew = avail - mn - gap;
    }
    d->r_editor = (RECT){content_x, ctop, content_x + ew, bottom};
    d->r_preview = (RECT){e ? content_x + ew + gap : content_x, ctop, W, bottom};
    if (!p) d->r_preview = (RECT){W, ctop, W, bottom};

    SetWindowPos(d->editor, NULL, d->r_editor.left, ctop, ew, bottom - ctop,
                 SWP_NOZORDER | SWP_NOACTIVATE | (e ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    if (d->wv) {
        wv_set_bounds(d->wv, d->r_preview);
        wv_show(d->wv, p);
    }

    /* sidebar parts */
    int hh = dpi_scale(d, 32);
    if (d->sidebar) {
        int sy = top;
        if (d->folder) {
            int fhh = (int)((bottom - top - gap) * d->side_split);
            if (fhh < hh * 2) fhh = hh * 2;
            if (fhh > bottom - top - gap - hh * 2) fhh = bottom - top - gap - hh * 2;
            d->r_files = (RECT){0, top, sw, top + fhh};
            int bw = dpi_scale(d, 24);
            for (int i = 0; i < 3; i++)
                SetWindowPos(d->files_btn[i], NULL, sw - dpi_scale(d, 8) - (3 - i) * (bw + dpi_scale(d, 2)), top + (hh - bw) / 2, bw, bw,
                             SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            SetWindowPos(d->tree, NULL, 0, top + hh, sw, fhh - hh, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            sy = top + fhh + gap;
        } else {
            d->r_files = (RECT){0, top, sw, top};
            for (int i = 0; i < 3; i++) ShowWindow(d->files_btn[i], SW_HIDE);
            ShowWindow(d->tree, SW_HIDE);
        }
        d->r_outline = (RECT){0, sy, sw, bottom};
        int was_shown = (GetWindowLongW(d->outline, GWL_STYLE) & WS_VISIBLE) != 0;
        SetWindowPos(d->outline, NULL, 0, sy + hh, sw, bottom - sy - hh, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        if (!was_shown) outline_anchor(d);
    } else {
        for (int i = 0; i < 3; i++) ShowWindow(d->files_btn[i], SW_HIDE);
        ShowWindow(d->tree, SW_HIDE);
        ShowWindow(d->outline, SW_HIDE);
    }
    InvalidateRect(d->hwnd, NULL, FALSE);
}

/* view mode or panes changed: keep each pane's reading position */
void apply_layout(Doc *d) {
    int e = d->mode != MODE_PREVIEW, p = d->mode != MODE_EDITOR;
    int had_e = d->shown_e, had_p = d->shown_p;
    double etop = d->pv_top;
    int ebottom = d->pv_bottom;
    if (had_e) etop = editor_top(d, 0, &ebottom);
    double ptop = had_p ? d->pv_top : etop;
    int pbottom = had_p ? d->pv_bottom : ebottom;
    if (!had_e) etop = ptop, ebottom = pbottom;
    layout(d);
    for (int i = 0; i < d->ntb; i++) {
        FlatBtn *b = flat_get(d->tb[i]);
        if (b->cmd == CMD_MODE_EDITOR) flat_set(d->tb[i], d->mode == MODE_EDITOR);
        if (b->cmd == CMD_MODE_SPLIT) flat_set(d->tb[i], d->mode == MODE_SPLIT);
        if (b->cmd == CMD_MODE_PREVIEW) flat_set(d->tb[i], d->mode == MODE_PREVIEW);
        if (b->cmd == CMD_SIDEBAR) flat_set(d->tb[i], d->sidebar);
    }
    if (e) SetFocus(d->editor);
    else if (d->wv) wv_focus(d->wv);
    if (had_e || had_p) {
        if (e) scroll_editor_to(d, etop, ebottom);
        if (p && d->loaded) preview_to(d, ptop, pbottom);
    }
    d->shown_e = e;
    d->shown_p = p;
    if (p) push_selection(d);
    if (e) follow_editor(d);
    else if (d->loaded) run_js(d, "mdReportScroll()");
}

void set_mode(Doc *d, int mode) {
    if (d->mode == mode) return;
    d->mode = mode;
    S.mode = mode;
    save_settings();
    apply_layout(d);
}

void update_title(Doc *d) {
    wchar_t name[MAX_PATH], buf[MAX_PATH * 2];
    doc_name(d, name, MAX_PATH);
    if (d->path) {
        wchar_t dir[MAX_PATH];
        wcsncpy(dir, d->path, MAX_PATH - 1);
        dir[MAX_PATH - 1] = 0;
        wchar_t *s = wcsrchr(dir, L'\\');
        if (s) *s = 0;
        swprintf(buf, MAX_PATH * 2, L"%s%s \x2014 %s \x2014 MD Editor", d->dirty ? L"\x25CF " : L"", name, dir);
    } else if (d->remote) {
        wchar_t *r = wide(d->remote);
        swprintf(buf, MAX_PATH * 2, L"%s%s \x2014 %s \x2014 MD Editor", d->dirty ? L"\x25CF " : L"", name, r);
        free(r);
    } else {
        swprintf(buf, MAX_PATH * 2, L"%s%s \x2014 MD Editor", d->dirty ? L"\x25CF " : L"", name);
    }
    SetWindowTextW(d->hwnd, buf);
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

void update_status(Doc *d) {
    int a, b, len;
    get_sel(d, &a, &b);
    const wchar_t *t = doc_text(d, &len);
    long line = 1, col = 1;
    for (int i = 0; i < a && i < len; i++) {
        if (t[i] == '\n') line++, col = 1;
        else col++;
    }
    char w[32], ch[32], buf[512];
    fmt_num(w, sizeof w, d->words);
    fmt_num(ch, sizeof ch, d->chars);
    int o = snprintf(buf, sizeof buf, T("第 %ld 行，第 %ld 列      字数 %s      字符 %s      共 %ld 行"), line, col, w, ch, d->lines);
    if (b > a) snprintf(buf + o, sizeof buf - (size_t)o, T("      已选 %lu 个字符"), (unsigned long)(b - a));
    MultiByteToWideChar(CP_UTF8, 0, buf, -1, d->status_text, 512);
    RECT r = d->r_status;
    InvalidateRect(d->hwnd, &r, FALSE);
}

void update_toolbar_state(Doc *d) {
    for (int i = 0; i < d->ntb; i++) {
        FlatBtn *b = flat_get(d->tb[i]);
        int k = b->cmd == CMD_BOLD ? HL_STRONG : b->cmd == CMD_ITALIC ? HL_EMPH : b->cmd == CMD_STRIKE ? HL_STRIKE : b->cmd == CMD_CODE ? HL_CODE : -1;
        if (k >= 0) flat_set(d->tb[i], format_state(d, k));
    }
}

static void paint(Doc *d, HDC dc) {
    RECT cr;
    GetClientRect(d->hwnd, &cr);
    FillRect(dc, &cr, g_br_bg);
    HPEN pen = CreatePen(PS_SOLID, 1, P.border), op = SelectObject(dc, pen);
    SetBkMode(dc, TRANSPARENT);
    if (S.toolbar) {
        FillRect(dc, &d->r_toolbar, g_br_bar);
        MoveToEx(dc, 0, d->r_toolbar.bottom - 1, NULL);
        LineTo(dc, cr.right, d->r_toolbar.bottom - 1);
    }
    /* status bar */
    FillRect(dc, &d->r_status, g_br_bar);
    MoveToEx(dc, 0, d->r_status.top, NULL);
    LineTo(dc, cr.right, d->r_status.top);
    HFONT of = SelectObject(dc, d->f_small);
    SetTextColor(dc, P.muted);
    RECT sr = d->r_status;
    sr.left += dpi_scale(d, 12);
    if (d->zoombar) sr.right -= dpi_scale(d, 236);
    DrawTextW(dc, d->status_text, -1, &sr, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    if (d->downloading) {
        wchar_t *dl = wide(T("正在下载…"));
        DrawTextW(dc, dl, -1, &sr, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
        free(dl);
    }
    /* sidebar */
    if (d->sidebar) {
        FillRect(dc, &d->r_side, g_br_side);
        int gap = dpi_scale(d, 5), hh = dpi_scale(d, 32);
        RECT gr = {d->r_side.right, d->r_side.top, d->r_side.right + gap, d->r_side.bottom};
        FillRect(dc, &gr, g_br_bg);
        MoveToEx(dc, d->r_side.right, d->r_side.top, NULL);
        LineTo(dc, d->r_side.right, d->r_side.bottom);
        SelectObject(dc, d->f_ui_bold);
        SetTextColor(dc, P.muted);
        if (d->folder) {
            RECT tr = {dpi_scale(d, 14), d->r_files.top, d->r_files.right - dpi_scale(d, 90), d->r_files.top + hh};
            const wchar_t *fname = base_name(d->folder);
            wchar_t up[MAX_PATH];
            wcsncpy(up, fname[0] ? fname : d->folder, MAX_PATH - 1);
            up[MAX_PATH - 1] = 0;
            CharUpperW(up);
            DrawTextW(dc, up, -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
            RECT g2 = {0, d->r_files.bottom, d->r_side.right, d->r_files.bottom + gap};
            FillRect(dc, &g2, g_br_side);
            MoveToEx(dc, 0, d->r_files.bottom + gap / 2, NULL);
            LineTo(dc, d->r_side.right, d->r_files.bottom + gap / 2);
        }
        RECT tr = {dpi_scale(d, 14), d->r_outline.top, d->r_outline.right - dpi_scale(d, 8), d->r_outline.top + hh};
        wchar_t *ol = wide(T("大纲"));
        CharUpperW(ol);
        DrawTextW(dc, ol, -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        free(ol);
    }
    /* editor | preview divider */
    if (d->mode == MODE_SPLIT) {
        int gap = dpi_scale(d, 5);
        RECT gr = {d->r_editor.right, d->r_editor.top, d->r_editor.right + gap, d->r_editor.bottom};
        FillRect(dc, &gr, g_br_bg);
        MoveToEx(dc, d->r_editor.right + gap / 2, d->r_editor.top, NULL);
        LineTo(dc, d->r_editor.right + gap / 2, d->r_editor.bottom);
    }
    /* find bar */
    if (d->find_shown) {
        FillRect(dc, &d->r_find, g_br_bar);
        MoveToEx(dc, d->r_find.left, d->r_find.bottom - 1, NULL);
        LineTo(dc, d->r_find.right, d->r_find.bottom - 1);
        HWND fields[2] = {d->find_edit, d->find_replace ? d->repl_edit : NULL};
        for (int i = 0; i < 2; i++) {
            if (!fields[i]) continue;
            RECT fr;
            GetWindowRect(fields[i], &fr);
            MapWindowPoints(NULL, d->hwnd, (POINT *)&fr, 2);
            InflateRect(&fr, dpi_scale(d, 6), dpi_scale(d, 4));
            HBRUSH fb = CreateSolidBrush(P.field_bg);
            HPEN fp = CreatePen(PS_SOLID, 1, (i == 0 && d->find_bad) ? P.red : P.border);
            HGDIOBJ ob = SelectObject(dc, fb), opn = SelectObject(dc, fp);
            RoundRect(dc, fr.left, fr.top, fr.right, fr.bottom, dpi_scale(d, 6), dpi_scale(d, 6));
            SelectObject(dc, ob);
            SelectObject(dc, opn);
            DeleteObject(fb);
            DeleteObject(fp);
        }
    }
    SelectObject(dc, of);
    SelectObject(dc, op);
    DeleteObject(pen);
}

static int hit_splitter(Doc *d, POINT pt) {
    int g = dpi_scale(d, 5);
    if (d->sidebar && pt.x >= d->r_side.right - 1 && pt.x < d->r_side.right + g && pt.y >= d->r_side.top && pt.y < d->r_side.bottom) return 1;
    if (d->mode == MODE_SPLIT && pt.x >= d->r_editor.right && pt.x < d->r_editor.right + g && pt.y >= d->r_editor.top) return 2;
    if (d->sidebar && d->folder && pt.x < d->r_side.right && pt.y >= d->r_files.bottom && pt.y < d->r_files.bottom + g) return 3;
    return 0;
}

static void drag_to(Doc *d, POINT pt) {
    if (d->drag == 1) {
        int w = MulDiv(pt.x, 96, d->dpi);
        if (w < 140) w = 140;
        if (w > 600) w = 600;
        d->side_w = S.side_w = w;
    } else if (d->drag == 2) {
        int x0 = d->sidebar ? d->r_side.right + dpi_scale(d, 5) : 0;
        RECT cr;
        GetClientRect(d->hwnd, &cr);
        double s = (double)(pt.x - x0) / (double)(cr.right - x0);
        d->split = s < 0.15 ? 0.15 : s > 0.85 ? 0.85 : s;
    } else if (d->drag == 3) {
        double s = (double)(pt.y - d->r_side.top) / (double)(d->r_side.bottom - d->r_side.top);
        d->side_split = s < 0.15 ? 0.15 : s > 0.85 ? 0.85 : s;
    }
    layout(d);
    UpdateWindow(d->hwnd);
}

/* ---- the editor's context menu ---- */
void editor_context_menu(Doc *d, int x, int y) {
    HMENU m = CreatePopupMenu();
    item(m, CMD_UNDO, T("撤销"));
    item(m, CMD_REDO, T("重做"));
    sep(m);
    item(m, CMD_CUT, T("剪切"));
    item(m, CMD_COPY, T("拷贝"));
    item(m, CMD_PASTE, T("粘贴"));
    item(m, CMD_SELECT_ALL, T("全选"));
    sep(m);
    item(m, CMD_BOLD, T("粗体"));
    item(m, CMD_ITALIC, T("斜体"));
    item(m, CMD_LINK, T("链接"));
    init_menu(d, m);
    int a, b;
    get_sel(d, &a, &b);
    enable(m, CMD_CUT, b > a);
    enable(m, CMD_COPY, b > a);
    if (x == -1 && y == -1) {
        POINT pt;
        GetCaretPos(&pt);
        ClientToScreen(d->editor, &pt);
        x = pt.x, y = pt.y;
    }
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, x, y, 0, d->hwnd, NULL);
    DestroyMenu(m);
    if (cmd) command(d, cmd);
}

static void heading_menu(Doc *d, HWND btn) {
    HMENU m = CreatePopupMenu();
    item(m, CMD_H0, T("正文"));
    for (int i = 1; i <= 6; i++) {
        char t[32];
        snprintf(t, sizeof t, T("标题 %d"), i);
        item(m, CMD_H0 + i, t);
    }
    RECT r;
    GetWindowRect(btn, &r);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN, r.left, r.bottom, 0, d->hwnd, NULL);
    DestroyMenu(m);
    if (cmd) command(d, cmd);
}

static void toggle_fullscreen(Doc *d) {
    static WINDOWPLACEMENT wp = {sizeof wp};
    LONG style = GetWindowLongW(d->hwnd, GWL_STYLE);
    if (style & WS_OVERLAPPEDWINDOW) {
        MONITORINFO mi = {sizeof mi};
        if (GetWindowPlacement(d->hwnd, &wp) && GetMonitorInfoW(MonitorFromWindow(d->hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            SetWindowLongW(d->hwnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
            SetWindowPos(d->hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                         mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        }
    } else {
        SetWindowLongW(d->hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(d->hwnd, &wp);
        SetWindowPos(d->hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
}

static void apply_text_settings(void) {
    save_settings();
    for (Doc *d = g_docs; d; d = d->next) {
        editor_style(d);
        if (d->loaded) {
            Buf css;
            buf_init(&css);
            buf_puts(&css, "mdSetFonts(");
            Buf s;
            buf_init(&s);
            style_css(&s, 0);
            js_str(&css, buf_cstr(&s));
            buf_puts(&css, ")");
            run_js(d, buf_cstr(&css));
            buf_free(&css);
            buf_free(&s);
        }
    }
}

static void set_dialog_text(HWND dialog, int id, const char *label) {
    wchar_t *text = wide(label);
    SetWindowTextW(id ? GetDlgItem(dialog, id) : dialog, text);
    free(text);
}

static void refresh_text_colors(HWND dialog) {
    int dark = IsDlgButtonChecked(dialog, IDC_COLOR_DARK) == BST_CHECKED;
    for (int part = 0; part < TEXT_PARTS; part++) {
        COLORREF color = S.text_colors[dark][part];
        char hex[8];
        snprintf(hex, sizeof hex, "#%02x%02x%02x",
                 (unsigned)GetRValue(color), (unsigned)GetGValue(color), (unsigned)GetBValue(color));
        set_dialog_text(dialog, IDC_COLOR_PICK + part, color == CLR_INVALID ? T("默认") : hex);
        EnableWindow(GetDlgItem(dialog, IDC_COLOR_RESET + part), color != CLR_INVALID);
    }
}

static INT_PTR CALLBACK text_colors_proc(HWND dialog, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
        static const char *const parts[TEXT_PARTS] = {N_("编辑器"), N_("预览正文"), N_("标题"), N_("代码块")};
        set_dialog_text(dialog, 0, T("文字颜色"));
        set_dialog_text(dialog, IDC_COLOR_LIGHT, T("浅色"));
        set_dialog_text(dialog, IDC_COLOR_DARK, T("深色"));
        set_dialog_text(dialog, IDOK, T("完成"));
        for (int part = 0; part < TEXT_PARTS; part++) {
            set_dialog_text(dialog, IDC_COLOR_LABEL + part, T(parts[part]));
            set_dialog_text(dialog, IDC_COLOR_RESET + part, T("使用默认颜色"));
        }
        CheckRadioButton(dialog, IDC_COLOR_LIGHT, IDC_COLOR_DARK, S.dark ? IDC_COLOR_DARK : IDC_COLOR_LIGHT);
        refresh_text_colors(dialog);
        return TRUE;
    }
    if (msg != WM_COMMAND) return FALSE;
    int id = LOWORD(wp);
    if (id == IDOK || id == IDCANCEL) {
        EndDialog(dialog, id);
        return TRUE;
    }
    if (id == IDC_COLOR_LIGHT || id == IDC_COLOR_DARK) {
        refresh_text_colors(dialog);
        return TRUE;
    }
    int dark = IsDlgButtonChecked(dialog, IDC_COLOR_DARK) == BST_CHECKED;
    if (id >= IDC_COLOR_PICK && id < IDC_COLOR_PICK + TEXT_PARTS) {
        static COLORREF custom_colors[16];
        int part = id - IDC_COLOR_PICK;
        COLORREF color = S.text_colors[dark][part];
        CHOOSECOLORW picker = {sizeof picker};
        picker.hwndOwner = dialog;
        picker.rgbResult = color == CLR_INVALID ? default_text_colors[dark][part] : color;
        picker.lpCustColors = custom_colors;
        picker.Flags = CC_RGBINIT | CC_FULLOPEN | CC_ANYCOLOR;
        if (!ChooseColorW(&picker)) return TRUE;
        S.text_colors[dark][part] = picker.rgbResult;
    } else if (id >= IDC_COLOR_RESET && id < IDC_COLOR_RESET + TEXT_PARTS) {
        S.text_colors[dark][id - IDC_COLOR_RESET] = CLR_INVALID;
    } else {
        return FALSE;
    }
    build_text_palette();
    apply_text_settings();
    refresh_text_colors(dialog);
    return TRUE;
}

static void set_language(int pref) {
    S.lang_pref = pref;
    save_settings();
    if (pref >= 0) i18n_set(pref);
    else {
        wchar_t name[LOCALE_NAME_MAX_LENGTH];
        ULONG n = 0, len = 0;
        char code[64] = "en";
        if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &n, NULL, &len) && len) {
            wchar_t *buf = malloc(sizeof *buf * len);
            if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &n, buf, &len)) WideCharToMultiByte(CP_UTF8, 0, buf, -1, code, 64, NULL, NULL);
            free(buf);
        } else if (GetUserDefaultLocaleName(name, LOCALE_NAME_MAX_LENGTH)) {
            WideCharToMultiByte(CP_UTF8, 0, name, -1, code, 64, NULL, NULL);
        }
        i18n_set(i18n_lang_for_code(code));
    }
}

static void about(Doc *d) {
    char info[512];
    snprintf(info, sizeof info, "MD Editor 1.0 (Windows, %s)\n\nMarkdown \xC2\xB7 GFM \xC2\xB7 LaTeX \xE2\x86\x92 MathML\nWebView2 + RichEdit, C99",
             sizeof(void *) == 8 ? "x64" : "x86");
    alert(d ? d->hwnd : NULL, T("关于 MD Editor"), info, T("好"), NULL, NULL);
}

static void edit_message(Doc *d, UINT msg) {
    HWND f = GetFocus();
    wchar_t cls[32] = L"";
    if (f) GetClassNameW(f, cls, 32);
    if (f == d->editor || !_wcsicmp(cls, L"Edit")) {
        if (f == d->editor && msg == WM_PASTE) {
            SendMessageW(f, WM_PASTE, 0, 0);
            return;
        }
        if (msg == EM_SETSEL) SendMessageW(f, EM_SETSEL, 0, -1);
        else SendMessageW(f, msg, 0, 0);
        return;
    }
    if (d->mode != MODE_EDITOR && d->loaded && (msg == WM_COPY || msg == EM_SETSEL)) {
        run_js(d, msg == WM_COPY ? "document.execCommand('copy')" : "document.execCommand('selectAll')");
        return;
    }
    if (d->mode != MODE_PREVIEW) SendMessageW(d->editor, msg == EM_SETSEL ? EM_SETSEL : msg, 0, msg == EM_SETSEL ? -1 : 0);
}

int command(Doc *d, int cmd) {
    if (!d) {
        if (cmd == CMD_NEW || cmd == CMD_OPEN || cmd == CMD_OPEN_FOLDER) d = doc_new();
        else return 0;
    }
    switch (cmd) {
    case CMD_NEW: {
        Doc *n = doc_new();
        (void)n;
        break;
    }
    case CMD_OPEN:
    case CMD_OPEN_FOLDER:
    case CMD_OPEN_URL:
    case CMD_SAVE:
    case CMD_SAVE_AS:
    case CMD_REVERT:
    case CMD_EXPORT_HTML:
    case CMD_EXPORT_PDF:
    case CMD_PRINT:
    case CMD_IMAGE:
    case CMD_SAMPLE:
        files_command(d, cmd);
        break;
    case CMD_CLOSE:
        PostMessageW(d->hwnd, WM_CLOSE, 0, 0);
        break;
    case CMD_EXIT: {
        for (Doc *x = g_docs; x; x = x->next)
            if (!confirm_close(x)) return 1;
        while (g_docs) {
            g_docs->dirty = 0;
            DestroyWindow(g_docs->hwnd);
        }
        break;
    }
    case CMD_CLEAR_RECENT:
        for (int i = 0; i < g_nrecent; i++) free(g_recent[i].path);
        g_nrecent = 0;
        save_settings();
        rebuild_menus();
        break;
    case CMD_UNDO:
        if (GetFocus() == d->editor || d->mode != MODE_PREVIEW) SendMessageW(d->editor, EM_UNDO, 0, 0);
        else edit_message(d, WM_UNDO);
        break;
    case CMD_REDO:
        SendMessageW(d->editor, EM_REDO, 0, 0);
        break;
    case CMD_CUT: edit_message(d, WM_CUT); break;
    case CMD_COPY: edit_message(d, WM_COPY); break;
    case CMD_PASTE: edit_message(d, WM_PASTE); break;
    case CMD_DELETE: edit_message(d, WM_CLEAR); break;
    case CMD_SELECT_ALL: edit_message(d, EM_SETSEL); break;
    case CMD_FIND:
    case CMD_FIND_REPLACE:
    case CMD_FIND_NEXT:
    case CMD_FIND_PREV:
    case CMD_REPLACE:
    case CMD_REPLACE_ALL:
    case CMD_FIND_SEL:
    case CMD_FIND_CLOSE:
    case CMD_FIND_OPT_CASE:
    case CMD_FIND_OPT_WORD:
    case CMD_FIND_OPT_REGEX:
        find_command(d, cmd);
        break;
    case CMD_HEADING_MENU: {
        for (int i = 0; i < d->ntb; i++)
            if (flat_get(d->tb[i])->cmd == CMD_HEADING_MENU) heading_menu(d, d->tb[i]);
        break;
    }
    case CMD_BOLD: case CMD_ITALIC: case CMD_STRIKE: case CMD_MARK: case CMD_CODE: case CMD_LINK:
    case CMD_H0: case CMD_H1: case CMD_H2: case CMD_H3: case CMD_H4: case CMD_H5: case CMD_H6:
    case CMD_QUOTE: case CMD_UL: case CMD_OL: case CMD_TASK: case CMD_CODEBLOCK: case CMD_TABLE: case CMD_HR: case CMD_TOC:
    case CMD_INDENT: case CMD_OUTDENT:
        format_command(d, cmd);
        break;
    case CMD_MODE_EDITOR: set_mode(d, MODE_EDITOR); break;
    case CMD_MODE_SPLIT: set_mode(d, MODE_SPLIT); break;
    case CMD_MODE_PREVIEW: set_mode(d, MODE_PREVIEW); break;
    case CMD_SIDEBAR:
        d->sidebar = !d->sidebar;
        S.sidebar = d->sidebar;
        save_settings();
        apply_layout(d);
        break;
    case CMD_SYNC:
        S.sync = !S.sync;
        save_settings();
        if (S.sync && d->mode == MODE_SPLIT) sync_preview(d);
        break;
    case CMD_ZOOM_IN:
    case CMD_ZOOM_OUT: {
        int k = cmd == CMD_ZOOM_IN ? 1 : -1;
        if (S.editor_size + k < 8 || S.editor_size + k > 48) break;
        S.editor_size += k, S.body_size += k, S.code_size += k;
        apply_text_settings();
        break;
    }
    case CMD_PAGE_ZOOM_IN: page_zoom_step(1); break;
    case CMD_PAGE_ZOOM_OUT: page_zoom_step(-1); break;
    case CMD_PAGE_ZOOM_RESET: page_zoom_step(0); break;
    case CMD_TEXT_COLORS:
        DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_TEXT_COLORS), d->hwnd, text_colors_proc, 0);
        break;
    case CMD_ZOOM_RESET:
        S.editor_size = 14, S.body_size = 16, S.code_size = 14;
        apply_text_settings();
        break;
    case CMD_TOOLBAR:
        S.toolbar = !S.toolbar;
        save_settings();
        for (Doc *x = g_docs; x; x = x->next) layout(x);
        break;
    case CMD_FULLSCREEN:
        toggle_fullscreen(d);
        break;
    case CMD_THEME_SYSTEM:
    case CMD_THEME_LIGHT:
    case CMD_THEME_DARK:
        S.theme = cmd - CMD_THEME_SYSTEM;
        save_settings();
        apply_theme_all();
        break;
    case CMD_ABOUT:
        about(d);
        break;
    case CMD_FILES_NEW_FILE:
    case CMD_FILES_NEW_FOLDER:
    case CMD_FILES_COLLAPSE:
    case CMD_FILES_RENAME:
    case CMD_FILES_REVEAL:
    case CMD_FILES_TRASH:
        files_command(d, cmd);
        break;
    default:
        if (cmd == CMD_LANG_SYSTEM || (cmd >= CMD_LANG_0 && cmd < CMD_LANG_0 + LANG_COUNT)) {
            set_language(cmd == CMD_LANG_SYSTEM ? -1 : cmd - CMD_LANG_0);
            rebuild_menus();
            for (Doc *x = g_docs; x; x = x->next) relocalize(x);
            break;
        }
        if (cmd >= CMD_RECENT_0 && cmd < CMD_RECENT_0 + g_nrecent) {
            Recent r = g_recent[cmd - CMD_RECENT_0];
            wchar_t *p = wdup(r.path);
            if (r.folder) open_folder(d, p);
            else open_path(d, p);
            free(p);
            break;
        }
        return 0;
    }
    return 1;
}

/* ---- keyboard ---- */

/* WebView2 hands us keys pressed in the preview */
int handle_key(Doc *d, UINT vk, int down) {
    if (!down) return 0;
    int mods = key_mods();
    if (vk == VK_ESCAPE && !mods && d->find_shown) {
        hide_find(d);
        return 1;
    }
    int cmd = shortcut_for(vk, mods);
    if (!cmd) return 0;
    command(d, cmd);
    return 1;
}

static int translate_key(MSG *m) {
    if (m->message != WM_KEYDOWN && m->message != WM_SYSKEYDOWN) return 0;
    Doc *d = doc_from_hwnd(m->hwnd);
    if (!d || GetAncestor(m->hwnd, GA_ROOT) != d->hwnd) return 0;
    int mods = key_mods();
    UINT vk = (UINT)m->wParam;
    if (!mods && vk != VK_F1 && vk != VK_F3 && vk != VK_F11) return 0;
    if (mods == MS && vk != VK_F3) return 0;
    int cmd = shortcut_for(vk, mods);
    if (!cmd) return 0;
    command(d, cmd);
    return 1;
}

/* ------------------------------------------------------------------ */
/* window procedure                                                    */
/* ------------------------------------------------------------------ */

LRESULT editor_notify(Doc *d, NMHDR *nm);
void editor_command(Doc *d, int code);
void outline_draw(Doc *d, DRAWITEMSTRUCT *di);
void outline_click(Doc *d);
void download_message(LPARAM lp);
void folder_changed(Doc *d);

static LRESULT CALLBACK win_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    Doc *d = (Doc *)GetWindowLongPtrW(h, GWLP_USERDATA);
    LRESULT res;
    if (d && dark_menubar(h, msg, wp, lp, &res)) return res;
    switch (msg) {
    case WM_NCCREATE: {
        d = ((CREATESTRUCTW *)lp)->lpCreateParams;
        d->hwnd = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)d);
        d->dpi = (int)GetDpiForWindow(h);
        break;
    }
    case WM_CREATE:
        make_fonts(d);
        create_children(d);
        DragAcceptFiles(h, TRUE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT cr;
        GetClientRect(h, &cr);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, cr.right, cr.bottom), ob = SelectObject(mem, bmp);
        paint(d, mem);
        BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left, ps.rcPaint.bottom - ps.rcPaint.top, mem,
               ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
        SelectObject(mem, ob);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_SIZE:
        if (d) {
            double top = 0;
            int bottom = 0;
            int keep = d->mode != MODE_PREVIEW && d->text_valid >= 0;
            if (keep) top = editor_top(d, 0, &bottom);
            layout(d);
            if (keep && d->len > 0) scroll_editor_to(d, top, bottom);
        }
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)lp;
        mm->ptMinTrackSize.x = MulDiv(560, d ? d->dpi : 96, 96);
        mm->ptMinTrackSize.y = MulDiv(360, d ? d->dpi : 96, 96);
        return 0;
    }
    case WM_DPICHANGED: {
        d->dpi = HIWORD(wp);
        make_fonts(d);
        set_fonts(d);
        RECT *r = (RECT *)lp;
        SetWindowPos(h, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        editor_style(d);
        sidebar_style(d);
        find_style(d);
        layout(d);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && (HWND)wp == h) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(h, &pt);
            int s = d->drag ? d->drag : hit_splitter(d, pt);
            if (s) {
                SetCursor(LoadCursorW(NULL, s == 3 ? IDC_SIZENS : IDC_SIZEWE));
                return TRUE;
            }
        }
        break;
    case WM_LBUTTONDOWN: {
        POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        d->drag = hit_splitter(d, pt);
        if (d->drag) SetCapture(h);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (d->drag) {
            POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            drag_to(d, pt);
        }
        return 0;
    case WM_LBUTTONUP:
        if (d->drag) {
            d->drag = 0;
            ReleaseCapture();
            save_settings();
            if (d->mode == MODE_SPLIT && S.sync) sync_preview(d);
        }
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(wp), code = HIWORD(wp);
        if ((HWND)lp == d->editor) {
            editor_command(d, code);
            return 0;
        }
        if ((HWND)lp == d->outline) {
            if (code == LBN_SELCHANGE) outline_click(d);
            return 0;
        }
        if ((HWND)lp && ((HWND)lp == d->find_edit || (HWND)lp == d->repl_edit)) {
            if (code == EN_CHANGE && (HWND)lp == d->find_edit) find_text_changed(d);
            return 0;
        }
        if (id == CMD_HEADING_MENU) {
            heading_menu(d, (HWND)lp ? (HWND)lp : d->hwnd);
            return 0;
        }
        command(d, id);
        return 0;
    }
    case WM_NOTIFY: {
        NMHDR *nm = (NMHDR *)lp;
        if (nm->hwndFrom == d->editor) return editor_notify(d, nm);
        if (nm->hwndFrom == d->tree) return sidebar_notify(d, nm);
        break;
    }
    case WM_DRAWITEM: {
        DRAWITEMSTRUCT *di = (DRAWITEMSTRUCT *)lp;
        if (di->hwndItem == d->outline) {
            outline_draw(d, di);
            return TRUE;
        }
        break;
    }
    case WM_MEASUREITEM: {
        MEASUREITEMSTRUCT *mi = (MEASUREITEMSTRUCT *)lp;
        mi->itemHeight = (UINT)MulDiv(26, d ? d->dpi : 96, 96);
        return TRUE;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
        SetTextColor((HDC)wp, (HWND)lp == d->find_count && d->find_bad ? P.red : (HWND)lp == d->find_count ? P.muted : P.fg);
        SetBkColor((HDC)wp, msg == WM_CTLCOLOREDIT ? P.field_bg : P.bar_bg);
        return (LRESULT)(msg == WM_CTLCOLOREDIT ? g_br_field : g_br_bar);
    case WM_CTLCOLORLISTBOX:
        SetBkColor((HDC)wp, P.side_bg);
        return (LRESULT)g_br_side;
    case WM_INITMENUPOPUP:
        init_menu(d, (HMENU)wp);
        return 0;
    case WM_TIMER:
        if (wp == TIMER_RENDER) {
            KillTimer(h, TIMER_RENDER);
            if (d->composing) {
                SetTimer(h, TIMER_RENDER, 300, NULL);
                return 0;
            }
            if (d->len >= 300000) highlight(d, 0);
            render_doc(d);
        } else if (wp == TIMER_FIND_PAINT) {
            find_repaint(d);
        } else if (wp == TIMER_SELSYNC) {
            KillTimer(h, TIMER_SELSYNC);
            if (d->mode == MODE_SPLIT) push_selection(d);
        } else if (wp == TIMER_RESCAN) {
            KillTimer(h, TIMER_RESCAN);
            rescan_folder(d);
        }
        return 0;
    case WM_DROPFILES: {
        HDROP drop = (HDROP)wp;
        UINT n = DragQueryFileW(drop, 0xFFFFFFFF, NULL, 0);
        for (UINT i = 0; i < n; i++) {
            wchar_t p[MAX_PATH * 2];
            DragQueryFileW(drop, i, p, MAX_PATH * 2);
            DWORD attr = GetFileAttributesW(p);
            if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) open_folder(d, p);
            else open_path(d, p);
        }
        DragFinish(drop);
        return 0;
    }
    case WM_APP_FSCHANGED:
        SetTimer(h, TIMER_RESCAN, 300, NULL);
        return 0;
    case WM_APP_DOWNLOADED:
        download_message(lp);
        return 0;
    case WM_SETTINGCHANGE:
        if (lp && !wcscmp((const wchar_t *)lp, L"ImmersiveColorSet") && S.theme == THEME_SYSTEM) apply_theme_all();
        break;
    case WM_ACTIVATE:
        if (!d) break;
        if (LOWORD(wp) == WA_INACTIVE) {
            HWND f = GetFocus();
            d->last_focus = f && IsChild(h, f) ? f : NULL;
        } else {
            /* give the focus back to the pane that had it */
            if (d->last_focus && IsWindowVisible(d->last_focus)) SetFocus(d->last_focus);
            else if (d->mode != MODE_PREVIEW) SetFocus(d->editor);
            else if (d->wv) wv_focus(d->wv);
            return 0;
        }
        break;
    case WM_CLOSE:
        if (!confirm_close(d)) return 0;
        DestroyWindow(h);
        return 0;
    case WM_DESTROY: {
        doc_close(d);
        if (!g_docs) PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static void wv_ready(void *ctx) {
    Doc *d = ctx;
    wv_set_bounds(d->wv, d->r_preview);
    wv_show(d->wv, d->mode != MODE_EDITOR);
    load_preview_shell(d);
}

static void wv_message(void *ctx, const char *json) { preview_message((Doc *)ctx, json); }

static void wv_loaded(void *ctx, int ok) {
    Doc *d = ctx;
    if (!ok) return;
    d->loaded = 1;
    push_preview(d);
    if (d->has_goto) {
        d->has_goto = 0;
        preview_to(d, d->goto_line, 0);
    } else if (d->mode == MODE_PREVIEW) {
        preview_to(d, d->pv_top, d->pv_bottom);
    }
    if (d->mode != MODE_EDITOR) push_selection(d);
}

static void wv_nav(void *ctx, const char *url) { open_link((Doc *)ctx, url); }

/* ---- page zoom: the editor (RichEdit zoom) and the preview (WebView2 zoom) together ---- */

void apply_page_zoom(Doc *d) {
    int z = S.page_zoom;
    /* EM_SETZOOM (0, 0) turns zooming off; otherwise numerator / denominator */
    SendMessageW(d->editor, EM_SETZOOM, z == 100 ? 0 : (WPARAM)z, z == 100 ? 0 : 100);
    if (d->wv) wv_zoom(d->wv, z / 100.0);
    InvalidateRect(d->hwnd, &d->r_status, FALSE);
    if (d->zoombar) InvalidateRect(d->zoombar, NULL, FALSE);
}

void set_page_zoom(int z, int save) {
    z = page_zoom_clamp(z);
    S.page_zoom = z;
    if (save) save_settings();
    for (Doc *x = g_docs; x; x = x->next) {
        int bottom;
        double top = x->mode != MODE_PREVIEW ? editor_top(x, 0, &bottom) : 0;
        x->from_preview = 1;
        apply_page_zoom(x);
        x->from_preview = 0;
        if (x->mode != MODE_PREVIEW) scroll_editor_to(x, top, bottom); /* keep the reading position */
        if (x->loaded) {
            run_js(x, "mdInvalidateLayout()");
            if (x->mode != MODE_EDITOR) preview_to(x, x->pv_top, x->pv_bottom);
        }
    }
}

void page_zoom_step(int dir) {
    set_page_zoom(page_zoom_next(S.page_zoom, dir), 1);
}

/* ---- the zoom slider (like Word's): [-] ----|---- [+] 100%
   The middle of the track is 100 %; the left half covers 25-100 %, the right
   half 100-500 %. The buttons step by 10 %; the percentage opens presets. */

typedef struct {
    Doc *d;
    int hover;    /* 1 minus, 2 track, 3 plus, 4 label, 0 none */
    int dragging;
} ZoomBar;

enum { ZB_MINUS = 1, ZB_TRACK, ZB_PLUS, ZB_LABEL };

/* the parts' rectangles: minus, track, plus, label */
static void zb_parts(Doc *d, HWND h, RECT *m, RECT *t, RECT *p, RECT *l) {
    RECT r;
    GetClientRect(h, &r);
    int b = dpi_scale(d, 22), lw = dpi_scale(d, 48), g = dpi_scale(d, 4);
    *l = (RECT){r.right - lw, r.top, r.right, r.bottom};
    *p = (RECT){l->left - g - b, r.top, l->left - g, r.bottom};
    *m = (RECT){r.left, r.top, r.left + b, r.bottom};
    *t = (RECT){m->right + g, r.top, p->left - g, r.bottom};
}

static int zb_hit(Doc *d, HWND h, POINT pt) {
    RECT m, t, p, l;
    zb_parts(d, h, &m, &t, &p, &l);
    if (PtInRect(&m, pt)) return ZB_MINUS;
    if (PtInRect(&p, pt)) return ZB_PLUS;
    if (PtInRect(&l, pt)) return ZB_LABEL;
    if (PtInRect(&t, pt)) return ZB_TRACK;
    return 0;
}

static void zb_drag(Doc *d, HWND h, int x) {
    RECT m, t, p, l;
    zb_parts(d, h, &m, &t, &p, &l);
    int pad = dpi_scale(d, 5);
    int z = page_zoom_from_slider((double)(x - t.left - pad) / (double)(t.right - t.left - 2 * pad));
    if (z != S.page_zoom) set_page_zoom(z, 0);
}

static void zb_presets(Doc *d, HWND h) {
    HMENU m = CreatePopupMenu();
    for (int i = page_zoom_level_count - 1; i >= 0; i--) {
        int z = page_zoom_levels[i];
        wchar_t t[16];
        swprintf(t, 16, L"%d%%", z);
        AppendMenuW(m, MF_STRING | (z == S.page_zoom ? MF_CHECKED : 0), (UINT_PTR)z, t);
    }
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    wchar_t *c = wide(T("自定义…"));
    AppendMenuW(m, MF_STRING, 1, c);
    free(c);
    RECT r;
    GetWindowRect(h, &r);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_BOTTOMALIGN, r.right, r.top, 0, d->hwnd, NULL);
    DestroyMenu(m);
    if (cmd == 1) {
        wchar_t cur[16];
        swprintf(cur, 16, L"%d", S.page_zoom);
        wchar_t *vals[1] = {wdup(cur)};
        if (prompt(d->hwnd, T("页面缩放"), T("输入 25 到 500 之间的百分比。"), 1, NULL, vals, T("好"), 1)) {
            wchar_t *end;
            long z = wcstol(vals[0], &end, 10);
            if (!*end && z >= PAGE_ZOOM_MIN && z <= PAGE_ZOOM_MAX) set_page_zoom((int)z, 1);
        }
        free(vals[0]);
    } else if (cmd > 1) {
        set_page_zoom(cmd, 1);
    }
}

static LRESULT CALLBACK zoombar_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    ZoomBar *zb = (ZoomBar *)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
    case WM_NCCREATE: {
        ZoomBar *n = calloc(1, sizeof *n);
        n->d = ((CREATESTRUCTW *)lp)->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)n);
        break;
    }
    case WM_NCDESTROY:
        free(zb);
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        Doc *d = zb->d;
        PAINTSTRUCT ps;
        HDC wdc = BeginPaint(h, &ps);
        RECT cr;
        GetClientRect(h, &cr);
        HDC dc = CreateCompatibleDC(wdc);
        HBITMAP bmp = CreateCompatibleBitmap(wdc, cr.right, cr.bottom), ob = SelectObject(dc, bmp);
        FillRect(dc, &cr, g_br_bar);
        RECT m, t, p, l;
        zb_parts(d, h, &m, &t, &p, &l);
        /* hover backgrounds */
        RECT *hr = zb->hover == ZB_MINUS ? &m : zb->hover == ZB_PLUS ? &p : zb->hover == ZB_LABEL ? &l : NULL;
        if (hr) {
            HBRUSH hb = CreateSolidBrush(P.hover);
            RECT rr = *hr;
            InflateRect(&rr, 0, -dpi_scale(d, 2));
            FillRect(dc, &rr, hb);
            DeleteObject(hb);
        }
        int s = (d->dpi + 48) / 96, cy = (cr.top + cr.bottom) / 2;
        HPEN pen = CreatePen(PS_SOLID, s, P.muted), op = SelectObject(dc, pen);
        /* minus and plus */
        int cx = (m.left + m.right) / 2, a = dpi_scale(d, 5);
        MoveToEx(dc, cx - a, cy, NULL);
        LineTo(dc, cx + a + 1, cy);
        cx = (p.left + p.right) / 2;
        MoveToEx(dc, cx - a, cy, NULL);
        LineTo(dc, cx + a + 1, cy);
        MoveToEx(dc, cx, cy - a, NULL);
        LineTo(dc, cx, cy + a + 1);
        /* the track, the 100 % tick and the thumb */
        int pad = dpi_scale(d, 5), x0 = t.left + pad, x1 = t.right - pad;
        MoveToEx(dc, x0, cy, NULL);
        LineTo(dc, x1, cy);
        int mid = (x0 + x1) / 2, tk = dpi_scale(d, 4);
        MoveToEx(dc, mid, cy - tk, NULL);
        LineTo(dc, mid, cy + tk + 1);
        SelectObject(dc, op);
        DeleteObject(pen);
        int tx = x0 + (int)(page_zoom_slider_position(S.page_zoom) * (x1 - x0) + 0.5), tw = dpi_scale(d, 3), th = dpi_scale(d, 7);
        RECT thumb = {tx - tw, cy - th, tx + tw + 1, cy + th + 1};
        HBRUSH tb = CreateSolidBrush(zb->dragging || zb->hover == ZB_TRACK ? P.accent : P.fg);
        HGDIOBJ obr = SelectObject(dc, tb), opn = SelectObject(dc, GetStockObject(NULL_PEN));
        RoundRect(dc, thumb.left, thumb.top, thumb.right, thumb.bottom, tw * 2, tw * 2);
        SelectObject(dc, obr);
        SelectObject(dc, opn);
        DeleteObject(tb);
        /* the percentage */
        wchar_t z[16];
        swprintf(z, 16, L"%d%%", S.page_zoom);
        HFONT of = SelectObject(dc, d->f_small);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, P.muted);
        DrawTextW(dc, z, -1, &l, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        SelectObject(dc, of);
        BitBlt(wdc, 0, 0, cr.right, cr.bottom, dc, 0, 0, SRCCOPY);
        SelectObject(dc, ob);
        DeleteObject(bmp);
        DeleteDC(dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (zb->dragging) {
            zb_drag(zb->d, h, pt.x);
            return 0;
        }
        int hit = zb_hit(zb->d, h, pt);
        if (hit != zb->hover) {
            zb->hover = hit;
            InvalidateRect(h, NULL, FALSE);
            TRACKMOUSEEVENT tme = {sizeof tme, TME_LEAVE, h, 0};
            TrackMouseEvent(&tme);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (!zb->dragging) {
            zb->hover = 0;
            InvalidateRect(h, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        switch (zb_hit(zb->d, h, pt)) {
        case ZB_MINUS: set_page_zoom(page_zoom_increment(S.page_zoom, -1), 1); break;
        case ZB_PLUS: set_page_zoom(page_zoom_increment(S.page_zoom, 1), 1); break;
        case ZB_LABEL: zb_presets(zb->d, h); break;
        case ZB_TRACK:
            zb->dragging = 1;
            SetCapture(h);
            zb_drag(zb->d, h, pt.x);
            break;
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (zb_hit(zb->d, h, pt) == ZB_TRACK) page_zoom_step(0);
        return 0;
    }
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED:
        if (zb->dragging) {
            zb->dragging = 0;
            if (msg == WM_LBUTTONUP) ReleaseCapture();
            save_settings();
            InvalidateRect(h, NULL, FALSE);
        }
        return 0;
    case WM_MOUSEWHEEL: /* wheel over the slider: one step */
        page_zoom_step(GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

/* Ctrl+wheel in the preview: the editor and the other windows follow. */
static void wv_zoomed(void *ctx, double factor) {
    Doc *d = ctx;
    int z = (int)(factor * 100 + 0.5);
    if (z != S.page_zoom) set_page_zoom(z, 1);
    else if (factor != S.page_zoom / 100.0) wv_zoom(d->wv, S.page_zoom / 100.0);
}
static int wv_key(void *ctx, UINT vk, int down) { return handle_key((Doc *)ctx, vk, down); }
static void wv_focus_cb(void *ctx) { (void)ctx; }
static void wv_crashed(void *ctx) {
    Doc *d = ctx;
    d->loaded = 0;
    load_preview_shell(d);
}

Doc *doc_new(void) {
    Doc *d = calloc(1, sizeof *d);
    d->mode = S.mode;
    d->sidebar = S.sidebar;
    d->side_w = S.side_w;
    d->split = 0.5;
    d->side_split = 0.62;
    d->head_active = d->head_hover = d->file_hover = -1;
    d->hit = -1;
    d->next = g_docs;
    g_docs = d;
    static int counter;
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    swprintf(d->shell, MAX_PATH, L"%smdeditor-%lu-%d.html", tmp, GetCurrentProcessId(), ++counter);

    /* cascade from the active window */
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT, w = CW_USEDEFAULT, hh = CW_USEDEFAULT;
    Doc *prev = d->next;
    UINT sdpi = GetDpiForSystem();
    w = MulDiv(1200, (int)sdpi, 96);
    hh = MulDiv(780, (int)sdpi, 96);
    if (prev && IsWindowVisible(prev->hwnd) && !IsZoomed(prev->hwnd)) {
        RECT r;
        GetWindowRect(prev->hwnd, &r);
        x = r.left + MulDiv(28, (int)sdpi, 96);
        y = r.top + MulDiv(28, (int)sdpi, 96);
        w = r.right - r.left;
        hh = r.bottom - r.top;
    }
    HMENU recent;
    CreateWindowExW(0, WIN_CLASS, L"MD Editor", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, x, y, w, hh, NULL, build_menu(&recent), g_inst, d);
    theme_window(d);
    WVCallbacks cb = {d, wv_ready, wv_message, wv_loaded, wv_nav, wv_key, wv_focus_cb, wv_crashed, wv_zoomed};
    d->wv = wv_new(d->hwnd, &cb);
    if (d->wv) {
        wv_color_scheme(d->wv, S.theme == THEME_SYSTEM ? 0 : S.theme == THEME_LIGHT ? 1 : 2);
        wv_background(d->wv, P.bg);
    }
    apply_page_zoom(d);
    set_text(d, L"");
    update_title(d);
    apply_layout(d);
    if (prev && IsZoomed(prev->hwnd)) ShowWindow(d->hwnd, SW_SHOWMAXIMIZED);
    else ShowWindow(d->hwnd, SW_SHOW);
    SetFocus(d->editor);
    return d;
}

void doc_close(Doc *d) {
    for (Doc **p = &g_docs; *p; p = &(*p)->next)
        if (*p == d) {
            *p = d->next;
            break;
        }
    stop_watching(d);
    wv_destroy(d->wv);
    d->wv = NULL;
    if (d->tom) ITextDocument_Release(d->tom);
    DeleteFileW(d->shell);
    free(d->path);
    free(d->remote);
    free(d->html);
    for (int i = 0; i < d->nheads; i++) free(d->heads[i].text), free(d->heads[i].id);
    free(d->heads);
    free(d->text);
    free(d->ls);
    free(d->hl);
    free(d->hl_text);
    free(d->fsp);
    free(d->blines);
    free(d->hits);
    free(d->folder);
    fnode_free(d->root);
    if (d->f_ui) DeleteObject(d->f_ui), DeleteObject(d->f_ui_bold), DeleteObject(d->f_icon), DeleteObject(d->f_small),
        DeleteObject(d->f_title);
    SetWindowLongPtrW(d->hwnd, GWLP_USERDATA, 0);
    free(d);
}

/* ------------------------------------------------------------------ */
/* startup                                                             */
/* ------------------------------------------------------------------ */

static int CALLBACK font_exists(const LOGFONTW *lf, const TEXTMETRICW *tm, DWORD type, LPARAM lp) {
    *(int *)lp = 1;
    return 0;
}

static int has_font(const wchar_t *face) {
    LOGFONTW lf = {0};
    lf.lfCharSet = DEFAULT_CHARSET;
    wcsncpy(lf.lfFaceName, face, LF_FACESIZE - 1);
    int found = 0;
    HDC dc = GetDC(NULL);
    EnumFontFamiliesExW(dc, &lf, font_exists, (LPARAM)&found, 0);
    ReleaseDC(NULL, dc);
    return found;
}

static char *read_res(const wchar_t *name) {
    wchar_t p[MAX_PATH];
    swprintf(p, MAX_PATH, L"%sresources\\%s", g_exe_dir, name);
    char *s = read_file(p, NULL);
    return s ? s : _strdup("");
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdline, int show) {
    g_inst = inst;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    OleInitialize(NULL);
    INITCOMMONCONTROLSEX icc = {sizeof icc, ICC_TREEVIEW_CLASSES | ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    LoadLibraryExW(L"msftedit.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    GetModuleFileNameW(NULL, g_exe_dir, MAX_PATH);
    wchar_t *slash = wcsrchr(g_exe_dir, L'\\');
    if (slash) slash[1] = 0;

    init_dark_api();
    load_settings();
    set_language(S.lang_pref);
    build_palette();
    if (has_font(L"Segoe Fluent Icons")) wcscpy(g_icon_face, L"Segoe Fluent Icons");

    g_css = read_res(L"preview.css");
    g_js = read_res(L"preview.js");

    g_icon = LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    g_icon_sm = LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    WNDCLASSEXW wc = {sizeof wc};
    wc.lpfnWndProc = win_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = WIN_CLASS;
    wc.hIcon = g_icon;
    wc.hIconSm = g_icon_sm;
    RegisterClassExW(&wc);
    WNDCLASSEXW fc = {sizeof fc};
    fc.lpfnWndProc = flat_proc;
    fc.hInstance = inst;
    fc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    fc.lpszClassName = FLAT_CLASS;
    RegisterClassExW(&fc);
    WNDCLASSEXW pc = {sizeof pc};
    pc.lpfnWndProc = prompt_proc;
    pc.hInstance = inst;
    pc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    pc.lpszClassName = PROMPT_CLASS;
    pc.hIcon = g_icon;
    RegisterClassExW(&pc);
    WNDCLASSEXW zc = {sizeof zc};
    zc.style = CS_DBLCLKS;
    zc.lpfnWndProc = zoombar_proc;
    zc.hInstance = inst;
    zc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    zc.lpszClassName = ZOOMBAR_CLASS;
    RegisterClassExW(&zc);

    wchar_t data[MAX_PATH], err[256] = L"";
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, data))) wcscat(data, L"\\MDEditor\\WebView2");
    else data[0] = 0;
    int have_wv = wv_init(data[0] ? data : NULL, err, 256);

    /* the command line: files to open, folders to open */
    int argc = 0, opened = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; i++) {
        wchar_t full[MAX_PATH * 2];
        if (!GetFullPathNameW(argv[i], MAX_PATH * 2, full, NULL)) continue;
        DWORD attr = GetFileAttributesW(full);
        if (attr == INVALID_FILE_ATTRIBUTES) continue;
        Doc *cur = opened ? g_docs : NULL;
        if (attr & FILE_ATTRIBUTE_DIRECTORY) {
            if (!cur) cur = doc_new();
            open_folder(cur, full);
        } else {
            open_path(cur, full);
        }
        opened = 1;
    }
    LocalFree(argv);
    if (!g_docs) doc_new();
    if (!have_wv) {
        char *e = utf8(err);
        char msg[512];
        snprintf(msg, sizeof msg, T("需要 %s 才能显示预览。"), e);
        alert(g_docs->hwnd, msg, T("编辑器仍可使用。可以从微软网站免费下载 WebView2 运行时。"), T("好"), NULL, NULL);
        free(e);
    }

    MSG m;
    while (GetMessageW(&m, NULL, 0, 0)) {
        if (translate_key(&m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    OleUninitialize();
    return (int)m.wParam;
}
