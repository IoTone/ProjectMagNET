/*
 * r8_parse.h: streaming reader for JMA r8 warning files (spike S1).
 *
 * The office file is an array of reports, one per hazard type, each listing
 * every area with its kinds. The reader is fed the body in chunks of any
 * size, never holds more than one string, and reports each kind of each
 * watched area through a callback. Plain C with no ESP-IDF dependency, so
 * the same file is tested on the host (tests/host/test_r8.c).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define R8_MAX_WATCH 6

/* One kind of one watched area. code is "" for the "nothing in force" entry. */
typedef void (*r8_kind_fn)(uint32_t area, const char *code, const char *status, void *ctx);

typedef struct {
    /* set by r8_begin */
    uint32_t   watch[R8_MAX_WATCH];
    int        n_watch;
    r8_kind_fn fn;
    void      *ctx;
    /* reader state */
    uint8_t    st, mpos;
    bool       started, is_array;
    bool       in_str, esc, want_value;
    int        depth;
    uint32_t   area;
    char       str[48];
    int        slen;
    char       key[12], code[4], status[48];
    int        areas_seen;        /* watched areas met, for the caller's checks */
} r8_t;

void r8_begin(r8_t *p, const uint32_t *watch, int n_watch, r8_kind_fn fn, void *ctx);
void r8_feed(r8_t *p, const char *data, int len);
/* True when the body looked like an r8 file: it began with '[' (after
 * whitespace). An HTML error page served with status 200 fails this. */
bool r8_ok(const r8_t *p);

/* A kind is in force unless it was cleared or is the "nothing" entry. */
bool r8_status_active(const char *code, const char *status);

#ifdef __cplusplus
}
#endif
