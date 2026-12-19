#!/usr/bin/env bash
# deploy.sh: build 天気時計 and install it on the Cardputer-Adv through M5Launcher,
# over the USB cable. Launcher stays; the app lands in Launcher's own app slot
# (named tenki-dokei), exactly as an install from the SD card would.
#
#   tools/deploy.sh                 build, then install
#   tools/deploy.sh --no-build      install the last build
#   CARDPUTER_SERIAL=xx:xx:.. tools/deploy.sh   another unit
#
# Needs M5Launcher (Oct 2026 or later, for the serial "flash" command) on the
# device. Never runs esptool write_flash: that would replace Launcher.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PY="${PIO_PYTHON:-$HOME/.platformio/penv/bin/python}"
SERIAL="${CARDPUTER_SERIAL:-9C:CC:01:E0:AB:0C}"
ENV_NAME="cardputer_adv"
APP_NAME="tenki-dokei"
BIN="$HERE/.pio/build/$ENV_NAME/firmware.bin"

[ -x "$PY" ] || { echo "PlatformIO's Python not found at $PY (set PIO_PYTHON)" >&2; exit 1; }
command -v pio >/dev/null || { echo "pio not on PATH" >&2; exit 1; }

if [ "${1:-}" != "--no-build" ]; then
    (cd "$HERE" && pio run -e "$ENV_NAME")
fi
[ -f "$BIN" ] || { echo "no build at $BIN" >&2; exit 1; }

# The port by USB serial number, so another board on the bench is never touched.
PORT="$(pio device list --json-output | "$PY" -c '
import json, sys
want = sys.argv[1].upper()
for d in json.load(sys.stdin):
    if want in d.get("hwid", "").upper():
        print(d["port"]); break
' "$SERIAL")"
[ -n "$PORT" ] || { echo "no device with USB serial $SERIAL" >&2; exit 1; }

echo "deploying $(basename "$BIN") ($(stat -f %z "$BIN") bytes) to $PORT as $APP_NAME"
mkdir -p "$HERE/dist"
cp "$BIN" "$HERE/dist/$APP_NAME.bin"
# esptool lives in PlatformIO's package, not in its Python env
export PYTHONPATH="$HOME/.platformio/packages/tool-esptoolpy${PYTHONPATH:+:$PYTHONPATH}"
exec "$PY" "$HERE/tools/launcher_serial_flasher.py" \
    -f "$HERE/dist/$APP_NAME.bin" -p "$PORT" -n "$APP_NAME" --overwrite
