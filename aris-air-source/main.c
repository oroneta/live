/*
 * Copyright (C) 2026 - Oroneta
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
/* aris-air: the simulator of air.c as JSON lines on stdin/stdout. The protocol is in README.md. */
#include "air.h"
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LINE_MAX_ (1 << 16)
#define FIELDS 24
#define NAME 32

static const char *const layer_name[LAYERS] = { "bandada", "troncal" };
static char names[AIR_NODES][NAME];
static bool trace_hops = true, trace_hello = false;

/* ---- a very small JSON reader: one object, whose values are kept as text ---- */

typedef struct { char *key, *val; char kind; } field_t;     /* kind: s text, n number, t true, f false, 0 null, a array */
static field_t fields[FIELDS];
static int n_fields;

static char *skip(char *p) { while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++; return p; }

/* p at the opening quote. Returns the closing one, NULL if there is none. Escapes stay as they are */
static char *string_end(char *p)
{
    for (p++; *p && *p != '"'; p++) {
        if ((unsigned char)*p < 0x20) return NULL;
        if (*p != '\\') continue;
        if (!*++p || !strchr("\"\\/bfnrtu", *p)) return NULL;
        if (*p == 'u') for (int i = 0; i < 4; i++) if (!isxdigit((unsigned char)*++p)) return NULL;
    }
    return *p ? p : NULL;
}

static bool number_ok(const char *a, const char *b)
{
    char t[32], *e;
    if (b - a <= 0 || b - a >= (long)sizeof t) return false;
    memcpy(t, a, (size_t)(b - a));
    t[b - a] = 0;
    const char *d = t + (*t == '-');                    /* what strtod takes and JSON does not: +1 01 .5 1. 0x1 */
    if (!isdigit((unsigned char)*d) || (*d == '0' && isdigit((unsigned char)d[1])) || strspn(t, "0123456789+-.eE") != strlen(t)) return false;
    const char *dot = strchr(t, '.');
    if (dot && !isdigit((unsigned char)dot[1])) return false;
    double v = strtod(t, &e);
    return !*e && isfinite(v);
}

static bool parse(char *p)
{
    n_fields = 0;
    p = skip(p);
    if (*p++ != '{') return false;
    p = skip(p);
    if (*p == '}') return !*skip(p + 1);
    for (;;) {
        char *e;
        p = skip(p);
        if (*p != '"' || !(e = string_end(p)) || n_fields == FIELDS) return false;
        field_t *f = &fields[n_fields++];
        f->key = p + 1;
        *e = 0;
        p = skip(e + 1);
        if (*p++ != ':') return false;
        p = skip(p);
        f->val = p;
        if (*p == '"') {
            if (!(e = string_end(p))) return false;
            f->kind = 's';
            f->val = p + 1;
        } else if (*p == '[') {
            int depth = 0;
            for (e = p; *e; e++) {
                if (*e == '"' && !(e = string_end(e))) return false;
                if (*e == '[') depth++;
                if (*e == ']' && --depth == 0) break;
            }
            if (!*e) return false;
            f->kind = 'a';
        } else {
            for (e = p; *e && *e != ',' && *e != '}' && !isspace((unsigned char)*e); e++) { }
            size_t n = (size_t)(e - p);
            if (n == 4 && !memcmp(p, "true", 4)) f->kind = 't';
            else if (n == 5 && !memcmp(p, "false", 5)) f->kind = 'f';
            else if (n == 4 && !memcmp(p, "null", 4)) f->kind = 0;
            else if (number_ok(p, e)) f->kind = 'n';
            else return false;
            e--;
        }
        p = skip(e + 1);
        char sep = *p;
        e[f->kind == 's' ? 0 : 1] = 0;          /* end the value in place: `sep` was read before */
        if (sep == '}') return !*skip(p + 1);
        if (sep != ',') return false;
        p++;
    }
}

static const field_t *get(const char *key)
{
    for (int i = 0; i < n_fields; i++) if (!strcmp(fields[i].key, key)) return fields[i].kind ? &fields[i] : NULL;
    return NULL;
}

/* ---- answers ---- */

static bool failed;

static void close_line(void)
{
    const field_t *r = get("req");
    if (r && r->kind == 'n') printf(",\"req\":%s", r->val);
    if (r && r->kind == 's') printf(",\"req\":\"%s\"", r->val);
    puts("}");
    fflush(stdout);
}

static void error(const char *code, const char *fmt, ...)
{
    if (failed) return;
    failed = true;
    va_list a;
    printf("{\"ev\":\"error\",\"code\":\"%s\",\"msg\":\"", code);
    va_start(a, fmt);
    vprintf(fmt, a);
    va_end(a);
    putchar('"');
    close_line();
}

static void ok(const char *cmd) { printf("{\"ev\":\"ok\",\"cmd\":\"%s\"", cmd); }

static double num(const char *key, double def, double lo, double hi, bool must)
{
    const field_t *f = get(key);
    if (!f && !must) return def;
    double v = f && f->kind == 'n' ? strtod(f->val, NULL) : NAN;
    if (!(v >= lo && v <= hi)) { error("bad_value", "%s: number from %g to %g", key, lo, hi); return def; }
    return v;
}

static bool flag(const char *key, bool def)
{
    const field_t *f = get(key);
    if (!f) return def;
    if (f->kind != 't' && f->kind != 'f') { error("bad_value", "%s: true or false", key); return def; }
    return f->kind == 't';
}

static const char *text(const char *key, const char *def, size_t max)
{
    const field_t *f = get(key);
    if (!f && def) return def;
    if (!f || f->kind != 's' || strlen(f->val) > max) { error("bad_value", "%s: text of up to %zu characters", key, max); return ""; }
    return f->val;
}

static int layer(void)
{
    const char *s = text("layer", layer_name[BANDADA], 16);
    for (int l = 0; l < LAYERS; l++) if (!strcmp(s, layer_name[l])) return l;
    error("bad_value", "layer: bandada or troncal");
    return 0;
}

static int find(const char *id)
{
    for (int i = 0; i < air_count(); i++) if (!strcmp(names[i], id)) return i;
    return -1;
}

static bool name_ok(const char *s)
{
    size_t n = strlen(s);
    return n && n < NAME && strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-") == n;
}

static int node(const char *key)
{
    const char *s = text(key, NULL, NAME - 1);
    int i = failed ? -1 : find(s);
    if (i < 0) error("unknown_node", "%s: no such node", key);
    return i;
}

/* ---- events ---- */

static const char *who(int i) { return i < 0 ? "*" : names[i]; }

static void on_message(const air_msg_t *m)
{
    printf("{\"ev\":\"delivered\",\"t\":%u,\"layer\":\"%s\",\"to\":\"%s\",\"from\":\"%s\",\"hops\":%d,\"ms\":%u,\"type\":%u,\"tag\":\"%s\",\"hex\":\"",
           m->t, layer_name[m->layer], names[m->to], names[m->from], m->hops, m->latency, m->type, m->tag);
    for (int i = 0; i < m->len; i++) printf("%02x", m->data[i]);
    puts("\"}");
}

static void on_done(const air_done_t *d)
{
    printf("{\"ev\":\"%s\",\"t\":%u,\"layer\":\"%s\",\"from\":\"%s\",\"to\":\"%s\",\"tag\":\"%s\",\"ms\":%u}\n",
           d->ok ? "sent" : "failed", d->t, layer_name[d->layer], names[d->from], who(d->to), d->tag, d->latency);
}

static void on_hop(const air_hop_t *h)
{
    const char *kind = h->opt == ARISR_OPT_ACK ? "ack" : h->opt == ARISR_OPT_HELLO ? "hello" : h->opt == ARISR_OPT_SYNC ? "sync" : "data";
    if (!trace_hops || (h->opt == ARISR_OPT_HELLO && !trace_hello)) return;
    printf("{\"ev\":\"hop\",\"t\":%u,\"layer\":\"%s\",\"from\":\"%s\",\"to\":\"%s\",\"ok\":%s,\"kind\":\"%s\",\"origin\":\"%s\",\"ms\":%u}\n",
           h->t, layer_name[h->layer], names[h->from], names[h->to], h->ok ? "true" : "false", kind, who(h->origin), h->dur);
}

static const air_ops_t ops = { on_message, on_done, on_hop };

/* ---- orders ---- */

static void do_reset(void)
{
    air_cfg_t c;
    air_default(&c);
    c.seed = (uint32_t)num("seed", 1, 0, 4294967295.0, false);
    c.hello_ms = (uint32_t)(num("hello_s", 30, 5, 3600, false) * 1000);
    c.loss[BANDADA] = (float)num("loss_bandada", 3, 2, 6, false);
    c.loss[TRONCAL] = (float)num("loss_troncal", 3, 2, 6, false);
    c.dbm[BANDADA] = (float)num("dbm_bandada", 14, -10, 14, false);
    c.dbm[TRONCAL] = (float)num("dbm_troncal", 17, -10, 27, false);
    if (failed) return;
    trace_hops = true;
    trace_hello = false;
    air_reset(&c, &ops);
    ok("reset");
    printf(",\"now\":0");
    close_line();
}

static void do_add(void)
{
    const char *id = text("id", NULL, NAME - 1), *role = text("role", NULL, 16);
    int x = (int)num("x", 0, -1e6, 1e6, true), y = (int)num("y", 0, -1e6, 1e6, true);
    if (failed) return;
    bool tower = !strcmp(role, "centinela");
    if (!tower && strcmp(role, "drone")) { error("bad_value", "role: centinela or drone"); return; }
    if (!name_ok(id)) { error("bad_value", "id: letters, digits and ._-"); return; }
    if (find(id) >= 0) { error("exists", "id: that node exists"); return; }
    unsigned layers = tower ? 3 : 1;
    const field_t *l = get("layers");
    if (l) {
        if (l->kind != 'a') { error("bad_value", "layers: a list"); return; }
        layers = (strstr(l->val, "\"bandada\"") ? 1u : 0) | (strstr(l->val, "\"troncal\"") ? 2u : 0);
        if (!layers) { error("bad_value", "layers: bandada, troncal or both"); return; }
    }
    bool relay = flag("relay", false);
    if (failed) return;
    int i = air_count();
    if (air_add(x, y, tower ? AIR_TOWER : AIR_DRONE, layers, relay) < 0) { error("full", "no more than %d nodes", AIR_NODES); return; }
    strcpy(names[i], id);
    ok("add");
    printf(",\"id\":\"%s\"", id);
    close_line();
}

static void do_move(void)
{
    const field_t *l = get("nodes");
    if (!l) {
        int i = node("id"), x = (int)num("x", 0, -1e6, 1e6, true), y = (int)num("y", 0, -1e6, 1e6, true);
        if (failed) return;
        air_move(i, x, y);
    } else {
        /* [["D1",10,20],...]: everything is checked before anything moves */
        static struct { int i, x, y; } todo[AIR_NODES * 2];
        int n = 0;
        char *p = l->kind == 'a' ? skip(l->val + 1) : NULL;
        while (p && *p == '[') {
            char id[NAME];
            double x, y;
            int used = 0;
            if (n == AIR_NODES * 2 || sscanf(p, "[ \"%31[A-Za-z0-9._-]\" , %lf , %lf ]%n", id, &x, &y, &used) != 3 || !used ||
                !(fabs(x) <= 1e6) || !(fabs(y) <= 1e6)) { p = NULL; break; }
            if ((todo[n].i = find(id)) < 0) { error("unknown_node", "nodes: no such node: %s", id); return; }
            todo[n].x = (int)x;
            todo[n++].y = (int)y;
            p = skip(p + used);
            if (*p == ',') { p = skip(p + 1); if (*p != '[') p = NULL; }
        }
        if (!p || *p != ']') { error("bad_value", "nodes: list of [id, x, y]"); return; }
        for (int k = 0; k < n; k++) air_move(todo[k].i, todo[k].x, todo[k].y);
    }
    ok("move");
    close_line();
}

static void do_power(void)
{
    int i = node("id");
    bool on = flag("on", true);
    if (!failed && !get("on")) error("bad_value", "on: true or false");
    if (failed) return;
    air_power(i, on);
    ok("power");
    close_line();
}

static void do_send(void)
{
    static uint8_t data[256];
    int from = node("from"), L = layer(), to = AIR_ALL, len = 0;
    const char *dst = text("to", NULL, NAME - 1), *hex = text("hex", "", 500), *tag = text("tag", "", AIR_TAG - 1);
    int type = (int)num("type", 0, 0, 65535, true);
    bool reliable = flag("reliable", false);
    if (failed) return;
    size_t h = strlen(hex);
    if (h % 2 || strspn(hex, "0123456789abcdefABCDEF") != h) { error("bad_value", "hex: pairs of hexadecimal digits"); return; }
    for (; *hex; hex += 2) { unsigned v; sscanf(hex, "%2x", &v); data[len++] = (uint8_t)v; }
    if (!air_on(from)) { error("off", "from: that node is off"); return; }
    if (!air_has(from, L)) { error("no_layer", "from: that node is not in %s", layer_name[L]); return; }
    if (!strcmp(dst, "tower") || !strcmp(dst, "torre")) {          /* the second one: its first name */
        if ((to = air_best_tower(from, L)) < 0) { error("no_route", "no route to any Centinela"); return; }
    } else if (strcmp(dst, "*")) {
        to = node("to");
        if (failed) return;
        if (to == from) { error("bad_value", "to: the sender itself"); return; }
        if (!air_has(to, L)) { error("no_layer", "to: that node is not in %s", layer_name[L]); return; }
    }
    if (reliable && to < 0) { error("bad_value", "reliable: not to everybody"); return; }
    int r = air_send(from, to, L, (uint16_t)type, data, len, reliable, tag);
    if (r == AIR_BUSY) { error("busy", "the queue of that node is full"); return; }
    if (r < 0) { error("refused", "ARIS error %d", -r); return; }
    ok("send");
    printf(",\"to\":\"%s\"", who(to));
    close_line();
}

static void do_stats(void)
{
    double ms = air_now() ? air_now() : 1;
    ok("stats");
    printf(",\"now\":%u,\"layers\":{", air_now());
    for (int l = 0; l < LAYERS; l++) {
        const air_layer_stats_t *s = air_layer_stats(l);
        printf("%s\"%s\":{\"channel_pct\":%.3f,\"tx\":%u,\"heard\":%u,\"collisions\":%u,\"range_m\":%d,\"duty_limit_pct\":%d}", l ? "," : "",
               layer_name[l], 100 * (double)s->busy_ms / ms, s->tx, s->heard, s->collisions, air_range_m(l), l == BANDADA ? 1 : 10);
    }
    printf("},\"nodes\":[");
    for (int i = 0; i < air_count(); i++) {
        printf("%s{\"id\":\"%s\",\"on\":%s", i ? "," : "", names[i], air_on(i) ? "true" : "false");
        for (int l = 0; l < LAYERS; l++)
            if (air_has(i, l)) printf(",\"%s\":{\"air_pct\":%.3f,\"hour_pct\":%.3f,\"tx\":%u}", layer_name[l], (double)air_airtime_us(i, l) / 10 / ms, air_hour_us(i, l) / 3600e6 * 100, air_tx(i, l));
        putchar('}');
    }
    putchar(']');
    close_line();
}

static void do_route(void)
{
    int from = node("from"), to = node("to"), L = layer(), metric;
    if (failed) return;
    int next = air_route(from, to, L, &metric);
    ok("route");
    if (next < 0) printf(",\"next\":null,\"metric\":null");
    else printf(",\"next\":\"%s\",\"metric\":%d", names[next], metric);
    close_line();
}

int main(void)
{
    static char line[LINE_MAX_], out[1 << 16];
    air_cfg_t c;
    setvbuf(stdout, out, _IOFBF, sizeof out);
    air_default(&c);
    air_reset(&c, &ops);
    while (fgets(line, sizeof line, stdin)) {
        failed = false;
        size_t n = strlen(line);
        if (n && line[n - 1] != '\n' && !feof(stdin)) {
            int ch;
            while ((ch = getchar()) != '\n' && ch != EOF) { }
            n_fields = 0;
            error("too_long", "line of more than %d bytes", LINE_MAX_ - 2);
            continue;
        }
        if (!*skip(line)) continue;
        if (!parse(line)) { n_fields = 0; error("bad_json", "one JSON object per line"); continue; }
        const char *cmd = text("cmd", NULL, 16);
        if (failed) continue;
        if (!strcmp(cmd, "reset")) do_reset();
        else if (!strcmp(cmd, "add")) do_add();
        else if (!strcmp(cmd, "move")) do_move();
        else if (!strcmp(cmd, "power")) do_power();
        else if (!strcmp(cmd, "send")) do_send();
        else if (!strcmp(cmd, "stats")) do_stats();
        else if (!strcmp(cmd, "route")) do_route();
        else if (!strcmp(cmd, "step")) {
            uint32_t ms = (uint32_t)num("ms", 0, 1, 60000, true);
            if (failed) continue;
            air_step(ms);
            ok("step");
            printf(",\"now\":%u", air_now());
            close_line();
        } else if (!strcmp(cmd, "trace")) {
            bool h = flag("hops", true), e = flag("hello", false);
            if (failed) continue;
            trace_hops = h;
            trace_hello = e;
            ok("trace");
            close_line();
        } else if (!strcmp(cmd, "quit")) {
            ok("quit");
            close_line();
            return 0;
        } else error("unknown_cmd", "cmd: not known");
    }
    return 0;
}
