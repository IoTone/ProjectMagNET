/*
 * face.cpp: the Platform face and the Now page. See face.h.
 */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <math.h>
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
#include "snd.h"
#include "forth_core.h"
#include "console.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "face.h"

/* UI brief §3.1 */
static constexpr uint16_t rgb(uint32_t c) { return lgfx::color565((c >> 16) & 255, (c >> 8) & 255, c & 255); }
static const uint16_t C_BG = rgb(0x05070A), C_INK = rgb(0xE8EDF2), C_DIM = rgb(0x7C8794), C_RULE = rgb(0x1C232B),
                      C_OBS = rgb(0x2BB3A3), C_FC = rgb(0x4C8DF6), C_OK = rgb(0x3CCB7F), C_WARN = rgb(0xFF8A1F),
                      C_ADV = rgb(0xF2C230), C_EMERG = rgb(0xE5243B), C_NIGHT = rgb(0xB85A1E);

static volatile bool s_dirty = true;
void face_invalidate(void) { s_dirty = true; }

/* ---- the sky behind the ambient face (brief §7.1) ---------------------------------------- */

static bool     s_sky_on;                   /* backgrounds are the sky, not C_BG */
static uint16_t s_sky_row[240];

static void fill_bg(LGFX_Device &d, int x, int y, int w, int h)
{
    if (!s_sky_on) { d.fillRect(x, y, w, h, C_BG); return; }
    if (y < 0) { h += y; y = 0; }
    if (y + h > 240) h = 240 - y;
    for (int r = y; r < y + h;) {           /* runs of rows that share a colour */
        int e = r + 1;
        while (e < y + h && s_sky_row[e] == s_sky_row[r]) e++;
        d.fillRect(x, r, w, e - r, s_sky_row[r]);
        r = e;
    }
}

static uint32_t mix(uint32_t a, uint32_t b, float t)
{
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    uint32_t o = 0;
    for (int sh = 16; sh >= 0; sh -= 8) {
        int ca = (a >> sh) & 255, cb = (b >> sh) & 255;
        o |= (uint32_t)(ca + (cb - ca) * t + 0.5f) << sh;
    }
    return o;
}

/* Sunrise and sunset in minutes of the local (JST) day, to a few minutes. */
static void sun_times(const struct tm &tm, int *rise, int *set)
{
    *rise = 6 * 60; *set = 18 * 60;
    geo_t g; geo_get(&g);
    if (!g.valid) return;
    const float D = (float)M_PI / 180;
    float lat = g.lat4 / 1e4f * D, lon = g.lon4 / 1e4f;
    int n = tm.tm_yday + 1;
    float decl = -23.44f * D * cosf(2 * (float)M_PI * (n + 10) / 365);
    float b = 2 * (float)M_PI * (n - 81) / 364;
    float eq = 9.87f * sinf(2 * b) - 7.53f * cosf(b) - 1.5f * sinf(b);
    float ch = (sinf(-0.833f * D) - sinf(lat) * sinf(decl)) / (cosf(lat) * cosf(decl));
    if (ch > 1) ch = 1;
    if (ch < -1) ch = -1;
    float half = acosf(ch) / D * 4, noon = 720 - 4 * (lon - 135) - eq;
    *rise = (int)(noon - half);
    *set = (int)(noon + half);
}

/* Three stops, top to bottom, for this minute: night navy, indigo to rose at
 * dawn, a dark steel blue by day (greyer under cloud), violet to amber at dusk. */
static void sky_build(int mins, int rise, int set, bool have_time, bool cloudy, bool fog, bool flash)
{
    static const uint32_t NIGHT[3] = { 0x03050C, 0x070C1C, 0x0C1430 }, DAWN[3] = { 0x1A1A4A, 0x4A2A5A, 0x8A4A5A },
                          DAY[3] = { 0x12304A, 0x1E4A66, 0x2E6480 }, GREY[3] = { 0x161C22, 0x242C34, 0x343E48 },
                          DUSK[3] = { 0x2A1A50, 0x6A3048, 0x9A5A20 };
    const int W = 45;                       /* minutes each side of sunrise and sunset */
    uint32_t c[3];
    for (int i = 0; i < 3; i++) {
        uint32_t day = cloudy ? mix(DAY[i], GREY[i], 0.6f) : DAY[i];
        uint32_t dawn = cloudy ? mix(DAWN[i], GREY[i], 0.5f) : DAWN[i], dusk = cloudy ? mix(DUSK[i], GREY[i], 0.5f) : DUSK[i];
        if (!have_time) c[i] = NIGHT[i];
        else if (mins < rise - W) c[i] = NIGHT[i];
        else if (mins < rise) c[i] = mix(NIGHT[i], dawn, (float)(mins - (rise - W)) / W);
        else if (mins < rise + W) c[i] = mix(dawn, day, (float)(mins - rise) / W);
        else if (mins < set - W) c[i] = day;
        else if (mins < set) c[i] = mix(day, dusk, (float)(mins - (set - W)) / W);
        else if (mins < set + W) c[i] = mix(dusk, NIGHT[i], (float)(mins - set) / W);
        else c[i] = NIGHT[i];
    }
    for (int y = 0; y < 240; y++) {
        uint32_t v = y < 120 ? mix(c[0], c[1], y / 120.0f) : mix(c[1], c[2], (y - 120) / 120.0f);
        if (fog) {                          /* two soft pale bands that move a little every minute */
            int c1 = 70 + (mins * 7) % 30, c2 = 165 - (mins * 5) % 24;
            int d1 = abs(y - c1), d2 = abs(y - c2);
            float f = (d1 < 22 ? (22 - d1) / 22.0f : 0) * 0.60f + (d2 < 30 ? (30 - d2) / 30.0f : 0) * 0.50f;
            v = mix(v, 0xA8B2BC, f);
        }
        if (flash) v = mix(v, 0xC8D0F0, 0.55f);     /* lightning: the whole sky lifts once, softly */
        s_sky_row[y] = rgb(v);
    }
}

/* ---- segment digits (brief §3.2) -------------------------------------------------- */

/* Segments a..g as bits 0..6. */
static const uint8_t SEG[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F };

/* One digit in a w x h box; d < 0 draws a blank. Pill-shaped segments,
 * thickness t, a gap g between neighbours. */
static void draw_digit(LGFX_Device &d, int x, int y, int w, int h, int digit, uint16_t col)
{
    const int t = h * 18 / 100, g = 2, r = t / 2;
    const int vh = (h - t) / 2 - 2 * g;              /* length of a vertical segment */
    fill_bg(d, x, y, w, h);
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

/* ---- weather icons, drawn from filled shapes (brief §3.4) ---------------------------------- */

static void icon_cloud(LGFX_Device &d, int cx, int cy, int s, uint16_t col)
{
    d.fillCircle(cx - s * 18 / 100, cy + s * 4 / 100, s * 20 / 100, col);
    d.fillCircle(cx + s * 4 / 100, cy - s * 8 / 100, s * 26 / 100, col);
    d.fillCircle(cx + s * 26 / 100, cy + s * 6 / 100, s * 18 / 100, col);
    d.fillRoundRect(cx - s * 38 / 100, cy + s * 4 / 100, s * 82 / 100, s * 21 / 100, s * 10 / 100, col);
}
static void icon_sun(LGFX_Device &d, int cx, int cy, int s, uint16_t col)
{
    int r = s * 22 / 100, a = s * 32 / 100, b = s * 44 / 100, t = s >= 40 ? 3 : 2, q = a * 71 / 100, q2 = b * 71 / 100;
    d.fillCircle(cx, cy, r, col);
    d.fillRect(cx - t / 2, cy - b, t, b - a, col);
    d.fillRect(cx - t / 2, cy + a, t, b - a, col);
    d.fillRect(cx - b, cy - t / 2, b - a, t, col);
    d.fillRect(cx + a, cy - t / 2, b - a, t, col);
    for (int k = 0; k < 4; k++) {                    /* the diagonal rays, as a few squares each */
        int sx = k & 1 ? 1 : -1, sy = k & 2 ? 1 : -1;
        for (int i = q; i <= q2; i += t) d.fillRect(cx + sx * i - t / 2, cy + sy * i - t / 2, t, t, col);
    }
}
static void icon_moon(LGFX_Device &d, int cx, int cy, int s, uint16_t col, uint16_t bg)
{
    d.fillCircle(cx, cy, s * 30 / 100, col);
    d.fillCircle(cx + s * 14 / 100, cy - s * 8 / 100, s * 26 / 100, bg);
}

/* The sky for a WMO code, in a box of s pixels centred on (cx, cy). */
static void wx_icon(LGFX_Device &d, int cx, int cy, int s, int code, bool day, uint16_t bg)
{
    const uint16_t SUN = rgb(0xF2C230), MOON = rgb(0xE8E0B0), CLOUD = rgb(0xAEB8C4), DARK = rgb(0x7C8794);
    if (code <= 1) { if (day) icon_sun(d, cx, cy, s, SUN); else icon_moon(d, cx, cy, s, MOON, bg); return; }
    if (code == 2) {
        if (day) icon_sun(d, cx - s * 14 / 100, cy - s * 14 / 100, s * 70 / 100, SUN);
        else icon_moon(d, cx - s * 14 / 100, cy - s * 14 / 100, s * 70 / 100, MOON, bg);
        icon_cloud(d, cx + s * 8 / 100, cy + s * 12 / 100, s * 80 / 100, CLOUD);
        return;
    }
    if (code == 45 || code == 48) {
        for (int i = 0; i < 3; i++) d.fillRoundRect(cx - s * 40 / 100 + (i & 1) * s / 10, cy - s * 26 / 100 + i * s * 22 / 100, s * 70 / 100, s >= 40 ? 5 : 3, 1, CLOUD);
        return;
    }
    if (code == 3) { icon_cloud(d, cx, cy, s, CLOUD); return; }
    bool snow = (code >= 71 && code <= 77) || code == 85 || code == 86;
    icon_cloud(d, cx, cy - s * 12 / 100, s, code >= 95 ? DARK : CLOUD);
    int y = cy + s * 22 / 100, t = s >= 40 ? 3 : 2;
    if (code >= 95) {
        d.fillTriangle(cx + s / 10, y - s / 10, cx - s / 8, y + s / 8, cx + s / 20, y + s / 8, SUN);
        d.fillTriangle(cx - s / 20, y + s / 10, cx + s / 8, y + s / 10, cx - s / 10, y + s * 32 / 100, SUN);
        return;
    }
    for (int i = -1; i <= 1; i++) {
        int x = cx + i * s * 22 / 100;
        if (snow) d.fillRect(x - t / 2, y + (i ? 0 : s / 10), t + 1, t + 1, C_INK);
        else d.fillRect(x - t / 2, y, t, s * 20 / 100, C_FC);
    }
}

static int put(LGFX_Device &d, const lgfx::IFont *f, uint16_t col, const char *s, int x, int ybase);
static void fmt_temp(char *b, size_t n, int t10);

/* ---- external: Sky (brief §4.2) ----------------------------------------------------------- */

static void sky_face(LGFX_Device &d, const struct tm &tm, bool have_time, const obs_t &o, const wx_t &w, const alerts_t &a)
{
    char b[48];
    d.fillScreen(C_BG);
    /* the clock, smaller */
    static const int X[4] = { 12, 52, 110, 150 };
    int dg[4] = { -1, -1, -1, -1 };
    if (have_time) { dg[0] = tm.tm_hour >= 10 ? tm.tm_hour / 10 : -1; dg[1] = tm.tm_hour % 10; dg[2] = tm.tm_min / 10; dg[3] = tm.tm_min % 10; }
    for (int i = 0; i < 4; i++) draw_digit(d, X[i], 14, 36, 64, dg[i], C_INK);
    d.fillCircle(99, 14 + 21, 4, have_time ? C_INK : C_RULE);
    d.fillCircle(99, 14 + 43, 4, have_time ? C_INK : C_RULE);
    /* now: icon, observed temperature, humidity and wind */
    if (w.valid) wx_icon(d, 216, 38, 48, w.h[0].code, w.h[0].is_day, C_BG);
    d.setTextDatum(textdatum_t::bottom_right);
    if (o.valid) {
        fmt_temp(b, sizeof b, o.temp10);
        d.setFont(&fonts::efontJA_24);
        d.setTextColor(C_INK);
        d.drawString(b, 310, 52);
        int n = 0;
        b[0] = 0;
        if (o.humidity >= 0) n = snprintf(b, sizeof b, "湿%d%% ", o.humidity);
        if (o.wind10 >= 0 && o.wdir > 0) snprintf(b + n, sizeof b - n, "%s%dm/s", wind_dir_ja(o.wdir), (o.wind10 + 5) / 10);
        d.setFont(&fonts::efontJA_16);
        d.setTextColor(C_DIM);
        d.drawString(b, 310, 84);
    }
    /* the rule carries the alert colour, as the rail does on Platform */
    for (int x = 12; x < 308; x += 6) d.fillRect(x, 94, a.level ? 6 : 3, 2, level_colour(a.level));
    if (a.n) { d.setFont(&fonts::efontJA_16); d.setTextDatum(textdatum_t::bottom_left); d.setTextColor(level_colour(a.level)); d.drawString(alert_name_ja(a.kinds[0].code), 196, 84); }
    if (!w.valid) { put(d, &fonts::efontJA_16, C_DIM, "予報を取得中…", 14, 140); return; }
    /* the ribbon: hour, sky, temperature, and a bar for the chance of rain */
    const int x0 = 25, pitch = 25;
    int pop_max = 0;
    for (int i = 0; i < WX_HOURS && i < 12; i++) {
        int cx = x0 + i * pitch;
        d.setFont(&fonts::efontJA_16);
        d.setTextDatum(textdatum_t::bottom_center);
        d.setTextColor(i == 0 ? C_INK : C_DIM);
        snprintf(b, sizeof b, "%02d", (w.hour0 + i) % 24);
        d.drawString(b, cx, 120);
        wx_icon(d, cx, 136, 20, w.h[i].code, w.h[i].is_day, C_BG);
        d.setTextColor(C_INK);
        snprintf(b, sizeof b, "%d°", (w.h[i].temp10 + (w.h[i].temp10 >= 0 ? 5 : -5)) / 10);
        d.drawString(b, cx + 2, 174);
        int bar = w.h[i].pop * 32 / 100;
        d.fillRect(cx - 8, 216 - 32, 16, 32, C_RULE);
        if (bar) d.fillRect(cx - 8, 216 - bar, 16, bar, C_FC);
        if (w.h[i].pop > pop_max) pop_max = w.h[i].pop;
    }
    /* say what the bars are */
    snprintf(b, sizeof b, "降水確率  最大%d%%", pop_max);
    put(d, &fonts::efontJA_16, C_FC, b, 14, 239);
    /* the "now" line crosses the first column through the hour */
    if (have_time) d.fillRect(x0 - pitch / 2 + tm.tm_min * pitch / 60, 100, 1, 118, C_OBS);
}

/* ---- external: Clock (brief §4.3) --------------------------------------------------------- */

#define BIG_H 150
#define BIG_W 64
#define BIG_Y 28
static const int BIG_X[4] = { 7, 79, 177, 249 };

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

/* ---- weather over the sky (brief §7.1) --------------------------------------------------- */

/* There is no RAM for a frame buffer, so moving things are drawn in small
 * blocks. Each block is rebuilt from what is known to be under it: the sky
 * row colours, and a 1-bit map of the clock's ink. The ambient clock is
 * drawn by pill(), which writes that map as it draws, so the two agree to
 * the pixel. Text and the moon are not in the map; blocks are cut around
 * their rectangles instead, so rain passes behind them. */
static uint8_t s_mask[240][40];

static inline bool mask_at(int x, int y) { return (unsigned)x < 320 && (unsigned)y < 240 && ((s_mask[y][x >> 3] >> (x & 7)) & 1); }
static void mask_span(int y, int x0, int x1, bool on)
{
    if ((unsigned)y >= 240) return;
    if (x0 < 0) x0 = 0;
    if (x1 > 320) x1 = 320;
    for (int x = x0; x < x1; x++) {
        if (on) s_mask[y][x >> 3] |= (uint8_t)(1 << (x & 7));
        else s_mask[y][x >> 3] &= (uint8_t)~(1 << (x & 7));
    }
}

/* A rectangle with fully rounded ends, drawn row by row and recorded in the map. */
static void pill(LGFX_Device &d, int x, int y, int w, int h, uint16_t col)
{
    int r = (w < h ? w : h) / 2;
    for (int j = 0; j < h; j++) {
        float dy = j < r ? r - j - 0.5f : j >= h - r ? j - (h - r) + 0.5f : 0;
        int in = dy > 0 ? (int)(r - sqrtf(r * r - dy * dy) + 0.5f) : 0;
        mask_span(y + j, x + in, x + w - in, true);
        if (dy > 0 && w - 2 * in > 0) d.fillRect(x + in, y + j, w - 2 * in, 1, col);
    }
    if (h > 2 * r) d.fillRect(x, y + r, w, h - 2 * r, col);
}

static void sky_digit(LGFX_Device &d, int x, int y, int w, int h, int digit, uint16_t col)
{
    const int t = h * 18 / 100, g = 2, r = t / 2;
    const int vh = (h - t) / 2 - 2 * g;
    fill_bg(d, x, y, w, h);
    for (int j = 0; j < h; j++) mask_span(y + j, x, x + w, false);
    if (digit < 0) return;
    uint8_t s = SEG[digit];
    const int hx = x + r + g, hw_ = w - 2 * (r + g);
    if (s & 0x01) pill(d, hx, y, hw_, t, col);
    if (s & 0x40) pill(d, hx, y + (h - t) / 2, hw_, t, col);
    if (s & 0x08) pill(d, hx, y + h - t, hw_, t, col);
    const int y1 = y + r + g, y2 = y + (h - t) / 2 + r + g;
    if (s & 0x20) pill(d, x, y1, t, vh, col);
    if (s & 0x02) pill(d, x + w - t, y1, t, vh, col);
    if (s & 0x10) pill(d, x, y2, t, vh, col);
    if (s & 0x04) pill(d, x + w - t, y2, t, vh, col);
}

struct rect_t { int16_t x, y, w, h; };
enum { EX_DATE, EX_LINE, EX_MOON, EX_N };
static rect_t s_ex[EX_N];                   /* w == 0: not there */

static bool in_ex(int x, int y)
{
    for (const rect_t &r : s_ex)
        if (r.w && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return true;
    return false;
}

enum { VFX_NONE, VFX_RAIN, VFX_SNOW, VFX_WIND, VFX_FOG, VFX_STARS, VFX_THUNDER };
static const char *const VFX_NAME[] = { "none", "rain", "snow", "wind", "fog", "stars", "thunder" };
static int s_vfx_force = -1;                /* vfx!: -1 = from the weather */
static volatile int s_vfx_now;
static volatile uint32_t s_vfx_us;          /* what one frame of it costs */

struct part_t { int16_t x, y; int8_t vx, vy, tx, ty; uint8_t aux; };
#define MAX_PART 48
static part_t s_p[MAX_PART];
static int s_np, s_pkind, s_psize = 1;
static uint16_t s_pcol;

#define BLK_MAX 1536
static lgfx::rgb565_t s_blk[BLK_MAX], s_blk2[64];

static void push_part(LGFX_Device &d, int bx, int by, int bw, int sx, int sy, int sw, int sh)
{
    if (sw <= 0 || sh <= 0) return;
    if (sx == bx && sw == bw) { d.pushImage(sx, sy, sw, sh, s_blk + (sy - by) * bw); return; }
    if (sw > 64) return;
    for (int j = 0; j < sh; j++) {          /* a narrower piece: one row at a time (rare, only beside text or the moon) */
        memcpy(s_blk2, s_blk + (sy - by + j) * bw + (sx - bx), sw * sizeof(lgfx::rgb565_t));
        d.pushImage(sx, sy + j, sw, 1, s_blk2);
    }
}

/* Sends the block, leaving out the one protected rectangle it may touch. */
static void push_block(LGFX_Device &d, int x, int y, int w, int h)
{
    const rect_t *hit = nullptr;
    for (const rect_t &r : s_ex)
        if (r.w && x < r.x + r.w && x + w > r.x && y < r.y + r.h && y + h > r.y) {
            if (hit) return;                /* two at once does not happen with this layout; draw nothing */
            hit = &r;
        }
    if (!hit) { d.pushImage(x, y, w, h, s_blk); return; }
    int top = hit->y > y ? hit->y : y, bot = hit->y + hit->h < y + h ? hit->y + hit->h : y + h;
    push_part(d, x, y, w, x, y, w, top - y);                                    /* above */
    push_part(d, x, y, w, x, bot, w, y + h - bot);                              /* below */
    push_part(d, x, y, w, x, top, hit->x - x, bot - top);                       /* left */
    push_part(d, x, y, w, hit->x + hit->w, top, x + w - (hit->x + hit->w), bot - top);   /* right */
}

static void seg_box(int hx, int hy, const part_t &p, int size, int *x0, int *y0, int *x1, int *y1)
{
    int ax = hx, ay = hy, bx = hx + p.tx, by = hy + p.ty;
    if (ax > bx) { int t = ax; ax = bx; bx = t; }
    if (ay > by) { int t = ay; ay = by; by = t; }
    bx += size; by += size;
    if (ax < *x0) *x0 = ax;
    if (ay < *y0) *y0 = ay;
    if (bx > *x1) *x1 = bx;
    if (by > *y1) *y1 = by;
}

/* One particle: what was at (ox, oy) goes, and unless `gone` it appears at its new place. */
static void part_draw(LGFX_Device &d, const part_t &p, int ox, int oy, bool gone)
{
    const int size = s_psize + (s_pkind == VFX_SNOW && (p.aux & 1));     /* every other flake is a size up */
    int x0 = 9999, y0 = 9999, x1 = -9999, y1 = -9999;
    seg_box(ox, oy, p, size + 1, &x0, &y0, &x1, &y1);
    if (!gone) seg_box(p.x, p.y, p, size + 1, &x0, &y0, &x1, &y1);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > 320) x1 = 320;
    if (y1 > 240) y1 = 240;
    int w = x1 - x0, h = y1 - y0;
    if (w <= 0 || h <= 0 || w * h > BLK_MAX) return;
    for (int j = 0; j < h; j++) {
        lgfx::rgb565_t sky(s_sky_row[y0 + j]), ink(C_INK);
        for (int i = 0; i < w; i++) s_blk[j * w + i] = mask_at(x0 + i, y0 + j) ? ink : sky;
    }
    if (!gone) {
        int n = abs(p.tx) > abs(p.ty) ? abs(p.tx) : abs(p.ty);
        for (int i = 0; i <= n; i++) {
            int qx = p.x + (n ? p.tx * i / n : 0), qy = p.y + (n ? p.ty * i / n : 0);
            for (int a = 0; a < size * size; a++) {
                int px = qx + a % size, py = qy + a / size;
                if (px < x0 || px >= x1 || py < y0 || py >= y1 || mask_at(px, py)) continue;
                /* the tail fades into the sky */
                uint16_t c = s_pcol;
                if (n > 3 && i > n * 3 / 4) {
                    uint16_t sk = s_sky_row[py];
                    c = (uint16_t)((((sk & 0xF7DE) >> 1) + ((s_pcol & 0xF7DE) >> 1)));
                }
                s_blk[(py - y0) * w + (px - x0)] = lgfx::rgb565_t(c);
            }
        }
    }
    push_block(d, x0, y0, w, h);
}

static void part_spawn(part_t &p, bool anywhere)
{
    uint32_t r = esp_random();
    if (s_pkind == VFX_WIND) {
        p.y = (int16_t)(8 + r % 224);
        p.x = (int16_t)(anywhere ? (r >> 8) % 320 : p.vx > 0 ? -(int)((r >> 8) % 40) : 320 + (int)((r >> 8) % 40));
    } else {
        p.x = (int16_t)((int)(r % 400) - 40);
        p.y = (int16_t)(anywhere ? (r >> 10) % 240 : -(int)((r >> 10) % 30));
    }
    p.aux = (uint8_t)(r >> 24);
}

/* Sets the particles up for a kind of weather; `wind10` and `wdir` lean the rain. */
static void vfx_setup(int kind, int wind10, int wdir, int amount)
{
    s_pkind = kind == VFX_THUNDER ? VFX_RAIN : kind;
    s_np = 0;
    if (s_pkind != VFX_RAIN && s_pkind != VFX_SNOW && s_pkind != VFX_WIND) return;
    /* the wind's east-west part: wdir is where it blows from, 16 points clockwise from north */
    float ew = wdir > 0 ? -sinf(wdir * 22.5f * (float)M_PI / 180) : 0;
    float sp = wind10 < 0 ? 0 : wind10 > 120 ? 1 : wind10 / 120.0f;
    for (int i = 0; i < MAX_PART; i++) {
        part_t &p = s_p[i];
        if (s_pkind == VFX_RAIN) {
            if (i >= amount) break;
            p.vy = (int8_t)(9 + i % 4);
            p.vx = (int8_t)lroundf(ew * sp * 6);
            p.ty = -15; p.tx = (int8_t)(-p.vx * 15 / p.vy);
            s_pcol = rgb(0xC4E2FF);
            s_psize = 2;
        } else if (s_pkind == VFX_SNOW) {
            if (i >= amount) break;
            p.vy = (int8_t)(1 + i % 2);
            p.vx = (int8_t)lroundf(ew * sp * 2);
            p.tx = p.ty = 0;
            s_pcol = rgb(0xFFFFFF);
            s_psize = 3;
        } else {
            if (i >= 14) break;
            int dir = ew < 0 ? -1 : 1;
            p.vy = 0; p.vx = (int8_t)(dir * (10 + i % 5));
            p.ty = 0; p.tx = (int8_t)(-dir * (30 + (i * 5) % 16));
            s_pcol = rgb(0xAEC0D0);
            s_psize = 2;
        }
        part_spawn(p, true);
        s_np++;
    }
}

static void vfx_frame(LGFX_Device &d, uint32_t frame)
{
    for (int i = 0; i < s_np; i++) {
        part_t &p = s_p[i];
        int ox = p.x, oy = p.y;
        p.x += p.vx; p.y += p.vy;
        if (s_pkind == VFX_SNOW && ((frame + p.aux) & 7) == 0) p.x += ((frame + p.aux) >> 3) & 1 ? 1 : -1;   /* flutter */
        bool out = p.y + p.ty > 240 || p.x + (p.tx < 0 ? p.tx : 0) > 330 || p.x + (p.tx > 0 ? p.tx : 0) < -10;
        if (out) {
            part_draw(d, p, ox, oy, true);
            part_spawn(p, false);
        } else {
            part_draw(d, p, ox, oy, false);
        }
    }
}

/* Stars: fixed places in the upper sky, each at one of three brightnesses. */
#define N_STARS 72
static uint8_t s_star_lv[N_STARS];

static void star_xy(int i, int *x, int *y)
{
    uint32_t h = (uint32_t)(i + 1) * 2654435761u;
    *x = 6 + (int)((h >> 8) % 308);
    *y = 6 + (int)((h >> 20) % 200);
}
/* A star is a 2 x 2 dot; every third one is large and grows arms at its
 * brightest. Nothing is drawn where any of it would touch the clock or text. */
static void star_draw(LGFX_Device &d, int i)
{
    static const uint32_t LV[3] = { 0x7A86A8, 0xC8D2E8, 0xFFFFFF };
    int x, y;
    star_xy(i, &x, &y);
    for (int dy = -2; dy <= 3; dy++)
        for (int dx = -2; dx <= 3; dx++)
            if (mask_at(x + dx, y + dy) || in_ex(x + dx, y + dy)) return;
    int lv = s_star_lv[i] % 3;
    fill_bg(d, x - 2, y - 2, 6, 6);
    uint16_t c = rgb(LV[lv]);
    d.fillRect(x, y, 2, 2, c);
    if (i % 3 == 0 && lv == 2) {
        uint16_t arm = rgb(LV[1]);
        d.fillRect(x - 2, y, 2, 2, arm);
        d.fillRect(x + 2, y, 2, 2, arm);
        d.fillRect(x, y - 2, 2, 2, arm);
        d.fillRect(x, y + 2, 2, 2, arm);
    }
}
static void stars_all(LGFX_Device &d)
{
    for (int i = 0; i < N_STARS; i++) { if (!s_star_lv[i]) s_star_lv[i] = (uint8_t)(1 + (i * 7) % 3); star_draw(d, i); }
}
static void stars_twinkle(LGFX_Device &d)
{
    int i = (int)(esp_random() % N_STARS);
    s_star_lv[i] = (uint8_t)(1 + esp_random() % 3);
    star_draw(d, i);
}

/* The moon, with its phase: 0 new, 0.5 full. Lit on the right while waxing
 * (as seen from the northern hemisphere). */
static float moon_phase(uint32_t unix_now)
{
    double days = ((double)unix_now - 947182440.0) / 86400.0;      /* new moon of 2000-01-06 */
    double p = fmod(days, 29.530588853) / 29.530588853;
    return (float)(p < 0 ? p + 1 : p);
}
static void moon_draw(LGFX_Device &d, int cx, int cy, float ph, int r = 17, uint16_t lit = rgb(0xFFF6D0), uint16_t dark = rgb(0x2A3248))
{
    float k = cosf(2 * (float)M_PI * ph);
    for (int dy = -r; dy <= r; dy++) {
        int half = (int)(sqrtf((float)(r * r - dy * dy)) + 0.5f);
        fill_bg(d, cx - r, cy + dy, 2 * r + 1, 1);
        int a, b;                           /* the lit span of this row */
        if (ph < 0.5f) { a = (int)lroundf(half * k); b = half; }
        else { a = -half; b = (int)lroundf(-half * k); }
        if (half > 0) d.fillRect(cx - half, cy + dy, 2 * half + 1, 1, dark);   /* the dark part, just visible */
        if (b > a) d.fillRect(cx + a, cy + dy, b - a + 1, 1, lit);
    }
}

/* What the sky should be doing, from the observation first and the forecast code second. */
static int vfx_pick(const obs_t &o, const wx_t &w, bool sun_down, int *amount)
{
    int code = w.valid ? w.h[0].code : 0;
    bool wet = (o.valid && o.precip1h10 > 0) || (w.valid && wx_is_precip(code));
    *amount = 20;
    if (o.valid && o.precip1h10 > 0) *amount = 16 + o.precip1h10 * 2 / 5;      /* 16 at a trace, 48 from 8 mm/h */
    else if (code == 65 || code == 82 || code >= 95) *amount = 48;
    else if (code == 63 || code == 81) *amount = 32;
    if (*amount > MAX_PART) *amount = MAX_PART;
    if (code >= 95) return VFX_THUNDER;
    bool snow = (code >= 71 && code <= 77) || code == 85 || code == 86 || (wet && o.valid && o.temp10 <= 10);
    if (wet) return snow ? VFX_SNOW : VFX_RAIN;
    if (code == 45 || code == 48) return VFX_FOG;
    if (o.valid && o.wind10 >= 80) return VFX_WIND;
    if (sun_down && w.valid && code < 3) return VFX_STARS;
    return VFX_NONE;
}

/* ---- display modes (FSD §8.4): what keeps the panels from holding an image ----------------- */

enum { M_ACTIVE = 1, M_AMBIENT, M_NIGHT };
static int s_face;                          /* 0 Platform, 1 Sky, 2 Clock; face! */
static int s_idle_s = 120;                  /* idle! */
static int s_force;                         /* face-mode!: 0 = by the rules */
static volatile int s_mode = M_ACTIVE;
static volatile bool s_refresh_req;

/* Eight places around the centre; the clock moves one step at a time. */
static const int8_t ORBIT[8][2] = { { 0, -1 }, { 1, -1 }, { 1, 0 }, { 1, 1 }, { 0, 1 }, { -1, 1 }, { -1, 0 }, { -1, -1 } };

#define AMB_DIG_Y 58

static bool amb_digits(LGFX_Device &d, const int *dg, int *shown, int ox, int oy, uint16_t col, bool have_time, bool sky)
{
    bool any = false;
    for (int i = 0; i < 4; i++)
        if (dg[i] != shown[i]) {
            if (sky) sky_digit(d, DIG_X[i] + ox, AMB_DIG_Y + oy, DIG_W, DIG_H, dg[i], col);
            else draw_digit(d, DIG_X[i] + ox, AMB_DIG_Y + oy, DIG_W, DIG_H, dg[i], col);
            shown[i] = dg[i];
            any = true;
        }
    if (!any) return false;
    uint16_t cc = have_time ? col : C_RULE;
    for (int which = 0; which < 2; which++) {
        int cx = COLON_X + COLON_W / 2 + ox, cy = AMB_DIG_Y + oy + DIG_H * (which ? 68 : 32) / 100;
        if (!sky || !have_time) { d.fillCircle(cx, cy, 8, cc); continue; }      /* the grey "no time yet" dots are not ink */
        pill(d, cx - 8, cy - 8, 17, 17, cc);
    }
    return true;
}

/* The two text lines of the ambient face: the date above the clock, and
 * below it the temperature with the sky now, or what is in force. */
static void amb_text(LGFX_Device &d, const struct tm &tm, bool have_time, int ox, int oy, bool mirror)
{
    static const char *const WD[7] = { "日", "月", "火", "水", "木", "金", "土" };
    char b[64];
    obs_t o; wx_t w; alerts_t a;
    obs_get(&o); wx_get(&w); alerts_get(&a);
    fill_bg(d, 0, 18 + oy, 320, 30);
    fill_bg(d, 0, 180 + oy, 320, 36);
    d.setTextDatum(mirror ? textdatum_t::bottom_right : textdatum_t::bottom_left);
    const int x = (mirror ? 306 : 14) + ox;
    s_ex[EX_DATE].w = s_ex[EX_LINE].w = 0;
    if (have_time) {
        snprintf(b, sizeof b, "%d月%d日(%s)", tm.tm_mon + 1, tm.tm_mday, WD[tm.tm_wday]);
        d.setFont(&fonts::efontJA_16);
        d.setTextColor(C_INK);
        d.drawString(b, x, 44 + oy);
        int tw = d.textWidth(b);
        s_ex[EX_DATE] = { (int16_t)((mirror ? x - tw : x) - 2), (int16_t)(24 + oy), (int16_t)(tw + 4), 22 };
    }
    int n = 0;
    b[0] = 0;
    if (o.valid) { fmt_temp(b, sizeof b, o.temp10); n = (int)strlen(b); }
    if (a.n) snprintf(b + n, sizeof b - n, "  %s%s", alert_name_ja(a.kinds[0].code), a.n > 1 ? " 他" : "");
    else if (w.valid) snprintf(b + n, sizeof b - n, "  %s", wx_word_ja(w.h[0].code));
    d.setFont(&fonts::efontJA_24);
    d.setTextColor(a.n ? level_colour(a.level) : C_INK);
    d.drawString(b, x, 212 + oy);
    int tw = d.textWidth(b);
    if (tw) s_ex[EX_LINE] = { (int16_t)((mirror ? x - tw : x) - 2), (int16_t)(184 + oy), (int16_t)(tw + 4), 30 };
}

/* The daily panel refresh (brief §7.3): white, red, green and blue bands
 * cross the external panel twice, so every pixel goes through its range. */
static void refresh_step(LGFX_Device &d, int x)
{
    static const uint16_t band[5] = { 0xFFFF, 0xF800, 0x07E0, 0x001F, 0x0000 };
    d.startWrite();
    for (int i = 0; i < 5; i++) {
        int bx = x - 24 * i;
        if (bx >= 0 && bx < 320) d.fillRect(bx, 0, 4, 240, band[i]);
    }
    d.endWrite();
}

static void set_bl(int ext, int in)
{
    if (hw_backlight_get(true) != ext) hw_backlight(true, ext);
    if (hw_backlight_get(false) != in) hw_backlight(false, in);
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
    uint32_t last_input = xTaskGetTickCount(), pass = 0;
    int mode = M_ACTIVE, amb_shown[4] = { -2, -2, -2, -2 }, amb_min = -1, amb_step = -1, amb_mode = 0;
    uint32_t amb_ver = ~0u, amb_sky = 0;
    int refresh_x = -1, refresh_left = 0, refresh_day = -1;
    int vfx = VFX_NONE, vfx_amount = 0;
    uint32_t vfx_frame_n = 0, flash_at = 0, flash_until = 0;
    bool touch_was = false;
    uint32_t tap_at = 0;
    int alt_min = -1, alt_sec = -1, alt_level = -1, alt_day = -1, big[4] = { -2, -2, -2, -2 };
    uint32_t alt_ver = ~0u;
    bool alt_net = false;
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

        /* anything the user does brings the Active face back for a while */
        touch_t tp0;
        bool input = k != 0 || g0_down();
        if ((++pass & 3) == 0) {
            bool t = touch_read(&tp0);
            /* a tap on the Active face steps to the next face; the tap that wakes the clock does nothing else */
            if (t && !touch_was && mode == M_ACTIVE && !in_takeover && xTaskGetTickCount() - tap_at > pdMS_TO_TICKS(400)) {
                s_face = (s_face + 1) % 3;
                kv_set_i32("face", s_face);
                s_dirty = true;
                tap_at = xTaskGetTickCount();
            }
            touch_was = t;
            input |= t;
        }
        if (input) last_input = xTaskGetTickCount();

        /* an attention takes both panels until it is acknowledged or times out */
        attn_t at;
        if (attn_get(&at)) {
            touch_t tp;
            set_bl(at.tier == ATTN_T0 ? 100 : 85, 100);
            last_input = xTaskGetTickCount();           /* and the Active face follows it */
            refresh_x = -1;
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
        if (in_takeover) { in_takeover = false; s_dirty = true; mode = 0; }

        /* which mode: Active while in use, Ambient after two idle minutes,
         * Night in the quiet hours and from three hours after sunset to sunrise */
        int rise, set, mins = tm.tm_hour * 60 + tm.tm_min;
        sun_times(tm, &rise, &set);
        uint32_t idle_ms = (xTaskGetTickCount() - last_input) * portTICK_PERIOD_MS;
        bool dark = have_time && (snd_quiet_now() || mins >= set + 180 || mins < rise);
        int want = s_force ? s_force : idle_ms < (uint32_t)s_idle_s * 1000 ? M_ACTIVE : dark ? M_NIGHT : M_AMBIENT;
        if (s_force && input) { s_force = 0; want = M_ACTIVE; }
        if (want != mode) {
            mode = want;
            s_mode = mode;
            s_sky_on = false;
            s_dirty = true;
            amb_mode = 0;
            refresh_x = -1;
        }

        /* 04:00, or on request: the panel refresh, then back to what was showing */
        if (s_refresh_req || (mode != M_ACTIVE && have_time && tm.tm_hour == 4 && tm.tm_min == 0 && tm.tm_yday != refresh_day)) {
            s_refresh_req = false;
            refresh_day = tm.tm_yday;
            refresh_x = 0;
            refresh_left = 2;
        }
        if (refresh_x >= 0) {
            if (input) refresh_left = 0, refresh_x = 320 + 96;
            else { refresh_step(e, refresh_x); refresh_x += 4; }
            if (refresh_x >= 320 + 96) {
                refresh_x = --refresh_left > 0 ? 0 : -1;
                if (refresh_x < 0) { s_dirty = true; amb_mode = 0; }
            }
            continue;
        }

        if (mode != M_ACTIVE) {
            /* the internal panel keeps the Now page for a minute, then goes dark */
            bool night = mode == M_NIGHT;
            uint32_t in_mode_ms = idle_ms - (uint32_t)s_idle_s * 1000;
            set_bl(night ? 8 : (mins >= set - 45 || mins < rise + 45) ? 45 : 60, (night || s_force || in_mode_ms > 60000) ? 0 : 70);

            /* orbit: one step every 2 min (3 at night), 3 px out (4 at night);
             * the layout mirrors every 30 min */
            uint32_t up_s = xTaskGetTickCount() / configTICK_RATE_HZ;
            int step = (int)(up_s / (night ? 180 : 120));
            int amp = night ? 4 : 3;
            int ox = ORBIT[step & 7][0] * amp, oy = ORBIT[step & 7][1] * amp;
            bool mirror = (up_s / 1800) & 1;

            uint32_t ver = wx_version();
            uint32_t sky = 0;
            uint32_t tick_ms = xTaskGetTickCount() * portTICK_PERIOD_MS;
            bool sun_down = have_time && (mins < rise - 20 || mins > set + 20);
            if (!night) {
                wx_t w; obs_t o;
                wx_get(&w); obs_get(&o);
                int amount = 0;
                int want_vfx = s_vfx_force >= 0 ? s_vfx_force : vfx_pick(o, w, sun_down, &amount);
                if (s_vfx_force >= 0) amount = 32;
                if (want_vfx != vfx || amount != vfx_amount) {
                    vfx = want_vfx; vfx_amount = amount;
                    s_vfx_now = vfx;
                    vfx_setup(vfx, o.valid ? o.wind10 : 0, o.valid ? o.wdir : 0, amount);
                    amb_mode = 0;                       /* start from a clean sky */
                    flash_at = tick_ms + 8000;
                }
                /* lightning: one soft lift of the sky every 20 to 40 s, never a strobe */
                if (vfx == VFX_THUNDER && tick_ms >= flash_at) { flash_until = tick_ms + 160; flash_at = tick_ms + (esp_random() % 3 == 0 ? 20000 + esp_random() % 20000 : 320); if (flash_at - tick_ms < 1000 && (esp_random() & 1)) flash_at = tick_ms + 20000 + esp_random() % 20000; }
                sky_build(mins, rise, set, have_time, w.valid && w.h[0].code >= 3, vfx == VFX_FOG, tick_ms < flash_until);
                for (int y = 0; y < 240; y += 16) sky = sky * 31 + s_sky_row[y];
                sky = sky * 31 + s_sky_row[239];
            }
            bool redraw = amb_mode != mode || step != amb_step || sky != amb_sky;
            int dg[4] = { -1, -1, -1, -1 };
            if (have_time) { dg[0] = tm.tm_hour >= 10 ? tm.tm_hour / 10 : -1; dg[1] = tm.tm_hour % 10; dg[2] = tm.tm_min / 10; dg[3] = tm.tm_min % 10; }
            e.startWrite();
            if (redraw) {
                s_dirty = false;
                s_sky_on = !night;
                if (night) e.fillScreen(C_BG); else fill_bg(e, 0, 0, 320, 240);
                memset(s_mask, 0, sizeof s_mask);
                for (rect_t &r : s_ex) r.w = 0;
                for (int &s : amb_shown) s = -2;
                amb_mode = mode; amb_step = step; amb_sky = sky;
                amb_min = -1;
            }
            bool touched = amb_digits(e, dg, amb_shown, ox, oy, night ? C_NIGHT : C_INK, have_time, !night);
            if (tm.tm_min != amb_min || ver != amb_ver) {
                touched = true;
                if (!night) {
                    amb_text(e, tm, have_time, ox, oy, mirror);
                    /* the moon sits in the top corner the date is not in, on clear nights */
                    s_ex[EX_MOON].w = 0;
                    if (vfx == VFX_STARS) {
                        int mx = mirror ? 34 : 286, my = 30;
                        moon_draw(e, mx, my, moon_phase(now));
                        s_ex[EX_MOON] = { (int16_t)(mx - 18), (int16_t)(my - 18), 37, 37 };
                    }
                }
                else {                                  /* something in force: one small dot by the minutes */
                    alerts_t a; alerts_get(&a);
                    e.fillCircle(DIG_X[3] + DIG_W + ox + 2, AMB_DIG_Y + DIG_H + oy + 12, 4, a.n ? level_colour(a.level) : C_BG);
                    /* the moon's phase and age, top right (SAV-8) */
                    if (have_time) {
                        float ph = moon_phase(now);
                        char b[24];
                        snprintf(b, sizeof b, "月齢 %d", (int)(ph * 29.53f + 0.5f));
                        e.fillRect(180 + ox, 16 + oy, 124, 30, C_BG);
                        moon_draw(e, 290 + ox, 30 + oy, ph, 12, C_NIGHT, rgb(0x2C1808));
                        e.setFont(&fonts::efontJA_16);
                        e.setTextDatum(textdatum_t::middle_right);
                        e.setTextColor(rgb(0x7A3C14));
                        e.drawString(b, 270 + ox, 31 + oy);
                    }
                }
                amb_min = tm.tm_min; amb_ver = ver;
            }
            if (!night) {
                int64_t t0 = esp_timer_get_time();
                if (vfx == VFX_STARS) {
                    if (touched) stars_all(e);          /* a redrawn digit or line wiped the ones under it */
                    else if ((pass & 1) == 0) stars_twinkle(e);
                } else if (s_np && (pass & 1)) {
                    vfx_frame(e, vfx_frame_n++);
                    s_vfx_us = (uint32_t)(esp_timer_get_time() - t0);
                }
            }
            e.endWrite();
            continue;
        }
        set_bl(70, 70);

        if (s_face != 0) {                              /* Sky or Clock on the big panel; the Now page stays inside */
            bool full = s_dirty;
            s_dirty = false;
            uint32_t ver = wx_version();
            bool net = net_ok();
            alerts_t a; obs_t o; wx_t w;
            alerts_get(&a); obs_get(&o); wx_get(&w);
            int minute = have_time ? tm.tm_min : -1;
            bool changed = full || minute != alt_min || ver != alt_ver || net != alt_net;
            if (full) { n.startWrite(); int_static(n); n.endWrite(); alt_sec = -1; for (int &v : big) v = -2; alt_level = alt_day = -1; }
            e.startWrite();
            if (s_face == 1) {
                if (changed) sky_face(e, tm, have_time, o, w, a);
            } else {
                if (full) e.fillScreen(C_BG);
                int dg[4] = { -1, -1, -1, -1 };
                if (have_time) { dg[0] = tm.tm_hour >= 10 ? tm.tm_hour / 10 : -1; dg[1] = tm.tm_hour % 10; dg[2] = tm.tm_min / 10; dg[3] = tm.tm_min % 10; }
                bool any = false;
                for (int i = 0; i < 4; i++)
                    if (dg[i] != big[i]) { draw_digit(e, BIG_X[i], BIG_Y, BIG_W, BIG_H, dg[i], C_INK); big[i] = dg[i]; any = true; }
                if (any) {
                    e.fillCircle(160, BIG_Y + BIG_H * 32 / 100, 9, have_time ? C_INK : C_RULE);
                    e.fillCircle(160, BIG_Y + BIG_H * 68 / 100, 9, have_time ? C_INK : C_RULE);
                }
                int day = have_time ? tm.tm_yday : -1;
                if (day != alt_day || a.level != alt_level) {       /* the date, and one dot for the state */
                    static const char *const WD[7] = { "日", "月", "火", "水", "木", "金", "土" };
                    char b[40];
                    e.fillRect(0, 196, 320, 44, C_BG);
                    if (have_time) { snprintf(b, sizeof b, "%d月%d日(%s)", tm.tm_mon + 1, tm.tm_mday, WD[tm.tm_wday]); put(e, &fonts::efontJA_24, C_DIM, b, 12, 230); }
                    e.fillCircle(298, 216, 7, a.level ? level_colour(a.level) : C_OK);
                    alt_day = day; alt_level = a.level;
                }
            }
            e.endWrite();
            if (changed) {
                n.startWrite(); int_body(n, o, w, a, now); n.endWrite();
                alt_min = minute; alt_ver = ver; alt_net = net;
            }
            int sec = have_time ? tm.tm_sec : -1;
            if (sec != alt_sec) {
                char b[16];
                if (have_time) snprintf(b, sizeof b, "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
                else strcpy(b, "--:--:--");
                n.startWrite();
                n.setFont(&fonts::Font7);
                n.setTextDatum(textdatum_t::top_center);
                n.setTextColor(C_INK, C_BG);
                n.drawString(b, 120, 22);
                n.endWrite();
                alt_sec = sec;
            }
            continue;
        }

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

/* ---- Forth ------------------------------------------------------------------------------ */

static void w_face_mode(void)               /* face-mode! ( n -- ) 0 by the rules, 1 active, 2 ambient, 3 night; a key ends it */
{
    int v = (int)forth_pop();
    s_force = v >= 1 && v <= 3 ? v : 0;
}
static void w_vfx_store(void)               /* vfx! ( n -- ) -1 from the weather; 0 none 1 rain 2 snow 3 wind 4 fog 5 stars 6 thunder */
{
    int v = (int)forth_pop();
    s_vfx_force = v >= 0 && v <= 6 ? v : -1;
}
static void w_vfx_dot(void)
{
    con_printf("vfx %s%s, %d particles, %u us a frame\n", VFX_NAME[s_vfx_now % 7], s_vfx_force >= 0 ? " (forced)" : "", s_np, (unsigned)s_vfx_us);
}
static void w_face_store(void)              /* face! ( n -- ) 0 Platform, 1 Sky, 2 Clock */
{
    int v = (int)forth_pop();
    if (v < 0 || v > 2) return;
    s_face = v;
    kv_set_i32("face", v);
    s_dirty = true;
}
static void w_idle(void) { int v = (int)forth_pop(); if (v >= 5) s_idle_s = v; }   /* idle! ( s -- ) */
static void w_refresh(void) { s_refresh_req = true; }                              /* panel-refresh ( -- ) */
static void w_mode_dot(void)
{
    static const char *const N[4] = { "?", "active", "ambient", "night" };
    time_t lt = (time_t)clock_local_unix();
    struct tm tm;
    gmtime_r(&lt, &tm);
    int rise, set;
    sun_times(tm, &rise, &set);
    con_printf("mode %s%s, idle after %d s, backlight ext %d%% int %d%%\n", N[s_mode & 3], s_force ? " (forced)" : "", s_idle_s,
               hw_backlight_get(true), hw_backlight_get(false));
    con_printf("sunrise %02d:%02d sunset %02d:%02d; night from %02d:%02d or in quiet hours\n", rise / 60, rise % 60, set / 60, set % 60,
               ((set + 180) / 60) % 24, (set + 180) % 60);
}

void face_register_words(void)
{
    forth_register_word("face-mode!", w_face_mode);
    forth_register_word("idle!", w_idle);
    forth_register_word("panel-refresh", w_refresh);
    forth_register_word("mode.", w_mode_dot);
    forth_register_word("vfx!", w_vfx_store);
    forth_register_word("face!", w_face_store);
    forth_register_word("vfx.", w_vfx_dot);
}

void face_start(void)
{
    int32_t v;
    if (kv_get_i32("face", &v) && v >= 0 && v <= 2) s_face = (int)v;
    xTaskCreatePinnedToCore(face_task, "face", 6144, nullptr, 3, nullptr, 1);
}
