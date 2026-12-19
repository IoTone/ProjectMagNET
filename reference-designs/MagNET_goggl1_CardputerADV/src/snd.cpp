/*
 * snd.cpp: see snd.h.
 *
 * Codec: ES8311 at 0x18 on the internal I2C bus, clocked from the I2S bit
 * clock (no MCLK pin), so I2S runs as 48 kHz 16-bit stereo, the one clock
 * arrangement known to work on this board (M5Unified's; FSD §6.3 said 16 kHz).
 * Power sequencing follows Diana's notes: DAC volume at mute while the DAC
 * and the output driver come up, the clock primed with silence, then the
 * volume set; the reverse on the way down.
 */
#include <math.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/i2s_std.h"
#include "esp_log.h"

#include <M5GFX.h>

extern "C" {
#include "forth_core.h"
#include "console.h"
#include "net_words.h"
}
#include "pins.h"
#include "hw.h"
#include "attn.h"
#include "snd.h"

static const char *TAG = "snd";

#define RATE        48000
#define BLOCK       256
#define ES8311      0x18
#define PIN_I2S_BCK 41
#define PIN_I2S_WS  43
#define PIN_I2S_DO  42

/* Peak level as a share of full scale. The speaker browns the USB rail out
 * when driven hard (Diana caps it too), so "safe maximum" is well short of
 * full scale until spike S6 measures it. */
static int s_safe_pct = 50;                 /* snd-max! */
static int s_chime_pct = 35, s_alarm_pct = 80;   /* of the safe maximum (FSD §6.3) */
static int s_quiet_from = 23, s_quiet_to = 7;     /* decision 10 */

enum { CMD_CHIME = 1, CMD_ALARM_BURST };
static QueueHandle_t s_q;
static i2s_chan_handle_t s_tx;
static bool s_on;

/* ---- codec -------------------------------------------------------------------------- */

static bool codec(uint8_t reg, uint8_t v)
{
    GfxLock lock;                           /* the keyboard is on the same I2C bus */
    for (int i = 0; i < 3; i++)
        if (lgfx::i2c::writeRegister8(0, ES8311, reg, v, 0, 100000).has_value()) return true;
    return false;
}

static void silence(int ms)
{
    static int16_t z[BLOCK * 2];
    size_t w;
    for (int n = RATE * ms / 1000; n > 0; n -= BLOCK) i2s_channel_write(s_tx, z, sizeof z, &w, portMAX_DELAY);
}

static bool out_on(void)
{
    if (s_on) return true;
    if (!s_tx) {
        i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
        cc.dma_desc_num = 4;
        cc.dma_frame_num = BLOCK;
        cc.auto_clear = true;
        if (i2s_new_channel(&cc, &s_tx, NULL) != ESP_OK) { ESP_LOGE(TAG, "i2s channel"); s_tx = NULL; return false; }
        i2s_std_config_t sc = {
            .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(RATE),
            .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
            .gpio_cfg = { .mclk = I2S_GPIO_UNUSED, .bclk = (gpio_num_t)PIN_I2S_BCK, .ws = (gpio_num_t)PIN_I2S_WS,
                          .dout = (gpio_num_t)PIN_I2S_DO, .din = I2S_GPIO_UNUSED, .invert_flags = {} },
        };
        if (i2s_channel_init_std_mode(s_tx, &sc) != ESP_OK) { ESP_LOGE(TAG, "i2s std"); i2s_del_channel(s_tx); s_tx = NULL; return false; }
    }
    i2s_channel_enable(s_tx);
    silence(20);                            /* the codec takes its clock from BCLK: start it first */
    bool ok = codec(0x00, 0x80)             /* power on */
           && codec(0x01, 0xB5)             /* clocks for the DAC, from BCLK */
           && codec(0x02, 0x18)             /* x8: BCLK 32 fs -> 256 fs */
           && codec(0x0D, 0x01)             /* analog up */
           && codec(0x32, 0x00)             /* DAC volume at mute before anything is driven */
           && codec(0x12, 0x00)             /* DAC on */
           && codec(0x13, 0x10)             /* output driver on */
           && codec(0x37, 0x08);            /* no DAC equaliser */
    if (!ok) { ESP_LOGE(TAG, "ES8311 does not answer"); i2s_channel_disable(s_tx); return false; }
    silence(40);
    for (int v = 0x40; v < 0xBF; v += 0x20) { codec(0x32, (uint8_t)v); silence(4); }   /* a short ramp, not a step */
    codec(0x32, 0xBF);                      /* 0 dB; loudness is set in the samples */
    s_on = true;
    return true;
}

static void out_off(void)
{
    if (!s_on) return;
    silence(30);
    codec(0x32, 0x00);
    silence(10);
    codec(0x13, 0x00);                      /* driver off */
    codec(0x12, 0x02);                      /* DAC off */
    codec(0x0D, 0xFC);                      /* analog down */
    codec(0x00, 0x1F);
    i2s_channel_disable(s_tx);
    s_on = false;
}

/* ---- synthesis ---------------------------------------------------------------------- */

static void emit(const float *mono, int n, float peak)
{
    static int16_t pcm[BLOCK * 2];
    size_t w;
    for (int i = 0; i < n; i++) {
        float v = mono[i] * peak;
        if (v > 1) v = 1;
        if (v < -1) v = -1;
        pcm[2 * i] = pcm[2 * i + 1] = (int16_t)(v * 32000);
    }
    i2s_channel_write(s_tx, pcm, n * 4, &w, portMAX_DELAY);
}

/* The chime: E5, G#5, B5 rising, then E5, 140 ms apart; the last one rings.
 * Each note is an FM bell (carrier:modulator 1:3.5, index 2.5 falling to 0
 * over 400 ms, amplitude decay 450 ms) with a quiet octave partial. */
static float s_chime_hz[4] = { 659.26f, 830.61f, 987.77f, 659.26f };

static void play_chime(float peak)
{
    const int step = RATE * 140 / 1000, total = RATE * 1600 / 1000;
    static float buf[BLOCK];
    float ph[4] = { 0 }, pm[4] = { 0 }, po[4] = { 0 };
    for (int t = 0; t < total; t += BLOCK) {
        for (int i = 0; i < BLOCK; i++) {
            int s = t + i;
            float v = 0;
            for (int k = 0; k < 4; k++) {
                int a = s - k * step;
                if (a < 0) break;
                float sec = (float)a / RATE;
                float idx = sec < 0.4f ? 2.5f * (1 - sec / 0.4f) : 0;
                float env = expf(-sec / 0.45f) * (a < 96 ? a / 96.0f : 1);       /* 2 ms attack: no click */
                float w = 2 * (float)M_PI * s_chime_hz[k] / RATE;
                ph[k] += w; pm[k] += w * 3.5f; po[k] += w * 2;
                if (ph[k] > 2 * (float)M_PI) ph[k] -= 2 * (float)M_PI;
                if (pm[k] > 2 * (float)M_PI) pm[k] -= 2 * (float)M_PI;
                if (po[k] > 2 * (float)M_PI) po[k] -= 2 * (float)M_PI;
                v += env * (sinf(ph[k] + idx * sinf(pm[k])) + 0.15f * sinf(po[k]));
            }
            float tail = s > total - RATE / 10 ? (float)(total - s) / (RATE / 10) : 1;   /* fade the last 100 ms */
            buf[i] = v * 0.42f * tail;                                              /* four overlapping notes stay under 1 */
        }
        emit(buf, BLOCK, peak);
    }
}

/* The alarm burst: A5 C#6 E6, a gap, A6 A6; each pulse 120 ms on and 60 ms
 * off, the first five harmonics of a square wave (the 3 + 2 rhythm of the
 * IEC 60601-1-8 high-priority burst). Returns early when told to stop. */
static volatile bool s_stop;

static void play_burst(float peak)
{
    static const float hz[5] = { 880.0f, 1108.73f, 1318.51f, 1760.0f, 1760.0f };
    static float buf[BLOCK];
    for (int p = 0; p < 5 && !s_stop; p++) {
        const int on = RATE * 120 / 1000, edge = RATE * 5 / 1000;
        float ph = 0, w = 2 * (float)M_PI * hz[p] / RATE;
        for (int t = 0; t < on; t += BLOCK) {
            for (int i = 0; i < BLOCK; i++) {
                int s = t + i;
                float env = s < edge ? (float)s / edge : s > on - edge ? (float)(on - s) / edge : 1;
                if (env < 0) env = 0;
                ph += w;
                if (ph > 2 * (float)M_PI) ph -= 2 * (float)M_PI;
                float v = sinf(ph) + sinf(3 * ph) / 3 + sinf(5 * ph) / 5 + sinf(7 * ph) / 7 + sinf(9 * ph) / 9;
                buf[i] = v * 0.85f * env;
            }
            emit(buf, BLOCK, peak);
        }
        silence(p == 2 ? 250 : 60);
    }
}

/* ---- the task ----------------------------------------------------------------------- */

bool snd_quiet_now(void)
{
    if (!clock_synced() || s_quiet_from == s_quiet_to) return false;
    int h, m;
    clock_local_hm(&h, &m);
    return s_quiet_from < s_quiet_to ? (h >= s_quiet_from && h < s_quiet_to) : (h >= s_quiet_from || h < s_quiet_to);
}

static uint32_t ms_now(void) { return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS); }

static void snd_task(void *)
{
    uint32_t seq = 0, t0 = 0, next_burst = 0;
    bool alarming = false, chime_owed = false;
    for (;;) {
        int cmd = 0;
        if (xQueueReceive(s_q, &cmd, pdMS_TO_TICKS(alarming ? 20 : 100)) == pdTRUE) {
            s_stop = false;
            if (out_on()) {
                if (cmd == CMD_CHIME) play_chime(s_safe_pct * s_chime_pct / 10000.0f);
                else play_burst(s_safe_pct * s_alarm_pct / 10000.0f);
                out_off();
            }
            continue;
        }
        attn_t a;
        bool on = attn_get(&a);
        if (on && a.seq != seq) {                       /* something new */
            seq = a.seq;
            alarming = a.tier == ATTN_T0;
            chime_owed = false;
            t0 = next_burst = ms_now();
            if (a.tier == ATTN_T1) {
                if (snd_quiet_now()) chime_owed = true;  /* silent now; once, at the end of quiet hours, if still showing */
                else if (out_on()) { play_chime(s_safe_pct * s_chime_pct / 10000.0f); out_off(); }
            }
        }
        if (!on) { seq = 0; chime_owed = false; }
        if (chime_owed && !snd_quiet_now()) {
            chime_owed = false;
            if (out_on()) { play_chime(s_safe_pct * 20 / 10000.0f); out_off(); }
        }
        if (alarming && (!on || a.silenced || ms_now() - t0 > 10 * 60 * 1000)) {
            alarming = false;
            out_off();
        }
        /* bursts every 2.5 s for 30 s, then every 20 s; quiet hours and mute do not apply */
        if (alarming && (int32_t)(ms_now() - next_burst) >= 0) {
            uint32_t began = ms_now();
            s_stop = false;
            if (out_on()) play_burst(s_safe_pct * s_alarm_pct / 10000.0f);
            bool fast = ms_now() - t0 < 30000;
            next_burst = began + (fast ? 2500 : 20000);
            if (!fast) out_off();                         /* codec down between the slow bursts */
        }
    }
}

void snd_chime(void) { int c = CMD_CHIME; if (s_q) xQueueSend(s_q, &c, 0); }
void snd_alarm_test(void) { int c = CMD_ALARM_BURST; if (s_q) xQueueSend(s_q, &c, 0); }

void snd_start(void)
{
    int32_t v;
    if (kv_get_i32("snd_max", &v) && v >= 5 && v <= 100) s_safe_pct = (int)v;
    if (kv_get_i32("quiet", &v)) { s_quiet_from = (v >> 8) & 31; s_quiet_to = v & 31; }
    s_q = xQueueCreate(4, sizeof(int));
    xTaskCreatePinnedToCore(snd_task, "snd", 4096, NULL, tskIDLE_PRIORITY + 5, NULL, 1);
}

/* ---- Forth -------------------------------------------------------------------------- */

static void w_chime_test(void) { snd_chime(); }
static void w_alarm_test(void) { snd_alarm_test(); }
static void w_snd_max(void)                 /* snd-max! ( pct -- ) the "safe maximum", percent of full scale */
{
    int v = (int)forth_pop();
    if (v < 5 || v > 100) { con_printf("5..100\n"); return; }
    s_safe_pct = v;
    kv_set_i32("snd_max", v);
}
static void w_quiet(void)                   /* quiet! ( start-h end-h -- ) equal hours turn it off */
{
    int to = (int)forth_pop() % 24, from = (int)forth_pop() % 24;
    s_quiet_from = from; s_quiet_to = to;
    kv_set_i32("quiet", (from << 8) | to);
}
static void w_snd_dot(void)
{
    con_printf("sound: safe maximum %d%% of full scale; chime %d%%, alarm %d%% of that\n", s_safe_pct, s_chime_pct, s_alarm_pct);
    con_printf("quiet hours %02d:00-%02d:00%s\n", s_quiet_from, s_quiet_to, snd_quiet_now() ? " (now)" : "");
}

void snd_register_words(void)
{
    forth_register_word("chime-test", w_chime_test);
    forth_register_word("alarm-test", w_alarm_test);
    forth_register_word("snd-max!", w_snd_max);
    forth_register_word("quiet!", w_quiet);
    forth_register_word("snd.", w_snd_dot);
}
