/*
 * quake_parse.h: streaming reader for a P2PQuake v2 earthquake report
 * (code 551; JMA earthquake information relayed as JSON).
 *
 * A big quake lists thousands of observation points, so the body is never
 * held: the head (hypocentre, magnitude, maximum scale, time) is kept from
 * the first few hundred bytes, and the points are scanned as they pass for
 * the highest scale observed in one prefecture. Only the first report of the
 * array is read. Plain C, tested on the host (tests/host/test_quake.c).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* P2PQuake scale values: 10 = Shindo 1, 20 = 2, 30 = 3, 40 = 4, 45 = 5弱,
 * 50 = 5強, 55 = 6弱, 60 = 6強, 70 = 7; -1 unknown. */
typedef struct {
    char    time[20];          /* "2026/12/19 12:43:00", JST: the quake itself, the key for de-duplication */
    char    name[40];          /* hypocentre name, "" in a prompt report */
    int16_t mag10;             /* magnitude x10, -1 unknown */
    int8_t  max_scale;
    int8_t  pref_scale;        /* highest scale in the watched prefecture, 0 if none listed */
    bool    tsunami;           /* domesticTsunami is not "None" */
    bool    valid;
} quake_t;

typedef struct {
    char    pref[16];
    char    head[640];
    int     hlen;
    int     depth;
    bool    in_str, esc, done, started, is_array;
    uint8_t mpos, st;
    char    tok[16];
    int     tlen;
    int     best;
} quake_parser_t;

void quake_begin(quake_parser_t *p, const char *pref);
void quake_feed(quake_parser_t *p, const char *data, int len);
bool quake_end(quake_parser_t *p, quake_t *out);     /* false when the body was not a report */

/* ---- tsunami: a P2PQuake /v2/jma/tsunami report (the newest one of the array) ---- */

enum { TSU_NONE = 0, TSU_WATCH, TSU_WARNING, TSU_MAJOR };     /* 津波注意報, 津波警報, 大津波警報 */

typedef struct {
    char time[20];             /* issue time, JST; "" when the feed has no report */
    bool cancelled;
    int  n_areas;
    int  grade;                /* the highest grade among the areas of the watched prefecture */
    char area[40];             /* that area's name */
    char height[16];           /* its expected height as written: "１ｍ", "巨大" */
    bool valid;
} tsunami_t;

typedef struct {
    char pref[16];
    bool started, is_array, done, in_str, esc, have_key, after_str;
    int  depth, tlen, llen;
    char tok[48], key[16], lit[8];
    char cur_grade[16], cur_h[16];
    tsunami_t out;
} tsunami_parser_t;

void tsunami_begin(tsunami_parser_t *p, const char *pref);
void tsunami_feed(tsunami_parser_t *p, const char *data, int len);
bool tsunami_end(tsunami_parser_t *p, tsunami_t *out);

/* Does a tsunami forecast area touch this prefecture? Most area names begin
 * with the prefecture's name; the rest (bays, islands) are in a table. */
bool tsunami_area_in_pref(const char *area, const char *pref);

const char *shindo_ja(int scale);                    /* "5弱", "4", ... "" when unknown */

#ifdef __cplusplus
}
#endif
