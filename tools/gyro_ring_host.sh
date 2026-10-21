#!/usr/bin/env bash
# ============================================================================
#  gyro_ring_host.sh — 編譯＋跑 AeroGyro 真碼 host 收斂驗收
#  ----------------------------------------------------------------------------
#  譯嘅係固件嗰兩檔本體（AeroGyro.cpp／HudSincos.cpp），唔係抄本：
#    -Itools/host_stubs 排喺 -Isrc 前面 ⇒ esp_attr.h 食替身（只清 DRAM_ATTR）
#  ⚠ 呢度唔准加任何 -D 改物理／幾何常數；HUD_AERO_GYRO 只係開閘。
#    ⚠ 唔准喺呢度翻符號：`AG_LAT_SIGN` 只准喺固件嗰邊做 A/B 旋鈕（同枱架判詞一條規）。
#  exit 0 = 九條閘全過。
# ============================================================================
set -euo pipefail
cd "$(dirname "$0")/.."

CXX="${CXX:-clang++}"
OUT="tools/gyro_ring_host.bin"

$CXX -std=gnu++17 -O1 -Wall -Wextra -Werror \
  -DHUD_AERO_GYRO=1 \
  -Itools/host_stubs -Isrc \
  -o "$OUT" \
  tools/gyro_ring_host.cpp src/AeroGyro.cpp src/HudSincos.cpp

exec "$OUT"
