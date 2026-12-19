#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
void words_register(void);
/* The face task owns the keyboard and the panels; these connect it to the
 * Forth side. */
bool words_face_paused(void);        /* the bench screen or a Forth drawing word has the panels */
void words_key_push(uint8_t k);      /* feed key-ev */
void bench_step(uint8_t k);
#ifdef __cplusplus
}
#endif
