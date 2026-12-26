/*
 * Copyright (C) 2026 - Oroneta
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
/* radio/src/air.c as it is, plus a window to the chunks that went through the air, for the "one order, byte by byte" section. */
#include "../../../radio/src/air.c"

#define EXPORT(n) __attribute__((export_name(#n)))
static int at;                                      /* next one to look at */
static const tx_t *cur;
static uint8_t plain[ARISR_MTU];

/* Moves to the next chunk that has finished. False when there are no more */
EXPORT(live_chunk) int live_chunk(void)
{
    if (at == tx_at || txs[at].live) return 0;
    cur = &txs[at];
    at = (at + 1) % TXS;
    return 1;
}
EXPORT(live_chunk_forget) void live_chunk_forget(void) { at = tx_at; cur = NULL; }
EXPORT(live_chunk_ptr) const uint8_t *live_chunk_ptr(void) { return cur->buf; }
EXPORT(live_chunk_len) int live_chunk_len(void) { return cur->len; }
EXPORT(live_chunk_node) int live_chunk_node(void) { return cur->node; }
EXPORT(live_chunk_layer) int live_chunk_layer(void) { return cur->layer; }
EXPORT(live_chunk_start) uint32_t live_chunk_start(void) { return cur->start - T0; }
EXPORT(live_chunk_end) uint32_t live_chunk_end(void) { return cur->end - T0; }

/* Opens a copy with the key of the network, with the code of ARIS. Length of the content, or minus the ARIS error */
EXPORT(live_open) int live_open(void)
{
    arisr_frame_t f;
    static uint8_t b[ARISR_MTU];
    memcpy(b, cur->buf, (size_t)cur->len);
    int e = (int)arisr_frame_decode(&nodes[cur->node].n.nets[nodes[cur->node].net_of[cur->layer]], b, (size_t)cur->len, &f);
    if (e != (int)kARISR_OK) return -e;
    if (f.payload) memcpy(plain, f.payload, f.len);
    return f.payload ? f.len : 0;
}
EXPORT(live_plain) const uint8_t *live_plain(void) { return plain; }
