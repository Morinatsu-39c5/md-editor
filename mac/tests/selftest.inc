/* selftest.inc — automated UI self-test, compiled into app.c only with -DMD_SELFTEST.
 * Run: make selftest   (writes build/selftest/report.txt and PNG snapshots) */
#include <dispatch/dispatch.h>
#include <dlfcn.h>

static char g_st_dir[1024];
static FILE *g_st_report;
static int g_st_fail;

static int doc_alive(Doc *d) {
    for (Doc *x = g_docs; x; x = x->next)
        if (x == d) return 1;
    return 0;
}

#define ST_CHECK(cond, ...)                                    \
    do {                                                       \
        int ok_ = !!(cond);                                    \
        if (!ok_) g_st_fail++;                                 \
        fprintf(g_st_report, ok_ ? "PASS  " : "FAIL  ");       \
        fprintf(g_st_report, __VA_ARGS__);                     \
        fputc('\n', g_st_report);                              \
        fflush(g_st_report);                                   \
    } while (0)

static void st_after(double secs, void (^blk)(void)) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(secs * 1e9)), dispatch_get_main_queue(), blk);
}

static void st_write_image(id img, const char *name) {
    if (!img) return;
    id rep = send1(C("NSBitmapImageRep"), "imageRepWithData:", send(img, "TIFFRepresentation"));
    id png = MSG(id, unsigned long, id)(rep, S("representationUsingType:properties:"), 4, send(C("NSDictionary"), "dictionary"));
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", g_st_dir, name);
    MSG(BOOL, id, BOOL)(png, S("writeToFile:atomically:"), NSS(path), YES);
}

/* Capture our own window (composited, incl. the web view). */
static void st_snapshot_window(Doc *d, const char *name) {
    typedef CGImageRef (*Fn)(CGRect, uint32_t, uint32_t, uint32_t);
    Fn fn = (Fn)dlsym(RTLD_DEFAULT, "CGWindowListCreateImage");
    if (!fn) return;
    uint32_t wid = (uint32_t)getL(d->window, "windowNumber");
    CGImageRef cg = fn(CGRectNull, 1 << 3 /* IncludingWindow */, wid, 1 << 0 /* BoundsIgnoreFraming */);
    if (!cg) return;
    id img = MSG(id, CGImageRef, CGSize)(send(C("NSImage"), "alloc"), S("initWithCGImage:size:"), cg, (CGSize){0, 0});
    st_write_image(img, name);
    release(img);
    CGImageRelease(cg);
}

static void st_js(Doc *d, const char *js, void (^done)(const char *)) {
    void (^h)(id, id) = ^(id result, id err) {
        id desc = result ? send(result, "description") : (err ? send(err, "localizedDescription") : nil);
        done(desc ? UTF8(desc) : "(nil)");
    };
    MSG(void, id, void *)(d->web, S("evaluateJavaScript:completionHandler:"), NSS(js), (void *)h);
}

static const char *st_text(Doc *d) { return UTF8(text_of(d)); }

static void st_finish(void) {
    fprintf(g_st_report, "\n%s (%d failures)\n", g_st_fail ? "SELFTEST FAILED" : "SELFTEST OK", g_st_fail);
    fclose(g_st_report);
    for (Doc *d = g_docs; d; d = d->next) d->dirty = 0;
    send1(NSApp, "terminate:", nil);
}

static id st_mouse(unsigned long type, Doc *d, CGPoint winpt) {
    double ts = getD(send(C("NSProcessInfo"), "processInfo"), "systemUptime");
    return MSG(id, unsigned long, CGPoint, unsigned long, double, long, id, long, long, float)(
        C("NSEvent"), S("mouseEventWithType:location:modifierFlags:timestamp:windowNumber:context:eventNumber:clickCount:pressure:"),
        type, winpt, 0, ts, getL(d->window, "windowNumber"), nil, 0, 1, 1.0f);
}

static CGPoint st_row_point_in(id table, long row) {
    CGRect r = MSG_STRET(CGRect, long)(table, S("rectOfRow:"), row);
    CGPoint p = {CGRectGetMidX(r), CGRectGetMidY(r)};
    return MSG(CGPoint, CGPoint, id)(table, S("convertPoint:toView:"), p, nil);
}

static CGPoint st_row_point(Doc *d, long row) { return st_row_point_in(d->table, row); }

/* A real mouse click (down + queued up) on a row of a sidebar table. */
static void st_click_row(Doc *d, id table, long row) {
    id content = send(d->window, "contentView");
    send(content, "layoutSubtreeIfNeeded");
    CGPoint wp = st_row_point_in(table, row);
    id hit = MSG(id, CGPoint)(send(content, "superview"), S("hitTest:"), wp);
    if (!hit || !MSG(BOOL, id)(hit, S("isDescendantOf:"), table)) {
        ST_CHECK(0, "hit test missed row %ld at (%.1f, %.1f): %s", row, wp.x, wp.y, hit ? object_getClassName(hit) : "nil");
        return;
    }
    /* Deliver both events via AppKit so currentEvent and tracking agree. */
    id down = st_mouse(1, d, wp), up = st_mouse(2, d, wp);
    MSG(void, id, BOOL)(NSApp, S("postEvent:atStart:"), up, YES);
    MSG(void, id, BOOL)(NSApp, S("postEvent:atStart:"), down, YES);
}

static double st_outline_position(Doc *d) {
    CGRect viewport = getRect(send(d->table, "enclosingScrollView"), "documentVisibleRect");
    CGRect row = MSG_STRET(CGRect, long)(d->table, S("rectOfRow:"), d->head_rs.active);
    return (CGRectGetMidY(row) - CGRectGetMinY(viewport)) / CGRectGetHeight(viewport);
}

static void st_check_outline_click(Doc *d, long row, void (^done)(void));

/* Outline: no focus ring, real clicks, hover, and following editor / preview scrolls. */
static void st_outline_tests(Doc *d, void (^done)(void)) {
    send1(NSApp, "setAppearance:", send1(C("NSAppearance"), "appearanceNamed:", NSS("NSAppearanceNameAqua")));
    send1(d->window, "makeKeyAndOrderFront:", nil);
    d->outline = 1;
    set_mode(d, MODE_SPLIT);
    ST_CHECK(getL(d->table, "focusRingType") == 1 && getB(d->table, "refusesFirstResponder"),
             "outline: no focus ring and never takes keyboard focus");

    Doc *long_doc = doc_new(1);
    Buf long_text;
    buf_init(&long_text);
    for (int i = 1; i <= 100; i++) buf_printf(&long_text, "## Section %d\n\nParagraph.\n\n", i);
    set_text(long_doc, NSS(buf_cstr(&long_text)));
    buf_free(&long_text);
    long_doc->outline = 1;
    set_mode(long_doc, MODE_SPLIT);
    go_to_line(long_doc, long_doc->heads[44].line);
    double fraction = st_outline_position(long_doc);
    ST_CHECK(fabs(fraction - 0.618) < 0.01, "outline anchors a middle row at 61.8%% (%.3f, top=%.2f)",
             fraction, handoff_line(long_doc));
    long_doc->outline = 0;
    apply_layout(long_doc);
    long_doc->outline = 1;
    apply_layout(long_doc);
    fraction = st_outline_position(long_doc);
    ST_CHECK(long_doc->head_rs.active == 44 && fabs(fraction - 0.618) < 0.01,
             "reopened outline restores the selected row at 61.8%% (%.3f, active=%d, top=%.2f)",
             fraction, long_doc->head_rs.active, handoff_line(long_doc));
    long_doc->dirty = 0;
    send(long_doc->window, "close");
    send1(d->window, "makeKeyAndOrderFront:", nil);
    send(send(d->window, "contentView"), "layoutSubtreeIfNeeded");
    go_to_line(d, d->heads[5].line);
    ST_CHECK(d->head_rs.active == 5, "outline follows editor scroll (active=%d)", d->head_rs.active);

    long row = 8;
    st_click_row(d, d->table, row);
    st_after(0.4, ^{ st_check_outline_click(d, row, done); });
}

static void st_check_outline_click(Doc *d, long row, void (^done)(void)) {
    ST_CHECK(d->head_rs.active == row, "real click highlights row %ld (active=%d)", row, d->head_rs.active);
    ST_CHECK(sel_range(d).location == doc_line_start(d, d->heads[row].line), "click moves the caret to that heading");
    ST_CHECK(send(d->window, "firstResponder") == d->tv, "editor keeps keyboard focus after the click");
    ST_CHECK(d->head_rs.pressed == -1, "pressed state cleared after mouse-up");

    CGPoint hp = st_row_point(d, 3);
    send1(d->table, "mouseMoved:", st_mouse(5 /* mouse moved */, d, hp));
    ST_CHECK(d->head_rs.hover == 3, "hover tracks the row under the mouse (hover=%d)", d->head_rs.hover);
    st_after(0.6, ^{
        st_snapshot_window(d, "6-outline-hover-active.png");
        send1(d->table, "mouseExited:", st_mouse(5, d, hp));
        ST_CHECK(d->head_rs.hover == -1, "hover cleared when the mouse leaves");

        set_mode(d, MODE_PREVIEW);
        st_after(0.6, ^{
            int target = d->nheads - 4;
            char js[160];
            snprintf(js, sizeof js, "document.querySelector('#content [data-line=\"%d\"]').scrollIntoView()", d->heads[target].line);
            run_js(d, js);
            st_after(0.8, ^{
                ST_CHECK(d->head_rs.active == target, "outline follows a preview scroll (active=%d, want %d)", d->head_rs.active, target);
                st_snapshot_window(d, "7-preview-follow.png");
                done();
            });
        });
    });
}

static void st_write(const char *root, const char *rel, const char *text) {
    char p[2048];
    snprintf(p, sizeof p, "%s/%s", root, rel);
    char dir[2048];
    snprintf(dir, sizeof dir, "%s", p);
    *strrchr(dir, '/') = 0;
    char cmd[4200];
    snprintf(cmd, sizeof cmd, "mkdir -p '%s'", dir);
    system(cmd);
    if (text) write_file(p, text, strlen(text));
}

static FNode *st_find(FNode *n, const char *name) {
    for (int i = 0; n && i < n->nkids; i++)
        if (!strcmp(n->kids[i]->name, name)) return n->kids[i];
    return NULL;
}

static void st_names(FNode *n, char *out, size_t sz) {
    out[0] = 0;
    for (int i = 0; n && i < n->nkids; i++) {
        strlcat(out, n->kids[i]->name, sz);
        if (i < n->nkids - 1) strlcat(out, ",", sz);
    }
}

static int st_ends(id path, const char *suffix) {
    const char *p = UTF8(path);
    size_t a = strlen(p), b = strlen(suffix);
    return path && a >= b && !strcmp(p + a - b, suffix);
}

/* Folder / explorer: scanning rules, ordering, clicks, live updates, file actions. */
static void st_folder_tests(void (^done)(void)) {
    static char ws[1200];
    char cmd[1300];
    snprintf(ws, sizeof ws, "%s/ws", g_st_dir);
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", ws);
    system(cmd);
    st_write(ws, "README.md", "# 项目说明\n\n见 [笔记](notes/b.md)。\n");
    st_write(ws, "a.md", "# A\n\n## A1\n");
    st_write(ws, "notes/b.md", "# B\n");
    st_write(ws, "notes/2-第二.md", "# 2\n");
    st_write(ws, "notes/10-第十.md", "# 10\n");
    st_write(ws, "notes/deep/c.md", "# C\n");
    st_write(ws, "ダウン/d.md", "# D\n");
    st_write(ws, "images/x.png", "png");
    st_write(ws, "empty/", NULL);
    st_write(ws, ".hidden/h.md", "# H\n");
    st_write(ws, "node_modules/pkg/readme.md", "# pkg\n");

    open_folder(ws);
    Doc *f = g_docs;
    set_mode(f, MODE_SPLIT);
    char names[512];
    st_names(f->root, names, sizeof names);
    ST_CHECK(f->folder && !strcmp(names, "empty,notes,ダウン,a.md,README.md"),
             "folder tree: md-only, hidden/images/node_modules skipped, folders first: %s", names);
    st_names(st_find(f->root, "notes"), names, sizeof names);
    ST_CHECK(!strcmp(names, "deep,2-第二.md,10-第十.md,b.md"), "natural sort inside folders: %s", names);
    ST_CHECK(st_ends(f->path, "/README.md"), "README opened automatically: %s", UTF8(f->path));
    ST_CHECK(acount(send(f->side_split, "subviews")) == 2, "sidebar shows explorer above the outline");
    ST_CHECK(f->nheads == 1 && !strcmp(f->heads[0].text, "项目说明"), "outline shows the opened file's headings");

    FNode *notes = st_find(f->root, "notes");
    st_click_row(f, f->tree, MSG(long, id)(f->tree, S("rowForItem:"), notes->item));
    st_after(0.4, ^{
    ST_CHECK(is_expanded(f, notes), "clicking a folder expands it");
    FNode *a = st_find(f->root, "a.md");
    st_click_row(f, f->tree, MSG(long, id)(f->tree, S("rowForItem:"), a->item));
    st_after(0.4, ^{
    ST_CHECK(st_ends(f->path, "/a.md") && f->nheads == 2, "clicking a file opens it in the same window: %s", UTF8(f->path));
    ST_CHECK(send(f->window, "firstResponder") == f->tv, "editor keeps focus after clicking the tree (%s)",
             object_getClassName(send(f->window, "firstResponder")));
    ST_CHECK(f->file_rs.pressed == -1, "tree pressed state cleared");

    st_write(ws, "notes/新笔记.md", "# new\n");
    st_after(1.5, ^{
        ST_CHECK(st_find(st_find(f->root, "notes"), "新笔记.md") != NULL, "file created outside the app appears (FSEvents)");
        ST_CHECK(is_expanded(f, st_find(f->root, "notes")), "expanded folders stay expanded after a rescan");

        ST_CHECK(fs_rename(f, st_find(f->root, "a.md"), "alpha.md") && st_ends(f->path, "/alpha.md"),
                 "renaming the open file updates the document path: %s", UTF8(f->path));
        char *np = fs_new_file(f, f->root->path, "日记");
        ST_CHECK(np && access(np, F_OK) == 0 && st_find(f->root, "日记.md"), "new file gets .md and shows in the tree");
        free(np);
        char *nd = fs_new_folder(f, f->root->path, "草稿");
        ST_CHECK(nd && st_find(f->root, "草稿"), "new empty folder is shown");
        free(nd);

        FNode *b = st_find(st_find(f->root, "notes"), "b.md");
        long brow = MSG(long, id)(f->tree, S("rowForItem:"), b->item);
        send1(f->tree, "mouseMoved:", st_mouse(5, f, st_row_point_in(f->tree, brow)));
        ST_CHECK(f->file_rs.hover == brow, "tree hover tracks the mouse");
        st_after(0.6, ^{
            st_snapshot_window(f, "8-folder.png");
            /* load a file while the editor pane is detached (preview-only), then show it again */
            set_mode(f, MODE_PREVIEW);
            st_after(0.4, ^{
                open_in_window(f, st_find(f->root, "README.md")->path);
                set_mode(f, MODE_SPLIT);
                st_after(0.6, ^{
                    st_snapshot_window(f, "9-reattached-editor.png");
                    done();
                });
            });
        });
    });
    });
    });
}

static double st_now(void) { return getD(send(C("NSProcessInfo"), "processInfo"), "systemUptime"); }

static double st_editor_top(Doc *d) {
    double f;
    long t;
    int b;
    return (double)editor_top_line(d, 0, &f, &t, &b) + f;
}

/* Select the nth occurrence of `word` inside the preview block of source line `line`. */
static void st_select(Doc *d, long line, const char *word, int nth) {
    char js[1024];
    snprintf(js, sizeof js,
             "(function(){var el=document.querySelector('#content [data-line=\"%ld\"]');"
             "var w=document.createTreeWalker(el,NodeFilter.SHOW_TEXT),n,seen=0;"
             "while((n=w.nextNode())){var i=-1;while((i=n.data.indexOf(\"%s\",i+1))!==-1){if(seen++===%d){"
             "var r=document.createRange();r.setStart(n,i);r.setEnd(n,i+\"%s\".length);"
             "var s=window.getSelection();s.removeAllRanges();s.addRange(r);return true;}}}return false;})()",
             line, word, nth, word);
    run_js(d, js);
}

/* Reading mode: B / I / S act on the text selected in the preview. */
static void st_preview_format_tests(void (^next)(void)) {
    Doc *e = doc_new(1);
    set_text(e, NSS("第一段 apple banana apple\n\nsecond **bold** end\n\n- 列表项 one\n"));
    set_mode(e, MODE_PREVIEW);
    st_after(1.2, ^{
        st_select(e, 0, "apple", 1);
        ctrl_fmtBold(e->ctrl, S("fmtBold:"), nil);
        st_after(0.6, ^{
            ST_CHECK(!strncmp(st_text(e), "第一段 apple banana **apple**\n", strlen("第一段 apple banana **apple**\n")),
                     "reading mode: ⌘B bolds the 2nd 'apple' selected in the preview: %.40s", st_text(e));
            st_select(e, 2, "bold", 0);
            ctrl_fmtBold(e->ctrl, S("fmtBold:"), nil);
            st_after(0.6, ^{
                ST_CHECK(strstr(st_text(e), "\nsecond bold end\n") != NULL, "reading mode: ⌘B on bold text removes the bold");
                st_select(e, 0, "第一段", 0);
                ctrl_fmtItalic(e->ctrl, S("fmtItalic:"), nil);
                st_after(0.6, ^{
                    ST_CHECK(!strncmp(st_text(e), "*第一段* apple", strlen("*第一段* apple")), "reading mode: ⌘I on Chinese text: %.30s", st_text(e));
                    st_select(e, 4, "one", 0);
                    ctrl_fmtStrike(e->ctrl, S("fmtStrike:"), nil);
                    st_after(0.6, ^{
                        ST_CHECK(strstr(st_text(e), "- 列表项 ~~one~~") != NULL, "reading mode: strikethrough inside a list item");
                        run_js(e, "window.getSelection().removeAllRanges()");
                        char *before = strdup(st_text(e));
                        ctrl_fmtBold(e->ctrl, S("fmtBold:"), nil);
                        st_after(0.6, ^{
                            ST_CHECK(!strcmp(before, st_text(e)), "reading mode: no selection → text unchanged");
                            free(before);
                            e->dirty = 0;
                            send(e->window, "close");
                            next();
                        });
                    });
                });
            });
        });
    });
}

/* Cost of scroll sync on a large document. */
static void st_timing(void (^next)(void)) {
    Doc *b = doc_new(1);
    set_mode(b, MODE_SPLIT);
    char *sample = read_resource("sample", "md");
    Buf big;
    buf_init(&big);
    for (int i = 0; i < 42; i++) buf_puts(&big, sample);
    free(sample);
    set_text(b, NSS(buf_cstr(&big)));
    buf_free(&big);
    st_after(2.0, ^{
        double h = getRect(b->tv, "bounds").size.height;
        double t0 = st_now();
        for (int i = 0; i < 300; i++) MSG(void, CGPoint)(b->tv, S("scrollPoint:"), (CGPoint){0, i * (h - 800) / 300});
        double ms = (st_now() - t0) * 1000 / 300;
        ST_CHECK(ms < 5, "editor scroll step incl. sync on a %ld-line doc: %.2f ms", b->nls, ms);
        /* live window resize (the delegate calls AppKit makes while the user drags the edge) */
        {
            double mid = b->nls / 2.0;
            scroll_editor_to(b, mid, 0);
            double before = st_editor_top(b);
            CGRect f = getRect(b->window, "frame");
            ctrl_willStartLiveResize(b->ctrl, S("windowWillStartLiveResize:"), nil);
            double t1 = st_now(), worst = 0;
            for (int i = 0; i < 40; i++) {
                double t2 = st_now();
                CGRect g = f;
                g.size.width = f.size.width - 200 + (i % 2) * 200 - i * 3;
                MSG(void, CGRect, BOOL)(b->window, S("setFrame:display:"), g, YES);
                if (i % 6 == 5) ctrl_relayoutTimer(b->ctrl, S("relayoutTimer:"), nil); /* the 0.1 s re-wrap */
                double step = (st_now() - t2) * 1000;
                if (step > worst) worst = step;
            }
            double per = (st_now() - t1) * 1000 / 40;
            MSG(void, CGRect, BOOL)(b->window, S("setFrame:display:"), f, YES);
            double t3 = st_now();
            ctrl_didEndLiveResize(b->ctrl, S("windowDidEndLiveResize:"), nil);
            double end = (st_now() - t3) * 1000;
            double after = st_editor_top(b);
            ST_CHECK(per < 16, "live resize on a %ld-line doc: %.1f ms per step on average (slowest %.1f ms, final re-wrap %.1f ms)",
                     b->nls, per, worst, end);
            ST_CHECK(after > before - 1.5 && after < before + 1.5, "live resize keeps the same line at the top (%.1f → %.1f)", before, after);
        }
        st_js(b, "(function(){var t=performance.now();for(var i=0;i<300;i++)mdScrollToLine(i*16,5000);return ((performance.now()-t)/300).toFixed(3);})()",
              ^(const char *r) {
                  ST_CHECK(atof(r) < 1.0, "preview reposition per scroll step: %s ms", r);
                  b->dirty = 0;
                  send(b->window, "close");
                  next();
              });
    });
}

/* Split view: each pane follows the other; sidebar cells are centred. */
static void st_sync_tests(Doc *d, void (^next)(void)) {
    send1(d->window, "makeKeyAndOrderFront:", nil);
    d->outline = 1;
    set_mode(d, MODE_SPLIT);
    id cell = send(aget(send(d->table, "tableColumns"), 0), "dataCell");
    ST_CHECK(!strcmp(object_getClassName(cell), "MDCenteredCell"), "sidebar cells draw vertically centred");
    long L = d->heads[10].line;
    go_to_line(d, 0);
    st_after(0.6, ^{
        char js[300];
        snprintf(js, sizeof js,
                 "(function(){var el=document.querySelector('#content [data-line=\"%ld\"]');"
                 "window.scrollTo(0,el.getBoundingClientRect().top+window.scrollY-12);})()", L);
        run_js(d, js); /* like a user scrolling the preview */
        st_after(0.6, ^{
            double top = st_editor_top(d);
            ST_CHECK(top > L - 1.5 && top < L + 1.5, "scrolling the preview scrolls the editor (editor top %.2f, want ≈%ld)", top, L);
            long M = d->heads[8].line; /* mid-document, so the editor can put it at the top */
            CGRect r = line_rect(d, M);
            CGPoint org = MSG(CGPoint)(d->tv, S("textContainerOrigin"));
            MSG(void, CGPoint)(d->tv, S("scrollPoint:"), (CGPoint){0, r.origin.y + org.y});
            st_after(0.5, ^{
                st_js(d, "mdTopLine().toFixed(2)", ^(const char *v) {
                    ST_CHECK(atof(v) > M - 1.5 && atof(v) < M + 1.5, "scrolling the editor scrolls the preview (preview top %s, want ≈%ld)", v, M);
                    st_timing(^{ st_preview_format_tests(next); });
                });
            });
        });
    });
}

static double st_abs(double v) { return v < 0 ? -v : v; }

static void st_scroll_editor_to_line(Doc *d, long line) {
    CGRect r = scroll_target_rect(d, line);
    CGPoint org = MSG(CGPoint)(d->tv, S("textContainerOrigin"));
    MSG(void, CGPoint)(d->tv, S("scrollPoint:"), (CGPoint){0, r.origin.y + org.y});
}

static void st_scroll_preview_to_line(Doc *d, long line) {
    char js[300];
    snprintf(js, sizeof js,
             "(function(){var el=document.querySelector('#content [data-line=\"%ld\"]');"
             "window.scrollTo(0,el.getBoundingClientRect().top+window.scrollY-12);})()", line);
    run_js(d, js);
}

/* Switching view modes (and hiding the outline) keeps the reading position. */
static void st_mode_keep_tests(Doc *d, void (^next)(void)) {
    send1(d->window, "makeKeyAndOrderFront:", nil);
    d->outline = 1;
    set_mode(d, MODE_EDITOR);
    long M = d->heads[8].line, K = d->heads[11].line;
    st_after(0.4, ^{
        st_scroll_editor_to_line(d, M);
        double t0 = st_editor_top(d);
        set_mode(d, MODE_SPLIT);
        st_after(0.8, ^{
            double t1 = st_editor_top(d);
            ST_CHECK(st_abs(t1 - t0) < 0.5, "editor → split keeps the editor's place (%.2f → %.2f)", t0, t1);
            st_js(d, "mdTopLine().toFixed(2)", ^(const char *v) {
                ST_CHECK(st_abs(atof(v) - t0) < 1.5, "editor → split shows the preview at the same place (%s, want ≈%.2f)", v, t0);
                set_mode(d, MODE_PREVIEW);
                st_after(0.8, ^{
                    st_js(d, "mdTopLine().toFixed(2)", ^(const char *v2) {
                        ST_CHECK(st_abs(atof(v2) - t0) < 1.5, "split → preview keeps the place (%s, want ≈%.2f)", v2, t0);
                        st_scroll_preview_to_line(d, K); /* like a user reading on */
                        st_after(0.6, ^{
                            set_mode(d, MODE_EDITOR);
                            st_after(0.6, ^{
                                double t2 = st_editor_top(d);
                                ST_CHECK(st_abs(t2 - K) < 1.5, "preview → editor opens where the reader was (%.2f, want ≈%ld)", t2, K);
                                set_mode(d, MODE_SPLIT);
                                st_after(0.6, ^{
                                    double t3 = st_editor_top(d);
                                    ST_CHECK(st_abs(t3 - t2) < 0.5, "editor → split again keeps the place (%.2f → %.2f)", t2, t3);
                                    d->outline = 0;
                                    apply_layout(d);
                                    st_after(0.6, ^{
                                        double t4 = st_editor_top(d);
                                        ST_CHECK(st_abs(t4 - t3) < 0.5, "hiding the outline keeps the editor's place (%.2f → %.2f)", t3, t4);
                                        st_js(d, "mdTopLine().toFixed(2)", ^(const char *v3) {
                                            ST_CHECK(st_abs(atof(v3) - t3) < 1.5, "… and the preview's (%s, want ≈%.2f)", v3, t3);
                                            d->outline = 1;
                                            apply_layout(d);
                                            next();
                                        });
                                    });
                                });
                            });
                        });
                    });
                });
            });
        });
    });
}

static NSRange st_range(Doc *d, const char *from, const char *to) {
    id s = text_of(d);
    NSRange a = MSG(NSRange, id)(s, S("rangeOfString:"), NSS(from));
    NSRange b = MSG(NSRange, id, unsigned long, NSRange)(s, S("rangeOfString:options:range:"), NSS(to), 0,
                                                         (NSRange){a.location, slen(s) - a.location});
    return (NSRange){a.location, b.location + b.length - a.location};
}

/* Split view: a selection in either pane is mirrored in the other. */
static void st_selection_tests(void (^next)(void)) {
    Doc *e = doc_new(1);
    set_text(e, NSS("# 标题 one\n\n第一段 **粗体** 和 *斜体*，还有 [链接](https://x.com) 文字。\n\n"
                    "- 列表 apple\n- 列表 apple pie\n\n| a | b |\n|---|---|\n| 单元 | 格子 |\n"));
    send1(e->window, "makeKeyAndOrderFront:", nil);
    set_mode(e, MODE_SPLIT);
    const char *pv_sel = "(function(){var s=window.getSelection();if(!s.rangeCount)return '|';"
                         "var b=s.anchorNode.parentElement.closest('[data-line]');"
                         "return s.toString().replace(/\\s+/g,' ')+'|'+(b?b.getAttribute('data-line'):'');})()";
    st_after(1.2, ^{
        set_sel(e, st_range(e, "粗体", "斜体"));
        st_after(0.4, ^{
            st_js(e, pv_sel, ^(const char *v) {
                ST_CHECK(!strcmp(v, "粗体 和 斜体|2"), "editor selection across bold/italic markup is selected in the preview: %s", v);
                set_sel(e, st_range(e, "斜体", "文字"));
                st_after(0.4, ^{
                    st_js(e, pv_sel, ^(const char *v2) {
                        ST_CHECK(!strcmp(v2, "斜体，还有 链接 文字|2"), "… across a link: %s", v2);
                        set_sel(e, st_range(e, "apple pie", "pie"));
                        st_after(0.4, ^{
                            st_js(e, pv_sel, ^(const char *v3) {
                                ST_CHECK(!strcmp(v3, "apple pie|5"), "… the right one of two matches: %s", v3);
                                NSRange l4 = st_range(e, "- 列表 apple\n", "pie\n");
                                set_sel(e, l4);
                                st_after(0.4, ^{
                                    st_js(e, pv_sel, ^(const char *v4) {
                                        ST_CHECK(!strncmp(v4, "列表 apple 列表 apple pie|", strlen("列表 apple 列表 apple pie|")),
                                                 "… whole list lines, markers left out: %s", v4);
                                        set_sel(e, st_range(e, "格子", "格子"));
                                        st_after(0.4, ^{
                                            st_js(e, pv_sel, ^(const char *v5) {
                                                ST_CHECK(!strncmp(v5, "格子|", strlen("格子|")), "… a table cell: %s", v5);
                                                st_snapshot_window(e, "11-selection-editor.png");
                                                set_sel(e, (NSRange){0, 0});
                                                st_after(0.4, ^{
                                                    st_js(e, pv_sel, ^(const char *v6) {
                                                        ST_CHECK(!strcmp(v6, "|") || !strncmp(v6, "|", 1), "collapsing the editor selection clears the preview's: %s", v6);
                                                        st_select(e, 2, "斜体", 0);
                                                        st_after(0.5, ^{
                                                            NSRange r = sel_range(e), want = st_range(e, "斜体", "斜体");
                                                            ST_CHECK(r.location == want.location && r.length == want.length,
                                                                     "preview selection is selected in the editor (%lu,%lu want %lu,%lu)", r.location,
                                                                     r.length, want.location, want.length);
                                                            st_select(e, 5, "apple", 0);
                                                            st_after(0.5, ^{
                                                                NSRange r2 = sel_range(e), want2 = st_range(e, "apple pie", "apple");
                                                                ST_CHECK(r2.location == want2.location && r2.length == 5,
                                                                         "… in the right list item (%lu want %lu)", r2.location, want2.location);
                                                                st_js(e, pv_sel, ^(const char *v7) {
                                                                    ST_CHECK(!strcmp(v7, "apple|5"), "… and the preview keeps the user's selection: %s", v7);
                                                                    st_snapshot_window(e, "12-selection-preview.png");
                                                                    e->dirty = 0;
                                                                    send(e->window, "close");
                                                                    next();
                                                                });
                                                            });
                                                        });
                                                    });
                                                });
                                            });
                                        });
                                    });
                                });
                            });
                        });
                    });
                });
            });
        });
    });
}

static void st_snapshot_any(id win, const char *name) {
    typedef CGImageRef (*Fn)(CGRect, uint32_t, uint32_t, uint32_t);
    Fn fn = (Fn)dlsym(RTLD_DEFAULT, "CGWindowListCreateImage");
    if (!fn) return;
    CGImageRef cg = fn(CGRectNull, 1 << 3, (uint32_t)getL(win, "windowNumber"), 1 << 0);
    if (!cg) return;
    id img = MSG(id, CGImageRef, CGSize)(send(C("NSImage"), "alloc"), S("initWithCGImage:size:"), cg, (CGSize){0, 0});
    st_write_image(img, name);
    release(img);
    CGImageRelease(cg);
}

/* The screen under a window, with everything behind it (shows see-through backgrounds). */
static void st_snapshot_screen(id win, const char *name) {
    typedef CGImageRef (*Fn)(CGRect, uint32_t, uint32_t, uint32_t);
    Fn fn = (Fn)dlsym(RTLD_DEFAULT, "CGWindowListCreateImage");
    if (!fn) return;
    CGRect f = getRect(win, "frame");
    double sh = getRect(aget(send(C("NSScreen"), "screens"), 0), "frame").size.height;
    CGRect r = {{f.origin.x, sh - f.origin.y - f.size.height}, f.size};
    CGImageRef cg = fn(r, 1 /* on screen only */, 0, 0);
    if (!cg) return;
    id img = MSG(id, CGImageRef, CGSize)(send(C("NSImage"), "alloc"), S("initWithCGImage:size:"), cg, (CGSize){0, 0});
    st_write_image(img, name);
    release(img);
    CGImageRelease(cg);
}

static id st_attr_font(Doc *d, unsigned long at) {
    return MSG(id, id, unsigned long, void *)(send(d->tv, "textStorage"), S("attribute:atIndex:effectiveRange:"),
                                             NSFontAttributeName, at, NULL);
}

/* "B I S </>" buttons as a 4-character on/off string, e.g. "1000" = bold only. */
static const char *st_fmt_state(Doc *d) {
    static char out[5];
    for (int k = 0; k < 4; k++)
        out[k] = d->fmt_btn[k] && MSG(BOOL, long)(d->fmt_btn[k], S("isSelectedForSegment:"), 0) ? '1' : '0';
    out[4] = 0;
    return out;
}

/* What a click on a one-segment toggle does: flip it, then send its action. */
static void st_click_toggle(id seg) {
    MSG(void, BOOL, long)(seg, S("setSelected:forSegment:"), !MSG(BOOL, long)(seg, S("isSelectedForSegment:"), 0), 0);
    MSG(BOOL, SEL, id)(seg, S("sendAction:to:"), MSG(SEL)(seg, S("action")), send(seg, "target"));
}

static long st_menu_state(Doc *d, const char *action) {
    id it = MSG(id, id, SEL, id)(send(C("NSMenuItem"), "alloc"), S("initWithTitle:action:keyEquivalent:"), NSS("x"), S(action), NSS(""));
    ctrl_validateMenuItem(d->ctrl, S("validateMenuItem:"), it);
    long st = getL(it, "state");
    release(it);
    return st;
}

static void st_caret(Doc *d, const char *before_this) {
    set_sel(d, (NSRange){MSG(NSRange, id)(text_of(d), S("rangeOfString:"), NSS(before_this)).location, 0});
}

/* Toolbar B / I / S / code show whether the selection is already formatted. */
static void st_format_state_tests(void (^next)(void)) {
    Doc *e = doc_new(1);
    send1(e->window, "makeKeyAndOrderFront:", nil);
    set_mode(e, MODE_SPLIT);
    set_text(e, NSS("plain **bold** *it* ~~del~~ `co**de**` ***both*** end"));
    ST_CHECK(e->fmt_btn[0] && e->fmt_btn[3], "B / I / S / code toolbar items are toggles");
    st_caret(e, "old**");
    ST_CHECK(!strcmp(st_fmt_state(e), "1000"), "caret in bold: B pressed (%s)", st_fmt_state(e));
    ST_CHECK(st_menu_state(e, "fmtBold:") == 1 && st_menu_state(e, "fmtItalic:") == 0, "… and 格式 → 粗体 is checked");
    st_caret(e, "lain");
    ST_CHECK(!strcmp(st_fmt_state(e), "0000"), "caret in plain text: nothing pressed (%s)", st_fmt_state(e));
    st_caret(e, " *it*");
    ST_CHECK(!strcmp(st_fmt_state(e), "0000"), "caret just after the closing ** is not bold (%s)", st_fmt_state(e));
    set_sel(e, MSG(NSRange, id)(text_of(e), S("rangeOfString:"), NSS("it*")));
    ST_CHECK(!strcmp(st_fmt_state(e), "0100"), "selection in italic: I pressed (%s)", st_fmt_state(e));
    st_caret(e, "el~~");
    ST_CHECK(!strcmp(st_fmt_state(e), "0010"), "caret in strikethrough: S pressed (%s)", st_fmt_state(e));
    st_caret(e, "de**`");
    ST_CHECK(!strcmp(st_fmt_state(e), "0001"), "** inside inline code is not bold (%s)", st_fmt_state(e));
    st_caret(e, "oth***");
    ST_CHECK(!strcmp(st_fmt_state(e), "1100"), "***both***: B and I pressed (%s)", st_fmt_state(e));
    set_sel(e, MSG(NSRange, id)(text_of(e), S("rangeOfString:"), NSS("plain **bold")));
    ST_CHECK(!strcmp(st_fmt_state(e), "0000"), "selection reaching outside the bold: B not pressed (%s)", st_fmt_state(e));

    /* ==highlight== is a code-coloured span to the highlighter, but not inline code */
    set_text(e, NSS("a ==mark== b"));
    st_caret(e, "ark==");
    ST_CHECK(!strcmp(st_fmt_state(e), "0000") && st_menu_state(e, "fmtCode:") == 0, "caret in ==highlight==: code not pressed (%s)", st_fmt_state(e));
    ctrl_fmtCode(e->ctrl, S("fmtCode:"), nil);
    ST_CHECK(!strcmp(st_text(e), "a ==m`code`ark== b"), "⇧⌘C in ==highlight== inserts inline code (%s)", st_text(e));
    set_text(e, NSS("plain **bold** *it* ~~del~~ `co**de**` ***both*** end"));

    /* pressing a pressed button removes that formatting */
    st_caret(e, "ld**");
    st_click_toggle(e->fmt_btn[0]);
    ST_CHECK(!strncmp(st_text(e), "plain bold *it*", 15) && sel_range(e).location == 8 && !strcmp(st_fmt_state(e), "0000"),
             "B on bold text unbolds it, caret kept (%.20s, caret %lu, %s)", st_text(e), sel_range(e).location, st_fmt_state(e));
    st_caret(e, "oth***");
    ctrl_fmtItalic(e->ctrl, S("fmtItalic:"), nil);
    ST_CHECK(strstr(st_text(e), " **both** ") && !strcmp(st_fmt_state(e), "1000"), "I on bold-italic leaves it bold (%s)", st_fmt_state(e));
    set_sel(e, MSG(NSRange, id)(text_of(e), S("rangeOfString:"), NSS("both")));
    ctrl_fmtItalic(e->ctrl, S("fmtItalic:"), nil);
    ST_CHECK(strstr(st_text(e), " ***both*** ") && !strcmp(st_fmt_state(e), "1100"), "I on selected bold text makes it bold italic (%s)",
             st_fmt_state(e));
    set_sel(e, MSG(NSRange, id)(text_of(e), S("rangeOfString:"), NSS("del")));
    st_click_toggle(e->fmt_btn[2]);
    ST_CHECK(strstr(st_text(e), "*it* del `") && !strcmp(UTF8(substr(text_of(e), sel_range(e))), "del"), "S removes strikethrough, selection kept");
    st_after(0.3, ^{ /* each edit in its own run-loop turn, so undo takes back just one */
        set_sel(e, (NSRange){slen(text_of(e)), 0});
        st_click_toggle(e->fmt_btn[0]);
        ST_CHECK(strstr(st_text(e), "end**粗体文本**") && !strcmp(st_fmt_state(e), "1000"), "B in plain text inserts bold and shows pressed (%s)",
                 st_fmt_state(e));
        st_after(0.3, ^{
            st_snapshot_window(e, "16-bold-pressed.png"); /* caret in the new bold text: B pressed */
            send(send(e->tv, "undoManager"), "undo");
            st_after(0.3, ^{
                const char *t = st_text(e);
                size_t n = strlen(t);
                ST_CHECK(n >= 4 && !strcmp(t + n - 4, " end") && !strcmp(st_fmt_state(e), "0000"), "undo removes it and B pops up (%s, %s)",
                         t + (n > 12 ? n - 12 : 0), st_fmt_state(e));
                e->dirty = 0;
                send(e->window, "close");
                next();
            });
        });
    });
}

/* ---- preferences: colors, headings, appearance, language ---- */

static int st_cjk(const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++)
        if ((*p >= 0xE3 && *p <= 0xE9) || (*p == 0xEF && (p[1] == 0xBC || p[1] == 0xBD))) return 1;
    return 0;
}

/* every title in a menu tree, "|"-separated (recent files and the Services menu skipped) */
static void st_menu_titles(id m, Buf *out) {
    for (long i = 0; m && i < getL(m, "numberOfItems"); i++) {
        id it = MSG(id, long)(m, S("itemAtIndex:"), i);
        if (send(it, "target") && is_kind(send(it, "target"), "NSWindow")) continue; /* the Window menu's list of open windows */
        buf_puts(out, UTF8(send(it, "title")));
        buf_putc(out, '|');
        id sub = send(it, "submenu");
        if (sub && sub != g_recent_menu && sub != send(NSApp, "servicesMenu")) st_menu_titles(sub, out);
    }
}

/* UI text in a view tree that is still Chinese: labels, buttons, segments, tooltips */
static void st_cjk_ui(id v, Buf *out) {
    if (!v || is_kind(v, "NSTextView") || is_kind(v, "WKWebView") || is_kind(v, "NSTableView") || is_kind(v, "NSPopUpButton")) return;
    id texts[3] = {send(v, "toolTip"), nil, nil};
    if (is_kind(v, "NSTextField") && !getB(v, "isEditable")) texts[1] = send(v, "stringValue");
    else if (is_kind(v, "NSButton")) texts[1] = send(v, "title");
    for (int i = 0; i < 2; i++)
        if (texts[i] && st_cjk(UTF8(texts[i]))) {
            buf_puts(out, UTF8(texts[i]));
            buf_putc(out, '|');
        }
    if (is_kind(v, "NSSegmentedControl"))
        for (long i = 0; i < getL(v, "segmentCount"); i++) {
            id l = MSG(id, long)(v, S("labelForSegment:"), i), t = MSG(id, long)(v, S("toolTipForSegment:"), i);
            if (l && st_cjk(UTF8(l))) buf_printf(out, "%s|", UTF8(l));
            if (t && st_cjk(UTF8(t))) buf_printf(out, "%s|", UTF8(t));
        }
    id subs = send(v, "subviews");
    for (unsigned long i = 0; i < acount(subs); i++) st_cjk_ui(aget(subs, i), out);
}

static void st_cjk_window(id w, Buf *out) {
    id tb = send(w, "toolbar");
    id items = tb ? send(tb, "items") : nil;
    for (unsigned long k = 0; k < acount(items); k++) {
        id it = aget(items, k), l = send(it, "label"), t = send(it, "toolTip");
        if (l && st_cjk(UTF8(l))) buf_printf(out, "%s|", UTF8(l));
        if (t && st_cjk(UTF8(t))) buf_printf(out, "%s|", UTF8(t));
        st_cjk_ui(send(it, "view"), out);
    }
    st_cjk_ui(send(w, "contentView"), out);
}

static const char *st_menu_title(long i) { return UTF8(send(MSG(id, long)(send(NSApp, "mainMenu"), S("itemAtIndex:"), i), "title")); }

static const char *st_item_tip(Doc *d, const char *ident) {
    id items = send(send(d->window, "toolbar"), "items");
    for (unsigned long k = 0; k < acount(items); k++)
        if (!strcmp(UTF8(send(aget(items, k), "itemIdentifier")), ident)) return UTF8(send(aget(items, k), "toolTip"));
    return "";
}

static const char *st_item_label(Doc *d, const char *ident) {
    id items = send(send(d->window, "toolbar"), "items");
    for (unsigned long k = 0; k < acount(items); k++)
        if (!strcmp(UTF8(send(aget(items, k), "itemIdentifier")), ident)) return UTF8(send(aget(items, k), "label"));
    return "";
}

static void st_pick(id pop, const char *family) {
    sendL(pop, "selectItemAtIndex:", MSG(long, id)(pop, S("indexOfItemWithRepresentedObject:"), NSS(family)));
    app_prefsChanged(g_app_delegate, S("prefsChanged:"), pop);
}

static void st_set_well(id well, const char *hex) {
    send1(well, "setColor:", hex_color(hex));
    app_prefsChanged(g_app_delegate, S("prefsChanged:"), well);
}

static const char *st_fg_hex(Doc *d, unsigned long at) {
    static char out[8];
    id c = MSG(id, id, unsigned long, void *)(send(d->tv, "textStorage"), S("attribute:atIndex:effectiveRange:"),
                                             NSForegroundColorAttributeName, at, NULL);
    color_hex(resolve_color(c, send(d->tv, "effectiveAppearance")), out);
    return out;
}

static void st_reset_page(long tag) {
    id b = alloc_init("NSButton");
    sendL(b, "setTag:", tag);
    app_prefsReset(g_app_delegate, S("prefsReset:"), b);
    release(b);
}

static void st_look_tests(void (^next)(void)) {
    Doc *e = doc_new(1);
    set_text(e, NSS("# Title\n\nBody [link](https://x.com) text.\n\n```c\nint x = 1;\n```\n"));
    send1(e->window, "makeKeyAndOrderFront:", nil);
    set_mode(e, MODE_SPLIT);
    app_showPreferences(g_app_delegate, S("showPreferences:"), nil);
    id tabs = send(send(g_prefs, "contentViewController"), "tabViewItems");
    ST_CHECK(acount(tabs) == 4 && !strcmp(UTF8(send(aget(tabs, 0), "label")), "文字") && !strcmp(UTF8(send(aget(tabs, 1), "label")), "外观") &&
                 !strcmp(UTF8(send(aget(tabs, 2), "label")), "语言"),
             "首选项 has 文字 / 外观 / 语言 / 快捷键 pages");

    /* text colors and the heading font */
    sendL(g_pf_theme, "setSelectedSegment:", THEME_LIGHT);
    app_prefsChanged(g_app_delegate, S("prefsChanged:"), g_pf_theme);
    st_set_well(g_pf_well[TEXT_LIGHT][PF_EDITOR], "#112233");
    st_set_well(g_pf_well[TEXT_LIGHT][PF_BODY], "#224466");
    st_set_well(g_pf_well[TEXT_LIGHT][PF_HEAD], "#aa0000");
    st_set_well(g_pf_well[TEXT_LIGHT][PF_CODE], "#008800");
    st_set_well(g_pf_well[TEXT_DARK][PF_EDITOR], "#eeddcc");
    st_set_well(g_pf_well[TEXT_DARK][PF_BODY], "#bbddff");
    st_set_well(g_pf_well[TEXT_DARK][PF_HEAD], "#ffaaaa");
    st_pick(g_pf_pop[PF_HEAD], "Georgia");
    sendL(g_pf_field[PF_HEAD], "setIntegerValue:", 150);
    app_prefsChanged(g_app_delegate, S("prefsChanged:"), g_pf_field[PF_HEAD]);
    st_set_well(g_pf_accent_well, "#ff6600");
    st_set_well(g_pf_bg_well, "#fdf6e3");
    unsigned long at_body = MSG(NSRange, id)(text_of(e), S("rangeOfString:"), NSS("Body")).location;
    unsigned long at_link = MSG(NSRange, id)(text_of(e), S("rangeOfString:"), NSS("link")).location;
    unsigned long at_code = MSG(NSRange, id)(text_of(e), S("rangeOfString:"), NSS("int x")).location;
    ST_CHECK(!strcmp(st_fg_hex(e, at_body), "#112233"), "editor text color (%s)", st_fg_hex(e, at_body));
    ST_CHECK(!strcmp(st_fg_hex(e, 2), "#aa0000"), "heading color in the editor (%s)", st_fg_hex(e, 2));
    ST_CHECK(!strcmp(st_fg_hex(e, at_code), "#008800"), "code block color in the editor (%s)", st_fg_hex(e, at_code));
    ST_CHECK(!strcmp(st_fg_hex(e, at_link), "#ff6600"), "accent color for editor links (%s)", st_fg_hex(e, at_link));
    char bg[8];
    color_hex(send(e->tv, "backgroundColor"), bg);
    ST_CHECK(!strcmp(bg, "#fdf6e3"), "editor background color (%s)", bg);
    st_after(0.8, ^{
        st_js(e, "(function(){var g=function(s){return getComputedStyle(document.querySelector(s));};"
                 "return [g('body').color, g('h1').color, g('h1').fontFamily.split(',')[0], g('h1').fontSize, g('pre code').color,"
                 "g('a').color, g('html').backgroundColor].join('|');})()",
              ^(const char *v) {
                  ST_CHECK(!strcmp(v, "rgb(34, 68, 102)|rgb(170, 0, 0)|Georgia|48px|rgb(0, 136, 0)|rgb(255, 102, 0)|rgb(253, 246, 227)"),
                           "preview text / heading / code / link / background: %s", v);
                  st_snapshot_window(e, "17-colors.png");
                  id rb = alloc_init("NSButton");
                  sendL(rb, "setTag:", PF_HEAD);
                  app_prefsResetColor(g_app_delegate, S("prefsResetColor:"), rb);
                  release(rb);
                  ST_CHECK(!strcmp(st_fg_hex(e, 2), "#ff6600"), "default heading color in the editor is the accent (%s)", st_fg_hex(e, 2));
                  st_after(0.4, ^{
                      st_js(e, "getComputedStyle(document.querySelector('h1')).color", ^(const char *v2) {
                          ST_CHECK(!strcmp(v2, "rgb(34, 68, 102)"), "default heading color in the preview is the text color (%s)", v2);
                          /* appearance */
                          sendL(g_pf_theme, "setSelectedSegment:", THEME_DARK);
                          app_prefsChanged(g_app_delegate, S("prefsChanged:"), g_pf_theme);
                          id ap = send(NSApp, "appearance");
                          ST_CHECK(ap && strstr(UTF8(send(ap, "name")), "Dark"), "深色 forces dark mode");
                          ST_CHECK(!strcmp(st_fg_hex(e, at_body), "#eeddcc") && !strcmp(st_fg_hex(e, 2), "#ffaaaa"),
                                   "dark editor uses its own text and heading colors after resetting the light heading");
                          st_after(0.5, ^{
                              st_js(e, "[+matchMedia('(prefers-color-scheme: dark)').matches, getComputedStyle(document.body).color,"
                                       "getComputedStyle(document.querySelector('h1')).color].join('|')", ^(const char *dk) {
                                  ST_CHECK(!strcmp(dk, "1|rgb(187, 221, 255)|rgb(255, 170, 170)"),
                                           "dark preview uses its own text and heading colors (%s)", dk);
                                  sendL(g_pf_theme, "setSelectedSegment:", THEME_LIGHT);
                                  app_prefsChanged(g_app_delegate, S("prefsChanged:"), g_pf_theme);
                                  st_after(0.5, ^{
                                      st_js(e, "matchMedia('(prefers-color-scheme: dark)').matches", ^(const char *lt) {
                                          ST_CHECK(!strcmp(lt, "0") && strstr(UTF8(send(send(NSApp, "appearance"), "name")), "Aqua") &&
                                                       !strstr(UTF8(send(send(NSApp, "appearance"), "name")), "Dark"),
                                                   "浅色 forces light mode (%s)", lt);
                                          sendL(g_pf_theme, "setSelectedSegment:", THEME_SYSTEM);
                                          app_prefsChanged(g_app_delegate, S("prefsChanged:"), g_pf_theme);
                                          ST_CHECK(!send(NSApp, "appearance"), "跟随系统 clears the override");
                                          sendD(g_pf_transp, "setDoubleValue:", 40);
                                          app_prefsChanged(g_app_delegate, S("prefsChanged:"), g_pf_transp);
                                          double alpha = getD(send(e->tv, "backgroundColor"), "alphaComponent");
                                          ST_CHECK(!getB(e->window, "isOpaque") && alpha > 0.59 && alpha < 0.61 &&
                                                       !strcmp(UTF8(send(g_pf_transp_value, "stringValue")), "40%"),
                                                   "40%% transparency: window not opaque, editor background alpha %.2f", alpha);
                                          st_after(0.6, ^{
                                              st_js(e, "getComputedStyle(document.documentElement).backgroundColor", ^(const char *hb) {
                                                  ST_CHECK(!strcmp(hb, "rgba(253, 246, 227, 0.6)"), "… preview background %s", hb);
                                                  st_snapshot_window(e, "18-transparent.png");
                                                  st_snapshot_screen(e->window, "18-transparent-screen.png");
                                                  Buf ex;
                                                  buf_init(&ex);
                                                  build_export_html(e, &ex);
                                                  ST_CHECK(strstr(ex.data, "--bg-alpha:1}") != NULL, "exports stay opaque");
                                                  buf_free(&ex);
                                                  st_reset_page(1);
                                                  ST_CHECK(getB(e->window, "isOpaque") && !g_bg_color[0] && !g_accent[0] && g_transparency == 0,
                                                           "外观 恢复默认");
                                                  st_reset_page(0);
                                                  ST_CHECK(!g_fp[PF_HEAD].family[0] && g_fp[PF_HEAD].size == 100 &&
                                                               !g_fp[PF_EDITOR].color[TEXT_LIGHT][0] && !g_fp[PF_EDITOR].color[TEXT_DARK][0],
                                                           "文字 恢复默认");
                                                  /* language */
                                                  Buf before;
                                                  buf_init(&before);
                                                  st_menu_titles(send(NSApp, "mainMenu"), &before);
                                                  MSG(BOOL, long)(g_pf_lang, S("selectItemWithTag:"), LANG_EN);
                                                  app_prefsChanged(g_app_delegate, S("prefsChanged:"), g_pf_lang);
                                                  ST_CHECK(!strcmp(st_menu_title(1), "File") && !strcmp(st_menu_title(2), "Edit") &&
                                                               !strcmp(st_item_label(e, "bold"), "Bold") &&
                                                               !strcmp(UTF8(send(aget(send(send(g_prefs, "contentViewController"), "tabViewItems"), 1), "label")), "Appearance") &&
                                                               !strncmp(UTF8(send(e->status, "stringValue")), "Line ", 5) &&
                                                               !strcmp(UTF8(send(e->window, "title")), "Untitled"),
                                                           "English: menus, toolbar, preferences, status bar, window title (%s / %s / %s)",
                                                           st_menu_title(1), st_item_label(e, "bold"), UTF8(send(e->status, "stringValue")));
                                                  Buf left;
                                                  buf_init(&left);
                                                  Buf all;
                                                  buf_init(&all);
                                                  st_menu_titles(send(NSApp, "mainMenu"), &all);
                                                  for (char *p = all.data, *q; p && *p; p = q + 1) {
                                                      q = strchr(p, '|');
                                                      if (!q) break;
                                                      *q = 0;
                                                      /* our items are table keys; AppKit's own (AutoFill, dictation…) switch at next launch */
                                                      if (st_cjk(p) && i18n_has(p)) buf_printf(&left, "%s|", p);
                                                  }
                                                  st_cjk_window(e->window, &left);
                                                  st_cjk_window(g_prefs, &left);
                                                  id pages = send(send(g_prefs, "contentViewController"), "tabViewItems");
                                                  for (unsigned long k = 0; k < acount(pages); k++)
                                                      st_cjk_ui(send(send(aget(pages, k), "viewController"), "view"), &left);
                                                  ST_CHECK(!left.len, "English: no Chinese UI text left: %s", left.len ? buf_cstr(&left) : "none");
                                                  st_snapshot_any(g_prefs, "19-preferences-en.png");
                                                  id al = send1(defaults(), "objectForKey:", NSS("AppleLanguages"));
                                                  ST_CHECK(al && acount(al) == 1 && !strcmp(UTF8(aget(al, 0)), "en"), "file dialogs follow at next launch (AppleLanguages)");
                                                  set_sel(e, (NSRange){slen(text_of(e)), 0});
                                                  ctrl_fmtBold(e->ctrl, S("fmtBold:"), nil);
                                                  ST_CHECK(strstr(st_text(e), "**bold text**") != NULL, "placeholders are translated too");
                                                  MSG(BOOL, long)(g_pf_lang, S("selectItemWithTag:"), LANG_JA);
                                                  app_prefsChanged(g_app_delegate, S("prefsChanged:"), g_pf_lang);
                                                  ST_CHECK(!strcmp(st_menu_title(1), "ファイル") && !strcmp(st_item_label(e, "bold"), "ボールド"),
                                                           "日本語 (%s / %s)", st_menu_title(1), st_item_label(e, "bold"));
                                                  MSG(BOOL, long)(g_pf_lang, S("selectItemWithTag:"), LANG_HANT);
                                                  app_prefsChanged(g_app_delegate, S("prefsChanged:"), g_pf_lang);
                                                  ST_CHECK(!strcmp(st_menu_title(1), "檔案") && !strcmp(st_item_label(e, "bold"), "粗體"),
                                                           "繁體中文 (%s / %s)", st_menu_title(1), st_item_label(e, "bold"));
                                                  st_snapshot_window(e, "20-hant.png");
                                                  MSG(BOOL, long)(g_pf_lang, S("selectItemWithTag:"), -1);
                                                  app_prefsChanged(g_app_delegate, S("prefsChanged:"), g_pf_lang);
                                                  id own = send1(defaults(), "persistentDomainForName:", send(send(C("NSBundle"), "mainBundle"), "bundleIdentifier"));
                                                  ST_CHECK(i18n_lang() == system_lang() && !send1(own, "objectForKey:", NSS("AppleLanguages")),
                                                           "跟随系统 uses the system language (%s) and clears AppleLanguages", i18n_code(i18n_lang()));
                                                  g_lang_pref = LANG_HANS;
                                                  apply_language();
                                                  Buf after;
                                                  buf_init(&after);
                                                  st_menu_titles(send(NSApp, "mainMenu"), &after);
                                                  ST_CHECK(!strcmp(buf_cstr(&before), buf_cstr(&after)),
                                                           "简体 → English → 日本語 → 繁體 → 简体 restores every menu title");
                                                  buf_free(&before);
                                                  buf_free(&after);
                                                  buf_free(&left);
                                                  buf_free(&all);
                                                  send(g_prefs, "close");
                                                  e->dirty = 0;
                                                  send(e->window, "close");
                                                  next();
                                              });
                                          });
                                      });
                                  });
                              });
                          });
                      });
                  });
              });
    });
}

/* Snapshots of every preferences page and a document window in each language,
   for checking that longer translations fit. */
static void st_lang_layout_step(Doc *e, int li, int tab, void (^next)(void)) {
    static const int langs[3] = {LANG_EN, LANG_JA, LANG_HANT};
    if (li == 3) {
        g_lang_pref = LANG_HANS;
        apply_language();
        send(g_prefs, "close");
        e->dirty = 0;
        send(e->window, "close");
        next();
        return;
    }
    if (tab == 0) {
        g_lang_pref = langs[li];
        apply_language();
        apply_settings();
    }
    sendL(send(g_prefs, "contentViewController"), "setSelectedTabViewItemIndex:", tab);
    st_after(0.7, ^{
        char name[64];
        snprintf(name, sizeof name, "21-prefs-%s-%d.png", i18n_code(langs[li]), tab);
        st_snapshot_any(g_prefs, name);
        if (tab == 2) {
            snprintf(name, sizeof name, "22-window-%s.png", i18n_code(langs[li]));
            st_snapshot_window(e, name);
            st_lang_layout_step(e, li + 1, 0, next);
        } else {
            st_lang_layout_step(e, li, tab + 1, next);
        }
    });
}

static void st_lang_layout_tests(void (^next)(void)) {
    Doc *e = doc_new(1);
    set_text(e, NSS("# Title\n\nBody text.\n"));
    set_mode(e, MODE_SPLIT);
    send1(e->window, "makeKeyAndOrderFront:", nil);
    app_showPreferences(g_app_delegate, S("showPreferences:"), nil);
    st_lang_layout_step(e, 0, 0, next);
}

/* 打开网址: download, show with web-relative images, save asks for a local place. */
static const char *st_url_str(id url) { return url ? UTF8(send(url, "absoluteString")) : "(nil)"; }

static int st_doc_count(void) {
    int n = 0;
    for (Doc *x = g_docs; x; x = x->next) n++;
    return n;
}

static void st_remote_error(const char *path, const char *want, const char *what, void (^next)(void)) {
    char url[512];
    snprintf(url, sizeof url, "%s%s", getenv("MD_SELFTEST_HTTP"), path);
    open_remote(parse_remote(url));
    Doc *d = g_docs;
    st_after(1.5, ^{
        id sheet = send(d->window, "attachedSheet");
        const char *info = "";
        id alert = nil;
        /* the sheet's alert: find its informative text among the sheet's labels */
        Buf all;
        buf_init(&all);
        if (sheet) {
            id stack = alloc_init("NSMutableArray");
            send1(stack, "addObject:", send(sheet, "contentView"));
            while (acount(stack)) {
                id v = send(stack, "lastObject");
                send(v, "retain");
                send(stack, "removeLastObject");
                if (is_kind(v, "NSTextField")) buf_printf(&all, "%s|", UTF8(send(v, "stringValue")));
                if (is_kind(v, "NSButton") && !strcmp(UTF8(send(v, "title")), "好")) alert = v;
                id subs = send(v, "subviews");
                for (unsigned long i = 0; i < acount(subs); i++) send1(stack, "addObject:", aget(subs, i));
                release(v);
            }
            release(stack);
            info = buf_cstr(&all);
        }
        ST_CHECK(sheet && strstr(info, "无法下载") && strstr(info, want), "%s: %s", what, info);
        if (alert) send1(alert, "performClick:", nil);
        buf_free(&all);
        st_after(0.6, ^{
            ST_CHECK(!doc_alive(d), "… and its window closes after 好");
            next();
        });
    });
}

static void st_remote_tests(void (^next)(void)) {
    const char *base = getenv("MD_SELFTEST_HTTP");
    ST_CHECK(base != NULL, "local web server for the tests");
    if (!base) { next(); return; }
    ST_CHECK(!parse_remote("ftp://example.org/a.md") && !parse_remote("   ") && !parse_remote("https://"), "only http(s) addresses are accepted");
    ST_CHECK(!strcmp(st_url_str(parse_remote(" example.com/a.md ")), "https://example.com/a.md"), "https:// is added: %s",
             st_url_str(parse_remote("example.com/a.md")));
    ST_CHECK(!strcmp(st_url_str(parse_remote("https://github.com/user/repo/blob/main/docs/README.md?plain=1")),
                     "https://raw.githubusercontent.com/user/repo/main/docs/README.md"),
             "GitHub file page → raw file: %s", st_url_str(parse_remote("https://github.com/user/repo/blob/main/docs/README.md")));
    ST_CHECK(!strcmp(st_url_str(parse_remote("https://gitlab.com/group/proj/-/blob/main/a.md")), "https://gitlab.com/group/proj/-/raw/main/a.md"),
             "GitLab file page → raw file");
    char url[512], other[512];
    snprintf(url, sizeof url, "%s/docs/remote.md", base);
    snprintf(other, sizeof other, "%s/docs/other.md", base);
    char *url_c = strdup(url), *other_c = strdup(other);
    open_remote(parse_remote(url));
    Doc *d = g_docs;
    ST_CHECK(d->downloading && !getB(d->tv, "isEditable") && !strcmp(UTF8(send(d->status, "stringValue")), "正在下载…"),
             "while downloading: read-only, status says so");
    ST_CHECK(!doc_empty(d), "a pending download cannot be reused for a local document");
    st_after(1.5, ^{
        ST_CHECK(!strcmp(st_text(d), "# Remote\n\n![pic](img.png)\n\n[other](other.md)\n") && getB(d->tv, "isEditable") && !d->dirty,
                 "downloaded text shown, editable, not modified");
        ST_CHECK(!strcmp(UTF8(send(d->window, "title")), "remote.md") && !strcmp(UTF8(send(d->window, "subtitle")), url_c),
                 "window titled with the file name, URL below (%s / %s)", UTF8(send(d->window, "title")), UTF8(send(d->window, "subtitle")));
        int n = st_doc_count();
        open_remote(parse_remote(url_c));
        ST_CHECK(st_doc_count() == n && g_docs == d, "opening the same address again shows the same window");
        st_js(d, "(function(){var i=document.querySelector('#content img');return i?i.naturalWidth+'|'+i.src:'none';})()", ^(const char *v) {
            char want[600];
            snprintf(want, sizeof want, "|%s/docs/img.png", getenv("MD_SELFTEST_HTTP"));
            ST_CHECK(atoi(v) > 0 && strstr(v, want), "relative image loads from the web folder (%s)", v);
            st_snapshot_window(d, "23-remote.png");
            ST_CHECK(!strcmp(doc_name(d), "remote.md"), "the save panel suggests remote.md (%s)", doc_name(d));
            char out[1200];
            snprintf(out, sizeof out, "%s/saved-remote.md", g_st_dir);
            unlink(out);
            int ok = doc_write(d, NSS(out));
            size_t len = 0;
            char *saved = read_file(out, &len);
            ST_CHECK(ok && saved && !strcmp(saved, st_text(d)) && d->path && !d->remote &&
                         !strcmp(UTF8(send(d->window, "title")), "saved-remote.md"),
                     "saving writes a local file and the window becomes that file");
            free(saved);
            open_link(d, NSS(other_c));
            st_after(1.5, ^{
                Doc *o = g_docs;
                ST_CHECK(o != d && o->remote && !strcmp(UTF8(o->remote), other_c) && !strcmp(st_text(o), "# Other\n"),
                         "a link to another .md on the web opens in the app");
                send(o->window, "close");
                d->dirty = 0;
                send(d->window, "close");
                free(url_c);
                free(other_c);
                st_remote_error("/docs/missing.md", "404", "a missing file reports the server error", ^{
                    st_remote_error("/docs/img.png", "这不是文本文件", "a binary file is refused", next);
                });
            });
        });
    });
}

/* ---- find & replace ---- */

/* AppKit closes an undo group per event; a test step is not one, so post one in between */
static void st_undo_boundary(void) {
    id ev = MSG(id, unsigned long, CGPoint, unsigned long, double, long, id, short, long, long)(
        C("NSEvent"), S("otherEventWithType:location:modifierFlags:timestamp:windowNumber:context:subtype:data1:data2:"), 15, (CGPoint){0, 0}, 0, 0, 0,
        nil, 0, 0, 0);
    MSG(void, id, BOOL)(NSApp, S("postEvent:atStart:"), ev, NO);
}

static void st_query(Doc *d, const char *q) {
    send1(d->find_field, "setStringValue:", NSS(q));
    ctrl_findFieldChanged(d->ctrl, S("findFieldChanged:"), d->find_field);
}

static void st_opt(Doc *d, int k, int on) {
    sendL(d->find_opt[k], "setState:", on);
    ctrl_findOption(d->ctrl, S("findOption:"), d->find_opt[k]);
}

static const char *st_count(Doc *d) { return UTF8(send(d->find_count, "stringValue")); }

static int st_hl_at(Doc *d, unsigned long i) {
    return MSG(id, id, unsigned long, void *)(send(d->tv, "layoutManager"), S("temporaryAttribute:atCharacterIndex:effectiveRange:"),
                                             NSBackgroundColorAttributeName, i, NULL) != nil;
}

static void st_find_tests(void (^next)(void)) {
    Doc *d = doc_new(1);
    send1(d->window, "makeKeyAndOrderFront:", nil);
    set_mode(d, MODE_SPLIT);
    set_text(d, NSS("apple Apple apple pie\nbanana APPLE\n\n## Apple heading\n"));
    for (int k = 0; k < 3; k++) MSG(void, BOOL, id)(defaults(), S("setBool:forKey:"), NO, NSS(k == 0 ? "FindMatchCase" : k == 1 ? "FindWholeWord" : "FindRegex"));
    id find_item = nil;
    id edit = send(MSG(id, long)(send(NSApp, "mainMenu"), S("itemAtIndex:"), 2), "submenu");
    for (long i = 0; i < getL(edit, "numberOfItems"); i++) {
        id sub = send(MSG(id, long)(edit, S("itemAtIndex:"), i), "submenu");
        for (long j = 0; sub && j < getL(sub, "numberOfItems"); j++)
            if (MSG(SEL)(MSG(id, long)(sub, S("itemAtIndex:"), j), S("action")) == S("mdShowFind:")) find_item = MSG(id, long)(sub, S("itemAtIndex:"), j);
    }
    ST_CHECK(find_item && !strcmp(UTF8(send(find_item, "keyEquivalent")), "f") && !MSG(BOOL, SEL)(d->tv, S("respondsToSelector:"), S("mdFindNext:")),
             "编辑 → 查找 → 查找… is ⌘F and reaches our find bar");
    double h0 = getRect(d->split, "frame").size.height;
    ctrl_showFind(d->ctrl, S("mdShowFind:"), nil);
    ST_CHECK(d->find_shown && !getB(d->find_bar, "isHidden") && getB(d->repl_field, "isHidden") &&
                 h0 - getRect(d->split, "frame").size.height > 30,
             "⌘F shows the find bar above the panes (replace row hidden)");
    st_query(d, "apple");
    NSRange r = sel_range(d);
    ST_CHECK(d->nhits == 5 && r.location == 0 && r.length == 5 && !strcmp(st_count(d), "1 / 5"),
             "typing searches as you go, ignoring case: %ld matches, label %s", d->nhits, st_count(d));
    ST_CHECK(st_hl_at(d, d->hits[3].location) && !st_hl_at(d, 5), "every match is highlighted in the editor");
    ctrl_findNext(d->ctrl, S("mdFindNext:"), nil);
    ctrl_findNext(d->ctrl, S("mdFindNext:"), nil);
    ST_CHECK(d->hit == 2 && sel_range(d).location == d->hits[2].location && !strcmp(st_count(d), "3 / 5"), "⌘G goes to the next match (%s)", st_count(d));
    ctrl_findPrevious(d->ctrl, S("mdFindPrevious:"), nil);
    ctrl_findPrevious(d->ctrl, S("mdFindPrevious:"), nil);
    ctrl_findPrevious(d->ctrl, S("mdFindPrevious:"), nil);
    ST_CHECK(d->hit == 4, "⇧⌘G goes back, wrapping around (%ld)", d->hit);
    st_opt(d, FIND_CASE, 1);
    ST_CHECK(d->nhits == 2, "区分大小写: %ld", d->nhits);
    st_opt(d, FIND_CASE, 0);
    st_query(d, "app");
    st_opt(d, FIND_WORD, 1);
    ST_CHECK(d->nhits == 0 && !strcmp(st_count(d), "无结果"), "全字匹配: \"app\" is not a word here (%s)", st_count(d));
    st_opt(d, FIND_WORD, 0);
    st_opt(d, FIND_REGEX, 1);
    st_query(d, "^(banana|##)");
    ST_CHECK(d->nhits == 2, "正则表达式, ^ at line starts: %ld", d->nhits);
    st_query(d, "(");
    ST_CHECK(d->find_bad && !strcmp(st_count(d), "正则表达式无效"), "a bad pattern says so");
    st_opt(d, FIND_REGEX, 0);
    st_query(d, "apple");
    st_after(0.6, ^{
        st_js(d, "CSS.highlights && CSS.highlights.has('md-find') ? CSS.highlights.get('md-find').size : -1", ^(const char *hv) {
            ST_CHECK(atoi(hv) == 5, "matches are highlighted in the preview too (%s)", hv);
            st_snapshot_window(d, "24-find.png");
            /* replace */
            ctrl_showFindReplace(d->ctrl, S("mdShowFindReplace:"), nil);
            ST_CHECK(!getB(d->repl_field, "isHidden"), "⌥⌘F shows the replace row");
            send1(d->repl_field, "setStringValue:", NSS("pear"));
            find_select(d, 0);
            ctrl_replaceOne(d->ctrl, S("mdReplace:"), nil);
            ST_CHECK(!strncmp(st_text(d), "pear Apple", 10) && d->nhits == 4 && sel_range(d).location == 5,
                     "替换 replaces the current match and moves to the next (%.20s)", st_text(d));
            st_opt(d, FIND_REGEX, 1);
            st_query(d, "(\\w+) pie");
            send1(d->repl_field, "setStringValue:", NSS("$1 tart"));
            find_select(d, 0);
            ctrl_replaceOne(d->ctrl, S("mdReplace:"), nil);
            ST_CHECK(strstr(st_text(d), "apple tart\n") != NULL, "regular-expression replace uses $1");
            st_opt(d, FIND_REGEX, 0);
            st_query(d, "apple");
            st_undo_boundary();
            st_after(0.3, ^{
                long n = find_replace_all(d);
                st_undo_boundary();
                ST_CHECK(n == 4 && !strstr(st_text(d), "pple") && !strcmp(st_count(d), "已替换 4 处"),
                         "全部替换: %ld, %s", n, st_count(d));
                st_after(0.3, ^{
                    send(send(d->tv, "undoManager"), "undo");
                    ST_CHECK(!strcmp(st_text(d), "pear Apple apple tart\nbanana APPLE\n\n## Apple heading\n"),
                             "one undo brings every replacement back: %s", st_text(d));
                    /* reading mode: the editor is hidden, the match is selected in the preview */
                    set_mode(d, MODE_PREVIEW);
                    st_after(0.6, ^{
                        st_query(d, "banana");
                        st_after(0.5, ^{
                            st_js(d, "window.getSelection().toString()", ^(const char *sv) {
                                ST_CHECK(!strcmp(sv, "banana"), "in reading mode the match is selected in the preview (%s)", sv);
                                run_js(d, "window.getSelection().removeAllRanges()");
                                ctrl_findCommand(d->ctrl, S("control:textView:doCommandBySelector:"), d->find_field, nil, S("cancelOperation:"));
                                ST_CHECK(!d->find_shown && getB(d->find_bar, "isHidden") && getRect(d->split, "frame").size.height == h0 &&
                                             !st_hl_at(d, 0),
                                         "Esc closes the bar and clears the highlights");
                                set_mode(d, MODE_SPLIT);
                                set_sel(d, MSG(NSRange, id)(text_of(d), S("rangeOfString:"), NSS("heading")));
                                ctrl_useSelectionForFind(d->ctrl, S("mdUseSelectionForFind:"), nil);
                                ST_CHECK(d->find_shown && !strcmp(UTF8(send(d->find_field, "stringValue")), "heading") && d->nhits == 1,
                                         "⌘E searches for the selection");
                                set_text(d, NSS("abc123 abc123"));
                                ST_CHECK(!d->nhits && d->hit == -1, "switching documents clears old find ranges");
                                st_opt(d, FIND_REGEX, 1);
                                st_query(d, "(abc)(?=123)");
                                send1(d->repl_field, "setStringValue:", NSS("$1!"));
                                ST_CHECK(find_replace_all(d) == 2 && !strcmp(st_text(d), "abc!123 abc!123"),
                                         "lookahead replacements keep the captures from the full document");
                                st_opt(d, FIND_REGEX, 0);
                                hide_find(d);
                                d->dirty = 0;
                                send(d->window, "close");
                                next();
                            });
                        });
                    });
                });
            });
        });
    });
}

/* ---- shortcuts ---- */

static int st_cmd(const char *id) {
    for (int i = 0; i < g_ncmds; i++)
        if (!strcmp(g_cmds[i].id, id)) return i;
    return -1;
}

static const char *st_sc(const char *id) {
    static char out[48];
    int i = st_cmd(id);
    char key[16];
    unsigned long mods;
    out[0] = 0;
    if (i < 0) return "(none)";
    item_key(g_cmds[i].item, key, &mods);
    shortcut_text(key, mods, out, sizeof out);
    return out;
}

static id st_key_event(const char *chars, unsigned short code, unsigned long mods, id win) {
    return MSG(id, unsigned long, CGPoint, unsigned long, double, long, id, id, id, BOOL, unsigned short)(
        C("NSEvent"), S("keyEventWithType:location:modifierFlags:timestamp:windowNumber:context:characters:charactersIgnoringModifiers:isARepeat:keyCode:"),
        10, (CGPoint){0, 0}, mods, 0, getL(win, "windowNumber"), nil, NSS(chars), NSS(chars), NO, code);
}

static void st_shortcut_tests(void (^next)(void)) {
    Doc *d = doc_new(1);
    send1(d->window, "makeKeyAndOrderFront:", nil);
    set_mode(d, MODE_SPLIT);
    set_text(d, NSS("word"));
    st_reset_page(2);
    ST_CHECK(g_ncmds > 60, "every menu command is listed (%d)", g_ncmds);
    ST_CHECK(!strcmp(st_sc("fmtTOC:#0"), "⌃⌘T") && !strcmp(st_sc("toggleSync:#0"), "⌥⌘Y") && !strcmp(st_sc("mdReplace:#0"), "⌥⌘R") &&
                 !strcmp(st_sc("mdReplaceAll:#0"), "⌥⇧⌘R"),
             "commands that had none got shortcuts (目录 %s, 同步滚动 %s, 替换 %s, 全部替换 %s)", st_sc("fmtTOC:#0"), st_sc("toggleSync:#0"),
             st_sc("mdReplace:#0"), st_sc("mdReplaceAll:#0"));
    int dup = 0;
    for (int i = 0; i < g_ncmds; i++) {
        char k[16];
        unsigned long m;
        item_key(g_cmds[i].item, k, &m);
        if (k[0] && shortcut_owner(k, m, i) >= 0) dup++;
    }
    ST_CHECK(!dup, "no two commands share a default shortcut (%d)", dup);
    ST_CHECK(!strcmp(st_item_tip(d, "bold"), "粗体 (⌘B)"), "toolbar tooltip shows the shortcut (%s)", st_item_tip(d, "bold"));
    app_showPreferences(g_app_delegate, S("showPreferences:"), nil);
    id tabs = send(send(g_prefs, "contentViewController"), "tabViewItems");
    ST_CHECK(acount(tabs) == 4 && !strcmp(UTF8(send(aget(tabs, 3), "label")), "快捷键"), "首选项 has a 快捷键 page");
    sendL(send(g_prefs, "contentViewController"), "setSelectedTabViewItemIndex:", 3);
    int bold = st_cmd("fmtBold:#0"), italic = st_cmd("fmtItalic:#0");
    /* record ⇧⌘J for 粗体 with a real key event through the recorder */
    app_scRecord(g_app_delegate, S("scRecord:"), g_sc_btns[bold]);
    ST_CHECK(!strcmp(UTF8(send(g_sc_btns[bold], "title")), "请按下快捷键…"), "clicking a shortcut starts recording");
    send1(NSApp, "sendEvent:", st_key_event("J", 38, K_CMD | K_SHIFT, g_prefs));
    ST_CHECK(g_sc_rec < 0 && !strcmp(st_sc("fmtBold:#0"), "⇧⌘J") && !strcmp(UTF8(send(g_sc_btns[bold], "title")), "⇧⌘J"),
             "pressing ⇧⌘J records it (%s)", st_sc("fmtBold:#0"));
    ST_CHECK(!strcmp(st_item_tip(d, "bold"), "粗体 (⇧⌘J)"), "… the tooltip follows (%s)", st_item_tip(d, "bold"));
    id saved = send1(send1(defaults(), "dictionaryForKey:", NSS("Shortcuts")), "objectForKey:", NSS("fmtBold:#0"));
    ST_CHECK(saved && !strcmp(UTF8(saved), "1179648:j"), "… and is saved (%s)", saved ? UTF8(saved) : "nil");
    /* the menu item that now answers ⇧⌘J is 粗体 (sending the key itself needs this app to be frontmost) */
    id owner = nil;
    for (int i = 0; i < g_ncmds; i++)
        if (!strcmp(UTF8(send(g_cmds[i].item, "keyEquivalent")), "j") && getL(g_cmds[i].item, "keyEquivalentModifierMask") == (K_CMD | K_SHIFT))
            owner = g_cmds[i].item;
    set_sel(d, (NSRange){0, 4});
    if (owner) MSG(BOOL, SEL, id, id)(NSApp, S("sendAction:to:from:"), MSG(SEL)(owner, S("action")), d->ctrl, owner);
    ST_CHECK(owner && !strcmp(st_text(d), "**word**"), "the new shortcut runs 粗体 (%s)", st_text(d));
    /* conflicts, invalid keys, clearing, cancelling */
    sc_key(italic, 38, K_CMD | K_SHIFT, NSS("J"), NSS("j"));
    ST_CHECK(!strcmp(st_sc("fmtItalic:#0"), "⇧⌘J") && !strcmp(st_sc("fmtBold:#0"), "") &&
                 strstr(UTF8(send(g_sc_hint, "stringValue")), "粗体") && !strcmp(UTF8(send(g_sc_btns[bold], "title")), "未设置"),
             "taking a used shortcut removes it from the other command: %s", UTF8(send(g_sc_hint, "stringValue")));
    ST_CHECK(sc_key(bold, 40, 0, NSS("k"), NSS("k")) == 0 && !strcmp(st_sc("fmtBold:#0"), "") &&
                 strstr(UTF8(send(g_sc_hint, "stringValue")), "⌘"),
             "a key without ⌘ or ⌃ is refused");
    ST_CHECK(sc_key(italic, 53, 0, NSS("\x1b"), NSS("\x1b")) == 1 && !strcmp(st_sc("fmtItalic:#0"), "⇧⌘J"), "Esc cancels");
    sc_key(italic, 51, 0, NSS("\x7f"), NSS("\x7f"));
    ST_CHECK(!strcmp(st_sc("fmtItalic:#0"), ""), "Delete clears");
    sc_key(bold, 122, 0, NSS("\xef\x9c\x84"), NSS("\xef\x9c\x84")); /* F1 */
    ST_CHECK(!strcmp(st_sc("fmtBold:#0"), "F1"), "function keys work alone (%s)", st_sc("fmtBold:#0"));
    /* saved shortcuts come back at the next launch */
    char k0[16];
    unsigned long m0;
    snprintf(k0, sizeof k0, "%s", g_cmds[bold].def_key);
    m0 = g_cmds[bold].def_mods;
    cmd_set(bold, k0, m0); /* fresh menus */
    shortcuts_apply_saved();
    ST_CHECK(!strcmp(st_sc("fmtBold:#0"), "F1") && !strcmp(st_sc("fmtItalic:#0"), ""), "saved shortcuts are applied at launch");
    send1(g_sc_search, "setStringValue:", NSS("替换"));
    sc_layout();
    int shown = 0;
    for (int i = 0; i < g_sc_n; i++) shown += !getB(g_sc_rows[i], "isHidden");
    ST_CHECK(shown >= 3 && shown < 8, "searching filters the list (%d rows for 替换)", shown);
    send1(g_sc_search, "setStringValue:", NSS(""));
    sc_layout();
    st_after(0.6, ^{
        st_snapshot_any(g_prefs, "25-shortcuts.png");
        st_reset_page(2);
        ST_CHECK(!strcmp(st_sc("fmtBold:#0"), "⌘B") && !strcmp(st_sc("fmtItalic:#0"), "⌘I") &&
                     !send1(defaults(), "objectForKey:", NSS("Shortcuts")),
                 "恢复默认 restores every shortcut");
        g_lang_pref = LANG_EN;
        apply_language();
        ST_CHECK(!strcmp(st_item_tip(d, "bold"), "Bold (⌘B)"), "tooltips follow the language (%s)", st_item_tip(d, "bold"));
        g_lang_pref = LANG_HANS;
        apply_language();
        send(g_prefs, "close");
        d->dirty = 0;
        send(d->window, "close");
        next();
    });
}

/* ---- Handoff: iCloud Drive documents are offered with the reading position ---- */

static const char *st_ui_str(Doc *d, const char *key) {
    id v = d->activity ? send1(send(d->activity, "userInfo"), "objectForKey:", NSS(key)) : nil;
    return v ? UTF8(send(v, "description")) : "(none)";
}

static void st_handoff_tests(void (^next)(void)) {
    char dir[1200], file[1400], link[1300];
    snprintf(dir, sizeof dir, "%s/icloud/Library/Mobile Documents/com~apple~CloudDocs/笔记", g_st_dir);
    snprintf(file, sizeof file, "%s/接力.md", dir);
    st_write(g_st_dir, "icloud/Library/Mobile Documents/com~apple~CloudDocs/笔记/", NULL);
    Buf b;
    buf_init(&b);
    buf_puts(&b, "# 接力\n\n");
    for (int i = 2; i < 300; i++) buf_printf(&b, "第 %d 行\n\n", i);
    write_file(file, b.data, b.len);
    buf_free(&b);
    snprintf(link, sizeof link, "%s/handoff-link.md", g_st_dir);
    unlink(link);
    symlink(file, link);
    open_path(link); /* through a symlink: the real path is what counts */
    Doc *d = g_docs;
    send1(d->window, "makeKeyAndOrderFront:", nil);
    set_mode(d, MODE_SPLIT);
    ST_CHECK(d->activity && !strcmp(UTF8(send(d->activity, "activityType")), "local.mdeditor.document") &&
                 getB(d->activity, "isEligibleForHandoff") && !strcmp(UTF8(send(d->activity, "title")), "接力.md"),
             "an iCloud Drive document is offered for Handoff");
    ST_CHECK(!strcmp(st_ui_str(d, "path"), "com~apple~CloudDocs/笔记/接力.md") && !strcmp(st_ui_str(d, "v"), "1"),
             "userInfo path is the part after Mobile Documents (%s), v = %s", st_ui_str(d, "path"), st_ui_str(d, "v"));
    id types = send1(send(send(C("NSBundle"), "mainBundle"), "infoDictionary"), "objectForKey:", NSS("NSUserActivityTypes"));
    ST_CHECK(types && MSG(BOOL, id)(types, S("containsObject:"), NSS("local.mdeditor.document")), "Info.plist declares the activity type");
    ST_CHECK(!g_docs->next || !g_docs->next->activity, "documents outside iCloud Drive are not offered");
    st_scroll_editor_to_line(d, 100);
    st_after(0.8, ^{
        double line = atof(st_ui_str(d, "line"));
        ST_CHECK(line > 99.5 && line < 100.5, "scrolling updates the reading position (line %s, want ≈100)", st_ui_str(d, "line"));
        set_mode(d, MODE_PREVIEW);
        st_after(0.8, ^{
            st_scroll_preview_to_line(d, 200);
            st_after(1.0, ^{
                double pl = atof(st_ui_str(d, "line"));
                ST_CHECK(pl > 198.5 && pl < 201.5, "in reading mode the preview's top line is used (%s, want ≈200)", st_ui_str(d, "line"));
                fprintf(g_st_report, "INFO  handoff userInfo: path=%s line=%s v=%s\n", st_ui_str(d, "path"), st_ui_str(d, "line"), st_ui_str(d, "v"));
                char out[1300];
                snprintf(out, sizeof out, "%s/handoff-local.md", g_st_dir);
                unlink(out);
                doc_write(d, NSS(out));
                ST_CHECK(!d->activity, "saved outside iCloud Drive: no longer offered");
                set_mode(d, MODE_SPLIT);
                d->dirty = 0;
                send(d->window, "close");
                next();
            });
        });
    });
}

/* ---- Handoff, iPad → Mac: continuing the activity opens the file at the line ---- */

static void st_handoff_receive_tests(void (^next)(void)) {
    snprintf(g_mobile_docs, sizeof g_mobile_docs, "%s/icloud/Library/Mobile Documents", g_st_dir);
    ST_CHECK(!handoff_local_path("../x.md") && !handoff_local_path("/etc/x.md") && !handoff_local_path("a/../../b.md") &&
                 handoff_local_path("com~apple~CloudDocs/笔记/接力.md"),
             "only plain relative iCloud paths are accepted");
    ST_CHECK(handoff_receive("com~apple~CloudDocs/笔记/图.png", 0) == HO_BAD, "only Markdown files are opened");
    ST_CHECK(handoff_receive("com~apple~CloudDocs/笔记/没有这个.md", 0) == HO_MISSING, "a file that is not in iCloud Drive is reported");
    id act = send1(send(C("NSUserActivity"), "alloc"), "initWithActivityType:", NSS("local.mdeditor.document"));
    id keys[3] = {NSS("path"), NSS("line"), NSS("v")};
    id vals[3] = {NSS("com~apple~CloudDocs/笔记/接力.md"), num_d(150.25), num_l(1)};
    send1(act, "setUserInfo:", dict(keys, vals, 3));
    BOOL will = app_willContinueActivity(g_app_delegate, S("application:willContinueUserActivityWithType:"), NSApp, NSS("local.mdeditor.document"));
    BOOL ok = app_continueActivity(g_app_delegate, S("application:continueUserActivity:restorationHandler:"), NSApp, act, nil);
    id other = send1(send(C("NSUserActivity"), "alloc"), "initWithActivityType:", NSS("com.example.other"));
    BOOL no = app_continueActivity(g_app_delegate, S("application:continueUserActivity:restorationHandler:"), NSApp, other, nil);
    release(act);
    release(other);
    Doc *d = g_docs;
    ST_CHECK(will && ok && !no && d->path && strstr(UTF8(d->path), "笔记/接力.md"), "continuing the activity opens the iCloud file");
    st_after(1.0, ^{
        double top = st_editor_top(d);
        ST_CHECK(top > 149.7 && top < 150.8, "… at the handed-off line (editor top %.2f, want 150.25)", top);
        st_js(d, "mdTopLine().toFixed(2)", ^(const char *pv) {
            ST_CHECK(atof(pv) > 148.5 && atof(pv) < 152, "… in the preview too (%s)", pv);
            set_mode(d, MODE_PREVIEW);
            st_after(0.6, ^{
                int n = 0;
                for (Doc *x = g_docs; x; x = x->next) n++;
                ST_CHECK(handoff_receive("com~apple~CloudDocs/笔记/接力.md", 250) == HO_OPENED, "a second handoff to an open file");
                int n2 = 0;
                for (Doc *x = g_docs; x; x = x->next) n2++;
                st_after(0.8, ^{
                    st_js(d, "mdTopLine().toFixed(2)", ^(const char *pv2) {
                        ST_CHECK(n2 == n && atof(pv2) > 248.5 && atof(pv2) < 252, "… reuses its window and jumps there in reading mode (%s)", pv2);
                        id appm = send(MSG(id, long)(send(NSApp, "mainMenu"), S("itemAtIndex:"), 0), "submenu");
                        id mk = nil;
                        for (long i = 0; i < getL(appm, "numberOfItems"); i++)
                            if (MSG(SEL)(MSG(id, long)(appm, S("itemAtIndex:"), i), S("action")) == S("makeDefaultApp:")) mk = MSG(id, long)(appm, S("itemAtIndex:"), i);
                        ST_CHECK(mk != nil, "app menu offers 设为 Markdown 文件的默认应用");
                        g_mobile_docs[0] = 0;
                        set_mode(d, MODE_SPLIT);
                        d->dirty = 0;
                        send(d->window, "close");
                        next();
                    });
                });
            });
        });
    });
}

/* ---- Handoff for documents opened from the web: {url, line, v} ---- */

static void st_handoff_url_tests(void (^next)(void)) {
    const char *base = getenv("MD_SELFTEST_HTTP");
    if (!base) { next(); return; }
    char url[512];
    snprintf(url, sizeof url, "%s/docs/long.md", base);
    char *url_c = strdup(url);
    open_remote(parse_remote(url));
    Doc *d = g_docs;
    ST_CHECK(!d->activity, "nothing is offered while downloading");
    st_after(1.5, ^{
        id info = d->activity ? send(d->activity, "userInfo") : nil;
        id u = send1(info, "objectForKey:", NSS("url"));
        ST_CHECK(d->activity && u && !strcmp(UTF8(u), url_c) && !send1(info, "objectForKey:", NSS("path")) &&
                     !strcmp(UTF8(send(d->activity, "title")), "long.md"),
                 "a downloaded document is offered by url, without path (%s)", u ? UTF8(u) : "nil");
        st_scroll_editor_to_line(d, 100);
        st_after(0.8, ^{
            double l = atof(st_ui_str(d, "line"));
            ST_CHECK(l > 99.5 && l < 100.5, "… with the reading position (%s)", st_ui_str(d, "line"));
            /* receiving: the same address in an unchanged window jumps there */
            int n = st_doc_count();
            id act = send1(send(C("NSUserActivity"), "alloc"), "initWithActivityType:", NSS("local.mdeditor.document"));
            id keys[3] = {NSS("url"), NSS("line"), NSS("v")};
            id vals[3] = {NSS(url_c), num_d(250.5), num_l(1)};
            send1(act, "setUserInfo:", dict(keys, vals, 3));
            BOOL ok = app_continueActivity(g_app_delegate, S("application:continueUserActivity:restorationHandler:"), NSApp, act, nil);
            release(act);
            st_after(0.8, ^{
                double top = st_editor_top(d);
                ST_CHECK(ok && st_doc_count() == n && top > 250 && top < 251, "receiving its url reuses the window and jumps (editor top %.2f)", top);
                /* a fresh download from a handoff: scrolls after it arrives */
                d->dirty = 1; /* an edited window is not reused */
                id act2 = send1(send(C("NSUserActivity"), "alloc"), "initWithActivityType:", NSS("local.mdeditor.document"));
                id keys2[3] = {NSS("url"), NSS("line"), NSS("v")};
                id vals2[3] = {NSS(url_c), num_d(120), num_l(1)};
                send1(act2, "setUserInfo:", dict(keys2, vals2, 3));
                app_continueActivity(g_app_delegate, S("application:continueUserActivity:restorationHandler:"), NSApp, act2, nil);
                release(act2);
                Doc *e = g_docs;
                ST_CHECK(e != d && e->downloading, "… an edited window is left alone: a new download starts");
                st_after(1.8, ^{
                    double t2 = st_editor_top(e);
                    st_js(e, "mdTopLine().toFixed(2)", ^(const char *pv) {
                        ST_CHECK(t2 > 119.5 && t2 < 120.5 && atof(pv) > 118.5 && atof(pv) < 121.5,
                                 "… and shows the handed-off line once downloaded (editor %.2f, preview %s)", t2, pv);
                        id bad = send1(send(C("NSUserActivity"), "alloc"), "initWithActivityType:", NSS("local.mdeditor.document"));
                        id kb[2] = {NSS("url"), NSS("line")};
                        id vb[2] = {NSS("file:///etc/hosts"), num_d(0)};
                        send1(bad, "setUserInfo:", dict(kb, vb, 2));
                        int before = st_doc_count();
                        BOOL r = app_continueActivity(g_app_delegate, S("application:continueUserActivity:restorationHandler:"), NSApp, bad, nil);
                        release(bad);
                        ST_CHECK(!r && st_doc_count() == before, "only http(s) urls are accepted");
                        /* saved locally: path rules (outside iCloud Drive: no longer offered; inside: offered by path) */
                        char out[1300];
                        snprintf(out, sizeof out, "%s/handoff-url-local.md", g_st_dir);
                        unlink(out);
                        doc_write(e, NSS(out));
                        ST_CHECK(!e->activity, "saved outside iCloud Drive: no longer offered");
                        snprintf(out, sizeof out, "%s/icloud/Library/Mobile Documents/com~apple~CloudDocs/笔记/从网上.md", g_st_dir);
                        unlink(out);
                        doc_write(d, NSS(out));
                        id info2 = d->activity ? send(d->activity, "userInfo") : nil;
                        ST_CHECK(info2 && !send1(info2, "objectForKey:", NSS("url")) &&
                                     !strcmp(UTF8(send1(info2, "objectForKey:", NSS("path"))), "com~apple~CloudDocs/笔记/从网上.md"),
                                 "saved into iCloud Drive: offered by path instead");
                        free(url_c);
                        e->dirty = d->dirty = 0;
                        send(e->window, "close");
                        send(d->window, "close");
                        next();
                    });
                });
            });
        });
    });
}

/* Insert table: a sheet asks for columns and rows. */
static void st_table_tests(void (^next)(void)) {
    Doc *e = doc_new(1);
    send1(e->window, "makeKeyAndOrderFront:", nil);
    set_mode(e, MODE_SPLIT);
    set_text(e, NSS("before"));
    set_sel(e, (NSRange){6, 0});
    send1(defaults(), "removeObjectForKey:", NSS("TableColumns"));
    send1(defaults(), "removeObjectForKey:", NSS("TableRows"));
    ctrl_fmtTable(e->ctrl, S("fmtTable:"), nil);
    st_after(0.6, ^{
        id a = g_table_alert;
        ST_CHECK(a && send(e->window, "attachedSheet") == send(a, "window"), "插入表格 asks in a sheet");
        id sub = a ? send(send(a, "accessoryView"), "subviews") : nil;
        id fc = nil, fr = nil;
        for (unsigned long i = 0; i < acount(sub); i++)
            if (!strcmp(object_getClassName(aget(sub, i)), "NSTextField") && getB(aget(sub, i), "isEditable")) {
                if (!fc) fc = aget(sub, i);
                else fr = aget(sub, i);
            }
        ST_CHECK(fc && fr && getL(fc, "integerValue") == 3 && getL(fr, "integerValue") == 2,
                 "defaults: 3 columns, 2 rows (%ld × %ld)", fc ? getL(fc, "integerValue") : -1, fr ? getL(fr, "integerValue") : -1);
        st_snapshot_any(send(a, "window"), "15-table-sheet.png");
        send1(fc, "setStringValue:", NSS("4"));
        send1(fr, "setStringValue:", NSS("5"));
        send1(aget(send(a, "buttons"), 0), "performClick:", nil);
        st_after(0.8, ^{
            const char *t = st_text(e);
            const char *want = "before\n\n| 列 1 | 列 2 | 列 3 | 列 4 |\n| --- | --- | --- | --- |\n";
            int body = 0;
            for (const char *p = strstr(t, "| --- | --- | --- | --- |\n"); p && (p = strstr(p + 1, "\n|     |     |     |     |")); ) body++;
            ST_CHECK(!strncmp(t, want, strlen(want)) && body == 5, "inserts 4 columns × 5 rows (%d body rows)", body);
            NSRange r = sel_range(e);
            ST_CHECK(!strcmp(UTF8(substr(text_of(e), r)), "列 1"), "first header cell is selected for typing");
            st_js(e, "[document.querySelectorAll('#content th').length, document.querySelectorAll('#content tbody tr').length].join(',')",
                  ^(const char *v) {
                      ST_CHECK(!strcmp(v, "4,5"), "preview shows the 4 × 5 table (%s)", v);
                      /* remembered next time; cancel inserts nothing; out-of-range numbers are clamped */
                      char *before = strdup(st_text(e));
                      ctrl_fmtTable(e->ctrl, S("fmtTable:"), nil);
                      st_after(0.5, ^{
                          id a2 = g_table_alert;
                          id s2 = send(send(a2, "accessoryView"), "subviews");
                          id c2 = nil, r2 = nil;
                          for (unsigned long i = 0; i < acount(s2); i++)
                              if (!strcmp(object_getClassName(aget(s2, i)), "NSTextField") && getB(aget(s2, i), "isEditable")) {
                                  if (!c2) c2 = aget(s2, i);
                                  else r2 = aget(s2, i);
                              }
                          ST_CHECK(getL(c2, "integerValue") == 4 && getL(r2, "integerValue") == 5, "remembers the last size");
                          send1(aget(send(a2, "buttons"), 1), "performClick:", nil);
                          st_after(0.5, ^{
                              ST_CHECK(!strcmp(before, st_text(e)), "取消 inserts nothing");
                              free(before);
                              set_text(e, NSS(""));
                              ctrl_fmtTable(e->ctrl, S("fmtTable:"), nil);
                              st_after(0.5, ^{
                                  id a3 = g_table_alert;
                                  id s3 = send(send(a3, "accessoryView"), "subviews");
                                  int k = 0;
                                  for (unsigned long i = 0; i < acount(s3); i++)
                                      if (!strcmp(object_getClassName(aget(s3, i)), "NSTextField") && getB(aget(s3, i), "isEditable"))
                                          send1(aget(s3, i), "setStringValue:", NSS(k++ ? "0" : "999"));
                                  send1(aget(send(a3, "buttons"), 0), "performClick:", nil);
                                  st_after(0.5, ^{
                                      const char *t3 = st_text(e);
                                      int pipes = 0;
                                      for (const char *p = t3; *p && *p != '\n'; p++) pipes += *p == '|';
                                      int lines = 0;
                                      for (const char *p = t3; *p; p++) lines += *p == '\n';
                                      ST_CHECK(pipes == TABLE_MAX_COLS + 1 && lines == 3, "out-of-range sizes are clamped (%d columns, %d rows)",
                                               pipes - 1, lines - 2);
                                      send1(defaults(), "removeObjectForKey:", NSS("TableColumns"));
                                      send1(defaults(), "removeObjectForKey:", NSS("TableRows"));
                                      e->dirty = 0;
                                      send(e->window, "close");
                                      next();
                                  });
                              });
                          });
                      });
                  });
        });
    });
}

/* Preferences: fonts and sizes for the editor, the preview and code blocks. */
static void st_prefs_tests(void (^next)(void)) {
    Doc *e = doc_new(1);
    set_text(e, NSS("# Title\n\nBody text here.\n\n```c\nint x = 1;\n```\n"));
    set_mode(e, MODE_SPLIT);
    app_showPreferences(g_app_delegate, S("showPreferences:"), nil);
    ST_CHECK(g_prefs && getB(g_prefs, "isVisible"), "首选项 window opens");
    id pref_item = nil;
    id appm = send(MSG(id, long)(send(NSApp, "mainMenu"), S("itemAtIndex:"), 0), "submenu");
    for (long i = 0; i < getL(appm, "numberOfItems"); i++) {
        id it = MSG(id, long)(appm, S("itemAtIndex:"), i);
        if (MSG(SEL)(it, S("action")) == S("showPreferences:")) pref_item = it;
    }
    ST_CHECK(pref_item && !strcmp(UTF8(send(pref_item, "keyEquivalent")), ","), "app menu has 首选项… ⌘,");
    long nmono = 0;
    for (long i = 0; i < getL(g_pf_pop[PF_EDITOR], "numberOfItems"); i++)
        if (!strcmp(UTF8(send(MSG(id, long)(g_pf_pop[PF_EDITOR], S("itemAtIndex:"), i), "title")), "其他字体")) nmono = i;
    ST_CHECK(nmono > 3, "editor font menu lists monospaced families first (%ld)", nmono - 3);

    /* pick fonts the way a user does: choose a menu item, type a size, click the stepper */
    sendL(g_pf_pop[PF_EDITOR], "selectItemAtIndex:", MSG(long, id)(g_pf_pop[PF_EDITOR], S("indexOfItemWithRepresentedObject:"), NSS("Menlo")));
    app_prefsChanged(g_app_delegate, S("prefsChanged:"), g_pf_pop[PF_EDITOR]);
    sendL(g_pf_field[PF_EDITOR], "setIntegerValue:", 17);
    app_prefsChanged(g_app_delegate, S("prefsChanged:"), g_pf_field[PF_EDITOR]);
    sendL(g_pf_pop[PF_BODY], "selectItemAtIndex:", MSG(long, id)(g_pf_pop[PF_BODY], S("indexOfItemWithRepresentedObject:"), NSS("Georgia")));
    app_prefsChanged(g_app_delegate, S("prefsChanged:"), g_pf_pop[PF_BODY]);
    sendL(g_pf_field[PF_BODY], "setIntegerValue:", 20);
    app_prefsChanged(g_app_delegate, S("prefsChanged:"), g_pf_field[PF_BODY]);
    sendL(g_pf_pop[PF_CODE], "selectItemAtIndex:", MSG(long, id)(g_pf_pop[PF_CODE], S("indexOfItemWithRepresentedObject:"), NSS("Courier New")));
    app_prefsChanged(g_app_delegate, S("prefsChanged:"), g_pf_pop[PF_CODE]);
    sendD(g_pf_step[PF_CODE], "setDoubleValue:", 18); /* stepper clicks from 14 */
    app_prefsChanged(g_app_delegate, S("prefsChanged:"), g_pf_step[PF_CODE]);
    ST_CHECK(getL(g_pf_field[PF_CODE], "integerValue") == 18, "stepper updates the size field (%ld)", getL(g_pf_field[PF_CODE], "integerValue"));

    id bf = st_attr_font(e, 9); /* "Body text" */
    unsigned long code_at = MSG(NSRange, id)(text_of(e), S("rangeOfString:"), NSS("int x")).location;
    id cf = st_attr_font(e, code_at);
    ST_CHECK(!strcmp(UTF8(send(bf, "familyName")), "Menlo") && getD(bf, "pointSize") == 17,
             "editor text uses the editor font (%s %.0f)", UTF8(send(bf, "familyName")), getD(bf, "pointSize"));
    ST_CHECK(!strcmp(UTF8(send(cf, "familyName")), "Courier New") && getD(cf, "pointSize") == 18,
             "editor code block uses the code font (%s %.0f)", UTF8(send(cf, "familyName")), getD(cf, "pointSize"));
    sendL(g_pf_field[PF_BODY], "setIntegerValue:", 200);
    app_prefsChanged(g_app_delegate, S("prefsChanged:"), g_pf_field[PF_BODY]);
    ST_CHECK(g_fp[PF_BODY].size == FONT_MAX && getL(g_pf_field[PF_BODY], "integerValue") == FONT_MAX, "sizes are clamped (%.0f)", g_fp[PF_BODY].size);
    sendL(g_pf_field[PF_BODY], "setIntegerValue:", 20);
    app_prefsChanged(g_app_delegate, S("prefsChanged:"), g_pf_field[PF_BODY]);

    st_after(0.8, ^{
        st_snapshot_any(g_prefs, "13-preferences.png");
        st_js(e, "(function(){var b=getComputedStyle(document.body),p=getComputedStyle(document.querySelector('pre')),"
                 "c=getComputedStyle(document.querySelector('pre code'));"
                 "return [b.fontFamily.split(',')[0],b.fontSize,p.fontSize,c.fontFamily.split(',')[0]].join('|');})()",
              ^(const char *v) {
                  ST_CHECK(!strcmp(v, "Georgia|20px|18px|\"Courier New\""), "preview body / code fonts: %s", v);
                  st_snapshot_window(e, "14-fonts.png");
                  ctrl_fontBigger(e->ctrl, S("fontBigger:"), nil);
                  ST_CHECK(g_fp[PF_EDITOR].size == 18 && g_fp[PF_BODY].size == 21 && g_fp[PF_CODE].size == 19 && getL(g_pf_field[PF_EDITOR], "integerValue") == 18,
                           "⌘+ enlarges all three and updates the window (%.0f %.0f %.0f)", g_fp[PF_EDITOR].size, g_fp[PF_BODY].size, g_fp[PF_CODE].size);
                  ST_CHECK(!strcmp(UTF8(send1(defaults(), "stringForKey:", NSS("CodeFont"))), "Courier New") &&
                           MSG(double, id)(defaults(), S("doubleForKey:"), NSS("PreviewFontSize")) == 21,
                           "font settings are saved");
                  app_prefsReset(g_app_delegate, S("prefsReset:"), nil);
                  st_after(0.5, ^{
                      id bf2 = st_attr_font(e, 9);
                      ST_CHECK(g_fp[PF_EDITOR].size == 14 && g_fp[PF_BODY].size == 16 && g_fp[PF_CODE].size == 14 && !g_fp[PF_EDITOR].family[0] && !g_fp[PF_CODE].family[0] &&
                               getL(g_pf_pop[PF_CODE], "indexOfSelectedItem") == 0 && getD(bf2, "pointSize") == 14,
                               "恢复默认 restores the defaults");
                      st_js(e, "getComputedStyle(document.querySelector('pre')).fontSize", ^(const char *v2) {
                          ST_CHECK(!strcmp(v2, "14px"), "… in the preview too (%s)", v2);
                          send(g_prefs, "close");
                          e->dirty = 0;
                          send(e->window, "close");
                          next();
                      });
                  });
              });
    });
}

/* LaTeX math in the preview: rendered as real MathML layout, no errors. */
static void st_math_tests(Doc *d, void (^next)(void)) {
    int h = -1;
    for (int i = 0; i < d->nheads; i++)
        if (!strcmp(d->heads[i].text, "数学公式")) h = i;
    ST_CHECK(h >= 0, "sample has a math section in the outline");
    if (h < 0) { next(); return; }
    set_mode(d, MODE_PREVIEW);
    go_to_line(d, d->heads[h].line);
    st_after(0.8, ^{
        st_js(d, "(function(){var c=document.getElementById('content');"
                 "var f=c.querySelector('.math-display mfrac'), p=c.querySelector('p');"
                 "var lh=parseFloat(getComputedStyle(p).lineHeight)||26;"
                 "return [c.querySelectorAll('math').length, c.querySelectorAll('.math-display').length,"
                 "c.querySelectorAll('merror').length, Math.round(f.getBoundingClientRect().height), Math.round(lh),"
                 "c.querySelectorAll('mtable').length].join(',');})()",
              ^(const char *r) {
                  int nm = 0, nd = 0, ne = 0, fh = 0, lh = 0, nt = 0;
                  sscanf(r, "%d,%d,%d,%d,%d,%d", &nm, &nd, &ne, &fh, &lh, &nt);
                  ST_CHECK(nm >= 6 && nd == 4 && ne == 0, "math rendered: %d formulas, %d display blocks, %d errors", nm, nd, ne);
                  ST_CHECK(fh > 30, "fractions are laid out by the MathML engine (height %dpx)", fh);
                  ST_CHECK(nt >= 3, "matrix / cases / aligned tables present (%d)", nt);
                  st_snapshot_window(d, "10-math.png");
                  set_mode(d, MODE_SPLIT);
                  next();
              });
    });
}

static void st_page_zoom(Doc *d) {
    double font = g_fp[PF_EDITOR].size;
    sendD(d->zoom_slider, "setDoubleValue:", page_zoom_slider_position(150));
    MSG(BOOL, SEL, id)(d->zoom_slider, S("sendAction:to:"), S("pageZoomSlider:"), d->ctrl);
    ST_CHECK(g_page_zoom == 150 && getD(d->editor_view, "magnification") == 1.5 && getD(d->web, "pageZoom") == 1.5,
             "the page zoom slider scales both panes to 150%%");
    ST_CHECK(g_fp[PF_EDITOR].size == font && MSG(long, id)(defaults(), S("integerForKey:"), NSS("PageZoom")) == 150,
             "the page zoom is saved independently of the editor font");
    int index = cmd_index("pageZoomStep:", 0);
    ST_CHECK(index >= 0, "page zoom reset is listed in the menu");
    if (index >= 0)
        MSG(BOOL, SEL, id, id)(NSApp, S("sendAction:to:from:"), S("pageZoomStep:"), d->ctrl, g_cmds[index].item);
    ST_CHECK(getD(d->editor_view, "magnification") == 1.0 && getD(d->web, "pageZoom") == 1.0,
             "reset restores both panes to 100%%");
    set_page_zoom(PAGE_ZOOM_DEFAULT);
}

static void st_run(void) {
    const char *dir = getenv("MD_SELFTEST_DIR");
    const char *doc = getenv("MD_SELFTEST_DOC");
    snprintf(g_st_dir, sizeof g_st_dir, "%s", dir ? dir : "/tmp");
    char rp[1200];
    snprintf(rp, sizeof rp, "%s/report.txt", g_st_dir);
    g_st_report = fopen(rp, "w");

    /* the checks compare against Simplified Chinese text and default settings */
    int launch_lang = i18n_lang();
    g_lang_pref = LANG_HANS;
    apply_language();
    for (int k = 0; k < PF_COUNT; k++) {
        g_fp[k].family[0] = 0;
        memset(g_fp[k].color, 0, sizeof g_fp[k].color);
        g_fp[k].size = FP_DEFAULT_SIZE[k];
    }
    g_theme = THEME_SYSTEM, g_transparency = 0, g_bg_color[0] = g_accent[0] = 0;
    apply_settings();
    set_page_zoom(PAGE_ZOOM_DEFAULT);
    ST_CHECK(!strcmp(UTF8(send(MSG(id, long)(send(NSApp, "mainMenu"), S("itemAtIndex:"), 1), "title")), "文件"),
             "menus switch live from the launch language (%s) to 简体中文", i18n_code(launch_lang));

    open_path(doc);
    Doc *d = g_docs; /* newest document */
    ST_CHECK(d && d->path, "document opened: %s", d && d->path ? UTF8(d->path) : "-");
    if (!d) { st_finish(); return; }
    set_mode(d, MODE_SPLIT);
    ST_CHECK(d->nheads > 10, "outline has %d headings", d->nheads);
    ST_CHECK(getL(d->table, "numberOfRows") == d->nheads, "outline table rows = %ld", getL(d->table, "numberOfRows"));

    st_after(2.5, ^{
        if (!doc_alive(d)) {
            ST_CHECK(0, "test document closed before preview initialization");
            st_finish();
            return;
        }
        ST_CHECK(d->loaded, "preview page loaded");
        st_page_zoom(d);
        st_snapshot_window(d, "1-split.png");
        st_js(d, "[document.querySelectorAll('#content h2').length, document.querySelectorAll('.markdown-alert').length,"
                 " document.querySelectorAll('.tok-kw').length, document.querySelectorAll('table').length,"
                 " document.querySelectorAll('.footnotes li').length, document.querySelectorAll('nav.toc li').length,"
                 " document.querySelectorAll('input.task-list-item-checkbox').length].join(',')",
              ^(const char *r) {
                  int h2, al, kw, tb, fn, toc, cb;
                  int n = sscanf(r, "%d,%d,%d,%d,%d,%d,%d", &h2, &al, &kw, &tb, &fn, &toc, &cb);
                  ST_CHECK(n == 7 && h2 >= 8 && al == 3 && kw > 5 && tb == 1 && fn == 2 && toc > 10 && cb == 3,
                           "preview DOM h2/alerts/keywords/tables/footnotes/toc/checkboxes = %s", r);
              });

        /* outline navigation */
        go_to_line(d, d->heads[d->nheads - 1].line);
        NSRange sr = sel_range(d);
        ST_CHECK(sr.location == doc_line_start(d, d->heads[d->nheads - 1].line), "outline jump moves caret to heading");

        st_after(1.0, ^{
            st_snapshot_window(d, "2-scrolled.png");
            st_js(d, "Math.round(window.scrollY)", ^(const char *r) {
                ST_CHECK(atoi(r) > 300, "preview followed editor scroll (scrollY=%s)", r);
            });

            /* editing operations on a fresh document */
            Doc *e = doc_new(1);
            Buf many;
            buf_init(&many);
            for (int i = 0; i < 4096; i++) buf_puts(&many, "hello\n");
            buf_puts(&many, "LAST_LINE");
            set_text(e, NSS(buf_cstr(&many)));
            set_sel(e, (NSRange){0, slen(text_of(e))});
            line_op(e, LINE_INDENT, 0);
            ST_CHECK(strstr(st_text(e), "\n    LAST_LINE"), "indent preserves line 4097");
            line_op(e, LINE_OUTDENT, 0);
            ST_CHECK(!strcmp(st_text(e), many.data), "long selection round-trips without truncation");
            buf_free(&many);
            set_text(e, NSS("- [ ]\n> 12)   [X] done"));
            toggle_task(e, 0);
            toggle_task(e, 1);
            ST_CHECK(!strcmp(st_text(e), "- [x]\n> 12)   [ ] done"), "empty and spaced task boxes toggle");
            set_text(e, NSS("hello world"));
            set_sel(e, (NSRange){6, 5});
            ctrl_fmtBold(e->ctrl, S("fmtBold:"), nil);
            ST_CHECK(!strcmp(st_text(e), "hello **world**"), "bold wraps selection: %s", st_text(e));
            ctrl_fmtBold(e->ctrl, S("fmtBold:"), nil);
            ST_CHECK(!strcmp(st_text(e), "hello world"), "bold toggles off: %s", st_text(e));
            /* undo/redo across separate run-loop turns, as real key presses are */
            Doc *u = doc_new(1);
            set_text(u, NSS("undo me"));
            set_sel(u, (NSRange){0, 4});
            ctrl_fmtItalic(u->ctrl, S("fmtItalic:"), nil);
            st_after(0.3, ^{
                send(send(u->tv, "undoManager"), "undo");
                ST_CHECK(!strcmp(st_text(u), "undo me"), "undo reverts formatting: %s", st_text(u));
                send(send(u->tv, "undoManager"), "redo");
                ST_CHECK(!strcmp(st_text(u), "*undo* me"), "redo reapplies: %s", st_text(u));
            });

            set_text(e, NSS("- [ ] one"));
            set_sel(e, (NSRange){9, 0});
            MSG(void, SEL)(e->tv, S("doCommandBySelector:"), S("insertNewline:"));
            ST_CHECK(!strcmp(st_text(e), "- [ ] one\n- [ ] "), "Return continues task list: %s", st_text(e));
            MSG(void, SEL)(e->tv, S("doCommandBySelector:"), S("insertNewline:"));
            ST_CHECK(!strcmp(st_text(e), "- [ ] one\n"), "Return on empty item ends list: %s", st_text(e));

            set_text(e, NSS("9. nine"));
            set_sel(e, (NSRange){7, 0});
            MSG(void, SEL)(e->tv, S("doCommandBySelector:"), S("insertNewline:"));
            ST_CHECK(!strcmp(st_text(e), "9. nine\n10. "), "ordered list numbering: %s", st_text(e));

            set_text(e, NSS("- a\n- b"));
            set_sel(e, (NSRange){5, 0});
            MSG(void, SEL)(e->tv, S("doCommandBySelector:"), S("insertTab:"));
            ST_CHECK(!strcmp(st_text(e), "- a\n    - b"), "Tab indents list item: %s", st_text(e));
            MSG(void, SEL)(e->tv, S("doCommandBySelector:"), S("insertBacktab:"));
            ST_CHECK(!strcmp(st_text(e), "- a\n- b"), "Shift-Tab outdents: %s", st_text(e));

            set_text(e, NSS("Title"));
            id item = alloc_init("NSMenuItem");
            sendL(item, "setTag:", 2);
            ctrl_fmtHeading(e->ctrl, S("fmtHeading:"), item);
            ST_CHECK(!strcmp(st_text(e), "## Title"), "heading 2: %s", st_text(e));
            sendL(item, "setTag:", 3);
            ctrl_fmtHeading(e->ctrl, S("fmtHeading:"), item);
            ST_CHECK(!strcmp(st_text(e), "### Title"), "heading 3 replaces 2: %s", st_text(e));
            release(item);

            set_text(e, NSS("a\nb\nc"));
            set_sel(e, (NSRange){0, 5});
            ctrl_fmtOL(e->ctrl, S("fmtOL:"), nil);
            ST_CHECK(!strcmp(st_text(e), "1. a\n2. b\n3. c"), "ordered list over selection: %s", st_text(e));
            ctrl_fmtQuote(e->ctrl, S("fmtQuote:"), nil);
            ST_CHECK(!strcmp(st_text(e), "> 1. a\n> 2. b\n> 3. c"), "quote: %s", st_text(e));

            set_text(e, NSS("x\n- [ ] task"));
            toggle_task(e, 1);
            ST_CHECK(!strcmp(st_text(e), "x\n- [x] task"), "preview checkbox toggles source: %s", st_text(e));

            set_text(e, NSS("中文 text"));
            set_sel(e, (NSRange){0, 2});
            ctrl_fmtLink(e->ctrl, S("fmtLink:"), nil);
            ST_CHECK(!strcmp(st_text(e), "[中文](https://) text"), "link around CJK selection: %s", st_text(e));
            NSRange lr = sel_range(e);
            ST_CHECK(lr.location == 5 && lr.length == 8, "link selects URL placeholder (%lu,%lu)", lr.location, lr.length);

            /* view modes */
            /* every mode / outline combination: only visible panes, dividers between them */
            static const int seq[][2] = {{MODE_PREVIEW, 1}, {MODE_SPLIT, 1}, {MODE_EDITOR, 1}, {MODE_SPLIT, 0},
                                         {MODE_PREVIEW, 0}, {MODE_EDITOR, 0}, {MODE_SPLIT, 1}};
            for (size_t k = 0; k < sizeof seq / sizeof seq[0]; k++) {
                d->outline = seq[k][1];
                set_mode(d, seq[k][0]);
                id subs = send(d->split, "subviews");
                unsigned long want = (unsigned long)(seq[k][1] + (seq[k][0] != MODE_PREVIEW) + (seq[k][0] != MODE_EDITOR));
                double dv = getD(d->split, "dividerThickness"), W = getRect(d->split, "bounds").size.width;
                int ok = acount(subs) == want, hidden = 0;
                for (unsigned long i = 0; ok && i < acount(subs); i++) {
                    CGRect f = getRect(aget(subs, i), "frame");
                    hidden |= getB(aget(subs, i), "isHidden");
                    double next = i + 1 < acount(subs) ? getRect(aget(subs, i + 1), "frame").origin.x : W + dv;
                    if (f.size.width < 50 || f.origin.x + f.size.width + dv - next > 0.5 || next - (f.origin.x + f.size.width + dv) > 0.5)
                        ok = 0;
                }
                ST_CHECK(ok && !hidden, "layout mode=%d outline=%d: %lu panes tile the window exactly", seq[k][0], seq[k][1],
                         acount(subs));
            }
            ST_CHECK(send(d->tv, "window") == d->window && send(d->web, "window") == d->window, "panes re-attached after toggling");

            /* exports */
            char out[1200];
            snprintf(out, sizeof out, "%s/export.html", g_st_dir);
            Buf h;
            buf_init(&h);
            build_export_html(d, &h);
            write_file(out, h.data, h.len);
            ST_CHECK(h.len > 5000 && strstr(h.data, "<title>Markdown 语法示例</title>") && strstr(h.data, "disabled"),
                     "HTML export (%zu bytes)", h.len);
            buf_free(&h);
            snprintf(out, sizeof out, "%s/export.pdf", g_st_dir);
            unlink(out);
            send1(d->window, "makeKeyAndOrderFront:", nil);
            print_preview(d, file_url(NSS(out)));

            st_after(4.0, ^{
                char pdf[1200];
                snprintf(pdf, sizeof pdf, "%s/export.pdf", g_st_dir);
                size_t len = 0;
                char *data = read_file(pdf, &len);
                int pages = 0;
                for (size_t i = 0; data && i + 10 < len; i++)
                    if (!memcmp(data + i, "/Type /Page", 11) && data[i + 11] != 's') pages++;
                ST_CHECK(len > 10000 && pages >= 2, "PDF export: %zu bytes, %d pages", len, pages);
                free(data);

                /* dark appearance */
                id dark = send1(C("NSAppearance"), "appearanceNamed:", NSS("NSAppearanceNameDarkAqua"));
                send1(NSApp, "setAppearance:", dark);
                go_to_line(d, 0);
                st_after(1.5, ^{
                    st_snapshot_window(d, "3-dark.png");
                    d->outline = 0;
                    set_mode(d, MODE_PREVIEW);
                    set_mode(d, MODE_EDITOR);
                    set_mode(d, MODE_SPLIT);
                    st_after(0.8, ^{
                        st_snapshot_window(d, "5-toggled-no-outline.png");
                        d->outline = 1;
                        set_mode(d, MODE_EDITOR);
                        set_mode(d, MODE_PREVIEW);
                        st_after(1.0, ^{
                            st_snapshot_window(d, "4-reading.png");
                            st_outline_tests(d, ^{ st_math_tests(d, ^{ st_sync_tests(d, ^{ st_mode_keep_tests(d, ^{ st_selection_tests(^{ st_prefs_tests(^{ st_look_tests(^{ st_lang_layout_tests(^{ st_table_tests(^{ st_format_state_tests(^{ st_find_tests(^{ st_shortcut_tests(^{ st_folder_tests(^{ st_remote_tests(^{ st_handoff_tests(^{ st_handoff_receive_tests(^{ st_handoff_url_tests(^{ st_finish(); }); }); }); }); }); }); }); }); }); }); }); }); }); }); }); }); });
                        });
                    });
                });
            });
        });
    });
}
