/* webview.c — WebView2 from C: one shared environment, one controller per
 * window. COM callbacks are small heap objects with hand-written vtables. */
#define COBJMACROS
#include "webview.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "WebView2.h"

struct WV {
    HWND parent;
    WVCallbacks cb;
    ICoreWebView2Controller *ctrl;
    ICoreWebView2 *web;
    RECT bounds;
    int visible, dead, pending_scheme;
    COREWEBVIEW2_COLOR bg;
    int has_bg;
    double zoom;
    wchar_t *pending_url;
    wchar_t *allow; /* the page we navigate to ourselves */
    WV *next_pending;
};

static ICoreWebView2Environment *g_env;
static int g_state; /* 0 starting, 1 ready, -1 failed */
static WV *g_pending;

/* ---- UTF-8 / UTF-16 ---- */

static wchar_t *wide(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = malloc(sizeof *w * (size_t)(n > 0 ? n : 1));
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    else w[0] = 0;
    return w;
}

static char *utf8(const wchar_t *w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = malloc((size_t)(n > 0 ? n : 1));
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
    else s[0] = 0;
    return s;
}

/* ---- generic COM handler object ---- */

typedef struct {
    void *lpVtbl;
    LONG ref;
    WV *wv;
    void *fn;
    void *ctx;
} Handler;

static HRESULT STDMETHODCALLTYPE h_qi(void *self, REFIID riid, void **out) {
    (void)riid;
    *out = self;
    InterlockedIncrement(&((Handler *)self)->ref);
    return S_OK;
}
static ULONG STDMETHODCALLTYPE h_addref(void *self) { return (ULONG)InterlockedIncrement(&((Handler *)self)->ref); }
static ULONG STDMETHODCALLTYPE h_release(void *self) {
    LONG r = InterlockedDecrement(&((Handler *)self)->ref);
    if (!r) free(self);
    return (ULONG)r;
}

static void *handler(const void *vtbl, WV *wv, void *fn, void *ctx) {
    Handler *h = calloc(1, sizeof *h);
    h->lpVtbl = (void *)vtbl;
    h->ref = 1;
    h->wv = wv;
    h->fn = fn;
    h->ctx = ctx;
    return h;
}

#define VT(type, invoke) \
    static type##Vtbl invoke##_vt = {(void *)h_qi, (void *)h_addref, (void *)h_release, invoke}

/* ---- events ---- */

static HRESULT STDMETHODCALLTYPE on_message(ICoreWebView2WebMessageReceivedEventHandler *self, ICoreWebView2 *sender,
                                            ICoreWebView2WebMessageReceivedEventArgs *args) {
    WV *w = ((Handler *)self)->wv;
    LPWSTR json = NULL;
    if (w->dead || !w->cb.message) return S_OK;
    if (SUCCEEDED(ICoreWebView2WebMessageReceivedEventArgs_get_WebMessageAsJson(args, &json)) && json) {
        char *u = utf8(json);
        CoTaskMemFree(json);
        w->cb.message(w->cb.ctx, u);
        free(u);
    }
    return S_OK;
}
VT(ICoreWebView2WebMessageReceivedEventHandler, on_message);

static HRESULT STDMETHODCALLTYPE on_nav_done(ICoreWebView2NavigationCompletedEventHandler *self, ICoreWebView2 *sender,
                                             ICoreWebView2NavigationCompletedEventArgs *args) {
    WV *w = ((Handler *)self)->wv;
    BOOL ok = FALSE;
    ICoreWebView2NavigationCompletedEventArgs_get_IsSuccess(args, &ok);
    if (!w->dead && w->cb.loaded) w->cb.loaded(w->cb.ctx, ok);
    return S_OK;
}
VT(ICoreWebView2NavigationCompletedEventHandler, on_nav_done);

/* Only the preview page itself may load; anything else is a link. */
static HRESULT STDMETHODCALLTYPE on_nav_start(ICoreWebView2NavigationStartingEventHandler *self, ICoreWebView2 *sender,
                                              ICoreWebView2NavigationStartingEventArgs *args) {
    WV *w = ((Handler *)self)->wv;
    LPWSTR uri = NULL;
    if (FAILED(ICoreWebView2NavigationStartingEventArgs_get_Uri(args, &uri)) || !uri) return S_OK;
    if (!w->allow || _wcsicmp(uri, w->allow) != 0) {
        ICoreWebView2NavigationStartingEventArgs_put_Cancel(args, TRUE);
        if (!w->dead && w->cb.navigate && _wcsnicmp(uri, L"about:", 6) != 0) {
            char *u = utf8(uri);
            w->cb.navigate(w->cb.ctx, u);
            free(u);
        }
    }
    CoTaskMemFree(uri);
    return S_OK;
}
VT(ICoreWebView2NavigationStartingEventHandler, on_nav_start);

static HRESULT STDMETHODCALLTYPE on_new_window(ICoreWebView2NewWindowRequestedEventHandler *self, ICoreWebView2 *sender,
                                               ICoreWebView2NewWindowRequestedEventArgs *args) {
    WV *w = ((Handler *)self)->wv;
    LPWSTR uri = NULL;
    ICoreWebView2NewWindowRequestedEventArgs_put_Handled(args, TRUE);
    if (SUCCEEDED(ICoreWebView2NewWindowRequestedEventArgs_get_Uri(args, &uri)) && uri) {
        if (!w->dead && w->cb.navigate) {
            char *u = utf8(uri);
            w->cb.navigate(w->cb.ctx, u);
            free(u);
        }
        CoTaskMemFree(uri);
    }
    return S_OK;
}
VT(ICoreWebView2NewWindowRequestedEventHandler, on_new_window);

static HRESULT STDMETHODCALLTYPE on_crash(ICoreWebView2ProcessFailedEventHandler *self, ICoreWebView2 *sender,
                                          ICoreWebView2ProcessFailedEventArgs *args) {
    WV *w = ((Handler *)self)->wv;
    COREWEBVIEW2_PROCESS_FAILED_KIND kind;
    if (SUCCEEDED(ICoreWebView2ProcessFailedEventArgs_get_ProcessFailedKind(args, &kind)) && !w->dead && w->cb.crashed &&
        (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED ||
         kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_UNRESPONSIVE ||
         kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED))
        w->cb.crashed(w->cb.ctx);
    return S_OK;
}
VT(ICoreWebView2ProcessFailedEventHandler, on_crash);

static HRESULT STDMETHODCALLTYPE on_key(ICoreWebView2AcceleratorKeyPressedEventHandler *self, ICoreWebView2Controller *sender,
                                        ICoreWebView2AcceleratorKeyPressedEventArgs *args) {
    WV *w = ((Handler *)self)->wv;
    COREWEBVIEW2_KEY_EVENT_KIND kind;
    UINT vk = 0;
    if (w->dead || !w->cb.key) return S_OK;
    ICoreWebView2AcceleratorKeyPressedEventArgs_get_KeyEventKind(args, &kind);
    ICoreWebView2AcceleratorKeyPressedEventArgs_get_VirtualKey(args, &vk);
    int down = kind == COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN || kind == COREWEBVIEW2_KEY_EVENT_KIND_SYSTEM_KEY_DOWN;
    if (w->cb.key(w->cb.ctx, vk, down)) ICoreWebView2AcceleratorKeyPressedEventArgs_put_Handled(args, TRUE);
    return S_OK;
}
VT(ICoreWebView2AcceleratorKeyPressedEventHandler, on_key);

static HRESULT STDMETHODCALLTYPE on_focus(ICoreWebView2FocusChangedEventHandler *self, ICoreWebView2Controller *sender, IUnknown *args) {
    WV *w = ((Handler *)self)->wv;
    if (!w->dead && w->cb.focus) w->cb.focus(w->cb.ctx);
    return S_OK;
}
VT(ICoreWebView2FocusChangedEventHandler, on_focus);

static HRESULT STDMETHODCALLTYPE on_zoom(ICoreWebView2ZoomFactorChangedEventHandler *self, ICoreWebView2Controller *sender, IUnknown *args) {
    WV *w = ((Handler *)self)->wv;
    double z = 1.0;
    if (w->dead || FAILED(ICoreWebView2Controller_get_ZoomFactor(sender, &z))) return S_OK;
    if (z > w->zoom - 0.001 && z < w->zoom + 0.001) return S_OK; /* our own change */
    w->zoom = z;
    if (w->cb.zoomed) w->cb.zoomed(w->cb.ctx, z);
    return S_OK;
}
VT(ICoreWebView2ZoomFactorChangedEventHandler, on_zoom);

/* ---- creation ---- */

static void apply_scheme(WV *w);

static HRESULT STDMETHODCALLTYPE on_controller(ICoreWebView2CreateCoreWebView2ControllerCompletedHandler *self, HRESULT hr,
                                               ICoreWebView2Controller *ctrl) {
    WV *w = ((Handler *)self)->wv;
    if (w->dead) {
        if (SUCCEEDED(hr) && ctrl) ICoreWebView2Controller_Close(ctrl);
        free(w->pending_url);
        free(w->allow);
        free(w);
        return S_OK;
    }
    if (FAILED(hr) || !ctrl) return S_OK;
    ICoreWebView2Controller_AddRef(ctrl);
    w->ctrl = ctrl;
    ICoreWebView2Controller_get_CoreWebView2(ctrl, &w->web);

    ICoreWebView2Settings *s = NULL;
    if (SUCCEEDED(ICoreWebView2_get_Settings(w->web, &s)) && s) {
        ICoreWebView2Settings_put_IsStatusBarEnabled(s, FALSE);
        ICoreWebView2Settings_put_IsZoomControlEnabled(s, TRUE); /* Ctrl+wheel is reported back by on_zoom. */
        ICoreWebView2Settings_put_AreDefaultContextMenusEnabled(s, TRUE);
        ICoreWebView2Settings3 *s3 = NULL;
        if (SUCCEEDED(ICoreWebView2Settings_QueryInterface(s, &IID_ICoreWebView2Settings3, (void **)&s3)) && s3) {
            ICoreWebView2Settings3_put_AreBrowserAcceleratorKeysEnabled(s3, FALSE);
            ICoreWebView2Settings3_Release(s3);
        }
        ICoreWebView2Settings_Release(s);
    }
    EventRegistrationToken tok;
    void *h;
    h = handler(&on_message_vt, w, NULL, NULL);
    ICoreWebView2_add_WebMessageReceived(w->web, h, &tok);
    h_release(h);
    h = handler(&on_nav_done_vt, w, NULL, NULL);
    ICoreWebView2_add_NavigationCompleted(w->web, h, &tok);
    h_release(h);
    h = handler(&on_nav_start_vt, w, NULL, NULL);
    ICoreWebView2_add_NavigationStarting(w->web, h, &tok);
    h_release(h);
    h = handler(&on_new_window_vt, w, NULL, NULL);
    ICoreWebView2_add_NewWindowRequested(w->web, h, &tok);
    h_release(h);
    h = handler(&on_crash_vt, w, NULL, NULL);
    ICoreWebView2_add_ProcessFailed(w->web, h, &tok);
    h_release(h);
    h = handler(&on_key_vt, w, NULL, NULL);
    ICoreWebView2Controller_add_AcceleratorKeyPressed(ctrl, h, &tok);
    h_release(h);
    h = handler(&on_focus_vt, w, NULL, NULL);
    ICoreWebView2Controller_add_GotFocus(ctrl, h, &tok);
    h_release(h);
    if (w->zoom > 0) ICoreWebView2Controller_put_ZoomFactor(ctrl, w->zoom);
    else w->zoom = 1.0;
    h = handler(&on_zoom_vt, w, NULL, NULL);
    ICoreWebView2Controller_add_ZoomFactorChanged(ctrl, h, &tok);
    h_release(h);

    if (w->has_bg) wv_background(w, RGB(w->bg.R, w->bg.G, w->bg.B));
    apply_scheme(w);
    ICoreWebView2Controller_put_Bounds(ctrl, w->bounds);
    ICoreWebView2Controller_put_IsVisible(ctrl, w->visible);
    if (w->cb.ready) w->cb.ready(w->cb.ctx);
    if (w->pending_url) {
        ICoreWebView2_Navigate(w->web, w->pending_url);
        free(w->pending_url);
        w->pending_url = NULL;
    }
    return S_OK;
}
VT(ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, on_controller);

static void create_controller(WV *w) {
    void *h = handler(&on_controller_vt, w, NULL, NULL);
    if (FAILED(ICoreWebView2Environment_CreateCoreWebView2Controller(g_env, w->parent, h))) {
        /* nothing will call back: treat it as a page that never loads */
    }
    h_release(h);
}

static HRESULT STDMETHODCALLTYPE on_env(ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *self, HRESULT hr,
                                        ICoreWebView2Environment *env) {
    if (FAILED(hr) || !env) {
        g_state = -1;
        return S_OK;
    }
    ICoreWebView2Environment_AddRef(env);
    g_env = env;
    g_state = 1;
    while (g_pending) {
        WV *w = g_pending;
        g_pending = w->next_pending;
        if (w->dead) {
            free(w->pending_url);
            free(w);
        } else {
            create_controller(w);
        }
    }
    return S_OK;
}
VT(ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, on_env);

int wv_init(const wchar_t *dir, wchar_t *error, size_t n) {
    LPWSTR ver = NULL;
    if (FAILED(GetAvailableCoreWebView2BrowserVersionString(NULL, &ver)) || !ver) {
        g_state = -1;
        if (n) swprintf(error, n, L"Microsoft Edge WebView2 Runtime");
        return 0;
    }
    CoTaskMemFree(ver);
    void *h = handler(&on_env_vt, NULL, NULL, NULL);
    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(NULL, dir, NULL, h);
    h_release(h);
    if (FAILED(hr)) {
        g_state = -1;
        if (n) swprintf(error, n, L"WebView2 (0x%08lx)", (unsigned long)hr);
        return 0;
    }
    return 1;
}

int wv_state(void) { return g_state; }

WV *wv_new(HWND parent, const WVCallbacks *cb) {
    if (g_state < 0) return NULL;
    WV *w = calloc(1, sizeof *w);
    w->parent = parent;
    w->cb = *cb;
    w->visible = 1;
    if (g_state == 1) create_controller(w);
    else {
        w->next_pending = g_pending;
        g_pending = w;
    }
    return w;
}

void wv_destroy(WV *w) {
    if (!w) return;
    if (!w->ctrl) { /* still being created: freed by the completion callback */
        w->dead = 1;
        return;
    }
    w->dead = 1;
    ICoreWebView2Controller_Close(w->ctrl);
    if (w->web) ICoreWebView2_Release(w->web);
    ICoreWebView2Controller_Release(w->ctrl);
    free(w->pending_url);
    free(w->allow);
    free(w);
}

int wv_ok(WV *w) { return w && w->web; }

void wv_set_bounds(WV *w, RECT r) {
    if (!w) return;
    w->bounds = r;
    if (w->ctrl) ICoreWebView2Controller_put_Bounds(w->ctrl, r);
}

void wv_show(WV *w, int visible) {
    if (!w) return;
    w->visible = visible;
    if (w->ctrl) ICoreWebView2Controller_put_IsVisible(w->ctrl, visible);
}

void wv_focus(WV *w) {
    if (w && w->ctrl) ICoreWebView2Controller_MoveFocus(w->ctrl, COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}

void wv_navigate(WV *w, const wchar_t *url) {
    if (!w) return;
    free(w->allow);
    w->allow = _wcsdup(url);
    if (w->web) {
        ICoreWebView2_Navigate(w->web, url);
        return;
    }
    free(w->pending_url);
    w->pending_url = _wcsdup(url);
}

static HRESULT STDMETHODCALLTYPE on_script(ICoreWebView2ExecuteScriptCompletedHandler *self, HRESULT hr, LPCWSTR json) {
    Handler *h = (Handler *)self;
    void (*done)(void *, const char *) = (void (*)(void *, const char *))h->fn;
    if (!done) return S_OK;
    if (FAILED(hr) || !json) {
        done(h->ctx, NULL);
        return S_OK;
    }
    char *u = utf8(json);
    done(h->ctx, u);
    free(u);
    return S_OK;
}
VT(ICoreWebView2ExecuteScriptCompletedHandler, on_script);

void wv_eval_cb(WV *w, const char *js, void (*done)(void *ctx, const char *json), void *ctx) {
    if (!w || !w->web || w->dead) {
        if (done) done(ctx, NULL);
        return;
    }
    wchar_t *s = wide(js);
    void *h = handler(&on_script_vt, w, (void *)done, ctx);
    if (FAILED(ICoreWebView2_ExecuteScript(w->web, s, h)) && done) done(ctx, NULL);
    h_release(h);
    free(s);
}

void wv_eval(WV *w, const char *js) {
    if (!w || !w->web || w->dead) return;
    wchar_t *s = wide(js);
    void *h = handler(&on_script_vt, w, NULL, NULL); /* the handler is required */
    ICoreWebView2_ExecuteScript(w->web, s, h);
    h_release(h);
    free(s);
}

static void apply_scheme(WV *w) {
    if (!w->web) return;
    ICoreWebView2_13 *w13 = NULL;
    if (FAILED(ICoreWebView2_QueryInterface(w->web, &IID_ICoreWebView2_13, (void **)&w13)) || !w13) return;
    ICoreWebView2Profile *p = NULL;
    if (SUCCEEDED(ICoreWebView2_13_get_Profile(w13, &p)) && p) {
        COREWEBVIEW2_PREFERRED_COLOR_SCHEME s = w->pending_scheme == 1   ? COREWEBVIEW2_PREFERRED_COLOR_SCHEME_LIGHT
                                                : w->pending_scheme == 2 ? COREWEBVIEW2_PREFERRED_COLOR_SCHEME_DARK
                                                                         : COREWEBVIEW2_PREFERRED_COLOR_SCHEME_AUTO;
        ICoreWebView2Profile_put_PreferredColorScheme(p, s);
        ICoreWebView2Profile_Release(p);
    }
    ICoreWebView2_13_Release(w13);
}

void wv_color_scheme(WV *w, int scheme) {
    if (!w) return;
    w->pending_scheme = scheme;
    apply_scheme(w);
}

void wv_zoom(WV *w, double factor) {
    if (!w) return;
    w->zoom = factor;
    if (w->ctrl) ICoreWebView2Controller_put_ZoomFactor(w->ctrl, factor);
}

void wv_background(WV *w, COLORREF c) {
    if (!w) return;
    w->bg = (COREWEBVIEW2_COLOR){255, GetRValue(c), GetGValue(c), GetBValue(c)};
    w->has_bg = 1;
    if (!w->ctrl) return;
    ICoreWebView2Controller2 *c2 = NULL;
    if (SUCCEEDED(ICoreWebView2Controller_QueryInterface(w->ctrl, &IID_ICoreWebView2Controller2, (void **)&c2)) && c2) {
        ICoreWebView2Controller2_put_DefaultBackgroundColor(c2, w->bg);
        ICoreWebView2Controller2_Release(c2);
    }
}

static HRESULT STDMETHODCALLTYPE on_pdf(ICoreWebView2PrintToPdfCompletedHandler *self, HRESULT hr, BOOL ok) {
    Handler *h = (Handler *)self;
    void (*done)(void *, int) = (void (*)(void *, int))h->fn;
    if (done) done(h->ctx, SUCCEEDED(hr) && ok);
    return S_OK;
}
VT(ICoreWebView2PrintToPdfCompletedHandler, on_pdf);

int wv_print_pdf(WV *w, const wchar_t *path, double margin, void (*done)(void *ctx, int ok), void *ctx) {
    if (!w || !w->web) return 0;
    ICoreWebView2_7 *w7 = NULL;
    if (FAILED(ICoreWebView2_QueryInterface(w->web, &IID_ICoreWebView2_7, (void **)&w7)) || !w7) return 0;
    ICoreWebView2PrintSettings *ps = NULL;
    ICoreWebView2Environment6 *e6 = NULL;
    if (SUCCEEDED(ICoreWebView2Environment_QueryInterface(g_env, &IID_ICoreWebView2Environment6, (void **)&e6)) && e6) {
        if (SUCCEEDED(ICoreWebView2Environment6_CreatePrintSettings(e6, &ps)) && ps) {
            ICoreWebView2PrintSettings_put_ShouldPrintHeaderAndFooter(ps, FALSE);
            ICoreWebView2PrintSettings_put_ShouldPrintBackgrounds(ps, TRUE);
            ICoreWebView2PrintSettings_put_MarginTop(ps, margin);
            ICoreWebView2PrintSettings_put_MarginBottom(ps, margin);
            ICoreWebView2PrintSettings_put_MarginLeft(ps, margin);
            ICoreWebView2PrintSettings_put_MarginRight(ps, margin);
        }
        ICoreWebView2Environment6_Release(e6);
    }
    void *h = handler(&on_pdf_vt, w, (void *)done, ctx);
    HRESULT hr = ICoreWebView2_7_PrintToPdf(w7, path, ps, h);
    h_release(h);
    if (ps) ICoreWebView2PrintSettings_Release(ps);
    ICoreWebView2_7_Release(w7);
    return SUCCEEDED(hr);
}

int wv_print_ui(WV *w, int system_dialog) {
    if (!w || !w->web) return 0;
    ICoreWebView2_16 *w16 = NULL;
    if (FAILED(ICoreWebView2_QueryInterface(w->web, &IID_ICoreWebView2_16, (void **)&w16)) || !w16) return 0;
    HRESULT hr = ICoreWebView2_16_ShowPrintUI(w16, system_dialog ? COREWEBVIEW2_PRINT_DIALOG_KIND_SYSTEM : COREWEBVIEW2_PRINT_DIALOG_KIND_BROWSER);
    ICoreWebView2_16_Release(w16);
    return SUCCEEDED(hr);
}
