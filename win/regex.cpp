// regex.cpp — regular expressions for find & replace (std::wregex, ECMAScript
// syntax). The only C++ in the Windows app. MSVC's std::regex has no multiline
// mode, so a pattern with ^ or $ is matched line by line: the anchors then
// match at line breaks, as in the macOS app.
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <new>
#include <regex>
#include <string>
#include <vector>

extern "C" {
long rx_find_all(const wchar_t *text, long n, const wchar_t *pat, int icase, long **out);
wchar_t *rx_replacement(const wchar_t *text, long n, long a, long len, const wchar_t *pat, int icase, const wchar_t *fmt);
}

static std::wregex::flag_type flags(int icase) {
    auto f = std::regex_constants::ECMAScript;
    if (icase) f |= std::regex_constants::icase;
    return f;
}

static bool has_anchors(const wchar_t *p) {
    bool in_class = false;
    for (; *p; p++) {
        if (*p == L'\\' && p[1]) {
            p++;
            continue;
        }
        if (*p == L'[') in_class = true;
        if (*p == L']') in_class = false;
        if (!in_class && (*p == L'^' || *p == L'$')) return true;
    }
    return false;
}

template<class Visit>
static void matches(const wchar_t *text, long n, const wchar_t *pat, int icase, Visit visit) {
    std::wregex re(pat, flags(icase));
    bool lines = has_anchors(pat);
    for (long from = 0; from < n;) {
        long to = lines ? from : n;
        while (to < n && text[to] != L'\n') to++;
        for (std::wcregex_iterator it(text + from, text + to, re), end; it != end; ++it) {
            if (it->length() && !visit(*it)) return;
        }
        if (to == n) break;
        from = to + 1;
    }
}

long rx_find_all(const wchar_t *text, long n, const wchar_t *pat, int icase, long **out) {
    *out = nullptr;
    try {
        std::vector<long> v;
        matches(text, n, pat, icase, [&](const std::wcmatch &m) {
            v.push_back((long)(m[0].first - text));
            v.push_back((long)m.length());
            return true;
        });
        if (v.empty()) return 0;
        *out = (long *)std::malloc(sizeof(long) * v.size());
        if (!*out) return -2;
        std::memcpy(*out, v.data(), sizeof(long) * v.size());
        return (long)(v.size() / 2);
    } catch (const std::bad_alloc &) {
        return -2;
    } catch (...) {
        return -1;
    }
}

// Format one or all matches in the selected span with the original search context.
wchar_t *rx_replacement(const wchar_t *text, long n, long a, long len, const wchar_t *pat, int icase, const wchar_t *fmt) {
    if (a < 0 || len <= 0 || a > n - len) return nullptr;
    try {
        std::wstring result;
        const wchar_t *next = text + a, *stop = next + len;
        matches(text, n, pat, icase, [&](const std::wcmatch &m) {
            if (m[0].first < next) return true;
            if (m[0].second > stop || (next == text + a && m[0].first != next)) return false;
            result.append(next, m[0].first);
            result += m.format(fmt);
            next = m[0].second;
            return next < stop;
        });
        if (next != stop) return nullptr;
        wchar_t *s = (wchar_t *)std::malloc(sizeof(wchar_t) * (result.size() + 1));
        if (s) std::wmemcpy(s, result.c_str(), result.size() + 1);
        return s;
    } catch (...) {
        return nullptr;
    }
}
