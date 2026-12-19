/*
 * words.cpp: the P0 Forth vocabulary and the bench screen.
 *
 * P0 (FSD section 12) is bring-up: both panels, backlights, SD, touch, the
 * keyboard's raw events, and a few drawing words so layouts can be tried at
 * ok>. The full drawing vocabulary (FSD 9.1) arrives in P1.
 *
 *   >ext >int        ( -- )            select the panel the next words draw on
 *   bl! bl@          ( pct -- ) ( -- pct )   backlight of the selected panel
 *   rgb              ( r g b -- c )    RGB565 colour
 *   cls              ( c -- )          fill the selected panel
 *   fill             ( x y w h c -- )
 *   text             ( c-addr u x y c -- )   Font0 x2, UTF-8 not yet
 *   test-pattern     ( -- )            colour bars on the selected panel
 *   bench            ( -- )            the P0 test screens (colour bars, touch dots, key log)
 *   face             ( -- )            back to the clock face
 *   key-ev           ( -- code|0 )     next raw TCA8418 event (bit 7 = press)
 *   g0?              ( -- flag )
 *   touch-ev         ( -- x y z flag )
 *   touch-raw        ( -- )            print raw x, y, z for calibration
 *   touch-cal!       ( xmin xmax ymin ymax -- )
 *   ext-rot!         ( n -- )          0..7, Diana's MADCTL table
 *   ext-mhz!         ( n -- )          external panel write clock
 *   ext-rd           ( cmd idx -- x )  read 4 bytes after a command, skipping idx bytes
 *   sd-ls            ( -- )            list /sd
 *   hw.              ( -- )            what came up
 *   heap.            ( -- )
 *   splash           ( -- )            play the splash again
 */
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "forth_core.h"
#include "console.h"
#include "hw.h"
#include "kbd.h"
#include "touch.h"
#include "splash.h"
#include "version.h"
#include "words.h"
#include "face.h"

static bool s_target_ext = true;
static volatile bool s_user_draw;      /* a Forth word drew: the bench screen stands back */
static QueueHandle_t s_keys;

static LGFX_Device &tgt(void) { return s_target_ext ? g_ext : (LGFX_Device &)g_int; }

/* ---- bench screen ---------------------------------------------------------- */

static void pattern(LGFX_Device &d)
{
    static const uint32_t bars[] = { 0xFFFFFF, 0xFFFF00, 0x00FFFF, 0x00FF00, 0xFF00FF, 0xFF0000, 0x0000FF };
    int w = d.width(), h = d.height(), bw = (w + 6) / 7;
    d.startWrite();
    d.fillScreen(TFT_BLACK);
    for (int i = 0; i < 7; i++)
        d.fillRect(i * bw, 0, bw, h * 2 / 3, lgfx::color565(bars[i] >> 16, (bars[i] >> 8) & 255, bars[i] & 255));
    for (int i = 0; i < 16; i++) {
        uint8_t g = i * 17;
        d.fillRect(i * w / 16, h * 2 / 3, w / 16 + 1, h / 9, lgfx::color565(g, g, g));
    }
    d.drawRect(0, 0, w, h, TFT_WHITE);
    d.setFont(&fonts::Font0);
    d.setTextColor(TFT_WHITE, TFT_BLACK);
    d.setTextDatum(textdatum_t::bottom_left);
    char buf[48];
    snprintf(buf, sizeof buf, "%dx%d rot %d", w, h, d.getRotation());
    d.drawString(buf, 4, h - 4);
    d.endWrite();
}

static volatile bool s_bench;          /* the bench screen has the panels */
static bool s_bench_fresh;

static bool s_splash_replay;            /* the splash word is playing: the face returns when it ends */

bool words_face_paused(void)
{
    if (s_splash_replay && !splash_running()) { s_splash_replay = false; s_user_draw = false; }
    return s_bench || s_user_draw;
}
void words_key_push(uint8_t k) { if (s_keys) xQueueSend(s_keys, &k, 0); }

/* One pass of the bench screen; the face task calls it every 25 ms or so
 * while the bench is up, with the key event it just read (or 0). */
void bench_step(uint8_t k)
{
    static char line[64];
    static uint8_t last_key;
    static touch_t last_t;
    static int tick;
    if (!s_bench) return;
    if (s_bench_fresh) { s_bench_fresh = false; pattern(g_ext); g_int.fillScreen(TFT_BLACK); tick = 0; }
    if (k) last_key = k;
    touch_t t;
    bool down = touch_read(&t);
    /* Bench log on the console: every key event and the start of each touch. */
    if (k) con_printf("[key %3u %-5s %s]\n", k & 0x7F, kbd_name(k & 0x7F), (k & 0x80) ? "down" : "up");
    if (down && !last_t.down)
        con_printf("[tap x %3d y %3d raw %4u %4u z %4u z1 %4u z2 %4u]\n", t.x, t.y, t.rx, t.ry, t.z, t.z1, t.z2);
    if (down) g_ext.fillCircle(t.x, t.y, 2, TFT_RED);
    if (k || down != last_t.down || (down && (t.x != last_t.x || t.y != last_t.y)) || tick % 20 == 0) {
        LGFX_Device &d = g_int;
        d.startWrite();
        d.setFont(&fonts::Font0);
        d.setTextDatum(textdatum_t::top_left);
        d.setTextColor(TFT_WHITE, TFT_BLACK);
        d.drawString("tenki-dokei bench (type: face)", 4, 4);
        d.setTextColor(0x9EFFU, TFT_BLACK);
        snprintf(line, sizeof line, "key  %3u %s %-12s", last_key & 0x7F, (last_key & 0x80) ? "down" : "up  ", last_key ? kbd_name(last_key & 0x7F) : "");
        d.drawString(line, 4, 22);
        snprintf(line, sizeof line, "touch %s x%3d y%3d z%4u   ", down ? "on " : "off", t.x, t.y, t.z);
        d.drawString(line, 4, 34);
        snprintf(line, sizeof line, "raw  x%4u y%4u          ", t.rx, t.ry);
        d.drawString(line, 4, 46);
        snprintf(line, sizeof line, "G0   %s   ", g0_down() ? "down" : "up");
        d.drawString(line, 4, 58);
        snprintf(line, sizeof line, "SD   %s %lu MB   ext pm 0x%02x", g_hw.sd_ok ? "ok" : "--", (unsigned long)g_hw.sd_mb, g_hw.ext_pm);
        d.drawString(line, 4, 76);
        snprintf(line, sizeof line, "heap %u free, %u largest   ", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        d.drawString(line, 4, 88);
        d.endWrite();
    }
    last_t = t;
    tick++;
}

/* ---- words --------------------------------------------------------------------- */

static void w_ext(void) { s_target_ext = true; }
static void w_int(void) { s_target_ext = false; }
static void w_bl_store(void) { GfxLock lock; hw_backlight(s_target_ext, (int)forth_pop()); }
static void w_bl_fetch(void) { forth_push(hw_backlight_get(s_target_ext)); }
static void w_rgb(void)
{
    int b = (int)forth_pop(), g = (int)forth_pop(), r = (int)forth_pop();
    forth_push(lgfx::color565(r, g, b));
}
static void w_cls(void) { GfxLock lock; s_user_draw = true; tgt().fillScreen((uint16_t)forth_pop()); }
static void w_fill(void)
{ GfxLock lock;
    uint16_t c = (uint16_t)forth_pop();
    int h = (int)forth_pop(), w = (int)forth_pop(), y = (int)forth_pop(), x = (int)forth_pop();
    s_user_draw = true;
    tgt().fillRect(x, y, w, h, c);
}
static void w_text(void)
{ GfxLock lock;
    uint16_t c = (uint16_t)forth_pop();
    int y = (int)forth_pop(), x = (int)forth_pop();
    int u = (int)forth_pop();
    const char *a = (const char *)forth_pop();
    char buf[96];
    if (u < 0) u = 0;
    if (u > (int)sizeof buf - 1) u = sizeof buf - 1;
    memcpy(buf, a, u);
    buf[u] = 0;
    s_user_draw = true;
    LGFX_Device &d = tgt();
    d.setFont(&fonts::Font0);
    d.setTextSize(2);
    d.setTextDatum(textdatum_t::top_left);
    d.setTextColor(c);
    d.drawString(buf, x, y);
    d.setTextSize(1);
}
static void w_pattern(void) { GfxLock lock; s_user_draw = true; pattern(tgt()); }
static void w_key_ev(void)
{
    uint8_t k = 0;
    forth_push(s_keys && xQueueReceive(s_keys, &k, 0) == pdTRUE ? k : 0);
}
static void w_g0(void) { forth_push(g0_down() ? -1 : 0); }
static void w_touch_ev(void)
{
    touch_t t;
    bool d = touch_read(&t);
    forth_push(t.x);
    forth_push(t.y);
    forth_push(t.z);
    forth_push(d ? -1 : 0);
}
static void w_touch_raw(void)
{
    touch_t t;
    bool d = touch_read(&t);
    con_printf("touch %s raw x %u y %u z %u -> x %d y %d\n", d ? "down" : "up", t.rx, t.ry, t.z, t.x, t.y);
}
static void w_touch_cal(void)
{
    int ymax = (int)forth_pop(), ymin = (int)forth_pop(), xmax = (int)forth_pop(), xmin = (int)forth_pop();
    touch_set_cal(xmin, xmax, ymin, ymax);
}
static void w_ext_rot(void) { GfxLock lock; hw_ext_set_rotation((int)forth_pop()); }
static void w_ext_rd(void)
{ GfxLock lock;
    int idx = (int)forth_pop(), cmd = (int)forth_pop();
    g_ext.startWrite();
    uint32_t v = g_ext.getPanel()->readCommand((uint8_t)cmd, (uint8_t)idx, 4);
    g_ext.endWrite();
    forth_push((int32_t)v);
}
/* px@ ( x y -- rgb565 ) read one pixel back from the selected panel: lets the
 * bench check what is really on the glass. */
static void w_px_fetch(void)
{ GfxLock lock;
    int y = (int)forth_pop(), x = (int)forth_pop();
    forth_push(tgt().readPixel(x, y));
}
static void w_ext_mhz(void) { GfxLock lock; hw_ext_set_clock((uint32_t)forth_pop() * 1000000u); }
static void w_sd_ls(void)
{
    DIR *d = opendir("/sd");
    if (!d) { con_print("no SD card\n"); return; }
    struct dirent *e;
    while ((e = readdir(d)) != nullptr) con_printf("%s%s\n", e->d_name, e->d_type == DT_DIR ? "/" : "");
    closedir(d);
}
static void w_hw(void)
{
    con_printf("tenki-dokei %s\n", TENKI_VERSION);
    con_printf("internal panel %s (board %d)\n", g_hw.int_ok ? "ok" : "FAIL", (int)g_int.getBoard());
    con_printf("external panel %s, power mode 0x%02x%s\n", g_hw.ext_ok ? "ok" : "FAIL", g_hw.ext_pm,
               EXT_PM_OK(g_hw.ext_pm) ? "" : " (expected 0x9C: is MISO on module pin 9?)");
    con_printf("SD card %s %lu MB\n", g_hw.sd_ok ? "ok" : "none", (unsigned long)g_hw.sd_mb);
    con_printf("touch %s, keyboard %s\n", g_hw.touch_ok ? "ok" : "FAIL", g_hw.kbd_ok ? "ok" : "not answering");
}
static void w_heap(void)
{
    con_printf("heap %u free, %u largest, forth %d used %d free\n",
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), forth_heap_used(), forth_heap_free());
}
static void w_splash(void)
{ GfxLock lock;
    if (splash_running()) return;
    s_user_draw = true;
    s_splash_replay = true;
    splash_start();
    splash_ready();
}

/* bench ( -- ) the P0 test screens; face ( -- ) back to the clock */
static void w_bench(void) { s_bench_fresh = true; s_bench = true; }
static void w_face(void)  { s_bench = false; s_user_draw = false; face_invalidate(); }

void words_register(void)
{
    s_keys = xQueueCreate(16, 1);
    forth_register_word(">ext", w_ext);
    forth_register_word(">int", w_int);
    forth_register_word("bl!", w_bl_store);
    forth_register_word("bl@", w_bl_fetch);
    forth_register_word("rgb", w_rgb);
    forth_register_word("cls", w_cls);
    forth_register_word("fill", w_fill);
    forth_register_word("text", w_text);
    forth_register_word("test-pattern", w_pattern);
    forth_register_word("key-ev", w_key_ev);
    forth_register_word("g0?", w_g0);
    forth_register_word("touch-ev", w_touch_ev);
    forth_register_word("touch-raw", w_touch_raw);
    forth_register_word("touch-cal!", w_touch_cal);
    forth_register_word("ext-rot!", w_ext_rot);
    forth_register_word("ext-mhz!", w_ext_mhz);
    forth_register_word("ext-rd", w_ext_rd);
    forth_register_word("px@", w_px_fetch);
    forth_register_word("sd-ls", w_sd_ls);
    forth_register_word("hw.", w_hw);
    forth_register_word("heap.", w_heap);
    forth_register_word("splash", w_splash);
    forth_register_word("bench", w_bench);
    forth_register_word("face", w_face);
}

