/* Force-included into every Windows translation unit (cl /FIcompat.h): the
   few GNU / POSIX bits the shared C core uses that MSVC lacks. */
#ifndef MD_WIN_COMPAT_H
#define MD_WIN_COMPAT_H

/* These shims are for the shared C sources only. */
#ifndef __cplusplus

#include <stddef.h>
#include <string.h>

#define __attribute__(x)

static __inline void *md_memmem(const void *hay, size_t hn, const void *needle, size_t nn) {
    const char *h = (const char *)hay, *n = (const char *)needle;
    if (!nn) return (void *)h;
    for (size_t i = 0; i + nn <= hn; i++)
        if (h[i] == n[0] && !memcmp(h + i, n, nn)) return (void *)(h + i);
    return NULL;
}
#define memmem md_memmem
#endif /* !__cplusplus */

#endif
