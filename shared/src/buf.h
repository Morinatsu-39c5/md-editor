/* buf.h — growable byte buffer */
#ifndef MD_BUF_H
#define MD_BUF_H

#include <stddef.h>

typedef struct {
    char *data;
    size_t len, cap;
} Buf;

void buf_init(Buf *b);
void buf_free(Buf *b);
void buf_reserve(Buf *b, size_t extra);
void buf_put(Buf *b, const char *s, size_t n);
void buf_puts(Buf *b, const char *s);
void buf_putc(Buf *b, char c);
void buf_printf(Buf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
/* Returns a NUL-terminated view of the contents (never NULL). */
const char *buf_cstr(Buf *b);
/* Hands the malloc'd, NUL-terminated contents to the caller and resets b. */
char *buf_detach(Buf *b);

#endif
