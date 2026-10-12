// 封包：LSB-first 位打包／解包（對齊 Raw76Codec.cpp vdfGet 同 hud_simulator.pack_frame）。
import type { FieldTable } from "../fw/fields";
import { FRAME_BYTES } from "../types";

/** values 欄名 → raw 值（bool 收 number|boolean）。未知欄名直接抛 — 唔准靜靜漏欄。 */
export function packFrame(table: FieldTable, values: Record<string, number | boolean>): Uint8Array {
  const buf = new Uint8Array(FRAME_BYTES);
  for (const [name, v] of Object.entries(values)) {
    const f = table.byName.get(name);
    if (!f) throw new Error(`packFrame: 未知欄位 ${name}`);
    const n = typeof v === "boolean" ? (v ? 1 : 0) : Math.trunc(v);
    const mask = f.width === 32 ? 0xffffffff : (1 << f.width) - 1;
    const u = (n >>> 0) & mask;
    for (let k = 0; k < f.width; k++) {
      if ((u >>> k) & 1) {
        const b = f.bit + k;
        buf[b >> 3] |= 1 << (b & 7);
      }
    }
  }
  return buf;
}

/** 讀一個欄（無號原始值）。 */
export function unpackFrame(table: FieldTable, frame: Uint8Array, name: string): number {
  const f = table.byName.get(name);
  if (!f) throw new Error(`unpackFrame: 未知欄位 ${name}`);
  let v = 0;
  for (let k = 0; k < f.width; k++) {
    const b = f.bit + k;
    v = (v | (((frame[b >> 3] >> (b & 7)) & 1) << k)) >>> 0;
  }
  return v;
}

/** 讀一個欄並按 signed 定義做二補數還原（width=32 signed 直返原值）。 */
export function unpackSigned(table: FieldTable, frame: Uint8Array, name: string): number {
  const f = table.byName.get(name);
  if (!f) throw new Error(`unpackSigned: 未知欄位 ${name}`);
  const u = unpackFrame(table, frame, name);
  if (f.signed && f.width < 32 && (u & (1 << (f.width - 1)))) return u - (1 << f.width);
  return u;
}

/** 76B hex（空格分隔、大寫）— 日誌同預覽共用格式。 */
export function hexDump(frame: Uint8Array): string {
  return Array.from(frame, (b) => b.toString(16).padStart(2, "0").toUpperCase()).join(" ");
}

/** 76B hex 一行（無空格）— 對帳燒錄器／copy-paste 用。 */
export function hexCompact(frame: Uint8Array): string {
  return Array.from(frame, (b) => b.toString(16).padStart(2, "0").toUpperCase()).join("");
}
