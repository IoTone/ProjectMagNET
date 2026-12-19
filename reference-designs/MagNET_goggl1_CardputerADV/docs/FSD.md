# 天気時計 (Tenki-dokei): functional specification (FSD)

**Name:** 天気時計 (*tenki-dokei*, "weather clock"). It is shown in Japanese on the boot screen and the About page.
The Bluetooth name, OTA target, bundle name and file names use the ASCII form `tenki-dokei`, because
BLE tools and platform caches handle ASCII names reliably.
**Platform:** goggl1 firmware on the Cardputer-Adv.
**Status:** draft, revised 2026-12-18 with your answers to the first review (§14), and 2026-12-19 for
installing under M5Launcher (§11, decisions 12 and 13). P0 bring-up is done (commit `081a780`).
On the device since 2026-12-19, from P1 to P3 in part: network, clock, location, AMeDAS, forecast,
r8 warnings, P2PQuake, the EEW link, the takeover screens and a first Platform face. Sound (chime, alarm, quiet hours)
is in but its loudness is not measured (S6). Panel care (Active, Ambient with the sky, Night, orbit,
04:00 refresh) and the weather on the ambient sky (rain, snow, wind, fog, stars, moon, lightning) are in;
the wear counters are not. The Sky and Clock faces are in (tap to cycle). Not yet: the Forth bundle and OTA port. The BLE console is deferred (decision 14).
**Companion:** [`UI-DESIGN-BRIEF.md`](UI-DESIGN-BRIEF.md) covers the look, the faces and the motion.
This document covers what the device does, where the data comes from, and how the code is split.

---

## 1. What we are building

A desk and wall clock with weather, built from a Cardputer-Adv and the 2.8" external TFT from
the Diana MiniPC build. It runs on USB power. It does four things:

1. **Shows the time so it can be read across a room.** This is the external screen's main job.
2. **Shows the weather that was actually observed near you**, from the nearest JMA AMeDAS
   station, next to the forecast for the next hours.
3. **Watches Japan's official alerts for your municipality**: weather warnings and advisories
   (警報・注意報・特別警報), earthquakes including Earthquake Early Warning, and tsunami. It
   makes a sound **only** when an alert needs your attention. Severe weather gets a soft,
   original platform chime. A real emergency gets a real alarm (§6.3).
4. **Takes care of both panels.** When nobody is using it, it moves into an ambient mode that
   keeps animating, keeps the clock readable, shifts pixels, and dims for the night.

It makes no other sound: no boot sound, no key clicks, no hourly chime, and no sound when an
alert ends.

### 1.1 Design principles

- **Calm by default, centre stage when it matters** (Weiser and Brown's "calm technology"). The
  clock and the weather stay at the edge of your attention. An alert takes over both screens,
  and once you acknowledge it, it moves back to the edge.
- **Observed before forecast.** The big number is the temperature a real station measured, with
  its age shown. The forecast comes second and is labelled as a forecast.
- **Official sources, cited on screen.** "出典: 気象庁" is shown wherever JMA data is shown.
- **Same split as goggl1:** C firmware provides capabilities, and a Forth bundle decides what the
  device shows (§9). Faces, layouts and screensaver choreography can all be changed at the
  `ok>` prompt.
- **No account and no key, and nothing leaves the device beyond what each request needs.**
  Coordinates are rounded to about 1 km before they are sent (as in goggl1 §3.2).

### 1.2 Not in scope

- **This is not a certified emergency receiver.** Earthquake Early Warning (緊急地震速報, EEW)
  is in scope and on by default in Japan, but it is best effort (§6.4) and the device says so
  in Settings and on the About page. A phone, TV or radio remains the primary source of
  life-safety alerts.
- Battery operation. The device runs on USB. The internal battery may be present, but no work
  goes into power-saving beyond panel care.
- Voice, AI and Diana's assistant features. This is a separate firmware.

---

## 2. Review of the inputs

### 2.1 Hardware (Diana integrator's guide)

| Item | Fact that shapes this design |
|---|---|
| Cardputer-Adv | ESP32-S3FN8, 8 MB flash, **no PSRAM** (about 320 KB internal SRAM is the entire heap) |
| Internal screen | ST7789V2 1.14" 240×135 IPS on its own SPI bus. Backlight on G38 (LEDC ch 7) |
| External screen | ILI9341 2.8" 320×240 on the EXT socket. The SPI bus is **shared** with the microSD card (SCK 40, MOSI 14, MISO 39). CS 5, DC 4, RST 3, BL 6 (PWM, LEDC ch 6). The panel does not answer the ID command; use Diana's MADCTL table |
| Touch | XPT2046 resistive on the same bus, CS 13, IRQ 15. Detect by pressure; calibrate per unit |
| Bus rules | (1) drive all three CS lines high before any traffic; (2) mount SD **before** the display; (3) one bus object with transactions; no DMA; display at 20–40 MHz, touch at 1 MHz, SD at 10 MHz |
| Keyboard | TCA8418 on the internal I2C bus (G8/G9), which it shares with the ES8311 codec and the BMI270 IMU |
| Audio | ES8311 codec and a small speaker. Diana's bench work on power sequencing (DAC muted before enable) is what keeps it from popping |
| Panel types | The external module is a **TN** panel: colour shifts off-axis and mid-greys invert. The internal panel is IPS |

### 2.2 goggl1 (what carries over)

goggl1 (`OpenWR/projects/prototypes/esp32c3_beetle_goggl1`, fw 0.5.x) is a complete weather HUD
on ESPIDFORTH. This is what it gives us:

| goggl1 module | Reuse | Change needed |
|---|---|---|
| `net_words.c`: WiFi STA, SNTP, NVS key/value, HTTP GET | **As is** | S3 sdkconfig |
| `wx_words.c`: ipinfo→ip-api geolocation, Open-Meteo hourly, integer model, NVS cache, `geo!` override | **Extend** | Add daily sunrise and sunset, an optional `models=jma_seamless`, and 12 hourly slots |
| `wx_sched.c`: one scheduler task, backoff, `hud-tick` hook, 200 ms `hud-anim` hook | **Extend** | Becomes `sched.c` with more jobs (§7) and new hooks (§9.3) |
| `bundle.c`: capture, apply with rollback, store in NVS, re-apply at boot | **As is** | Raise the size cap. Faces plus saver will be 15–25 KB, more than goggl1's 6.7 KB |
| `ble_console.c` (NUS `ok>` over BLE, 3-minute pairing window) | **Deferred** (2026-12-19, decision 14) | Not needed for now; Bluetooth is not compiled in. If it returns: only if the DRAM budget allows (§10). Tear BLE down after WiFi is up, as the hive peers do |
| `ota_mnpkg.c`, `ota_words.c` (signed `.mnpkg`, rollback) | **Adapt** | New target string `tenki-dokei`. Under Launcher the verified image goes to the SD card, not to a second slot (§11.1) |
| `ssd1309.c`, `goggle_words.c` | **Replace** | Two colour TFTs through M5GFX (§8) |
| `forth/weather-hud/*.fs` | **Port the logic, not the pixels** | `first-rain`, `tmin`/`tmax`, the particle effects in `30-anim.fs` and the freshness rule carry over. Layouts are new |

### 2.3 Diana (how location was done)

`DianaNet::locate()` calls `http://ip-api.com/json/?fields=status,lat,lon,city,offset` over
**plain HTTP**. It takes lat/lon, city and the UTC offset, and sets NTP from that offset unless a
POSIX TZ is configured. Named places go through Open-Meteo geocoding
(`geocoding-api.open-meteo.com/v1/search`). Diana's own SKILLS.md lists the plain-HTTP location
lookup as known issue 7.

**Decision:** use goggl1's order: **ipinfo.io over HTTPS first, ip-api.com as the fallback**. Add
Diana's idea of a named-place lookup, because the Cardputer has a keyboard: typing
`kumamoto` or a postal code and choosing from the results is the manual override (§5.3). The
timezone is fixed to `JST-9` whenever the resolved country is JP. Elsewhere the offset comes from
Open-Meteo, as in goggl1.

---

## 3. Users and situations

| Situation | What they need from the device |
|---|---|
| Across the room, glancing | The time, at 3–4 m, in under a second. Whether anything is wrong |
| At the desk | Current conditions, the next hours, and today's warnings in detail. Changing settings |
| Asleep, nearby | Darkness and silence. Nothing on screen bright enough to light the room. The alarm for a real emergency; nothing else until morning (§6.2) |
| Something is happening | One clear statement: what, where, how serious, since when, from whom. A way to acknowledge it |
| Away for days | A device that has kept running, is not damaged by static content, and has not chimed for nothing |

---

## 4. Functional requirements

IDs are for traceability in tests and in the UI brief.

### 4.1 Clock

| ID | Requirement |
|---|---|
| CLK-1 | The external screen shows HH:MM with digits **at least 110 px tall** (≈20 mm on this panel; readable at about 3.5 m) in every non-alert face |
| CLK-2 | 24-hour by default (the norm in Japan). 12-hour can be chosen |
| CLK-3 | Time comes from SNTP and is resynced hourly. Before the first sync the clock shows `--:--` and never a wrong time (goggl1 rule) |
| CLK-4 | Date with weekday in JP and EN (`12月18日(金)` / `Fri 18 Dec`) |
| CLK-5 | Seconds appear only on the internal screen, or as a progress ring. Changing seconds digits on the big face would keep the eye busy for no reason |
| CLK-6 | If the clock has not synced for 24 hours, a small "clock unsynced" mark is shown (not a chime) |

### 4.2 Observed weather (実況)

| ID | Requirement |
|---|---|
| OBS-1 | Show the latest AMeDAS reading from the nearest station that measures temperature: temp, humidity, wind speed and direction, 1-hour precipitation, and snow depth where the station measures it |
| OBS-2 | Show the station name (JP/EN), its distance, and the observation time. Readings older than 30 min are marked; readings older than 2 h are not shown as current |
| OBS-3 | Use JMA's quality flag (second element of each `[value, flag]` pair). A non-zero flag means the value is not shown |
| OBS-4 | Outside Japan, fall back to Open-Meteo `current=` and label it "model, not station" |
| OBS-5 | Track the day's high and low with their times (JMA provides `maxTemp`, `minTemp` and their times) |

### 4.3 Forecast

| ID | Requirement |
|---|---|
| FC-1 | Hourly, for the next 12 h: condition (WMO code), temperature, chance of precipitation, wind (goggl1 model extended) |
| FC-2 | Today's sunrise and sunset, which drive the colour of the sky in ambient mode and the night schedule |
| FC-3 | JP text summary from JMA's prefecture forecast (`forecast/{office}.json`, e.g. 「くもり　夜　晴れ」) when JP is the display language |
| FC-4 | "Next change" sentences derived on the device: `雨 17:00から` / `Rain from 17:00`, `風 強まる 52 km/h` |

### 4.4 Alerts

| ID | Requirement |
|---|---|
| ALR-1 | Watch JMA warnings, advisories and emergency warnings for the user's **municipality (class20)** and its forecast area (class10) |
| ALR-2 | Watch earthquake reports (震度速報, 震源・震度情報) and tsunami warnings and advisories |
| ALR-3 | Classify each into a tier (§6.2). T0 sounds the alarm, T1 the chime, T2 and T3 make no sound |
| ALR-4 | Sound only on **new issuance or upgrade** (発表, or a move to a higher tier). Never for 継続 (continuing) or 解除 (cleared) |
| ALR-5 | An alert takes over both screens until it is acknowledged (any key, G0, or a tap). Afterwards it stays as a badge until it is cleared at the source |
| ALR-6 | Every alert shows: type, area, issued time, issuing office, and "出典: 気象庁" |
| ALR-7 | If the alert feed cannot be reached for more than 10 min, show "alerts offline" in the status bar. Silence must never be mistaken for "all clear" |
| ALR-8 | Keep an alert log of the last 32 events in NVS, readable on the internal screen and with `alerts.` at `ok>` |

### 4.5 Panel care and screensaver

| ID | Requirement |
|---|---|
| SAV-1 | Modes: **Active** → **Ambient** → **Night**, each with its own brightness and content (§8.4) |
| SAV-2 | Nothing static: every element on either panel moves by at least 1 px (pixel orbit) at least every 3 min in Ambient and Night |
| SAV-3 | The internal screen's backlight turns off after 60 s idle in Ambient (configurable). The external screen never fully darkens by default, because it is the clock |
| SAV-4 | Brightness follows the sun (sunrise and sunset from FC-2) plus user quiet hours. There is no light sensor |
| SAV-5 | The ambient animation draws the observed conditions: rain, snow, wind, fog, clear night. It is ported from goggl1 `30-anim.fs` |
| SAV-6 | The bus is never saturated: the animation is capped so that touch polling and SD access keep their timing (§8.3) |
| SAV-8 | The moon's phase is shown at night. Night mode: a small moon drawn in the night palette in the top right corner, with its age in days beside it (`月齢 10`), moving with the clock's orbit. Ambient after dark: a larger moon in natural colour in the top corner the date is not in, when the sky is clear. The phase is computed on the device from the date (mean synodic month, good to about half a day); it needs the clock but no network. Lit on the right while waxing, as seen from Japan |
| SAV-7 | Any key, a tap or G0 returns to Active. The key that wakes the device is swallowed and does nothing else (Diana's rule) |

### 4.6 Interaction and settings

| ID | Requirement |
|---|---|
| UI-1 | All settings can be reached from the keyboard on the internal screen, and also as Forth words |
| UI-2 | Language: **JP by default**. EN, or alternating (the station-display style: JP and EN swap every 4 s), can be chosen in Settings |
| UI-3 | Location: auto (IP), search by name or postal code, or enter lat/lon |
| UI-4 | Chime: per-tier on/off, volume, quiet hours, and a test (`chime-test`) |
| UI-5 | WiFi: Diana-style setup (§11) and `wifi!` at `ok>` |
| UI-6 | `ok>` prompt on USB, on the internal screen with the keyboard (Fn+`), (BLE console deferred, decision 14) |

### 4.7 Start-up splash

| ID | Requirement |
|---|---|
| BOOT-1 | At power-up, the external panel shows the IoTone, Inc. retro logo drafted onto blueprint paper (brief §12), with no sound |
| BOOT-2 | The internal panel shows the real boot log, one line per step as it finishes, with failures in amber and a short reason |
| BOOT-3 | The splash lasts at least 3 s and at most 8 s, and ends when WiFi, the clock and the first JMA fetch are ready. Any key or tap skips it. With no WiFi credentials stored, it ends on the WiFi setup page |
| BOOT-4 | While waiting, the logo's gear turns one tooth every 500 ms as the progress indicator |
| BOOT-5 | The logo comes from `assets/generated/splash_logo.h` (6.5 KB flash), generated by `tools/gen_splash_logo.py`. Any RAM the splash uses (32 KB for the gear's polar table, allocated before WiFi and BLE) is freed before the first face is drawn |
| BOOT-6 | The splash is drawn by C, not the Forth bundle, so a broken or missing bundle still boots with the logo and the boot log |

### 4.8 Sound

| ID | Requirement |
|---|---|
| SND-1 | The only sounds are the T1 chime and the T0 alarm in §6.3, plus the explicit `chime-test` and `alarm-test` |
| SND-2 | The codec stays powered down between chimes. Power sequencing follows Diana's ES8311 notes so there is no pop when it comes up or goes down |
| SND-3 | The chime is moderate and quiet hours lower it further. The alarm is loud and ignores quiet hours and mute |
| SND-4 | Both sounds are original. The chime is not a railway company's 発車メロディ (copyrighted, station-specific works). The alarm is not a copy of NHK's EEW chime or the phone network's ETWS tone (§6.3) |

---

## 5. Location

### 5.1 Pipeline

```
          ┌─────────────── once per network join ────────────────┐
WiFi up → │ ipinfo.io (HTTPS) ──fail──▶ ip-api.com (HTTP)         │ → lat, lon, city, country
          └───────────────────────────────────────────────────────┘
                 │  (skipped entirely when the user has set a location)
                 ▼
country == JP ?──no──▶ Open-Meteo only (forecast + current). Alerts off, "JP only" note.
                 │ yes
                 ▼
GSI reverse geocoder  LonLatToAddress?lat=&lon=  → muniCd "13101"        (61 bytes)
                 ▼
on-device table: class20 = muniCd+"00" → class15 → class10 → office     (§5.2)
                 ▼
on-device table: nearest AMeDAS station with temp ("elems" bit 1)       (§5.2)
                 ▼
NVS: lat4, lon4, city, muniCd, class20, class10, office, amedas_id, source
```

All of this was checked against live endpoints on 2026-12-18 (§13). The GSI result for central
Tokyo was `{"results":{"muniCd":"13101","lv01Nm":"丸の内一丁目"}}`. `area.json` maps class20
`1310100` to 千代田区 with parent `130011`.

**IP location error.** goggl1 measured two services placing the same network about 6 km apart.
That is fine for weather, but it can be wrong about the municipality, and the municipality decides
which warnings apply. So:

- The first boot shows "Location: 千代田区 (from IP). Correct?". **Enter** confirms; **L** opens
  search.
- A municipality that came from IP is marked `≈` in settings until someone confirms it.

### 5.2 Lookup tables

`area.json` (262 KB) and `amedastable.json` (189 KB) cannot be parsed in RAM on a part with no
PSRAM. `tools/gen_jma_tables.py` turns them into packed tables at build time, and they ship in
flash:

| Table | Entries (approx.) | Record | Size |
|---|---|---|---|
| class20 → class10 → office, with JP and EN names | ~1 900 | codes as u32, plus a string-pool offset | ≈ 45 KB with names |
| AMeDAS stations measuring temperature | ~920 | id u32, lat/lon as i32 ×10⁴, elems u8, name offsets | ≈ 28 KB |

The tables are compiled into the app image as `const` data, so they live in flash and cost no
RAM (about 73 KB of a 1.5 MB image). Launcher cannot create a custom data partition (§11.1), so
the earlier `jmatab` partition is gone. A file `/tenki-dokei/jma/*.bin` on the SD card, if
present and newer, overrides the built-in copy, so a table can still be refreshed without new
firmware. Station moves and municipal mergers are rare; regenerating twice a year is enough.

**Designated cities (政令市).** GSI may return a ward code (e.g. 熊本市中央区 `43101`) where
JMA's class20 uses the whole city (`4310000`, seen in the live r8 file for 熊本). And 40
municipalities are split into several class20 areas (八代市西部 `4320211`, 八代市東部 `4320212`).
So the table maps a `muniCd` to every class20 area that covers it, and the device takes the
highest tier among them (spike S1 §4). Spike S2 confirms the rule for wards.

### 5.3 Manual location

- **Search (keyboard):** typing a romaji or English name calls Open-Meteo geocoding
  (`count=5&language=ja`, as in `DianaNet::weatherFor`), and the user picks from the five results.
  A 7-digit postal code is resolved through the same search. If that turns out unreliable, it can
  go through the on-device table plus a small postal-prefix table (decided in spike S2).
- **Forth:** `geo!` (goggl1) still works. `muni!` ( n -- ) sets the class20 code directly for
  people who know it.
- A manual location turns IP lookup off for good, as in goggl1.

---

## 6. Alerts

### 6.1 Sources (live-checked 2026-12-18)

| Feed | Endpoint | Size | Poll | Notes |
|---|---|---|---|---|
| Warnings for one office | `jma.go.jp/bosai/warning/data/r8/{office}.json` | **21–27 KB** (304 when unchanged) | 60 s, `If-None-Match` | An array with the latest report of each hazard type (VPWW55–61), each with `warning.class10Items[]` and `class20Items[]` and `kinds[{code,status}]`; `status` is 発表 / 継続 / 解除. Merged and stream-parsed as in spike S1 |
| Earthquake and tsunami | `api.p2pquake.net/v2/history?codes=551&codes=552&limit=3` | ≈ 0.7 KB per item | 60 s | P2P地震情報: JMA data relayed as JSON. `maxScale`, hypocentre, `points[]` with prefecture and scale |
| Tsunami (backup) | `jma.go.jp/bosai/tsunami/data/list.json` | 3.7 KB | 120 s | Only used when P2PQuake is down |
| EEW | `api.wolfx.jp/jma_eew.json`, or a WebSocket (Wolfx or P2PQuake 556) | 0.9 KB | push | §6.4 |

**Important, found during this review:** the older endpoint `bosai/warning/data/warning/{office}.json`,
which most hobby projects and tutorials use, **stopped updating on 2026-05-28**. Its
`reportDatetime` is frozen on that date for Tokyo, Osaka, Kumamoto and Hokkaido. JMA's own page
now reads `data/r8/…` (Reiwa 8, the 2026 disaster-information reform). Anything copied from older
code would look like it works and would never report an alert.

On 2026-12-18 `r8/130000.json` (Tokyo) returned an HTML page with status 200; a day later it was
JSON again (spike S1, [`spikes/S1-r8-warnings.md`](spikes/S1-r8-warnings.md)). The parser still
treats a 200 whose body is not a JSON array as a **failure**, not as "no alerts".

### 6.2 Tiers

| Tier | Contents | Screens | Sound (default) |
|---|---|---|---|
| **T0 Emergency** | 特別警報 (any). 大津波警報 / 津波警報 for your coast. Shindo 5− or more **in your prefecture**. EEW (警報) for your area | Takeover on both, maximum brightness, red | **Alarm** (§6.3.2). Plays during quiet hours and when muted |
| **T1 Warning** | 警報 (the r8 危険警報 and 警報 levels). 津波注意報. Shindo 4 in your prefecture | Takeover on both, amber | **Chime** ×1. Silent during quiet hours (takeover only); chimes at the end of quiet hours if still active |
| **T2 Advisory** | 注意報 (thunder, strong wind, heavy rain advisory, dry air, frost, …) | Badge plus ticker line. No takeover | None |
| **T3 Info** | Earthquakes felt elsewhere in Japan with Shindo 3 or more. Your own warnings being cleared | Ticker line only | None |

The T1 chime and the takeovers can be changed in Settings (UI-4). The T0 alarm cannot be
switched off from the keyboard; only `alarm-off` at `ok>` disables it, and the status bar then
shows a struck-out bell.

**Code table.** Spike S1 extracted it from JMA's page script into `tools/jma_codes.json`, which
generates `jp_codes.h`. Each code has a hazard and a level: 20 注意報 → T2, 30 警報 → T1,
40 危険警報 → T1, 50 特別警報 → T0. An unknown code is treated as **T1 with its raw code shown**:
a false chime is better than missing one.

### 6.3 Sounds

There are two sounds, and they are meant to feel different: the chime says "have a look when
you can"; the alarm says "act now".

#### 6.3.1 The chime (T1 severe weather)

An original, soft platform-style chime, in the spirit of a Japanese station PA chime.

- **Motif:** three bell tones rising, then one falling: **E5 → G♯5 → B5 … E5**. The notes are
  140 ms apart and the last note is held. Each note is an FM bell (carrier:modulator 1:3.5,
  modulation index decaying from 2.5 to 0 over 400 ms) with an exponential amplitude decay
  (τ = 450 ms), plus a quiet octave partial for shimmer. Total length is about 1.6 s.
- It plays once per new T1 alert.
- **Volume:** the default is 35 % of the codec's safe maximum (Diana caps the volume to avoid
  brown-out). Quiet hours use 20 % for the deferred chime at their end.
- **Synthesis:** computed on the fly in 256-sample blocks at 48 kHz into the I2S DMA (48 kHz
  stereo is the clock arrangement the ES8311 is known to work with on this board; it has no MCLK pin). No sample
  files and no PSRAM.
- **Before release**, the motif is played to a few people to check that no one mistakes it for a
  real station or EEW sound. Swapping the notes is a one-line change (`chime-notes` in Forth).

#### 6.3.2 The alarm (T0 emergency, EEW)

A real alarm: urgent, loud and impossible to sleep through, but still original.

- **Pattern:** a burst of five rising pulses (A5, C♯6, E6, A6, A6), each 120 ms on and 60 ms
  off, in a 3 + 2 rhythm with a 250 ms gap. That is the structure of the IEC 60601-1-8
  "high priority" alarm burst, a published standard pattern that people read as urgent. Each
  pulse is a square-ish tone, band-limited to its first five harmonics so it carries well on the
  Cardputer's small speaker and is easy to locate in a room.
- **Repetition:** bursts repeat every 2.5 s for the first 30 s, then one burst every 20 s until the
  alert is acknowledged, for up to 10 minutes. Acknowledging it (any key, G0 or a tap) stops the
  sound at once; the takeover stays until a second acknowledgement.
- **EEW:** the alarm starts the moment an EEW warning for your area arrives, before anything is
  drawn. Every millisecond counts there.
- **Volume:** 80 % of the safe maximum, regardless of quiet hours, mute and the volume setting.
- **Not a copy of NHK's EEW chime or the ETWS phone tone.** The NHK chime is a copyrighted
  work. The ETWS tone is the cell-broadcast signal that every phone in the room may already be
  playing, and a second, slightly different copy of it would only make people wonder which device
  to believe. If you would rather have a sound that is closer to those, that is a one-line
  change to the pattern (`alarm-notes`), but the default stays original.
- `alarm-test` plays one burst at 50 % volume and shows "TEST" on both screens.

### 6.4 EEW (in scope, on by default in Japan)

- On by default whenever the location is in Japan. The status bar shows `EEW` while the feed is
  connected and an amber `EEW ×` when it is not. Settings and About read "Best effort; not a
  certified receiver; may arrive late or not at all."
- Only EEW **警報** (warning) messages for your prefecture's areas trigger the T0 alarm.
  予報 (forecast) messages, and warnings for other areas, go to the ticker without sound."
- It needs a persistent WebSocket, which means a second long-lived connection; if that is TLS it
  costs about 40 KB of heap (§10). Polling is no substitute: EEW is useful only within seconds.
- Shows: predicted Shindo for your area if the feed provides it, otherwise the epicentre and
  maximum Shindo, plus a count-down if the S-wave arrival time is given.
- Training and assumption messages (`isTraining`, `isAssumption` in Wolfx) are never shown as
  real.
- **The EEW connection has priority over everything else on the network.** Regular fetches
  wait if they would need a second TLS session at the same time (§10). A dropped connection is
  reconnected with a 2 s → 30 s backoff, and the `EEW ×` mark shows while it is down.

### 6.5 De-duplication and state

The state is held per `(source, area, kind)`:
`none → issued(T) → acknowledged → cleared`. A chime is played on entering `issued`, or when T
rises while issued. The state survives a reboot (NVS), so a power blip during a storm does not
re-chime warnings that have already been acknowledged. Earthquakes are keyed by `EventID` / `id`
and are announced once, at their final tier.

---

## 7. Scheduling and networking

There is one network task, as in goggl1: a single owner of WiFi and HTTP, so that **only one TLS
session exists at a time**. Jobs run in priority order whenever their time has come:

| Job | Period | Bytes (measured) | On failure |
|---|---|---|---|
| Alerts: office file with `If-None-Match` | 60 s | 304 with no body; 21–27 KB when changed | retry every 30 s; after 10 min, "alerts offline" |
| Quakes: P2PQuake history | 60 s | ≈ 2 KB | same |
| AMeDAS point: `latest_time.txt` → `point/{id}/{YYYYMMDD}_{HH3}.json` | 10 min, at :02 past each 10-min mark | 4–9 KB (grows within the 3 h block) | keep the last value, mark its age |
| Open-Meteo hourly and daily | 15 min | ≈ 2 KB | goggl1 backoff |
| JMA forecast text | 3 h, and at 05, 11, 17 JST | 6 KB | keep the last one |
| SNTP | 60 min | — | — |
| Geolocation and locator | on network join | < 1 KB | retry each second until done (goggl1) |

That is about 3 300 HTTP requests a day, most of them 304 replies to conditional requests. The point JSON is
parsed by streaming and **only the newest record is kept**; the device never holds the whole block.

`User-Agent: goggl1-cardputer/<ver>`, with no personal details. All requests are HTTPS except
the ip-api fallback.

---

## 8. Displays

### 8.1 Roles

| | External ILI9341 320×240 (landscape) | Internal ST7789 240×135 |
|---|---|---|
| Role | **The face:** clock, observed weather, alerts, across the room | **The console:** details, settings, alert text, the `ok>` prompt, the ticker |
| Viewing | 0.5–4 m, often off-axis (TN panel) | Under 0.6 m, in hand or on the desk |
| Off when | Never by default (dims at night) | 60 s idle in Ambient, and always in Night unless there is an alert |

### 8.2 Driver stack

- **M5GFX as an ESP-IDF component** (`m5stack/m5gfx` 0.2.19). It is already proven together with
  ESPIDFORTH on an S3 with no PSRAM in `MagNET_M5DialFiddlerCrab/M5StackDial-m5gfx-demo-ESPIDFORTH`.
- The internal panel uses M5GFX's Cardputer board autodetect.
- The external panel gets its own `lgfx::Panel_ILI9341` instance on the **same SPI host** as
  `sdspi`, with `bus_shared = true`, **no DMA**, 40 MHz write and 8 MHz read, and Diana's
  `getMadCtl` orientation table. Without that table the generic one draws the picture mirrored.
- Bring-up order (integrator's guide §3): park CS 5, 12 and 13 high → mount SD → init the external
  panel → init the internal panel → touch.
- Keyboard: a TCA8418 driver of about 150 lines on the IDF `i2c_master` driver (Diana's port
  assessment estimate). It shares the bus mutex with ES8311 and BMI270.

### 8.3 Rendering budget with no PSRAM

- **No full-frame buffers.** The external panel is drawn as dirty rectangles through **strip
  sprites**: one 320×48 RGB565 sprite (30 KB) that is reused band by band. The internal panel
  uses one 240×45 sprite (21 KB) the same way. Both are allocated once at boot.
- **Big digits are drawn as shapes, not as a font.** The clock digits are built from rounded
  rectangles and arcs (a 7-segment skeleton with soft corners, see the brief) by `bigdigit` at any
  size, so there is no 100 px font in flash.
- A full redraw of the external panel at 40 MHz is about 31 ms of bus time. The clock changes
  once a minute and only the changed digits are redrawn.
- Animation runs at **12 fps** at most in a region of at most 320×96 px, which keeps bus use under
  about 30 %. Touch polling (1 MHz) and SD access get the bus between frames, and every frame runs
  inside a single bus transaction.
- Fonts: `efontJA_16` and `efontJA_24` come from M5GFX, and the Chinese table is excluded. The
  Diana port assessment found that `efont_cn` (155 KB) gets linked in through M5GFX's font list,
  and noted that a build without it is possible. Flash is 8 MB, so JA fonts at about 220 KB are
  affordable.

### 8.4 Display modes (state machine)

```
            any key / tap / G0
   ┌───────────────────────────────────────┐
   ▼                                       │
ACTIVE ──2 min idle──▶ AMBIENT ──quiet hours or sunset+3 h──▶ NIGHT
  ▲                       │  ▲                                  │
  │                       │  └──── sunrise or end of quiet ─────┘
  │      alert T0/T1      ▼
  └──── ack ─────────── ALERT (from any mode)
```

| Mode | External BL | Internal BL | Content | Orbit |
|---|---|---|---|---|
| Active | 70 % | 70 % | Chosen face; console on internal | no |
| Ambient | 60 % day / 45 % after dark (raised 2026-12-19: the sky was too dim to read) | off after 60 s | Ambient face with animated sky | ±3 px every 2 min |
| Night | 6–10 %, warm palette | off | Clock, and the moon's phase with its age (SAV-8), dim amber, no animation except the orbit | ±4 px every 3 min |
| Alert | 100 % (T0) / 85 % (T1) | 100 % | Takeover, then a badge | no (≤ 10 min until acknowledged) |

**On "preserving" the panels.** Neither panel can burn in the way an OLED does. LCDs can retain an
image, though, after hours of static high-contrast content, and backlight LEDs wear with
brightness × hours. So the device protects them by:

1. Moving content (orbit), and alternating Ambient between two layouts every 30 min, mirrored
   left and right.
2. Never leaving full-white areas on screen. Backgrounds are near-black, so there is no white
   field.
3. Dimming by schedule, and turning the internal backlight off whenever it is not needed.
4. Once a day at 04:00, running a 10 s "panel refresh": a slow full-screen colour wipe on the
   external panel while the internal one is off. It shows as a gentle dawn animation, not a test
   pattern.
5. `Panel hours` and `BL-hour` counters in NVS (shown on the about page) so wear can be seen.

### 8.5 Touch

Touch is in scope, alongside the keyboard. A tap cycles faces, a long press (800 ms) acknowledges an
alert, and a press that wakes the device does nothing else. Calibration is done once with
`touch-cal` (four corner taps) and stored in NVS. Diana's pressure method is used, with a median
of 5 samples.

---

## 9. Firmware and bundle split

### 9.1 C capability vocabulary (new or changed compared with goggl1)

```
\ two screens, one drawing vocabulary: select a target, then draw
>ext  >int          ( -- )            select the external or internal panel
scr-w scr-h         ( -- n )
rgb                 ( r g b -- c565 )
fill  rect  rrect   ( x y w h c -- ) ( … r c -- )
line  circ  disc    ( … c -- )
text                ( c-addr u x y c size -- )   ASCII and UTF-8 (JP via efont)
textw               ( c-addr u size -- w )
bigdigit            ( d x y h c -- )             shape digit 0-9, ':' as 10
strip-begin strip-end ( y h -- ) ( -- )          draw into the band sprite, then push it
bl!                 ( pct -- )                   backlight of the selected panel
orbit@              ( -- dx dy )                 current pixel-orbit offset, owned by C

\ keyboard, touch
key-ev              ( -- code|0 )   next key event (Fn/Ctrl/Opt folded into the code)
touch-ev            ( -- x y kind|0 )

\ Japan data
jp?                 ( -- flag )      the location is in Japan
muni muni!          ( -- n ) ( n -- )         class20 code
obs-ok? obs-age obs-temp obs-hum obs-wind obs-wdir obs-rain1h obs-snow
obs-hi obs-lo obs-hi-hm obs-lo-hm obs-stn      ( -- … )  ×10 integers, as in goggl1
alert#              ( -- n )         active alerts
alert@              ( i -- tier kind status age )
alert-text          ( i -- c-addr u )            localised short text
alert-ack           ( -- )
quake@              ( -- maxscale prefscale age )
sun-hm              ( -- rise-h rise-m set-h set-m )
lang lang!          ( -- n ) ( n -- )   0 JP (default), 1 EN, 2 alternate
eew-ok?             ( -- flag )      EEW connection is up
eew@                ( -- kind area-scale secs-to-arrival|-1 age )

\ sound
chime               ( -- )           the T1 chime
alarm               ( -- )           the T0 alarm, until acknowledged
chime-test alarm-test ( -- )
alarm-off alarm-on  ( -- )           only from ok>, never from a key
chime-vol!          ( pct -- )
quiet!              ( start-h end-h -- )
```

Everything from goggl1 stays: `wx-*`, `geo-*`, `clock-*`, `net-*`, `bundle-*`, `ota!`, `status`.
`wx-icon` becomes a colour icon on the selected panel.

### 9.2 Forth bundle (the use case)

```
\ bundle: tenki-dokei 0.1
00-common.fs     helpers carried over from goggl1, palette, language helpers
10-face-platform.fs   the departure-board face (brief §4.1)
11-face-sky.fs        observed-weather face (§4.2)
12-face-clock.fs      clock-only face (§4.3)
20-console.fs         internal-screen pages (§5)
30-saver.fs           ambient sky, particles (from goggl1 30-anim), night face, orbit use
40-alert.fs           takeover layouts
50-main.fs            hud-tick, hud-anim, on-key, on-alert dispatch
```

### 9.3 Hooks the firmware calls

| Hook | When | Budget |
|---|---|---|
| `hud-tick` | each minute; after any data refresh; on mode change | ≤ 50 ms |
| `hud-anim` | 12 Hz in Ambient, 1 Hz in Night, off in Active unless the face asks for it | ≤ 25 ms |
| `on-key` ( code -- ) | each key event, after mode wake handling | ≤ 20 ms |
| `on-alert` ( i -- ) | on a new or upgraded alert, after C has started the chime or alarm | ≤ 50 ms |

The chime, the alarm, the EEW connection, the alert state machine, the mode state machine and the backlight levels are **in C**,
so that a broken bundle cannot silence an alert. If `on-alert` is missing or throws, C draws a
built-in fallback takeover (white text on red: type, area, time).

---

## 10. Memory budget (S3, no PSRAM)

The figures come from the Dial memo (same chip, same IDF) and from goggl1. Spike S4 measures the
real numbers.

| Consumer | KB | Notes |
|---|---|---|
| WiFi | ~50 | runtime |
| TLS handshake (one at a time) | ~40 transient | `MBEDTLS_DYNAMIC_BUFFER` as in goggl1 |
| Forth dictionary + code (`MAX_WORDS=400`, `MAX_WORD_LEN=24`) | ~30 | the configurable-limits PR (ESPIDFORTH `f020f92`) is already merged |
| Forth data heap | 32 | faces and saver; goggl1 used 16 |
| Strip sprites (ext + int) | 51 | allocated once at boot |
| I2S DMA for the chime | 4 | only while chiming |
| HTTP and JSON working buffers | 12 | point JSON is streamed |
| Task stacks + misc | ~35 | |
| **Subtotal** | **≈ 254** | of about 320 |
| BLE (NimBLE, NUS) | 30–40 | Kept (§14). **It does not fit alongside everything above**, so it runs in windows: 3 minutes at boot before WiFi starts, then torn down (hive-peer order). A long press on G0 opens another window later; during that window regular fetches pause, and if RAM is still short the EEW connection pauses too, shown as `EEW ×` on both screens |
| EEW WebSocket over TLS (Wolfx) | **14 measured** | Always on. A second TLS fetch beside it peaks at 38 KB more and leaves 127 KB free on the P0 build (spike S3, [`spikes/S3-eew-transport.md`](spikes/S3-eew-transport.md)), so none of the fallbacks considered earlier is needed |

Lesson from the Dial: log free and largest heap before NimBLE and before each TLS handshake, and
fail with a clear message rather than a NULL dereference.

---

## 11. Provisioning and updates

- **First boot with no WiFi:** the internal screen shows "Set up WiFi" with two options:
  1. Type the SSID and password on the keyboard. The Cardputer has one, so this is the main path.
  2. The BLE `ok>` window (goggl1), which also works with Switchback.
  Diana's captive portal is not ported. It is not needed when there is a keyboard.
- Bundles: `send_forth.py --bundle` over USB, or `bundle-begin … bundle-end` over BLE, as in goggl1.
- Firmware: see §11.1.

### 11.1 Installing and updating under M5Launcher

The device runs bmorcelli's M5Launcher, so several apps can live on one Cardputer. Launcher owns
the partition table: it adds an app slot per installed app and can add FAT, SPIFFS or LittleFS
data partitions, but nothing else. Our `partitions.csv` only applies to a bare esptool flash,
which would erase Launcher and is not the supported route.

- **Development:** `tools/deploy.sh` builds and installs over USB through Launcher's own serial
  flasher (`flash overwrite tenki-dokei`). Launcher stays, and the app keeps its slot.
- **What the app must do under Launcher:** mask and clear the USB-Serial-JTAG interrupts before
  installing the console driver (Launcher starts apps with a software reset that leaves them on);
  depend on no partition of its own; keep its files under `/tenki-dokei/` on the SD card.
- **Updates in the field:** `ota!` downloads the signed `.mnpkg` and checks its signature and
  target exactly as goggl1 does. It cannot write its own running slot, so it writes the plain
  image to `/tenki-dokei/update/tenki-dokei.bin` and moves the current one to
  `tenki-dokei-prev.bin`. The internal screen then says 更新の準備ができました: hold G0 while
  powering on, open Launcher's SD browser, and install the file; Launcher recognises the name and
  offers "Update this slot". Rollback is installing `tenki-dokei-prev.bin` the same way.
- Launcher's own update channels (its OTA catalogue, the WebUI) also work, but they skip our
  signature check, so the app shows its build hash on the About page for comparison.

---

---

## 12. Phases

| Phase | Delivers | Verified by |
|---|---|---|
| **S. Spikes** (before code) | S1 r8 code table and the Tokyo anomaly; S2 ward and city mapping and postal search; S3 (first) EEW feed transport, terms and the RAM budget for an always-on connection (P2PQuake, Wolfx); S4 DRAM with WiFi, TLS, sprites and Forth; S5 two-panel throughput with SD mounted; S6 ES8311 chime and alarm under IDF with no pop, and how loud the alarm can be before the USB supply browns out | A short note per spike in `docs/spikes/` |
| **P0. Bring-up** (done 2026-12-18) | IDF 5.3.1 + ESPIDFORTH on the Cardputer-Adv (`magnet_base`), SD-first bus order, both panels, backlights, keyboard, touch with `touch-cal`, `ok>` on USB, the splash and boot log (§4.7) | Splash and test pattern on both panels; `key-ev` and `touch-ev` echo; SD is listed |
| **P1. goggl1 port** | net, clock, geo, wx, bundle, OTA and the BLE console on the S3; the drawing vocabulary | goggl1's Glance layout ported to the external panel with live data |
| **P2. Japan data** (on the device 2026-12-19; a real 警報 and a real EEW 警報 not yet seen) | Locator (GSI + tables), AMeDAS, r8 warnings, P2PQuake, EEW connection, alert state machine, fixtures | `alerts.` with a recorded r8 fixture that contains 発表, 継続 and 解除 |
| **P3. Faces** | Platform, Sky and Clock faces; console pages; JP/EN | Host mock renders (as with goggl1's `hud_mock.py`, and `tools/splash_mock.py` for the splash); photos of the panels |
| **P4. Panel care** | Mode state machine, orbit, ambient sky, night, daily refresh, counters | 72 h soak with a photo every hour; no retained image visible after the soak |
| **P5. Sound** | Chime and alarm synthesis, tiers, quiet hours, EEW-to-sound latency | `chime-test`, `alarm-test`; a fixture alert at 03:00 is silent for T1 and sounds the alarm for T0; a recorded EEW fixture starts the alarm within 100 ms of arrival |
| **P6. Extras** | Switchback pages | separate checklist |

---

## 13. Reference measurements (2026-12-18, from this desk)

| Endpoint | HTTP | Bytes |
|---|---|---|
| `bosai/amedas/data/latest_time.txt` | 200 | 25 |
| `bosai/amedas/data/point/44132/20261218_00.json` (at 01:10, 8 records) | 200 | 4 164 |
| `bosai/warning/data/r8/map_time.json` | 200 | 48 |
| `bosai/warning/data/r8/map.json` (national, 303 records) | 200 | 44 506 |
| `bosai/warning/data/r8/{430000,270000,016000,471000}.json` | 200 | 1 076–1 473 |
| `bosai/warning/data/r8/130000.json` | 200, **HTML** (2026-12-18); JSON, 27 432 (2026-12-19) | (S1) |
| `bosai/warning/data/r8/430000.json` (2026-12-19) | 200; 304 with `If-None-Match` | 21 370 |
| `bosai/warning/data/warning/130000.json` (legacy) | 200, **frozen 2026-05-28** | 14 069 |
| `bosai/forecast/data/forecast/130000.json` | 200 | 6 047 |
| `bosai/common/const/area.json` | 200 | 262 108 |
| `bosai/amedas/const/amedastable.json` | 200 | 188 681 |
| `mreversegeocoder.gsi.go.jp/…/LonLatToAddress` | 200 | 61 |
| `api.p2pquake.net/v2/history?codes=551&limit=1` | 200 | 673 |
| `api.wolfx.jp/jma_eew.json` | 200 | 911 |
| `bosai/quake/data/list.json` (not used: too big) | 200 | 243 204 |
| `bosai/tsunami/data/list.json` | 200 | 3 749 |

Terms: JMA content is under the Government of Japan Standard Terms of Use 2.0 (CC BY 4.0
compatible) and must be attributed as **出典: 気象庁**. The bosai JSON is public but undocumented
and comes with no SLA (see the webxrofthings UC5 notes). Open-Meteo is free for non-commercial
use and must be attributed. GSI's reverse geocoder, P2PQuake and Wolfx terms are checked in
spikes S2 and S3.

---

## 14. Decisions (first review, 2026-12-18)

| # | Question | Decision |
|---|---|---|
| 1 | Name | **天気時計** (`tenki-dokei` in ASCII contexts) |
| 2 | Default language | **JP.** EN and alternating can be chosen in Settings |
| 3 | Sound policy | **A real emergency gets a real alarm (§6.3.2); severe weather gets the chime (§6.3.1).** Advisories and info are silent |
| 4 | Earthquakes and EEW | **Yes.** EEW is in scope, on by default in Japan, and moved from P6 into P2 and P5 |
| 5 | BLE console | **Keep**, in windows (§10) |
| 6 | Touch | **Yes**, from P0 |
| 7 | Clock digits | **Segment** (shape-drawn) |
| 8 | Ambient background | **Sky gradient** |
| 9 | Overall metaphor | **Departure board** |

| 10 | Quiet hours | **23:00–07:00.** The T1 chime is silent then (takeover only; it chimes when quiet hours end if the warning is still active). The T0 alarm always sounds |
| 11 | Earthquake trigger | **Prefecture-wide:** T0 at Shindo 5− or more anywhere in your prefecture. A large quake nearby is the event most likely to be followed by a tsunami warning, so it should wake you whatever was measured in your own town. The tsunami warning itself is a separate T0 trigger when JMA issues it for your coast |

| 12 | Install route | **Under M5Launcher**, so other apps stay one menu away. Development installs over USB with `tools/deploy.sh`; esptool is never used on this unit (§11.1) |
| 13 | JMA tables and updates | **Tables compiled into the app**, with an SD override. **Updates are verified by the app, installed by Launcher** from the SD card (§11.1). *Proposed 2026-12-19, for your review* |
| 14 | BLE console | **Deferred** (2026-12-19): not needed for now. Bluetooth stays out of the build, which leaves its RAM to the weather effects and the two TLS connections |

Open checks: the table of tsunami forecast areas that do not start with a prefecture's name
(`TSU_AREA` in `src/quake_parse.c`) was written from memory of JMA's list and must be compared
with the published table before release. The second line of the tsunami takeover is condensed
from JMA's wording, for your review.

No questions are open except the review of decision 13. The chime motif (more 和 or not) will be chosen by ear once the device
makes sound.
