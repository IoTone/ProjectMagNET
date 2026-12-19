/* attn.c: see attn.h. */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "attn.h"

static attn_t s_cur;
static bool   s_active;
static uint32_t s_seq;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

#define T1_HOLD_MS (10 * 60 * 1000)
#define T0_HOLD_MS (30 * 60 * 1000)

static uint32_t now_ms(void) { return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS); }

void attn_raise(const attn_t *a)
{
    taskENTER_CRITICAL(&s_mux);
    if (!s_active || a->tier >= s_cur.tier) {
        s_cur = *a;
        s_cur.seq = ++s_seq;
        s_cur.raised_ms = now_ms();
        s_active = true;
    }
    taskEXIT_CRITICAL(&s_mux);
    ESP_LOGW("attn", "T%d %s / %s", a->tier == ATTN_T0 ? 0 : 1, a->title, a->line1);
}

void attn_update(const attn_t *a)
{
    taskENTER_CRITICAL(&s_mux);
    if (s_active && s_cur.kind == a->kind) {
        uint32_t seq = s_cur.seq, at = s_cur.raised_ms;
        uint8_t sil = s_cur.silenced;
        s_cur = *a;
        s_cur.silenced = sil;
        s_cur.seq = seq;
        s_cur.raised_ms = at;
    }
    taskEXIT_CRITICAL(&s_mux);
}

bool attn_get(attn_t *out)
{
    bool on;
    taskENTER_CRITICAL(&s_mux);
    if (s_active && now_ms() - s_cur.raised_ms > (s_cur.tier == ATTN_T0 ? T0_HOLD_MS : T1_HOLD_MS)) s_active = false;
    on = s_active;
    if (on && out) *out = s_cur;
    taskEXIT_CRITICAL(&s_mux);
    return on;
}

void attn_ack(void)
{
    taskENTER_CRITICAL(&s_mux);
    /* the first acknowledgement of an emergency only stops the alarm (FSD §6.3.2) */
    if (s_active && s_cur.tier == ATTN_T0 && !s_cur.silenced) s_cur.silenced = 1;
    else s_active = false;
    taskEXIT_CRITICAL(&s_mux);
}

void attn_clear_kind(int kind)
{
    taskENTER_CRITICAL(&s_mux);
    if (s_active && s_cur.kind == kind) s_active = false;
    taskEXIT_CRITICAL(&s_mux);
}

uint32_t attn_seq(void) { return attn_get(NULL) ? s_cur.seq : 0; }
