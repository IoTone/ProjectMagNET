/*
 * test_r8.c: host test for the r8 warning reader against recorded files.
 *
 *   cc -Wall -Wextra -I src -o /tmp/test_r8 tests/host/test_r8.c src/r8_parse.c && /tmp/test_r8 fixtures/jma
 *
 * (tools/host_tests.sh does this.) Each file is fed whole, then again in
 * chunks of 1, 7 and 512 bytes: the answers must not depend on where the
 * chunks fall.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "r8_parse.h"

typedef struct { int n; uint32_t area[32]; char code[32][4]; char status[32][48]; } got_t;

static void on_kind(uint32_t area, const char *code, const char *status, void *ctx)
{
    got_t *g = ctx;
    if (g->n >= 32) return;
    g->area[g->n] = area;
    strcpy(g->code[g->n], code);
    strcpy(g->status[g->n], status);
    g->n++;
}

static char *slurp(const char *dir, const char *name, long *len)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END); *len = ftell(f); fseek(f, 0, SEEK_SET);
    char *b = malloc(*len + 1);
    if (fread(b, 1, *len, f) != (size_t)*len) { perror(path); exit(2); }
    fclose(f);
    b[*len] = 0;
    return b;
}

static int fails;
static void check(int ok, const char *what) { if (!ok) { printf("  FAIL %s\n", what); fails++; } }

static int has(const got_t *g, uint32_t area, const char *code, const char *status)
{
    for (int i = 0; i < g->n; i++)
        if (g->area[i] == area && !strcmp(g->code[i], code) && !strcmp(g->status[i], status)) return 1;
    return 0;
}
static int count_active(const got_t *g, uint32_t area)
{
    int n = 0;
    for (int i = 0; i < g->n; i++)
        if (g->area[i] == area && r8_status_active(g->code[i], g->status[i])) n++;
    return n;
}

static void run(const char *body, long len, int chunk, const uint32_t *watch, int nw, got_t *g, r8_t *p)
{
    memset(g, 0, sizeof *g);
    r8_begin(p, watch, nw, on_kind, g);
    for (long o = 0; o < len; o += chunk) r8_feed(p, body + o, (int)(len - o < chunk ? len - o : chunk));
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : "fixtures/jma";
    static const int CHUNKS[] = { 1 << 30, 1, 7, 512 };
    long len;
    got_t g; r8_t p;

    /* 熊本 2026-12-19: strong-wind advisory (15) 発表 for two areas of 天草・芦北;
     * 熊本市 (4310000) has nothing in force; landslide (29) was cleared for some. */
    char *kum = slurp(dir, "r8_430000_20261219.json", &len);
    printf("r8_430000_20261219.json\n");
    for (int c = 0; c < 4; c++) {
        const uint32_t w[] = { 4310000, 4321500, 4320211 };
        run(kum, len, CHUNKS[c], w, 3, &g, &p);
        check(r8_ok(&p), "is an r8 array");
        check(p.areas_seen == 15, "three areas x five reports seen");
        check(count_active(&g, 4310000) == 0, "熊本市: nothing in force");
        check(count_active(&g, 4321500) == 1 && has(&g, 4321500, "15", "発表"), "天草市: 強風注意報 発表 only");
    }
    free(kum);

    /* 東京 2026-12-19: wave advisory (16) 継続 for the Izu islands, 解除 for one. */
    char *tok = slurp(dir, "r8_130000_20261219.json", &len);
    printf("r8_130000_20261219.json\n");
    for (int c = 0; c < 4; c++) {
        const uint32_t w[] = { 1310100, 1336200, 1336100 };
        run(tok, len, CHUNKS[c], w, 3, &g, &p);
        check(r8_ok(&p), "is an r8 array");
        check(count_active(&g, 1310100) == 0, "千代田区: nothing in force");
        check(count_active(&g, 1336200) == 1 && has(&g, 1336200, "16", "継続"), "利島村: 波浪注意報 継続 only");
        check(count_active(&g, 1336100) == 0 && has(&g, 1336100, "16", "解除"), "大島町: 波浪注意報 解除, so not in force");
    }
    free(tok);

    /* An HTML page with status 200 (seen for Tokyo on 2026-12-18) is not "no alerts". */
    const char *html = "<!DOCTYPE html><html><body>\"areaCode\":\"1310100\"</body></html>";
    run(html, (long)strlen(html), 5, (const uint32_t[]){ 1310100 }, 1, &g, &p);
    printf("html body\n");
    check(!r8_ok(&p), "rejected");

    /* Nested members must not leak: a kind whose properties carry their own codes. */
    const char *nest = "[{\"warning\":{\"class20Items\":[{\"areaCode\":\"0121400\",\"kinds\":[{\"code\":\"02\",\"status\":\"発表\","
                       "\"properties\":[{\"type\":\"風危険度\",\"significancyPart\":{\"locals\":[{\"areaName\":\"陸上\",\"code\":\"30\"},"
                       "{\"areaName\":\"海峡\",\"code\":\"20\"}]}},{\"type\":\"風\"}]},{\"status\":\"発表警報・注意報はなし\"}]},"
                       "{\"areaCode\":\"0121500\",\"kinds\":[{\"additions\":[\"x\"],\"status\":\"警報から注意報\",\"code\":\"13\"}]}]}}]";
    printf("nested kinds\n");
    for (int c = 0; c < 4; c++) {
        run(nest, (long)strlen(nest), CHUNKS[c], (const uint32_t[]){ 121400, 121500 }, 2, &g, &p);
        check(g.n == 3, "three kinds reported");
        check(has(&g, 121400, "02", "発表") && has(&g, 121400, "", "発表警報・注意報はなし"), "outer code kept, nested codes ignored");
        check(has(&g, 121500, "13", "警報から注意報") && count_active(&g, 121500) == 1, "downgraded warning stays in force; key order free");
    }

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
