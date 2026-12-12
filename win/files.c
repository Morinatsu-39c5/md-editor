/* files.c — documents on disk and on the web, the folder explorer and the
 * outline in the sidebar, export and printing. */
#include "app.h"

#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <windowsx.h>
#include <winhttp.h>

const char *const MD_EXTS[] = {"md", "markdown", "mdown", "mkd", "mkdn", "mdwn", "mdtext", NULL};
const char *const IMG_EXTS[] = {"png", "jpg", "jpeg", "gif", "webp", "svg", "bmp", "tif", "tiff", "heic", "avif", "ico", NULL};

/* ------------------------------------------------------------------ */
/* strings & files                                                     */
/* ------------------------------------------------------------------ */

wchar_t *wide(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = malloc(sizeof *w * (size_t)(n > 0 ? n : 1));
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    else w[0] = 0;
    return w;
}

char *utf8(const wchar_t *w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = malloc((size_t)(n > 0 ? n : 1));
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
    else s[0] = 0;
    return s;
}

wchar_t *wdup(const wchar_t *s) { return s ? _wcsdup(s) : NULL; }

const wchar_t *base_name(const wchar_t *path) {
    const wchar_t *a = wcsrchr(path, L'\\'), *b = wcsrchr(path, L'/');
    const wchar_t *s = !a || (b && b > a) ? b : a;
    return s ? s + 1 : path;
}

int has_ext(const wchar_t *path, const char *const *exts) {
    const wchar_t *dot = wcsrchr(path, L'.');
    if (!dot || wcschr(dot, L'\\') || wcschr(dot, L'/')) return 0;
    char e[16];
    if (!WideCharToMultiByte(CP_UTF8, 0, dot + 1, -1, e, sizeof e, NULL, NULL)) return 0;
    for (int i = 0; exts[i]; i++)
        if (!_stricmp(e, exts[i])) return 1;
    return 0;
}

char *read_file(const wchar_t *path, size_t *len) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz)) {
        DWORD error = GetLastError();
        CloseHandle(h);
        SetLastError(error);
        return NULL;
    }
    if (sz.QuadPart > 512LL * 1024 * 1024) {
        CloseHandle(h);
        SetLastError(ERROR_FILE_TOO_LARGE);
        return NULL;
    }
    char *buf = malloc((size_t)sz.QuadPart + 1);
    if (!buf) {
        CloseHandle(h);
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    DWORD got = 0, total = 0;
    while (total < (DWORD)sz.QuadPart) {
        BOOL ok = ReadFile(h, buf + total, (DWORD)sz.QuadPart - total, &got, NULL);
        if (!ok || !got) {
            DWORD error = ok ? ERROR_HANDLE_EOF : GetLastError();
            CloseHandle(h);
            free(buf);
            SetLastError(error);
            return NULL;
        }
        total += got;
    }
    CloseHandle(h);
    buf[total] = 0;
    if (len) *len = total;
    return buf;
}

int write_file(const wchar_t *path, const char *data, size_t len) {
    /* Never truncate the original, even if the directory isn't writable. */
    if (len > MAXDWORD) { SetLastError(ERROR_FILE_TOO_LARGE); return 0; }
    static LONG sequence;
    wchar_t tmp[MAX_PATH * 2 + 40];
    HANDLE h = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 100; i++) {
        if (swprintf(tmp, _countof(tmp), L"%.*ls.mdeditor-%08lx-%08lx.tmp",
                     (int)(base_name(path) - path), path, GetCurrentProcessId(),
                     (unsigned long)InterlockedIncrement(&sequence)) < 0) {
            SetLastError(ERROR_FILENAME_EXCED_RANGE);
            return 0;
        }
        if (!_wcsicmp(tmp, path)) continue;
        h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) break;
        if (GetLastError() != ERROR_FILE_EXISTS) return 0;
    }
    if (h == INVALID_HANDLE_VALUE) { SetLastError(ERROR_FILE_EXISTS); return 0; }
    DWORD put = 0;
    DWORD error = ERROR_SUCCESS;
    if (!WriteFile(h, data, (DWORD)len, &put, NULL)) error = GetLastError();
    else if (put != len) error = ERROR_WRITE_FAULT;
    else if (!FlushFileBuffers(h)) error = GetLastError();
    if (!CloseHandle(h) && !error) error = GetLastError();
    if (!error) {
        if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
            if (ReplaceFileW(path, tmp, NULL, REPLACEFILE_IGNORE_MERGE_ERRORS, NULL, NULL)) return 1;
        } else if (MoveFileExW(tmp, path, MOVEFILE_WRITE_THROUGH)) return 1;
        error = GetLastError();
    }
    DeleteFileW(tmp);
    SetLastError(error);
    return 0;
}

/* Text of a file: UTF-8 / UTF-16 by BOM, UTF-8, GB18030, or the ANSI code page. */
wchar_t *decode_text(const char *data, size_t len, int *crlf) {
    wchar_t *w = NULL;
    const unsigned char *u = (const unsigned char *)data;
    if (len >= 2 && ((u[0] == 0xFF && u[1] == 0xFE) || (u[0] == 0xFE && u[1] == 0xFF))) {
        size_t n = (len - 2) / 2;
        w = malloc(sizeof *w * (n + 1));
        for (size_t i = 0; i < n; i++) {
            unsigned a = u[2 + 2 * i], b = u[3 + 2 * i];
            w[i] = (wchar_t)(u[0] == 0xFF ? a | b << 8 : b | a << 8);
        }
        w[n] = 0;
    } else {
        if (len >= 3 && u[0] == 0xEF && u[1] == 0xBB && u[2] == 0xBF) data += 3, len -= 3;
        static const UINT pages[] = {CP_UTF8, 54936 /* GB18030 */, CP_ACP};
        for (int k = 0; k < 3 && !w; k++) {
            DWORD flags = pages[k] == CP_ACP ? 0 : MB_ERR_INVALID_CHARS;
            int n = len ? MultiByteToWideChar(pages[k], flags, data, (int)len, NULL, 0) : 0;
            if (len && n <= 0) continue;
            w = malloc(sizeof *w * (size_t)(n + 1));
            if (n) MultiByteToWideChar(pages[k], flags, data, (int)len, w, n);
            w[n] = 0;
        }
        if (!w) w = calloc(1, sizeof *w);
    }
    /* line endings: remember CRLF files, work with \n */
    size_t crlfs = 0, lfs = 0, o = 0;
    for (size_t i = 0; w[i]; i++) {
        if (w[i] == '\r' && w[i + 1] == '\n') { crlfs++; i++; }
        else if (w[i] == '\n') lfs++;
    }
    for (size_t i = 0; w[i]; i++) {
        if (w[i] == '\r') {
            if (w[i + 1] == '\n') continue;
            w[o++] = '\n';
        } else w[o++] = w[i];
    }
    w[o] = 0;
    if (crlf) *crlf = crlfs > lfs;
    return w;
}

/* ------------------------------------------------------------------ */
/* documents                                                           */
/* ------------------------------------------------------------------ */

const wchar_t *doc_name(Doc *d, wchar_t *buf, size_t n) {
    if (d->path) {
        swprintf(buf, n, L"%s", base_name(d->path));
    } else if (d->remote) {
        char tmp[2048];
        snprintf(tmp, sizeof tmp, "%s", d->remote);
        char *q = strpbrk(tmp, "?#");
        if (q) *q = 0;
        size_t L = strlen(tmp);
        while (L && tmp[L - 1] == '/') tmp[--L] = 0;
        const char *s = strrchr(tmp, '/'), *scheme = strstr(tmp, "://");
        const char *name = s && scheme && s > scheme + 2 ? s + 1 : scheme ? scheme + 3 : tmp;
        wchar_t *w = wide(name);
        wchar_t un[MAX_PATH];
        DWORD un_n = MAX_PATH;
        if (SUCCEEDED(UrlUnescapeW(w, un, &un_n, 0))) swprintf(buf, n, L"%s", un);
        else swprintf(buf, n, L"%s", w);
        free(w);
    } else {
        wchar_t *w = wide(T("未命名"));
        swprintf(buf, n, L"%s", w);
        free(w);
    }
    return buf;
}

static void set_path(Doc *d, const wchar_t *path) {
    wchar_t *p = wdup(path);
    free(d->path);
    d->path = p;
}

static int doc_empty(Doc *d) {
    int n;
    doc_text(d, &n);
    return !d->path && !d->remote && !d->dirty && n == 0 && !d->downloading;
}

int doc_load(Doc *d, const wchar_t *path) {
    size_t len;
    char *data = read_file(path, &len);
    if (!data) {
        DWORD error = GetLastError();
        char msg[1200];
        char *name = utf8(base_name(path));
        snprintf(msg, sizeof msg, T("无法打开“%s”。"), name);
        free(name);
        wchar_t err[512] = L"";
        FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error, 0, err, 512, NULL);
        char *e = utf8(err);
        alert(d->hwnd, msg, e, T("好"), NULL, NULL);
        free(e);
        return 0;
    }
    wchar_t *text = decode_text(data, len, &d->crlf);
    free(data);
    wchar_t full[MAX_PATH * 2];
    DWORD resolved = GetFullPathNameW(path, _countof(full), full, NULL);
    if (d->downloading) {
        d->downloading = NULL; /* ignore the old completion after a document switch */
        SendMessageW(d->editor, EM_SETREADONLY, FALSE, 0);
    }
    set_path(d, resolved && resolved < _countof(full) ? full : path);
    free(d->remote);
    d->remote = NULL;
    d->dirty = 0;
    if (d->wv) load_preview_shell(d); /* new base directory for relative images */
    set_text(d, text);
    free(text);
    update_title(d);
    recent_add(d->path, 0);
    if (d->folder) reveal_current(d);
    return 1;
}

static int doc_write(Doc *d, const wchar_t *path) {
    int n;
    const wchar_t *t = doc_text(d, &n);
    size_t extra = 0;
    if (d->crlf)
        for (int i = 0; i < n; i++) extra += t[i] == '\n';
    wchar_t *w = malloc(sizeof *w * ((size_t)n + extra + 1)), *o = w;
    for (int i = 0; i < n; i++) {
        if (d->crlf && t[i] == '\n') *o++ = '\r';
        *o++ = t[i];
    }
    *o = 0;
    char *u = utf8(w);
    free(w);
    int ok = write_file(path, u, strlen(u));
    DWORD error = GetLastError();
    free(u);
    if (!ok) {
        wchar_t err[512] = L"";
        FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error, 0, err, 512, NULL);
        char *e = utf8(err);
        alert(d->hwnd, T("无法存储文稿。"), e, T("好"), NULL, NULL);
        free(e);
        return 0;
    }
    int moved = !d->path || _wcsicmp(path, d->path);
    set_path(d, path);
    free(d->remote); /* from now on it is a local file */
    d->remote = NULL;
    d->dirty = 0;
    update_title(d);
    recent_add(d->path, 0);
    if (moved && d->wv) load_preview_shell(d);
    if (moved && d->folder) {
        rescan_folder(d);
        reveal_current(d);
    }
    return 1;
}

/* kind: 0 Markdown, 1 HTML, 2 PDF */
wchar_t *save_dialog(Doc *d, const char *ext, int kind) {
    wchar_t file[MAX_PATH * 2] = L"", dir[MAX_PATH * 2] = L"", name[MAX_PATH];
    doc_name(d, name, MAX_PATH);
    wchar_t *dot = wcsrchr(name, L'.');
    if (dot && (d->path || d->remote)) *dot = 0;
    wchar_t *we = wide(ext);
    swprintf(file, MAX_PATH * 2, L"%s.%s", name, we);
    if (d->path) {
        wcsncpy(dir, d->path, MAX_PATH * 2 - 1);
        wchar_t *s = wcsrchr(dir, L'\\');
        if (s) *s = 0;
    } else if (d->folder) {
        wcsncpy(dir, d->folder, MAX_PATH * 2 - 1);
    }
    char filter[512];
    int o = 0;
    const char *label = kind == 0 ? T("Markdown 文件") : kind == 1 ? T("HTML 文件") : T("PDF 文件");
    const char *pat = kind == 0 ? "*.md;*.markdown;*.mdown;*.mkd;*.txt" : kind == 1 ? "*.html;*.htm" : "*.pdf";
    o += snprintf(filter + o, sizeof filter - (size_t)o, "%s (%s)", label, pat) + 1;
    o += snprintf(filter + o, sizeof filter - (size_t)o, "%s", pat) + 1;
    o += snprintf(filter + o, sizeof filter - (size_t)o, "%s (*.*)", T("所有文件")) + 1;
    o += snprintf(filter + o, sizeof filter - (size_t)o, "*.*") + 1;
    filter[o] = 0;
    wchar_t wf[512];
    MultiByteToWideChar(CP_UTF8, 0, filter, o + 1, wf, 512);
    OPENFILENAMEW ofn = {sizeof ofn};
    ofn.hwndOwner = d->hwnd;
    ofn.lpstrFilter = wf;
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.lpstrInitialDir = dir[0] ? dir : NULL;
    ofn.lpstrDefExt = we;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR;
    int ok = GetSaveFileNameW(&ofn);
    free(we);
    return ok ? wdup(file) : NULL;
}

/* Save; a document without a local file (untitled, or downloaded) asks where. */
int doc_save(Doc *d, int save_as) {
    if (d->downloading) { MessageBeep(MB_OK); return 0; }
    if (d->path && !save_as) return doc_write(d, d->path);
    wchar_t *p = save_dialog(d, "md", 0);
    if (!p) return 0;
    int ok = doc_write(d, p);
    free(p);
    return ok;
}

int confirm_close(Doc *d) {
    if (!d->dirty) return 1;
    if (IsIconic(d->hwnd)) ShowWindow(d->hwnd, SW_RESTORE);
    SetForegroundWindow(d->hwnd);
    wchar_t name[MAX_PATH];
    doc_name(d, name, MAX_PATH);
    char *n = utf8(name), msg[1200];
    snprintf(msg, sizeof msg, T("是否要存储对“%s”所做的更改？"), n);
    free(n);
    int r = alert(d->hwnd, msg, T("如果不存储，你的更改将会丢失。"), T("存储"), T("取消"), T("不存储"));
    if (r == 1000) return doc_save(d, 0);
    return r == 1002;
}

void doc_revert(Doc *d) {
    if (!d->path || !d->dirty) return;
    if (alert(d->hwnd, T("要复原到上次存储的版本吗？"), T("当前的更改将会丢失。"), T("复原"), T("取消"), NULL) != 1000) return;
    wchar_t *p = wdup(d->path);
    doc_load(d, p);
    free(p);
}

static Doc *doc_with_path(const wchar_t *path) {
    for (Doc *d = g_docs; d; d = d->next)
        if (d->path && !_wcsicmp(d->path, path)) return d;
    return NULL;
}

static void bring_front(Doc *d) {
    if (IsIconic(d->hwnd)) ShowWindow(d->hwnd, SW_RESTORE);
    SetForegroundWindow(d->hwnd);
}

/* Open a file: in the window that already shows it, in `from` when that window
   is empty, or in a new window. */
void open_path(Doc *from, const wchar_t *path) {
    wchar_t full[MAX_PATH * 2];
    DWORD resolved = GetFullPathNameW(path, _countof(full), full, NULL);
    if (!resolved || resolved >= _countof(full)) return;
    Doc *d = doc_with_path(full);
    if (d) {
        bring_front(d);
        return;
    }
    int fresh = 0;
    if (from && doc_empty(from)) d = from;
    else {
        d = doc_new();
        fresh = 1;
        if (from && from->folder && !_wcsnicmp(full, from->folder, wcslen(from->folder))) {
            /* a file of the opened folder: the new window shows the folder too */
            open_folder(d, from->folder);
        }
    }
    if (!doc_load(d, full) && fresh && doc_empty(d)) DestroyWindow(d->hwnd);
}

/* the explorer: open in this window, after asking about unsaved changes */
static void open_in_window(Doc *d, const wchar_t *path) {
    if (d->path && !_wcsicmp(d->path, path)) return;
    Doc *other = doc_with_path(path);
    if (other && other != d) {
        bring_front(other);
        return;
    }
    /* Saving from the prompt can rebuild the tree and free its paths. */
    wchar_t *target = wdup(path);
    if (target && confirm_close(d)) doc_load(d, target);
    free(target);
}

/* ------------------------------------------------------------------ */
/* folder watching                                                     */
/* ------------------------------------------------------------------ */

typedef struct {
    HWND hwnd;
    wchar_t *dir;
    HANDLE stop;
} Watch;

static DWORD WINAPI watch_thread(void *arg) {
    Watch *w = arg;
    HANDLE ch = FindFirstChangeNotificationW(w->dir, TRUE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME);
    if (ch != INVALID_HANDLE_VALUE) {
        HANDLE hs[2] = {w->stop, ch};
        while (WaitForMultipleObjects(2, hs, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) {
            PostMessageW(w->hwnd, WM_APP_FSCHANGED, 0, 0);
            if (!FindNextChangeNotification(ch)) break;
        }
        FindCloseChangeNotification(ch);
    }
    CloseHandle(w->stop);
    free(w->dir);
    free(w);
    return 0;
}

void stop_watching(Doc *d) {
    if (!d->watch_stop) return;
    SetEvent(d->watch_stop);
    CloseHandle(d->watch_thread);
    d->watch_stop = d->watch_thread = NULL;
}

static void start_watching(Doc *d) {
    stop_watching(d);
    Watch *w = calloc(1, sizeof *w);
    w->hwnd = d->hwnd;
    w->dir = wdup(d->folder);
    w->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE dup;
    DuplicateHandle(GetCurrentProcess(), w->stop, GetCurrentProcess(), &dup, 0, FALSE, DUPLICATE_SAME_ACCESS);
    d->watch_stop = dup;
    d->watch_thread = CreateThread(NULL, 0, watch_thread, w, 0, NULL);
}

/* ------------------------------------------------------------------ */
/* folder tree                                                         */
/* ------------------------------------------------------------------ */

static FNode *fnode_new(const wchar_t *path, const wchar_t *name, int dir) {
    FNode *n = calloc(1, sizeof *n);
    n->path = wdup(path);
    n->name = wdup(name);
    n->is_dir = dir;
    return n;
}

void fnode_free(FNode *n) {
    if (!n) return;
    for (int i = 0; i < n->nkids; i++) fnode_free(n->kids[i]);
    free(n->kids);
    free(n->path);
    free(n->name);
    free(n);
}

static void fnode_add(FNode *p, FNode *k) {
    if (p->nkids == p->cap) p->kids = realloc(p->kids, sizeof *p->kids * (size_t)(p->cap = p->cap ? p->cap * 2 : 8));
    p->kids[p->nkids++] = k;
}

static int fnode_cmp(const void *a, const void *b) {
    const FNode *x = *(FNode *const *)a, *y = *(FNode *const *)b;
    if (x->is_dir != y->is_dir) return y->is_dir - x->is_dir;
    return StrCmpLogicalW(x->name, y->name); /* natural order, like Explorer */
}

static int skipped_dir(const wchar_t *name) {
    return !_wcsicmp(name, L"node_modules") || !_wcsicmp(name, L"__pycache__") || !_wcsicmp(name, L"$RECYCLE.BIN") ||
           !_wcsicmp(name, L"System Volume Information");
}

/* Directories and Markdown files below `path`. Folders without Markdown are
   left out unless they are empty (so a freshly created folder still shows). */
static FNode *scan_dir(const wchar_t *path, const wchar_t *name, int depth, int *budget) {
    wchar_t pat[MAX_PATH * 2];
    swprintf(pat, MAX_PATH * 2, L"%s\\*", path);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(pat, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    FNode *n = fnode_new(path, name, 1);
    int entries = 0;
    do {
        if (fd.cFileName[0] == '.' || *budget <= 0) continue;
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
        (*budget)--;
        entries++;
        wchar_t child[MAX_PATH * 2];
        swprintf(child, MAX_PATH * 2, L"%s\\%s", path, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth < 12 && !skipped_dir(fd.cFileName) && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                FNode *k = scan_dir(child, fd.cFileName, depth + 1, budget);
                if (k) fnode_add(n, k);
            }
        } else if (has_ext(fd.cFileName, MD_EXTS)) {
            fnode_add(n, fnode_new(child, fd.cFileName, 0));
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (depth > 0 && n->nkids == 0 && entries > 0) {
        fnode_free(n);
        return NULL;
    }
    qsort(n->kids, (size_t)n->nkids, sizeof *n->kids, fnode_cmp);
    return n;
}

static int icon_index(int dir) {
    SHFILEINFOW sfi = {0};
    SHGetFileInfoW(dir ? L"folder" : L"file.md", dir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL, &sfi, sizeof sfi,
                   SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES);
    return sfi.iIcon;
}

static void insert_nodes(Doc *d, FNode *n, HTREEITEM parent) {
    static int ico_dir = -1, ico_file = -1;
    if (ico_dir < 0) ico_dir = icon_index(1), ico_file = icon_index(0);
    for (int i = 0; i < n->nkids; i++) {
        FNode *k = n->kids[i];
        TVINSERTSTRUCTW is = {parent, TVI_LAST};
        is.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_IMAGE | TVIF_SELECTEDIMAGE | TVIF_CHILDREN;
        is.item.pszText = k->name;
        is.item.lParam = (LPARAM)k;
        is.item.iImage = is.item.iSelectedImage = k->is_dir ? ico_dir : ico_file;
        is.item.cChildren = k->is_dir && k->nkids ? 1 : 0;
        k->item = TreeView_InsertItem(d->tree, &is);
        insert_nodes(d, k, k->item);
    }
}

static FNode *item_node(Doc *d, HTREEITEM it) {
    if (!it) return NULL;
    TVITEMW tv = {TVIF_PARAM, it};
    return TreeView_GetItem(d->tree, &tv) ? (FNode *)tv.lParam : NULL;
}

/* paths of expanded folders */
static void collect_expanded(Doc *d, HTREEITEM it, wchar_t ***out, int *n, int *cap) {
    for (; it; it = TreeView_GetNextSibling(d->tree, it)) {
        if (TreeView_GetItemState(d->tree, it, TVIS_EXPANDED) & TVIS_EXPANDED) {
            FNode *f = item_node(d, it);
            if (f) {
                if (*n == *cap) *out = realloc(*out, sizeof **out * (size_t)(*cap = *cap ? *cap * 2 : 16));
                (*out)[(*n)++] = wdup(f->path);
            }
            collect_expanded(d, TreeView_GetChild(d->tree, it), out, n, cap);
        }
    }
}

static void restore_expanded(Doc *d, FNode *n, wchar_t **exp, int ne) {
    for (int i = 0; i < n->nkids; i++) {
        FNode *k = n->kids[i];
        if (!k->is_dir) continue;
        for (int j = 0; j < ne; j++)
            if (!_wcsicmp(exp[j], k->path)) {
                TreeView_Expand(d->tree, k->item, TVE_EXPAND);
                break;
            }
        restore_expanded(d, k, exp, ne);
    }
}

static FNode *find_node(FNode *n, const wchar_t *path) {
    if (!n || !path) return NULL;
    if (!_wcsicmp(n->path, path)) return n;
    for (int i = 0; i < n->nkids; i++) {
        size_t L = wcslen(n->kids[i]->path);
        if (!_wcsnicmp(path, n->kids[i]->path, L) && (path[L] == 0 || path[L] == '\\')) return find_node(n->kids[i], path);
    }
    return NULL;
}

void rescan_folder(Doc *d) {
    if (!d->folder) return;
    wchar_t **exp = NULL, *sel = NULL;
    int ne = 0, cap = 0;
    collect_expanded(d, TreeView_GetRoot(d->tree), &exp, &ne, &cap);
    FNode *s = item_node(d, TreeView_GetSelection(d->tree));
    if (s) sel = wdup(s->path);
    SendMessageW(d->tree, WM_SETREDRAW, FALSE, 0);
    TreeView_DeleteAllItems(d->tree);
    fnode_free(d->root);
    int budget = 20000;
    d->root = scan_dir(d->folder, base_name(d->folder), 0, &budget);
    if (d->root) {
        insert_nodes(d, d->root, TVI_ROOT);
        restore_expanded(d, d->root, exp, ne);
        FNode *f = find_node(d->root, sel);
        if (f && f != d->root) TreeView_SelectItem(d->tree, f->item);
    }
    SendMessageW(d->tree, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(d->tree, NULL, TRUE);
    for (int i = 0; i < ne; i++) free(exp[i]);
    free(exp);
    free(sel);
}

/* select (and show) the current file in the tree */
void reveal_current(Doc *d) {
    if (!d->root || !d->path) return;
    FNode *f = find_node(d->root, d->path);
    if (!f || f == d->root) return;
    TreeView_EnsureVisible(d->tree, f->item);
    TreeView_SelectItem(d->tree, f->item);
    InvalidateRect(d->tree, NULL, FALSE);
}

void open_folder(Doc *d, const wchar_t *path) {
    wchar_t full[MAX_PATH * 2];
    if (!GetFullPathNameW(path, MAX_PATH * 2, full, NULL)) return;
    size_t L = wcslen(full);
    if (L > 3 && full[L - 1] == '\\') full[L - 1] = 0;
    for (Doc *x = g_docs; x; x = x->next)
        if (x->folder && !_wcsicmp(x->folder, full)) {
            bring_front(x);
            return;
        }
    if (!d || (d->folder || !doc_empty(d))) d = doc_new();
    free(d->folder);
    d->folder = wdup(full);
    d->sidebar = 1;
    rescan_folder(d);
    start_watching(d);
    apply_layout(d);
    recent_add(full, 1);
    update_title(d);
    if (doc_empty(d) && d->root) { /* README.md, if there is one */
        for (int i = 0; i < d->root->nkids; i++) {
            FNode *k = d->root->kids[i];
            if (!k->is_dir && (!_wcsicmp(k->name, L"README.md") || !_wcsicmp(k->name, L"readme.markdown"))) {
                doc_load(d, k->path);
                break;
            }
        }
    }
    if (d->wv && !d->path) load_preview_shell(d);
}

/* the folder new items go into: the selected folder, the selected file's folder, or the root */
static wchar_t *target_dir(Doc *d, FNode *n) {
    if (!n) return wdup(d->folder);
    if (n->is_dir) return wdup(n->path);
    wchar_t *p = wdup(n->path), *s = wcsrchr(p, L'\\');
    if (s) *s = 0;
    return p;
}

static int valid_name(const wchar_t *s) { return s[0] && !wcspbrk(s, L"\\/:*?\"<>|") && wcscmp(s, L".") && wcscmp(s, L".."); }

static void files_new(Doc *d, int folder) {
    FNode *sel = item_node(d, TreeView_GetSelection(d->tree));
    wchar_t *dir = target_dir(d, sel);
    char msg[1200];
    char *ud = utf8(dir);
    snprintf(msg, sizeof msg, T("位置：%s"), ud);
    free(ud);
    wchar_t *vals[1] = {wide(folder ? T("新建文件夹") : T("未命名"))};
    if (!folder) {
        wchar_t *v = malloc(sizeof(wchar_t) * (wcslen(vals[0]) + 4));
        swprintf(v, wcslen(vals[0]) + 4, L"%s.md", vals[0]);
        free(vals[0]);
        vals[0] = v;
    }
    if (prompt(d->hwnd, folder ? T("新建文件夹") : T("新建 Markdown 文件"), msg, 1, NULL, vals, T("创建"), 0)) {
        wchar_t *name = vals[0];
        while (*name == ' ') name++;
        if (!valid_name(name)) {
            alert(d->hwnd, folder ? T("无法创建文件夹。") : T("无法创建文件。"), NULL, T("好"), NULL, NULL);
        } else {
            wchar_t full[MAX_PATH * 2];
            swprintf(full, MAX_PATH * 2, L"%s\\%s%s", dir, name, !folder && !wcschr(name, L'.') ? L".md" : L"");
            if (GetFileAttributesW(full) != INVALID_FILE_ATTRIBUTES) {
                alert(d->hwnd, folder ? T("已存在同名文件夹。") : T("已存在同名文件。"), NULL, T("好"), NULL, NULL);
            } else if (folder) {
                if (!CreateDirectoryW(full, NULL)) alert(d->hwnd, T("无法创建文件夹。"), NULL, T("好"), NULL, NULL);
                rescan_folder(d);
                FNode *f = find_node(d->root, full);
                if (f) TreeView_SelectItem(d->tree, f->item);
            } else {
                if (!write_file(full, "", 0)) alert(d->hwnd, T("无法创建文件。"), NULL, T("好"), NULL, NULL);
                else {
                    rescan_folder(d);
                    open_in_window(d, full);
                    reveal_current(d);
                }
            }
        }
    }
    free(vals[0]);
    free(dir);
}

/* a file or folder was renamed: windows showing it follow */
static void retarget_docs(const wchar_t *from, const wchar_t *to) {
    size_t L = wcslen(from);
    for (Doc *d = g_docs; d; d = d->next) {
        if (!d->path || _wcsnicmp(d->path, from, L) || (d->path[L] && d->path[L] != '\\')) continue;
        wchar_t np[MAX_PATH * 2];
        swprintf(np, MAX_PATH * 2, L"%s%s", to, d->path + L);
        set_path(d, np);
        update_title(d);
        if (d->wv) load_preview_shell(d);
    }
}

static void files_trash(Doc *d) {
    FNode *n = item_node(d, TreeView_GetSelection(d->tree));
    if (!n || n == d->root) return;
    char msg[1200];
    char *name = utf8(n->name);
    snprintf(msg, sizeof msg, T("要将“%s”移到回收站吗？"), name);
    free(name);
    if (alert(d->hwnd, msg, T("之后可以在回收站中找回。"), T("移到回收站"), T("取消"), NULL) != 1000) return;
    size_t L = wcslen(n->path);
    wchar_t *from = calloc(L + 2, sizeof *from); /* double-NUL terminated */
    wcscpy(from, n->path);
    SHFILEOPSTRUCTW op = {d->hwnd, FO_DELETE, from, NULL, FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI};
    int r = SHFileOperationW(&op);
    free(from);
    if (r || op.fAnyOperationsAborted) alert(d->hwnd, T("无法移到回收站。"), NULL, T("好"), NULL, NULL);
    rescan_folder(d);
}

static void reveal_in_explorer(const wchar_t *path) {
    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(path);
    if (pidl) {
        SHOpenFolderAndSelectItems(pidl, 0, NULL, 0);
        ILFree(pidl);
    }
}

static void tree_menu(Doc *d, POINT screen) {
    TVHITTESTINFO ht = {0};
    ht.pt = screen;
    ScreenToClient(d->tree, &ht.pt);
    HTREEITEM it = TreeView_HitTest(d->tree, &ht);
    if (it) TreeView_SelectItem(d->tree, it);
    FNode *n = it ? item_node(d, it) : NULL;
    if (!it) TreeView_SelectItem(d->tree, NULL);
    HMENU m = CreatePopupMenu();
    wchar_t *t;
#define MI(cmd, label)                                   \
    t = wide(label);                                     \
    AppendMenuW(m, MF_STRING, (UINT_PTR)(cmd), t);       \
    free(t)
    MI(CMD_FILES_NEW_FILE, T("新建 Markdown 文件…"));
    MI(CMD_FILES_NEW_FOLDER, T("新建文件夹…"));
    if (n) {
        AppendMenuW(m, MF_SEPARATOR, 0, NULL);
        if (!n->is_dir) {
            MI(CMD_OPEN, T("打开"));
        }
        MI(CMD_FILES_RENAME, T("重命名…"));
        MI(CMD_FILES_REVEAL, T("在资源管理器中显示"));
        AppendMenuW(m, MF_SEPARATOR, 0, NULL);
        MI(CMD_FILES_TRASH, T("移到回收站"));
    }
#undef MI
    /* The popup runs a nested message loop, including folder rescans. */
    wchar_t *target = n ? wdup(n->path) : NULL;
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, 0, d->hwnd, NULL);
    DestroyMenu(m);
    if (cmd == CMD_OPEN) {
        if (target) open_in_window(d, target);
    } else if (cmd) files_command(d, cmd);
    free(target);
}

static int g_renaming;

LRESULT sidebar_notify(Doc *d, NMHDR *nm) {
    switch (nm->code) {
    case NM_CUSTOMDRAW: {
        NMTVCUSTOMDRAW *cd = (NMTVCUSTOMDRAW *)nm;
        if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
        if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
            FNode *n = (FNode *)cd->nmcd.lItemlParam;
            if (n && d->path && !n->is_dir && !_wcsicmp(n->path, d->path)) {
                cd->clrText = P.accent;
                SelectObject(cd->nmcd.hdc, d->f_ui_bold);
                return CDRF_NEWFONT;
            }
            cd->clrText = P.side_fg;
        }
        return CDRF_DODEFAULT;
    }
    case NM_CLICK: {
        TVHITTESTINFO ht = {0};
        GetCursorPos(&ht.pt);
        ScreenToClient(d->tree, &ht.pt);
        HTREEITEM it = TreeView_HitTest(d->tree, &ht);
        if (!it || (ht.flags & TVHT_ONITEMBUTTON)) return 0;
        FNode *n = item_node(d, it);
        if (!n) return 0;
        if (n->is_dir) {
            TreeView_Expand(d->tree, it, TVE_TOGGLE);
            TreeView_SelectItem(d->tree, it);
            return 1;
        }
        TreeView_SelectItem(d->tree, it);
        open_in_window(d, n->path);
        return 1;
    }
    case NM_RCLICK: {
        POINT pt;
        GetCursorPos(&pt);
        tree_menu(d, pt);
        return 1;
    }
    case TVN_KEYDOWN: {
        NMTVKEYDOWN *kd = (NMTVKEYDOWN *)nm;
        FNode *n = item_node(d, TreeView_GetSelection(d->tree));
        if (kd->wVKey == VK_RETURN && n && !n->is_dir) {
            open_in_window(d, n->path);
        } else if (kd->wVKey == VK_F2 && n) {
            files_command(d, CMD_FILES_RENAME);
        } else if (kd->wVKey == VK_DELETE && n) {
            files_trash(d);
        }
        return 0;
    }
    case TVN_BEGINLABELEDITW:
        return !g_renaming; /* only through the Rename command */
    case TVN_ENDLABELEDITW: {
        NMTVDISPINFOW *di = (NMTVDISPINFOW *)nm;
        g_renaming = 0;
        FNode *n = (FNode *)di->item.lParam;
        if (!n || !di->item.pszText) return FALSE;
        if (!valid_name(di->item.pszText)) {
            alert(d->hwnd, T("无法重命名。"), NULL, T("好"), NULL, NULL);
            return FALSE;
        }
        if (!wcscmp(di->item.pszText, n->name)) return FALSE;
        wchar_t to[MAX_PATH * 2], *dir = wdup(n->path), *s = wcsrchr(dir, L'\\');
        if (s) *s = 0;
        swprintf(to, MAX_PATH * 2, L"%s\\%s", dir, di->item.pszText);
        free(dir);
        if (GetFileAttributesW(to) != INVALID_FILE_ATTRIBUTES && _wcsicmp(to, n->path)) {
            alert(d->hwnd, T("已存在同名项目。"), NULL, T("好"), NULL, NULL);
            return FALSE;
        }
        wchar_t *from = wdup(n->path);
        if (!MoveFileExW(from, to, 0)) {
            alert(d->hwnd, T("无法重命名。"), NULL, T("好"), NULL, NULL);
            free(from);
            return FALSE;
        }
        retarget_docs(from, to);
        free(from);
        PostMessageW(d->hwnd, WM_APP_FSCHANGED, 0, 0);
        return TRUE;
    }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* the outline                                                         */
/* ------------------------------------------------------------------ */

void outline_anchor(Doc *d) {
    int row = d->head_active;
    if (!d->sidebar || row < 0 || row >= d->nheads || !IsWindowVisible(d->outline)) return;
    RECT viewport;
    GetClientRect(d->outline, &viewport);
    int height = viewport.bottom - viewport.top;
    int item_height = (int)SendMessageW(d->outline, LB_GETITEMHEIGHT, 0, 0);
    if (height <= 0 || item_height <= 0) return;
    /* List boxes scroll in whole rows. Round to the nearest row center. */
    int top = row - (int)(height * 0.618 / item_height);
    if (top < 0) top = 0;
    if (top != SendMessageW(d->outline, LB_GETTOPINDEX, 0, 0))
        SendMessageW(d->outline, LB_SETTOPINDEX, (WPARAM)top, 0);
}

void outline_reload(Doc *d) {
    int visible = (GetWindowLongW(d->outline, GWL_STYLE) & WS_VISIBLE) != 0;
    if (visible) SendMessageW(d->outline, WM_SETREDRAW, FALSE, 0);
    int old_count = (int)SendMessageW(d->outline, LB_GETCOUNT, 0, 0);
    int top = (int)SendMessageW(d->outline, LB_GETTOPINDEX, 0, 0);
    SendMessageW(d->outline, LB_SETCOUNT, (WPARAM)d->nheads, 0);
    SendMessageW(d->outline, LB_SETTOPINDEX, (WPARAM)(top >= 0 && top < d->nheads ? top : 0), 0);
    if (visible) SendMessageW(d->outline, WM_SETREDRAW, TRUE, 0);
    if (d->nheads != old_count) outline_anchor(d);
    InvalidateRect(d->outline, NULL, TRUE);
}

void outline_draw(Doc *d, DRAWITEMSTRUCT *di) {
    HDC dc = di->hDC;
    RECT r = di->rcItem;
    int i = (int)di->itemID;
    HBRUSH bg = CreateSolidBrush(i == d->head_hover ? P.hover : P.side_bg);
    FillRect(dc, &r, bg);
    DeleteObject(bg);
    if (i < 0 || i >= d->nheads) return;
    MdHeading *h = &d->heads[i];
    int active = i == d->head_active;
    if (active) { /* a bar on the left, like the current file in the explorer */
        RECT bar = {r.left + dpi_scale(d, 4), r.top + dpi_scale(d, 5), r.left + dpi_scale(d, 7), r.bottom - dpi_scale(d, 5)};
        HBRUSH ab = CreateSolidBrush(P.accent);
        FillRect(dc, &bar, ab);
        DeleteObject(ab);
    }
    r.left += dpi_scale(d, 14 + (h->level - 1) * 14);
    r.right -= dpi_scale(d, 8);
    wchar_t *t = wide(h->text);
    HFONT of = SelectObject(dc, active || h->level == 1 ? d->f_ui_bold : d->f_ui);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, active ? P.accent : h->level <= 2 ? P.side_fg : P.muted);
    DrawTextW(dc, t, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, of);
    free(t);
}

void outline_click(Doc *d) {
    int i = (int)SendMessageW(d->outline, LB_GETCURSEL, 0, 0);
    SendMessageW(d->outline, LB_SETCURSEL, (WPARAM)-1, 0);
    if (i < 0 || i >= d->nheads) return;
    go_to_line(d, d->heads[i].line);
    d->head_active = -2; /* force a repaint */
    set_active_heading(d, i);
}

static LRESULT CALLBACK outline_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref) {
    Doc *d = (Doc *)ref;
    switch (msg) {
    case WM_SIZE: {
        LRESULT result = DefSubclassProc(h, msg, wp, lp);
        outline_anchor(d);
        return result;
    }
    case WM_MOUSEMOVE: {
        LRESULT r = SendMessageW(h, LB_ITEMFROMPOINT, 0, lp);
        int i = HIWORD(r) ? -1 : (int)LOWORD(r);
        if (i != d->head_hover) {
            d->head_hover = i;
            InvalidateRect(h, NULL, FALSE);
            TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, h, 0};
            TrackMouseEvent(&t);
        }
        break;
    }
    case WM_MOUSELEAVE:
        d->head_hover = -1;
        InvalidateRect(h, NULL, FALSE);
        break;
    case WM_ERASEBKGND: {
        RECT r;
        GetClientRect(h, &r);
        FillRect((HDC)wp, &r, g_br_side);
        return 1;
    }
    case WM_NCDESTROY:
        RemoveWindowSubclass(h, outline_proc, id);
        break;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

void sidebar_create(Doc *d) {
    d->tree = CreateWindowExW(0, WC_TREEVIEWW, L"",
                              WS_CHILD | WS_TABSTOP | TVS_HASBUTTONS | TVS_LINESATROOT | TVS_SHOWSELALWAYS | TVS_FULLROWSELECT |
                                  TVS_TRACKSELECT | TVS_EDITLABELS | TVS_NOHSCROLL,
                              0, 0, 10, 10, d->hwnd, (HMENU)11, g_inst, NULL);
    TreeView_SetExtendedStyle(d->tree, TVS_EX_DOUBLEBUFFER | TVS_EX_FADEINOUTEXPANDOS, TVS_EX_DOUBLEBUFFER | TVS_EX_FADEINOUTEXPANDOS);
    SHFILEINFOW sfi = {0};
    HIMAGELIST il = (HIMAGELIST)SHGetFileInfoW(L"file.md", FILE_ATTRIBUTE_NORMAL, &sfi, sizeof sfi,
                                               SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES);
    TreeView_SetImageList(d->tree, il, TVSIL_NORMAL);
    d->outline = CreateWindowExW(0, L"LISTBOX", L"",
                                 WS_CHILD | WS_VSCROLL | WS_TABSTOP | LBS_OWNERDRAWFIXED | LBS_NODATA | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                                 0, 0, 10, 10, d->hwnd, (HMENU)12, g_inst, NULL);
    SetWindowSubclass(d->outline, outline_proc, 1, (DWORD_PTR)d);
    d->files_btn[0] = flat_new(d, d->hwnd, CMD_FILES_NEW_FILE, L"\xE8A5", -1, NULL);
    d->files_btn[1] = flat_new(d, d->hwnd, CMD_FILES_NEW_FOLDER, L"\xE8F4", -1, NULL);
    d->files_btn[2] = flat_new(d, d->hwnd, CMD_FILES_COLLAPSE, NULL, 3 /* ICON_COLLAPSE */, NULL);
    sidebar_style(d);
}

void sidebar_style(Doc *d) {
    TreeView_SetItemHeight(d->tree, dpi_scale(d, 26));
    TreeView_SetIndent(d->tree, dpi_scale(d, 10));
    TreeView_SetBkColor(d->tree, P.side_bg);
    TreeView_SetTextColor(d->tree, P.side_fg);
    SendMessageW(d->tree, WM_SETFONT, (WPARAM)d->f_ui, TRUE);
    int row_height = dpi_scale(d, 26);
    if (SendMessageW(d->outline, LB_GETITEMHEIGHT, 0, 0) != row_height) {
        SendMessageW(d->outline, LB_SETITEMHEIGHT, 0, row_height);
        outline_anchor(d);
    }
    InvalidateRect(d->outline, NULL, TRUE);
    for (int i = 0; i < 3; i++) InvalidateRect(d->files_btn[i], NULL, TRUE);
}

/* ------------------------------------------------------------------ */
/* the web                                                             */
/* ------------------------------------------------------------------ */

/* GitHub / GitLab file pages → the raw file */
char *raw_url(const char *u) {
    char buf[4096];
    static const char gh[] = "https://github.com/";
    const char *b;
    if (!strncmp(u, gh, sizeof gh - 1) && (b = strstr(u + sizeof gh - 1, "/blob/")) != NULL) {
        const char *rest = u + sizeof gh - 1;
        int slashes = 0;
        for (const char *p = rest; p < b; p++) slashes += *p == '/';
        if (slashes == 1) {
            snprintf(buf, sizeof buf, "https://raw.githubusercontent.com/%.*s/%s", (int)(b - rest), rest, b + 6);
            char *q = strchr(buf, '?');
            if (q) *q = 0;
            return _strdup(buf);
        }
    }
    if ((b = strstr(u, "/-/blob/")) != NULL) {
        snprintf(buf, sizeof buf, "%.*s/-/raw/%s", (int)(b - u), u, b + 8);
        return _strdup(buf);
    }
    return _strdup(u);
}

/* What the user typed → an http(s) URL (https:// is added when there is no scheme), or NULL. */
static char *parse_remote(const char *text) {
    while (*text == ' ' || *text == '\t' || *text == '\n' || *text == '\r') text++;
    char buf[4096];
    snprintf(buf, sizeof buf, "%s%s", strstr(text, "://") ? "" : "https://", text);
    size_t n = strlen(buf);
    while (n && (buf[n - 1] == ' ' || buf[n - 1] == '\n' || buf[n - 1] == '\t' || buf[n - 1] == '\r')) buf[--n] = 0;
    if (_strnicmp(buf, "http://", 7) && _strnicmp(buf, "https://", 8)) return NULL;
    const char *host = strstr(buf, "://") + 3;
    if (!*host || *host == '/' || strchr(buf, ' ')) return NULL;
    return raw_url(buf);
}

typedef struct Download {
    Doc *d;
    HWND hwnd;
    char *url;
    char *data;
    size_t len;
    long status;
    int error; /* 0 ok, 1 network, 2 http status, 3 too large, 4 not text */
} Download;

/* A premature disconnect can look like a successful EOF to WinHTTP.
   Check the declared size when present. Chunked and automatically
   decompressed responses may have no Content-Length. */
static int read_download(HINTERNET request, Buf *body) {
    const size_t limit = 20u * 1024 * 1024;
    wchar_t length[32];
    DWORD size = sizeof length;
    size_t expected = 0;
    BOOL known = WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                                     length, &size, WINHTTP_NO_HEADER_INDEX);
    if (known) {
        if (!length[0]) return 1;
        for (const wchar_t *p = length; *p; p++) {
            if (*p < L'0' || *p > L'9') return 1;
            expected = expected * 10 + (*p - L'0');
            if (expected > limit) return 3;
        }
    } else if (GetLastError() != ERROR_WINHTTP_HEADER_NOT_FOUND) return 1;

    for (;;) {
        DWORD got = 0;
        buf_reserve(body, 16384 + 1);
        if (!WinHttpReadData(request, body->data + body->len, 16384, &got)) return 1;
        if (!got) break;
        body->len += got;
        if (body->len > limit) return 3;
    }
    if (known && body->len != expected) return 1;
    if (body->len && memchr(body->data, 0, body->len < 8192 ? body->len : 8192)) return 4;
    return 0;
}

static DWORD WINAPI download_thread(void *arg) {
    Download *dl = arg;
    wchar_t *wurl = wide(dl->url);
    URL_COMPONENTSW uc = {sizeof uc};
    wchar_t host[512], path[4096];
    uc.lpszHostName = host;
    uc.dwHostNameLength = 512;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 4096;
    uc.dwExtraInfoLength = (DWORD)-1;
    dl->error = 1;
    HINTERNET s = NULL, c = NULL, r = NULL;
    if (WinHttpCrackUrl(wurl, 0, 0, &uc)) {
        wchar_t full[4096 + 2048];
        swprintf(full, sizeof full / sizeof *full, L"%s%.*s", path, (int)uc.dwExtraInfoLength, uc.lpszExtraInfo ? uc.lpszExtraInfo : L"");
        s = WinHttpOpen(L"MDEditor/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (s) {
            DWORD dec = WINHTTP_DECOMPRESSION_FLAG_ALL;
            WinHttpSetOption(s, WINHTTP_OPTION_DECOMPRESSION, &dec, sizeof dec);
            WinHttpSetTimeouts(s, 10000, 10000, 15000, 30000);
            c = WinHttpConnect(s, host, uc.nPort, 0);
        }
        if (c) r = WinHttpOpenRequest(c, L"GET", full, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                      uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
        if (r && WinHttpSendRequest(r, L"Accept: text/markdown, text/plain, */*\r\n", (DWORD)-1, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(r, NULL)) {
            DWORD code = 0, sz = sizeof code;
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz,
                                WINHTTP_NO_HEADER_INDEX);
            dl->status = (long)code;
            /* We never send a Range request. A 206 is not a complete document. */
            if (code < 200 || code >= 300 || code == 206) dl->error = 2;
            else {
                Buf b;
                buf_init(&b);
                dl->error = read_download(r, &b);
                if (!dl->error) {
                    dl->len = b.len;
                    dl->data = buf_detach(&b);
                }
                buf_free(&b);
            }
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
    free(wurl);
    if (!PostMessageW(dl->hwnd, WM_APP_DOWNLOADED, 0, (LPARAM)dl)) {
        free(dl->url);
        free(dl->data);
        free(dl);
    }
    return 0;
}

void download_message(LPARAM lp) {
    Download *dl = (Download *)lp;
    Doc *d = dl->d;
    if (doc_alive(d) && d->downloading == dl) {
        d->downloading = NULL;
        SendMessageW(d->editor, EM_SETREADONLY, FALSE, 0);
        InvalidateRect(d->hwnd, &d->r_status, FALSE);
        if (dl->error) {
            char msg[1200], info[256];
            snprintf(msg, sizeof msg, T("无法下载“%s”。"), dl->url);
            if (dl->error == 2) snprintf(info, sizeof info, T("服务器返回了错误 %ld。"), dl->status);
            else if (dl->error == 3) snprintf(info, sizeof info, "%s", T("文件太大（超过 20 MB）。"));
            else if (dl->error == 4) snprintf(info, sizeof info, "%s", T("这不是文本文件。"));
            else info[0] = 0;
            alert(d->hwnd, msg, info[0] ? info : NULL, T("好"), NULL, NULL);
            if (doc_empty(d) && d->next) DestroyWindow(d->hwnd);
        } else {
            /* Preserve any intervening edits, including programmatic insertions. */
            if (!doc_empty(d)) d = doc_new();
            wchar_t *text = decode_text(dl->data ? dl->data : "", dl->len, &d->crlf);
            free(d->path);
            d->path = NULL;
            free(d->remote);
            d->remote = _strdup(dl->url);
            d->dirty = 0;
            if (d->wv) load_preview_shell(d);
            set_text(d, text);
            free(text);
            d->dirty = 0;
            update_title(d);
        }
    }
    free(dl->url);
    free(dl->data);
    free(dl);
}

void open_remote(Doc *from, const char *url) {
    for (Doc *x = g_docs; x; x = x->next)
        if (x->remote && !strcmp(x->remote, url) && !x->dirty) {
            bring_front(x);
            return;
        }
    Doc *d = from && doc_empty(from) ? from : doc_new();
    Download *dl = calloc(1, sizeof *dl);
    dl->d = d;
    dl->hwnd = d->hwnd;
    dl->url = _strdup(url);
    d->downloading = dl;
    SendMessageW(d->editor, EM_SETREADONLY, TRUE, 0);
    InvalidateRect(d->hwnd, NULL, FALSE);
    HANDLE t = CreateThread(NULL, 0, download_thread, dl, 0, NULL);
    if (t) CloseHandle(t);
    else {
        dl->error = 1;
        download_message((LPARAM)dl);
    }
}

void open_url_dialog(Doc *d) {
    wchar_t *vals[1] = {NULL};
    if (OpenClipboard(d->hwnd)) { /* a URL on the clipboard is filled in */
        HANDLE h = GetClipboardData(CF_UNICODETEXT);
        const wchar_t *t = h ? GlobalLock(h) : NULL;
        if (t) {
            while (*t == ' ' || *t == '\n' || *t == '\r') t++;
            if ((!_wcsnicmp(t, L"http://", 7) || !_wcsnicmp(t, L"https://", 8)) && wcslen(t) < 2048 && !wcspbrk(t, L" \n\r\t")) vals[0] = wdup(t);
            GlobalUnlock(h);
        }
        CloseClipboard();
    }
    if (!prompt(d->hwnd, T("打开网址"), T("输入 Markdown 文件的网址。GitHub 和 GitLab 的文件页面会自动换成原始文件。"), 1, NULL, vals,
                T("打开"), 0)) {
        free(vals[0]);
        return;
    }
    char *u = utf8(vals[0] ? vals[0] : L"");
    free(vals[0]);
    char *url = parse_remote(u);
    free(u);
    if (!url) {
        alert(d->hwnd, T("网址无效。"), T("请输入以 http:// 或 https:// 开头的网址。"), T("好"), NULL, NULL);
        return;
    }
    open_remote(d, url);
    free(url);
}

void open_link(Doc *d, const char *href) {
    if (!_strnicmp(href, "http://", 7) || !_strnicmp(href, "https://", 8)) {
        char tmp[4096];
        snprintf(tmp, sizeof tmp, "%s", href);
        char *q = strpbrk(tmp, "?#");
        if (q) *q = 0;
        wchar_t *wp = wide(tmp);
        int md = has_ext(wp, MD_EXTS);
        free(wp);
        if (md) {
            char *raw = raw_url(href);
            open_remote(d, raw);
            free(raw);
            return;
        }
    }
    if (!_strnicmp(href, "http://", 7) || !_strnicmp(href, "https://", 8) || !_strnicmp(href, "mailto:", 7)) {
        wchar_t *w = wide(href);
        ShellExecuteW(d->hwnd, L"open", w, NULL, NULL, SW_SHOWNORMAL);
        free(w);
        return;
    }
    if (!_strnicmp(href, "file:", 5)) {
        char tmp[4096];
        snprintf(tmp, sizeof tmp, "%s", href);
        char *q = strpbrk(tmp, "?#");
        if (q) *q = 0;
        wchar_t *w = wide(tmp), path[MAX_PATH * 2];
        DWORD n = MAX_PATH * 2;
        if (FAILED(PathCreateFromUrlW(w, path, &n, 0))) {
            free(w);
            return;
        }
        free(w);
        DWORD attr = GetFileAttributesW(path);
        if (has_ext(path, MD_EXTS)) {
            if (attr != INVALID_FILE_ATTRIBUTES) open_path(d, path);
            else {
                char msg[1200], *u = utf8(path);
                snprintf(msg, sizeof msg, T("找不到文件“%s”。"), u);
                free(u);
                alert(d->hwnd, msg, NULL, T("好"), NULL, NULL);
            }
        } else if (attr != INVALID_FILE_ATTRIBUTES) {
            reveal_in_explorer(path);
        }
    }
}

/* ------------------------------------------------------------------ */
/* export & print                                                      */
/* ------------------------------------------------------------------ */

void export_html(Doc *d) {
    wchar_t *path = save_dialog(d, "html", 1);
    if (!path) return;
    Buf h;
    buf_init(&h);
    build_export_html(d, &h);
    if (!write_file(path, h.data, h.len)) alert(d->hwnd, T("导出失败。"), T("无法写入文件。"), T("好"), NULL, NULL);
    buf_free(&h);
    free(path);
}

static void pdf_done(void *ctx, int ok) {
    Doc *d = ctx;
    if (doc_alive(d) && !ok) alert(d->hwnd, T("导出失败。"), T("无法写入文件。"), T("好"), NULL, NULL);
}

void export_pdf(Doc *d) {
    if (!wv_ok(d->wv) || !d->loaded) return;
    wchar_t *path = save_dialog(d, "pdf", 2);
    if (!path) return;
    if (!wv_print_pdf(d->wv, path, 0.55, pdf_done, d)) alert(d->hwnd, T("导出失败。"), NULL, T("好"), NULL, NULL);
    free(path);
}

static void open_dialog(Doc *d) {
    wchar_t buf[32768] = L"";
    char filter[512];
    int o = 0;
    o += snprintf(filter + o, sizeof filter - (size_t)o, "%s (*.md;*.markdown)", T("Markdown 文件")) + 1;
    o += snprintf(filter + o, sizeof filter - (size_t)o, "*.md;*.markdown;*.mdown;*.mkd;*.mkdn;*.mdwn;*.mdtext") + 1;
    o += snprintf(filter + o, sizeof filter - (size_t)o, "%s (*.*)", T("所有文件")) + 1;
    o += snprintf(filter + o, sizeof filter - (size_t)o, "*.*") + 1;
    filter[o] = 0;
    wchar_t wf[512];
    MultiByteToWideChar(CP_UTF8, 0, filter, o + 1, wf, 512);
    OPENFILENAMEW ofn = {sizeof ofn};
    ofn.hwndOwner = d ? d->hwnd : NULL;
    ofn.lpstrFilter = wf;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = 32768;
    ofn.lpstrInitialDir = d && d->folder ? d->folder : NULL;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_EXPLORER | OFN_ALLOWMULTISELECT | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;
    const wchar_t *first = buf, *next = buf + wcslen(buf) + 1;
    if (!*next) {
        open_path(d, first);
        return;
    }
    for (; *next; next += wcslen(next) + 1) {
        wchar_t full[MAX_PATH * 2];
        swprintf(full, MAX_PATH * 2, L"%s\\%s", first, next);
        open_path(d, full);
    }
}

void insert_image_dialog(Doc *d) {
    wchar_t buf[32768] = L"", dir[MAX_PATH * 2] = L"";
    char filter[512];
    int o = 0;
    o += snprintf(filter + o, sizeof filter - (size_t)o, "%s", T("图片")) + 1;
    o += snprintf(filter + o, sizeof filter - (size_t)o, "*.png;*.jpg;*.jpeg;*.gif;*.webp;*.svg;*.bmp;*.tif;*.tiff;*.heic;*.avif;*.ico") + 1;
    o += snprintf(filter + o, sizeof filter - (size_t)o, "%s (*.*)", T("所有文件")) + 1;
    o += snprintf(filter + o, sizeof filter - (size_t)o, "*.*") + 1;
    filter[o] = 0;
    wchar_t wf[512], *title = wide(T("选择要插入的图片"));
    MultiByteToWideChar(CP_UTF8, 0, filter, o + 1, wf, 512);
    if (d->path) {
        wcsncpy(dir, d->path, MAX_PATH * 2 - 1);
        wchar_t *s = wcsrchr(dir, L'\\');
        if (s) *s = 0;
    }
    OPENFILENAMEW ofn = {sizeof ofn};
    ofn.hwndOwner = d->hwnd;
    ofn.lpstrFilter = wf;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = 32768;
    ofn.lpstrTitle = title;
    ofn.lpstrInitialDir = dir[0] ? dir : NULL;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_EXPLORER | OFN_ALLOWMULTISELECT | OFN_NOCHANGEDIR;
    int ok = GetOpenFileNameW(&ofn);
    free(title);
    if (!ok) return;
    wchar_t *paths[256];
    int n = 0;
    const wchar_t *first = buf, *next = buf + wcslen(buf) + 1;
    if (!*next) paths[n++] = wdup(first);
    for (; *next && n < 256; next += wcslen(next) + 1) {
        wchar_t full[MAX_PATH * 2];
        swprintf(full, MAX_PATH * 2, L"%s\\%s", first, next);
        paths[n++] = wdup(full);
    }
    int a, b;
    get_sel(d, &a, &b);
    insert_file_links(d, a, b, paths, n);
    for (int i = 0; i < n; i++) free(paths[i]);
}

static void folder_dialog(Doc *d) {
    IFileOpenDialog *dlg = NULL;
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&dlg)) || !dlg) return;
    DWORD opts = 0;
    IFileOpenDialog_GetOptions(dlg, &opts);
    IFileOpenDialog_SetOptions(dlg, opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    wchar_t *t = wide(T("选择包含 Markdown 文档的文件夹"));
    IFileOpenDialog_SetTitle(dlg, t);
    free(t);
    if (SUCCEEDED(IFileOpenDialog_Show(dlg, d ? d->hwnd : NULL))) {
        IShellItem *it = NULL;
        if (SUCCEEDED(IFileOpenDialog_GetResult(dlg, &it)) && it) {
            PWSTR p = NULL;
            if (SUCCEEDED(IShellItem_GetDisplayName(it, SIGDN_FILESYSPATH, &p)) && p) {
                open_folder(d, p);
                CoTaskMemFree(p);
            }
            IShellItem_Release(it);
        }
    }
    IFileOpenDialog_Release(dlg);
}

void show_sample(Doc *from) {
    static const wchar_t *const names[LANG_COUNT] = {L"sample.md", L"sample.zh-Hant.md", L"sample.ja.md", L"sample.en.md"};
    wchar_t p[MAX_PATH];
    swprintf(p, MAX_PATH, L"%sresources\\%s", g_exe_dir, names[i18n_lang()]);
    size_t len;
    char *data = read_file(p, &len);
    if (!data) {
        swprintf(p, MAX_PATH, L"%sresources\\sample.md", g_exe_dir);
        data = read_file(p, &len);
    }
    if (!data) return;
    Doc *d = from && doc_empty(from) ? from : doc_new();
    wchar_t *text = decode_text(data, len, &d->crlf);
    free(data);
    set_text(d, text);
    free(text);
    d->dirty = 0;
    update_title(d);
}

void files_command(Doc *d, int cmd) {
    switch (cmd) {
    case CMD_OPEN: open_dialog(d); break;
    case CMD_OPEN_FOLDER: folder_dialog(d); break;
    case CMD_OPEN_URL: open_url_dialog(d); break;
    case CMD_SAVE: doc_save(d, 0); break;
    case CMD_SAVE_AS: doc_save(d, 1); break;
    case CMD_REVERT: doc_revert(d); break;
    case CMD_EXPORT_HTML: export_html(d); break;
    case CMD_EXPORT_PDF: export_pdf(d); break;
    case CMD_PRINT:
        if (wv_ok(d->wv) && d->loaded) wv_print_ui(d->wv, d->mode == MODE_EDITOR);
        break;
    case CMD_IMAGE: insert_image_dialog(d); break;
    case CMD_SAMPLE: show_sample(d); break;
    case CMD_FILES_NEW_FILE:
        if (d->folder) files_new(d, 0);
        break;
    case CMD_FILES_NEW_FOLDER:
        if (d->folder) files_new(d, 1);
        break;
    case CMD_FILES_COLLAPSE: {
        SendMessageW(d->tree, WM_SETREDRAW, FALSE, 0);
        for (HTREEITEM it = TreeView_GetRoot(d->tree); it; it = TreeView_GetNextSibling(d->tree, it))
            TreeView_Expand(d->tree, it, TVE_COLLAPSE | TVE_COLLAPSERESET * 0);
        /* collapse nested folders too */
        HTREEITEM stack[256];
        int sp = 0;
        for (HTREEITEM it = TreeView_GetRoot(d->tree); it && sp < 256; it = TreeView_GetNextSibling(d->tree, it)) stack[sp++] = it;
        while (sp) {
            HTREEITEM it = stack[--sp];
            TreeView_Expand(d->tree, it, TVE_COLLAPSE);
            for (HTREEITEM k = TreeView_GetChild(d->tree, it); k && sp < 256; k = TreeView_GetNextSibling(d->tree, k)) stack[sp++] = k;
        }
        SendMessageW(d->tree, WM_SETREDRAW, TRUE, 0);
        break;
    }
    case CMD_FILES_RENAME: {
        HTREEITEM it = TreeView_GetSelection(d->tree);
        if (!it) break;
        SetFocus(d->tree);
        g_renaming = 1;
        TreeView_EditLabel(d->tree, it);
        break;
    }
    case CMD_FILES_REVEAL: {
        FNode *n = item_node(d, TreeView_GetSelection(d->tree));
        if (n) reveal_in_explorer(n->path);
        break;
    }
    case CMD_FILES_TRASH:
        files_trash(d);
        break;
    }
}
