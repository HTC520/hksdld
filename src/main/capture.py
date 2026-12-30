#!/usr/bin/env python3
"""截取屏幕或指定窗口区域，保存为 PNG。"""
import ctypes
import json
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
VENDOR = os.path.join(ROOT, 'vendor', 'py')
if os.path.isdir(VENDOR):
    sys.path.insert(0, VENDOR)

from PIL import ImageGrab

try:
    ctypes.windll.user32.SetProcessDPIAware()
except Exception:
    pass

out = sys.argv[1]
region = None
if len(sys.argv) >= 6:
    region = tuple(int(float(sys.argv[i])) for i in (2, 3, 4, 5))
    if region[2] <= 0 or region[3] <= 0:
        region = None

title = None
if '--title' in sys.argv:
    i = sys.argv.index('--title')
    if i + 1 < len(sys.argv):
        title = sys.argv[i + 1]

if '--hwnd' in sys.argv and not region:
    i = sys.argv.index('--hwnd')
    if i + 1 < len(sys.argv):
        try:
            import ctypes
            import ctypes.wintypes as wt
            u32 = ctypes.WinDLL('user32', use_last_error=True)
            u32.GetWindowRect.argtypes = [wt.HWND, ctypes.POINTER(wt.RECT)]
            r = wt.RECT()
            if u32.GetWindowRect(int(sys.argv[i + 1]), ctypes.byref(r)):
                region = (r.left, r.top, max(1, r.right - r.left), max(1, r.bottom - r.top))
        except Exception:
            pass

if title and not region:
    # 通过 win32_helper.py 找窗口矩形
    import subprocess
    helper = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'win32_helper.py')
    p = subprocess.run([sys.executable, helper, 'list'], capture_output=True, text=True, encoding='utf-8')
    try:
        wins = json.loads(p.stdout).get('windows', [])
        hit = next((w for w in wins if title.lower() in (w.get('title') or '').lower()), None)
        if hit and hit.get('rect'):
            x1, y1, x2, y2 = hit['rect']
            region = (x1, y1, max(1, x2 - x1), max(1, y2 - y1))
    except Exception:
        pass

# 统一按 (x, y, w, h) 收集，转换为 ImageGrab 需要的 (left, top, right, bottom)
if region:
    rx, ry, rw, rh = region
    region = (rx, ry, rx + rw, ry + rh)
img = ImageGrab.grab(bbox=region, all_screens=True)
img.save(out)
