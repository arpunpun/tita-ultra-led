#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
tools/check_sim_citations.py — 核對枱架（web sim）註解入面嘅 `L####` 源碼行號有冇漂移。

點解要呢支：`tools/hud_web/lib/hud/sim/*.ts` 每條常量／每段邏輯都註明佢鏡像緊固件邊一行
  （紅線 8「雙端同步」嘅導航面）。固件每加一段，下面所有行號就整體下移 ⇒ 註解會講大話，
  而本倉檔頭就寫明「註解會講大話，代碼先係真相」。行號係**搵唔到反證嘅斷言**，所以只能
  機械化覆核，唔准靠人眼掃 700+ 條。

判定口徑（最緊要係**唔准造假證據**，所以寧願少報）：
  · 只認**唯一錨**：註解入面嘅識別符（變數／函式／`#define` 名）喺目標檔**只出現一次**
    ⇒ 先至可以斷言「呢個行號指緊佢」。出現多次 ⇒ 呢條註解**無法機械判定**（`NOANCHOR`），
    因為唔知原本想指邊一個，硬改就係第二份真相。
  · 唯一錨喺 `±tol` 之內 ⇒ `OK`；喺別處 ⇒ `STALE`（直接俾真實行號，人手決定改唔改）。
  · 多於一個唯一錨但互相打架 ⇒ `CONFLICT`（通常係註解混咗兩個來源，照報出嚟）。
  · `MISSFILE`：行號超出目標檔檔長 ⇒ 該檔結構上唔可能有呢行（一定係漂移或寫錯檔）。
  · 目標檔判定：本行行號之前冇寫檔名 ⇒ 純註解行容許喺**同一註解段**（相連嘅 `//` 行）內
      繼承；都繼承唔到 ⇒ **逐個候選檔試**，得一個檔講到數先算（`OK`／`STALE`），
      兩個以上都講得通 ⇒ `AMBIG`（唔准猜，亦唔准報漂移）。
      ⚠ 唔准跨全文繼承：`fsd.ts` 上面一段講 `NaviRoll.cpp`，下面成批裸 `// L3906` 屬
        `NaviUI.cpp` ⇒ 跨全文會將大片正常註解誤判做 MISSFILE（誤報比唔報更糟）。
  · `MISSFILE` 只對**本行親寫**嘅目標檔生效：推斷出嚟嘅目標超檔長唔算證據。
  · **只出報告，冇寫入路徑**（唔做 `--fix`）：700+ 條註解自動改會把「指整段」改成「指段尾」，
    呢類錯向喺 diff 入面睇唔到。
用法：
    py -3 tools/check_sim_citations.py                    # 全部 sim＋navi 檔
    py -3 tools/check_sim_citations.py --only viewctx     # 只睺一粒
    py -3 tools/check_sim_citations.py --bad-only         # 只印 STALE/CONFLICT/MISSFILE
    py -3 tools/check_sim_citations.py --tol 5
"""
import argparse
import pathlib
import re
import sys

TARGETS = {
    "NaviUI.cpp": "src/NaviUI.cpp",
    "NaviUI.h": "src/NaviUI.h",
    "main.cpp": "src/main.cpp",
    "Raw76Codec.cpp": "src/Raw76Codec.cpp",
    "TeslaSerial.cpp": "src/TeslaSerial.cpp",
    "NaviRoll.cpp": "src/NaviRoll.cpp",
    "NaviANCS.cpp": "src/NaviANCS.cpp",
    "NaviText.h": "src/NaviText.h",
    "HudFeatures.h": "src/HudFeatures.h",
    "RadarUI.cpp": "src/RadarUI.cpp",
    "HudRadar.cpp": "src/HudRadar.cpp",
    "HudConfig.cpp": "src/HudConfig.cpp",
    "LedLink.cpp": "src/LedLink.cpp",
}
DEFAULT_TARGET = "NaviUI.cpp"

CITE = re.compile(r"\bL(\d{2,5})(?:[-–/](\d{2,5}))?")
IDENT = re.compile(r"[A-Za-z_][A-Za-z_0-9]{2,}")
# 只剔走「TS 側語法／度量詞」；固件識別符一律留低，由出現次數決定可信唔可信
NOISE = {
    "const", "let", "var", "function", "return", "true", "false", "null", "undefined",
    "export", "import", "from", "this", "void", "number", "string", "Math", "floor",
    "ceil", "round", "abs", "min", "max", "push", "forEach", "filter", "map", "ctx",
    "NaviUI", "NaviANCS", "main", "cpp", "https", "http", "spec", "README", "SIM",
    "overlay", "render", "drive", "brief", "media", "geom", "fsd", "rims", "charge",
    "loading", "sprites", "viewctx", "store", "ts",
}


def nearest_before(text, names, cite_pos):
    """`text` 入面喺 `cite_pos` **之前**最接近嘅檔名；冇 ⇒ None。
    ⚠ 唔准用「整段最右嘅檔名」：`MEDIA_PILL_DX // NaviUI.h L186` 之後先出現
      `NaviUI.cpp` 嘅話，成條判詞會改錯檔（行號屬 .h，錨去 .cpp 一定報漂移）。"""
    best, best_pos = None, -1
    for name in names:
        pos = text.rfind(name, 0, cite_pos)
        if pos > best_pos:
            best, best_pos = name, pos
    return best


def is_comment(ln):
    s = ln.lstrip()
    return s.startswith("//") or s.startswith("*") or s.startswith("/*")


def comment_blocks(lines):
    """相連嘅純註解行合併做「一段」⇒ 行號繼承只准喺**同一段**內發生。
    點解要收到段：`fsd.ts` 上面 L188 嗰段講緊 `NaviRoll.cpp`，下面 L489+ 一堆裸
      `// L3906` 全部屬 `NaviUI.cpp` 光毯段 ⇒ 若跨全文繼承會將成片正常註解誤判做
      MISSFILE（誤報比唔報更糟）。返回 `{行 index(0-based): (段起, 段文本)}`。"""
    out = {}
    i = 0
    while i < len(lines):
        if not is_comment(lines[i]):
            i += 1
            continue
        j = i
        while j + 1 < len(lines) and is_comment(lines[j + 1]):
            j += 1
        seg = "\n".join(lines[i:j + 1])
        for k in range(i, j + 1):
            out[k] = (i, seg)
        i = j + 1
    return out


def resolve_target(lines, blocks, idx0, cite_pos_in_line):
    """回 (target, 來源標記, 明唔明確)。優先本行行號之前嘅檔名；純註解行容許喺**同一段**內繼承。
    兩者都冇 ⇒ `明確=False`，交俾主迴圈逐個候選檔試（唔准直接當 NaviUI.cpp 判）。"""
    ln = lines[idx0]
    if not is_comment(ln):
        got = nearest_before(ln, TARGETS, cite_pos_in_line)
        return (got or DEFAULT_TARGET), "", got is not None
    got = nearest_before(ln, TARGETS, cite_pos_in_line)
    if got:
        return got, "", True
    blk = blocks.get(idx0)
    if blk:
        start, seg = blk
        offset = sum(len(lines[k]) + 1 for k in range(start, idx0)) + cite_pos_in_line
        got = nearest_before(seg, TARGETS, offset)
        if got:
            return got, f"[段 L{start + 1}]", True
    return DEFAULT_TARGET, "", False


# 錨嘅品質閘：行號註解要嘅係「呢個名」，唔係「呢個英文詞」。
#   收：帶底線嘅 C 名（`navi_set_bsm_band`／`MEDIA_PILL_DX`）或夠長嘅 camelCase（`driverBrake`）。
#   剔：`low`／`high`／`state`／`x84`／`ms18` 呢類到處都是或者根本係度量詞，
#        佢哋會將正確嘅註解誤判成漂移（誤報比唔報更糟：會引人去改啱嘅嘢）。
STOP = {
    "low", "high", "state", "area", "pack", "want", "drop", "fall", "band", "clamp",
    "write", "only", "change", "request", "continue", "else", "target", "phase",
    "true", "false", "speed", "gear", "size", "color", "label", "align", "radius",
    "angle", "step", "mode", "draw", "init", "update", "line", "note", "same",
}


def anchors_of(text):
    out = []
    for m in IDENT.finditer(text):
        w = m.group(0)
        if w in NOISE or w in STOP:
            continue
        if w.isupper() and len(w) < 5:
            continue
        qualified = ("_" in w and len(w) >= 6) or (len(w) >= 9 and any(c.isupper() for c in w[1:]))
        if qualified:
            out.append((m.start(), w))
    return out



def wide_anchors(lines, blocks, idx0, cite_pos_in_line):
    """本行冇合格錨 ⇒ 試**同一註解段**之前嘅錨（`--wide` 先開）。
    點解預設唔開：段內錨可能屬上一條行號（例如一段列晒五個常數各帶行號），
      跨行食錨會將正確註解判成漂移 ⇒ 只當額外情報，唔入判詞。
      實測反例：`render.ts:13-14`（檔頭段 L1 帶 `NaviUI.cpp`＋成批 §S 名）喺 `--wide`
      之下報 3 條 CONFLICT，人眼核過 L5127/L5241/L5319 全部正確 ⇒ CONFLICT 唔等於錯。"""
    blk = blocks.get(idx0)
    if not blk:
        return []
    start, seg = blk
    offset = sum(len(lines[k]) + 1 for k in range(start, idx0)) + cite_pos_in_line
    return [w for pos, w in anchors_of(seg) if pos < offset]


def build_index(root, rel):
    path = root / rel
    lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    idx = {}
    for i, ln in enumerate(lines, 1):
        for m in IDENT.finditer(ln):
            idx.setdefault(m.group(0), set()).add(i)
    return lines, idx


def judge(root, caches, anchors, tgt, lo, hi, tol):
    """回 (verdict, 說明, 實際行) 或 None（呢個檔冇合格唯一錨 ⇒ 判唔到）。"""
    if tgt not in caches:
        rel = TARGETS[tgt]
        caches[tgt] = build_index(root, rel) if (root / rel).exists() else ([], {})
    lines, idx = caches[tgt]
    if not lines:
        return None
    uniq = {}
    for w in anchors:
        p = sorted(idx.get(w, ()))
        if len(p) == 1:
            uniq[w] = p[0]
    if not uniq:
        return None
    if hi > len(lines):
        return "MISSFILE", "行號超出檔長", []
    window = range(max(1, lo - tol), min(len(lines), hi + tol) + 1)
    good = {w: p for w, p in uniq.items() if p in window}
    bad = {w: p for w, p in uniq.items() if p not in window}
    if good and not bad:
        return "OK", "／".join(sorted(good)), []
    if good and bad:
        return "CONFLICT", "／".join(f"{w}→{p}" for w, p in sorted(bad.items())), []
    places = sorted(set(bad.values()))
    if len(places) == 1:
        return "STALE", "／".join(sorted(bad)), places
    return "CONFLICT", "錨互相唔同點", places


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tol", type=int, default=20)
    ap.add_argument("--only", default="")
    ap.add_argument("--bad-only", action="store_true")
    ap.add_argument("--wide", action="store_true",
                    help="本行冇錨時容許食同一註解段之前嘅錨（覆蓋率高、誤報亦高，只作情報）")
    args = ap.parse_args()

    root = pathlib.Path(__file__).resolve().parents[1]
    sim = root / "tools/hud_web/lib/hud"
    ts_files = sorted(list((sim / "sim").glob("*.ts")) + list((sim / "navi").glob("*.ts")))
    if args.only:
        ts_files = [p for p in ts_files if args.only in p.name]

    caches = {}
    stats = {"OK": 0, "STALE": 0, "CONFLICT": 0, "MISSFILE": 0,
             "NOANCHOR": 0, "AMBIG": 0}
    rows = []
    for ts in ts_files:
        src_lines = ts.read_text(encoding="utf-8", errors="replace").splitlines()
        blocks = comment_blocks(src_lines)
        for lineno, text in enumerate(src_lines, 1):
            for m in CITE.finditer(text):
                lo = int(m.group(1))
                b = m.group(2)
                hi = int(b) if b and int(b) >= lo else lo
                anchors = [w for pos, w in anchors_of(text) if pos < m.start()]
                if not anchors and args.wide:
                    anchors = wide_anchors(src_lines, blocks, lineno - 1, m.start())
                tgt, mark, explicit = resolve_target(src_lines, blocks, lineno - 1, m.start())
                if not anchors:
                    stats["NOANCHOR"] += 1
                    continue
                res = judge(root, caches, anchors, tgt, lo, hi, args.tol) if explicit else None
                if explicit and res is None:
                    stats["NOANCHOR"] += 1
                    continue
                if res is None:
                    # 目標檔冇寫明 ⇒ 目標屬推斷。推斷唔起：逐個候選檔試，
                    # **得一個**講到數先算；兩個以上 ⇒ AMBIG（唔准猜、亦唔准報漂移）。
                    hits = []
                    for cand in TARGETS:
                        r = judge(root, caches, anchors, cand, lo, hi, args.tol)
                        if r and r[0] in ("OK", "STALE", "CONFLICT"):
                            hits.append((cand, r))
                    ok = [h for h in hits if h[1][0] == "OK"]
                    if len(ok) == 1:
                        stats["OK"] += 1
                        continue
                    if len(ok) > 1:
                        stats["AMBIG"] += 1
                        rows.append(("AMBIG", ts.name, lineno,
                                     "／".join(c for c, _ in ok), lo, hi,
                                     "多個檔都講得通", []))
                        continue
                    # ⚠ 推斷目標**唔准報 STALE**：唔知作者本意邊個檔，就冇資格斷言
                    #   「呢個行號漂咗」。得一個檔有唯一錨但喺別處 ⇒ 照實歸入無法判定。
                    stats["NOANCHOR"] += 1
                    continue
                verdict, ids, where = res
                stats[verdict] += 1
                if verdict != "OK":
                    rows.append((verdict, ts.name, lineno, tgt + mark, lo, hi, ids, where))

    for verdict, name, ts_line, tgt, lo, hi, ids, where in rows:
        if args.bad_only and verdict == "OK":
            continue
        w = ",".join(str(x) for x in where[:4]) if where else "—"
        print(f"{verdict:9} {name}:{ts_line} → {tgt} L{lo}"
              f"{'' if hi == lo else '-' + str(hi)}  錨={ids}  實際={w}")
    judged = stats["OK"] + stats["STALE"] + stats["CONFLICT"] + stats["MISSFILE"]
    print(f"\n可判 {judged} 條：OK {stats['OK']}／STALE {stats['STALE']}／"
          f"CONFLICT {stats['CONFLICT']}／MISSFILE {stats['MISSFILE']}；"
          f"機械無法判定 {stats['NOANCHOR'] + stats['AMBIG']} 條"
          f"（無合格唯一錨 {stats['NOANCHOR']}／目標檔多解 {stats['AMBIG']}）")
    return 1 if (stats["STALE"] or stats["MISSFILE"]) else 0


if __name__ == "__main__":
    sys.exit(main())
