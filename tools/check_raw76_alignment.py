#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""§86 守門：C 位表 ↔ tools/vdf_fields.json ↔ hud_simulator.FIELDS。

Raw76Codec.cpp / .h 寫明呢條閘；JSON 失咗之後改表就冇人對帳。
本腳本唔連車、唔開串口，秒級跑完。

    python3 tools/check_raw76_alignment.py
"""
from __future__ import annotations

import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CPP = ROOT / "src" / "Raw76Codec.cpp"
JSON_PATH = ROOT / "tools" / "vdf_fields.json"
X_RE = re.compile(r"X\((\w+),\s*(\d+),\s*(\d+),\s*(true|false)\)")

# 同 C static_assert / 解碼註解對齊嘅錨點（名, bit, width）
ANCHORS = (
    ("timeStamp", 32, 32),
    ("uiSpeed", 128, 9),
    ("forwardCollisionWarning", 224, 2),
    ("TPMSLocation", 384, 2),
    ("tpmsPressure", 386, 8),
    ("odometer", 576, 32),
)


def parse_cpp(path: Path) -> list[dict]:
    txt = path.read_text(encoding="utf-8")
    start = txt.find("#define RAW76_FIELDS(X)")
    if start < 0:
        raise SystemExit(f"{path}: 搵唔到 RAW76_FIELDS")
    end = txt.find("struct VdfField", start)
    block = txt[start:end if end > start else None]
    rows = []
    for m in X_RE.finditer(block):
        rows.append({
            "name": m.group(1),
            "bit": int(m.group(2)),
            "width": int(m.group(3)),
            "signed": m.group(4) == "true",
        })
    return rows


def load_json(path: Path) -> list[dict]:
    if not path.is_file():
        raise SystemExit(f"缺 {path} — 呢份係 C 表嘅獨立對帳源")
    data = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(data, list):
        raise SystemExit(f"{path}: 頂層必須係 array")
    out = []
    for i, row in enumerate(data):
        try:
            out.append({
                "name": str(row["name"]),
                "bit": int(row["bit"]),
                "width": int(row["width"]),
                "signed": bool(row["signed"]),
            })
        except (KeyError, TypeError, ValueError) as e:
            raise SystemExit(f"{path}[{i}]: {e}") from e
    return out


def structural_errors(rows: list[dict], label: str) -> list[str]:
    errs = []
    if len(rows) != 128:
        errs.append(f"{label}: 欄數 {len(rows)}≠128")
    cursor = 0
    seen = set()
    for row in rows:
        name, bit, width = row["name"], row["bit"], row["width"]
        if name in seen:
            errs.append(f"{label}: 欄名重複 {name}")
        seen.add(name)
        if width < 1 or width > 32:
            errs.append(f"{label}: {name} width={width} 唔喺 1..32")
        if bit != cursor:
            errs.append(f"{label}: {name} bit={bit} 期望連續 {cursor}")
        cursor = bit + width
    if cursor != 608:
        errs.append(f"{label}: 總位寬 {cursor}≠608（76×8）")
    by_name = {r["name"]: r for r in rows}
    for name, bit, width in ANCHORS:
        got = by_name.get(name)
        if not got:
            errs.append(f"{label}: 缺錨點 {name}")
        elif got["bit"] != bit or got["width"] != width:
            errs.append(
                f"{label}: 錨點 {name} {got['width']}u@{got['bit']} "
                f"≠ {width}u@{bit}"
            )
    return errs


def row_key(row: dict) -> tuple:
    return (row["name"], row["bit"], row["width"], row["signed"])


def main() -> int:
    sys.path.insert(0, str(ROOT / "tools"))
    import hud_simulator as hs

    cpp_rows = parse_cpp(CPP)
    json_rows = load_json(JSON_PATH)
    errs = []
    errs.extend(structural_errors(cpp_rows, "C"))
    errs.extend(structural_errors(json_rows, "JSON"))

    n = max(len(cpp_rows), len(json_rows))
    for i in range(n):
        if i >= len(cpp_rows) or i >= len(json_rows):
            errs.append(f"C↔JSON 長度唔齊 idx={i}")
            break
        if row_key(cpp_rows[i]) != row_key(json_rows[i]):
            errs.append(
                f"C↔JSON[{i}] C={row_key(cpp_rows[i])} JSON={row_key(json_rows[i])}"
            )

    py = hs.FIELDS
    if len(py) != 128:
        errs.append(f"hud_simulator.FIELDS 欄數 {len(py)}≠128")
    for row in cpp_rows:
        got = py.get(row["name"])
        if got is None:
            errs.append(f"hud_simulator 缺欄 {row['name']}")
            continue
        bit, width, signed = got
        if (bit, width, signed) != (row["bit"], row["width"], row["signed"]):
            errs.append(
                f"hud_simulator.{row['name']} {(bit, width, signed)} "
                f"≠ C {(row['bit'], row['width'], row['signed'])}"
            )
    extra = sorted(set(py) - {r["name"] for r in cpp_rows})
    if extra:
        errs.append("hud_simulator 多出: " + ", ".join(extra))

    unknown_defaults = sorted(k for k in hs.DEFAULTS if k not in py)
    if unknown_defaults:
        errs.append("DEFAULTS 唔喺位表: " + ", ".join(unknown_defaults))

    if errs:
        print(f"[align] FAIL  {len(errs)} issue(s)")
        for e in errs:
            print("  ✗", e)
        return 1
    print(
        f"[align] ✓ C/JSON/Python 128 欄、608 bit、錨點一致 "
        f"(timeStamp@32 TPMSLocation@384)"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
