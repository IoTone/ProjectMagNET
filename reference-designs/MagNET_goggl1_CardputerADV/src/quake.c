/*
 * quake.c: see quake.h.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "esp_crt_bundle.h"
#include "lwip/sockets.h"

#include "forth_core.h"
#include "console.h"
#include "net_words.h"
#include "alerts.h"
#include "attn.h"
#include "version.h"
#include "quake.h"

static const char *TAG = "quake";

/* ---- which prefecture ------------------------------------------------------------- */

static const char *const PREF[48] = { "",
    "北海道", "青森県", "岩手県", "宮城県", "秋田県", "山形県", "福島県", "茨城県", "栃木県", "群馬県", "埼玉県", "千葉県",
    "東京都", "神奈川県", "新潟県", "富山県", "石川県", "福井県", "山梨県", "長野県", "岐阜県", "静岡県", "愛知県", "三重県",
    "滋賀県", "京都府", "大阪府", "兵庫県", "奈良県", "和歌山県", "鳥取県", "島根県", "岡山県", "広島県", "山口県", "徳島県",
    "香川県", "愛媛県", "高知県", "福岡県", "佐賀県", "長崎県", "熊本県", "大分県", "宮崎県", "鹿児島県", "沖縄県" };

const char *pref_name(void)
{
    alerts_t a; alerts_get(&a);
    uint32_t p = a.muni / 1000;                 /* the first two digits of the municipality code */
    return p >= 1 && p <= 47 ? PREF[p] : "";
}

/* ---- earthquakes: P2PQuake ---------------------------------------------------------- */

static quake_t s_q;
static char s_q_key[24];                        /* quake time + tier already announced */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

void quake_get(quake_t *o) { taskENTER_CRITICAL(&s_mux); *o = s_q; taskEXIT_CRITICAL(&s_mux); }

static void q_feed(const char *d, int n, void *ctx) { quake_feed((quake_parser_t *)ctx, d, n); }

/* "2026/12/19 12:43:00" JST -> unix */
static uint32_t jst_to_unix(const char *s)
{
    int y, mo, d, h, mi, se;
    if (sscanf(s, "%d/%d/%d %d:%d:%d", &y, &mo, &d, &h, &mi, &se) != 6) return 0;
    y -= mo <= 2;
    int era = y / 400, yoe = y - era * 400;
    int doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int32_t days = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
    return (uint32_t)(days * 86400 + h * 3600 + mi * 60 + se - 9 * 3600);
}

/* Shindo 5弱 or more in our prefecture is T0, Shindo 4 is T1 (FSD §6.2, decision 11). */
static void quake_consider(const quake_t *q, bool sim)
{
    int tier = q->pref_scale >= 45 ? ATTN_T0 : q->pref_scale >= 40 ? ATTN_T1 : 0;
    if (!tier) return;
    char key[24];
    snprintf(key, sizeof key, "%.19s/%d", q->time, tier);
    if (!sim) {
        if (!strcmp(key, s_q_key)) return;                           /* already announced (several reports per quake) */
        uint32_t t = jst_to_unix(q->time);
        if (clock_synced() && t && clock_unix() > t + 30 * 60) return;   /* old news at boot */
        strcpy(s_q_key, key);
        kv_set_str("q_key", key);
    }
    attn_t a = { 0 };
    a.tier = (uint8_t)tier;
    a.kind = ATTN_QUAKE;
    strcpy(a.title, "地震情報");
    snprintf(a.big, sizeof a.big, "%s", shindo_ja(q->pref_scale));
    if (q->mag10 > 0) snprintf(a.line1, sizeof a.line1, "%s  M%d.%d", q->name[0] ? q->name : "震源調査中", q->mag10 / 10, q->mag10 % 10);
    else snprintf(a.line1, sizeof a.line1, "%s", q->name[0] ? q->name : "震源調査中");
    snprintf(a.line2, sizeof a.line2, "%.5s  %s 最大震度%s%s", q->time + 11, pref_name(), shindo_ja(q->pref_scale),
             q->tsunami ? "  津波情報あり" : "");
    strcpy(a.source, "出典: 気象庁 (P2P地震情報)");
    attn_raise(&a);
}

bool quake_poll(void)
{
    const char *pref = pref_name();
    if (!pref[0]) return false;
    static quake_parser_t p;                    /* scheduler task only */
    quake_begin(&p, pref);
    int st = net_http_stream("https://api.p2pquake.net/v2/history?codes=551&limit=1", NULL, q_feed, &p);
    quake_t q;
    if (st != 200 || !quake_end(&p, &q)) { ESP_LOGE(TAG, "p2pquake: HTTP %d", st); return false; }
    taskENTER_CRITICAL(&s_mux);
    bool is_new = strcmp(q.time, s_q.time) != 0 || q.pref_scale != s_q.pref_scale;
    s_q = q;
    taskEXIT_CRITICAL(&s_mux);
    if (is_new) ESP_LOGI(TAG, "%s %s M%d.%d max %s, %s %s", q.time, q.name, q.mag10 / 10, abs(q.mag10 % 10), shindo_ja(q.max_scale),
                         pref, q.pref_scale ? shindo_ja(q.pref_scale) : "-");
    quake_consider(&q, false);
    return true;
}

/* ---- tsunami: P2PQuake's relay of JMA's tsunami forecasts ------------------------------- */

static tsunami_t s_tsu;
static char s_t_key[24];

void tsunami_get(tsunami_t *o) { taskENTER_CRITICAL(&s_mux); *o = s_tsu; taskEXIT_CRITICAL(&s_mux); }

static void t_feed(const char *d, int n, void *ctx) { tsunami_feed((tsunami_parser_t *)ctx, d, n); }

/* 大津波警報 and 津波警報 are T0, 津波注意報 is T1 (FSD §6.2). The second line
 * is condensed from JMA's own "what to do" wording for each grade; the
 * device adds no advice of its own. */
static void tsunami_consider(const tsunami_t *t, bool sim)
{
    if (t->cancelled || t->grade == TSU_NONE) {
        if (!sim) attn_clear_kind(ATTN_TSUNAMI);              /* lifted: the takeover goes, without a sound */
        return;
    }
    char key[24];
    snprintf(key, sizeof key, "%.19s/%d", t->time, t->grade);
    if (!sim) {
        if (!strcmp(key, s_t_key)) return;
        uint32_t at = jst_to_unix(t->time);
        if (clock_synced() && at && clock_unix() > at + 48 * 3600) return;     /* a stale report that was never cancelled */
        strcpy(s_t_key, key);
        kv_set_str("t_key", key);
    }
    attn_t a = { 0 };
    a.tier = t->grade >= TSU_WARNING ? ATTN_T0 : ATTN_T1;
    a.kind = ATTN_TSUNAMI;
    strcpy(a.title, t->grade == TSU_MAJOR ? "大津波警報" : t->grade == TSU_WARNING ? "津波警報" : "津波注意報");
    if (t->height[0]) snprintf(a.line1, sizeof a.line1, "%s  予想 %s", t->area, t->height);
    else snprintf(a.line1, sizeof a.line1, "%s", t->area);
    strcpy(a.line2, t->grade >= TSU_WARNING ? "ただちに高台など安全な場所へ避難" : "海から上がり海岸から離れる");
    strcpy(a.source, sim ? "** 表示テスト **" : "出典: 気象庁 (P2P地震情報)");
    attn_raise(&a);
}

bool tsunami_poll(void)
{
    const char *pref = pref_name();
    if (!pref[0]) return false;
    static tsunami_parser_t p;                  /* scheduler task only */
    tsunami_begin(&p, pref);
    int st = net_http_stream("https://api.p2pquake.net/v2/jma/tsunami?limit=1&order=-1", NULL, t_feed, &p);
    tsunami_t t;
    if (st != 200 || !tsunami_end(&p, &t)) { ESP_LOGE(TAG, "tsunami: HTTP %d", st); return false; }
    taskENTER_CRITICAL(&s_mux);
    bool is_new = strcmp(t.time, s_tsu.time) != 0;
    s_tsu = t;
    taskEXIT_CRITICAL(&s_mux);
    if (is_new) ESP_LOGI(TAG, "tsunami report %s: %d area(s)%s, %s grade %d", t.time, t.n_areas, t.cancelled ? ", cancelled" : "", pref, t.grade);
    tsunami_consider(&t, false);
    return true;
}

/* ---- EEW: Wolfx over a TLS WebSocket -------------------------------------------------- */

static eew_t s_eew;
static volatile bool s_eew_up;
static char s_eew_event[20];                    /* the event the alarm was raised for */

bool eew_connected(void) { return s_eew_up; }
void eew_get(eew_t *o) { taskENTER_CRITICAL(&s_mux); *o = s_eew; taskEXIT_CRITICAL(&s_mux); }

static bool flag(const char *m, const char *key)
{
    char pat[32];
    snprintf(pat, sizeof pat, "\"%s\":true", key);
    return strstr(m, pat) != NULL;
}
static void str_field(const char *m, const char *key, char *out, size_t cap)
{
    char pat[32];
    snprintf(pat, sizeof pat, "\"%s\":\"", key);
    out[0] = 0;
    const char *p = strstr(m, pat);
    if (!p) return;
    p += strlen(pat);
    size_t n = strcspn(p, "\"");
    if (n > cap - 1) n = cap - 1;
    memcpy(out, p, n);
    out[n] = 0;
}
static double num_field(const char *m, const char *key)
{
    char pat[32];
    snprintf(pat, sizeof pat, "\"%s\":", key);
    const char *p = strstr(m, pat);
    return p ? strtod(p + strlen(pat), NULL) : 0;
}
/* "5-" -> 5弱 */
static void int_ja(const char *in, char *out, size_t cap)
{
    size_t n = strlen(in);
    if (n && in[n - 1] == '-') snprintf(out, cap, "%.*s弱", (int)n - 1, in);
    else if (n && in[n - 1] == '+') snprintf(out, cap, "%.*s強", (int)n - 1, in);
    else snprintf(out, cap, "%s", in);
}

/* One text frame. EEW messages are told from heartbeats by their EventID. The
 * text is searched, not parsed into a tree: a wide warning lists many areas
 * and the tree would cost several times its size in heap. */
static void eew_message(char *m, bool sim)
{
    eew_t e = { 0 };
    str_field(m, "EventID", e.event, sizeof e.event);
    if (!e.event[0]) return;                                         /* heartbeat or something else */
    if (flag(m, "isTraining") || flag(m, "isAssumption")) return;    /* never shown as real (FSD §6.4) */
    e.serial = (int)num_field(m, "Serial");
    e.warn = flag(m, "isWarn");
    e.cancel = flag(m, "isCancel");
    e.final_ = flag(m, "isFinal");
    str_field(m, "Hypocenter", e.hypo, sizeof e.hypo);
    str_field(m, "MaxIntensity", e.max_int, sizeof e.max_int);
    double mag = num_field(m, "Magunitude");                         /* the feed's own spelling */
    if (mag <= 0) mag = num_field(m, "Magnitude");
    e.mag10 = (int16_t)(mag * 10 + 0.5);
    e.rx_unix = clock_unix();
    e.valid = true;

    /* Is our prefecture among the warned areas? Area names carry the
     * prefecture's name without its suffix ("福岡県福岡", "東京都２３区").
     * Hokkaido's areas do not, so there every warning counts as ours. */
    const char *pref = pref_name();
    char *wa = strstr(m, "\"WarnArea\":[");
    if (e.warn && wa && pref[0]) {
        char shortp[16];
        size_t pl = strlen(pref);
        snprintf(shortp, sizeof shortp, "%.*s", (int)(pl >= 6 ? pl - 3 : pl), pref);   /* drop 都/府/県 */
        if (!strcmp(pref, "北海道")) e.ours = true;
        else {
            char *hit = strstr(wa, shortp);
            if (hit) {
                e.ours = true;
                char *obj_end = strchr(hit, '}');
                char *s1 = strstr(hit, "\"Shindo1\":\"");
                if (s1 && (!obj_end || s1 < obj_end)) {
                    char raw[8];
                    size_t n = strcspn(s1 + 11, "\"");
                    snprintf(raw, sizeof raw, "%.*s", (int)(n < 7 ? n : 7), s1 + 11);
                    int_ja(raw, e.our_int, sizeof e.our_int);
                }
            }
        }
    }
    taskENTER_CRITICAL(&s_mux); s_eew = e; taskEXIT_CRITICAL(&s_mux);
    ESP_LOGW(TAG, "EEW %s #%d %s%s%s %s M%d.%d max %s%s", e.event, e.serial, e.warn ? "警報" : "予報", e.cancel ? " 取消" : "",
             e.final_ ? " 最終" : "", e.hypo, e.mag10 / 10, abs(e.mag10 % 10), e.max_int, e.ours ? " OURS" : "");

    if (e.cancel) {
        if (!strcmp(e.event, s_eew_event)) { attn_clear_kind(ATTN_EEW); s_eew_event[0] = 0; }
        return;
    }
    if (!(e.warn && e.ours)) return;                                 /* 予報, or a warning for elsewhere: no alarm */
    attn_t a = { 0 };
    a.tier = ATTN_T0;
    a.kind = ATTN_EEW;
    strcpy(a.title, "緊急地震速報（警報）");
    if (e.our_int[0]) snprintf(a.big, sizeof a.big, "%s", e.our_int);
    else int_ja(e.max_int, a.big, sizeof a.big);
    snprintf(a.line1, sizeof a.line1, "%s  M%d.%d", e.hypo, e.mag10 / 10, abs(e.mag10 % 10));
    strcpy(a.line2, "強い揺れに警戒");
    strcpy(a.source, sim ? "** 表示テスト **" : "EEW: best effort, not certified");
    if (!strcmp(e.event, s_eew_event)) attn_update(&a);              /* a later report of the same quake */
    else { strcpy(s_eew_event, e.event); attn_raise(&a); }
}

static esp_tls_t *s_tls;

static int tls_read_n(uint8_t *b, int n, int64_t deadline_us)
{
    int got = 0;
    while (got < n) {
        int r = esp_tls_conn_read(s_tls, b + got, n - got);
        if (r > 0) got += r;
        else if (r == ESP_TLS_ERR_SSL_WANT_READ || r == ESP_TLS_ERR_SSL_WANT_WRITE || r == ESP_TLS_ERR_SSL_TIMEOUT) {
            if (esp_timer_get_time() > deadline_us) return -1;     /* the socket wakes us once a second */
        } else return -1;
    }
    return n;
}

static void ws_send(uint8_t op, const uint8_t *p, int n)     /* client frames are masked */
{
    uint8_t f[6 + 125];
    uint32_t m = esp_random();
    if (n > 125) n = 125;
    f[0] = 0x80 | op; f[1] = 0x80 | n;
    memcpy(f + 2, &m, 4);
    for (int i = 0; i < n; i++) f[6 + i] = p[i] ^ ((uint8_t *)&m)[i & 3];
    esp_tls_conn_write(s_tls, f, 6 + n);
}

#define EEW_MSG_MAX   (12 * 1024)
#define EEW_SILENT_US (150 * 1000000LL)      /* the heartbeat comes every 60 s */

/* One connection: returns when it drops. */
static void eew_session(void)
{
    esp_tls_cfg_t cfg = { .crt_bundle_attach = esp_crt_bundle_attach, .timeout_ms = 10000, .non_block = false };
    s_tls = esp_tls_init();
    if (!s_tls) return;
    net_tls_gate_take();
    int up = esp_tls_conn_new_sync("ws-api.wolfx.jp", 15, 443, &cfg, s_tls);
    net_tls_gate_give();
    if (up != 1) goto out;
    {   /* reads give up after a second, so a dead link is noticed (no frame for 150 s) */
        int fd = -1;
        struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
        if (esp_tls_get_conn_sockfd(s_tls, &fd) == ESP_OK && fd >= 0) setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    }
    static const char req[] = "GET /jma_eew HTTP/1.1\r\nHost: ws-api.wolfx.jp\r\nUpgrade: websocket\r\n"
                              "Connection: Upgrade\r\nSec-WebSocket-Key: dGVua2ktZG9rZWktZWV3MDE=\r\n"
                              "Sec-WebSocket-Version: 13\r\nUser-Agent: tenki-dokei/" TENKI_VERSION "\r\n\r\n";
    if (esp_tls_conn_write(s_tls, req, sizeof req - 1) < 0) goto out;
    {   /* the reply headers, to the blank line; only the status line is kept */
        char status[16] = ""; int got = 0; uint32_t tail = 0;
        int64_t dl = esp_timer_get_time() + 10 * 1000000LL;
        while (got < 4096) {
            uint8_t ch;
            if (tls_read_n(&ch, 1, dl) < 0) goto out;
            if (got < (int)sizeof status - 1) status[got] = (char)ch;
            got++;
            tail = (tail << 8) | ch;
            if (tail == 0x0D0A0D0A) break;
        }
        if (strncmp(status, "HTTP/1.1 101", 12) != 0) { ESP_LOGE(TAG, "EEW upgrade refused: %.15s", status); goto out; }
    }
    s_eew_up = true;
    ESP_LOGI(TAG, "EEW connected, free %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    for (;;) {
        uint8_t h[2];
        if (tls_read_n(h, 2, esp_timer_get_time() + EEW_SILENT_US) < 0) break;
        uint64_t n = h[1] & 0x7F;
        int64_t dl = esp_timer_get_time() + 15 * 1000000LL;
        if (n == 126) { uint8_t e[2]; if (tls_read_n(e, 2, dl) < 0) break; n = ((uint32_t)e[0] << 8) | e[1]; }
        else if (n == 127) { uint8_t e[8]; if (tls_read_n(e, 8, dl) < 0) break; n = 0; for (int i = 0; i < 8; i++) n = (n << 8) | e[i]; }
        uint8_t op = h[0] & 0x0F;
        size_t keep = n > EEW_MSG_MAX ? EEW_MSG_MAX : (size_t)n;
        char *msg = (char *)malloc(keep + 1);
        if (!msg) { ESP_LOGE(TAG, "EEW: no RAM for a %u byte frame", (unsigned)n); break; }
        bool ok = tls_read_n((uint8_t *)msg, (int)keep, dl) >= 0;
        for (uint64_t left = n - keep; ok && left;) {                /* the rest of an oversized frame */
            uint8_t skip[64];
            int k = left > sizeof skip ? (int)sizeof skip : (int)left;
            ok = tls_read_n(skip, k, dl) >= 0;
            left -= k;
        }
        if (!ok) { free(msg); break; }
        msg[keep] = 0;
        if (op == 9) ws_send(0xA, (uint8_t *)msg, (int)keep);
        else if (op == 1) eew_message(msg, false);
        free(msg);
        if (op == 8) break;
    }
out:
    s_eew_up = false;
    esp_tls_conn_destroy(s_tls);
    s_tls = NULL;
}

static void eew_task(void *arg)
{
    int backoff_s = 2;                           /* 2 s -> 30 s (FSD §6.4) */
    for (;;) {
        if (!net_ok() || !pref_name()[0]) { vTaskDelay(pdMS_TO_TICKS(1000)); continue; }
        int64_t t0 = esp_timer_get_time();
        eew_session();
        if (esp_timer_get_time() - t0 > 120 * 1000000LL) backoff_s = 2;   /* it had been working */
        ESP_LOGW(TAG, "EEW link down, again in %d s", backoff_s);
        vTaskDelay(pdMS_TO_TICKS(backoff_s * 1000));
        if (backoff_s < 30) backoff_s = backoff_s * 2 > 30 ? 30 : backoff_s * 2;
    }
}

void eew_start(void)
{
    kv_get_str("q_key", s_q_key, sizeof s_q_key);
    kv_get_str("t_key", s_t_key, sizeof s_t_key);
    xTaskCreatePinnedToCore(eew_task, "eew", 6144, NULL, tskIDLE_PRIORITY + 4, NULL, 0);
}

/* ---- Forth ------------------------------------------------------------------------------ */

static void w_quake_dot(void)
{
    quake_t q; quake_get(&q);
    eew_t e; eew_get(&e);
    con_printf("prefecture %s\n", pref_name()[0] ? pref_name() : "(not located)");
    if (q.valid) con_printf("quake %s %s M%d.%d max %s, here %s%s\n", q.time, q.name, q.mag10 / 10, abs(q.mag10 % 10), shindo_ja(q.max_scale),
                            q.pref_scale ? shindo_ja(q.pref_scale) : "-", q.tsunami ? ", tsunami information" : "");
    else con_printf("quake none read yet\n");
    tsunami_t t; tsunami_get(&t);
    if (!t.valid) con_printf("tsunami none read yet\n");
    else if (!t.time[0]) con_printf("tsunami no report in the feed\n");
    else con_printf("tsunami last report %s, %d area(s)%s; here: %s %s\n", t.time, t.n_areas, t.cancelled ? ", cancelled" : "",
                    t.grade == TSU_MAJOR ? "大津波警報" : t.grade == TSU_WARNING ? "津波警報" : t.grade == TSU_WATCH ? "津波注意報" : "nothing", t.area);
    con_printf("EEW   link %s\n", eew_connected() ? "up" : "DOWN");
    if (e.valid) con_printf("EEW   last %s #%d %s %s M%d.%d max %s%s, %lu s ago\n", e.event, e.serial, e.warn ? "警報" : "予報", e.hypo,
                            e.mag10 / 10, abs(e.mag10 % 10), e.max_int, e.ours ? " (ours)" : "",
                            (unsigned long)(clock_unix() > e.rx_unix ? clock_unix() - e.rx_unix : 0));
}

/* quake-sim ( scale -- ) a made-up quake observed here at that P2PQuake scale (40 = 4, 45 = 5弱, 60 = 6強) */
static void w_quake_sim(void)
{
    quake_t q = { 0 };
    strcpy(q.time, "2026/01/01 12:34:00");
    strcpy(q.name, "表示テスト");
    q.mag10 = 61; q.max_scale = q.pref_scale = (int8_t)forth_pop(); q.valid = true;
    quake_consider(&q, true);
}

/* tsunami-sim ( grade -- ) 1 津波注意報, 2 津波警報, 3 大津波警報, for this prefecture */
static void w_tsunami_sim(void)
{
    tsunami_t t = { 0 };
    int g = (int)forth_pop();
    t.grade = g < 1 ? 1 : g > 3 ? 3 : g;
    strcpy(t.time, "2026/01/01 12:34:00");
    snprintf(t.area, sizeof t.area, "%s沿岸", pref_name());
    strcpy(t.height, g >= 3 ? "巨大" : g == 2 ? "３ｍ" : "１ｍ");
    t.valid = true;
    tsunami_consider(&t, true);
}

/* eew-sim ( -- ) a made-up EEW warning for this prefecture, through the real message handler */
static void w_eew_sim(void)
{
    static int n;
    char *m = (char *)malloc(512);
    if (!m) return;
    const char *pref = pref_name();
    size_t pl = strlen(pref);
    snprintf(m, 512, "{\"Title\":\"緊急地震速報（警報）\",\"EventID\":\"SIM%07d\",\"Serial\":1,\"Hypocenter\":\"表示テスト\","
             "\"Magunitude\":6.8,\"MaxIntensity\":\"6-\",\"WarnArea\":[{\"Chiiki\":\"%.*s北部\",\"Shindo1\":\"5+\",\"Shindo2\":\"5-\","
             "\"Type\":\"警報\"}],\"isTraining\":false,\"isAssumption\":false,\"isWarn\":true,\"isFinal\":false,\"isCancel\":false}",
             ++n, (int)(pl >= 6 ? pl - 3 : pl), pref);
    eew_message(m, true);
    free(m);
}

void quake_register_words(void)
{
    forth_register_word("quake.", w_quake_dot);
    forth_register_word("quake-sim", w_quake_sim);
    forth_register_word("eew-sim", w_eew_sim);
    forth_register_word("tsunami-sim", w_tsunami_sim);
}
