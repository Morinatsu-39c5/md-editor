/* webview.h — a small C wrapper around Microsoft Edge WebView2 (the preview). */
#ifndef MD_WIN_WEBVIEW_H
#define MD_WIN_WEBVIEW_H

#include <windows.h>

typedef struct WV WV;

typedef struct {
    void *ctx;
    /* the controller exists: navigate to the page now */
    void (*ready)(void *ctx);
    /* window.chrome.webview.postMessage(obj) from the page, as UTF-8 JSON */
    void (*message)(void *ctx, const char *json);
    /* a navigation finished (ok = it succeeded) */
    void (*loaded)(void *ctx, int ok);
    /* the page tried to go to another URL (a link, window.open, a form): it was
       stopped, and this decides what to do with the URL (UTF-8) */
    void (*navigate)(void *ctx, const char *url);
    /* a key with a modifier, or a function key, pressed while the page has the
       focus: return 1 when the app handled it */
    int (*key)(void *ctx, UINT vk, int down);
    /* the page got the keyboard focus */
    void (*focus)(void *ctx);
    /* the page's renderer process died */
    void (*crashed)(void *ctx);
    /* the browser zoom changed, e.g. with Ctrl+wheel: the new factor */
    void (*zoomed)(void *ctx, double factor);
} WVCallbacks;

/* Starts creating the shared browser environment (asynchronous). Returns 0 when
   WebView2 cannot be used at all (no runtime); `error` then describes why. */
int wv_init(const wchar_t *user_data_dir, wchar_t *error, size_t n);
/* 1 = environment ready, 0 = still starting, -1 = failed */
int wv_state(void);

WV *wv_new(HWND parent, const WVCallbacks *cb);
void wv_destroy(WV *w);
int wv_ok(WV *w); /* the controller has been created */
void wv_set_bounds(WV *w, RECT r);
void wv_show(WV *w, int visible);
void wv_focus(WV *w);
void wv_navigate(WV *w, const wchar_t *url);
void wv_eval(WV *w, const char *js_utf8);
/* Runs the script and hands its result (JSON, UTF-8; NULL on failure) to `done`. */
void wv_eval_cb(WV *w, const char *js_utf8, void (*done)(void *ctx, const char *json), void *ctx);
/* 0 = follow the system, 1 = light, 2 = dark */
void wv_color_scheme(WV *w, int scheme);
/* page zoom, 1.0 = 100 % */
void wv_zoom(WV *w, double factor);
void wv_background(WV *w, COLORREF c);
/* Prints the page to a PDF file (asynchronous); `done(ctx, ok)` afterwards. */
int wv_print_pdf(WV *w, const wchar_t *path, double margin_inches, void (*done)(void *ctx, int ok), void *ctx);
/* The print dialog: the browser's (with a preview; the page must be visible) or the system's. */
int wv_print_ui(WV *w, int system_dialog);

#endif
