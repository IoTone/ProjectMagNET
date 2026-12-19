/*
 * snd.h: the chime and the alarm (FSD §6.3).
 *
 * Both are synthesised on the device; there are no sample files. The sound
 * task follows the attention slot (attn.h): a new T1 plays the chime once
 * unless it is quiet hours, a new T0 sounds the alarm until it is silenced.
 * The codec is powered only while something plays.
 */
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void snd_start(void);
void snd_chime(void);            /* once, at the chime volume */
void snd_alarm_test(void);       /* one burst */
bool snd_quiet_now(void);        /* inside the quiet hours */
void snd_register_words(void);

#ifdef __cplusplus
}
#endif
