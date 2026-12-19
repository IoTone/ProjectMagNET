/*
 * pins.h: 天気時計 on the M5Stack Cardputer-Adv + 2.8" ILI9341/XPT2046 module.
 * External wiring is the Diana MiniPC build (DianaCardputer
 * docs/hardware/integrators-guide.md and minipc-hardware.yaml).
 */
#pragma once

/* EXT socket: shared SPI bus (SD card, display, touch), SPI2_HOST */
#define PIN_SPI_SCK      40   /* T4 */
#define PIN_SPI_MOSI     14   /* T5 */
#define PIN_SPI_MISO     39   /* T6 */
#define PIN_SD_CS        12   /* internal microSD, not on the socket */
#define PIN_TFT_CS        5   /* T7 */
#define PIN_TFT_DC        4   /* T2 */
#define PIN_TFT_RST       3   /* T1, strapping pin: drive only after boot */
#define PIN_TFT_BL        6   /* T3, PWM */
#define PIN_TOUCH_CS     13   /* B6 */
#define PIN_TOUCH_IRQ    15   /* B7, low while pressed (not relied on) */

/* Landscape the right way up as the module is mounted (rotation 1 drew it
 * upside down on the bench, 2026-12-18). Touch mapping follows it. */
#define EXT_ROTATION      3

#define TFT_BL_LEDC_CH    6   /* the internal panel's backlight uses channel 7 */
#define TFT_BL_FREQ_HZ 1200

/* Bus clocks (integrator's guide section 3) */
#define SD_KHZ        10000
#define TFT_WRITE_HZ      40000000   /* clean on the bench 2026-12-18 */
#define TFT_READ_HZ    8000000
#define TOUCH_HZ       1000000

/* Internal I2C (keyboard TCA8418, ES8311 codec, BMI270): leave EXT B4/B5 empty */
#define PIN_SYS_SDA       8
#define PIN_SYS_SCL       9
#define KBD_I2C_ADDR   0x34
#define PIN_G0            0      /* the G0 button */
