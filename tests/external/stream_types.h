// Give zlib's typedefs Win64 widths without touching the pinned sources.
// The public header also has a trailing reserved word, absent in the main Store
// layout. The adapter checks the common prefix and translates sizeof only.
#include <stdint.h>
#include "zconf.h"
#define uLong uint32_t
#define uLongf uint32_t
