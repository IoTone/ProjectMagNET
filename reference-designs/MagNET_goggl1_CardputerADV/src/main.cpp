/*
 * main.cpp: 天気時計 (tenki-dokei) on the M5Stack Cardputer-Adv.
 *
 * Phase P0, bring-up (FSD section 12): both panels, SD card, touch,
 * keyboard, the start-up splash and boot log, and ok> on USB.
 * Networking, data and faces arrive in P1 onwards.
 */
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "net_words.h"
#include "wx.h"
#include "sched.h"
#include "alerts.h"
#include "quake.h"
#include "snd.h"
#include "face.h"
#include "forth_core.h"
#include "forth_version.h"
#include "console.h"
#include "hw.h"
#include "kbd.h"
#include "touch.h"
#include "splash.h"
#include "version.h"
#include "words.h"

/* Forth data heap: 32 KB in the FSD's budget (section 10). Before WiFi exists
 * there is room for more, but the budget is what the shipped device runs. */
#define FORTH_HEAP_SIZE (32 * 1024)

extern "C" void app_main(void)
{
    console_install();
    vTaskDelay(pdMS_TO_TICKS(300));     /* let the USB host enumerate */
    con_printf("\n\n  天気時計 tenki-dokei %s  (IoTone, Inc.)\n", TENKI_VERSION);
    con_printf("  ESPIDFORTH %s  Cardputer-Adv + ILI9341/XPT2046\n", ESPIDFORTH_VERSION_STRING);
    con_printf("  heap before init: %u\n", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    /* The engine goes first, before anything big allocates (E4TH lesson). */
    if (forth_init(FORTH_HEAP_SIZE) != 0) con_print("forth_init failed\n");

    /* Bus order: park, internal panel, park again, SD, external panel. */
    hw_park_cs();
    if (hw_int_init() != ESP_OK) con_print("internal panel: init failed\n");
    hw_park_cs();
    esp_err_t sd = hw_sd_mount();
    bool ext = hw_ext_init() == ESP_OK;
    touch_init();
    g_hw.kbd_ok = kbd_init();

    char buf[32];
    snprintf(buf, sizeof buf, "ESPIDFORTH %s  heap %uK", ESPIDFORTH_VERSION_STRING,
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
    splash_log(buf, "", LOG_INFO);
    if (g_hw.sd_ok) { snprintf(buf, sizeof buf, "%lu MB", (unsigned long)g_hw.sd_mb); splash_log("SD card", buf, LOG_OK); }
    else splash_log("SD card", sd == ESP_ERR_TIMEOUT ? "none" : "fail", LOG_FAIL);
    if (ext) {
        snprintf(buf, sizeof buf, EXT_PM_OK(g_hw.ext_pm) ? "ok" : "MISO? %02x", g_hw.ext_pm);
        splash_log("ext panel", buf, EXT_PM_OK(g_hw.ext_pm) ? LOG_OK : LOG_FAIL);
    } else {
        splash_log("ext panel", "fail", LOG_FAIL);
    }
    splash_log("touch", g_hw.touch_ok ? "ok" : "fail", g_hw.touch_ok ? LOG_OK : LOG_FAIL);
    splash_log("keyboard", g_hw.kbd_ok ? "ok" : "fail", g_hw.kbd_ok ? LOG_OK : LOG_FAIL);

    if (ext) splash_start();
    /* WiFi after the splash has its gear table (FSD BOOT-5). The splash does
     * not wait for the join; the status bar will show it (P1). */
    {
        char ssid[33] = "";
        esp_err_t nerr = net_init();
        wx_init();
        alerts_init();
        if (nerr != ESP_OK) splash_log("WiFi", "init fail", LOG_FAIL);
        else if (kv_get_str("ssid", ssid, sizeof ssid) && ssid[0]) splash_log("WiFi", "joining", LOG_WAIT);   /* SNTP starts when it joins (sched.c) */
        else splash_log("WiFi", "not set", LOG_WAIT);
    }
    splash_ready();

    words_register();
    net_register_words();
    quake_register_words();
    snd_register_words();
    face_register_words();
    wx_register_words();
    sched_register_words();
    alerts_register_words();
    if (ext) splash_wait_done();
    face_start();
    sched_start();
    eew_start();
    snd_start();

    esp_ota_mark_app_valid_cancel_rollback();   /* this far is far enough */
    con_printf("heap after init: %u free, %u largest\n", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    con_print("Try: wx.  alerts.  quake.  30 alert-sim  45 quake-sim  eew-sim  mem.  bench  face\n");
    forth_repl(console_getchar, console_putchar);
}
