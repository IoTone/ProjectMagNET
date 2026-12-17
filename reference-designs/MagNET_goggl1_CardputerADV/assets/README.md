# Assets

| File | What it is | Source |
|---|---|---|
| `iotone-logo-retro.png` | IoTone, Inc. retro logo: slab-serif "IoTone", gear for the "o", blueprint drafting lines. 470×147, blue ink on white | Copied 2026-12-18 from `iotj/public/images/IoToneFontIcon.png` (also used on iotoneai.site) |
| `iotone-logo-retro.svg` | The same logo, auto-traced to SVG. Kept for reference only: the trace merges drafting lines into the letters, so the generator reads the PNG | `iotj/public/images/IoToneFontIcon.svg` |
| `generated/splash_logo.h` | The splash asset: 288×90, 2-bit ink levels, gear cut out, gear geometry as defines | `python3 tools/gen_splash_logo.py` (needs Pillow and numpy). Do not edit by hand |

The logo is IoTone, Inc.'s own mark, used here in IoTone's own product.

To preview the splash after changing the asset or the timing:

```
python3 tools/gen_splash_logo.py
python3 tools/splash_mock.py      # writes docs/images/splash/
```
