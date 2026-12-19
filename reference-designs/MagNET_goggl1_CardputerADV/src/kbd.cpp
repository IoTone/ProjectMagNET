/*
 * kbd.cpp: TCA8418 keyboard scanner, polled.
 *
 * Uses LovyanGFX's I2C helpers rather than an IDF I2C driver, so that the
 * keyboard and M5GFX (which touches the same bus during autodetect) share one
 * driver. ES8311 and BMI270 join the same helpers in later phases.
 */
#include "driver/gpio.h"
#include "esp_log.h"
#include <M5GFX.h>
#include "pins.h"
#include "kbd.h"

static const char *TAG = "kbd";
static constexpr int PORT = 0;

enum : uint8_t {
    REG_CFG = 0x01, REG_INT_STAT = 0x02, REG_KEY_LCK_EC = 0x03, REG_KEY_EVENT_A = 0x04,
    REG_KP_GPIO1 = 0x1D, REG_KP_GPIO2 = 0x1E, REG_KP_GPIO3 = 0x1F,
};

static bool s_ok;

static bool wr(uint8_t reg, uint8_t v)
{
    return lgfx::i2c::writeRegister8(PORT, KBD_I2C_ADDR, reg, v, 0, 400000).has_value();
}

static int rd(uint8_t reg)
{
    auto r = lgfx::i2c::readRegister8(PORT, KBD_I2C_ADDR, reg, 400000);
    return r.has_value() ? r.value() : -1;
}

bool kbd_init(void)
{
    gpio_reset_pin((gpio_num_t)PIN_G0);
    gpio_set_direction((gpio_num_t)PIN_G0, GPIO_MODE_INPUT);
    gpio_pullup_en((gpio_num_t)PIN_G0);

    if (!lgfx::i2c::init(PORT, PIN_SYS_SDA, PIN_SYS_SCL).has_value()) {
        ESP_LOGW(TAG, "i2c init failed");
        return false;
    }
    /* Every row and column into the key matrix; lines the Cardputer-Adv does
     * not wire simply never report. Then key-event interrupts on, and clear
     * anything pending from power-up. */
    s_ok = wr(REG_KP_GPIO1, 0xFF) && wr(REG_KP_GPIO2, 0xFF) && wr(REG_KP_GPIO3, 0x03)
        && wr(REG_CFG, 0x01) && wr(REG_INT_STAT, 0x1F);
    if (s_ok) {
        for (int i = 0; i < 10 && (rd(REG_KEY_LCK_EC) & 0x0F); i++) rd(REG_KEY_EVENT_A);
        wr(REG_INT_STAT, 0x1F);
    }
    ESP_LOGI(TAG, "TCA8418 %s", s_ok ? "ok" : "not answering");
    return s_ok;
}

uint8_t kbd_event(void)
{
    if (!s_ok) return 0;
    int n = rd(REG_KEY_LCK_EC);
    if (n <= 0 || (n & 0x0F) == 0) return 0;
    int ev = rd(REG_KEY_EVENT_A);
    if ((n & 0x0F) == 1) wr(REG_INT_STAT, 0x01);
    return ev > 0 ? (uint8_t)ev : 0;
}

bool g0_down(void) { return gpio_get_level((gpio_num_t)PIN_G0) == 0; }

/* ---- key map (Cardputer grid, 14 x 4, as printed) ------------------------------- */

static const char s_plain[4][15] = {
    "`1234567890-=\x08",
    "\tqwertyuiop[]\\",
    "\x80\x81" "asdfghjkl;'\r",
    "\x82\x83\x84" "zxcvbnm,./ ",
};
static const char s_shift[4][15] = {
    "~!@#$%^&*()_+\x08",
    "\tQWERTYUIOP{}|",
    "\x80\x81" "ASDFGHJKL:\"\r",
    "\x82\x83\x84" "ZXCVBNM<>? ",
};

bool kbd_pos(uint8_t n, int *x, int *y)
{
    if (n < 1 || n > 70) return false;
    int r = (n - 1) / 10, c = (n - 1) % 10;
    if (c > 7) return false;
    *x = r * 2 + (c > 3);
    *y = c % 4;
    return true;
}

int kbd_char(uint8_t n, bool shift, bool fn)
{
    int x, y;
    if (!kbd_pos(n, &x, &y)) return KC_NONE;
    int ch = (uint8_t)(shift ? s_shift : s_plain)[y][x];
    if (fn) {
        switch (s_plain[y][x]) {
        case ';': return KC_UP;
        case '.': return KC_DOWN;
        case ',': return KC_LEFT;
        case '/': return KC_RIGHT;
        case '`': return KC_ESC;
        }
    }
    return ch;
}

const char *kbd_name(uint8_t n)
{
    static char one[2];
    switch (kbd_char(n, false, false)) {
    case KC_NONE:  return "?";
    case KC_DEL:   return "Del";
    case KC_TAB:   return "Tab";
    case KC_ENTER: return "Enter";
    case KC_FN:    return "Fn";
    case KC_SHIFT: return "Shift";
    case KC_CTRL:  return "Ctrl";
    case KC_OPT:   return "Opt";
    case KC_ALT:   return "Alt";
    case ' ':      return "Space";
    }
    one[0] = (char)kbd_char(n, false, false); one[1] = 0;
    return one;
}
