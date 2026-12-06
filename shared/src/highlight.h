/* highlight.h — lightweight Markdown tokenizer for editor syntax colouring */
#ifndef MD_HIGHLIGHT_H
#define MD_HIGHLIGHT_H

typedef enum {
    HL_HEADING,
    HL_STRONG,
    HL_EMPH,
    HL_STRIKE,
    HL_CODE,
    HL_CODEBLOCK,
    HL_LINK,
    HL_URL,
    HL_QUOTE,
    HL_LIST,
    HL_HR,
    HL_HTML,
    HL_TABLE,
    HL_MATH,   /* $…$ and $$…$$ */
    HL_MARKER, /* syntax characters such as ** # ` */
    HL_COUNT
} HlKind;

typedef struct {
    int start, len; /* byte offsets into the UTF-8 source */
    HlKind kind;
} HlSpan;

/* Scans UTF-8 text and returns a malloc'd span array (caller frees).
   Later spans should be applied over earlier ones. */
int hl_scan(const char *s, int len, HlSpan **out);

#endif
