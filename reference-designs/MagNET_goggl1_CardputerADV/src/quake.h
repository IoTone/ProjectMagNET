/*
 * quake.h: earthquakes (P2PQuake history, polled) and Earthquake Early
 * Warning (Wolfx, an always-on TLS WebSocket; spike S3). FSD §6.1, §6.4.
 *
 * EEW here is best effort: not a certified receiver, and it may arrive late
 * or not at all.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "quake_parse.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char    event[20];
    int     serial;
    bool    warn, cancel, final_, ours;
    char    hypo[40];
    int16_t mag10;
    char    max_int[8];        /* as sent: "5-", "6+", "7" */
    char    our_int[8];        /* predicted for our prefecture, "" if not listed */
    uint32_t rx_unix;
    bool    valid;
} eew_t;

bool quake_poll(void);                   /* scheduler task; true when the feed answered */
void quake_get(quake_t *out);
bool tsunami_poll(void);                 /* scheduler task */
void tsunami_get(tsunami_t *out);

void eew_start(void);                    /* its own task: connects when the network is up */
bool eew_connected(void);
void eew_get(eew_t *out);

const char *pref_name(void);             /* 福岡県; "" until the device is located */

void quake_register_words(void);

#ifdef __cplusplus
}
#endif
