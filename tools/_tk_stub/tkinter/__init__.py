# 最小 tkinter 替身：俾**冇 GUI 嘅機**跑 `tools/inject_scenarios.py --selfcheck`
#   （呢條路徑structurally 只驗編碼／場景邏輯，唔碰窗口）。
# ⚠ 唔准被讀成「已驗證 UI」：`mainloop()` 一律 raise ⇒ 一日 selfcheck 需要真窗口，
#   佢會響，唔會靜靜地扮通過。本檔只服務取證，唔進 firmware 建置。
import sys, types

class _Node:
    def __init__(self, *a, **k): pass
    def __getattr__(self, n): return _Node()
    def __call__(self, *a, **k): return _Node()

class _Auto(type):
    def __getattr__(cls, n): return _Node

class Widget(metaclass=_Auto):
    def __init__(self, *a, **k): pass
    def __getattr__(self, n): return _Node()
    def __call__(self, *a, **k): return _Node()

class StringVar:
    def __init__(self, *a, **k): self._v = k.get("value", "")
    def set(self, v): self._v = v
    def get(self): return self._v

class IntVar(StringVar):
    def get(self): return int(self._v or 0)

class DoubleVar(StringVar):
    def get(self): return float(self._v or 0.0)

class BooleanVar(StringVar):
    def get(self): return bool(self._v)

Tk = Frame = Label = Button = Entry = Canvas = Toplevel = Misc = Widget
class _Const(str): pass
END = NW = NE = SW = SE = W = E = N = S = BOTH = X = Y = LEFT = RIGHT = TOP = BOTTOM = "const"
NORMAL = DISABLED = ACTIVE = "normal"
RIDGE = GROOVE = SOLID = FLAT = RAISED = SUNKEN = "relief"
ttk = types.ModuleType("ttk"); ttk.__getattr__ = lambda n: Widget
sys.modules["tkinter.ttk"] = ttk
fd = types.ModuleType("tkinter.filedialog"); fd.__getattr__ = lambda n: (lambda *a, **k: "")
sys.modules["tkinter.filedialog"] = fd
mb = types.ModuleType("tkinter.messagebox"); mb.__getattr__ = lambda n: (lambda *a, **k: True)
sys.modules["tkinter.messagebox"] = mb

def mainloop():
    raise AssertionError("selfcheck 唔應該需要窗口 ⇒ 請喺有 GUI 嘅機真跑一次")
