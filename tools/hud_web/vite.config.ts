import fs from "node:fs";
import path from "node:path";
import { fileURLToPath, URL } from "node:url";
import { defineConfig, type Plugin } from "vite";
import react from "@vitejs/plugin-react";

const proxy = { "/functions/v1/app": "http://127.0.0.1:8000" };

// 固件資產＝唯一真相：dev 由 repo 源碼實時讀（改位表即刷新），build 凍結入 dist/firmware/。
// 前端唔准抄位表；一律 fetch /firmware/Raw76Codec.cpp 用同一條 X() 正則解析。
const FW_DIR = fileURLToPath(new URL(".", import.meta.url));
const FW_FILES: Record<string, string> = {
  "/firmware/Raw76Codec.cpp": "../../src/Raw76Codec.cpp",
  "/firmware/Raw76Codec.h": "../../src/Raw76Codec.h",
  "/firmware/TeslaSerial.cpp": "../../src/TeslaSerial.cpp",
  "/firmware/LedLink.cpp": "../../src/LedLink.cpp",
  "/firmware/LedLink.h": "../../src/LedLink.h",
  "/firmware/HudFeatures.h": "../../src/HudFeatures.h",
  "/firmware/vdf_fields.json": "../../tools/vdf_fields.json",
  // 顯示模擬器用：LVGL 565 影像常數（byte array C 源碼，前端解析成像素 ⇒ 同韌體逐位一致）
  "/firmware/lv_bg_neon_car.c": "../../src/lv_bg_neon_car.c",
  "/firmware/lv_bg_farewell.c": "../../src/lv_bg_farewell.c",
  "/firmware/lv_icon_lightning_64.c": "../../src/lv_icon_lightning_64.c",
  // §114 溫度膠囊圖標（CHROMA_KEYED，黑=透明）
  "/firmware/lv_ic_fan.c": "../../src/lv_ic_fan.c",
  "/firmware/lv_ic_sun.c": "../../src/lv_ic_sun.c",
  // 顯示模擬器字體：LVGL 字型 .c（glyph bitmap 真相源；前端 bit-pack 解析 ⇒ 字形逐位一致）
  "/firmware/lv_font_uni_80.c": "../../src/lv_font_uni_80.c",
  "/firmware/lv_font_uni_105.c": "../../src/lv_font_uni_105.c",
  "/firmware/lv_font_uni_226.c": "../../src/lv_font_uni_226.c",
  "/firmware/lv_font_uni_270.c": "../../src/lv_font_uni_270.c",
  "/firmware/lv_font_uni_280.c": "../../src/lv_font_uni_280.c",
  "/firmware/lv_font_uni_297.c": "../../src/lv_font_uni_297.c",
  // §S7 中文庫（HUD_NAV_ANCS 先入鏡像）：歌名／天氣／行程嘅 glyph 真相源，
  //   前端照同一份 SPARSE_TINY cmap 反解 ⇒ 缺字喺枱架同實機一樣見佔位方框，唔准前端偷偷 fallback
  "/firmware/lv_font_cjk_16.c": "../../src/lv_font_cjk_16.c",
  "/firmware/lv_font_cjk_12.c": "../../src/lv_font_cjk_12.c",
  "/firmware/lv_font_montserrat_12.c": "../../.pio/libdeps/esp32-s3-devkitc-1/lvgl/src/font/lv_font_montserrat_12.c",
  "/firmware/lv_font_montserrat_16.c": "../../.pio/libdeps/esp32-s3-devkitc-1/lvgl/src/font/lv_font_montserrat_16.c",
  "/firmware/lv_font_montserrat_18.c": "../../.pio/libdeps/esp32-s3-devkitc-1/lvgl/src/font/lv_font_montserrat_18.c",
  "/firmware/lv_font_montserrat_22.c": "../../.pio/libdeps/esp32-s3-devkitc-1/lvgl/src/font/lv_font_montserrat_22.c",
  "/firmware/lv_font_montserrat_24.c": "../../.pio/libdeps/esp32-s3-devkitc-1/lvgl/src/font/lv_font_montserrat_24.c",
  "/firmware/lv_font_montserrat_28.c": "../../.pio/libdeps/esp32-s3-devkitc-1/lvgl/src/font/lv_font_montserrat_28.c",
  "/firmware/lv_font_montserrat_48.c": "../../.pio/libdeps/esp32-s3-devkitc-1/lvgl/src/font/lv_font_montserrat_48.c",
};

const BIN_EXT = /\.(ttf|otf|woff2?|png|jpe?g|bin)$/i;

function firmwareAssets(): Plugin {
  const read = (rel: string) => fs.readFileSync(path.resolve(FW_DIR, rel));
  return {
    name: "firmware-assets",
    configureServer(server) {
      server.middlewares.use((req, res, next) => {
        const url = (req.url ?? "").split("?")[0];
        const rel = FW_FILES[url];
        if (!rel) return next();
        try {
          if (BIN_EXT.test(url)) {
            res.setHeader("Content-Type", url.endsWith(".ttf") ? "font/ttf" : "application/octet-stream");
            res.end(read(rel));
          } else {
            res.setHeader(
              "Content-Type",
              url.endsWith(".json") ? "application/json" : "text/plain; charset=utf-8",
            );
            res.end(read(rel).toString("utf8"));
          }
        } catch (e) {
          res.statusCode = 404;
          res.end(`firmware asset missing: ${rel}: ${String(e)}`);
        }
      });
    },
    generateBundle() {
      for (const [url, rel] of Object.entries(FW_FILES)) {
        try {
          this.emitFile({ type: "asset", fileName: url.slice(1), source: read(rel) });
        } catch (e) {
          this.warn(`firmware asset 讀唔到 ${rel}：${String(e)}（build 產物會缺欄表）`);
        }
      }
    },
  };
}

export default defineConfig({
  plugins: [react(), firmwareAssets()],
  resolve: { alias: { "@": fileURLToPath(new URL(".", import.meta.url)) } },
  server: { host: "127.0.0.1", proxy },
  preview: { host: "127.0.0.1", proxy },
  build: { outDir: "dist" },
});
