/* mdrender — command-line Markdown → HTML using the editor's renderer.
 *   mdrender [-l] [file]      (-l adds data-line attributes; stdin if no file) */
#include "../src/markdown.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    int flags = 0;
    const char *path = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-l")) flags |= MD_SOURCE_LINES;
        else path = argv[i];
    }
    FILE *f = path ? fopen(path, "rb") : stdin;
    if (!f) {
        perror(path);
        return 1;
    }
    size_t cap = 1 << 16, len = 0, n;
    char *s = malloc(cap);
    while ((n = fread(s + len, 1, cap - len, f)) > 0) {
        len += n;
        if (len == cap) s = realloc(s, cap *= 2);
    }
    if (path) fclose(f);
    char *html = md_to_html(s, len, flags);
    fputs(html, stdout);
    free(html);
    free(s);
    return 0;
}
