/* quake_parse.c: see quake_parse.h. */
#include <stdlib.h>
#include <string.h>
#include "quake_parse.h"

enum { Q_SCAN, Q_PREF, Q_AFTER_PREF, Q_SCALE };
static const char PAT[] = "\"pref\":\"";
static const char PAT2[] = ",\"scale\":";

void quake_begin(quake_parser_t *p, const char *pref)
{
    memset(p, 0, sizeof *p);
    strncpy(p->pref, pref, sizeof p->pref - 1);
}

void quake_feed(quake_parser_t *p, const char *data, int len)
{
    for (int i = 0; i < len; i++) {
        char c = data[i];
        if (!p->started) {
            if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
            p->started = true;
            p->is_array = c == '[';
        }
        if (p->done) return;
        if (p->hlen < (int)sizeof p->head - 1) p->head[p->hlen++] = c;

        /* depth of the first report: stop when it closes */
        if (p->in_str) {
            if (p->esc) p->esc = false;
            else if (c == '\\') p->esc = true;
            else if (c == '"') p->in_str = false;
        } else if (c == '"') {
            p->in_str = true;
        } else if (c == '{' || c == '[') {
            p->depth++;
        } else if (c == '}' || c == ']') {
            if (--p->depth == 1) { p->done = true; return; }     /* back inside the outer array */
        }

        switch (p->st) {
        case Q_SCAN:
            if (c == PAT[p->mpos]) {
                if (PAT[++p->mpos] == 0) { p->mpos = 0; p->st = Q_PREF; p->tlen = 0; }
            } else {
                p->mpos = c == PAT[0] ? 1 : 0;
            }
            break;
        case Q_PREF:
            if (c != '"') { if (p->tlen < (int)sizeof p->tok - 1) p->tok[p->tlen++] = c; break; }
            p->tok[p->tlen] = 0;
            p->st = strcmp(p->tok, p->pref) == 0 ? Q_AFTER_PREF : Q_SCAN;
            p->mpos = 0;
            break;
        case Q_AFTER_PREF:                              /* ,"scale": */
            if (c == PAT2[p->mpos]) {
                if (PAT2[++p->mpos] == 0) { p->mpos = 0; p->st = Q_SCALE; p->tlen = 0; }
            } else {
                p->mpos = 0; p->st = Q_SCAN;
            }
            break;
        case Q_SCALE:
            if ((c >= '0' && c <= '9') || c == '-') { if (p->tlen < 6) p->tok[p->tlen++] = c; break; }
            p->tok[p->tlen] = 0;
            { int s = atoi(p->tok); if (s > p->best) p->best = s; }
            p->st = Q_SCAN;
            break;
        }
    }
}

static const char *after(const char *hay, const char *key)
{
    const char *p = strstr(hay, key);
    return p ? p + strlen(key) : NULL;
}

bool quake_end(quake_parser_t *p, quake_t *q)
{
    memset(q, 0, sizeof *q);
    p->head[p->hlen] = 0;
    if (!p->started || !p->is_array) return false;
    const char *eq = strstr(p->head, "\"earthquake\":{");
    if (!eq || !strstr(p->head, "\"code\":551")) return false;
    const char *v;
    q->mag10 = -1;
    q->max_scale = -1;
    if ((v = after(eq, "\"magnitude\":")) != NULL) { double m = strtod(v, NULL); if (m > 0) q->mag10 = (int16_t)(m * 10 + 0.5); }
    if ((v = after(eq, "\"name\":\"")) != NULL) {
        size_t n = strcspn(v, "\"");
        if (n > sizeof q->name - 1) n = sizeof q->name - 1;
        memcpy(q->name, v, n);
    }
    if ((v = after(eq, "\"maxScale\":")) != NULL) q->max_scale = (int8_t)atoi(v);
    if ((v = after(eq, "\"time\":\"")) != NULL) {
        size_t n = strcspn(v, "\"");
        if (n > sizeof q->time - 1) n = sizeof q->time - 1;
        memcpy(q->time, v, n);
    }
    if ((v = after(eq, "\"domesticTsunami\":\"")) != NULL) q->tsunami = strncmp(v, "None", 4) != 0 && strncmp(v, "Unknown", 7) != 0 && strncmp(v, "Checking", 8) != 0;
    q->pref_scale = (int8_t)p->best;
    q->valid = q->time[0] != 0;
    return q->valid;
}

const char *shindo_ja(int s)
{
    switch (s) {
    case 10: return "1"; case 20: return "2"; case 30: return "3"; case 40: return "4";
    case 45: return "5弱"; case 46: return "5弱以上"; case 50: return "5強"; case 55: return "6弱"; case 60: return "6強"; case 70: return "7";
    default: return "";
    }
}
