/*
 * kbd.h: Cardputer-Adv keyboard (TCA8418 on the internal I2C bus, 0x34).
 *
 * Raw TCA8418 events: bit 7 set = press, bits 6..0 = key number n
 * (1 + row*10 + col on the chip's 7x8 matrix). On the Cardputer grid
 * (14 columns x 4 rows, as printed) that key sits at
 *     x = ((n-1)/10)*2 + ((n-1)%10 > 3),   y = ((n-1)%10) % 4
 * (checked on the bench 2026-12-18 for Fn, Shift, a, 1, Enter, Del, ; . , /).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

bool kbd_init(void);
/* Next raw event, or 0 when none. Polls the chip; call from one task. */
uint8_t kbd_event(void);
/* Special keys, returned by kbd_char in place of a character. */
enum {
    KC_NONE = 0, KC_DEL = 0x08, KC_TAB = 0x09, KC_ENTER = 0x0D, KC_ESC = 0x1B,
    KC_FN = 0x80, KC_SHIFT, KC_CTRL, KC_OPT, KC_ALT,
    KC_UP, KC_DOWN, KC_LEFT, KC_RIGHT,
};
/* Grid position of key number n (1..), false when n is out of range. */
bool kbd_pos(uint8_t n, int *x, int *y);
/* What key number n types: an ASCII character, or a KC_ code. Fn turns
 * ; . , / into arrows and ` into Esc, as printed on the keycaps. */
int kbd_char(uint8_t n, bool shift, bool fn);
/* Label for the bench screen ("a", "Enter", "Fn", ...). */
const char *kbd_name(uint8_t n);

/* The G0 button, pressed = true. */
bool g0_down(void);

#ifdef __cplusplus
}
#endif
