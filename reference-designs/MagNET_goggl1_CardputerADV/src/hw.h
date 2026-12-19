/*
 * hw.h: bring-up of everything on the board, in the order the shared SPI bus
 * needs (integrator's guide section 3, FSD section 8.2):
 *
 *   park CS 5/12/13 high -> internal panel (M5GFX autodetect) -> park again
 *   -> SPI2 bus + SD mount -> external ILI9341 -> touch -> keyboard
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
#include <M5GFX.h>
struct GfxLock { GfxLock(); ~GfxLock(); GfxLock(const GfxLock &) = delete; };
extern M5GFX       g_int;   /* internal ST7789 240x135 */
extern lgfx::LGFX_Device &g_ext;   /* external ILI9341 320x240 */
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool     int_ok;
    bool     ext_ok;
    uint8_t  ext_pm;        /* ILI9341 power mode (0Ah); 0x9C on this module, 0 if MISO is open */
    bool     sd_ok;
    uint32_t sd_mb;
    bool     touch_ok;
    bool     kbd_ok;
} hw_status_t;

/* Booster on, out of sleep, display on: the bits that matter in RDDPM. The
 * normal-mode bit (0x08) is set here but not in Diana's 0x94. */
#define EXT_PM_OK(pm)  (((pm) & 0x94) == 0x94)

extern hw_status_t g_hw;

/* One lock for everything that touches the panels or the touch controller.
 * LovyanGFX display objects keep a transaction count per display, not per
 * task, so two tasks drawing at once skip the bus lock and crash the SPI
 * driver (seen on the bench 2026-12-19). Recursive: nest freely. */
void      gfx_lock(void);
void      gfx_unlock(void);

void      hw_park_cs(void);
esp_err_t hw_int_init(void);
esp_err_t hw_sd_mount(void);
esp_err_t hw_ext_init(void);
void      hw_ext_set_clock(uint32_t hz);
void      hw_ext_set_rotation(int r);
void      hw_backlight(bool ext, int pct);   /* 0..100 */
int       hw_backlight_get(bool ext);

#ifdef __cplusplus
}
#endif
