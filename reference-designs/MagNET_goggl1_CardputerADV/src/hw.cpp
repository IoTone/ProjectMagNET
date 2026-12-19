/*
 * hw.cpp: panels, SD card and the shared EXT SPI bus.
 */
#include <string.h>
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "driver/sdspi_host.h"
#include "esp_heap_caps.h"
#include <lgfx/v1/panel/Panel_LCD.hpp>
#include "pins.h"
#include "hw.h"

static const char *TAG = "hw";

hw_status_t g_hw;
M5GFX g_int;

/* ---- external panel ---------------------------------------------------- */

/* This M5GFX ships no ILI9341 driver. Diana's (DianaCardputer
 * src/DianaExtDisplay.cpp): ILI9342 command format, ILI9341 geometry, the
 * standard power-up list, and an orientation table that does not mirror
 * (bench 2026-10-06). */
struct Panel_ILI9341 : public lgfx::Panel_LCD {
    Panel_ILI9341() {
        _cfg.memory_width = _cfg.panel_width = 240;
        _cfg.memory_height = _cfg.panel_height = 320;
    }
protected:
    uint8_t getMadCtl(uint8_t r) const override {
        static constexpr uint8_t t[] = {
            MAD_MX, MAD_MV, MAD_MY, MAD_MX | MAD_MY | MAD_MV,       /* 0-3 normal   */
            0, MAD_MV | MAD_MY, MAD_MX | MAD_MY, MAD_MV | MAD_MX,   /* 4-7 mirrored */
        };
        return t[r & 7];
    }
    const uint8_t *getInitCommands(uint8_t listno) const override {
        static constexpr uint8_t list0[] = {
            0xEF, 3, 0x03, 0x80, 0x02,
            0xCF, 3, 0x00, 0xC1, 0x30,              /* power control B */
            0xED, 4, 0x64, 0x03, 0x12, 0x81,        /* power-on sequence */
            0xE8, 3, 0x85, 0x00, 0x78,              /* driver timing A */
            0xCB, 5, 0x39, 0x2C, 0x00, 0x34, 0x02,  /* power control A */
            0xF7, 1, 0x20,                          /* pump ratio */
            0xEA, 2, 0x00, 0x00,                    /* driver timing B */
            0xC0, 1, 0x23,                          /* PWCTR1 */
            0xC1, 1, 0x10,                          /* PWCTR2 */
            0xC5, 2, 0x3E, 0x28,                    /* VMCTR1 */
            0xC7, 1, 0x86,                          /* VMCTR2 */
            0xB1, 2, 0x00, 0x18,                    /* frame rate 79 Hz */
            0xB6, 3, 0x08, 0x82, 0x27,              /* display function control */
            0xF2, 1, 0x00,                          /* 3-gamma off */
            0x26, 1, 0x01,                          /* gamma curve 1 */
            0xE0, 15, 0x0F, 0x31, 0x2B, 0x0C, 0x0E, 0x08, 0x4E, 0xF1, 0x37, 0x07, 0x10, 0x03, 0x0E, 0x09, 0x00,
            0xE1, 15, 0x00, 0x0E, 0x14, 0x03, 0x11, 0x07, 0x31, 0xC1, 0x48, 0x08, 0x0F, 0x0C, 0x31, 0x36, 0x0F,
            CMD_SLPOUT, 0 + CMD_INIT_DELAY, 120,
            CMD_DISPON, 0 + CMD_INIT_DELAY, 20,
            0xFF, 0xFF,
        };
        return listno == 0 ? list0 : nullptr;
    }
};

/* The panel's bus: IDF spi_master on the SPI2 host the SD card already set up.
 *
 * LovyanGFX's own Bus_SPI also registers SPI2 with the IDF driver and then
 * rewrites the controller's registers directly; on Diana that left the SD card
 * unable to mount (issue #5, 2026-10-05). So, as Diana did with Arduino's SPI,
 * panel traffic goes through the same driver and bus lock as sdspi. The panel
 * class drives CS as a plain GPIO; this bus drives DC. Two devices, one per
 * clock, because an IDF device's clock is fixed when it is added. */
class Bus_IDFSPI : public lgfx::IBus {
public:
    uint32_t freq_write = TFT_WRITE_HZ, freq_read = TFT_READ_HZ;
    int pin_dc = PIN_TFT_DC;

    lgfx::bus_type_t busType() const override { return lgfx::bus_type_t::bus_spi; }
    bool init() override {
        if (!_mx) _mx = xSemaphoreCreateRecursiveMutex();
        gpio_reset_pin((gpio_num_t)pin_dc);
        gpio_set_direction((gpio_num_t)pin_dc, GPIO_MODE_OUTPUT);
        gpio_set_level((gpio_num_t)pin_dc, 1);
        return add(&_wr, freq_write) && add(&_rd, freq_read);
    }
    void release() override {}             /* the SD card keeps using the bus */
    uint32_t getClock() const override { return freq_write; }
    uint32_t getReadClock() const override { return freq_read; }
    void setClock(uint32_t f) override {
        if (f == freq_write) return;
        freq_write = f;
        if (_wr && !_depth) { spi_bus_remove_device(_wr); _wr = nullptr; add(&_wr, f); }
    }
    void setReadClock(uint32_t f) override { freq_read = f; }
    /* LovyanGFX nests transactions; the IDF bus lock does not, so count. The
     * count belongs to one task at a time: a recursive mutex is held from the
     * outermost begin to its end. Without it two tasks drawing at once (the
     * face and a console word, say) corrupt the count and the bus deadlocks,
     * which is what froze the console on the bench on 2026-12-18 and -19. */
    void beginTransaction() override {
        xSemaphoreTakeRecursive(_mx, portMAX_DELAY);
        if (_depth++ == 0) { spi_device_acquire_bus(_wr, portMAX_DELAY); _cur = _wr; }
    }
    void endTransaction() override {
        if (!_depth || xSemaphoreGetMutexHolder(_mx) != xTaskGetCurrentTaskHandle()) return;   /* unmatched end */
        if (--_depth == 0) { spi_device_release_bus(_cur); _cur = nullptr; }
        xSemaphoreGiveRecursive(_mx);
    }
    void wait() override {}
    bool busy() const override { return false; }
    void flush() override {}
    void initDMA() override {}
    void addDMAQueue(const uint8_t *d, uint32_t n) override { writeBytes(d, n, true, false); }
    void execDMAQueue() override {}
    uint8_t *getDMABuffer(uint32_t n) override {
        if (n > _bufLen) {
            heap_caps_free(_buf);
            _buf = (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_DMA);
            _bufLen = _buf ? n : 0;
        }
        return _buf;
    }
    bool writeCommand(uint32_t data, uint_fast8_t bits) override { dc(false); small(data, bits); return true; }
    void writeData(uint32_t data, uint_fast8_t bits) override { dc(true); small(data, bits); }
    void writeDataRepeat(uint32_t data, uint_fast8_t bits, uint32_t count) override {
        dc(true);
        const uint32_t bytes = bits >> 3, per = sizeof _chunk / bytes;
        for (uint32_t i = 0; i < per; ++i)
            for (uint32_t b = 0; b < bytes; ++b) _chunk[i * bytes + b] = data >> (b * 8);
        while (count) {
            uint32_t n = count < per ? count : per;
            tx(_chunk, n * bytes);
            count -= n;
        }
    }
    void writePixels(lgfx::pixelcopy_t *pc, uint32_t length) override {
        dc(true);
        const uint32_t bytes = pc->dst_bits >> 3, per = sizeof _chunk / bytes;
        while (length) {
            uint32_t n = length < per ? length : per;
            pc->fp_copy(_chunk, 0, n, pc);
            tx(_chunk, n * bytes);
            length -= n;
        }
    }
    void writeBytes(const uint8_t *d, uint32_t n, bool isData, bool) override {
        dc(isData);
        while (n) {
            uint32_t k = n < sizeof _chunk ? n : sizeof _chunk;
            memcpy(_chunk, d, k);           /* caller's buffer may not be DMA-capable */
            tx(_chunk, k);
            d += k;
            n -= k;
        }
    }
    /* Reads are byte-granular, so the panel uses whole-byte dummies. */
    void beginRead() override { dc(true); swap(_rd); }
    void beginRead(uint_fast8_t dummy_bits) override {
        beginRead();
        for (uint_fast8_t i = 0; i < (dummy_bits + 7) / 8; ++i) xfer8(0);
    }
    void endRead() override { swap(_wr); }
    uint32_t readData(uint_fast8_t bits) override {
        uint32_t v = 0;
        for (uint_fast8_t b = 0; b < (bits + 7) / 8; ++b) v |= (uint32_t)xfer8(0) << (b * 8);
        return v;
    }
    bool readBytes(uint8_t *dst, uint32_t n, bool) override {
        while (n) {
            uint32_t k = n < sizeof _chunk ? n : sizeof _chunk;
            rx(_chunk, k);
            memcpy(dst, _chunk, k);
            dst += k;
            n -= k;
        }
        return true;
    }
    void readPixels(void *dst, lgfx::pixelcopy_t *pc, uint32_t length) override {
        const uint32_t bytes = pc->src_bits >> 3, per = sizeof _chunk / bytes;
        uint32_t idx = 0;
        while (length) {
            uint32_t n = length < per ? length : per;
            rx(_chunk, n * bytes);
            pc->src_data = _chunk;
            pc->src_x = 0;
            idx = pc->fp_copy(dst, idx, idx + n, pc);
            length -= n;
        }
    }

private:
    spi_device_handle_t _wr = nullptr, _rd = nullptr, _cur = nullptr;
    uint32_t _depth = 0;
    SemaphoreHandle_t _mx = nullptr;
    uint8_t *_buf = nullptr;
    uint32_t _bufLen = 0;
    WORD_ALIGNED_ATTR uint8_t _chunk[960];   /* a multiple of 2 and 3 bytes */

    static bool add(spi_device_handle_t *h, uint32_t hz) {
        spi_device_interface_config_t c = {};
        c.clock_speed_hz = (int)hz;
        c.mode = 0;
        c.spics_io_num = -1;
        c.queue_size = 1;
        c.flags = SPI_DEVICE_NO_DUMMY;
        esp_err_t e = spi_bus_add_device(SPI2_HOST, &c, h);
        if (e != ESP_OK) ESP_LOGE(TAG, "panel bus device: %s", esp_err_to_name(e));
        return e == ESP_OK;
    }
    /* Outside a transaction the driver takes the bus lock per call. */
    void swap(spi_device_handle_t to) {
        if (!_cur || _cur == to) return;
        spi_device_release_bus(_cur);
        spi_device_acquire_bus(to, portMAX_DELAY);
        _cur = to;
    }
    spi_device_handle_t dev() const { return _cur ? _cur : _wr; }
    void dc(bool high) { gpio_set_level((gpio_num_t)pin_dc, high); }
    void small(uint32_t data, uint_fast8_t bits) {   /* LovyanGFX packs the first byte lowest */
        spi_transaction_t t = {};
        t.flags = SPI_TRANS_USE_TXDATA;
        t.length = bits;
        memcpy(t.tx_data, &data, 4);
        spi_device_polling_transmit(dev(), &t);
    }
    void tx(const uint8_t *d, uint32_t n) {
        spi_transaction_t t = {};
        t.length = n * 8;
        t.tx_buffer = d;
        spi_device_polling_transmit(dev(), &t);
    }
    void rx(uint8_t *d, uint32_t n) {
        spi_transaction_t t = {};
        memset(d, 0, n);
        t.length = n * 8;
        t.rxlength = n * 8;
        t.tx_buffer = d;
        t.rx_buffer = d;
        spi_device_polling_transmit(dev(), &t);
    }
    uint8_t xfer8(uint8_t v) {
        spi_transaction_t t = {};
        t.flags = SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA;
        t.length = 8;
        t.tx_data[0] = v;
        spi_device_polling_transmit(dev(), &t);
        return t.rx_data[0];
    }
};

class ExtTFT : public lgfx::LGFX_Device {
    Panel_ILI9341   _panel;
    Bus_IDFSPI      _bus;
    lgfx::Light_PWM _light;
public:
    ExtTFT() {
        _panel.setBus(&_bus);
        auto p = _panel.config();
        p.pin_cs = PIN_TFT_CS;
        p.pin_rst = PIN_TFT_RST;
        p.pin_busy = -1;
        p.offset_rotation = 0;
        p.readable = true;
        p.dummy_read_pixel = 8;
        p.dummy_read_bits = 0;      /* the bus reads whole bytes */
        p.invert = false;
        p.rgb_order = false;
        p.dlen_16bit = false;
        p.bus_shared = true;
        _panel.config(p);

        auto l = _light.config();
        l.pin_bl = PIN_TFT_BL;
        l.invert = false;
        l.freq = TFT_BL_FREQ_HZ;
        l.pwm_channel = TFT_BL_LEDC_CH;   /* the internal panel uses channel 7 (G38) */
        _light.config(l);
        _panel.setLight(&_light);
        setPanel(&_panel);
    }
    void set_clock(uint32_t hz) { _bus.setClock(hz); }
};

static ExtTFT s_ext;
lgfx::LGFX_Device &g_ext = s_ext;

static int s_bl_int = 70, s_bl_ext = 70;

/* ---- bring-up ------------------------------------------------------------ */

void hw_park_cs(void)
{
    /* Rule 1: every chip select high before anything uses the bus. A floating
     * SD select held MISO low and the card failed to mount (bench). */
    const int pins[] = { PIN_SD_CS, PIN_TFT_CS, PIN_TOUCH_CS };
    for (int p : pins) {
        gpio_reset_pin((gpio_num_t)p);
        gpio_set_direction((gpio_num_t)p, GPIO_MODE_OUTPUT);
        gpio_set_level((gpio_num_t)p, 1);
    }
}

esp_err_t hw_int_init(void)
{
    /* M5GFX >= 0.2.19 recognises board_M5CardputerADV. Its autodetect probes
     * G5/G6 (our TFT CS and backlight) briefly and restores them; we park
     * again right after. */
    g_hw.int_ok = g_int.init();
    if (!g_hw.int_ok) return ESP_FAIL;
    g_int.setRotation(1);
    g_int.setBrightness(s_bl_int * 255 / 100);
    g_int.fillScreen(TFT_BLACK);
    ESP_LOGI(TAG, "internal panel: board %d, %dx%d", (int)g_int.getBoard(), (int)g_int.width(), (int)g_int.height());
    return ESP_OK;
}

esp_err_t hw_sd_mount(void)
{
    /* Rule 2: mount the SD card before the display starts talking on the bus. */
    spi_bus_config_t bus = {};
    bus.mosi_io_num = PIN_SPI_MOSI;
    bus.miso_io_num = PIN_SPI_MISO;
    bus.sclk_io_num = PIN_SPI_SCK;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = 4096;
    /* One driver for the whole bus: sdspi, the panel (Bus_IDFSPI) and touch
     * all go through spi_master and its bus lock. */
    esp_err_t err = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI2_HOST;
    host.max_freq_khz = SD_KHZ;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.gpio_cs = (gpio_num_t)PIN_SD_CS;
    slot.host_id = SPI2_HOST;
    esp_vfs_fat_sdmmc_mount_config_t mc = {};
    mc.format_if_mount_failed = false;
    mc.max_files = 4;
    mc.allocation_unit_size = 16 * 1024;
    sdmmc_card_t *card = NULL;
    err = esp_vfs_fat_sdspi_mount("/sd", &host, &slot, &mc, &card);
    if (err == ESP_OK) {
        g_hw.sd_ok = true;
        g_hw.sd_mb = (uint32_t)(((uint64_t)card->csd.capacity * card->csd.sector_size) >> 20);
        ESP_LOGI(TAG, "SD card: %lu MB", (unsigned long)g_hw.sd_mb);
    } else {
        ESP_LOGW(TAG, "SD card: %s", esp_err_to_name(err));
        gpio_set_level((gpio_num_t)PIN_SD_CS, 1);
    }
    return err;
}

esp_err_t hw_ext_init(void)
{
    /* Needs the SPI2 bus that hw_sd_mount initialised, card or no card. */
    g_hw.ext_ok = g_ext.init();
    if (!g_hw.ext_ok) return ESP_FAIL;
    g_ext.setRotation(EXT_ROTATION);
    g_ext.fillScreen(TFT_BLACK);
    g_ext.setBrightness(s_bl_ext * 255 / 100);
    /* The module answers the ID command with zeros; power mode (0Ah) is the
     * check that MISO is wired. The status byte is the first one read
     * (index 0): this bus reads without a dummy bit. */
    g_ext.startWrite();
    g_hw.ext_pm = (uint8_t)g_ext.getPanel()->readCommand(0x0A, 0, 1);
    g_ext.endWrite();
    ESP_LOGI(TAG, "external panel: power mode 0x%02x", g_hw.ext_pm);
    return ESP_OK;
}

void hw_ext_set_clock(uint32_t hz) { s_ext.set_clock(hz); }

void hw_ext_set_rotation(int r) { g_ext.setRotation(r & 7); }

void hw_backlight(bool ext, int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    if (ext) { s_bl_ext = pct; g_ext.setBrightness(pct * 255 / 100); }
    else     { s_bl_int = pct; g_int.setBrightness(pct * 255 / 100); }
}

int hw_backlight_get(bool ext) { return ext ? s_bl_ext : s_bl_int; }

/* ---- the drawing lock ------------------------------------------------------------ */

static SemaphoreHandle_t s_gfx_mx;
static StaticSemaphore_t s_gfx_mx_buf;
static void gfx_mx_make(void) __attribute__((constructor));
static void gfx_mx_make(void) { s_gfx_mx = xSemaphoreCreateRecursiveMutexStatic(&s_gfx_mx_buf); }

void gfx_lock(void)   { xSemaphoreTakeRecursive(s_gfx_mx, portMAX_DELAY); }
void gfx_unlock(void) { xSemaphoreGiveRecursive(s_gfx_mx); }
GfxLock::GfxLock()  { gfx_lock(); }
GfxLock::~GfxLock() { gfx_unlock(); }
