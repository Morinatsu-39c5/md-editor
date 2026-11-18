/* strings.h for MSVC: the POSIX case-insensitive comparisons the core uses */
#ifndef MD_WIN_STRINGS_H
#define MD_WIN_STRINGS_H
#include <string.h>
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#endif
