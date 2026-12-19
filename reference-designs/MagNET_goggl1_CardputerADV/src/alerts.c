/*
 * alerts.c: see alerts.h.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"

#include "forth_core.h"
#include "console.h"
#include "net_words.h"
#include "wx.h"
#include "r8_parse.h"
#include "attn.h"
#include "alerts.h"

static const char *TAG = "alerts";

typedef struct { uint32_t c20, c10, office; const char *name; } area_t;
static const area_t AREAS[] = {
#include "generated/jma_areas.inc"
};
#define N_AREAS ((int)(sizeof AREAS / sizeof AREAS[0]))

typedef struct { char code[3]; uint8_t level; const char *name; } code_t;
static const code_t CODES[] = {
#include "generated/jma_codes.inc"
};
#define N_CODES ((int)(sizeof CODES / sizeof CODES[0]))

static alerts_t s_a;
static char s_etag[48];
static SemaphoreHandle_t s_lock;
extern void wx_bump_version(void);

#define LOCK()   xSemaphoreTake(s_lock, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(s_lock)

void alerts_get(alerts_t *o) { LOCK(); *o = s_a; UNLOCK(); }

static const code_t *find_code(const char *code)
{
    for (int i = 0; i < N_CODES; i++)
        if (!strcmp(CODES[i].code, code)) return &CODES[i];
    return NULL;
}
const char *alert_name_ja(const char *code) { const code_t *c = find_code(code); return c ? c->name : code; }
int alert_level(const char *code) { const code_t *c = find_code(code); return c ? c->level : 30; }

void alerts_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    /* only the "where" part is worth keeping across a reboot */
    alerts_t a;
    if (kv_get_blob("alr", &a, sizeof a) && a.muni) {
        a.n = 0; a.level = 0; a.valid = 0; a.sim = 0; a.checked_at = 0;
        s_a = a;
    }
    ESP_LOGI(TAG, "cache: %s", s_a.muni ? s_a.area_name : "not located");
}

/* ---- where ----------------------------------------------------------------------- */

/* Every class20 area whose code starts with the 5-digit municipality code. */
static int areas_for(uint32_t muni, const area_t **out, int cap)
{
    int n = 0;
    for (int i = 0; i < N_AREAS && n < cap; i++)
        if (AREAS[i].c20 / 100 == muni) out[n++] = &AREAS[i];
    return n;
}

bool alerts_locate(void)
{
    geo_t g; geo_get(&g);
    if (!g.valid) return false;
    LOCK();
    bool same = s_a.muni && labs((long)(s_a.lat4 - g.lat4)) <= 500 && labs((long)(s_a.lon4 - g.lon4)) <= 500;
    UNLOCK();
    if (same) return true;

    /* Rounded to 2 decimals (about 1 km) before it leaves the device, as for the forecast. */
    char url[128], body[160];
    int lat2 = (g.lat4 + 50) / 100, lon2 = (g.lon4 + 50) / 100;
    snprintf(url, sizeof url, "https://mreversegeocoder.gsi.go.jp/reverse-geocoder/LonLatToAddress?lat=%d.%02d&lon=%d.%02d",
             lat2 / 100, abs(lat2 % 100), lon2 / 100, abs(lon2 % 100));
    if (net_http_get(url, body, sizeof body) <= 0) { ESP_LOGE(TAG, "GSI lookup failed"); return false; }
    const char *m = strstr(body, "\"muniCd\":\"");
    if (!m) { ESP_LOGE(TAG, "GSI: no municipality here (%s)", body); return false; }   /* at sea, or abroad */
    uint32_t muni = (uint32_t)strtoul(m + 10, NULL, 10);

    /* Most municipalities are one class20 area (muniCd + "00"), 40 are split
     * into several, and the wards of a designated city share the city's area
     * (ward 40133 -> city 40130 -> 4013000). */
    const area_t *ar[ALERT_MAX_AREAS];
    int n = areas_for(muni, ar, ALERT_MAX_AREAS);
    if (!n) n = areas_for(muni / 10 * 10, ar, ALERT_MAX_AREAS);
    if (!n) { ESP_LOGE(TAG, "no warning area for municipality %05lu", (unsigned long)muni); return false; }

    alerts_t a = { 0 };
    a.muni = muni;
    a.n_c20 = (uint8_t)n;
    for (int i = 0; i < n; i++) a.c20[i] = ar[i]->c20;
    a.office = ar[0]->office;
    /* 八代市西部 and 八代市東部 share a name up to the split; one area keeps its own */
    strncpy(a.area_name, ar[0]->name, sizeof a.area_name - 1);
    a.lat4 = g.lat4; a.lon4 = g.lon4;
    LOCK(); s_a = a; s_etag[0] = 0; UNLOCK();
    kv_set_blob("alr", &a, sizeof a);
    wx_bump_version();
    ESP_LOGI(TAG, "municipality %05lu -> %d area(s), first %lu %s, office %06lu", (unsigned long)muni, n,
             (unsigned long)a.c20[0], a.area_name, (unsigned long)a.office);
    return true;
}

/* ---- what -------------------------------------------------------------------------- */

typedef struct { alert_kind_t k[ALERT_MAX_KINDS]; int n; } collect_t;

static void on_kind(uint32_t area, const char *code, const char *status, void *ctx)
{
    collect_t *c = (collect_t *)ctx;
    if (!r8_status_active(code, status)) return;
    for (int i = 0; i < c->n; i++)
        if (!strcmp(c->k[i].code, code)) return;            /* the same kind in two of our areas */
    if (c->n >= ALERT_MAX_KINDS) return;
    strncpy(c->k[c->n].code, code, 2);
    c->k[c->n].code[2] = 0;
    c->k[c->n].level = (uint8_t)alert_level(code);
    c->n++;
}

static void feed(const char *d, int n, void *ctx) { r8_feed((r8_t *)ctx, d, n); }

/* A warning (level 30 or more) that was not in force at the last look raises
 * an attention. The codes already announced are kept in NVS, so a reboot in
 * the middle of a storm does not announce them again (FSD §6.5). */
static void announce_new(const alerts_t *a, bool sim)
{
    char seen[40] = "", now[40] = "";
    if (!sim) kv_get_str("alr_ann", seen, sizeof seen);
    const alert_kind_t *top = NULL;
    for (int i = 0; i < a->n; i++) {
        if (a->kinds[i].level < 30) continue;
        if (strlen(now) < sizeof now - 4) { strcat(now, a->kinds[i].code); strcat(now, ","); }
        if (!strstr(seen, a->kinds[i].code) && (!top || a->kinds[i].level > top->level)) top = &a->kinds[i];
    }
    if (!sim && strcmp(seen, now) != 0) kv_set_str("alr_ann", now);
    if (!top) return;
    attn_t t = { 0 };
    int h, m;
    clock_local_hm(&h, &m);
    t.tier = top->level >= 50 ? ATTN_T0 : ATTN_T1;
    t.kind = ATTN_WEATHER;
    snprintf(t.title, sizeof t.title, "%s", alert_name_ja(top->code));
    snprintf(t.line1, sizeof t.line1, "%s", a->area_name);
    if (top->level >= 50) strcpy(t.line2, "直ちに命を守る行動を");       /* JMA's own phrase for 特別警報 */
    else snprintf(t.line2, sizeof t.line2, "%02d:%02d 確認", h, m);
    strcpy(t.source, sim ? "** 表示テスト **" : "出典: 気象庁");
    attn_raise(&t);
}

static void commit_kinds(const collect_t *c, bool sim)
{
    alerts_t a; alerts_get(&a);
    a.n = (uint8_t)c->n;
    a.level = 0;
    memcpy(a.kinds, c->k, sizeof a.kinds);
    for (int i = 0; i < a.n; i++)                           /* highest level first */
        for (int j = i + 1; j < a.n; j++)
            if (a.kinds[j].level > a.kinds[i].level) { alert_kind_t t = a.kinds[i]; a.kinds[i] = a.kinds[j]; a.kinds[j] = t; }
    if (a.n) a.level = a.kinds[0].level;
    a.valid = 1;
    a.sim = sim;
    a.checked_at = clock_unix();
    LOCK(); s_a = a; UNLOCK();
    wx_bump_version();
    announce_new(&a, sim);
}

bool alerts_fetch(void)
{
    alerts_t a; alerts_get(&a);
    if (!a.muni || a.sim) return a.sim;
    char url[96];
    snprintf(url, sizeof url, "https://www.jma.go.jp/bosai/warning/data/r8/%06lu.json", (unsigned long)a.office);
    static r8_t p;                                           /* scheduler task only */
    static collect_t c;
    memset(&c, 0, sizeof c);
    r8_begin(&p, a.c20, a.n_c20, on_kind, &c);
    int st = net_http_stream(url, s_etag, feed, &p);
    if (st == 304 && a.valid) {
        LOCK(); s_a.checked_at = clock_unix(); UNLOCK();
        return true;
    }
    /* A 200 that is not an r8 array, or that never mentions our areas, is a
     * failure, not "no alerts" (FSD §6.1). */
    if (st != 200 || !r8_ok(&p) || p.areas_seen == 0) {
        ESP_LOGE(TAG, "office %06lu: HTTP %d, array %d, areas seen %d", (unsigned long)a.office, st, r8_ok(&p), p.areas_seen);
        s_etag[0] = 0;
        return false;
    }
    commit_kinds(&c, false);
    ESP_LOGI(TAG, "%s: %d in force, level %d", a.area_name, c.n, c.n ? s_a.level : 0);
    return true;
}

/* ---- Forth -------------------------------------------------------------------------- */

static void w_alerts_dot(void)
{
    alerts_t a; alerts_get(&a);
    if (!a.muni) { con_printf("alerts: not located\n"); return; }
    con_printf("alerts: %s (municipality %05lu, office %06lu, %d area(s))%s\n", a.area_name, (unsigned long)a.muni,
               (unsigned long)a.office, a.n_c20, a.sim ? "  ** SIMULATED **" : "");
    if (!a.valid) { con_printf("  not read yet\n"); return; }
    if (!a.n) con_printf("  nothing in force\n");
    for (int i = 0; i < a.n; i++) con_printf("  %s %s (level %d)\n", a.kinds[i].code, alert_name_ja(a.kinds[i].code), a.kinds[i].level);
    con_printf("  checked %lu s ago\n", (unsigned long)(clock_unix() > a.checked_at ? clock_unix() - a.checked_at : 0));
}

/* alert-sim ( level -- ) show a made-up alert of that level (20 30 40 50) to
 * check the screens; 0 goes back to the real state at the next poll. */
static void w_alert_sim(void)
{
    int lv = (int)forth_pop();
    collect_t c = { 0 };
    const char *codes = lv >= 50 ? "33" : lv >= 40 ? "43" : lv >= 30 ? "03" : lv >= 20 ? "14" : "";
    if (codes[0]) { strcpy(c.k[0].code, codes); c.k[0].level = (uint8_t)alert_level(codes); c.n = 1; }
    if (lv >= 30) { strcpy(c.k[1].code, "14"); c.k[1].level = 20; c.n = 2; }
    commit_kinds(&c, lv > 0);
    if (lv <= 0) { LOCK(); s_a.valid = 0; s_etag[0] = 0; UNLOCK(); }
}

static void w_alerts_fetch(void) { forth_push(alerts_locate() && alerts_fetch() ? -1 : 0); }

void alerts_register_words(void)
{
    forth_register_word("alerts.", w_alerts_dot);
    forth_register_word("alert-sim", w_alert_sim);
    forth_register_word("alerts-fetch", w_alerts_fetch);
}
