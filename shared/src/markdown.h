/* markdown.h — GitHub-flavoured Markdown to HTML renderer */
#ifndef MD_MARKDOWN_H
#define MD_MARKDOWN_H

#include <stddef.h>

enum {
    /* Add data-line="N" (0-based source line) to block elements and leave
       task-list checkboxes clickable. Used by the live preview. */
    MD_SOURCE_LINES = 1 << 0,
};

typedef struct {
    int level;  /* 1..6 */
    int line;   /* 0-based source line */
    char *text; /* plain text */
    char *id;   /* anchor id */
} MdHeading;

typedef struct {
    char *html;
    MdHeading *headings;
    int nheadings;
} MdResult;

void md_render(const char *src, size_t len, int flags, MdResult *out);
void md_result_free(MdResult *r);

/* Offset of the space/x inside a task marker on a UTF-8 source line.
   The prefix is ASCII, so this is also its UTF-16 offset. -1 if absent. */
int md_task_offset(const char *line);

/* Convenience: returns malloc'd HTML. */
char *md_to_html(const char *src, size_t len, int flags);

#endif
