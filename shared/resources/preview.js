(function () {
  'use strict';
  /* macOS / iPadOS: WKWebView's message handler; Windows: WebView2's chrome.webview */
  var native = (window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.md) ||
               (window.chrome && window.chrome.webview) || null;
  function post(msg) { if (native) native.postMessage(msg); }
  function content() { return document.getElementById('content'); }

  /* ---------- tiny code highlighter ---------- */
  var C_KW = 'auto break case char const continue default do double else enum extern float for goto if inline int long register restrict return short signed sizeof static struct switch typedef union unsigned void volatile while bool true false NULL nullptr class public private protected virtual template typename namespace using new delete this throw try catch operator override final constexpr nil self id YES NO import include define';
  var LANGS = {
    c: { kw: C_KW, com: ['//', '/*'] },
    js: { kw: 'break case catch class const continue debugger default delete do else export extends finally for function if import in instanceof let new return super switch this throw try typeof var void while with yield async await of null undefined true false static get set from as interface type enum implements readonly declare', com: ['//', '/*'] },
    py: { kw: 'and as assert async await break class continue def del elif else except False finally for from global if import in is lambda None nonlocal not or pass raise return True try while with yield self print match case', com: ['#'] },
    sh: { kw: 'if then else elif fi for while until do done case esac in function return local export echo exit set unset source alias cd sudo', com: ['#'] },
    go: { kw: 'break case chan const continue default defer else fallthrough for func go goto if import interface map package range return select struct switch type var nil true false string int error bool byte rune', com: ['//', '/*'] },
    rust: { kw: 'as async await break const continue crate dyn else enum extern false fn for if impl in let loop match mod move mut pub ref return self Self static struct super trait true type unsafe use where while Some None Ok Err', com: ['//', '/*'] },
    java: { kw: 'abstract assert boolean break byte case catch char class const continue default do double else enum extends final finally float for if implements import instanceof int interface long native new null package private protected public return short static super switch synchronized this throw throws try void volatile while true false var val fun when object', com: ['//', '/*'] },
    swift: { kw: 'associatedtype class deinit enum extension fileprivate func import init inout internal let open operator private protocol public static struct subscript typealias var break case continue default defer do else fallthrough for guard if in repeat return switch where while as catch false is nil rethrows super self Self throw throws true try async await some any', com: ['//', '/*'] },
    ruby: { kw: 'alias and begin break case class def defined do else elsif end ensure false for if in module next nil not or redo rescue retry return self super then true undef unless until when while yield puts require', com: ['#'] },
    sql: { kw: 'select from where and or not insert into values update set delete create table drop alter add index primary key foreign references join left right inner outer on group by order having limit offset as distinct union all null is in like between case when then else end count sum avg min max', com: ['--'], ci: true },
    json: { kw: 'true false null', com: [] },
    yaml: { kw: 'true false null yes no', com: ['#'] },
    css: { kw: '', com: ['/*'] }
  };
  var ALIAS = { javascript: 'js', jsx: 'js', ts: 'js', typescript: 'js', tsx: 'js', mjs: 'js', cpp: 'c', 'c++': 'c', cc: 'c', h: 'c', hpp: 'c', objc: 'c', 'objective-c': 'c', cs: 'java', csharp: 'java', kotlin: 'java', kt: 'java', scala: 'java', dart: 'java', python: 'py', python3: 'py', bash: 'sh', shell: 'sh', zsh: 'sh', console: 'sh', golang: 'go', rs: 'rust', rb: 'ruby', yml: 'yaml', php: 'c', scss: 'css', less: 'css', toml: 'yaml', ini: 'yaml', dockerfile: 'sh', makefile: 'sh', make: 'sh' };

  function esc(s) { return s.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;'); }

  function highlight(code, langName) {
    var key = (langName || '').toLowerCase();
    var lang = LANGS[ALIAS[key] || key];
    if (!lang) return null;
    var words = {};
    lang.kw.split(' ').forEach(function (w) { if (w) words[lang.ci ? w.toLowerCase() : w] = 1; });
    var out = '', i = 0, n = code.length;
    function span(cls, text) { out += '<span class="tok-' + cls + '">' + esc(text) + '</span>'; }
    while (i < n) {
      var ch = code[i], j;
      var com = null;
      for (var k = 0; k < lang.com.length; k++) if (code.startsWith(lang.com[k], i)) com = lang.com[k];
      if (com === '/*') {
        j = code.indexOf('*/', i + 2); j = j < 0 ? n : j + 2;
        span('com', code.slice(i, j)); i = j; continue;
      }
      if (com) {
        j = code.indexOf('\n', i); j = j < 0 ? n : j;
        span('com', code.slice(i, j)); i = j; continue;
      }
      if (ch === '"' || ch === "'" || ch === '`') {
        j = i + 1;
        while (j < n && code[j] !== ch && !(code[j] === '\n' && ch !== '`')) { if (code[j] === '\\') j++; j++; }
        j = Math.min(n, j + 1);
        span('str', code.slice(i, j)); i = j; continue;
      }
      if (/[0-9]/.test(ch) && (i === 0 || !/[\w$]/.test(code[i - 1]))) {
        var m = /^(0x[0-9a-fA-F_]+|[0-9][0-9_]*(\.[0-9_]+)?([eE][+-]?[0-9]+)?)[a-zA-Z]*/.exec(code.slice(i));
        span('num', m[0]); i += m[0].length; continue;
      }
      if (/[A-Za-z_$@]/.test(ch)) {
        var w = /^[\w$@]+/.exec(code.slice(i))[0];
        var look = lang.ci ? w.toLowerCase() : w;
        if (words[look]) span('kw', w);
        else if (code[i + w.length] === '(') span('fn', w);
        else if (/^[A-Z][a-z]/.test(w) && key !== 'sql') span('type', w);
        else out += esc(w);
        i += w.length; continue;
      }
      out += esc(ch); i++;
    }
    return out;
  }

  function highlightAll(root) {
    var blocks = (root || document).querySelectorAll('pre > code[class*="language-"]');
    for (var b = 0; b < blocks.length; b++) {
      var el = blocks[b];
      var m = /language-(\S+)/.exec(el.className);
      var html = highlight(el.textContent, m && m[1]);
      if (html !== null) el.innerHTML = html;
    }
  }

  /* ---------- native bridge ---------- */
  window.mdUpdate = function (html, base) {
    if (base) document.getElementById('base').setAttribute('href', base);
    content().innerHTML = html;
    highlightAll(content());
    invalidate();
    lastSel = null;
  };

  /* Scrolls we cause (editor sync) must not be reported back as user scrolls. */
  var programmaticY = null;
  function scrollFromApp(y) {
    window.scrollTo(0, y);
    // Read back the actual clamped, pixel-rounded position. A user scroll
    // can arrive immediately after this one, or even in the same frame.
    programmaticY = window.scrollY;
  }

  /* Block positions, measured once and reused until the layout changes, so
     scroll sync never forces a layout per scroll event. */
  var posCache = null;
  function invalidate() { posCache = null; }
  window.mdInvalidateLayout = invalidate;
  document.addEventListener('load', invalidate, true);   /* images */
  document.addEventListener('toggle', invalidate, true); /* <details> */
  function positions() {
    if (posCache) return posCache;
    var els = content().querySelectorAll('[data-line]:not(input)');
    var sy = window.scrollY, blocks = [], heads = [];
    for (var i = 0; i < els.length; i++) {
      var el = els[i], r = el.getBoundingClientRect();
      if (!r.width && !r.height) continue; /* hidden, e.g. inside a closed <details> */
      var line = +el.getAttribute('data-line'), top = r.top + sy, last = blocks[blocks.length - 1];
      if (!last || (line > last.line && top >= last.top)) blocks.push({ line: line, top: top });
      if (/^H[1-6]$/.test(el.tagName)) heads.push({ line: line, top: top });
    }
    return (posCache = { blocks: blocks, heads: heads });
  }
  /* index of the last item whose `key` is <= v, or -1 */
  function lastLE(arr, v, key) {
    var lo = 0, hi = arr.length - 1, ans = -1;
    while (lo <= hi) {
      var mid = (lo + hi) >> 1;
      if (arr[mid][key] <= v) { ans = mid; lo = mid + 1; } else hi = mid - 1;
    }
    return ans;
  }

  /* The position the app asked for, re-applied if the view is resized right
     after (switching view modes resizes the preview while it scrolls). */
  var pinned = null;

  /* editor → preview */
  function scrollToLine(line, total) {
    var b = positions().blocks;
    if (!b.length) return;
    var i = lastLE(b, line, 'line'), y;
    if (i < 0 || (i === 0 && line <= b[0].line)) y = 0;
    else if (i + 1 < b.length)
      y = b[i].top + (b[i + 1].top - b[i].top) * (line - b[i].line) / Math.max(1, b[i + 1].line - b[i].line);
    else {
      var end = document.documentElement.scrollHeight - window.innerHeight * 0.5;
      y = b[i].top + (end - b[i].top) * (line - b[i].line) / Math.max(1, total - b[i].line);
    }
    scrollFromApp(Math.max(0, y - 12));
  }
  function scrollToBottom() {
    scrollFromApp(document.documentElement.scrollHeight);
  }
  window.mdScrollToLine = function (line, total) {
    pinned = { line: line, total: total, until: Date.now() + 1000 };
    scrollToLine(line, total);
  };
  window.mdScrollToBottom = function () {
    pinned = { bottom: true, until: Date.now() + 1000 };
    scrollToBottom();
  };

  /* font settings from the app: restyle, keeping the same source line at the top */
  window.mdSetFonts = function (css) {
    var top = window.mdTopLine();
    document.getElementById('fonts').textContent = css;
    invalidate();
    scrollToLine(top, top + 1);
  };

  /* A width change re-flows the text: keep the same source line at the top. */
  window.addEventListener('resize', function () {
    var keep = pinned && Date.now() < pinned.until ? pinned : null;
    if (!keep && posCache) { var t = window.mdTopLine(); keep = { line: t, total: t + 1 }; }
    invalidate();
    if (!keep) return;
    if (keep.bottom) scrollToBottom();
    else scrollToLine(keep.line, keep.total);
  });

  /* preview → app: the source line at the top (fractional, for the editor)
     and the current heading (for the outline). */
  window.mdTopLine = function () {
    var b = positions().blocks, y = window.scrollY + 12, top = 0;
    var i = lastLE(b, y, 'top');
    if (i >= 0) {
      top = b[i].line;
      if (i + 1 < b.length)
        top += (b[i + 1].line - b[i].line) * Math.min(1, (y - b[i].top) / Math.max(1, b[i + 1].top - b[i].top));
    }
    return top;
  };
  window.mdReportScroll = function () {
    var p = positions(), top = window.mdTopLine();
    var h = lastLE(p.heads, window.scrollY + 80, 'top');
    var root = document.documentElement;
    var bottom = window.scrollY > 0 && window.scrollY + window.innerHeight >= root.scrollHeight - 2;
    post({ type: 'scroll', line: h >= 0 ? p.heads[h].line : -1, top: top, bottom: bottom });
  };
  window.addEventListener('scroll', function () {
    var ownScroll = programmaticY === window.scrollY;
    programmaticY = null;
    if (ownScroll) return;
    pinned = null; /* the user scrolled */
    if (native) window.mdReportScroll();
  });

  /* The current selection, located well enough for the app to find it in the
     Markdown source: its text, the source line of its block, and which
     occurrence of that text inside the block it is. */
  window.mdSelectionInfo = function () {
    var sel = window.getSelection();
    if (!sel || sel.isCollapsed || !sel.rangeCount) return null;
    var range = sel.getRangeAt(0), text = sel.toString();
    if (!text.trim()) return null;
    function block(n) {
      var el = n.nodeType === 1 ? n : n.parentElement;
      return el && el.closest('[data-line]:not(input)');
    }
    var start = block(range.startContainer), end = block(range.endContainer);
    if (!start || !content().contains(start)) return null;
    var pre = document.createRange();
    pre.selectNodeContents(start);
    pre.setEnd(range.startContainer, range.startOffset);
    var before = pre.toString().length, full = start.textContent, occ = 0, i = full.indexOf(text);
    while (i !== -1 && i < before) { occ++; i = full.indexOf(text, i + 1); }
    if (occ > 0 && (i === -1 || i > before)) occ--; /* selection did not start exactly on a match */
    return { text: text, line: +start.getAttribute('data-line'),
             endLine: end ? +end.getAttribute('data-line') : -1, occ: occ };
  };

  /* ---------- selection sync ---------- */
  var MARKUP = '*_~=`\\', SPACE = ' \n\t\r\u00a0\u3000';
  var lastSel = null; /* the range mirrored from the editor */
  function sameRange(a, b) {
    return a.startContainer === b.startContainer && a.startOffset === b.startOffset &&
           a.endContainer === b.endContainer && a.endOffset === b.endOffset;
  }
  /* the deepest block that starts at the greatest source line <= line */
  function blockFor(line) {
    var els = content().querySelectorAll('[data-line]:not(input)'), best = null, bl = -1;
    for (var i = 0; i < els.length; i++) {
      var l = +els[i].getAttribute('data-line');
      if (l <= line && l >= bl) { best = els[i]; bl = l; }
    }
    return best;
  }
  /* A selection end given as {line, occ, text}: the occ-th match of `text` in the
     rendered text from the start of that line's block, with the same markup
     squashing as the app. Falls back to the block's start / end. */
  function locate(a, end) {
    var B = blockFor(a.line);
    if (!B) return null;
    if (a.text) {
      var w = document.createTreeWalker(content(), NodeFilter.SHOW_TEXT, null), n;
      var s = '', nodes = [], offs = [], ws = false, from = 0, seen = 0, len = a.text.length;
      w.currentNode = B;
      while ((n = w.nextNode())) {
        if (n.parentElement && n.parentElement.closest('annotation')) continue; /* TeX source inside MathML */
        var t = n.data;
        for (var i = 0; i < t.length; i++) {
          var ch = t.charAt(i);
          if (MARKUP.indexOf(ch) >= 0) continue;
          if (SPACE.indexOf(ch) >= 0) {
            if (s.length && !ws) { s += ' '; nodes.push(n); offs.push(i); }
            ws = true;
            continue;
          }
          ws = false;
          s += ch; nodes.push(n); offs.push(i);
        }
        for (var k; (k = s.indexOf(a.text, from)) !== -1; from = k + 1)
          if (seen++ === a.occ)
            return end ? { node: nodes[k + len - 1], off: offs[k + len - 1] + 1 } : { node: nodes[k], off: offs[k] };
        if (s.length > 400000) break;
      }
    }
    return end ? { node: B, off: B.childNodes.length } : { node: B, off: 0 };
  }
  /* editor → preview */
  window.mdSelectSource = function (spec) {
    var sel = window.getSelection();
    if (!spec) { if (sel.rangeCount) sel.removeAllRanges(); lastSel = null; return; }
    var a = locate(spec.s, false), b = locate(spec.e, true);
    if (!a || !b) return;
    var r = document.createRange();
    try { r.setStart(a.node, a.off); r.setEnd(b.node, b.off); } catch (err) { return; }
    if (r.collapsed) return;
    sel.removeAllRanges();
    sel.addRange(r);
    lastSel = r.cloneRange();
  };
  /* preview → editor: report selections the user makes */
  var selTimer = 0;
  document.addEventListener('selectionchange', function () {
    if (!native || selTimer) return;
    selTimer = setTimeout(function () {
      selTimer = 0;
      var sel = window.getSelection();
      if (!sel.rangeCount || sel.isCollapsed) return;
      if (lastSel && sameRange(sel.getRangeAt(0), lastSel)) return;
      lastSel = null;
      var info = window.mdSelectionInfo();
      if (info) { info.type = 'select'; post(info); }
    }, 40);
  });

  /* ---------- find & replace ---------- */
  /* Highlight every match of the app's search (CSS Custom Highlights, so the
     DOM is untouched). Matches inside one text node only; the current match is
     shown through the mirrored selection, which handles markup too. */
  window.mdFindHighlight = function (spec) {
    if (!window.CSS || !CSS.highlights) return -1;
    CSS.highlights.delete('md-find');
    if (!spec || !spec.q) return 0;
    var src = spec.regex ? spec.q : spec.q.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
    if (spec.word) src = '\\b(?:' + src + ')\\b';
    var re;
    try { re = new RegExp(src, 'gm' + (spec.matchCase ? '' : 'i')); } catch (err) { return 0; }
    var ranges = [], w = document.createTreeWalker(content(), NodeFilter.SHOW_TEXT, null), n, m;
    while ((n = w.nextNode()) && ranges.length < 5000) {
      if (n.parentElement && n.parentElement.closest('annotation')) continue;
      re.lastIndex = 0;
      while ((m = re.exec(n.data)) !== null) {
        if (!m[0].length) { re.lastIndex++; continue; }
        var r = document.createRange();
        r.setStart(n, m.index);
        r.setEnd(n, m.index + m[0].length);
        ranges.push(r);
      }
    }
    if (ranges.length) CSS.highlights.set('md-find', new Highlight(...ranges));
    return ranges.length;
  };

  /* Scroll the (mirrored) selection into the middle of the view if it is not visible. */
  window.mdRevealSelection = function () {
    var sel = window.getSelection();
    if (!sel.rangeCount) return;
    var r = sel.getRangeAt(0).getBoundingClientRect();
    if (!r.width && !r.height) return;
    if (r.top >= 40 && r.bottom <= window.innerHeight - 40) return;
    scrollFromApp(Math.max(0, window.scrollY + r.top - window.innerHeight / 3));
    if (native) setTimeout(window.mdReportScroll, 260);
  };

  document.addEventListener('click', function (e) {
    if (!native) return;
    var cb = e.target.closest && e.target.closest('input.task-list-item-checkbox');
    if (cb) {
      e.preventDefault();
      post({ type: 'task', line: +cb.getAttribute('data-line') });
      return;
    }
    var a = e.target.closest && e.target.closest('a[href]');
    if (!a) return;
    e.preventDefault();
    var href = a.getAttribute('href');
    if (href.charAt(0) === '#') {
      var target = document.getElementById(decodeURIComponent(href.slice(1)));
      if (target) target.scrollIntoView({ behavior: 'smooth' });
      return;
    }
    post({ type: 'link', href: a.href });
  });

  document.addEventListener('DOMContentLoaded', function () { highlightAll(document); });
})();
