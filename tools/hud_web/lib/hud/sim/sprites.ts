// LVGL 影像常數 → canvas：src/lv_bg_*.c / lv_icon_*.c 係 TXT 版 byte array
// （RGB565 LE 或 RGB565+A8，見 lv_conf.h LV_COLOR_DEPTH=16／LV_COLOR_16_SWAP=0）。
//
// 點解唔用 assets/*.png：.c 係韌體真正推上面板嗰份像素（含 --scale 烘焙）。
// 由 .c 反解 ⇒ 模擬器同實機睇到嘅底色／圖標逐位一致，冇二次縮放誤差。
// 檔由 vite 插件 firmwareAssets serve（dev 讀源碼、build 入 dist/firmware/）。

export interface Sprite {
  w: number;
  h: number;
  cv: HTMLCanvasElement;
}

const cache = new Map<string, Promise<Sprite>>();

export function loadSprite(url: string, withAlpha = false): Promise<Sprite> {
  let p = cache.get(url);
  if (!p) {
    p = fetchSprite(url, withAlpha).catch((e) => {
      cache.delete(url); // 失敗唔好釘死（dev 中途改檔可重試）
      throw e;
    });
    cache.set(url, p);
  }
  return p;
}

const HEX = "0123456789abcdefABCDEF";
const HEX_VAL: Record<string, number> = {};
for (let i = 0; i < 10; i++) HEX_VAL[String(i)] = i;
for (let i = 0; i < 6; i++) {
  HEX_VAL[HEX[10 + i]] = 10 + i;
  HEX_VAL[HEX[16 + i]] = 10 + i;
}

async function fetchSprite(url: string, withAlpha: boolean): Promise<Sprite> {
  const res = await fetch(url);
  if (!res.ok) throw new Error(`影像資產 ${url}：HTTP ${res.status}`);
  const text = await res.text();

  const w = Number(/\.header\.w\s*=\s*(\d+)/.exec(text)?.[1] ?? 0);
  const h = Number(/\.header\.h\s*=\s*(\d+)/.exec(text)?.[1] ?? 0);
  if (!w || !h) throw new Error(`影像資產 ${url}：搵唔到 header.w/h`);
  const start = text.indexOf("_map[]");
  const end = start >= 0 ? text.indexOf("};", start) : -1;
  if (start < 0 || end < 0) throw new Error(`影像資產 ${url}：搵唔到 _map[] 數組`);

  const stride = withAlpha ? 3 : 2;
  const need = w * h * stride;
  const body = text.slice(start + 6, end);

  // 掃 "0xAB" 形 byte：跳過非 hex 符，一次過填 Uint8Array（432k byte ≈ 數十 ms）
  const bytes = new Uint8Array(need);
  let n = 0;
  for (let i = 0; i < body.length && n < need; i++) {
    if (body.charCodeAt(i) !== 0x30 /* '0' */) continue;
    if (body.charCodeAt(i + 1) !== 0x78 /* 'x' */) continue;
    const hi = HEX_VAL[body[i + 2]];
    const lo = HEX_VAL[body[i + 3]];
    if (hi === undefined || lo === undefined) continue;
    bytes[n++] = (hi << 4) | lo;
    i += 3;
  }
  if (n !== need) {
    throw new Error(`影像資產 ${url}：像素數唔對 ${n} ≠ ${w}×${h}×${stride}`);
  }

  const cv = document.createElement("canvas");
  cv.width = w;
  cv.height = h;
  const ctx = cv.getContext("2d");
  if (!ctx) throw new Error(`影像資產 ${url}：canvas 2d context 攞唔到`);
  // 韌體 CHROMA_KEYED（key=純黑 0x0000，同 lv_conf.h/充電環 convention）⇒ 黑像素 = 透明
  const chroma = /LV_IMG_CF_TRUE_COLOR_CHROMA_KEYED/.test(text);
  const img = ctx.createImageData(w, h);
  const out = img.data;
  for (let i = 0, p = 0; i < w * h; i++, p += stride) {
    const v = bytes[p] | (bytes[p + 1] << 8);
    const r5 = (v >> 11) & 31;
    const g6 = (v >> 5) & 63;
    const b5 = v & 31;
    const o = i << 2;
    out[o] = (r5 << 3) | (r5 >> 2);
    out[o + 1] = (g6 << 2) | (g6 >> 4);
    out[o + 2] = (b5 << 3) | (b5 >> 2);
    out[o + 3] = withAlpha ? bytes[p + 2] : chroma && v === 0 ? 0 : 255;
  }
  ctx.putImageData(img, 0, 0);
  return { w, h, cv };
}
