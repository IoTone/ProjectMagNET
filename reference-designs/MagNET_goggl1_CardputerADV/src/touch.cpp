/*
 * touch.cpp: XPT2046 over IDF spi_master on SPI2_HOST, 1 MHz, CS G13.
 */
#include <algorithm>
#include <string.h>
#include "driver/spi_master.h"
#include "esp_log.h"
#include "pins.h"
#include "hw.h"
#include "touch.h"

static const char *TAG = "touch";
static spi_device_handle_t s_dev;

/* raw calibration, portrait; one unit measured x 237..3823, y 3915..369
 * (Y inverted, axes not swapped). touch-cal! overrides. */
static int s_xmin = 237, s_xmax = 3823, s_ymin = 3915, s_ymax = 369;

esp_err_t touch_init(void)
{
    spi_device_interface_config_t dc = {};
    dc.clock_speed_hz = TOUCH_HZ;
    dc.mode = 0;
    dc.spics_io_num = PIN_TOUCH_CS;
    dc.queue_size = 1;
    esp_err_t err = spi_bus_add_device(SPI2_HOST, &dc, &s_dev);
    g_hw.touch_ok = err == ESP_OK;
    if (err != ESP_OK) ESP_LOGW(TAG, "add device: %s", esp_err_to_name(err));
    return err;
}

static uint16_t xfer12(uint8_t cmd)
{
    spi_transaction_t t = {};
    t.length = 24;
    t.flags = SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA;
    t.tx_data[0] = cmd;
    spi_device_polling_transmit(s_dev, &t);
    return (uint16_t)(((t.rx_data[1] << 8) | t.rx_data[2]) >> 3) & 0x0FFF;
}

static uint16_t median5(uint8_t cmd)
{
    uint16_t v[5];
    xfer12(cmd);                       /* first conversion after a channel change is noise */
    for (auto &x : v) x = xfer12(cmd);
    std::sort(v, v + 5);
    return v[2];
}

void touch_set_cal(int x_min, int x_max, int y_min, int y_max)
{
    s_xmin = x_min; s_xmax = x_max; s_ymin = y_min; s_ymax = y_max;
}

bool touch_read(touch_t *t)
{
    memset(t, 0, sizeof *t);
    if (!s_dev) return false;
    GfxLock lock;                      /* never in the middle of another task's panel transaction */
    if (spi_device_acquire_bus(s_dev, portMAX_DELAY) != ESP_OK) return false;
    uint16_t z1 = median5(0xB1), z2 = median5(0xC1);
    int z = (int)z1 + 4095 - (int)z2;
    /* Idle reads z 0..31; a light fingertip gave 537 on the bench, and two
     * lighter taps fell under the old 400 cut. */
    bool down = z > 150 && z < 4000 && z1 > 20;
    bool contact = z > 60 && z1 > 0;  /* idle noise tops out near 63, always with z1 0 */
    uint16_t rx = 0, ry = 0;
    if (contact) { rx = median5(0xD1); ry = median5(0x91); }
    xfer12(0x90);                      /* power the converter down */
    spi_device_release_bus(s_dev);

    t->z = (uint16_t)(z < 0 ? 0 : z);
    t->down = down;
    t->rx = rx;
    t->ry = ry;
    t->contact = contact;
    t->z1 = z1;
    t->z2 = z2;
    if (!down) return false;
    /* portrait raw -> portrait pixels (240x320) -> landscape (320x240) */
    int px = (int)(rx - s_xmin) * 240 / (s_xmax - s_xmin);
    int py = (int)(ry - s_ymin) * 320 / (s_ymax - s_ymin);
    px = std::clamp(px, 0, 239);
    py = std::clamp(py, 0, 319);
#if EXT_ROTATION == 3
    t->x = (int16_t)(319 - py);
    t->y = (int16_t)px;
#else
    t->x = (int16_t)py;
    t->y = (int16_t)(239 - px);
#endif
    return true;
}
