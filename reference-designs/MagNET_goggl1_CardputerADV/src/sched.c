/*
 * sched.c: the network scheduler, after goggl1's wx_sched.c.
 *
 *   on joining      SNTP, then the location (unless set by hand)
 *   every minute    the JMA warning file of our office (304 unless it changed)
 *   every minute    the newest earthquake report and tsunami forecast (P2PQuake)
 *   every 5 min     AMeDAS latest_time; the point file only when it moved on
 *   every 15 min    Open-Meteo forecast (2 min retries, three times)
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "forth_core.h"
#include "console.h"
#include "net_words.h"
#include "wx.h"
#include "alerts.h"
#include "quake.h"
#include "esp_heap_caps.h"
#include "sched.h"

#define WX_PERIOD_S   (15 * 60)
#define WX_RETRY_S    (2 * 60)
#define OBS_PERIOD_S  (5 * 60)
#define OBS_RETRY_S   60
#define ALERT_PERIOD_S 60
#define ALERT_RETRY_S  30
#define QUAKE_PERIOD_S 60

static volatile uint32_t s_t, s_next_wx, s_next_obs;
static volatile bool s_geo_pending, s_kick;

static void sched_task(void *arg)
{
    uint32_t t = 0, next_wx = 0, next_obs = 0, next_alert = 0, next_quake = 0;
    int wx_fail = 0;
    bool geo_pending = false;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        t++;
        if (s_kick) { s_kick = false; next_wx = next_obs = next_alert = t; }
        s_t = t; s_next_wx = next_wx; s_next_obs = next_obs; s_geo_pending = geo_pending;
        if (net_just_connected()) {
            clock_start_sntp();
            geo_pending = true;
            next_wx = next_obs = next_alert = t;
        }
        if (!net_ok()) continue;
        if (geo_pending) geo_pending = !geo_fetch();   /* retried each second until done */
        geo_t g; geo_get(&g);
        if (geo_pending || !g.valid) continue;
        /* alerts first: they matter most (FSD §7) */
        if (t >= next_alert) next_alert = t + (alerts_locate() && alerts_fetch() ? ALERT_PERIOD_S : ALERT_RETRY_S);
        if (t >= next_quake) { quake_poll(); tsunami_poll(); next_quake = t + QUAKE_PERIOD_S; }
        if (t >= next_obs) next_obs = t + (obs_fetch() ? OBS_PERIOD_S : OBS_RETRY_S);
        if (t >= next_wx) {
            if (wx_fetch()) { wx_fail = 0; next_wx = t + WX_PERIOD_S; }
            else next_wx = t + (++wx_fail < 3 ? WX_RETRY_S : WX_PERIOD_S);
        }
    }
}

void sched_start(void)
{
    xTaskCreatePinnedToCore(sched_task, "sched", 8192, NULL, tskIDLE_PRIORITY + 2, NULL, 0);
}

static void w_sched_info(void)
{
    con_printf("sched: t=%lu obs in %ld s, wx in %ld s, geo_pending=%d net=%d\n", (unsigned long)s_t,
               (long)((int32_t)s_next_obs - (int32_t)s_t), (long)((int32_t)s_next_wx - (int32_t)s_t),
               s_geo_pending, net_ok());
}
static void w_mem(void)        /* mem. ( -- ) internal heap: free, largest block, lowest ever */
{
    const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    con_printf("heap free %u  largest %u  lowest-ever %u\n", (unsigned)heap_caps_get_free_size(caps),
               (unsigned)heap_caps_get_largest_free_block(caps), (unsigned)heap_caps_get_minimum_free_size(caps));
}
static void w_refresh(void) { s_kick = true; }   /* ( -- ) fetch everything now */

void sched_register_words(void)
{
    forth_register_word("sched-info", w_sched_info);
    forth_register_word("refresh", w_refresh);
    forth_register_word("mem.", w_mem);
}
