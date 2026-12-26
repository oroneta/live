/*
 * Copyright (C) 2026 - Oroneta
 * Derived from sim/arisr_sim.[ch] of lib-protoarisr-c, Copyright (C) 2025-2026 - ARIS Alliance
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
/**
 * Discrete event simulator of the two Oroneta radio layers. The nodes are the real arisr_node_t of the firmware;
 * only the air is a model: log-distance path loss, thermal noise, fading per packet, half duplex, collisions with
 * 6 dB of capture and listen before talk. The two layers are different bands and do not disturb each other, except
 * inside one node: while one of its radios transmits, the other one is deaf.
 */
#ifndef AIR_H
#define AIR_H
#include "arisr_node.h"

#define AIR_NODES 256
#define AIR_TAG   48
enum { BANDADA, TRONCAL, LAYERS };
enum { AIR_DRONE, AIR_TOWER };
#define AIR_ALL   (-1)
#define AIR_BUSY  (-(int)kARISR_ERR_NO_RESOURCES)

typedef struct {
    uint32_t seed, hello_ms;
    float    loss[LAYERS];          /* path loss exponent */
    float    dbm[LAYERS];           /* EIRP; the limit of the region rules */
} air_cfg_t;

typedef struct {
    uint32_t t, latency;            /* ms */
    int layer, to, from, hops;
    uint16_t type, len;
    const char *tag;                /* of the send, "" if it is no longer known */
    const uint8_t *data;
} air_msg_t;

typedef struct {
    uint32_t t, latency;
    int layer, from, to;            /* to = AIR_ALL: broadcast */
    bool ok;
    const char *tag;
} air_done_t;

typedef struct {
    uint32_t t, dur;
    int layer, from, to, origin, opt;
    bool ok;
} air_hop_t;

typedef struct {
    void (*message)(const air_msg_t *m);
    void (*done)(const air_done_t *d);
    void (*hop)(const air_hop_t *h);        /* one per transmission and node in range. May be NULL */
} air_ops_t;

typedef struct { uint32_t tx, heard, collisions; uint64_t busy_ms; } air_layer_stats_t;

void     air_default(air_cfg_t *c);
void     air_reset(const air_cfg_t *c, const air_ops_t *ops);
int      air_add(int x, int y, int role, unsigned layers /* bit 0 bandada, bit 1 troncal */, bool relay);
int      air_count(void);
void     air_move(int node, int x, int y);
void     air_power(int node, bool on);
bool     air_on(int node);
bool     air_has(int node, int layer);
int      air_send(int from, int to, int layer, uint16_t type, const uint8_t *data, int len, bool reliable, const char *tag);
void     air_step(uint32_t ms);
uint32_t air_now(void);
int      air_best_tower(int node, int layer);       /* -1: no route to any */
int      air_route(int node, int dst, int layer, int *metric);      /* next hop or -1 */
int      air_range_m(int layer);
const air_layer_stats_t *air_layer_stats(int layer);
uint64_t air_airtime_us(int node, int layer);
uint32_t air_hour_us(int node, int layer);          /* in the last 60 to 61 minutes: what the law counts */
uint32_t air_tx(int node, int layer);
void     air_drain(int node);                       /* spends the allowance of a node that has just started */
arisr_node_t *air_node(int node);
#endif
