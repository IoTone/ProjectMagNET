/*
 * test_quake.c: host test for the P2PQuake reader (tools/host_tests.sh).
 * The recorded file holds two reports; only the first (newest) is read.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quake_parse.h"

static int fails;
static void check(int ok, const char *what) { if (!ok) { printf("  FAIL %s\n", what); fails++; } }

static bool run(const char *body, long len, int chunk, const char *pref, quake_t *q)
{
    static quake_parser_t p;
    quake_begin(&p, pref);
    for (long o = 0; o < len; o += chunk) quake_feed(&p, body + o, (int)(len - o < chunk ? len - o : chunk));
    return quake_end(&p, q);
}

int main(int argc, char **argv)
{
    char path[512];
    snprintf(path, sizeof path, "%s/p2pquake_551_20261219.json", argc > 1 ? argv[1] : "fixtures/jma");
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return 2; }
    static char body[65536];
    long len = (long)fread(body, 1, sizeof body - 1, f);
    fclose(f);
    static const int CHUNKS[] = { 1 << 30, 1, 7, 512 };
    quake_t q;

    printf("p2pquake_551_20261219.json\n");
    for (int c = 0; c < 4; c++) {
        check(run(body, len, CHUNKS[c], "福井県", &q), "parsed");
        check(!strcmp(q.time, "2026/12/19 12:43:00") && !strcmp(q.name, "福井県嶺北"), "time and hypocentre of the first report");
        check(q.mag10 == 27 && q.max_scale == 10 && !q.tsunami, "M2.7, max scale 1, no tsunami");
        check(q.pref_scale == 10, "福井県 observed scale 1");
        check(run(body, len, CHUNKS[c], "静岡県", &q) && q.pref_scale == 0, "静岡県 is in the second report only: not counted");
    }

    /* a strong quake: several points per prefecture, the highest wins; key order as served */
    const char *big = "[{\"code\":551,\"earthquake\":{\"domesticTsunami\":\"Warning\",\"hypocenter\":{\"depth\":10,\"magnitude\":7.3,"
                      "\"name\":\"熊本県熊本地方\"},\"maxScale\":70,\"time\":\"2026/04/16 01:25:00\"},\"id\":\"x\",\"points\":["
                      "{\"addr\":\"a\",\"isArea\":false,\"pref\":\"熊本県\",\"scale\":55},{\"addr\":\"b\",\"isArea\":false,\"pref\":\"福岡県\",\"scale\":45},"
                      "{\"addr\":\"c\",\"isArea\":false,\"pref\":\"熊本県\",\"scale\":70},{\"addr\":\"d\",\"isArea\":false,\"pref\":\"福岡県\",\"scale\":40}]}]";
    printf("strong quake\n");
    for (int c = 0; c < 4; c++) {
        check(run(big, (long)strlen(big), CHUNKS[c], "福岡県", &q) && q.pref_scale == 45, "福岡県 highest is 5弱");
        check(q.max_scale == 70 && q.mag10 == 73 && q.tsunami, "max 7, M7.3, tsunami flagged");
        check(run(big, (long)strlen(big), CHUNKS[c], "熊本県", &q) && q.pref_scale == 70, "熊本県 highest is 7");
    }
    check(!strcmp(shindo_ja(45), "5弱") && !strcmp(shindo_ja(70), "7"), "scale names");

    const char *html = "<html>\"code\":551 \"earthquake\":{</html>";
    printf("html body\n");
    check(!run(html, (long)strlen(html), 9, "福岡県", &q), "rejected");

    /* tsunami */
    static const struct { const char *file, *pref; int grade; const char *area; bool cancelled; int n; } T[] = {
        { "p2pquake_tsunami_watch_20260608.json", "千葉県", TSU_WATCH, "千葉県九十九里・外房", false, 18 },
        { "p2pquake_tsunami_watch_20260608.json", "福岡県", TSU_NONE, "", false, 18 },
        { "p2pquake_tsunami_ariake_20260728.json", "福岡県", TSU_WATCH, "有明・八代海", false, 1 },
        { "p2pquake_tsunami_ariake_20260728.json", "大分県", TSU_NONE, "", false, 1 },
        { "p2pquake_tsunami_cancel_20260728.json", "福岡県", TSU_NONE, "", true, 0 },
    };
    for (unsigned k = 0; k < sizeof T / sizeof T[0]; k++) {
        snprintf(path, sizeof path, "%s/%s", argc > 1 ? argv[1] : "fixtures/jma", T[k].file);
        f = fopen(path, "rb");
        if (!f) { perror(path); return 2; }
        len = (long)fread(body, 1, sizeof body - 1, f);
        fclose(f);
        printf("%s for %s\n", T[k].file, T[k].pref);
        for (int c = 0; c < 4; c++) {
            static tsunami_parser_t tp;
            tsunami_t ts;
            tsunami_begin(&tp, T[k].pref);
            for (long o = 0; o < len; o += CHUNKS[c]) tsunami_feed(&tp, body + o, (int)(len - o < CHUNKS[c] ? len - o : CHUNKS[c]));
            check(tsunami_end(&tp, &ts), "parsed");
            check(ts.grade == T[k].grade && !strcmp(ts.area, T[k].area), "grade and area for the prefecture");
            check(ts.cancelled == T[k].cancelled && ts.n_areas == T[k].n && ts.time[0], "cancelled flag, area count, issue time");
            if (T[k].grade) check(!strcmp(ts.height, "１ｍ"), "expected height");
        }
    }
    {
        const char *major = "[{\"areas\":[{\"firstHeight\":{\"condition\":\"ただちに津波来襲と予測\"},\"grade\":\"Warning\",\"immediate\":true,"
                            "\"maxHeight\":{\"description\":\"３ｍ\",\"value\":3},\"name\":\"福岡県瀬戸内海沿岸\"},{\"firstHeight\":{},\"grade\":\"MajorWarning\","
                            "\"immediate\":true,\"maxHeight\":{\"description\":\"巨大\"},\"name\":\"福岡県日本海沿岸\"}],\"cancelled\":false,\"code\":552,"
                            "\"issue\":{\"source\":\"気象庁\",\"time\":\"2026/01/01 16:22:00\",\"type\":\"Focus\"},\"time\":\"2026/01/01 16:22:10.1\"},{\"areas\":[{\"grade\":\"Watch\",\"name\":\"福岡県X\"}]}]";
        static tsunami_parser_t tp;
        tsunami_t ts;
        printf("major warning\n");
        for (int c = 0; c < 4; c++) {
            tsunami_begin(&tp, "福岡県");
            long L = (long)strlen(major);
            for (long o = 0; o < L; o += CHUNKS[c]) tsunami_feed(&tp, major + o, (int)(L - o < CHUNKS[c] ? L - o : CHUNKS[c]));
            check(tsunami_end(&tp, &ts) && ts.grade == TSU_MAJOR && !strcmp(ts.area, "福岡県日本海沿岸") && !strcmp(ts.height, "巨大"), "highest grade wins");
            check(ts.n_areas == 2 && !strcmp(ts.time, "2026/01/01 16:22:00"), "only the first report is read");
        }
        check(tsunami_area_in_pref("東京湾内湾", "東京都") && !tsunami_area_in_pref("東京湾内湾", "静岡県") && tsunami_area_in_pref("北海道太平洋沿岸東部", "北海道"), "area table");
    }

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
