# 天気時計 (tenki-dokei)

**A weather clock for a room in Japan, built on the M5Stack Cardputer-Adv with a second, larger
screen.** It shows the time you can read from across the room, the weather outside right now, and
what is coming. When the Japan Meteorological Agency issues a warning, or the ground is about to
shake, it tells you: a chime for "have a look", an alarm for "act now".

![Start-up splash](docs/images/splash/splash.gif)

> A Japanese station platform is the calmest information system most people use. It shows the
> time, the next departure, and a quiet ticker. When something needs attention, a chime sounds
> once, the board turns a colour, and a plain sentence says what happened. 天気時計 borrows that
> grammar for the weather and the day.
> — [UI design brief](docs/UI-DESIGN-BRIEF.md)

The **external screen is the platform board**, readable at 3.5 m. The **internal screen is the
station office window**: closer, more detailed, and where you type.

> **Status: working prototype (v0.1).** Everything described here runs on the device. Alerts have
> been exercised with simulated events only; see [What is not done](#what-is-not-done).
> **This is not a certified warning receiver.** Earthquake Early Warning is best effort and may
> arrive late or not at all. Do not rely on it for safety.

---

## What it shows

| | Source | How often |
|---|---|---|
| Time | NTP (`ntp.nict.jp`), JST | — |
| Temperature, humidity, wind, right now | JMA AMeDAS, the nearest station | every 5 min |
| Forecast for the next 12 hours | Open-Meteo | every 15 min |
| Warnings and advisories (警報・注意報) for your municipality | JMA | every minute |
| Earthquakes | JMA, relayed by P2PQuake | every minute |
| Tsunami warnings | JMA, relayed by P2PQuake | every minute |
| Earthquake Early Warning (緊急地震速報) | Wolfx, a live connection | within seconds |
| Sunrise, sunset, moon phase | computed on the device | — |

It finds where it is from your IP address (rough, city level), asks GSI which municipality that
is, and from then on watches that municipality's warnings and that prefecture's earthquakes.
The coordinates it sends to the forecast and geocoding services are rounded to about 1 km.

## The three faces

Tap the big screen to step through them. The choice is remembered.

**Platform** (default): the big clock, with what is observed now and what comes next.

```
┌──────────────────────────────────────────┐
│ 12月20日(日)  福岡市           EEW  Wi-Fi │
│    ██  ██    ██ ██      ██  ██           │  HH:MM, 110 px
│    ██  ██ ●  ██ ██      ██  ██           │
│    ██  ██ ●  ██ ██      ██  ██           │
│▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬│  rail: grey, or the alert colour
│ [観] 11.6°  湿度69%  北4.1m/s        福岡 │  observed, with the station
│ [予] 3時から雨         最高13° 最低10°     │  next; takes turns with [注] 強風注意報
└──────────────────────────────────────────┘
```

**Sky**: a smaller clock, the weather now, and a 12-hour ribbon.

```
┌──────────────────────────────────────────┐
│ 14:07                     ☁  6.4°        │
│                          湿99% 北1m/s     │
│  ┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄ │
│   15  16  17  18  19  20  21  22  23  00 │  hour
│   ☁   ☁   ☂   ☂   ☂   ☁   ☁   ☾   ☾   ☾ │  sky
│   8°  8°  7°  6°  6°  5°  5°  4°  4°  4° │  temperature
│   ▁   ▂   ▇   █   ▆   ▃   ▁             │  blue bars: chance of rain
│ 降水確率  最大85%                          │
└──────────────────────────────────────────┘
```

**Clock**: digits as large as the screen allows (150 px), the date, and one dot that is green
when all is quiet and takes the alert colour when it is not.

### What the colours mean

Colour is only ever used for state.

| Colour | Meaning | Badge |
|---|---|---|
| Grey rail | Nothing in force | |
| Yellow | 注意報, advisory | 注 |
| Amber | 警報 / 危険警報, warning | 警 / 危 |
| Red | 特別警報, emergency | 特 |
| Teal `観` | Observed: a measurement | |
| Blue `予` | Forecast | |

## When something happens

A warning, a strong earthquake, a tsunami warning or an Earthquake Early Warning **takes over both
screens**. A coloured band names it, a large numeral in a circle gives the seismic intensity
(震度) the way television does, and a small clock stays in the corner, because the time never
disappears.

| | Triggers | Screen | Sound |
|---|---|---|---|
| **Warning** | 警報, 危険警報; 津波注意報; 震度4 in your prefecture | Amber | **Chime**, once. Silent in quiet hours (23:00–07:00); it chimes when they end if the warning still stands |
| **Emergency** | 特別警報; 津波警報, 大津波警報; 震度5弱 or more in your prefecture; EEW 警報 for your prefecture | Red, full brightness | **Alarm**, repeating. Ignores quiet hours |

**To acknowledge:** press `Enter`, the `G0` button, or tap the big screen. For an emergency, the
first press only silences the alarm; the second dismisses the screen.

The chime is four soft bell notes. The alarm is a five-pulse burst in the rhythm people read as
urgent. Both are original and synthesised on the device; neither imitates a railway or
broadcast sound.

## When you leave it alone

Both panels are protected from holding a static image, and the room gets a quiet window on the
sky.

- **After 2 minutes: Ambient.** The clock floats over a sky gradient that follows the real sun:
  navy at night, indigo to rose at dawn, steel blue by day, violet to amber at dusk. The observed
  weather plays behind the digits: rain leaning with the wind, snow, wind streaks, fog, lightning,
  and on clear nights stars and the moon in its true phase. The small screen goes dark.
- **At night: Night.** Only the clock, in dim amber on black, with the moon's phase and age
  (`月齢 10`). Night is the quiet hours, and from three hours after sunset until sunrise.
- **All the time:** the clock drifts a few pixels every couple of minutes, the layout mirrors
  every half hour, and at 04:00 a short colour wipe exercises every pixel.

Any key, `G0` or a tap brings the full face back. The touch that wakes it does nothing else.

---

## Hardware

- **M5Stack Cardputer-Adv** (ESP32-S3, 8 MB flash, no PSRAM), with
  [M5Launcher](https://github.com/bmorcelli/Launcher) installed.
- **A 2.8" ILI9341 320×240 SPI display with XPT2046 touch**, on the EXT header:

| Display pin | Cardputer GPIO | | Display pin | Cardputer GPIO |
|---|---|---|---|---|
| SCK | 40 | | DC | 4 |
| MOSI (SDI) | 14 | | RESET | 3 |
| MISO (SDO) | 39 | | LED (backlight) | 6 |
| CS | 5 | | T_CS (touch) | 13 |

  Touch shares SCK, MOSI and MISO with the display. The bus is also shared with the microSD
  card, which keeps working.
- USB power.

## Install

The clock installs as an app **under M5Launcher**, so your other apps stay one menu away.

```sh
tools/deploy.sh
```

This builds with PlatformIO and installs over the USB cable through Launcher's serial flasher.

> **Never flash this unit with `esptool write_flash` or `pio run -t upload`.** That replaces
> Launcher. `tools/deploy.sh` is the only install route.

To pick a specific unit when several boards are plugged in, set `CARDPUTER_SERIAL` to its USB
serial number.

### First start: Wi-Fi

Open a serial terminal (`pio device monitor`), wait for the `ok>` prompt, and type:

```forth
s" your-network" s" your-password" wifi!
```

Or run `tools/wifi_set.py`, which asks for both without echoing the password. The clock joins,
sets its time, finds its location and fills in within about 15 seconds. Credentials are kept on
the device.

## The console

The clock runs ESPIDFORTH (vendored in `components/forth`), and everything is a Forth word at the `ok>` prompt on USB.
The ones you are most likely to want:

| Word | What it does |
|---|---|
| `wx.` | Location, observation and forecast as the clock has them |
| `alerts.` | Your municipality and what is in force |
| `quake.` | Last earthquake, last tsunami report, EEW link state |
| `mode.` | Display mode, backlights, sunrise and sunset |
| `refresh` | Fetch everything again now |
| `0 face!` `1 face!` `2 face!` | Platform, Sky, Clock |
| `23 7 quiet!` | Quiet hours, start and end hour |
| `50 snd-max!` | Loudness ceiling, 5–100 |
| `chime-test` `alarm-test` | Hear the two sounds |
| `335972 1303756 geo!` | Set the location by hand: latitude and longitude × 10000 (this is Fukuoka). `geo-auto` returns to the IP lookup |

**To see things without waiting for the weather:**

| Word | Shows |
|---|---|
| `30 alert-sim` | A warning takeover (20, 30, 40, 50 for each level; `0` to end) |
| `45 quake-sim` | An earthquake at 震度5弱 here (40 = 4, 60 = 6強) |
| `eew-sim` | An Earthquake Early Warning |
| `2 tsunami-sim` | A tsunami warning (1 注意報, 2 警報, 3 大津波警報) |
| `2 face-mode!` | Ambient now (`3` Night, `0` back to normal) |
| `1 vfx!` … `6 vfx!` | Rain, snow, wind, fog, stars, thunder (`-1` for the real weather) |
| `panel-refresh` | The 04:00 colour wipe |

Simulated alerts are marked `表示テスト` on screen. The emergency ones sound the real alarm.

## Building and testing

```sh
pio run -e cardputer_adv      # build only
tools/host_tests.sh           # parser tests on your computer, against recorded JMA data
```

The JMA and P2PQuake parsers read their files as a stream and never hold them in memory. They
are plain C, and the host tests run them against real recorded reports in `fixtures/jma/`, fed
whole and in 1-, 7- and 512-byte pieces.

After editing `sdkconfig.defaults`, delete `sdkconfig.cardputer_adv` before building.

| Path | What is there |
|---|---|
| `src/face.cpp` | The faces, takeovers, idle modes and weather effects |
| `src/alerts.c`, `src/r8_parse.c` | JMA warnings |
| `src/quake.c`, `src/quake_parse.c` | Earthquakes, tsunami, EEW |
| `src/snd.cpp` | Chime and alarm |
| `src/wx.c`, `src/sched.c` | Observation, forecast, and when each thing is fetched |
| `tools/gen_jma_tables.py` | Builds the area, station and warning-code tables from JMA's files |
| `docs/FSD.md` | What the device does and why, with the decisions |
| `docs/UI-DESIGN-BRIEF.md` | The look, the faces and the motion |
| `docs/spikes/` | Notes from the investigations into JMA's warning files and the EEW feed |

## What is not done

- **Alerts are proven by simulation only.** No real 警報, strong earthquake, tsunami warning or
  EEW 警報 has reached the device yet.
- **Japan only**, and Japanese only. English is designed but not built.
- No settings pages on the small screen; settings are console words.
- Location is by IP address, or by hand with `geo!`. No postal-code entry yet.
- The terms of use of the Wolfx and P2PQuake feeds have not been reviewed, and the table that
  maps bay and island tsunami areas to prefectures has not been checked against JMA's published
  list.
- The Forth layout bundle, the update path through Launcher, and the BLE console are deferred.

## Data sources and credits

Weather observations, warnings, earthquake and tsunami information: **Japan Meteorological Agency
(気象庁)**. Earthquake and tsunami relay: **P2P地震情報 (P2PQuake)**. Earthquake Early Warning
relay: **Wolfx**. Forecast: **Open-Meteo**. Reverse geocoding: **Geospatial Information Authority
of Japan (国土地理院)**. Rough location: ipinfo.io, ip-api.com.

Based on the goggl1 weather display and the DianaCardputer hardware notes. Part of
[ProjectMagNET](../../) by IoTone, Inc.
