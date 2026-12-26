/*
 * Copyright (C) 2026 - Oroneta
 * Derived from sim/arisr_sim.[ch] of lib-protoarisr-c, Copyright (C) 2025-2026 - ARIS Alliance
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "air.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct { bool used; int handle, to; uint32_t at; char tag[AIR_TAG]; } rec_t;
typedef struct {
    bool on;
    int  x, y, role, n_nets;
    int  layer_of[2], net_of[LAYERS];               /* index of net <-> layer, -1 = none */
    uint32_t poll, nvm;
    uint64_t air_us[LAYERS];
    struct { uint32_t minute, us; } hour[LAYERS][61];       /* airtime of each of the last minutes */
    uint32_t tx[LAYERS];
    int  last_id;                                   /* id and origin of the message being delivered */
    arisr_node_cfg_t cfg;
    arisr_node_t n;
    rec_t rec[128];                                 /* by ARIS message id */
} node_t;
typedef struct { bool live; int node, layer; uint32_t start, end; int len; uint8_t buf[ARISR_MTU]; } tx_t;

#define TXS 512
#define T0  1000u                                   /* the nodes do not like to start at 0 */
static node_t nodes[AIR_NODES];
static tx_t   txs[TXS];
static int    tx_at, n_nodes;
static uint32_t now_ms, rng, busy_until[LAYERS];
static air_cfg_t cfg;
static air_ops_t ops_;
static air_layer_stats_t lstats[LAYERS];

static const arisr_region_t *region(int layer) { return arisr_region(layer == BANDADA ? ARISR_EU868 : ARISR_EU869); }
static arisr_link_t link_troncal;

static uint32_t rnd32(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

/* FSK50 is received in 167 kHz, LoRa in its bandwidth. 6 dB of noise figure */
static float noise_dbm(int layer) { return -174.f + 6.f + 10.f * log10f(layer == BANDADA ? 167e3f : (float)region(layer)->bw_hz); }
static float floor_db(int layer) { return (layer == BANDADA ? arisr_phy_fsk50.floor_q4 : arisr_snr_floor_q4(7)) / 4.f; }

static float mean_dbm(int a, int b, int layer)
{
    float dx = (float)(nodes[a].x - nodes[b].x), dy = (float)(nodes[a].y - nodes[b].y), d2 = dx * dx + dy * dy;
    if (d2 < 1) d2 = 1;
    /* free space at 1 m for ~900 MHz = 31.5 dB */
    return cfg.dbm[layer] - 31.5f - cfg.loss[layer] * 5.f * log10f(d2);
}

static void node_mac(int i, uint8_t *m) { m[0] = 2; m[1] = 0x4F; m[2] = 0x52; m[3] = 0x4E; m[4] = (uint8_t)(i >> 8); m[5] = (uint8_t)i; }
static int mac_node(const uint8_t *m)
{
    static const uint8_t p[4] = { 2, 0x4F, 0x52, 0x4E };
    int i = m[4] << 8 | m[5];
    return memcmp(m, p, 4) == 0 && i < n_nodes ? i : -1;
}

static uint32_t airtime_us(int layer, uint16_t len)
{
    const arisr_region_t *r = region(layer);
    return layer == BANDADA ? arisr_phy_fsk50.airtime_us(len) : arisr_airtime_us(7, r->bw_hz, r->cr, len);
}

/* ---- what the node code asks from its board ---- */

static bool op_send(void *ctx, uint8_t net, const uint8_t *buf, size_t len)
{
    node_t *s = ctx;
    int layer = s->layer_of[net];
    tx_t *t = &txs[tx_at];
    if (t->live) return false;
    tx_at = (tx_at + 1) % TXS;
    uint32_t us = airtime_us(layer, (uint16_t)len);
    *t = (tx_t){ .live = true, .node = (int)(s - nodes), .layer = layer, .start = now_ms, .end = now_ms + us / 1000 + 1, .len = (int)len };
    memcpy(t->buf, buf, len);
    s->air_us[layer] += us;
    uint32_t minute = now_ms / 60000 + 1;
    if (s->hour[layer][minute % 61].minute != minute) { s->hour[layer][minute % 61].minute = minute; s->hour[layer][minute % 61].us = 0; }
    s->hour[layer][minute % 61].us += us;
    s->tx[layer]++;
    lstats[layer].tx++;
    uint32_t from = (int32_t)(busy_until[layer] - t->start) > 0 ? busy_until[layer] : t->start;
    if ((int32_t)(t->end - from) > 0) { lstats[layer].busy_ms += t->end - from; busy_until[layer] = t->end; }
    return true;
}

static bool op_busy(void *ctx, uint8_t net)
{
    const node_t *s = ctx;
    int layer = s->layer_of[net], me = (int)(s - nodes);
    for (int i = 0; i < TXS; i++)
        if (txs[i].live && txs[i].layer == layer && txs[i].start < now_ms && nodes[txs[i].node].on &&
            mean_dbm(txs[i].node, me, layer) - noise_dbm(layer) > floor_db(layer)) return true;
    return false;
}

static uint32_t op_rand(void *ctx) { (void)ctx; return rnd32(); }
static bool op_nvm(void *ctx, uint32_t limit) { ((node_t *)ctx)->nvm = limit; return true; }

static void op_msg(void *ctx, const arisr_msg_t *m)
{
    node_t *s = ctx;
    int from = mac_node(m->origin);
    if (!ops_.message || from < 0 || !m->authenticated) return;
    const rec_t *r = &nodes[from].rec[s->last_id & 127];
    ops_.message(&(air_msg_t){ .t = now_ms - T0, .latency = r->used ? now_ms - r->at : 0, .layer = s->layer_of[m->net],
        .to = (int)(s - nodes), .from = from, .hops = m->hops, .type = m->typed ? m->type : 0, .len = m->len, .tag = r->used ? r->tag : "", .data = m->data });
}

static void op_evt(void *ctx, const arisr_evt_t *v)
{
    node_t *s = ctx;
    if (v->type == ARISR_EVT_DELIVERED && v->frame) s->last_id = v->frame->id;
    if ((v->type != ARISR_EVT_SENT && v->type != ARISR_EVT_FAILED) || !ops_.done) return;
    for (int i = 0; i < 128; i++) {
        const rec_t *r = &s->rec[i];
        if (!r->used || r->handle != v->handle) continue;
        ops_.done(&(air_done_t){ .t = now_ms - T0, .latency = now_ms - r->at, .layer = s->layer_of[v->net], .from = (int)(s - nodes),
                                 .to = r->to, .ok = v->type == ARISR_EVT_SENT, .tag = r->tag });
        return;
    }
}

static const arisr_ops_t node_ops = { op_send, op_busy, op_rand, op_nvm, op_msg, op_evt };

/* ---- control ---- */

void air_default(air_cfg_t *c) { *c = (air_cfg_t){ .seed = 1, .hello_ms = 30000, .loss = { 3.f, 3.f }, .dbm = { 14.f, 17.f } }; }

void air_reset(const air_cfg_t *c, const air_ops_t *o)
{
    memset(nodes, 0, sizeof nodes);
    memset(txs, 0, sizeof txs);
    memset(lstats, 0, sizeof lstats);
    cfg = *c;
    for (int l = 0; l < LAYERS; l++) {
        if (cfg.dbm[l] > region(l)->eirp_dbm) cfg.dbm[l] = region(l)->eirp_dbm;
        busy_until[l] = T0;
    }
    ops_ = *o;
    rng = c->seed ? c->seed : 1;
    for (int i = 0; i < 8; i++) rnd32();            /* small seeds give small first numbers */
    n_nodes = tx_at = 0;
    now_ms = T0;
    const arisr_region_t *t = region(TRONCAL);
    link_troncal = (arisr_link_t){ .sf = 7, .cr = t->cr, .bw_hz = t->bw_hz, .duty_permille = t->duty_permille, .own_band = true };
}

static bool boot(node_t *s)
{
    s->poll = now_ms;
    return arisr_node_init(&s->n, &s->cfg, &node_ops, s, s->nvm, now_ms) == kARISR_OK;
}

int air_add(int x, int y, int role, unsigned layers, bool relay)
{
    static const char ids[LAYERS][5] = { "ORNB", "ORNA" };
    if (n_nodes >= AIR_NODES || !(layers & 3)) return -1;
    node_t *s = &nodes[n_nodes];
    memset(s, 0, sizeof *s);
    int main_layer = layers & 1 ? BANDADA : TRONCAL;
    const arisr_region_t *r = region(main_layer);
    s->cfg = (arisr_node_cfg_t){ .role = ARISR_ROLE_NODE, .relay = relay, .hello_ms = cfg.hello_ms, .sf = 7, .cr = r->cr, .bw_hz = r->bw_hz,
                                 .duty_permille = r->duty_permille, .phy = main_layer == BANDADA ? &arisr_phy_fsk50 : NULL,
                                 .link_b = layers == 3 ? &link_troncal : NULL, .lat_e7 = y * 90, .lon_e7 = x * 90 };
    node_mac(n_nodes, s->cfg.mac);
    s->net_of[0] = s->net_of[1] = -1;
    for (int l = main_layer; l < LAYERS; l++) {
        if (!(layers >> l & 1)) continue;
        arisr_net_cfg_t *c = &s->cfg.nets[s->n_nets];
        memcpy(c->id, ids[l], 4);
        for (int i = 0; i < 16; i++) c->key[i] = (uint8_t)(l * 31 + i * 17 + 5);        /* simulation only: not a secret */
        s->layer_of[s->n_nets] = l;
        s->net_of[l] = s->n_nets++;
    }
    s->cfg.n_nets = (uint8_t)s->n_nets;
    s->x = x; s->y = y; s->role = role; s->on = true;
    if (!boot(s)) return -1;
    return n_nodes++;
}

int  air_count(void) { return n_nodes; }
void air_move(int i, int x, int y) { nodes[i].x = x; nodes[i].y = y; }
bool air_on(int i) { return nodes[i].on; }
bool air_has(int i, int layer) { return nodes[i].net_of[layer] >= 0; }
arisr_node_t *air_node(int i) { return &nodes[i].n; }
uint32_t air_now(void) { return now_ms - T0; }
const air_layer_stats_t *air_layer_stats(int l) { return &lstats[l]; }
uint32_t air_hour_us(int i, int l)
{
    uint32_t sum = 0, minute = now_ms / 60000 + 1;
    for (int k = 0; k < 61; k++) if (nodes[i].hour[l][k].minute && minute - nodes[i].hour[l][k].minute <= 60) sum += nodes[i].hour[l][k].us;
    return sum;
}
uint64_t air_airtime_us(int i, int l) { return nodes[i].air_us[l]; }
uint32_t air_tx(int i, int l) { return nodes[i].tx[l]; }
/* Not all the same: they would refill together and then transmit in step */
void air_drain(int i) { nodes[i].n.duty_us[0] = rnd32() % 100000; nodes[i].n.duty_us[1] = rnd32() % 1000000; }

void air_power(int i, bool on)
{
    if (on && !nodes[i].on) { boot(&nodes[i]); memset(nodes[i].rec, 0, sizeof nodes[i].rec); }
    nodes[i].on = on;
}

int air_send(int from, int to, int layer, uint16_t type, const uint8_t *data, int len, bool reliable, const char *tag)
{
    node_t *s = &nodes[from];
    uint8_t b[2 + 256], d[1][6];
    if (!s->on || s->net_of[layer] < 0 || len < 0 || len > 256) return -(int)kARISR_ERR_INVALID_ARGUMENT;
    b[0] = (uint8_t)(type >> 8);
    b[1] = (uint8_t)type;
    if (len) memcpy(b + 2, data, (size_t)len);
    if (to < 0) memcpy(d[0], ARISR_BROADCAST, 6); else node_mac(to, d[0]);
    uint8_t id = s->n.next_id;
    int h = arisr_node_send(&s->n, (uint8_t)s->net_of[layer], (const uint8_t (*)[6])d, 1, b, (uint16_t)(len + 2),
                            (uint8_t)(ARISR_SEND_TYPED | (reliable && to >= 0 ? ARISR_SEND_RELIABLE : 0)), now_ms);
    if (h < 0) return h;
    rec_t *r = &s->rec[id & 127];
    *r = (rec_t){ .used = true, .handle = h, .to = to, .at = now_ms };
    snprintf(r->tag, sizeof r->tag, "%s", tag ? tag : "");
    s->poll = now_ms;
    return h;
}

static void tx_end(tx_t *t)
{
    int L = t->layer;
    t->live = false;
    if (!nodes[t->node].on) return;                 /* cut in the middle: nobody gets it whole */
    arisr_node_tx_done(&nodes[t->node].n, now_ms);
    nodes[t->node].poll = now_ms;
    /* outer header: origin at 12, options are read with the code of ARIS */
    arisr_frame_t f;
    int opt = -1, origin = mac_node(t->buf + 12), net = nodes[t->node].net_of[L];
    if (arisr_frame_peek(&nodes[t->node].n.nets[net], t->buf, (size_t)t->len, &f) == kARISR_OK) opt = f.opt;
    for (int r = 0; r < n_nodes; r++) {
        if (r == t->node || !nodes[r].on || nodes[r].net_of[L] < 0) continue;
        float p = mean_dbm(t->node, r, L) + ((float)(rnd32() % 1000) + (float)(rnd32() % 1000) - 1000) / 250.f;
        float snr = p - noise_dbm(L);
        if (snr < floor_db(L)) continue;
        bool lost = false;
        for (int i = 0; i < TXS && !lost; i++) {
            const tx_t *o = &txs[i];
            if (o == t || o->end == 0 || o->end <= t->start || o->start >= t->end) continue;
            lost = o->node == r || (o->layer == L && mean_dbm(o->node, r, L) > p - 6);
        }
        if (lost) lstats[L].collisions++; else lstats[L].heard++;
        if (ops_.hop) ops_.hop(&(air_hop_t){ .t = now_ms - T0, .dur = t->end - t->start, .layer = L, .from = t->node, .to = r, .origin = origin, .opt = opt, .ok = !lost });
        if (lost) continue;
        uint8_t b[ARISR_MTU];
        memcpy(b, t->buf, (size_t)t->len);
        int q = (int)(L == TRONCAL && snr > 12 ? 12 : snr > 100 ? 100 : snr);           /* LoRa chips saturate around there */
        arisr_node_rx(&nodes[r].n, b, (size_t)t->len, (int16_t)p, (int8_t)q, now_ms);
        nodes[r].poll = now_ms;
    }
}

void air_step(uint32_t ms)
{
    uint32_t stop = now_ms + ms;
    while (now_ms != stop) {
        uint32_t next = stop;                       /* jump to the next thing that happens */
        for (int i = 0; i < n_nodes; i++) if (nodes[i].on && (int32_t)(next - nodes[i].poll) > 0) next = nodes[i].poll;
        for (int i = 0; i < TXS; i++) if (txs[i].live && (int32_t)(next - txs[i].end) > 0) next = txs[i].end;
        now_ms = (int32_t)(next - now_ms) > 0 ? next : now_ms + 1;
        for (int i = 0; i < TXS; i++) if (txs[i].live && txs[i].end <= now_ms) tx_end(&txs[i]);
        for (int i = 0; i < n_nodes; i++)
            if (nodes[i].on && (int32_t)(now_ms - nodes[i].poll) >= 0) nodes[i].poll = now_ms + arisr_node_poll(&nodes[i].n, now_ms);
    }
}

static const arisr_peer_t *route(int node, int dst, int layer)
{
    uint8_t m[6];
    if (nodes[node].net_of[layer] < 0) return NULL;
    node_mac(dst, m);
    return arisr_node_route(&nodes[node].n, (uint8_t)nodes[node].net_of[layer], m, now_ms);
}

int air_route(int node, int dst, int layer, int *metric)
{
    const arisr_peer_t *r = route(node, dst, layer);
    if (metric) *metric = r ? r->metric : -1;
    return r ? mac_node(r->next) : -1;
}

int air_best_tower(int node, int layer)
{
    const arisr_peer_t *best = NULL;
    int who = -1;
    for (int i = 0; i < n_nodes; i++) {
        const arisr_peer_t *r = nodes[i].role == AIR_TOWER && i != node ? route(node, i, layer) : NULL;
        if (r && (!best || r->metric < best->metric || (r->metric == best->metric && r->neighbour && r->snr > best->snr))) { best = r; who = i; }
    }
    return who;
}

int air_range_m(int l) { return (int)powf(10.f, (cfg.dbm[l] - 31.5f - noise_dbm(l) - floor_db(l)) / (10.f * cfg.loss[l])); }
