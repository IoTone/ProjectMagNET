/*
 * r8_parse.c: see r8_parse.h.
 *
 * What it looks for:
 *     {"areaCode":"4020200","kinds":[{"code":"15","status":"発表","properties":[...]}, ...]}
 * A kind may carry nested "properties" and "additions" that contain their own
 * "code" keys, so only keys directly inside the kind object count.
 */
#include <stdlib.h>
#include <string.h>
#include "r8_parse.h"

enum { S_SCAN, S_AREA, S_WAIT_KINDS, S_KINDS };
static const char PAT[] = "\"areaCode\":\"";

void r8_begin(r8_t *p, const uint32_t *watch, int n_watch, r8_kind_fn fn, void *ctx)
{
    memset(p, 0, sizeof *p);
    if (n_watch > R8_MAX_WATCH) n_watch = R8_MAX_WATCH;
    memcpy(p->watch, watch, sizeof(uint32_t) * n_watch);
    p->n_watch = n_watch;
    p->fn = fn;
    p->ctx = ctx;
}

bool r8_ok(const r8_t *p) { return p->started && p->is_array; }

bool r8_status_active(const char *code, const char *status)
{
    if (!code[0]) return false;                                   /* 発表警報・注意報はなし */
    return strcmp(status, "解除") != 0;                           /* 発表, 継続, 警報から注意報, ... */
}

static void kind_done(r8_t *p)
{
    p->fn(p->area, p->code, p->status, p->ctx);
    p->code[0] = p->status[0] = p->key[0] = 0;
    p->want_value = false;
}

/* One character of the kinds array of a watched area. */
static void kinds_char(r8_t *p, char c)
{
    if (p->in_str) {
        if (p->esc) { p->esc = false; if (p->slen < (int)sizeof p->str - 1) p->str[p->slen++] = c; return; }
        if (c == '\\') { p->esc = true; return; }
        if (c != '"') { if (p->slen < (int)sizeof p->str - 1) p->str[p->slen++] = c; return; }
        p->in_str = false;
        p->str[p->slen] = 0;
        if (p->depth != 2) return;                /* only the kind object's own members */
        if (!p->want_value) {
            strncpy(p->key, p->str, sizeof p->key - 1);
            p->key[sizeof p->key - 1] = 0;
        } else {
            if (!strcmp(p->key, "code")) { strncpy(p->code, p->str, sizeof p->code - 1); p->code[sizeof p->code - 1] = 0; }
            else if (!strcmp(p->key, "status")) { strncpy(p->status, p->str, sizeof p->status - 1); p->status[sizeof p->status - 1] = 0; }
            p->want_value = false;
        }
        return;
    }
    switch (c) {
    case '"': p->in_str = true; p->esc = false; p->slen = 0; break;
    case ':': if (p->depth == 2) p->want_value = true; break;
    case ',': if (p->depth == 2) p->want_value = false; break;
    case '{': case '[': p->depth++; break;
    case '}':
        p->depth--;
        if (p->depth == 1) kind_done(p);
        break;
    case ']':
        p->depth--;
        if (p->depth == 0) p->st = S_SCAN;        /* end of this area's kinds */
        break;
    default: break;
    }
}

void r8_feed(r8_t *p, const char *data, int len)
{
    for (int i = 0; i < len; i++) {
        char c = data[i];
        if (!p->started) {
            if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
            p->started = true;
            p->is_array = c == '[';
        }
        switch (p->st) {
        case S_SCAN:
            if (c == PAT[p->mpos]) {
                if (PAT[++p->mpos] == 0) { p->mpos = 0; p->st = S_AREA; p->slen = 0; }
            } else {
                p->mpos = c == PAT[0] ? 1 : 0;
            }
            break;
        case S_AREA:
            if (c != '"') { if (p->slen < 9) p->str[p->slen++] = c; break; }
            p->str[p->slen] = 0;
            p->area = (uint32_t)strtoul(p->str, NULL, 10);
            p->st = S_SCAN;
            for (int w = 0; w < p->n_watch; w++)
                if (p->watch[w] == p->area) { p->st = S_WAIT_KINDS; p->areas_seen++; break; }
            break;
        case S_WAIT_KINDS:                         /* ,"kinds":[ */
            if (c == '[') {
                p->st = S_KINDS; p->depth = 1; p->in_str = false; p->want_value = false;
                p->code[0] = p->status[0] = p->key[0] = 0;
            } else if (c == '}') {
                p->st = S_SCAN;                    /* an area with no kinds member */
            }
            break;
        case S_KINDS:
            kinds_char(p, c);
            break;
        }
    }
}
