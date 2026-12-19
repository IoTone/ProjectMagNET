#!/usr/bin/env bash
# host_tests.sh: build and run the tests that need no device (plain C parsers
# against recorded JMA files). Run from anywhere:  tools/host_tests.sh
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CC_BIN="${CC:-cc}"
command -v "$CC_BIN" >/dev/null || { echo "no C compiler ($CC_BIN) on PATH" >&2; exit 1; }
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
"$CC_BIN" -Wall -Wextra -Werror -I "$HERE/src" -o "$OUT/test_r8" "$HERE/tests/host/test_r8.c" "$HERE/src/r8_parse.c"
"$OUT/test_r8" "$HERE/fixtures/jma"
"$CC_BIN" -Wall -Wextra -Werror -I "$HERE/src" -o "$OUT/test_quake" "$HERE/tests/host/test_quake.c" "$HERE/src/quake_parse.c"
"$OUT/test_quake" "$HERE/fixtures/jma"
