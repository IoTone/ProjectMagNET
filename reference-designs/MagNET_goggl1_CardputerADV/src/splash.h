/*
 * splash.h: the start-up splash (UI brief section 12, FSD BOOT-1..6).
 *
 * External panel: the IoTone, Inc. retro logo drafted onto blueprint paper.
 * Internal panel: the boot log. Both are drawn by one task; other code only
 * posts log lines and says when the device is ready.
 */
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { LOG_INFO, LOG_OK, LOG_WAIT, LOG_FAIL } log_kind_t;

/* Start the splash task. Call once both panels are up. */
void splash_start(void);
/* Add or update a boot-log line: `label` is the key, `status` the right-hand
 * word ("ok", "3:00", a short reason). Safe from any task. */
void splash_log(const char *label, const char *status, log_kind_t kind);
/* Everything the splash waits for is done (BOOT-3). */
void splash_ready(void);
/* Block until the splash has exited (at most 8 s after start, or skipped). */
void splash_wait_done(void);
bool splash_running(void);

#ifdef __cplusplus
}
#endif
