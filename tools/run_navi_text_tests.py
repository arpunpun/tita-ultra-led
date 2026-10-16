#!/usr/bin/env python3
# ============================================================================
#  tools/run_navi_text_tests.py — host 側編譯＋運行 tests/test_navi_text.cpp
# ----------------------------------------------------------------------------
#  紀律：本倉冇 native PlatformIO env（亦唔准為一支測試引入），compiler 逐個探：
#    1) PATH 上嘅 g++ / clang++ / c++
#    2) `python -m ziglang c++`（`pip install ziglang` 即得，唔使動系統環境）
#  全部攞唔到 ⇒ exit 2 並講人話（唔准靜默「跳過當通過」）。
#  用法：python tools/run_navi_text_tests.py   （喺倉根或者任何位置都得）
# ============================================================================
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "tests" / "test_navi_text.cpp"
OUT_DIR = ROOT / "tests" / "build"


def find_compiler():
    for exe in ("g++", "clang++", "c++"):
        p = shutil.which(exe)
        if p:
            return [p]
    probe = [sys.executable, "-m", "ziglang", "c++", "--version"]
    try:
        r = subprocess.run(probe, capture_output=True, text=True, timeout=30)
        if r.returncode == 0:
            return [sys.executable, "-m", "ziglang", "c++"]
    except (OSError, subprocess.TimeoutExpired):
        pass
    return None


def main():
    cc = find_compiler()
    if cc is None:
        print("NO COMPILER: g++／clang++／c++ 都唔喺 PATH，ziglang 亦未裝。")
        print("還原方法（擇一）：")
        print(f"  {sys.executable} -m pip install ziglang")
        print("  或者裝任何 MinGW/LLVM 並加入 PATH")
        return 2

    OUT_DIR.mkdir(parents=True, exist_ok=True)
    out = OUT_DIR / ("test_navi_text" + (".exe" if sys.platform == "win32" else ""))
    flags = ["-std=c++11", "-Wall", "-Wextra", "-Werror"]
    # zig/clang 將自身 libc++ header 當 user header 送 ⇒ 每次幾百條 nullability 雜訊，
    # 會淹咗真正嘅 fail 行。呢條只壓 clang 系先至睇到輸出（g++ 唔識呢個 -W 旗標）。
    joined = " ".join(cc).lower()
    if "ziglang" in joined or "clang" in joined:
        flags.append("-Wno-nullability-completeness")
    cmd = cc + flags + [f"-I{ROOT / 'src'}", str(SRC), "-o", str(out)]
    print("compile:", " ".join(cmd))
    r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if r.returncode != 0:
        print(r.stdout)
        print(r.stderr)
        print("COMPILE FAILED")
        return 1
    if r.stderr.strip():
        print("[warnings]\n" + r.stderr)

    run = subprocess.run([str(out)], capture_output=True, text=True,
                         encoding="utf-8", errors="replace")
    print(run.stdout, end="")
    if run.stderr.strip():
        print(run.stderr)
    print(f"exit={run.returncode}")
    return run.returncode


if __name__ == "__main__":
    sys.exit(main())
