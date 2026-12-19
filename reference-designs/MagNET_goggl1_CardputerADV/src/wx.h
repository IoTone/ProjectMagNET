/*
 * wx.h: where we are and what the weather is.
 *
 *   geo   rough location from the IP address (ipinfo.io, then ip-api.com), as
 *         in goggl1 and Diana; `geo!` sets it by hand and stops the lookup
 *   obs   the latest reading of the nearest JMA AMeDAS station (観)
 *   wx    Open-Meteo: 12 hourly slots from the current hour, today's max/min (予)
 *
 * geo and wx are ported from goggl1's wx_words.c. All fetches block and are
 * called from the scheduler task only (one TLS session at a time).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WX_HOURS 12

typedef struct {
    int16_t  temp10;
    uint8_t  pop;          /* % */
    uint16_t precip10;     /* mm x10 */
    uint8_t  code;         /* WMO weather code */
    uint8_t  is_day;
} wx_hour_t;

typedef struct {
    wx_hour_t h[WX_HOURS];
    int16_t   tmax10, tmin10;
    uint32_t  fetched_at;
    uint8_t   hour0;       /* local hour of h[0] */
    uint8_t   valid;
} wx_t;

typedef struct {
    int32_t lat4, lon4;    /* degrees x 10000 */
    char    city[24];
    char    country[3];
    uint8_t valid;
    uint8_t manual;        /* set by geo!: never overwritten by a lookup */
} geo_t;

typedef struct {
    uint32_t station;      /* AMeDAS id, 0 = none chosen */
    char     name[22];     /* Japanese station name */
    uint16_t dist_km10;
    int16_t  temp10;
    int16_t  humidity;     /* %, -1 when the station has no hygrometer */
    int16_t  wind10;       /* m/s x10, -1 when not measured */
    int8_t   wdir;         /* 16-point: 1 NNE .. 16 N, 0 calm, -1 unknown */
    uint16_t precip1h10;   /* mm x10 */
    uint32_t obs_unix;     /* time of the reading */
    uint8_t  valid;
} obs_t;

void wx_init(void);                 /* load the caches from NVS */
bool geo_fetch(void);
bool wx_fetch(void);
bool obs_fetch(void);               /* true when a reading is held afterwards */

void geo_get(geo_t *out);
void wx_get(wx_t *out);
void obs_get(obs_t *out);
uint32_t wx_version(void);          /* bumps whenever geo, wx or obs change */

const char *wx_word_ja(int code);   /* 晴れ, 曇り, 雨 ... */
bool        wx_is_precip(int code);
const char *wind_dir_ja(int dir16); /* 北北東 ... 北, 静穏 */

void wx_register_words(void);

#ifdef __cplusplus
}
#endif
