/*
 * splash.cpp: the blueprint splash. Same timeline, palette and gear maths as
 * tools/splash_mock.py (keep them in step), drawn incrementally so that each
 * frame only touches the pixels that change:
 *
 *   ground fade   whole screen, ~6 frames
 *   grid          new rows of lines only
 *   plotter sweep newly revealed columns, plus the pen's old and new columns
 *   gear          its 50x50 box, through a small sprite
 *   texts         their own boxes
 *   exit          a wipe from the bottom (the mock's roll-up moves content;
 *                 the panel wipes, which needs no redraw)
 */
#include <math.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "hw.h"
#include "kbd.h"
#include "touch.h"
#include "splash.h"
#include "splash_logo.h"
#include "version.h"

static const char *TAG = "splash";

/* ---- palette (brief 12.3) ------------------------------------------------ */
static constexpr uint32_t BG = 0x05070A, GROUND = 0x0E2D68, GRID = 0x183F80, GRID_MAJOR = 0x215096;
static constexpr uint32_t INK[4] = { 0, 0x4670B8, 0x8DB4F0, 0xF4F7FF };
static constexpr uint32_t PEN = 0x7FE7FF;
static constexpr uint32_t TERM_BG = 0x04101F, TERM_FG = 0x9FD3FF, TERM_DIM = 0x5A82AA;
static constexpr uint32_t TERM_OK = 0x3CCB7F, TERM_BAD = 0xFF8A1F;

/* ---- timeline in ms (brief 12.1) ------------------------------------------ */
static constexpr int T_GROUND0 = 0, T_GROUND1 = 300;
static constexpr int T_GRID0 = 300, T_GRID1 = 650;
static constexpr int T_SWEEP0 = 650, T_SWEEP1 = 1650;
static constexpr int T_GEAR0 = 1650, T_GEAR1 = 2350;
static constexpr int T_NAME0 = 2350;
static constexpr int T_TITLE0 = 2750, T_TITLE1 = 3050;
static constexpr int T_MIN = 3000, T_MAX = 8000, T_EXIT = 400;
static constexpr int FRAME_MS = 50;

static constexpr int W = 320, H = 240, LOGO_X = 16, LOGO_Y = 34;
static constexpr int LW = SPLASH_LOGO_W, LH = SPLASH_LOGO_H;

/* ---- state shared with other tasks ---------------------------------------- */
struct LogLine { char label[24]; char status[16]; log_kind_t kind; };
static LogLine s_log[10];
static int s_nlog;
static volatile bool s_log_dirty, s_ready, s_running, s_done;
static SemaphoreHandle_t s_mx;

/* ---- helpers --------------------------------------------------------------- */
static inline float clamp01(float t) { return t < 0 ? 0 : t > 1 ? 1 : t; }
static inline float phase(int ms, int a, int b) { return clamp01((float)(ms - a) / (b - a)); }
static float ease_io(float t) { return 0.5f - 0.5f * cosf((float)M_PI * clamp01(t)); }
static float ease_out_back(float t, float k = 1.6f)
{
    t = clamp01(t) - 1;
    return 1 + (k + 1) * t * t * t + k * t * t;
}
static uint32_t mix(uint32_t a, uint32_t b, float t)
{
    t = clamp01(t);
    uint32_t o = 0;
    for (int s = 0; s <= 16; s += 8) {
        int ca = (a >> s) & 255, cb = (b >> s) & 255;
        o |= (uint32_t)(ca + (cb - ca) * t + 0.5f) << s;
    }
    return o;
}
static inline uint16_t c565(uint32_t rgb)
{
    return lgfx::color565(rgb >> 16, (rgb >> 8) & 255, rgb & 255);
}

static inline int logo_level(int x, int y)
{
    if ((unsigned)x >= LW || (unsigned)y >= LH) return 0;
    return (splash_logo_2bpp[y * SPLASH_LOGO_STRIDE + (x >> 2)] >> (6 - 2 * (x & 3))) & 3;
}

/* blueprint background colour at a screen pixel, once the grid is drawn */
static uint32_t bg_at(int x, int y, int grid_ymax)
{
    bool hl = y >= 8 && (y - 8) % 16 == 0 && y < grid_ymax;
    bool vl = x >= 8 && (x - 8) % 16 == 0 && y < grid_ymax;
    if (!hl && !vl) return GROUND;
    if ((hl && (y - 8) % 64 == 0) || (vl && (x - 8) % 64 == 0)) return GRID_MAJOR;
    return GRID;
}

/* fill a rectangle with ground and put the grid lines back */
static void fill_bg(int x0, int y0, int w, int h)
{
    g_ext.fillRect(x0, y0, w, h, c565(GROUND));
    for (int y = y0; y < y0 + h; y++)
        if (y >= 8 && (y - 8) % 16 == 0) g_ext.drawFastHLine(x0, y, w, c565((y - 8) % 64 ? GRID : GRID_MAJOR));
    for (int x = x0; x < x0 + w; x++)
        if (x >= 8 && (x - 8) % 16 == 0) g_ext.drawFastVLine(x, y0, h, c565((x - 8) % 64 ? GRID : GRID_MAJOR));
}

/* ---- the gear --------------------------------------------------------------- */
/* Polar lookup for the gear's box, 2x2 subsamples per pixel: radius in 1/8 px
 * and angle in 1/65536 turns. 52x52x4x3 = 32 KB while the splash runs, freed after
 * (BOOT-5). Allocated before WiFi or BLE exist, when RAM is plentiful. */
static constexpr int GB = 2 * ((SPLASH_GEAR_R_TIP10 + 9) / 10) + 4;   /* box side */
struct __attribute__((packed)) Polar { uint8_t r8; uint16_t th; };   /* 3 bytes */
static Polar *s_polar;
static int s_gx0, s_gy0;   /* box origin in logo pixels */

static void gear_prepare(void)
{
    float cx = SPLASH_GEAR_CX10 / 10.0f, cy = SPLASH_GEAR_CY10 / 10.0f;
    s_gx0 = (int)floorf(cx) - GB / 2;
    s_gy0 = (int)floorf(cy) - GB / 2;
    s_polar = (Polar *)heap_caps_malloc(sizeof(Polar) * GB * GB * 4, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s_polar) { ESP_LOGW(TAG, "no RAM for the gear table; the gear stays still"); return; }
    for (int y = 0; y < GB; y++)
        for (int x = 0; x < GB; x++)
            for (int s = 0; s < 4; s++) {
                float dx = s_gx0 + x + 0.25f + 0.5f * (s & 1) - cx;
                float dy = s_gy0 + y + 0.25f + 0.5f * (s >> 1) - cy;
                float r = sqrtf(dx * dx + dy * dy);
                float th = atan2f(dy, dx);
                if (th < 0) th += 2 * (float)M_PI;
                Polar &p = s_polar[(y * GB + x) * 4 + s];
                p.r8 = (uint8_t)fminf(255.0f, r * 8);
                p.th = (uint16_t)(th / (2 * (float)M_PI) * 65536.0f);
            }
}

static int gear_level(const Polar *ps, uint16_t a16)
{
    static constexpr int R_TIP = SPLASH_GEAR_R_TIP10 * 8 / 10, R_ROOT = SPLASH_GEAR_R_ROOT10 * 8 / 10;
    static constexpr int R_SO = SPLASH_GEAR_R_SLOT_OUT10 * 8 / 10, R_SI = SPLASH_GEAR_R_SLOT_IN10 * 8 / 10;
    static constexpr int R_HUB = SPLASH_GEAR_R_HUB10 * 8 / 10;
    static constexpr int PERIOD = 65536 / SPLASH_GEAR_TEETH, TOOTH = PERIOD * 52 / 100;
    static constexpr int HALF = SPLASH_GEAR_SPOKE_HALF_DEG * 65536 / 360;
    int hit = 0;
    for (int s = 0; s < 4; s++) {
        int r = ps[s].r8;
        if (r < R_HUB || r > R_TIP) continue;
        uint16_t th = (uint16_t)(ps[s].th - a16);
        if (r > R_ROOT && (th % PERIOD) > TOOTH) continue;
        if (r > R_SI && r < R_SO) {
            int k = (uint16_t)(th - 8192) % 16384;
            if ((k < 16384 - k ? k : 16384 - k) > HALF) continue;
        }
        hit++;
    }
    return hit == 0 ? 0 : hit == 1 ? 1 : hit == 2 ? 2 : 3;
}

static float gear_angle(int ms, int ready_ms)
{
    if (ms < T_GEAR0) return -120.0f;
    if (ms < T_GEAR1) return -120.0f + 120.0f * ease_out_back(phase(ms, T_GEAR0, T_GEAR1));
    int t = (ready_ms > 0 && ms > ready_ms) ? ready_ms : ms;
    int steps = (t - T_GEAR1) / 500;
    float frac = clamp01(((t - T_GEAR1) % 500) / 120.0f);
    if (ready_ms > 0 && ms > ready_ms) frac = 1;
    return (steps + ease_io(frac)) * 22.5f;
}

static void draw_gear(LGFX_Sprite &spr, int ms, int ready_ms, int grid_ymax, int reveal)
{
    float fade = clamp01((ms - (T_GEAR0 - 200)) / 200.0f);
    float a = gear_angle(ms, ready_ms);
    uint16_t a16 = (uint16_t)(int32_t)(a / 360.0f * 65536.0f);
    uint32_t ink[4] = { 0, mix(GROUND, INK[1], fade), mix(GROUND, INK[2], fade), mix(GROUND, INK[3], fade) };
    for (int y = 0; y < GB; y++)
        for (int x = 0; x < GB; x++) {
            int lx = s_gx0 + x, ly = s_gy0 + y, sx = LOGO_X + lx, sy = LOGO_Y + ly;
            uint32_t c = bg_at(sx, sy, grid_ymax);
            int l = lx < reveal ? logo_level(lx, ly) : 0;
            if (l) c = INK[l];
            if (s_polar) {
                int g = gear_level(&s_polar[(y * GB + x) * 4], a16);
                if (g) c = ink[g];
            }
            spr.drawPixel(x, y, c565(c));
        }
    spr.pushSprite(&g_ext, LOGO_X + s_gx0, LOGO_Y + s_gy0);
}

/* ---- the external panel ------------------------------------------------------ */
/* Columns x0 .. x0+w-1, rows y0 .. y1, pushed as blocks. A logo column is
 * drawn when it lies left of logo_limit (in logo coordinates). One pixel at a
 * time is far too slow here: each writePixel is several SPI transactions, and
 * the sweep's 26 000 of them took seconds and starved the rest of the
 * timeline (bench, 2026-12-19). */
static void ext_block(int x0, int w, int y0, int y1, int grid_ymax, int logo_limit)
{
    static constexpr int BW = 16, BH = 112;
    static lgfx::rgb565_t buf[BW * BH];
    if (x0 < 0) { w += x0; x0 = 0; }
    if (x0 + w > W) w = W - x0;
    if (y0 < 0) y0 = 0;
    if (y1 >= H) y1 = H - 1;
    int h = y1 - y0 + 1;
    if (w <= 0 || h <= 0 || h > BH) return;
    for (int bx = 0; bx < w; bx += BW) {
        int bw = w - bx < BW ? w - bx : BW;
        for (int yy = 0; yy < h; yy++)
            for (int xx = 0; xx < bw; xx++) {
                int x = x0 + bx + xx, y = y0 + yy;
                uint32_t c = bg_at(x, y, grid_ymax);
                int l = (x - LOGO_X) < logo_limit ? logo_level(x - LOGO_X, y - LOGO_Y) : 0;
                if (l) c = INK[l];
                buf[yy * bw + xx] = lgfx::rgb565_t(c565(c));
            }
        g_ext.pushImage(x0 + bx, y0, bw, h, buf);
    }
}

static const char NAME[] = "IoTone, Inc.";

static void draw_texts(int ms, int ready_ms)
{
    const int ydim = LOGO_Y + LH + 10;
    /* dimension line */
    if (ms >= T_SWEEP1 && ms < T_SWEEP1 + 400) {
        uint16_t c = c565(mix(GROUND, INK[1], (ms - T_SWEEP1) / 300.0f));
        g_ext.drawFastHLine(LOGO_X, ydim, LW, c);
        for (int s = 0; s < 2; s++) {
            int xe = s ? LOGO_X + LW : LOGO_X, d = s ? -6 : 6;
            g_ext.drawFastVLine(xe, ydim - 4, 9, c);
            g_ext.fillTriangle(xe, ydim, xe + d, ydim - 2, xe + d, ydim + 2, c);
        }
    }
    /* company name types in, then the cursor blinks until ready */
    if (ms >= T_NAME0) {
        int n = 1 + (ms - T_NAME0) / 30;
        if (n > (int)sizeof NAME - 1) n = sizeof NAME - 1;
        g_ext.setFont(&fonts::FreeMonoBold9pt7b);
        int tw = g_ext.textWidth(NAME);
        int x0 = (W - tw) / 2;
        fill_bg(x0 - 6, ydim - 9, tw + 12 + 8, 19);
        char buf[sizeof NAME];
        memcpy(buf, NAME, n);
        buf[n] = 0;
        g_ext.setTextColor(c565(INK[3]));
        g_ext.setTextDatum(textdatum_t::middle_left);
        g_ext.drawString(buf, x0, ydim);
        bool typing = n < (int)sizeof NAME - 1;
        bool blink_on = ((ms / 500) % 2) == 0 && !(ready_ms > 0);
        if (typing || blink_on) {
            int cx = x0 + g_ext.textWidth(buf) + 1;
            g_ext.fillRect(cx, ydim - 6, 7, 13, c565(PEN));
        }
    }
    /* title and corners */
    if (ms >= T_TITLE0 && ms <= T_TITLE1 + FRAME_MS) {
        float t = phase(ms, T_TITLE0, T_TITLE1);
        int dy = (int)lroundf(6 * (1 - ease_io(t)));
        fill_bg(0, 160, W, 46);
        g_ext.setFont(&fonts::efontJA_24);
        g_ext.setTextDatum(textdatum_t::top_center);
        g_ext.setTextColor(c565(mix(GROUND, INK[3], t)));
        g_ext.drawString("天気時計", W / 2, 170 + dy);
        g_ext.setFont(&fonts::Font0);
        g_ext.setTextColor(c565(mix(GROUND, INK[1], t)));
        g_ext.setTextDatum(textdatum_t::bottom_left);
        g_ext.drawString("tenki-dokei", 10, 234);
        g_ext.setTextDatum(textdatum_t::bottom_right);
        g_ext.drawString("v" TENKI_VERSION, W - 10, 234);
    }
}

/* ---- the internal panel: boot log ---------------------------------------------- */
static void draw_log(int ms, bool force)
{
    static int last_blink = -1;
    int blink = (ms / 500) % 2;
    if (!force && !s_log_dirty && blink == last_blink) return;
    last_blink = blink;
    LGFX_Device &d = g_int;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_log_dirty = false;
    if (force) {
        d.fillScreen(c565(TERM_BG));
        d.fillRect(0, 0, 240, 16, c565(GROUND));
        d.setFont(&fonts::Font0);
        d.setTextDatum(textdatum_t::middle_left);
        d.setTextColor(c565(INK[3]), c565(GROUND));
        d.drawString("IoTone, Inc.", 6, 8);
        d.setFont(&fonts::efontJA_12);
        d.setTextDatum(textdatum_t::middle_right);
        d.setTextColor(c565(INK[2]), c565(GROUND));
        d.drawString("天気時計 v" TENKI_VERSION, 234, 8);
        d.setFont(&fonts::Font0);
        d.setTextDatum(textdatum_t::bottom_left);
        d.setTextColor(c565(TERM_DIM), c565(TERM_BG));
        d.drawString("hold G0: pair   Fn+`: ok>", 6, 133);
    }
    d.setFont(&fonts::Font0);
    d.setTextDatum(textdatum_t::top_left);
    int y = 20;
    for (int i = 0; i < s_nlog; i++, y += 11) {
        const LogLine &L = s_log[i];
        d.fillRect(0, y, 240, 10, c565(TERM_BG));
        if (L.kind == LOG_INFO) {
            d.setTextColor(c565(TERM_DIM), c565(TERM_BG));
            d.drawString(L.label, 6, y);
            continue;
        }
        char line[64];
        int dots = 26 - (int)strlen(L.label);
        if (dots < 2) dots = 2;
        snprintf(line, sizeof line, "%.23s%.*s", L.label, dots, "..........................");
        d.setTextColor(c565(TERM_FG), c565(TERM_BG));
        d.drawString(line, 6, y);
        uint32_t sc = L.kind == LOG_OK ? TERM_OK : L.kind == LOG_FAIL ? TERM_BAD : PEN;
        d.setTextColor(c565(sc), c565(TERM_BG));
        d.drawString(L.status, 6 + 6 * ((int)strlen(line) + 1), y);
    }
    xSemaphoreGive(s_mx);
    d.fillRect(6, y + 1, 6, 8, c565(blink ? TERM_BG : TERM_FG));
}

/* ---- the task ------------------------------------------------------------------- */
static void splash_task(void *)
{
    const int64_t t0 = esp_timer_get_time();
    gear_prepare();
    LGFX_Sprite spr(&g_ext);
    spr.setColorDepth(16);
    bool have_spr = spr.createSprite(GB, GB) != nullptr;

    int grid_drawn = 0;       /* rows of grid drawn so far */
    int reveal = 0;           /* logo columns drawn so far */
    int pen_x = -1;
    int ready_ms = -1;
    bool skipped = false;
    { GfxLock lock; draw_log(0, true); }

    for (;;) {
        int ms = (int)((esp_timer_get_time() - t0) / 1000);
        gfx_lock();

        /* skip: any key, G0 or a tap (BOOT-3) */
        touch_t tp;
        if (kbd_event() || g0_down() || touch_read(&tp)) skipped = true;
        if (s_ready && ready_ms < 0) ready_ms = ms < T_TITLE1 ? T_TITLE1 : ms;
        bool done = skipped || ms >= T_MAX || (ready_ms > 0 && ms >= T_MIN && ms >= ready_ms + 300);
        if (done) { gfx_unlock(); break; }

        g_ext.startWrite();
        /* ground */
        if (ms <= T_GROUND1 + FRAME_MS)
            g_ext.fillScreen(c565(mix(BG, GROUND, phase(ms, T_GROUND0, T_GROUND1))));
        /* grid, top to bottom */
        if (ms >= T_GRID0 && grid_drawn < H) {
            int ymax = (int)(H * phase(ms, T_GRID0, T_GRID1));
            for (int y = 8; y < ymax; y += 16)
                if (y >= grid_drawn) g_ext.drawFastHLine(0, y, W, c565((y - 8) % 64 ? GRID : GRID_MAJOR));
            for (int x = 8; x < W; x += 16)
                if (ymax > grid_drawn)
                    g_ext.drawFastVLine(x, grid_drawn, ymax - grid_drawn, c565((x - 8) % 64 ? GRID : GRID_MAJOR));
            grid_drawn = ymax;
        }
        /* plotter sweep */
        if (ms >= T_SWEEP0 && reveal < LW) {
            int nr = ms >= T_SWEEP1 ? LW : (int)(LW * ease_io(phase(ms, T_SWEEP0, T_SWEEP1)));
            if (pen_x >= 0)                                 /* erase the old pen */
                ext_block(pen_x - 3, 7, LOGO_Y - 10, LOGO_Y + LH + 7, grid_drawn, nr);
            ext_block(LOGO_X + reveal, nr - reveal, LOGO_Y, LOGO_Y + LH - 1, grid_drawn, LW);
            reveal = nr;
            if (reveal < LW) {
                pen_x = LOGO_X + reveal;
                g_ext.drawFastVLine(pen_x, LOGO_Y - 6, LH + 12, c565(PEN));
                g_ext.drawFastVLine(pen_x + 1, LOGO_Y - 6, LH + 12, c565(PEN));
                g_ext.drawCircle(pen_x, LOGO_Y - 6, 3, c565(PEN));
            } else {
                pen_x = -1;
            }
        }
        /* gear */
        if (have_spr && ms >= T_GEAR0 - 200) draw_gear(spr, ms, ready_ms, grid_drawn, reveal);
        draw_texts(ms, ready_ms);
        g_ext.endWrite();

        draw_log(ms, false);
        gfx_unlock();
        int next = FRAME_MS - (int)((esp_timer_get_time() - t0) / 1000 - ms);
        vTaskDelay(pdMS_TO_TICKS(next > 5 ? next : 5));
    }

    /* exit: wipe from the bottom up (BOOT-3); the face draws after this */
    int64_t e0 = esp_timer_get_time();
    int y_done = H;
    for (;;) {
        float t = clamp01((esp_timer_get_time() - e0) / 1000.0f / T_EXIT);
        int y = H - (int)(H * ease_io(t));
        if (y < y_done) { GfxLock lock; g_ext.fillRect(0, y, W, y_done - y, c565(BG)); y_done = y; }
        if (t >= 1) break;
        vTaskDelay(pdMS_TO_TICKS(16));
    }
    { GfxLock lock; if (have_spr) spr.deleteSprite(); }
    free(s_polar);
    s_polar = nullptr;
    ESP_LOGI(TAG, "done%s", skipped ? " (skipped)" : "");
    s_running = false;
    s_done = true;
    vTaskDelete(nullptr);
}

extern "C" void splash_start(void)
{
    if (!s_mx) s_mx = xSemaphoreCreateMutex();
    s_running = true;
    s_done = false;
    xTaskCreatePinnedToCore(splash_task, "splash", 6144, nullptr, 4, nullptr, 1);
}

extern "C" void splash_log(const char *label, const char *status, log_kind_t kind)
{
    if (!s_mx) s_mx = xSemaphoreCreateMutex();
    xSemaphoreTake(s_mx, portMAX_DELAY);
    int i = 0;
    while (i < s_nlog && strcmp(s_log[i].label, label) != 0) i++;
    if (i == s_nlog && s_nlog < (int)(sizeof s_log / sizeof s_log[0])) s_nlog++;
    if (i < s_nlog) {
        strlcpy(s_log[i].label, label, sizeof s_log[i].label);
        strlcpy(s_log[i].status, status ? status : "", sizeof s_log[i].status);
        s_log[i].kind = kind;
        s_log_dirty = true;
    }
    xSemaphoreGive(s_mx);
}

extern "C" void splash_ready(void) { s_ready = true; }

extern "C" void splash_wait_done(void)
{
    while (!s_done) vTaskDelay(pdMS_TO_TICKS(20));
}

extern "C" bool splash_running(void) { return s_running; }
