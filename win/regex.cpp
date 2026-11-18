// regex.cpp — regular expressions for find & replace (std::wregex, ECMAScript
// syntax). The only C++ in the Windows app. MSVC's std::regex has no multiline
// mode, so a pattern with ^ or $ is matched line by line: the anchors then
// match at line breaks, as in the macOS app.
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <regex>
#include <string>
#include <vector>

extern "C" {
long rx_find_all(const wchar_t *text, long n, const wchar_t *pat, int icase, long max, long **out);
wchar_t *rx_replacement(const wchar_t *text, long n, long a, long len, const wchar_t *pat, int icase, const wchar_t *fmt);
}

static std::wregex::flag_type flags(int icase) {
    auto f = std::regex_constants::ECMAScript;
    if (icase) f |= std::regex_constants::icase;
    return f;
}

static bool has_anchors(const wchar_t *p) {
    for (; *p; p++) {
        if (*p == L'\\' && p[1]) {
            p++;
            continue;
        }
        if (*p == L'^' || *p == L'$') return true;
    }
    return false;
}

static void collect(const wchar_t *text, long from, long to, const std::wregex &re, std::vector<long> &v, long max, bool prev) {
    auto fl = prev && from > 0 ? std::regex_constants::match_prev_avail : std::regex_constants::match_default;
    for (std::wcregex_iterator it(text + from, text + to, re, fl), end; it != end && (long)v.size() / 2 < max; ++it) {
        if (it->length(0) == 0) continue; // e.g. ^ or a*
        v.push_back(from + (long)it->position(0));
        v.push_back((long)it->length(0));
    }
}

long rx_find_all(const wchar_t *text, long n, const wchar_t *pat, int icase, long max, long **out) {
    *out = nullptr;
    try {
        std::wregex re(pat, flags(icase));
        std::vector<long> v;
        if (has_anchors(pat)) {
            for (long s = 0; s <= n && (long)v.size() / 2 < max;) {
                long e = s;
                while (e < n && text[e] != L'\n') e++;
                collect(text, s, e, re, v, max, false);
                s = e + 1;
            }
        } else {
            collect(text, 0, n, re, v, max, false);
        }
        *out = (long *)std::malloc(sizeof(long) * (v.size() + 2));
        if (!v.empty()) std::memcpy(*out, v.data(), sizeof(long) * v.size());
        return (long)(v.size() / 2);
    } catch (...) { // a bad pattern, or one too complex for the engine
        return -1;
    }
}

wchar_t *rx_replacement(const wchar_t *text, long n, long a, long len, const wchar_t *pat, int icase, const wchar_t *fmt) {
    try {
        std::wregex re(pat, flags(icase));
        long from = 0, to = n;
        if (has_anchors(pat)) {
            from = a;
            while (from > 0 && text[from - 1] != L'\n') from--;
            to = a;
            while (to < n && text[to] != L'\n') to++;
        } else {
            from = a;
        }
        auto fl = from > 0 && !has_anchors(pat) ? std::regex_constants::match_prev_avail : std::regex_constants::match_default;
        for (std::wcregex_iterator it(text + from, text + to, re, fl), end; it != end; ++it) {
            long pos = from + (long)it->position(0);
            if (pos > a) break;
            if (pos == a && (long)it->length(0) == len) {
                std::wstring r = it->format(fmt);
                wchar_t *s = (wchar_t *)std::malloc(sizeof(wchar_t) * (r.size() + 1));
                std::wmemcpy(s, r.c_str(), r.size() + 1);
                return s;
            }
        }
        return nullptr;
    } catch (...) {
        return nullptr;
    }
}
