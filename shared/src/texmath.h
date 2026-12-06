/* texmath.h — LaTeX math to MathML (a large practical subset of TeX/AMS math) */
#ifndef MD_TEXMATH_H
#define MD_TEXMATH_H

#include "buf.h"

#include <stddef.h>

/* Appends a complete <math> element for the TeX source to `out`.
   Never fails: unknown commands are shown in red as <merror>. */
void tex_to_mathml(const char *tex, size_t len, int display, Buf *out);

#endif
