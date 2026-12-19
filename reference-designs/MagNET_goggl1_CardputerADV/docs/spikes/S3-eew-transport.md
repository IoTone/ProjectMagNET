# Spike S3: EEW transport and its RAM cost (2026-12-19)

**Question.** Which feed carries EEW to the device, and does an always-on connection fit in RAM
next to a second TLS fetch (FSD §10)?

**Answer, in short.** Wolfx over a TLS WebSocket. It fits with room to spare: the idle connection
costs about 14 KB, not the 40 KB budgeted, and a warning download running beside it leaves
127 KB free at the worst moment. None of the fallbacks in §10 is needed.

## 1. Feeds

| | Wolfx `wss://ws-api.wolfx.jp/jma_eew` | P2PQuake `wss://api.p2pquake.net/v2/ws` |
|---|---|---|
| Plain `ws://` | no (301 to https) | no (301 to https) |
| Traffic when quiet | a 69-byte JSON heartbeat every 60 s | every event type, including 2.5 KB peer statistics about once a minute, and WebSocket pings |
| EEW message | one JSON object, about 0.9 KB (fixture `fixtures/jma/wolfx_eew_yoho_20261219.json`) | code 556 among the other codes |

**Wolfx is the always-on link**: it carries EEW only, so the device parses almost nothing between
events. P2PQuake stays as planned, polled over HTTP for the quake history (codes 551, 552).

Wolfx message fields the device uses: `EventID`, `Serial`, `isWarn` (警報 against 予報),
`isFinal`, `isCancel`, `isTraining`, `MaxIntensity`, `Hypocenter`, `Magnitude`, `OriginTime`,
`WarnArea[]`. Forecast-level messages (`isWarn:false`) are common, there was one for 駿河湾 M3.8
on the day of the spike, and they are not T0. The format of `WarnArea` in a real 警報 has not been
seen yet; the first one that arrives should be saved as a fixture.

The server sends the heartbeat as a text frame; the client does not have to answer it. A link
with no frame for 150 s is treated as dead and reconnected.

## 2. RAM, measured on the device

Cardputer-Adv, build 0.1.0-p0 with goggl1's WiFi and mbedTLS settings
(`MBEDTLS_DYNAMIC_BUFFER`), both panels up, SD mounted, Forth 32 KB, WiFi joined. Internal heap,
bytes. "Lowest" is sampled every millisecond during the step.

| Step | Free after | Lowest during |
|---|---|---|
| WiFi joined, nothing else | 179 652 | |
| TLS handshake to Wolfx (1.2 s) | | 158 556 |
| EEW WebSocket open and idle | 165 636 | |
| r8 warning fetch beside it: 東京, 27 432 bytes, HTTP 200, 0.9 s | 165 368 | **127 144** |
| The same fetch answered 304 (0.6–1.4 s) | 165 248 | 134 332 |
| EEW closed | 178 512 | |

- The idle EEW connection holds **about 14 KB** (dynamic buffers are released between records).
- A second TLS session costs **about 38 KB at its peak** and returns all of it.
- The largest free block stays at 77 824 throughout, so nothing here fragments the heap.

## 3. What this changes in the budget

With EEW open and a fetch running, 127 KB is free. Still to come out of that: the strip sprites
(51 KB), the audio buffers (4 KB), the scheduler and parser working memory (about 12 KB). That
leaves roughly 60 KB, so BLE (30–40 KB) may fit beside everything instead of needing a window
with fetches paused. Spike S4 measures that with the sprites and NimBLE actually allocated.

## 4. Open

- **Terms of use.** Neither service's terms could be read from here (Wolfx's documentation pages
  returned 404; P2PQuake's are rendered in the browser). Read both before the device leaves the
  desk, and add the attribution they ask for to the About page.
- Reconnect behaviour and message order under a real 警報.
