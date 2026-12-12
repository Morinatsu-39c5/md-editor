// Portable regression tests for the search engine used by win/find.c.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>

extern "C" long rx_find_all(const wchar_t *, long, const wchar_t *, int, long **);
extern "C" wchar_t *rx_replacement(const wchar_t *, long, long, long, const wchar_t *, int, const wchar_t *);

int main() {
    long *hits = nullptr;
    assert(rx_find_all(L"AB\nCD", 5, L"[^0-9]+", 0, &hits) == 1);
    assert(hits[0] == 0 && hits[1] == 5);
    std::free(hits);
    assert(rx_find_all(L"AB\nCD", 5, L"^[A-Z]+$", 0, &hits) == 2);
    assert(hits[0] == 0 && hits[1] == 2 && hits[2] == 3 && hits[3] == 2);
    std::free(hits);
    assert(rx_find_all(L"$\n$", 3, L"[$]\\n\\$", 0, &hits) == 1);
    std::free(hits);
    assert(rx_find_all(L"A", 1, L"[", 0, &hits) == -1 && !hits);
    wchar_t *s = rx_replacement(L"abc123", 6, 0, 3, L"(abc)(?=123)", 0, L"$1!");
    assert(s && !std::wcscmp(s, L"abc!"));
    std::free(s);
    s = rx_replacement(L"A\n\nB", 4, 0, 4, L"^(.)$", 0, L"<$1>");
    assert(s && !std::wcscmp(s, L"<A>\n\n<B>"));
    std::free(s);
    std::wstring many(20001, L'a');
    assert(rx_find_all(many.c_str(), 20001, L"a", 0, &hits) == 20001);
    assert(hits[40000] == 20000 && hits[40001] == 1);
    std::free(hits);
    s = rx_replacement(many.c_str(), 20001, 0, 20001, L"(a)", 0, L"$1!");
    assert(s && std::wcslen(s) == 40002 && s[40001] == L'!');
    std::free(s);
    std::puts("Regex tests passed");
}
