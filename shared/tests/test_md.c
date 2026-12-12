/* Unit tests for the Markdown renderer.  Run: make test */
#include "../src/buf.h"
#include "../src/markdown.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *name, *in, *out;
} Case;

static const Case cases[] = {
    {"atx", "# H1\n###### H6\n####### no", "<h1 id=\"h1\">H1</h1>\n<h6 id=\"h6\">H6</h6>\n<p>####### no</p>\n"},
    {"atx closing", "## Title ##", "<h2 id=\"title\">Title</h2>\n"},
    {"atx needs space", "#nope", "<p>#nope</p>\n"},
    {"setext", "Title\n=====\n\nSub\n---", "<h1 id=\"title\">Title</h1>\n<h2 id=\"sub\">Sub</h2>\n"},
    {"dup slugs", "# A\n# A", "<h1 id=\"a\">A</h1>\n<h1 id=\"a-1\">A</h1>\n"},
    {"cjk slug", "# 你好，世界", "<h1 id=\"你好世界\">你好，世界</h1>\n"},
    {"para soft break", "a\nb", "<p>a\nb</p>\n"},
    {"hard break spaces", "a  \nb", "<p>a<br />\nb</p>\n"},
    {"hard break backslash", "a\\\nb", "<p>a<br />\nb</p>\n"},
    {"hr", "***\n---\n_ _ _", "<hr />\n<hr />\n<hr />\n"},
    {"emphasis", "*a* _b_ **c** __d__ ***e***",
     "<p><em>a</em> <em>b</em> <strong>c</strong> <strong>d</strong> <em><strong>e</strong></em></p>\n"},
    {"intraword underscore", "snake_case_name", "<p>snake_case_name</p>\n"},
    {"intraword star", "a*b*c", "<p>a<em>b</em>c</p>\n"},
    {"nested emphasis", "**bold *it* bold**", "<p><strong>bold <em>it</em> bold</strong></p>\n"},
    {"unmatched", "*a **b", "<p>*a **b</p>\n"},
    {"cjk emphasis", "这是**“引用”**测试", "<p>这是<strong>“引用”</strong>测试</p>\n"},
    {"cjk strong before full-width punctuation",
     "1. **木材称重系统 (lumber weighing system)**：在木堆下放称重传感器。\n"
     "2. 和 **接地板 (ground plate)**，接**传感器盒 (sensor box)**。",
     "<ol>\n<li><strong>木材称重系统 (lumber weighing system)</strong>：在木堆下放称重传感器。</li>\n"
     "<li>和 <strong>接地板 (ground plate)</strong>，接<strong>传感器盒 (sensor box)</strong>。</li>\n</ol>\n"},
    {"cjk quotes and spaces", "一个　**\"盒子\"**。讨论：__答案__，再写　*　原文　*。",
     "<p>一个　<strong>&quot;盒子&quot;</strong>。讨论：<strong>答案</strong>，再写　*　原文　*。</p>\n"},
    {"strike mark", "~~x~~ ==y== ~z~", "<p><del>x</del> <mark>y</mark> ~z~</p>\n"},
    {"code span", "`a` `` b`c `` `  `", "<p><code>a</code> <code>b`c</code> <code>  </code></p>\n"},
    {"code no emphasis", "`*x*`", "<p><code>*x*</code></p>\n"},
    {"escapes", "\\*x\\* \\# 1 < 2 & 3", "<p>*x* # 1 &lt; 2 &amp; 3</p>\n"},
    {"entities", "&copy; &#169; &#xA9; &bogus", "<p>&copy; &#169; &#xA9; &amp;bogus</p>\n"},
    {"link", "[t](http://a.com \"T\")", "<p><a href=\"http://a.com\" title=\"T\">t</a></p>\n"},
    {"link angle dest", "[t](<a b.md>)", "<p><a href=\"a%20b.md\">t</a></p>\n"},
    {"link parens", "[t](a(b)c)", "<p><a href=\"a(b)c\">t</a></p>\n"},
    {"link emphasis inside", "[*x*](u)", "<p><a href=\"u\"><em>x</em></a></p>\n"},
    {"ref links", "[a][x] [x][] [x]\n\n[x]: /url 'T'",
     "<p><a href=\"/url\" title=\"T\">a</a> <a href=\"/url\" title=\"T\">x</a> <a href=\"/url\" title=\"T\">x</a></p>\n"},
    {"ref case insensitive", "[Foo Bar]\n\n[foo   bar]: /u", "<p><a href=\"/u\">Foo Bar</a></p>\n"},
    {"missing ref", "[nope]", "<p>[nope]</p>\n"},
    {"image", "![alt *x*](i.png)", "<p><img src=\"i.png\" alt=\"alt x\" /></p>\n"},
    {"image in link", "[![a](i.png)](u)", "<p><a href=\"u\"><img src=\"i.png\" alt=\"a\" /></a></p>\n"},
    {"autolink", "<https://x.y/z> <me@x.org>",
     "<p><a href=\"https://x.y/z\">https://x.y/z</a> <a href=\"mailto:me@x.org\">me@x.org</a></p>\n"},
    {"bare url", "see https://a.com/x_(y). and www.b.org!",
     "<p>see <a href=\"https://a.com/x_(y)\">https://a.com/x_(y)</a>. and <a href=\"http://www.b.org\">www.b.org</a>!</p>\n"},
    {"bare url after cjk", "访问https://a.com，谢谢", "<p>访问<a href=\"https://a.com\">https://a.com</a>，谢谢</p>\n"},
    {"inline html", "a <span class=\"x\">b</span> <!-- c -->", "<p>a <span class=\"x\">b</span> <!-- c --></p>\n"},
    {"not html", "a < b > c", "<p>a &lt; b &gt; c</p>\n"},
    {"html block", "<div>\n*x*\n</div>\n\n*y*", "<div>\n*x*\n</div>\n<p><em>y</em></p>\n"},
    {"html comment block", "<!--\na\n\nb\n-->\npara", "<!--\na\n\nb\n-->\n<p>para</p>\n"},
    {"fenced", "```js\nlet a = 1 < 2;\n```", "<pre><code class=\"language-js\">let a = 1 &lt; 2;\n</code></pre>\n"},
    {"fenced tilde unclosed", "~~~\na\n\nb", "<pre><code>a\n\nb\n</code></pre>\n"},
    {"fence longer close", "````\n```\n````", "<pre><code>```\n</code></pre>\n"},
    {"fence indented", "  ```\n  a\n b\n  ```", "<pre><code>a\nb\n</code></pre>\n"},
    {"indented code", "    a\n\n    b\nc", "<pre><code>a\n\nb\n</code></pre>\n<p>c</p>\n"},
    {"blockquote", "> a\n> b\n>\n> c", "<blockquote>\n<p>a\nb</p>\n<p>c</p>\n</blockquote>\n"},
    {"lazy quote", "> a\nb", "<blockquote>\n<p>a\nb</p>\n</blockquote>\n"},
    {"nested quote", "> > a", "<blockquote>\n<blockquote>\n<p>a</p>\n</blockquote>\n</blockquote>\n"},
    {"alert", "> [!WARNING]\n> careful", "<div class=\"markdown-alert markdown-alert-warning\">\n<p class=\"markdown-alert-title\">Warning</p>\n<p>careful</p>\n</div>\n"},
    {"tight list", "- a\n- b", "<ul>\n<li>a</li>\n<li>b</li>\n</ul>\n"},
    {"loose list", "- a\n\n- b", "<ul>\n<li>\n<p>a</p>\n</li>\n<li>\n<p>b</p>\n</li>\n</ul>\n"},
    {"loose by children", "- a\n\n  b\n- c", "<ul>\n<li>\n<p>a</p>\n<p>b</p>\n</li>\n<li>\n<p>c</p>\n</li>\n</ul>\n"},
    {"nested list", "- a\n  - b\n    - c\n- d",
     "<ul>\n<li>a\n<ul>\n<li>b\n<ul>\n<li>c</li>\n</ul>\n</li>\n</ul>\n</li>\n<li>d</li>\n</ul>\n"},
    {"tab nested list", "- a\n\t- b", "<ul>\n<li>a\n<ul>\n<li>b</li>\n</ul>\n</li>\n</ul>\n"},
    {"ordered start", "3. a\n4. b", "<ol start=\"3\">\n<li>a</li>\n<li>b</li>\n</ol>\n"},
    {"list type change", "- a\n+ b", "<ul>\n<li>a</li>\n</ul>\n<ul>\n<li>b</li>\n</ul>\n"},
    {"ordered no interrupt", "a\n2. b", "<p>a\n2. b</p>\n"},
    {"bullet interrupts", "a\n- b", "<p>a</p>\n<ul>\n<li>b</li>\n</ul>\n"},
    {"list lazy", "- a\nb", "<ul>\n<li>a\nb</li>\n</ul>\n"},
    {"list code in item", "- a\n\n  ```\n  x\n  ```", "<ul>\n<li>\n<p>a</p>\n<pre><code>x\n</code></pre>\n</li>\n</ul>\n"},
    {"list then hr", "- a\n\n***", "<ul>\n<li>a</li>\n</ul>\n<hr />\n"},
    {"task list", "- [ ] a\n- [x] b",
     "<ul class=\"contains-task-list\">\n<li class=\"task-list-item\"><input type=\"checkbox\" class=\"task-list-item-checkbox\" disabled=\"\" /> a</li>\n"
     "<li class=\"task-list-item\"><input type=\"checkbox\" class=\"task-list-item-checkbox\" disabled=\"\" checked=\"\" /> b</li>\n</ul>\n"},
    {"table", "| a | b |\n|:-:|---|\n| `x\\|y` | **z** |\n| only |",
     "<table>\n<thead>\n<tr>\n<th style=\"text-align: center\">a</th>\n<th>b</th>\n</tr>\n</thead>\n<tbody>\n"
     "<tr>\n<td style=\"text-align: center\"><code>x|y</code></td>\n<td><strong>z</strong></td>\n</tr>\n"
     "<tr>\n<td style=\"text-align: center\">only</td>\n<td></td>\n</tr>\n</tbody>\n</table>\n"},
    {"table mismatch", "| a | b |\n|---|\n", "<p>| a | b |\n|---|</p>\n"},
    {"table without outer pipes", "a | b\n--|--\n1 | 2",
     "<table>\n<thead>\n<tr>\n<th>a</th>\n<th>b</th>\n</tr>\n</thead>\n<tbody>\n<tr>\n<td>1</td>\n<td>2</td>\n</tr>\n</tbody>\n</table>\n"},
    {"footnotes", "x[^b] y[^a] z[^b]\n\n[^a]: A\n[^b]: B",
     "<p>x<sup class=\"footnote-ref\"><a href=\"#fn-1\" id=\"fnref-1\">1</a></sup> y<sup class=\"footnote-ref\"><a href=\"#fn-2\" id=\"fnref-2\">2</a></sup> z<sup class=\"footnote-ref\"><a href=\"#fn-1\">1</a></sup></p>\n"
     "<section class=\"footnotes\">\n<ol>\n<li id=\"fn-1\">\n<p>B <a href=\"#fnref-1\" class=\"footnote-backref\">&#8617;</a></p>\n</li>\n"
     "<li id=\"fn-2\">\n<p>A <a href=\"#fnref-2\" class=\"footnote-backref\">&#8617;</a></p>\n</li>\n</ol>\n</section>\n"},
    {"undefined footnote", "x[^nope]", "<p>x[^nope]</p>\n"},
    {"toc", "[TOC]\n# A\n## B c",
     "<nav class=\"toc\">\n<ul>\n<li class=\"toc-h1\"><a href=\"#a\">A</a></li>\n<li class=\"toc-h2\"><a href=\"#b-c\">B c</a></li>\n</ul>\n</nav>\n"
     "<h1 id=\"a\">A</h1>\n<h2 id=\"b-c\">B c</h2>\n"},
    {"crlf + bom", "\xEF\xBB\xBF# T\r\n\r\ntext\r\n", "<h1 id=\"t\">T</h1>\n<p>text</p>\n"},
    {"empty", "", ""},
    {"only blank", "\n\n   \n", ""},
    {"inline math", "$x$", "<p><math><semantics><mrow><mi>x</mi></mrow><annotation encoding=\"application/x-tex\">x</annotation></semantics></math></p>\n"},
    {"prices are not math", "costs $5 and $10, total $15.", "<p>costs $5 and $10, total $15.</p>\n"},
    {"space after opening $", "a $ b$ c", "<p>a $ b$ c</p>\n"},
    {"escaped dollar", "\\$x$", "<p>$x$</p>\n"},
    {"no math in code", "`$x$`", "<p><code>$x$</code></p>\n"},
    {"xss-ish attr escape", "[x](a\"onclick=\"b)", "<p><a href=\"a%22onclick=%22b\">x</a></p>\n"},
};

static const struct {
    const char *name, *in, *out;
} line_cases[] = {
    {"source lines", "# T\n\n- [ ] a\n\npara",
     "<h1 id=\"t\" data-line=\"0\">T</h1>\n<ul class=\"contains-task-list\" data-line=\"2\">\n"
     "<li class=\"task-list-item\" data-line=\"2\"><input type=\"checkbox\" class=\"task-list-item-checkbox\" data-line=\"2\" /> a</li>\n</ul>\n"
     "<p data-line=\"4\">para</p>\n"},
};

static const struct {
    const char *name, *in, *has, *hasnot;
} contains_cases[] = {
    {"display block", "$$\n\\frac{a}{b}\n$$", "<div class=\"math-display\"><math display=\"block\"><semantics><mrow><mfrac>", NULL},
    {"one-line display block", "$$x^2$$", "<div class=\"math-display\"><math display=\"block\">", "<p>"},
    {"math fence", "```math\na+b\n```", "<div class=\"math-display\">", "<pre>"},
    {"latex fence is math", "```latex\n\\frac{a}{b}\n```", "<div class=\"math-display\"><math display=\"block\"><semantics><mrow><mfrac>", "<pre>"},
    {"tex fence is math", "```TeX\nx^2\n```", "<div class=\"math-display\">", "<pre>"},
    {"latex document stays code", "```latex\n\\documentclass{article}\n\\begin{document}\nHi\n\\end{document}\n```", "<pre><code class=\"language-latex\">\\documentclass", "math-display"},
    {"unicode minus is an operator", "$a − b$", "<mi>a</mi><mo>−</mo><mi>b</mi>", "<mi>−</mi>"},
    {"unicode times and leq", "$a × b ≤ c$", "<mo>×</mo><mi>b</mi><mo>≤</mo>", NULL},
    {"unicode infinity stays ordinary", "$∞$", "<mi>∞</mi>", NULL},
    {"space after function name", "$\\sin x$", "<mi>sin</mi><mo>&#x2061;</mo><mspace width=\"0.1667em\"></mspace><mi>x</mi>", NULL},
    {"no space before paren", "$\\sin(x)$", "<mo>&#x2061;</mo><mo stretchy=\"false\">(</mo>", "mspace"},
    {"inline display", "see $$x$$ here", "<p>see <math display=\"block\">", NULL},
    {"underscores stay math", "$a_1 + b_1$ and $c_2$", "<msub><mi>a</mi><mn>1</mn></msub>", "<em>"},
    {"big operator limits", "$\\sum_{i=1}^n i$", "<munderover><mo largeop=\"true\" movablelimits=\"true\">∑</mo>", NULL},
    {"integral scripts at the side", "$\\int_0^1$", "<msubsup><mo largeop=\"true\">∫</mo>", NULL},
    {"matrix", "$\\begin{pmatrix}1&2\\\\3&4\\end{pmatrix}$", "</mtd></mtr><mtr><mtd", NULL},
    {"cases", "$\\begin{cases}a&b\\\\c&d\\end{cases}$", "<mo fence=\"true\" stretchy=\"true\" symmetric=\"true\">{</mo><mtable>", NULL},
    {"blackboard bold", "$\\mathbb{R}\\mathcal{L}\\mathbf{v}$", "<mi>ℝ</mi>", NULL},
    {"left right", "$\\left(\\frac12\\right]$", "form=\"postfix\">]</mo>", NULL},
    {"sqrt index", "$\\sqrt[3]{x}$", "<mroot><mrow><mi>x</mi></mrow><mrow><mn>3</mn></mrow></mroot>", NULL},
    {"text in math", "$x \\text{ 如果 } y$", "<mtext> 如果 </mtext>", NULL},
    {"unknown command", "$\\foo + 1$", "<merror><mtext>\\foo</mtext></merror>", NULL},
    {"primes", "$f''(x)$", "<msup><mi>f</mi><mrow><mo>″</mo></mrow></msup>", NULL},
    {"accent", "$\\hat{x}\\vec v$", "<mover accent=\"true\"><mrow><mi>x</mi></mrow><mo stretchy=\"false\">^</mo></mover>", NULL},
    {"aligned", "$$\n\\begin{aligned}a&=b\\\\c&=d\\end{aligned}\n$$", "<mi></mi><mo>=</mo>", NULL},
    {"math in list", "- item $x^2$", "<li>item <math>", NULL},
    {"heading slug ignores TeX", "# Area $\\pi r^2$", "<h1 id=\"area-πr2\">", NULL},
    {"footnotes follow body order", "first[^a]\n\n# next[^b]\n\n[^a]: A\n[^b]: B",
     "<h1 id=\"next\">next<sup class=\"footnote-ref\"><a href=\"#fn-2\" id=\"fnref-2\">2</a>", NULL},
    {"heading repeats body note", "[TOC]\n\nfirst[^a]\n\n# next[^a]\n\n[^a]: A",
     "<h1 id=\"next\">next<sup class=\"footnote-ref\"><a href=\"#fn-1\">1</a>", "#fn-2"},
    {"html escaped in annotation", "$a<b$", "<mo>&lt;</mo>", "<b"},
};

static int failures = 0;

static void check(const char *name, const char *in, const char *want, int flags) {
    char *got = md_to_html(in, strlen(in), flags);
    if (strcmp(got, want)) {
        failures++;
        printf("FAIL %s\n  input: %s\n  want:  %s\n  got:   %s\n", name, in, want, got);
    }
    free(got);
}

static void fuzz_math(void) {
    static const char *const tok[] = {"{", "}", "^", "_", "&", "\\\\", "\\frac", "\\sqrt", "[", "]", "\\left(", "\\right)",
                                      "\\middle|", "\\begin{pmatrix}", "\\end{pmatrix}", "\\begin{cases}", "\\end{aligned}",
                                      "x", "12", "\\alpha", "\\sum", "\\int", "\\mathbb", "\\text{a}", "\\color{red}",
                                      "\\not", "\\hat", "\\overbrace", "'", "%", "\\", "$", "\\big", "\\operatorname*",
                                      "\\xrightarrow[", "\\binom", "\\left", "\\right", "中", "\\textcolor{", "\\hspace{"};
    unsigned seed = 12345;
    for (int round = 0; round < 20000; round++) {
        Buf expr, src;
        buf_init(&expr);
        buf_init(&src);
        int n = (int)((seed = seed * 1103515245u + 12345u) >> 16) % 24 + 1;
        for (int k = 0; k < n; k++) buf_puts(&expr, tok[((seed = seed * 1103515245u + 12345u) >> 16) % (sizeof tok / sizeof tok[0])]);
        buf_printf(&src, "$%s$ and $$%s$$\n\n$$\n%s\n$$\n", buf_cstr(&expr), expr.data, expr.data);
        buf_free(&expr);
        free(md_to_html(src.data, src.len, MD_SOURCE_LINES));
        buf_free(&src);
    }
    /* deep nesting */
    Buf deep;
    buf_init(&deep);
    buf_puts(&deep, "$");
    for (int k = 0; k < 5000; k++) buf_puts(&deep, "{\\frac");
    buf_puts(&deep, "$");
    free(md_to_html(deep.data, deep.len, 0));
    buf_free(&deep);
}

static void stress(void) {
    /* pathological inputs must terminate and not crash */
    size_t n = 200000;
    char *s = malloc(n + 1);
    const char *pats[] = {"*", "[", "> ", "- ", "`", "_a", "<", "![", "|"};
    for (size_t p = 0; p < sizeof pats / sizeof pats[0]; p++) {
        size_t pl = strlen(pats[p]), k = 0;
        while (k + pl < (p == 1 || p == 7 ? 20000 : n)) { memcpy(s + k, pats[p], pl); k += pl; }
        s[k] = 0;
        free(md_to_html(s, k, MD_SOURCE_LINES));
    }
    free(s);
}

int main(void) {
    int total = 0;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++, total++)
        check(cases[i].name, cases[i].in, cases[i].out, 0);
    for (size_t i = 0; i < sizeof line_cases / sizeof line_cases[0]; i++, total++)
        check(line_cases[i].name, line_cases[i].in, line_cases[i].out, MD_SOURCE_LINES);

    for (size_t i = 0; i < sizeof contains_cases / sizeof contains_cases[0]; i++, total++) {
        char *got = md_to_html(contains_cases[i].in, strlen(contains_cases[i].in), 0);
        if (!strstr(got, contains_cases[i].has) || (contains_cases[i].hasnot && strstr(got, contains_cases[i].hasnot))) {
            failures++;
            printf("FAIL %s\n  input: %s\n  want:  %s%s%s\n  got:   %s\n", contains_cases[i].name, contains_cases[i].in,
                   contains_cases[i].has, contains_cases[i].hasnot ? "  (and not " : "",
                   contains_cases[i].hasnot ? contains_cases[i].hasnot : "", got);
        }
        free(got);
    }

    MdResult r;
    const char *doc = "# One\ntext\n## Two *x*\n\n### 三\n";
    md_render(doc, strlen(doc), 0, &r);
    total++;
    if (r.nheadings != 3 || r.headings[1].level != 2 || r.headings[1].line != 2 ||
        strcmp(r.headings[1].text, "Two x") || strcmp(r.headings[2].id, "三")) {
        failures++;
        printf("FAIL headings outline\n");
    }
    md_result_free(&r);

    Buf repeated;
    buf_init(&repeated);
    buf_puts(&repeated, "# A-1\n# A\n# A-1\n");
    for (int i = 0; i < 5000; i++) buf_puts(&repeated, "# A\n");
    md_render(repeated.data, repeated.len, 0, &r);
    total++;
    if (r.nheadings != 5003 || strcmp(r.headings[2].id, "a-1-1") ||
        strcmp(r.headings[3].id, "a-2") || strcmp(r.headings[5002].id, "a-5001")) {
        failures++;
        printf("FAIL duplicate heading suffixes\n");
    }
    md_result_free(&r);
    buf_free(&repeated);

    total++;
    if (md_task_offset("- [ ]\r\n") != 3 || md_task_offset("> 12)   [X] test") != 9 ||
        md_task_offset("-\t[ ] item") != 3 || md_task_offset("- [x]suffix") != -1 || md_task_offset("text [ ]") != -1) {
        failures++;
        printf("FAIL task marker offsets\n");
    }
    stress();
    fuzz_math();
    printf("%d/%d passed\n", total - failures, total);
    return failures ? 1 : 0;
}
