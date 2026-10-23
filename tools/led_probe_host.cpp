// ==============================================================================
// led_probe_host.cpp — 逐 byte 對帳：固件編碼器本體 ⇄ `tools/hud_simulator.py` 鏡像
// ------------------------------------------------------------------------------
// 譯嘅係固件嗰檔本體（src/LedLink.cpp），唔係抄本：段①（namespace led）構造上
// 唔食 Arduino/NimBLE ⇒ 喺 PC 直接編譯得到，`ENABLE_LED_LINK` 唔開＝BLE client 唔存在。
// 輸出每行 `名|hex`（超界嗰幾格 hex 為空），交俾 `hud_simulator.py --led-probe-check`
// 同鏡像逐 byte 對；另吐一行 `CAPS=...` 俾鏡像核對**容量常數**（唔准兩邊各寫一份）。
// ⚠ 呢度只准調固件嘅 encode*()，唔准自己砌 payload：自己砌就等於將「兩份真相」
//   寫進對帳檔，閘會綠俾啲本來就一致嘅抄本。
// ==============================================================================
#include <cstdio>
#include <cstring>
#include "LedLink.h"

static void emit(const char* name, const uint8_t* buf, size_t n) {
    printf("%s|", name);
    for (size_t i = 0; i < n; i++) printf("%02x", buf[i]);
    printf("\n");
}

int main() {
    uint8_t buf[led::MAX_FRAME];
    char nm[48];
    size_t n;

    printf("CAPS=PIX:%u A0:%u E1:%u PAYLOAD:%u FRAME:%u\n",
           (unsigned)led::LED_RGB74_PIX, (unsigned)led::LED_A0_MAX_SEG,
           (unsigned)led::LED_E103_MAX_SEG, (unsigned)led::MAX_PAYLOAD,
           (unsigned)led::MAX_FRAME);

    // 舊路三條（現行車況映射實際送嘅嘢，一齊釘住）
    n = led::encodeStaticHsv(buf, sizeof(buf), 0, 0, 100, 100, 50);
    emit("hsv;0,100,100,50", buf, n);
    n = led::encodePowerOn(buf, sizeof(buf), 0, 50);
    emit("power23;50", buf, n);
    n = led::encodePowerOff(buf, sizeof(buf), 0);
    emit("power24;-", buf, n);

    // 0x74 官方形色（純 RGB；構造上只有 LED_RGB74_PIX 格）
    n = led::encodeRgb74Solid(buf, sizeof(buf), 0, 255, 0, 0);
    emit("rgb74;255,0,0", buf, n);
    n = led::encodeRgb74Solid(buf, sizeof(buf), 7, 0, 255, 0);
    emit("rgb74;0,255,0", buf, n);
    n = led::encodeRgb74Solid(buf, sizeof(buf), 255, 0, 0, 255);
    emit("rgb74;0,0,255", buf, n);

    // 0xA0 官方逐段 RGB（idx 由 1 數起）：1 段／上限／超界（超界期望空幀）
    n = led::encodeA0Solid(buf, sizeof(buf), 0, 1, 255, 0, 0);
    emit("a0;1,255,0,0", buf, n);
    snprintf(nm, sizeof(nm), "a0;%u,0,0,255", (unsigned)led::LED_A0_MAX_SEG);
    n = led::encodeA0Solid(buf, sizeof(buf), 0, led::LED_A0_MAX_SEG, 0, 0, 255);
    emit(nm, buf, n);
    snprintf(nm, sizeof(nm), "a0;%u,255,255,255", (unsigned)(led::LED_A0_MAX_SEG + 1));
    n = led::encodeA0Solid(buf, sizeof(buf), 0, led::LED_A0_MAX_SEG + 1, 255, 255, 255);
    emit(nm, buf, n);

    // E1 03 自建逐段 HSV：1 段／整條上限 20 段／超界（超界期望空幀）
    n = led::encodeE103Hsv(buf, sizeof(buf), 0, 1, 60, 100, 100);
    emit("e103;1,60,100,100", buf, n);
    snprintf(nm, sizeof(nm), "e103;%u,0,100,100", (unsigned)led::LED_E103_MAX_SEG);
    n = led::encodeE103Hsv(buf, sizeof(buf), 0, led::LED_E103_MAX_SEG, 0, 100, 100);
    emit(nm, buf, n);
    snprintf(nm, sizeof(nm), "e103;%u,0,100,100", (unsigned)(led::LED_E103_MAX_SEG + 1));
    n = led::encodeE103Hsv(buf, sizeof(buf), 0, led::LED_E103_MAX_SEG + 1, 0, 100, 100);
    emit(nm, buf, n);

    // E1 03 分區色（固件色彩主路）：全條／左半／右半 ＋ 效果預設實際出嘅幀
    n = led::encodeE103Zone(buf, sizeof(buf), 0, led::ZONE_FULL, 0, 255, 0, 50);
    emit("e103z;full,0,255,0,50", buf, n);
    n = led::encodeE103Zone(buf, sizeof(buf), 0, led::ZONE_LEFT, 0, 255, 0, 100);
    emit("e103z;left,0,255,0,100", buf, n);
    n = led::encodeE103Zone(buf, sizeof(buf), 0, led::ZONE_RIGHT, 0, 255, 0, 100);
    emit("e103z;right,0,255,0,100", buf, n);
    n = led::encodeEffectPreset(buf, sizeof(buf), 0, led::FX_TURN_LEFT, led::ZONE_LEFT);
    emit("fx;1left", buf, n);
    n = led::encodeEffectPreset(buf, sizeof(buf), 0, led::FX_TURN_RIGHT, led::ZONE_RIGHT);
    emit("fx;2right", buf, n);
    n = led::encodeEffectPreset(buf, sizeof(buf), 0, led::FX_CRUISE_STEADY, led::ZONE_FULL);
    emit("fx;16full", buf, n);

    // 3B 25（已證＝電源翻轉，唔係獨立功能）
    n = led::encode3B25(buf, sizeof(buf), 0, 0x00);
    emit("3b25;0", buf, n);
    n = led::encode3B25(buf, sizeof(buf), 3, 0x0F);
    emit("3b25;15", buf, n);

    // RGB→HSV 現路（`encodeSetColor`；同鏡像 rgb_to_hsv 逐 byte 對）
    n = led::encodeSetColor(buf, sizeof(buf), 0, 255, 0, 0, 0x32);
    emit("color;255,0,0,50", buf, n);
    n = led::encodeSetColor(buf, sizeof(buf), 0, 0, 96, 255, 0x32);
    emit("color;0,96,255,50", buf, n);
    return 0;
}
