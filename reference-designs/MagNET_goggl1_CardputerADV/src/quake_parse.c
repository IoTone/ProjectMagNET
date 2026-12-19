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

/* ---- tsunami ------------------------------------------------------------------------- */

/* Forecast areas whose names do not begin with a prefecture's name.
 * Written from JMA's list of tsunami forecast areas; to be checked against
 * the published table before release (FSD §13). */
static const struct { const char *area; const char *prefs; } TSU_AREA[] = {
    { "オホーツク海沿岸", "北海道" },
    { "陸奥湾", "青森県" },
    { "東京湾内湾", "千葉県 東京都 神奈川県" },
    { "伊豆諸島", "東京都" },
    { "小笠原諸島", "東京都" },
    { "相模湾・三浦半島", "神奈川県" },
    { "佐渡", "新潟県" },
    { "伊勢・三河湾", "愛知県 三重県" },
    { "淡路島南部", "兵庫県" },
    { "隠岐", "島根県" },
    { "壱岐・対馬", "長崎県" },
    { "有明・八代海", "福岡県 佐賀県 長崎県 熊本県 鹿児島県" },
    { "種子島・屋久島地方", "鹿児島県" },
    { "奄美群島・トカラ列島", "鹿児島県" },
    { "沖縄本島地方", "沖縄県" },
    { "大東島地方", "沖縄県" },
    { "宮古島・八重山地方", "沖縄県" },
};

bool tsunami_area_in_pref(const char *area, const char *pref)
{
    if (!pref[0]) return false;
    if (strncmp(area, pref, strlen(pref)) == 0) return true;
    for (unsigned i = 0; i < sizeof TSU_AREA / sizeof TSU_AREA[0]; i++)
        if (!strcmp(area, TSU_AREA[i].area)) return strstr(TSU_AREA[i].prefs, pref) != NULL;
    return false;
}

void tsunami_begin(tsunami_parser_t *p, const char *pref)
{
    memset(p, 0, sizeof *p);
    strncpy(p->pref, pref, sizeof p->pref - 1);
}

static void tsu_value(tsunami_parser_t *p, const char *v)
{
    tsunami_t *o = &p->out;
    if (!strcmp(p->key, "cancelled")) o->cancelled = !strcmp(v, "true");
    else if (!strcmp(p->key, "grade")) { strncpy(p->cur_grade, v, sizeof p->cur_grade - 1); p->cur_h[0] = 0; }
    else if (!strcmp(p->key, "description")) strncpy(p->cur_h, v, sizeof p->cur_h - 1);
    else if (!strcmp(p->key, "time")) { if (!o->time[0]) { strncpy(o->time, v, sizeof o->time - 1); } }
    else if (!strcmp(p->key, "name")) {                       /* the last field of an area */
        o->n_areas++;
        int g = !strcmp(p->cur_grade, "MajorWarning") ? TSU_MAJOR : !strcmp(p->cur_grade, "Warning") ? TSU_WARNING
              : !strcmp(p->cur_grade, "Watch") ? TSU_WATCH : TSU_NONE;
        if (g > o->grade && tsunami_area_in_pref(v, p->pref)) {
            o->grade = g;
            memset(o->area, 0, sizeof o->area);
            memset(o->height, 0, sizeof o->height);
            strncpy(o->area, v, sizeof o->area - 1);
            strncpy(o->height, p->cur_h, sizeof o->height - 1);
        }
        p->cur_grade[0] = 0;
    }
}

void tsunami_feed(tsunami_parser_t *p, const char *data, int len)
{
    for (int i = 0; i < len; i++) {
        char c = data[i];
        if (!p->started) {
            if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
            p->started = true;
            p->is_array = c == '[';
        }
        if (p->done) return;
        if (p->in_str) {
            if (p->esc) p->esc = false;
            else if (c == '\\') p->esc = true;
            else if (c == '"') { p->in_str = false; p->tok[p->tlen] = 0; p->after_str = true; continue; }
            if (p->tlen < (int)sizeof p->tok - 1) p->tok[p->tlen++] = c;
            continue;
        }
        if (p->after_str) {                                   /* a string just ended: a key, or the value of one */
            if (c == ' ') continue;
            p->after_str = false;
            if (c == ':') { memset(p->key, 0, sizeof p->key); strncpy(p->key, p->tok, sizeof p->key - 1); p->have_key = true; p->llen = 0; continue; }
            if (p->have_key) { tsu_value(p, p->tok); p->have_key = false; }
        }
        if (c == '"') { p->in_str = true; p->tlen = 0; continue; }
        if (c == '{' || c == '[') { p->depth++; p->have_key = false; continue; }
        if (c == ',' || c == '}' || c == ']') {
            if (p->have_key && p->llen) { p->lit[p->llen] = 0; tsu_value(p, p->lit); }
            p->have_key = false; p->llen = 0;
            if (c != ',' && --p->depth == 1) p->done = true;  /* the first report has closed */
            continue;
        }
        if (p->have_key && c != ' ' && p->llen < (int)sizeof p->lit - 1) p->lit[p->llen++] = c;   /* true, false, a number */
    }
}

bool tsunami_end(tsunami_parser_t *p, tsunami_t *out)
{
    *out = p->out;
    out->valid = p->started && p->is_array;
    return out->valid;
}
