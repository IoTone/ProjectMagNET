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

const char *shindo_ja(int scale);                    /* "5弱", "4", ... "" when unknown */

#ifdef __cplusplus
}
#endif
