/*
 * touch.h: XPT2046 resistive touch on the shared EXT SPI bus.
 *
 * Diana's method (integrator's guide section 5): detect a touch by pressure,
 * not by T_IRQ; discard the first conversion after a channel change; take the
 * median of five readings. Raw values are 12-bit; touch_read maps them to
 * screen coordinates with the calibration in NVS-to-be (P0: the defaults from
 * the guide's unit, settable with touch-cal!).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* contact: something above the idle noise (may still be rejected as a press);
 * z1, z2 raw pressure channels, kept for the bench log. */
typedef struct { int16_t x, y; uint16_t z; bool down; uint16_t rx, ry; bool contact; uint16_t z1, z2; } touch_t;

esp_err_t touch_init(void);
bool      touch_read(touch_t *t);   /* true when pressed; screen coords for EXT_ROTATION */
void      touch_set_cal(int x_min, int x_max, int y_min, int y_max);

#ifdef __cplusplus
}
#endif
