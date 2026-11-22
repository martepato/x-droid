/* SPDX-License-Identifier: MIT */
/* Minimal string.h for the freestanding tools: the tool defines these. */
#ifndef XDROID_TOOLS_STRING_H
#define XDROID_TOOLS_STRING_H
typedef __SIZE_TYPE__ size_t;
#ifndef NULL
#define NULL ((void *)0)
#endif
void *memset(void *s, int c, size_t n);
void *memcpy(void *d, const void *s, size_t n);
#endif
