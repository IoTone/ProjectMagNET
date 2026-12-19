# 天気時計 (Tenki-dokei): UI design brief

**Revised 2026-12-18** with your answers to the first review (§11). This is the companion to [`FSD.md`](FSD.md). Requirement IDs (CLK-1,
SAV-2, …) refer to it.
**Mockups:** pixel-scale renders of every screen below are in the mockup page linked from the
review message.

---

## 1. The idea in one paragraph

A Japanese station platform is the calmest information system most people use. It shows the time,
the next departure, and a quiet ticker. When something needs attention, a chime sounds once,
the board turns a colour, and a plain sentence says what happened. 天気時計 borrows that grammar for
the weather and the day. The **external screen is the platform board**, readable from across the
room. The **internal screen is the station office window**: closer, more detailed, and where you
type. The design draws on that experience. It copies no particular railway's displays, colours,
typefaces or melodies.

## 2. Design principles

1. **Readable at 3.5 m, or it doesn't belong on the big screen.** The external screen shows at most
   three things at a time: the time, one condition, one "next".
2. **Observed, then forecast, then advice.** Each block is labelled as one of those three.
3. **Colour means something.** Neutral palette for normal operation; colour only for state.
   Amber means "pay attention", red means "act". A line colour identifies the type of data,
   station-sign style.
4. **Motion is ambient, never attention-seeking**, except during an alert. Nothing blinks faster
   than 1 Hz when there is no alert.
5. **Japanese first.** Everything is in Japanese by default. English, or a station-style
   alternation where JP and EN swap in place every 4 s, is a setting. Mixed-language strings are
   never wrapped together.
6. **Dark backgrounds always.** The external module is a TN panel: mid-greys invert off-axis and
   white fields glare at night. Text is near-white or amber on near-black.

## 3. Visual system

### 3.1 Palette (RGB565-safe)

| Token | Hex | Use |
|---|---|---|
| `bg` | `#05070A` | background on both panels (never pure #000 by day, so the edges stay visible) |
| `ink` | `#E8EDF2` | primary text and clock digits (day) |
| `ink-dim` | `#7C8794` | labels and units |
| `rule` | `#1C232B` | hairlines and the departure-board grid |
| `night` | `#B85A1E` | night-mode clock (warm amber, low blue) |
| `line-obs` | `#2BB3A3` | observed data (teal badge) |
| `line-fc` | `#4C8DF6` | forecast (blue badge) |
| `line-quake` | `#9B6BD8` | earthquake info (violet badge) |
| `adv` | `#F2C230` | T2 advisory (yellow) |
| `warn` | `#FF8A1F` | T1 warning (amber) |
| `emerg` | `#E5243B` | T0 emergency (red); also 特別警報 |
| `ok` | `#3CCB7F` | cleared, connected |

The line colours are "badge" colours, used in small rounded squares with a 1–2 letter code
(`観` / `OB`, `予` / `FC`, `震` / `EQ`). This is the station-sign device of one colour plus a code,
without borrowing any real line's colour-and-letter pair.

### 3.2 Type

- **Clock digits:** drawn as shapes (`bigdigit`), not from a font. A soft 7-segment skeleton:
  segments 18 % of digit height thick, rounded ends, a 2 px gap between segments, and a tabular
  width of 0.56 × height. The colon is two round dots that breathe from 100 % to 60 % brightness
  over 4 s in Ambient, and are steady in Active. This shape reads as a clock from across the room,
  is cheap to draw at any size, and needs no 100 px font in flash.
- **Latin text:** M5GFX's built-in sans at sizes 12/16/24 (FreeSans). Numbers use tabular
  figures.
- **Japanese text:** efontJA 16 and 24. Never smaller than 16 px on the external screen.

### 3.3 Grid

- **External 320×240:** a 12 px outer margin (the orbit takes up to 4 px of it), and three bands:
  - **Hero band** y = 12–140: the clock (digit height 116 px).
  - **Rail** y = 146–150: a 4 px band whose colour is the state colour: rule-grey when normal,
    and amber/red under an alert. It also works as a progress bar for alternating JP/EN text.
  - **Board band** y = 156–228: two departure-board rows of 34 px each.
- **Internal 240×135:** an 18 px status bar at the top, a 99 px body, and an 18 px ticker at the
  bottom.

### 3.4 Icons

Weather icons are 24 px and 48 px line glyphs: 2 px strokes in `ink`, plus one accent colour each
(sun amber, rain blue, snow white, thunder yellow). They are drawn with primitives in C (an
extension of `wx-icon`), so they scale and need no bitmaps.

## 4. External screen faces

The **Platform** face is the default. **Sky** and **Clock** are alternatives, chosen with `1`, `2`
and `3` or by a tap. All three meet CLK-1 (digits ≥ 110 px).

### 4.1 Platform (default)

```
┌──────────────────────────────────────────┐
│                                          │
│    ██  ██    ██ ██      ██  ██           │  HH:MM, 116 px
│    ██  ██ ●  ██ ██      ██  ██    12月18日 │  date in the margin right of the minutes,
│    ██  ██ ●  ██ ██      ██  ██    (金)    │  24 px
│                                          │
│▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬│  rail (state colour)
│ [観] いま  6.4°  湿度99%  北 0.7m/s    東京 │  row 1: observed, station
│ [予] 17:00  雨  85%   最高 9° / 最低 4°    │  row 2: the "next" line
└──────────────────────────────────────────┘
```

- **Row 1 "now"** is always observed. **Row 2 "next"** is the next change in the forecast
  ("雨 17:00から" / "Rain from 17:00"), or the day's range if nothing changes.
- **Language:** JP by default. With the alternating setting on, each row changes language every
  4 s with a 200 ms vertical "flap" (old text slides up 6 px and fades while new text comes
  in). The same flap is used when a row's content changes, so it stays the one quiet,
  signature motion either way.
- **Badge** colours are as in §3.1. A third, optional row can appear in place of row 2 when an
  advisory is active: `[注] 雷注意報` in yellow.

### 4.2 Sky

For a glance at the weather itself: the clock becomes smaller (digits 64 px) and the current
condition takes over.

```
┌──────────────────────────────────────────┐
│ 14:07                     ☁  6.4°        │  64 px clock left, 48 px icon + observed temp
│                          湿 99%  北 1m/s   │
│  ┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄ │
│   15  16  17  18  19  20  21  22  23  00 │  12-h ribbon: hour, icon, temp,
│   ☁   ☁   ☂   ☂   ☂   ☁   ☁   ☾   ☾   ☾ │  rain-probability bars under it
│   8°  8°  7°  6°  6°  5°  5°  4°  4°  4° │
│   ▁   ▂   ▇   █   ▆   ▃   ▁             │
└──────────────────────────────────────────┘
```

A thin vertical "now" line moves across the ribbon once a minute. This is the colour descendant of
goggl1's Ribbon theme.

### 4.3 Clock

Digits as large as the screen allows (≈150 px), with the date and one status dot. For a bedroom or
a wall. This is what Night mode uses.

### 4.4 Status marks (on every face)

Small marks in the top-right corner of the margin, ink-dim when normal:
`Wi-Fi` arc · freshness dot (filled < 30 min, hollow < 2 h, `×` stale) · `🔕` when chimes are
muted · `EEW` while the early-warning feed is connected (amber `EEW ×` when it is not) · `≈` when the location came from IP and is unconfirmed. "Alerts
offline" replaces the freshness dot with an amber `!` (ALR-7).

## 5. Internal screen (the console)

Number keys `1`–`3` change the external face. Letter keys open pages on the internal screen. `` ` ``
(Esc) goes back. **There are no key clicks.** Each key press gives a 120 ms highlight of whatever
it changed.

| Key | Page | Contents |
|---|---|---|
| (home) | **Now** | Seconds clock (HH:MM:SS, 36 px), observed reading with its station and age, today's warnings as badges |
| `w` | **Weather** | 12 h list you can scroll with `;` `.` (up and down), JMA text forecast in JP |
| `a` | **Alerts** | Active alerts by tier, then the log (ALR-8). Enter opens the full text |
| `l` | **Location** | Current municipality, source (`IP≈` / `set`), search box |
| `s` | **Settings** | Language, 12/24 h, brightness by mode, quiet hours, chime tiers and volume, EEW |
| `m` | Mute toggle | 8 h mute of T1–T2 chimes, shown as 🔕 on both screens. T0 cannot be muted from a key |
| Fn+`` ` `` | **Forth** | `ok>` prompt using the keyboard; output scrolls in the body |
| `?` | **About** | Version, panel hours, heap, data sources and attribution |

The **ticker** along the bottom scrolls at 30 px/s and carries T2/T3 items: "雷注意報 発表中 ·
熊本県 震度3 (18:46) · 出典: 気象庁". When there is nothing to say, it shows the next sunrise or
sunset.

## 6. Alerts: the takeover

### 6.1 Sequence (T1 shown; T0 differs as noted)

| t | External | Internal | Sound |
|---|---|---|---|
| 0 ms | The rail floods amber from the left over 300 ms | Backlight on, amber top bar | Chime motif starts |
| 300 ms | Panel cross-fades to the takeover layout: amber band 64 px with the kind in 24 px JP (`大雨警報`) and EN under it (`Heavy Rain Warning`) | Full text: area, issued time, issuing office, 出典 | — |
| 1.6 s | The clock is still shown, smaller (48 px), at the bottom left. **The time never disappears** | | Chime ends (T0 repeats ×3) |
| until ack | The band "breathes" (brightness 85↔100 %, 2 s period). The only blinking allowed | `Enter: 確認 / acknowledge` | — |
| ack | The band folds into the rail; Platform returns with a `[警]` badge on row 2 | Back to the previous page | — |

**T0** uses `emerg` red, full brightness, and **the alarm** instead of the chime (FSD §6.3.2): it
repeats until acknowledged, and the first acknowledgement silences it while the takeover stays.
The internal screen shows
**what to do**: JMA's own phrase where one exists (e.g. 「直ちに命を守る行動を」 for 特別警報),
otherwise the kind and area only. The device never writes its own safety advice.

**Earthquake Early Warning** (T0): the alarm starts before anything is drawn. The external
screen then shows the predicted Shindo for your area in the circle, and, when the feed gives an
arrival time, a count-down in seconds (`あと 12 秒`) that fills the hero band where the clock
was. The clock moves to the bottom-left corner as in every takeover. When the count-down reaches
zero it becomes `到達` and stays until acknowledged. The internal screen shows the epicentre and
magnitude, and the line "EEW: best effort, not certified" in small type.

**Cleared** (解除): no takeover and no sound. A green `ok` line goes into the ticker
("大雨警報 解除 18:20"), and the badge disappears.

**Earthquake** (T0/T1): the takeover shows the maximum Shindo as a large numeral in a circle (the
convention people know from TV), the epicentre name, M, depth and the time. On the internal
screen, the list of Shindo observed in your prefecture.

### 6.2 Fallback

If the Forth bundle fails, C draws white-on-red text: kind, area, time (FSD §9.3). This is
deliberately plain and is tested in P5.

## 7. Ambient and screensaver

The aim: the room has a quietly alive window on the sky. It stays a working clock, and both panels
are spared static images (SAV-1 … SAV-7).

### 7.1 Ambient (after 2 min idle)

- **The sky gradient** fills the external background behind the clock, and its colours follow the
  sun's real position from today's sunrise and sunset: deep navy at night, indigo to rose at
  dawn, pale steel-blue during the day (kept dark: maximum luminance about 25 %), amber to violet at
  dusk. It is computed as a 3-stop vertical gradient, and redrawn in strips once a minute.
- **The weather layer** (from goggl1's `30-anim.fs`, in colour) is driven by the **observed**
  conditions (precipitation in the last hour from AMeDAS, or the current WMO code):
  - rain: up to 24 thin streaks leaning with the observed wind direction
  - snow: slow flakes with sideways drift
  - wind ≥ 8 m/s: long faint streaks
  - fog: two translucent bands drifting
  - clear night: stars that twinkle slowly, and the moon with its phase (17 px radius, in the top
    corner the date is not in); the phase is computed on the device
  - thunder: a single soft flash of the sky gradient every 20–40 s (no strobe)
- **The clock floats:** pixel orbit ±3 px every 2 min (SAV-2), and the layout mirrors left and
  right every 30 min (the date moves to the other side).
- **Internal screen:** shows a slow "sky strip", a 240×135 crop of the same sky, for 60 s, then the
  backlight fades out over 2 s.

### 7.2 Night

- The Clock face with digits in `night` amber at 6–10 % backlight, a pure `bg` background, and no
  particles. Moving only by orbit (±4 px every 3 min).
- **The moon's phase** sits in the top right corner: a 12 px-radius disc with the lit part in
  `night` amber and the dark part just visible, and its age to the left in small dim type
  (`月齢 10`). It is the one thing besides the time that Night shows: it changes slowly, it is
  what the sky outside looks like, and it costs no light. It orbits with the clock.
- An active T2 badge shows as a single small amber dot next to the minutes. T1 and T0 still take
  over (FSD §6.2).

### 7.3 Daily panel refresh (04:00)

A 10 s "first train" animation: a soft horizontal wipe of colour crosses the external panel twice,
sweeping every pixel through the full range. Then the night clock returns. It counts as a
screensaver moment, not a diagnostic.

## 8. Motion catalogue

| Motion | Where | Duration and rate | Why |
|---|---|---|---|
| Row flap | Board rows, ticker | 200 ms on any change; every 4 s if alternating JP/EN | A quiet signature for change |
| Colon breath | Clock | 4 s period, Ambient only | Shows the device is alive without ticking seconds |
| Rail flood | Rail | 300 ms | Alert onset, directional, calm |
| Band breath | Alert band | 2 s period | The only pulsing; until acknowledged |
| Now-line | Sky ribbon | 1 step a minute | Time passing on the forecast |
| Particles | Ambient sky | ≤ 12 fps | Shows the weather outside |
| Orbit | Everything | 1 px steps, every 2–3 min | Panel care |
| Fold | Alert → badge | 400 ms | Spatial continuity: the alert goes to where it will stay |

## 9. Sound

Two sounds, and only two (FSD §6.3):

- **The chime**, for T1 severe weather: rising E5–G♯5–B5, then a held E5, as soft FM bells,
  about 1.6 s, played once. Silent during quiet hours; it plays when they end if the warning is
  still active.
- **The alarm**, for T0 emergencies and EEW: a loud, original burst of five rising pulses in a
  3 + 2 rhythm (the structure of the IEC 60601-1-8 high-priority alarm), repeating until
  acknowledged. It ignores quiet hours, mute and the volume setting. It is deliberately not the
  NHK chime or the phone ETWS tone.

Both can be previewed (`chime-test`, `alarm-test`, or from Settings). There is no sound on boot,
on key presses, on the hour, when an alert is cleared or when an error happens.

## 10. Accessibility

- Contrast: `ink` on `bg` is 16:1. The alert bands carry text contrast ≥ 7:1 (black text on
  amber, white on red).
- Colour is never the only signal. Every tier also shows its word (注意報 / 警報 / 特別警報) and a
  badge shape: a square for advisories, a diamond for warnings, a circle for emergencies.
- An optional "large text" setting raises the internal screen's body to 24 px, with fewer items
  per page.

## 11. Decisions (first review, 2026-12-18)

| Question | Decision |
|---|---|
| Platform face and the departure-board metaphor | **Yes**, the default |
| Language | **JP by default**; EN and alternating are settings |
| Clock digits | **Shape-drawn segment digits** |
| Ambient background | **Sky gradient** |
| Sounds | **Chime for severe weather, a real alarm for emergencies and EEW** (§9) |
| Touch | **Yes**: tap cycles faces, long press acknowledges |

Still open: whether the chime motif should have more 和 feel (e.g. a pentatonic D–E–A … D
instead of the rising major third). Both are a one-line change, so this can be decided by ear
once the device makes sound.

## 12. Start-up splash: the blueprint

At power-up, both panels show the **IoTone, Inc. retro logo** (the slab-serif "IoTone" with a gear
for the "o", drawn over drafting lines) as if a plotter were drafting it onto cyanotype blueprint
paper. It is silent, like everything else at boot (FSD SND-1).

![splash](images/splash/frame-3300.png)

The whole sequence is in `images/splash/splash.gif`, rendered by `tools/splash_mock.py` from the
same asset and the same timing the firmware will use.

### 12.1 Sequence (external panel)

| ms | What happens |
|---|---|
| 0–300 | The ground fades from black to blueprint blue (`#0E2D68`) |
| 300–650 | A 16 px drafting grid draws from the top down, with a heavier line every 64 px |
| 650–1650 | **Plotter sweep:** a cyan pen line with a small pen head crosses left to right, and the logo appears behind it. The drafting lines come out pale and the letterforms near-white, because the asset keeps the logo's own ink levels |
| 1650–2350 | **The gear arrives** at −120° and turns into place with a slight overshoot (ease-out-back) |
| 2350–2750 | A dimension line with arrowheads spans the logo, and `IoTone, Inc.` types into a gap in its middle, with a block cursor |
| 2750–3050 | `天気時計` rises 6 px and fades in below it, and `tenki-dokei` and the version appear in the corners |
| hold | **The gear is the progress indicator:** while the device waits for WiFi, the clock and the first JMA fetch, it turns one tooth (22.5°) every 500 ms, like an escapement. The cursor blinks at 1 Hz |
| exit, 400 ms | When everything is ready (at least 3 s after power-up, at most 8 s), the blueprint rolls up like a sheet of paper and reveals the Platform face beneath it |

Any key or tap skips to the exit. With no WiFi credentials stored, the exit goes to the WiFi setup
page instead. If the network is still not ready at 8 s, the face appears anyway and the status bar
shows what is missing.

### 12.2 Internal panel: the boot log

A retro terminal on deep navy (`#04101F`), under an `IoTone, Inc.` / `天気時計 v0.1.0` title bar
in blueprint blue. The lines are the **real** boot steps, printed as they finish:
`SD card ...... ok`, `ext panel ... ok`, `touch ... ok`, `BLE tenki-dokei ... 3:00` (the pairing
window counting down), `WiFi ... ok`, `clock ... ok`, `JMA ... ok`. A failure prints in amber with
a short reason instead of `ok`. The footer reads `hold G0: pair   Fn+`: ok>`.
So the splash is also the first diagnostic screen, and it costs nothing extra.

### 12.3 How it is drawn

- **Asset:** `assets/generated/splash_logo.h`, made by `tools/gen_splash_logo.py` from
  `assets/iotone-logo-retro.png`. It holds the logo as 288×90 px with 2-bit ink levels
  (6.5 KB of flash), with the gear cut out. The firmware maps the four levels to the palette at
  draw time.
- **The gear is shapes:** 16 teeth, a rim, four window slots between diagonal spokes, a hub and a
  hole. Its geometry was measured from the logo and is in the header. Each frame redraws only its
  52×52 box, testing each pixel against the shape with 2×2 supersampling. A polar lookup table
  for that box (32 KB: radius and angle for each subsample) is allocated for the splash, before
  WiFi or BLE exist, and freed after it.
- **The sweep only draws new columns** each frame, so the bus cost is a few hundred pixels a
  frame. The grid, the sweep and the gear all run at 20 fps.
- Palette: ground `#0E2D68`, grid `#183F80` / `#215096`, ink levels `#4670B8`, `#8DB4F0`,
  `#F4F7FF`, pen `#7FE7FF`. This is the only place outside an alert where a full-screen colour
  field is allowed. It lasts a few seconds, and only at power-up.
- Fonts: `IoTone, Inc.` in M5GFX FreeMonoBold (Courier New in the mock), `天気時計` in efontJA 24
  scaled for the title, the boot log in the 6×8 built-in font.
