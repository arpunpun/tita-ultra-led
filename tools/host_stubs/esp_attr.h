#pragma once
// host 真碼驗證专用嘅 esp_attr.h 替身（只俾 tools/charge_field_host.* 食）。
//   目標板嘅 DRAM_ATTR 係 `__attribute__((section(".dram1")))`；喺 macOS/Linux 上面
//   冇呢個 section ⇒ 清空即係「照原本嘅 C 語義編譯，段放置註解唔影響邏輯」。
//   ⚠ 呢度只准放「編譯期屬性」，唔准順手補任何函數／型別：真碼一有 bug，本檔必須
//     零參與先至判得出係固件問題（否則就係自己出卷自己答）。
#ifndef DRAM_ATTR
#define DRAM_ATTR
#endif
#ifndef IRAM_ATTR
#define IRAM_ATTR
#endif
