/*
 * face.cpp: the Platform face and the Now page. See face.h.
 */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hw.h"
#include "kbd.h"
#include "net_words.h"
#include "wx.h"
#include "alerts.h"
#include "attn.h"
#include "quake.h"
#include "touch.h"
#include "words.h"
#include "face.h"

/* UI brief §3.1 */
static constexpr uint16_t rgb(uint32_t c) { return lgfx::color565((c >> 16) & 255, (c >> 8) & 255, c & 255); }
static const uint16_t C_BG = rgb(0x05070A), C_INK = rgb(0xE8EDF2), C_DIM = rgb(0x7C8794), C_RULE = rgb(0x1C232B),
                      C_OBS = rgb(0x2BB3A3), C_FC = rgb(0x4C8DF6), C_OK = rgb(0x3CCB7F), C_WARN = rgb(0xFF8A1F),
                      C_ADV = rgb(0xF2C230), C_EMERG = rgb(0xE5243B);

static volatile bool s_dirty = true;
void face_invalidate(void) { s_dirty = true; }

/* ---- segment digits (brief §3.2) -------------------------------------------------- */

/* Segments a..g as bits 0..6. */
static const uint8_t SEG[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F };

/* One digit in a w x h box; d < 0 draws a blank. Pill-shaped segments,
 * thickness t, a gap g between neighbours. */
static void draw_digit(LGFX_Device &d, int x, int y, int w, int h, int digit, uint16_t col)
{
    const int t = h * 18 / 100, g = 2, r = t / 2;
    const int vh = (h - t) / 2 - 2 * g;              /* length of a vertical segment */
    d.fillRect(x, y, w, h, C_BG);
    if (digit < 0) return;
    uint8_t s = SEG[digit];
    const int hx = x + r + g, hw_ = w - 2 * (r + g);
    if (s & 0x01) d.fillRoundRect(hx, y, hw_, t, r, col);                         /* a top */
    if (s & 0x40) d.fillRoundRect(hx, y + (h - t) / 2, hw_, t, r, col);           /* g middle */
    if (s & 0x08) d.fillRoundRect(hx, y + h - t, hw_, t, r, col);                 /* d bottom */
    const int y1 = y + r + g, y2 = y + (h - t) / 2 + r + g;
    if (s & 0x20) d.fillRoundRect(x, y1, t, vh, r, col);                          /* f upper left */
    if (s & 0x02) d.fillRoundRect(x + w - t, y1, t, vh, r, col);                  /* b upper right */
    if (s & 0x10) d.fillRoundRect(x, y2, t, vh, r, col);                          /* e lower left */
    if (s & 0x04) d.fillRoundRect(x + w - t, y2, t, vh, r, col);                  /* c lower right */
}

/* ---- alert levels (brief §3.1, FSD §6.2) ------------------------------------------------ */

static uint16_t level_colour(int level)
{
    return level >= 50 ? C_EMERG : level >= 30 ? C_WARN : level >= 20 ? C_ADV : C_RULE;
}
/* The badge letter: 注意報, 警報, 危険警報, 特別警報. */
static const char *level_badge(int level)
{
    return level >= 50 ? "特" : level >= 40 ? "危" : level >= 30 ? "警" : "注";
}

/* ---- external: Platform ------------------------------------------------------------ */

#define DIG_H   110
#define DIG_W   62
#define DIG_Y   28
#define COLON_W 22
static const int DIG_X[4] = { 11, 11 + DIG_W + 8, 11 + 2 * DIG_W + 8 + 6 + COLON_W + 6, 11 + 3 * DIG_W + 16 + 6 + COLON_W + 6 };
#define COLON_X (11 + 2 * DIG_W + 8 + 6)
#define RAIL_Y  146
#define ROW1_Y  156
#define ROW2_Y  190
#define ROW_H   34

static void badge(LGFX_Device &d, int y, uint16_t col, const char *ch)
{
    d.fillRoundRect(12, y + 4, 26, 26, 5, col);
    d.setFont(&fonts::efontJA_16);
    d.setTextDatum(textdatum_t::middle_center);
    d.setTextColor(C_BG);
    d.drawString(ch, 12 + 13, y + 4 + 13);
}

/* Draws s at x with the given font and colour, returns the x after it. */
static int put(LGFX_Device &d, const lgfx::IFont *f, uint16_t col, const char *s, int x, int ybase)
{
    d.setFont(f);
    d.setTextDatum(textdatum_t::bottom_left);
    d.setTextColor(col);
    d.drawString(s, x, ybase);
    return x + d.textWidth(s);
}

static void fmt_temp(char *b, size_t n, int t10)
{
    snprintf(b, n, "%s%d.%d°", t10 < 0 ? "-" : "", abs(t10) / 10, abs(t10) % 10);
}

static void ext_row_obs(LGFX_Device &d, const obs_t &o, uint32_t now)
{
    char b[48];
    const int base = ROW1_Y + 30;
    d.fillRect(42, ROW1_Y, 320 - 42, ROW_H, C_BG);
    if (!o.valid) { put(d, &fonts::efontJA_16, C_DIM, o.station ? "観測値を取得中…" : "現在地を確認中…", 46, base - 4); return; }
    bool stale = now > o.obs_unix + 2 * 3600;
    fmt_temp(b, sizeof b, o.temp10);
    int x = put(d, &fonts::efontJA_24, stale ? C_DIM : C_INK, b, 46, base);
    x += 10;
    if (o.humidity >= 0) { snprintf(b, sizeof b, "湿度%d%%", o.humidity); x = put(d, &fonts::efontJA_16, C_INK, b, x, base - 3) + 10; }
    if (o.wind10 >= 0) {
        if (o.wdir == 0) snprintf(b, sizeof b, "静穏");
        else snprintf(b, sizeof b, "%s%d.%dm/s", wind_dir_ja(o.wdir), o.wind10 / 10, o.wind10 % 10);
        put(d, &fonts::efontJA_16, C_INK, b, x, base - 3);
    }
    d.setFont(&fonts::efontJA_16);
    d.setTextDatum(textdatum_t::bottom_right);
    d.setTextColor(C_DIM);
    d.drawString(o.name, 308, base - 3);
}

/* The "next" line: the next change to or from rain or snow in the coming
 * hours, or the sky now if nothing changes; then today's range. */
static void ext_row_fc(LGFX_Device &d, const wx_t &w)
{
    char b[48];
    const int base = ROW2_Y + 30;
    d.fillRect(42, ROW2_Y, 320 - 42, ROW_H, C_BG);
    if (!w.valid) { put(d, &fonts::efontJA_16, C_DIM, "予報を取得中…", 46, base - 4); return; }
    bool wet0 = wx_is_precip(w.h[0].code);
    int change = -1;
    for (int i = 1; i < WX_HOURS; i++)
        if (wx_is_precip(w.h[i].code) != wet0) { change = i; break; }
    int x;
    if (change > 0) {
        snprintf(b, sizeof b, "%d時", (w.hour0 + change) % 24);
        x = put(d, &fonts::efontJA_24, C_INK, b, 46, base) + 8;
        x = put(d, &fonts::efontJA_24, wet0 ? C_INK : C_FC, wet0 ? "やむ" : wx_word_ja(w.h[change].code), x, base) + 8;
        if (!wet0) { snprintf(b, sizeof b, "%d%%", w.h[change].pop); put(d, &fonts::efontJA_16, C_INK, b, x, base - 3); }
    } else {
        x = put(d, &fonts::efontJA_24, C_INK, wx_word_ja(w.h[0].code), 46, base) + 8;
        int pop = 0;
        for (int i = 0; i < WX_HOURS; i++) if (w.h[i].pop > pop) pop = w.h[i].pop;
        snprintf(b, sizeof b, "降水%d%%", pop);
        put(d, &fonts::efontJA_16, C_INK, b, x, base - 3);
    }
    snprintf(b, sizeof b, "%d°/%d°", (w.tmax10 + (w.tmax10 >= 0 ? 5 : -5)) / 10, (w.tmin10 + (w.tmin10 >= 0 ? 5 : -5)) / 10);
    d.setFont(&fonts::efontJA_16);
    d.setTextDatum(textdatum_t::bottom_right);
    d.setTextColor(C_DIM);
    d.drawString(b, 308, base - 3);
}

/* Row 2 while something is in force: the names, highest level first, as many
 * as fit; "+n" for the rest. */
static void ext_row_alert(LGFX_Device &d, const alerts_t &a)
{
    const int base = ROW2_Y + 30;
    d.fillRect(42, ROW2_Y, 320 - 42, ROW_H, C_BG);
    const lgfx::IFont *f = &fonts::efontJA_24;
    d.setFont(f);
    int total = 0;
    for (int i = 0; i < a.n; i++) total += d.textWidth(alert_name_ja(a.kinds[i].code)) + 10;
    if (total > 262) f = &fonts::efontJA_16;
    int x = 46, shown = 0;
    for (int i = 0; i < a.n; i++) {
        const char *nm = alert_name_ja(a.kinds[i].code);
        d.setFont(f);
        if (x + d.textWidth(nm) > 290 && i > 0) break;
        x = put(d, f, level_colour(a.kinds[i].level), nm, x, f == &fonts::efontJA_24 ? base : base - 3) + 10;
        shown++;
    }
    if (shown < a.n) { char b[8]; snprintf(b, sizeof b, "+%d", a.n - shown); put(d, &fonts::efontJA_16, C_DIM, b, x, base - 3); }
}

static void ext_top(LGFX_Device &d, const struct tm &tm, bool have_time, const alerts_t &a)
{
    static const char *const WD[7] = { "日", "月", "火", "水", "木", "金", "土" };
    char b[40];
    d.fillRect(0, 4, 320, 22, C_BG);
    if (have_time) {
        snprintf(b, sizeof b, "%d月%d日(%s)", tm.tm_mon + 1, tm.tm_mday, WD[tm.tm_wday]);
        int x = put(d, &fonts::efontJA_16, C_DIM, b, 12, 24);
        if (a.muni) put(d, &fonts::efontJA_16, C_INK, a.area_name, x + 12, 24);
    }
    d.setFont(&fonts::efontJA_16);
    d.setTextDatum(textdatum_t::bottom_right);
    d.setTextColor(net_ok() ? C_DIM : C_WARN);
    d.drawString(net_ok() ? "Wi-Fi" : "Wi-Fi ×", 308, 24);
    /* the early-warning feed: quiet when connected, amber when not (brief §4.4) */
    int wx_ = d.textWidth(net_ok() ? "Wi-Fi" : "Wi-Fi ×");
    d.setTextColor(eew_connected() ? C_DIM : C_WARN);
    d.drawString(eew_connected() ? "EEW" : "EEW ×", 308 - wx_ - 10, 24);
}

/* ---- the takeover (brief §6) ---------------------------------------------------------- */

#define SM_H 44
#define SM_W 25
#define SM_Y 186
static const int SM_X[4] = { 12, 12 + SM_W + 5, 12 + 2 * SM_W + 5 + 16, 12 + 3 * SM_W + 10 + 16 };

static void takeover_ext(LGFX_Device &d, const attn_t &a)
{
    const uint16_t col = a.tier == ATTN_T0 ? C_EMERG : C_WARN;
    d.fillScreen(C_BG);
    d.fillRect(0, 0, 320, 64, col);
    d.setFont(&fonts::efontJA_24);
    const lgfx::IFont *tf = d.textWidth(a.title) <= 148 ? &fonts::efontJA_24 : nullptr;
    d.setTextDatum(textdatum_t::middle_left);
    d.setTextColor(a.tier == ATTN_T0 ? C_INK : C_BG);
    if (tf) { d.setFont(tf); d.setTextSize(2); d.drawString(a.title, 12, 32); d.setTextSize(1); }   /* short kinds, 48 px */
    else { d.setFont(&fonts::efontJA_24); d.drawString(a.title, 12, 32); }
    int tx = 14;
    if (a.big[0]) {                              /* the Shindo in a circle, as on television */
        d.fillCircle(62, 122, 46, col);
        d.fillCircle(62, 122, 40, C_BG);
        d.setFont(&fonts::efontJA_24);
        d.setTextSize(2);
        d.setTextDatum(textdatum_t::middle_center);
        d.setTextColor(C_INK);
        d.drawString(a.big, 62, 122);
        d.setTextSize(1);
        tx = 122;
    }
    d.setFont(&fonts::efontJA_24);
    put(d, d.textWidth(a.line1) <= 308 - tx ? &fonts::efontJA_24 : &fonts::efontJA_16, C_INK, a.line1, tx, 118);
    put(d, &fonts::efontJA_16, col, a.line2, tx, 146);
    d.setFont(&fonts::efontJA_16);
    d.setTextDatum(textdatum_t::bottom_right);
    d.setTextColor(C_DIM);
    d.drawString(a.tier == ATTN_T0 && !a.silenced ? "Enter: 音を止める" : "Enter: 確認", 308, 230);
}

static void takeover_int(LGFX_Device &d, const attn_t &a)
{
    const uint16_t col = a.tier == ATTN_T0 ? C_EMERG : C_WARN;
    char b[100];
    d.fillScreen(C_BG);
    d.fillRect(0, 0, 240, 22, col);
    put(d, &fonts::efontJA_16, a.tier == ATTN_T0 ? C_INK : C_BG, a.title, 4, 19);
    if (a.big[0]) { snprintf(b, sizeof b, "震度%s  %s", a.big, a.line1); put(d, &fonts::efontJA_16, C_INK, b, 4, 46); }
    else put(d, &fonts::efontJA_16, C_INK, a.line1, 4, 46);
    put(d, &fonts::efontJA_16, col, a.line2, 4, 68);
    put(d, &fonts::efontJA_16, C_DIM, a.source, 4, 96);
    put(d, &fonts::efontJA_16, C_INK, a.tier == ATTN_T0 && !a.silenced ? "Enter: 音を止める / silence" : "Enter: 確認 / acknowledge", 4, 130);
}

static uint32_t attn_sum(const attn_t &a)       /* changes when a later report updates the text */
{
    uint32_t h = a.seq * 2654435761u + a.silenced;
    for (const char *p = a.big; *p; p++) h = h * 31 + (uint8_t)*p;
    for (const char *p = a.line1; *p; p++) h = h * 31 + (uint8_t)*p;
    for (const char *p = a.line2; *p; p++) h = h * 31 + (uint8_t)*p;
    return h;
}

/* ---- internal: Now ------------------------------------------------------------------ */

static void int_static(LGFX_Device &d)
{
    d.fillScreen(C_BG);
    d.drawFastHLine(0, 18, 240, C_RULE);
    d.drawFastHLine(0, 116, 240, C_RULE);
    put(d, &fonts::efontJA_16, C_DIM, "天気時計", 4, 17);
    put(d, &fonts::efontJA_16, C_DIM, "出典: 気象庁 / Open-Meteo", 4, 132);
}

static void int_body(LGFX_Device &d, const obs_t &o, const wx_t &w, const alerts_t &a, uint32_t now)
{
    char b[64], t[16];
    d.fillRect(0, 74, 240, 42, C_BG);
    d.fillRect(120, 0, 120, 18, C_BG);
    d.setFont(&fonts::efontJA_16);
    d.setTextDatum(textdatum_t::bottom_right);
    d.setTextColor(net_ok() ? C_OK : C_WARN);
    d.drawString(net_ok() ? "Wi-Fi" : "Wi-Fi ×", 236, 17);
    if (o.valid) {
        fmt_temp(t, sizeof t, o.temp10);
        int age = now > o.obs_unix ? (int)((now - o.obs_unix) / 60) : 0;
        snprintf(b, sizeof b, "観 %s %s  %d分前", o.name, t, age);
        put(d, &fonts::efontJA_16, C_OBS, b, 4, 94);
    } else {
        put(d, &fonts::efontJA_16, C_DIM, o.station ? "観 取得中…" : "観 現在地を確認中…", 4, 94);
    }
    if (a.n) {
        int n = snprintf(b, sizeof b, "%s ", level_badge(a.level));
        for (int i = 0; i < a.n && n < (int)sizeof b - 24; i++) n += snprintf(b + n, sizeof b - n, "%s ", alert_name_ja(a.kinds[i].code));
        put(d, &fonts::efontJA_16, level_colour(a.level), b, 4, 113);
    } else if (w.valid) {
        snprintf(b, sizeof b, "予 %s  最高%d° 最低%d°", wx_word_ja(w.h[0].code), (w.tmax10 + 5) / 10, (w.tmin10 + 5) / 10);
        put(d, &fonts::efontJA_16, C_FC, b, 4, 113);
    } else {
        put(d, &fonts::efontJA_16, C_DIM, "予 取得中…", 4, 113);
    }
}

/* ---- the task ------------------------------------------------------------------------ */

static void face_task(void *)
{
    int shown[4] = { -2, -2, -2, -2 };
    int last_min = -1, last_sec = -1, last_day = -1;
    uint32_t last_ver = ~0u;
    bool last_net = false, was_paused = false;
    int last_level = -1, last_phase = -1;
    bool last_eew = false, in_takeover = false;
    uint32_t takeover_sum = 0;
    int sm_shown[4] = { -2, -2, -2, -2 };
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(25));
        GfxLock lock;                               /* released at the end of each pass */
        uint8_t k = kbd_event();                    /* this task owns the keyboard */
        if (k) words_key_push(k);
        if (words_face_paused()) { bench_step(k); was_paused = true; continue; }
        if (was_paused) { was_paused = false; s_dirty = true; }

        bool have_time = clock_synced();
        time_t lt = (time_t)clock_local_unix();
        struct tm tm;
        gmtime_r(&lt, &tm);
        uint32_t now = clock_unix();
        LGFX_Device &e = g_ext;
        LGFX_Device &n = g_int;

        /* an attention takes both panels until it is acknowledged or times out */
        attn_t at;
        if (attn_get(&at)) {
            touch_t tp;
            if (k == (0x80 | 67) || g0_down() || (in_takeover && touch_read(&tp))) {   /* Enter, G0 or a tap */
                attn_ack();
                while (g0_down()) vTaskDelay(pdMS_TO_TICKS(20));   /* one press, one step */
                vTaskDelay(pdMS_TO_TICKS(250));                    /* and one tap */
                continue;
            }
            uint32_t sum = attn_sum(at);
            if (!in_takeover || sum != takeover_sum) {
                e.startWrite(); takeover_ext(e, at); e.endWrite();
                n.startWrite(); takeover_int(n, at); n.endWrite();
                in_takeover = true;
                takeover_sum = sum;
                for (int &s : sm_shown) s = -2;
            }
            /* the time never disappears: a small clock, bottom left */
            int sd[4] = { -1, -1, -1, -1 };
            if (have_time) { sd[0] = tm.tm_hour >= 10 ? tm.tm_hour / 10 : -1; sd[1] = tm.tm_hour % 10; sd[2] = tm.tm_min / 10; sd[3] = tm.tm_min % 10; }
            e.startWrite();
            for (int i = 0; i < 4; i++)
                if (sd[i] != sm_shown[i]) {
                    draw_digit(e, SM_X[i], SM_Y, SM_W, SM_H, sd[i], C_INK);
                    sm_shown[i] = sd[i];
                    e.fillCircle(SM_X[1] + SM_W + 8, SM_Y + 14, 3, C_INK);
                    e.fillCircle(SM_X[1] + SM_W + 8, SM_Y + 30, 3, C_INK);
                }
            e.endWrite();
            continue;
        }
        if (in_takeover) { in_takeover = false; s_dirty = true; }

        bool full = s_dirty;
        if (full) {
            s_dirty = false;
            e.startWrite();
            e.fillScreen(C_BG);
            e.fillRect(12, RAIL_Y, 296, 4, C_RULE);
            badge(e, ROW1_Y, C_OBS, "観");
            e.endWrite();
            n.startWrite(); int_static(n); n.endWrite();
            for (int &s : shown) s = -2;
            last_min = last_sec = last_day = -1;
            last_ver = ~0u;
            last_level = last_phase = -1;
        }

        /* clock digits, each only when it changes */
        int dg[4] = { -1, -1, -1, -1 };
        if (have_time) {
            dg[0] = tm.tm_hour >= 10 ? tm.tm_hour / 10 : -1;
            dg[1] = tm.tm_hour % 10; dg[2] = tm.tm_min / 10; dg[3] = tm.tm_min % 10;
        }
        bool any = false;
        for (int i = 0; i < 4; i++) any |= dg[i] != shown[i];
        if (any) {
            e.startWrite();
            for (int i = 0; i < 4; i++)
                if (dg[i] != shown[i]) { draw_digit(e, DIG_X[i], DIG_Y, DIG_W, DIG_H, dg[i], C_INK); shown[i] = dg[i]; }
            uint16_t cc = have_time ? C_INK : C_RULE;
            e.fillCircle(COLON_X + COLON_W / 2, DIG_Y + DIG_H * 32 / 100, 8, cc);
            e.fillCircle(COLON_X + COLON_W / 2, DIG_Y + DIG_H * 68 / 100, 8, cc);
            e.endWrite();
        }

        bool net = net_ok();
        int day = have_time ? tm.tm_yday : -1;
        uint32_t ver = wx_version();
        alerts_t a;
        alerts_get(&a);
        bool eew_up = eew_connected();
        if (full || day != last_day || net != last_net || ver != last_ver || eew_up != last_eew) {
            e.startWrite(); ext_top(e, tm, have_time, a); e.endWrite();
            last_day = day;
            last_eew = eew_up;
        }
        /* the rail carries the state colour */
        if (a.level != last_level) {
            e.fillRect(12, RAIL_Y, 296, 4, level_colour(a.level));
            last_level = a.level;
            last_phase = -1;
        }
        /* row 2: the forecast; while something is in force it takes turns
         * with the alert line, 5 s each */
        int phase = a.n ? (int)((xTaskGetTickCount() / pdMS_TO_TICKS(5000)) & 1) : 0;
        if (phase != last_phase || ver != last_ver) {
            wx_t w; wx_get(&w);
            e.startWrite();
            if (phase) { badge(e, ROW2_Y, level_colour(a.level), level_badge(a.level)); ext_row_alert(e, a); }
            else { badge(e, ROW2_Y, C_FC, "予"); ext_row_fc(e, w); }
            e.endWrite();
            last_phase = phase;
        }

        int minute = have_time ? tm.tm_min : -1;
        if (full || ver != last_ver || minute != last_min || net != last_net) {
            obs_t o; wx_t w;
            obs_get(&o); wx_get(&w);
            if (full || ver != last_ver) {
                e.startWrite(); ext_row_obs(e, o, now); e.endWrite();
            }
            n.startWrite(); int_body(n, o, w, a, now); n.endWrite();   /* the age moves every minute */
            last_ver = ver; last_min = minute; last_net = net;
        }

        /* internal seconds clock */
        int sec = have_time ? tm.tm_sec : -1;
        if (sec != last_sec) {
            char b[16];
            if (have_time) snprintf(b, sizeof b, "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
            else strcpy(b, "--:--:--");
            n.startWrite();
            n.setFont(&fonts::Font7);
            n.setTextDatum(textdatum_t::top_center);
            n.setTextColor(C_INK, C_BG);
            n.drawString(b, 120, 22);
            n.endWrite();
            last_sec = sec;
        }
    }
}

void face_start(void)
{
    xTaskCreatePinnedToCore(face_task, "face", 6144, nullptr, 3, nullptr, 1);
}
