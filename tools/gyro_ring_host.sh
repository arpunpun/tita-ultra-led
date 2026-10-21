#!/usr/bin/env bash
# ============================================================================
#  gyro_ring_host.sh — 編譯＋跑 AeroGyro（§180 深淵階梯色塊）真碼 host 收口
#  ----------------------------------------------------------------------------
#  譯嘅係固件嗰檔本體（src/AeroGyro.cpp），唔係抄本：
#    -Itools/host_stubs 排喺 -Isrc 前面 ⇒ esp_attr.h 食替身（只清 DRAM_ATTR）
#  ⚠ 唔准加任何 -D 改物理／幾何常數；HUD_AERO_GYRO 只係開閘。
#  ⚠ 唔准喺呢度翻符號：`AG_LAT_SIGN` 只准喺固件嗰邊做 A/B 旋鈕（同枱架判詞一條規）。
#  ⚠ 本檔已唔食 `src/HudSincos.cpp`（mode 1 幾何全係乘法＋平方比較，零三角函數）
#    ⇒ 舊版嗰粒 2,048 B 弦表喺本 env 構造上唔入帳；砌返入去就係假 DRAM 帳。
#
#  兩段閘，職唔同，唔准互相代簽：
#    A. 語法／類型閘＝**任何機都跑得到**（冇 host C++ 就用 PlatformIO 嘅 xtensa 交叉鏈
#       `-fsyntax-only`）。呢段只證「編譯得」，**唔證「跑得過」**⇒ 唔准當實數。
#    B. 十條閘實數＝要真編真跑先有數 ⇒ 冇 host C++ 就照實 exit 3（唔准假綠）。
#  exit 0 = 十條閘全過；exit 3 = 只過到語法閘，實數未攞到。
# ============================================================================
set -euo pipefail
cd "$(dirname "$0")/.."

SRC="tools/gyro_ring_host.cpp src/AeroGyro.cpp"
FLAGS=(-std=gnu++17 -Wall -Wextra -Werror -DHUD_AERO_GYRO=1 -Itools/host_stubs -Isrc)
CXX="${CXX:-}"
if [ -z "$CXX" ]; then
  for c in clang++ g++ c++ ; do
    if command -v "$c" >/dev/null 2>&1; then CXX="$c"; break; fi
  done
fi

if [ -n "$CXX" ]; then
  OUT="tools/gyro_ring_host.bin"
  "$CXX" "${FLAGS[@]}" -O1 -o "$OUT" $SRC
  exec "$OUT"
fi

# —— A 段：冇 host 鏈 ⇒ 用交叉鏈做語法／類型閘，然後照實話唔似有實數 ——
TC="$(ls -d "$HOME"/.platformio/packages/toolchain-xtensa-esp32s3*/bin 2>/dev/null | head -1 || true)"
XGXX=""
if [ -n "$TC" ]; then
  for n in xtensa-esp32s3-elf-g++ xtensa-esp32-elf-g++; do
    if [ -x "$TC/$n" ]; then XGXX="$TC/$n"; break; fi
  done
fi
if [ -z "$XGXX" ]; then
  echo "[FAIL] 冇 host C++（clang++/g++/c++ 全 MISSING），亦搵唔到 xtensa 交叉鏈 ⇒ 連語法閘都跑唔到"
  exit 2
fi
echo "[syntax gate] $XGXX -fsyntax-only"
"$XGXX" "${FLAGS[@]}" -fsyntax-only tools/gyro_ring_host.cpp src/AeroGyro.cpp
echo "[syntax OK] 語法／類型過咗；⚠ 呢段唔證「跑得過」⇒ 十條閘實數仍未攞到"
echo "[NOT RUN] 冇 host C++ 編譯器 ⇒ 唔出實數、唔假綠（呢部機構造上跑唔到 host 鏈）"
exit 3
