#!/usr/bin/env bash
# ============================================================================
#  charge_field_host.sh — 編譯＋跑 ChargeEnergyField 真碼 host 收斂驗收
#  ----------------------------------------------------------------------------
#  譯嘅係固件嗰兩檔本體（ChargeEnergyField.cpp／HudSincos.cpp），唔係抄本：
#    -Itools/host_stubs 排喺 -Isrc 前面 ⇒ esp_attr.h 食替身（只清 DRAM_ATTR）
#  ⚠ 呢度唔准加任何 -D 改物理常數；HUD_CHARGE_FIELD 只係開閘。
#  exit 0 = 七條閘全過。
# ============================================================================
set -euo pipefail
cd "$(dirname "$0")/.."

CXX="${CXX:-clang++}"
OUT="tools/charge_field_host.bin"

$CXX -std=gnu++17 -O1 -Wall -Wextra -Werror \
  -DHUD_CHARGE_FIELD=1 \
  -Itools/host_stubs -Isrc \
  -o "$OUT" \
  tools/charge_field_host.cpp src/ChargeEnergyField.cpp src/HudSincos.cpp

exec "$OUT"
