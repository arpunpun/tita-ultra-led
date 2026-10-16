// LVGL 字型 .c → canvas 逐像素繪字：同韌體用同一張 glyph bitmap，
//  所以字形墨跡／定位／行寬同實機逐位一致（唔再用 TTF 近似）。
//
// 真相源（vendored lvgl，調數前先讀返）：
//  · lv_font_fmt_txt.c lv_font_get_glyph_dsc_fmt_txt (L148-190)：
//    adv_px = (adv_w[16.4] + ((kvalue × kern_scale) >> 4) + 8) >> 4
//  · lv_font_fmt_txt.c get_glyph_dsc_id (L209-268)：逐 cmap 順序，第一個 range 命中
//    就話事（sparse 搵唔到都即刻 return 0，唔落下一個 cmap）
//  · lv_font_fmt_txt.c get_kern_value (L270-324)：class mapping 直接以 glyph id 索引；
//    value = class_pair_values[(left−1)·right_cnt + (right−1)]（int8，kern_scale 16）
//  · lv_draw_sw_letter.c draw_letter_normal (L225+)：bitmap 連續 bit-pack
//    （width_bit = box_w×bpp；bit_ofs = row×width_bit + col×bpp；MSB first；
//    4bpp alpha = nibble×17，_lv_bpp4_opa_table L50）
//  · lv_draw_sw_letter.c (L131-133)：glyph 頂 y = 行頂 + (line_height − base_line)
//    − box_h − ofs_y；glyph x = pen + ofs_x
//  · lv_txt.c lv_txt_get_width (L343-370)：width = Σ(adv + letter_space) − 尾 letter_space
//  · lv_draw_label.c (L294-306)：逐字 pos.x += letter_w + letter_space
//
// 字型檔由 vite 插件 firmwareAssets serve（src/lv_font_uni_*.c＋lvgl lv_font_montserrat_*.c）。

export interface LvGlyphDsc {
  bmp: number; // glyph_bitmap 內 byte offset
  adv164: number; // 16.4 定點 advance
  boxW: number;
  boxH: number;
  ofsX: number;
  ofsY: number;
}

type LvCmap =
  | { kind: "fmt0"; start: number; len: number; gidStart: number }
  | { kind: "sparse"; start: number; gidStart: number; list: Uint16Array };

interface ParsedFont {
  key: string;
  bpp: number;
  lineHeight: number;
  baseLine: number;
  kernScale: number;
  glyphs: LvGlyphDsc[];
  cmaps: LvCmap[];
  kern: null | {
    pairValues: Int8Array;
    leftMap: Uint8Array;
    rightMap: Uint8Array;
    rightCnt: number;
  };
  bitmap: Uint8Array;
}

const OPA1 = [0, 255];
const OPA2 = [0, 85, 170, 255];
const OPA3 = [0, 36, 73, 109, 146, 182, 219, 255];

export interface DrawTextOpts {
  letterSpace?: number; // lv letter_space（px）
  align?: "left" | "center"; // center：x 當容器左緣，按 lv_txt_get_width 置中
  containerW?: number; // align=center 時嘅容器寛（預設 466）
  color: string;
}

export interface LvFont {
  readonly key: string;
  readonly lineHeight: number;
  readonly baseLine: number;
  /** glyph 粒數（含 gid 0 空位）＝字型檔實際載入咗幾多塊 bitmap ⇒ 缺字判詞嘅分母。 */
  readonly glyphCount: number;
  gidOf(cp: number): number;
  dscOf(gid: number): LvGlyphDsc | null;
  kernPx(l: number, r: number): number;
  advOf(l: number, r: number): number;
  /** lv_txt_get_width：Σ(adv + ls) − 尾 ls。 */
  width(s: string, letterSpace?: number): number;
  /** LVGL label 語義：x,y = label 盒左上（行頂）；逐行 y + lineHeight。 */
  draw(ctx: CanvasRenderingContext2D, s: string, x: number, yTop: number, o: DrawTextOpts): void;
}

// ---------- 解析 ----------

const cache = new Map<string, Promise<ParsedFont>>();

export function loadLvFont(url: string, key: string): Promise<LvFont> {
  let p = cache.get(url);
  if (!p) {
    p = fetch(url)
      .then((r) => {
        if (!r.ok) throw new Error(`字型 ${url}：HTTP ${r.status}`);
        return r.text();
      })
      .then((text) => parseFont(text, key))
      .catch((e) => {
        cache.delete(url);
        throw e;
      });
    cache.set(url, p);
  }
  return p.then((f) => wrapFont(f));
}

function parseNums(body: string): number[] {
  const out: number[] = [];
  const re = /-?\d+/g;
  let m: RegExpExecArray | null;
  while ((m = re.exec(body))) out.push(Number(m[0]));
  return out;
}

// unicode_list 一律 0xAB hex 寫法——用 \d+ 會每個 token 多個 0（0x 個 0）兼把 hex 當 decimal
function parseHexNums(body: string): number[] {
  const out: number[] = [];
  const re = /0x([0-9a-fA-F]+)/g;
  let m: RegExpExecArray | null;
  while ((m = re.exec(body))) out.push(parseInt(m[1], 16));
  return out;
}

function section(text: string, marker: string): string {
  const i = text.indexOf(marker);
  if (i < 0) return "";
  const j = text.indexOf("};", i);
  return j < 0 ? "" : text.slice(i, j);
}

function parseFont(text: string, key: string): ParsedFont {
  // glyph_bitmap：連續 bit-pack byte 流。LVGL 產生器 1-2 位 hex 都寫（0xc 同 0xff 並存——
  // uni_* 全部兩位所以舊掃描器過關，montserrat 14000+ 個一位 byte 被食咗整花字形）
  const bmpBody = section(text, "glyph_bitmap[]");
  const bitmap = new Uint8Array(Math.ceil(bmpBody.length / 4) + 8);
  let nb = 0;
  for (let i = 0; i < bmpBody.length; i++) {
    if (bmpBody.charCodeAt(i) !== 0x30 || bmpBody.charCodeAt(i + 1) !== 0x78) continue;
    let v = 0;
    let n = 0;
    let k = i + 2;
    while (n < 2) {
      const c = bmpBody.charCodeAt(k);
      const d = c >= 48 && c <= 57 ? c - 48 : c >= 97 && c <= 102 ? c - 87 : c >= 65 && c <= 70 ? c - 55 : -1;
      if (d < 0) break;
      v = (v << 4) | d;
      n++;
      k++;
    }
    if (n > 0) {
      bitmap[nb++] = v;
      i = k - 1;
    }
  }

  // glyph_dsc
  const dscBody = section(text, "glyph_dsc[]");
  const glyphs: LvGlyphDsc[] = [];
  const dscRe =
    /\{\s*\.bitmap_index\s*=\s*(-?\d+)\s*,\s*\.adv_w\s*=\s*(-?\d+)\s*,\s*\.box_w\s*=\s*(-?\d+)\s*,\s*\.box_h\s*=\s*(-?\d+)\s*,\s*\.ofs_x\s*=\s*(-?\d+)\s*,\s*\.ofs_y\s*=\s*(-?\d+)\s*\}/g;
  let dm: RegExpExecArray | null;
  while ((dm = dscRe.exec(dscBody))) {
    glyphs.push({
      bmp: Number(dm[1]),
      adv164: Number(dm[2]),
      boxW: Number(dm[3]),
      boxH: Number(dm[4]),
      ofsX: Number(dm[5]),
      ofsY: Number(dm[6]),
    });
  }
  if (!glyphs.length) throw new Error(`字型 ${key}：glyph_dsc 解析失敗`);

  // cmaps
  const cmaps: LvCmap[] = [];
  const cmapRe =
    /\{\s*\.range_start\s*=\s*(\d+)\s*,\s*\.range_length\s*=\s*(\d+)\s*,\s*\.glyph_id_start\s*=\s*(\d+)\s*,\s*\.unicode_list\s*=\s*(\w+)\s*,\s*\.glyph_id_ofs_list\s*=\s*(\w+)\s*,\s*\.list_length\s*=\s*(\d+)\s*,\s*\.type\s*=\s*LV_FONT_FMT_TXT_CMAP_(\w+)\s*\}/g;
  let cm: RegExpExecArray | null;
  while ((cm = cmapRe.exec(text))) {
    const rangeStart = Number(cm[1]);
    const gidStart = Number(cm[3]);
    const listName = cm[4];
    const type = cm[7];
    if (type === "FORMAT0_TINY") {
      cmaps.push({ kind: "fmt0", start: rangeStart, len: Number(cm[2]), gidStart });
    } else if (type === "SPARSE_TINY") {
      if (listName === "NULL") continue;
      const body = section(text, `${listName}[]`);
      const nums = parseHexNums(body);
      cmaps.push({ kind: "sparse", start: rangeStart, gidStart, list: new Uint16Array(nums) });
    }
    // FORMAT0_FULL / SPARSE_FULL 目前無字型用到（montserrat/uni 都係 TINY）
  }

  // kern classes（.kern_dsc = NULL 就冇）
  let kern: ParsedFont["kern"] = null;
  const kernScale = Number(/\.kern_scale\s*=\s*(-?\d+)/.exec(text)?.[1] ?? 0);
  if (!/\.kern_dsc\s*=\s*NULL/.test(text)) {
    const pv = parseNums(section(text, "kern_class_values[]"));
    const lm = parseNums(section(text, "kern_left_class_mapping[]"));
    const rm = parseNums(section(text, "kern_right_class_mapping[]"));
    const rightCnt = Number(/\.right_class_cnt\s*=\s*(\d+)/.exec(text)?.[1] ?? 0);
    kern = {
      pairValues: new Int8Array(pv),
      leftMap: new Uint8Array(lm),
      rightMap: new Uint8Array(rm),
      rightCnt,
    };
  }

  const bpp = Number(/\.bpp\s*=\s*(\d+)/.exec(text)?.[1] ?? 4);
  if (bpp !== 1 && bpp !== 2 && bpp !== 4 && bpp !== 8) {
    throw new Error(`字型 ${key}：唔支援 bpp=${bpp}`);
  }
  const lineHeight = Number(/\.line_height\s*=\s*(\d+)/.exec(text)?.[1] ?? 0);
  const baseLine = Number(/\.base_line\s*=\s*(\d+)/.exec(text)?.[1] ?? 0);
  if (!lineHeight) throw new Error(`字型 ${key}：line_height 解析失敗`);

  return { key, bpp, lineHeight, baseLine, kernScale, glyphs, cmaps, kern, bitmap: bitmap.subarray(0, nb) };
}

// ---------- 運行時 ----------

// 上色 glyph canvas 嘅裝置像素倍率（同 SIM_CANVAS_K；DisplayTab 開局設定一次）
let GLYPH_K = 2;
export function setGlyphScale(k: number): void {
  GLYPH_K = k;
}

function wrapFont(f: ParsedFont): LvFont {
  // 上色 glyph canvas cache：gid → rgb → canvas（K 倍解析度）
  const glyphCv = new Map<number, Map<string, HTMLCanvasElement | null>>();

  const gidOf = (cp: number): number => {
    if (cp === 0) return 0;
    for (const cm of f.cmaps) {
      const rcp = cp - cm.start;
      if (cm.kind === "fmt0") {
        if (rcp >= 0 && rcp <= cm.len) return cm.gidStart + rcp;
        continue; // fmt0 range 唔含此字 → 試下一個 cmap（lv 行為：return 0；fmt0 冇得 miss）
      }
      // sparse：range 內 unicode_list 搵 rcp（bsearch；list 已排序）
      // lv 行為：range 命中但 list miss → return 0（唔落下一個 cmap）
      if (rcp < 0) continue;
      const list = cm.list;
      let lo = 0;
      let hi = list.length - 1;
      let hit = -1;
      while (lo <= hi) {
        const mid = (lo + hi) >> 1;
        if (list[mid] === rcp) {
          hit = mid;
          break;
        }
        if (list[mid] < rcp) lo = mid + 1;
        else hi = mid - 1;
      }
      return hit >= 0 ? cm.gidStart + hit : 0;
    }
    return 0;
  };

  const kernValue = (l: number, r: number): number => {
    if (!f.kern || !l || !r) return 0;
    const k = f.kern;
    const lc = l < k.leftMap.length ? k.leftMap[l] : 0;
    const rc = r < k.rightMap.length ? k.rightMap[r] : 0;
    if (!lc || !rc) return 0;
    const idx = (lc - 1) * k.rightCnt + (rc - 1);
    return idx < k.pairValues.length ? k.pairValues[idx] : 0;
  };

  const kernPx = (l: number, r: number): number => (kernValue(l, r) * f.kernScale) >> 4;

  const advOf = (l: number, r: number): number => {
    const g = f.glyphs[l];
    if (!g) return 0;
    return (g.adv164 + kernPx(l, r) + 8) >> 4;
  };

  const width = (s: string, letterSpace = 0): number => {
    let w = 0;
    const cps = Array.from(s, (c) => c.codePointAt(0) ?? 0);
    for (let i = 0; i < cps.length; i++) {
      const gid = gidOf(cps[i]);
      if (!gid) continue;
      const a = advOf(gid, i + 1 < cps.length ? gidOf(cps[i + 1]) : 0);
      if (a > 0) w += a + letterSpace;
    }
    if (w > 0) w -= letterSpace; // trim 尾 ls（lv_txt_get_width L368-369）
    return w;
  };

  const readAlpha = (bit: number): number => {
    const byte = f.bitmap[bit >> 3] ?? 0;
    const shift = 8 - f.bpp - (bit & 7);
    const v = (byte >> shift) & ((1 << f.bpp) - 1);
    if (f.bpp === 1) return OPA1[v];
    if (f.bpp === 2) return OPA2[v];
    if (f.bpp === 3) return OPA3[v];
    if (f.bpp === 4) return v * 17; // _lv_bpp4_opa_table：nibble × 17（L50）
    return v; // bpp8 直通
  };

  const glyphCanvas = (gid: number, color: string): HTMLCanvasElement | null => {
    let byColor = glyphCv.get(gid);
    if (!byColor) {
      byColor = new Map();
      glyphCv.set(gid, byColor);
    }
    if (byColor.has(color)) return byColor.get(color) ?? null;
    const g = f.glyphs[gid];
    let cv: HTMLCanvasElement | null = null;
    if (g && g.boxW > 0 && g.boxH > 0) {
      const k = GLYPH_K;
      cv = document.createElement("canvas");
      cv.width = g.boxW * k;
      cv.height = g.boxH * k;
      const c2 = cv.getContext("2d");
      if (c2) {
        const img = c2.createImageData(cv.width, cv.height);
        const d = img.data;
        const r = parseInt(color.slice(1, 3), 16);
        const gg = parseInt(color.slice(3, 5), 16);
        const b = parseInt(color.slice(5, 7), 16);
        const startBit = g.bmp * 8;
        const wbit = g.boxW * f.bpp;
        for (let y = 0; y < g.boxH; y++) {
          const rowBit = startBit + y * wbit;
          for (let x = 0; x < g.boxW; x++) {
            const a = readAlpha(rowBit + x * f.bpp);
            if (!a) continue;
            for (let dy = 0; dy < k; dy++) {
              for (let dx = 0; dx < k; dx++) {
                const o = (((y * k + dy) * cv.width + x * k + dx) << 2);
                d[o] = r;
                d[o + 1] = gg;
                d[o + 2] = b;
                d[o + 3] = a;
              }
            }
          }
        }
        c2.putImageData(img, 0, 0);
      }
    }
    byColor.set(color, cv);
    return cv;
  };

  const drawLine = (
    ctx: CanvasRenderingContext2D,
    line: string,
    penX: number,
    yTop: number,
    color: string,
    letterSpace: number,
  ): void => {
    const cps = Array.from(line, (c) => c.codePointAt(0) ?? 0);
    let pen = penX;
    const glyphTop = yTop + (f.lineHeight - f.baseLine); // baseline y
    for (let i = 0; i < cps.length; i++) {
      const gid = gidOf(cps[i]);
      const next = i + 1 < cps.length ? gidOf(cps[i + 1]) : 0;
      const adv = gid ? advOf(gid, next) : 0;
      if (gid) {
        const g = f.glyphs[gid];
        const cv = glyphCanvas(gid, color);
        if (cv && g) {
          ctx.drawImage(cv, pen + g.ofsX, glyphTop - g.boxH - g.ofsY, g.boxW, g.boxH);
        }
      } else if (cps[i] >= 0x20 && cps[i] !== 0xf8ff && cps[i] !== 0x200c) {
        // LV_USE_FONT_PLACEHOLDER（lv_draw_sw_letter.c:100-122）：缺字用**文字色 1 px 空心框**。
        //   ⚠ 框嘅尺寸喺實機嚟自未初始化嘅 `lv_font_glyph_dsc_t g`（`lv_font_get_glyph_dsc_fmt_txt`
        //   對 gid==0 直接 return false，冇碰 dsc_out）⇒ 尺寸無真相，枱架只能證「有框、佔零寬、
        //   位置唔郁」呢三件；逐字缺邊要睺注入面板嘅缺字清單，唔准靠數呢啲框。
        const asc = f.lineHeight - f.baseLine;
        ctx.save();
        ctx.strokeStyle = color;
        ctx.lineWidth = 1;
        ctx.strokeRect(pen + 0.5, glyphTop - asc + 0.5, 8, asc);
        ctx.restore();
      }
      if (adv > 0) pen += adv + letterSpace;
    }
  };

  const draw = (
    ctx: CanvasRenderingContext2D,
    s: string,
    x: number,
    yTop: number,
    o: DrawTextOpts,
  ): void => {
    const ls = o.letterSpace ?? 0;
    const lines = s.split("\n");
    for (let i = 0; i < lines.length; i++) {
      let px = x;
      if (o.align === "center") {
        const cw = o.containerW ?? 466;
        px = x + Math.floor((cw - width(lines[i], ls)) / 2);
      }
      drawLine(ctx, lines[i], px, yTop + i * f.lineHeight, o.color, ls);
    }
  };

  return {
    key: f.key,
    lineHeight: f.lineHeight,
    baseLine: f.baseLine,
    glyphCount: f.glyphs.length,
    gidOf,
    dscOf: (gid) => f.glyphs[gid] ?? null,
    kernPx,
    advOf,
    width,
    draw,
  };
}
