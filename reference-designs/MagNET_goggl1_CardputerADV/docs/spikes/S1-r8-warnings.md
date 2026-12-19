# Spike S1: JMA r8 warnings (2026-12-19)

**Question.** What do the r8 warning files contain, what do the `kinds[].code` values mean, and
why did Tokyo (`r8/130000.json`) return HTML on 2026-12-18?

**Answer, in short.** Tokyo now returns JSON; the HTML reply was transient. An office file is a
list of reports, one per hazard type, and the device must merge them. JMA's own page script holds
the code table, now in `tools/jma_codes.json`. Conditional GET works, so the device can poll its
own office file directly.

## 1. File shape

`https://www.jma.go.jp/bosai/warning/data/r8/{office}.json` is a JSON **array**, one element per
report type (`dataTypeCode`). Each element is the **latest** report of that type for the office,
however old: a type with nothing in force for months still appears, with 解除 or
発表警報・注意報はなし.

| dataTypeCode | Hazards | Present |
|---|---|---|
| VPWW55 | rain (大雨) | nearly every office (57 of 58 today) |
| VPWW56 | landslide (土砂災害) | nearly every office (57) |
| VPWW57 | tide (高潮) | coastal offices only (7 of 58 today) |
| VPWW58 | wind, wind with snow (暴風・強風, 暴風雪・風雪) | every office (58) |
| VPWW59 | waves (波浪) | coastal offices (50) |
| VPWW60 | snow (大雪) | snowy offices only (16 of 58) |
| VPWW61 | thunder, fog, avalanche, ice and snow accretion, and the other advisories | every office (58) |

Each report has `warning.class10Items[]` and `warning.class20Items[]`, each item
`{areaCode, kinds:[{code?, status}]}`. A kind with no `code` and status 発表警報・注意報はなし
means nothing of this type is in force there.

**Rule.** For one class20 area, the kinds in force are the union, over all reports in the file,
of kinds whose `status` is 発表 or 継続. 解除 means that kind just ended (T3 info, "your own
warnings being cleared"). The tier of the area is the highest level among the kinds in force.

Sizes: 21 KB (熊本, 430000) and 27 KB (東京, 130000), 4–6.5 KB per report, against 1.1–1.5 KB
measured the day before. The device must stream-parse: scan for `"areaCode":"<ours>"` in each
report and read that item's `kinds` only. It never holds the whole file.

## 2. Code table

From the script on `www.jma.go.jp/bosai/warning/` (object `h`: code → `{elem, level}`).
Levels: **20** 注意報 (警戒レベル2), **30** 警報 (3), **40** 危険警報 (4, new with the 2026 reform,
rain, landslide and tide only), **50** 特別警報 (5).

| Hazard | 20 | 30 | 40 | 50 |
|---|---|---|---|---|
| rain 大雨 | 10 | 03 | 43 | 33 |
| landslide 土砂災害 | 29 | 09 | 49 | 39 |
| tide 高潮 | 19 | 08 | 48 | 38 |
| wind 強風 / 暴風 | 15 | 05 | | 35 |
| wind with snow 風雪 / 暴風雪 | 13 | 02 | | 32 |
| snow 大雪 | 12 | 06 | | 36 |
| waves 波浪 | 16 | 07 | | 37 |
| thunder 14, snow melt 17, fog 20, dry air 21, avalanche 22, low temperature 23, frost 24, ice accretion 25, snow accretion 26 | ✓ | | | |

Every code in the national `map.json` of 2026-12-19 (303 reports) is in the table. The pre-2026
meanings carried over unchanged for the codes they share. Flood (洪水) has its own product and
code table (`flood/data/r8/`), which reuses 20–22 with other meanings; it never appears in
warning files.

`tools/jma_codes.json` generates `jp_codes.h` in P2. An unknown code is still treated as T1 with
its raw code shown (FSD §6.2).

## 3. Polling

The office file is served with `etag`, `last-modified` and `cache-control: max-age=60`. A
request with `If-None-Match` returns **304** when nothing changed. So the alert job polls its own
office file every 60 s with the ETag and parses only on 200. This replaces the
`map_time.json` → office plan: `map_time` changes whenever any office in Japan issues anything,
so it would trigger needless 27 KB downloads. A 200 whose body does not start with `[` is a
failure, not "no alerts".

## 4. For spike S2

class20 codes are not always `muniCd + "00"`. In `area.json` (1 805 class20 areas), 40
municipalities are split into sub-areas, for example 八代市西部 `4320211` and 八代市東部
`4320212`, and designated cities use the whole city (熊本市 `4310000`). The
locator needs a table that maps a GSI `muniCd` to the class20 codes covering it (one or more),
built from `area.json`; when there are several, the device watches all of them and takes the
highest tier.

## Fixtures

`fixtures/jma/r8_130000_20261219.json` (東京: 継続 and 解除 for waves) and
`fixtures/jma/r8_430000_20261219.json` (熊本: 発表 for strong wind) for the P2 parser tests.
