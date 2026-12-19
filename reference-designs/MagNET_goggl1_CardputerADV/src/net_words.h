/*
 * net_words.h — WiFi station, SNTP clock, NVS key/value, HTTP GET, and the
 * Forth words over them. Ported from goggl1 (OpenWR esp32c3_beetle_goggl1,
 * fw 0.5.x) for 天気時計; changes are listed in net_words.c.
 *
 * Words:
 *   net-ok?    ( -- flag )            associated and has an IP
 *   wifi!      ( ssid u pass u -- )   store credentials in NVS and reconnect
 *   net-ip     ( -- a b c d )
 *   clock-ok?  ( -- flag )            SNTP synced and a UTC offset is known
 *   clock-hm   ( -- h m )             local time
 *   clock-s    ( -- unix )
 *   clock!     ( unix utc-offset-s -- )  set the time without WiFi (0.6.1)
 *
 * Licensed under the Apache License, Version 2.0
 */

#ifndef NET_WORDS_H
#define NET_WORDS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* NVS namespace for everything 天気時計 persists. Under M5Launcher the nvs
 * partition is shared with Launcher and other apps: stay inside this one. */
#define GOGGL_NVS_NS "tenki"

esp_err_t net_init(void);                 /* nvs + netif + wifi; connects if creds stored */
bool      net_ok(void);
uint32_t  net_ip4(void);                  /* 0 when down */
bool      net_just_connected(void);       /* true once per (re)association; clears on read */
void      net_set_credentials(const char *ssid, const char *pass);

/* Blocking GET. Returns body length, or -1. Body is NUL-terminated. */
int net_http_get(const char *url, char *buf, size_t cap);

/* Streaming GET: every chunk of the body goes to on_data. If etag is not
 * NULL it is sent as If-None-Match and replaced by the reply's ETag (cap 48).
 * Returns the HTTP status (200, 304, ...) or -1. */
typedef void (*net_sink_fn)(const char *data, int len, void *ctx);
int net_http_stream(const char *url, char *etag, net_sink_fn on_data, void *ctx);

/* Clock */
void     clock_start_sntp(void);
bool     clock_synced(void);
void     clock_set_offset(int32_t utc_offset_s);  /* from the forecast response */
bool     clock_ok(void);
uint32_t clock_unix(void);
void     clock_local_hm(int *h, int *m);
uint32_t clock_local_unix(void);          /* unix + UTC offset, for gmtime_r */

/* NVS helpers used by the geo/wx modules too */
void net_tls_gate_take(void);     /* one TLS handshake at a time; see net_words.c */
void net_tls_gate_give(void);

bool kv_get_str(const char *key, char *out, size_t cap);
void kv_set_str(const char *key, const char *val);
bool kv_get_i32(const char *key, int32_t *out);
void kv_set_i32(const char *key, int32_t val);
bool kv_get_blob(const char *key, void *out, size_t len);
void kv_set_blob(const char *key, const void *data, size_t len);

void net_register_words(void);

#ifdef __cplusplus
}
#endif
#endif /* NET_WORDS_H */
