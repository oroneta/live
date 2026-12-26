/*
 * Copyright (C) 2026 - Oroneta
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
/* aris-air for the browser. radio/src/main.c is compiled as it is; only its way of reading lines changes: a page cannot
 * block on stdin, so each call to live_line() is one line, and the loop of main() ends after it. */
#include <stdio.h>
#include "air.h"

static char in[1 << 16];
static int  in_len = -1;
static bool started;

static char *one_line(char *to, int size)
{
    if (in_len < 0 || in_len >= size) return NULL;
    for (int i = 0; i < in_len; i++) to[i] = in[i];
    to[in_len] = 0;
    in_len = -1;
    return to;
}
/* main() resets the air when it starts, and here it starts with every line */
static void first_reset(const air_cfg_t *c, const air_ops_t *o) { if (!started || in_len < 0) air_reset(c, o); started = true; }

#define fgets(to, size, from) one_line(to, size)
#define feof(from) true
#define setvbuf(...) ((void)0)
#define air_reset first_reset
#define main aris_air
#include "../../../radio/src/main.c"

__attribute__((export_name("live_in"))) char *live_in(void) { return in; }
__attribute__((export_name("live_line"))) void live_line(int len) { in_len = len; aris_air(); }
