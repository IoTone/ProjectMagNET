/*
 * attn.h: the one thing that currently needs attention (FSD §6.2, brief §6).
 *
 * Weather warnings, earthquakes and EEW raise an attention; the face turns it
 * into a takeover and (P5) the sound module into the chime or the alarm.
 * There is one slot: a new attention replaces the current one unless it is
 * of a lower tier.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { ATTN_T1 = 1, ATTN_T0 = 2 };                       /* warning (amber, chime), emergency (red, alarm) */
enum { ATTN_WEATHER = 1, ATTN_QUAKE, ATTN_EEW, ATTN_TSUNAMI };

typedef struct {
    uint8_t  tier, kind;
    char     title[48];        /* the band: 大雨警報, 地震情報, 緊急地震速報（警報） */
    char     big[16];          /* in the circle: 5弱; "" for none */
    char     line1[72];
    char     line2[72];
    char     source[40];       /* 出典 line */
    uint32_t seq;              /* set by attn_raise; changes with every new attention */
    uint32_t raised_ms;
    uint8_t  silenced;         /* a T0 alarm was acknowledged once: no more sound, still showing */
} attn_t;

void attn_raise(const attn_t *a);
void attn_update(const attn_t *a);       /* same event, new text: no new seq, so no new sound */
bool attn_get(attn_t *out);              /* true while one is showing (T1 10 min, T0 30 min, or until ack) */
void attn_ack(void);                     /* a sounding T0: silences it; otherwise dismisses */
void attn_clear_kind(int kind);          /* an EEW cancellation */
uint32_t attn_seq(void);                 /* 0 when nothing is showing */

#ifdef __cplusplus
}
#endif
