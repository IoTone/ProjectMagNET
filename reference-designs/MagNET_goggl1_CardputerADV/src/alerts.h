/*
 * alerts.h: JMA warnings and advisories for where the device is (FSD §6).
 *
 * Location: GSI's reverse geocoder turns the rough position into a municipality
 * code; the built-in area table maps that to the class20 warning area(s) and
 * the office that issues for them. Then the office's r8 file is polled with
 * If-None-Match and read by r8_parse.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ALERT_MAX_KINDS 8
#define ALERT_MAX_AREAS 4

typedef struct { char code[3]; uint8_t level; } alert_kind_t;

typedef struct {
    /* where */
    uint32_t muni;                        /* GSI muniCd, 0 = not located */
    uint32_t c20[ALERT_MAX_AREAS];
    uint8_t  n_c20;
    uint32_t office;
    char     area_name[40];
    int32_t  lat4, lon4;                  /* the position this was worked out for */
    /* what is in force, highest level first */
    alert_kind_t kinds[ALERT_MAX_KINDS];
    uint8_t  n;
    uint8_t  level;                       /* 0 none, 20 注意報, 30 警報, 40 危険警報, 50 特別警報 */
    uint32_t checked_at;                  /* last good answer (200 or 304) */
    uint8_t  valid;                       /* a file has been read for this place */
    uint8_t  sim;                         /* set by alert-sim: not real */
} alerts_t;

void alerts_init(void);
bool alerts_locate(void);                 /* needs geo; true when the areas are known */
bool alerts_fetch(void);                  /* true on 200 or 304 */
void alerts_get(alerts_t *out);

const char *alert_name_ja(const char *code);    /* 大雨警報 ...; the raw code if unknown */
int         alert_level(const char *code);      /* 30 for an unknown code (FSD §6.2) */

void alerts_register_words(void);

#ifdef __cplusplus
}
#endif
