#!/usr/bin/env bash
# ============================================================================
#  led_probe_host.sh — 編譯固件編碼器本體＋同 Python 鏡像逐 byte 對帳
#  ----------------------------------------------------------------------------
#  譯嘅係 `src/LedLink.cpp` 段①本體（namespace led；唔食 Arduino/NimBLE），
#  輸出 `名|hex` 直入 `tools/hud_simulator.py --led-probe-check`。
#  ⚠ 用 `/usr/bin/python3`（brew 3.15 冇 pyserial／喺呢度亦唔使）；唔准加 -D 改協議常數。
#  exit 0 = 對帳全綠（鏡像幀 ⇄ 固件幀逐 byte 相同，且容量常數同表）。
# ============================================================================
set -euo pipefail
cd "$(dirname "$0")/.."

CXX="${CXX:-clang++}"
OUT="tools/led_probe_host.bin"

# ⚠ `-Wno-unused-parameter`：段① 嘅 `encodeEffectPreset(..., timingOverride)` 保留咗 API
#   參數但暫時唔落幀（固件嗰邊依 -Wall 都係 warn，唔係本次對帳嘅事）⇒ 呢度只關呢一條，
#   唔准順手關 -Wall/-Wextra（會把真錯一起淹咗）。
$CXX -std=gnu++17 -O1 -Wall -Wextra -Werror -Wno-unused-parameter \
  -Isrc \
  -o "$OUT" \
  tools/led_probe_host.cpp src/LedLink.cpp

exec /usr/bin/python3 tools/hud_simulator.py --led-probe-check "$OUT"
