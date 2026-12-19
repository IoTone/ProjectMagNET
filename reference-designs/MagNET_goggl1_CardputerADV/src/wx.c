/*
 * wx.c: location, forecast and the AMeDAS observation. See wx.h.
 *
 * Licensed under the Apache License, Version 2.0 (geo and forecast parts
 * ported from goggl1's wx_words.c).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "cJSON.h"

#include "forth_core.h"
#include "console.h"
#include "net_words.h"
#include "wx.h"

static const char *TAG = "wx";

static wx_t  s_wx;
static geo_t s_geo;
static obs_t s_obs;
static volatile uint32_t s_version;
static SemaphoreHandle_t s_lock;

#define HTTP_BUF 4096
#define LOCK()   xSemaphoreTake(s_lock, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(s_lock)

void geo_get(geo_t *o) { LOCK(); *o = s_geo; UNLOCK(); }
void wx_get(wx_t *o)   { LOCK(); *o = s_wx;  UNLOCK(); }
void obs_get(obs_t *o) { LOCK(); *o = s_obs; UNLOCK(); }
uint32_t wx_version(void) { return s_version; }
void wx_bump_version(void) { s_version++; }      /* for alerts.c: the face redraws */

void wx_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    if (!kv_get_blob("geo", &s_geo, sizeof s_geo)) memset(&s_geo, 0, sizeof s_geo);
    if (!kv_get_blob("wx", &s_wx, sizeof s_wx))    memset(&s_wx, 0, sizeof s_wx);
    if (!kv_get_blob("obs", &s_obs, sizeof s_obs)) memset(&s_obs, 0, sizeof s_obs);
    ESP_LOGI(TAG, "cache: geo %s (%s), forecast %s, station %s",
             s_geo.valid ? s_geo.city : "none", s_geo.manual ? "manual" : "ip",
             s_wx.valid ? "present" : "none", s_obs.station ? s_obs.name : "none");
}

/* ---- location ---------------------------------------------------------------- */

static bool geo_from_ipinfo(const char *body, geo_t *g)
{
    cJSON *j = cJSON_Parse(body);
    if (!j) return false;
    bool ok = false;
    cJSON *loc = cJSON_GetObjectItem(j, "loc");
    cJSON *city = cJSON_GetObjectItem(j, "city");
    cJSON *cc = cJSON_GetObjectItem(j, "country");
    double la = 0, lo = 0;
    if (cJSON_IsString(loc) && sscanf(loc->valuestring, "%lf,%lf", &la, &lo) == 2) {
        g->lat4 = (int32_t)lround(la * 10000);
        g->lon4 = (int32_t)lround(lo * 10000);
        strncpy(g->city, cJSON_IsString(city) ? city->valuestring : "?", sizeof g->city - 1);
        strncpy(g->country, cJSON_IsString(cc) ? cc->valuestring : "", sizeof g->country - 1);
        ok = true;
    }
    cJSON_Delete(j);
    return ok;
}

static bool geo_from_ipapi(const char *body, geo_t *g)
{
    cJSON *j = cJSON_Parse(body);
    if (!j) return false;
    bool ok = false;
    cJSON *la = cJSON_GetObjectItem(j, "lat");
    cJSON *lo = cJSON_GetObjectItem(j, "lon");
    cJSON *city = cJSON_GetObjectItem(j, "city");
    cJSON *cc = cJSON_GetObjectItem(j, "countryCode");
    if (cJSON_IsNumber(la) && cJSON_IsNumber(lo)) {
        g->lat4 = (int32_t)lround(la->valuedouble * 10000);
        g->lon4 = (int32_t)lround(lo->valuedouble * 10000);
        strncpy(g->city, cJSON_IsString(city) ? city->valuestring : "?", sizeof g->city - 1);
        strncpy(g->country, cJSON_IsString(cc) ? cc->valuestring : "", sizeof g->country - 1);
        ok = true;
    }
    cJSON_Delete(j);
    return ok;
}

static void geo_commit(const geo_t *g)
{
    LOCK();
    bool moved = !s_geo.valid || labs((long)(s_geo.lat4 - g->lat4)) > 500 || labs((long)(s_geo.lon4 - g->lon4)) > 500;
    s_geo = *g;
    if (moved) { memset(&s_obs, 0, sizeof s_obs); s_wx.valid = 0; }   /* a new place: old readings do not apply */
    UNLOCK();
    kv_set_blob("geo", g, sizeof *g);
    s_version++;
}

bool geo_fetch(void)
{
    if (s_geo.manual) return true;
    char *buf = malloc(HTTP_BUF);
    if (!buf) return false;
    geo_t g = { 0 };
    bool ok = false;
    if (net_http_get("https://ipinfo.io/json", buf, HTTP_BUF) > 0 && geo_from_ipinfo(buf, &g)) {
        ok = true;
        ESP_LOGI(TAG, "geo via ipinfo.io");
    } else if (net_http_get("http://ip-api.com/json/?fields=status,countryCode,city,lat,lon", buf, HTTP_BUF) > 0
               && geo_from_ipapi(buf, &g)) {
        ok = true;
        ESP_LOGI(TAG, "geo via ip-api.com (fallback, plaintext)");
    }
    free(buf);
    if (ok) {
        g.valid = 1;
        geo_commit(&g);
        ESP_LOGI(TAG, "geo: %s %s %ld,%ld", g.city, g.country, (long)g.lat4, (long)g.lon4);
    } else {
        ESP_LOGE(TAG, "geo: both lookups failed");
    }
    return ok;
}

/* ---- forecast (Open-Meteo) --------------------------------------------------- */

static int num_at(cJSON *arr, int i, double scale)
{
    cJSON *v = arr ? cJSON_GetArrayItem(arr, i) : NULL;
    if (!cJSON_IsNumber(v)) return 0;
    return (int)lround(v->valuedouble * scale);
}

static bool wx_parse(const char *json, wx_t *w)
{
    cJSON *j = cJSON_Parse(json);
    if (!j) { ESP_LOGE(TAG, "json parse failed"); return false; }
    cJSON *hourly = cJSON_GetObjectItem(j, "hourly");
    cJSON *daily = cJSON_GetObjectItem(j, "daily");
    cJSON *t  = hourly ? cJSON_GetObjectItem(hourly, "time") : NULL;
    cJSON *te = hourly ? cJSON_GetObjectItem(hourly, "temperature_2m") : NULL;
    if (!t || cJSON_GetArraySize(t) < WX_HOURS || !te) { cJSON_Delete(j); return false; }
    cJSON *po = cJSON_GetObjectItem(hourly, "precipitation_probability");
    cJSON *pr = cJSON_GetObjectItem(hourly, "precipitation");
    cJSON *co = cJSON_GetObjectItem(hourly, "weather_code");
    cJSON *dy = cJSON_GetObjectItem(hourly, "is_day");
    memset(w, 0, sizeof *w);
    for (int i = 0; i < WX_HOURS; i++) {
        wx_hour_t *h = &w->h[i];
        h->temp10   = (int16_t)num_at(te, i, 10);
        h->pop      = (uint8_t)num_at(po, i, 1);
        h->precip10 = (uint16_t)num_at(pr, i, 10);
        h->code     = (uint8_t)num_at(co, i, 1);
        h->is_day   = (uint8_t)num_at(dy, i, 1);
    }
    cJSON *t0 = cJSON_GetArrayItem(t, 0);            /* "2026-12-19T14:00" -> 14 */
    if (cJSON_IsString(t0) && strlen(t0->valuestring) >= 13) w->hour0 = (uint8_t)atoi(t0->valuestring + 11);
    w->tmax10 = (int16_t)num_at(daily ? cJSON_GetObjectItem(daily, "temperature_2m_max") : NULL, 0, 10);
    w->tmin10 = (int16_t)num_at(daily ? cJSON_GetObjectItem(daily, "temperature_2m_min") : NULL, 0, 10);
    w->fetched_at = clock_synced() ? clock_unix() : 0;
    w->valid = 1;
    cJSON_Delete(j);
    return true;
}

bool wx_fetch(void)
{
    geo_t g; geo_get(&g);
    if (!g.valid) return false;
    char *buf = malloc(HTTP_BUF);
    if (!buf) return false;
    /* Coordinates rounded to 2 decimals (~1 km) before they leave the device. */
    int lat2 = (int)lround(g.lat4 / 100.0), lon2 = (int)lround(g.lon4 / 100.0);
    char la[16], lo[16], url[360];
    snprintf(la, sizeof la, "%s%d.%02d", lat2 < 0 ? "-" : "", abs(lat2) / 100, abs(lat2) % 100);
    snprintf(lo, sizeof lo, "%s%d.%02d", lon2 < 0 ? "-" : "", abs(lon2) / 100, abs(lon2) % 100);
    snprintf(url, sizeof url,
        "https://api.open-meteo.com/v1/forecast?latitude=%s&longitude=%s"
        "&hourly=temperature_2m,precipitation_probability,precipitation,weather_code,is_day"
        "&daily=temperature_2m_max,temperature_2m_min&forecast_hours=%d&forecast_days=1"
        "&timezone=Asia%%2FTokyo", la, lo, WX_HOURS);
    wx_t w;
    int n = net_http_get(url, buf, HTTP_BUF);
    bool ok = n > 0 && wx_parse(buf, &w);
    free(buf);
    if (ok) {
        LOCK(); s_wx = w; UNLOCK();
        kv_set_blob("wx", &w, sizeof w);
        s_version++;
        ESP_LOGI(TAG, "forecast ok: hour0=%u t0=%d.%d pop0=%u max %d min %d", w.hour0,
                 w.h[0].temp10 / 10, abs(w.h[0].temp10 % 10), w.h[0].pop, w.tmax10, w.tmin10);
    } else {
        ESP_LOGE(TAG, "forecast fetch failed (%d bytes)", n);
    }
    return ok;
}

/* ---- observation (JMA AMeDAS) ------------------------------------------------ */

typedef struct { uint32_t id; int32_t lat4, lon4; uint8_t flags; char name[22]; } station_t;
static const station_t STATIONS[] = {
#include "generated/jma_amedas.inc"
};
#define N_STATIONS (sizeof STATIONS / sizeof STATIONS[0])

static const station_t *nearest_station(int32_t lat4, int32_t lon4, float *km)
{
    const station_t *best = NULL;
    float bd = 1e30f, c = cosf((float)lat4 / 10000.0f * (float)M_PI / 180.0f);
    for (size_t i = 0; i < N_STATIONS; i++) {
        float dy = (float)(STATIONS[i].lat4 - lat4), dx = (float)(STATIONS[i].lon4 - lon4) * c;
        float d = dx * dx + dy * dy;
        if (d < bd) { bd = d; best = &STATIONS[i]; }
    }
    if (km) *km = sqrtf(bd) / 10000.0f * 111.2f;
    return best;
}

/* The point file holds every 10-minute record of a 3-hour block, newest last
 * (up to about 12 KB). Only the tail is kept. */
#define TAIL 2048
typedef struct { char *buf; int len; } tail_t;
static void tail_sink(const char *d, int n, void *ctx)
{
    tail_t *t = (tail_t *)ctx;
    if (n >= TAIL) { memcpy(t->buf, d + n - TAIL, TAIL); t->len = TAIL; return; }
    if (t->len + n > TAIL) {
        int drop = t->len + n - TAIL;
        memmove(t->buf, t->buf + drop, t->len - drop);
        t->len -= drop;
    }
    memcpy(t->buf + t->len, d, n);
    t->len += n;
}

/* "key":[12.6,0] -> 126 (x10). False when missing, null, or flagged unusable. */
static bool field10(const char *rec, const char *key, int *out)
{
    char pat[32];
    snprintf(pat, sizeof pat, "\"%s\":[", key);
    const char *p = strstr(rec, pat);
    if (!p) return false;
    p += strlen(pat);
    if (*p == 'n') return false;                      /* null */
    char *end;
    double v = strtod(p, &end);
    if (end == p) return false;
    *out = (int)lround(v * 10);
    return true;
}

/* Days from 1970-01-01 (civil calendar, Howard Hinnant's algorithm). */
static int32_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    int yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

bool obs_fetch(void)
{
    geo_t g; geo_get(&g);
    if (!g.valid) return false;
    obs_t o; obs_get(&o);
    if (!o.station) {
        float km = 0;
        const station_t *s = nearest_station(g.lat4, g.lon4, &km);
        if (!s) return false;
        memset(&o, 0, sizeof o);
        o.station = s->id;
        strncpy(o.name, s->name, sizeof o.name - 1);
        o.dist_km10 = (uint16_t)(km * 10);
        ESP_LOGI(TAG, "station %lu %s, %.1f km", (unsigned long)s->id, s->name, km);
    }

    /* "2026-12-19T14:50:00+09:00" */
    char lt[40];
    int y, mo, d, h, mi;
    if (net_http_get("https://www.jma.go.jp/bosai/amedas/data/latest_time.txt", lt, sizeof lt) < 16
        || sscanf(lt, "%d-%d-%dT%d:%d", &y, &mo, &d, &h, &mi) != 5) {
        ESP_LOGE(TAG, "amedas: latest_time failed");
        return o.valid;
    }
    uint32_t t_obs = (uint32_t)(days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 - 9 * 3600);
    if (o.valid && t_obs == o.obs_unix) return true;   /* nothing newer yet */

    char url[112], key[24];
    snprintf(url, sizeof url, "https://www.jma.go.jp/bosai/amedas/data/point/%05lu/%04d%02d%02d_%02d.json",
             (unsigned long)o.station, y, mo, d, h / 3 * 3);
    snprintf(key, sizeof key, "\"%04d%02d%02d%02d%02d00\":{", y, mo, d, h, mi);
    tail_t tail = { malloc(TAIL + 1), 0 };
    if (!tail.buf) return o.valid;
    int st = net_http_stream(url, NULL, tail_sink, &tail);
    tail.buf[tail.len] = 0;
    const char *rec = st == 200 ? strstr(tail.buf, key) : NULL;
    int v;
    if (rec && field10(rec, "temp", &v)) {
        o.temp10 = (int16_t)v;
        o.humidity = field10(rec, "humidity", &v) ? (int16_t)(v / 10) : -1;
        o.wind10 = field10(rec, "wind", &v) ? (int16_t)v : -1;
        o.wdir = field10(rec, "windDirection", &v) ? (int8_t)(v / 10) : -1;
        o.precip1h10 = field10(rec, "precipitation1h", &v) ? (uint16_t)v : 0;
        o.obs_unix = t_obs;
        o.valid = 1;
        LOCK(); s_obs = o; UNLOCK();
        kv_set_blob("obs", &o, sizeof o);
        s_version++;
        ESP_LOGI(TAG, "amedas %s %02d:%02d: %d.%d C, hum %d, wind %d dir %d", o.name, h, mi,
                 o.temp10 / 10, abs(o.temp10 % 10), o.humidity, o.wind10, o.wdir);
    } else {
        ESP_LOGE(TAG, "amedas: HTTP %d, record %s", st, rec ? "has no temp" : "not found");
        LOCK(); if (!s_obs.station) s_obs = o; UNLOCK();     /* keep the station choice */
    }
    free(tail.buf);
    return o.valid;
}

/* ---- words for people ---------------------------------------------------------- */

const char *wx_word_ja(int code)
{
    if (code == 0) return "快晴";
    if (code == 1) return "晴れ";
    if (code == 2) return "晴時々曇";
    if (code == 3) return "曇り";
    if (code == 45 || code == 48) return "霧";
    if (code >= 51 && code <= 57) return "霧雨";
    if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return "雨";
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return "雪";
    if (code >= 95) return "雷雨";
    return "曇り";
}

bool wx_is_precip(int code) { return code >= 51 && code != 45 && code != 48; }

const char *wind_dir_ja(int d)
{
    static const char *const N[17] = { "静穏", "北北東", "北東", "東北東", "東", "東南東", "南東", "南南東", "南",
                                       "南南西", "南西", "西南西", "西", "西北西", "北西", "北北西", "北" };
    return d >= 0 && d <= 16 ? N[d] : "";
}

/* ---- Forth ----------------------------------------------------------------------- */

#define POP() ((int)forth_pop())

static void w_geo_ok(void)    { forth_push(s_geo.valid ? -1 : 0); }
static void w_geo_lat(void)   { forth_push(s_geo.lat4); }
static void w_geo_lon(void)   { forth_push(s_geo.lon4); }
static void w_geo_fetch(void) { forth_push(geo_fetch() ? -1 : 0); }
static void w_geo_store(void)                 /* ( lat4 lon4 -- ) */
{
    geo_t g = { 0 };
    g.lon4 = POP(); g.lat4 = POP();
    g.valid = 1; g.manual = 1;
    strcpy(g.city, "manual");
    strcpy(g.country, "JP");
    geo_commit(&g);
}
static void w_geo_auto(void)  { LOCK(); s_geo.manual = 0; UNLOCK(); forth_push(geo_fetch() ? -1 : 0); }
static void w_wx_fetch(void)  { forth_push(wx_fetch() ? -1 : 0); }
static void w_obs_fetch(void) { forth_push(obs_fetch() ? -1 : 0); }

static void w_wx_dot(void)                    /* wx. ( -- ) everything held, for the bench */
{
    geo_t g; wx_t w; obs_t o;
    geo_get(&g); wx_get(&w); obs_get(&o);
    if (g.valid) con_printf("geo  %s %s %ld %ld (%s)\n", g.city, g.country, (long)g.lat4, (long)g.lon4, g.manual ? "manual" : "ip");
    else con_printf("geo  none\n");
    if (o.station) {
        con_printf("obs  %s (%lu, %u.%u km)", o.name, (unsigned long)o.station, o.dist_km10 / 10, o.dist_km10 % 10);
        if (o.valid) con_printf(" %d.%d C hum %d%% wind %s %d.%d m/s, %lu s old\n", o.temp10 / 10, abs(o.temp10 % 10), o.humidity,
                                wind_dir_ja(o.wdir), o.wind10 / 10, abs(o.wind10 % 10),
                                (unsigned long)(clock_unix() > o.obs_unix ? clock_unix() - o.obs_unix : 0));
        else con_printf(" no reading yet\n");
    } else con_printf("obs  none\n");
    if (w.valid) {
        con_printf("wx   max %d.%d min %d.%d\n", w.tmax10 / 10, abs(w.tmax10 % 10), w.tmin10 / 10, abs(w.tmin10 % 10));
        for (int i = 0; i < WX_HOURS; i++)
            con_printf("  %02d:00 %3d.%d C pop %3u%% %s\n", (w.hour0 + i) % 24, w.h[i].temp10 / 10, abs(w.h[i].temp10 % 10),
                       w.h[i].pop, wx_word_ja(w.h[i].code));
    } else con_printf("wx   none\n");
}

void wx_register_words(void)
{
    static const struct { const char *n; forth_word_fn f; } w[] = {
        { "geo-ok?", w_geo_ok }, { "geo-lat", w_geo_lat }, { "geo-lon", w_geo_lon },
        { "geo!", w_geo_store }, { "geo-fetch", w_geo_fetch }, { "geo-auto", w_geo_auto },
        { "wx-fetch", w_wx_fetch }, { "obs-fetch", w_obs_fetch }, { "wx.", w_wx_dot },
    };
    for (size_t i = 0; i < sizeof w / sizeof w[0]; i++) forth_register_word(w[i].n, w[i].f);
}
