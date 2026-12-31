/* The 4 KB pages of a dce_line_t that the core's data cache misses most, the
 * first CORE_LINE_SHARE chosen for the least misses left in the worst of V.34,
 * V.90 and V.92 (measured with recorded calls). A wrong order costs time only. */
#ifndef V90D_CORE_PAGES_H
#define V90D_CORE_PAGES_H
#include "xchg.h"
static const unsigned char CORE_LINE_PAGES[] = {
	1, 0, 6, 15, 13, 3, 10, 11, 16, 41, 39, 14, 8, 26, 7, 28, 21, 27, 30, 18, 2, 5
};
/* how many of them each of two lines gets */
#define CORE_LINE_SHARE ((CORE_SLOTS - CORE_TABLES) / XCHG_LINES)
#endif
