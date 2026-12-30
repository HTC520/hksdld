#!/usr/bin/env python3
"""Minimal Win32 window-level helper (no memory reads, no injection, no OCR)."""
import ctypes
import ctypes.wintypes as wt
import json
import sys
import time

user32 = ctypes.WinDLL("user32", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)

user32.EnumWindows.argtypes = [ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM), wt.LPARAM]
user32.GetWindowTextW.argtypes = [wt.HWND, wt.LPWSTR, ctypes.c_int]
user32.GetClassNameW.argtypes = [wt.HWND, wt.LPWSTR, ctypes.c_int]
user32.GetWindowRect.argtypes = [wt.HWND, ctypes.POINTER(wt.RECT)]
user32.IsWindowVisible.argtypes = [wt.HWND]
user32.GetWindowThreadProcessId.argtypes = [wt.HWND, ctypes.POINTER(wt.DWORD)]
user32.SetForegroundWindow.argtypes = [wt.HWND]
user32.SetWindowPos.argtypes = [wt.HWND, wt.HWND, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, wt.UINT]
user32.GetForegroundWindow.argtypes = []
user32.GetForegroundWindow.restype = wt.HWND

ULONG_PTR = ctypes.c_uint64 if ctypes.sizeof(ctypes.c_void_p) == 8 else ctypes.c_uint32


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [("dx", wt.LONG), ("dy", wt.LONG), ("mouseData", wt.DWORD),
                ("dwFlags", wt.DWORD), ("time", wt.DWORD), ("dwExtraInfo", ULONG_PTR)]


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [("wVk", wt.WORD), ("wScan", wt.WORD), ("dwFlags", wt.DWORD),
                ("time", wt.DWORD), ("dwExtraInfo", ULONG_PTR)]


class HARDWAREINPUT(ctypes.Structure):
    _fields_ = [("uMsg", wt.DWORD), ("wParamL", wt.WORD), ("wParamH", wt.WORD)]


class INPUT_UNION(ctypes.Union):
    _fields_ = [("mi", MOUSEINPUT), ("ki", KEYBDINPUT), ("hi", HARDWAREINPUT)]


class INPUT(ctypes.Structure):
    _fields_ = [("type", wt.DWORD), ("u", INPUT_UNION)]


user32.SendInput.argtypes = [wt.UINT, ctypes.POINTER(INPUT), ctypes.c_int]
user32.SetCursorPos.argtypes = [ctypes.c_int, ctypes.c_int]


def proc_name(pid):
    h = kernel32.OpenProcess(0x1000, False, pid)
    if not h:
        return ""
    try:
        buf = ctypes.create_unicode_buffer(260)
        size = wt.DWORD(260)
        if kernel32.QueryFullProcessImageNameW(h, 0, buf, ctypes.byref(size)):
            return buf.value.rsplit("\\", 1)[-1]
    finally:
        kernel32.CloseHandle(h)
    return ""


def list_windows():
    out = []

    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def cb(hwnd, _):
        if not user32.IsWindowVisible(hwnd):
            return True
        title = ctypes.create_unicode_buffer(512)
        cls = ctypes.create_unicode_buffer(256)
        rect = wt.RECT()
        pid = wt.DWORD()
        user32.GetWindowTextW(hwnd, title, 512)
        user32.GetClassNameW(hwnd, cls, 256)
        user32.GetWindowRect(hwnd, ctypes.byref(rect))
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
        if not title.value and not cls.value:
            return True
        out.append({
            "hwnd": int(hwnd),
            "title": title.value,
            "class": cls.value,
            "process": proc_name(pid.value) if pid.value else "",
            "rect": [rect.left, rect.top, rect.right, rect.bottom],
        })
        return True

    user32.EnumWindows(cb, 0)
    return out


def window_info(hwnd):
    if not hwnd or not user32.IsWindowVisible(hwnd):
        return None
    title = ctypes.create_unicode_buffer(512)
    cls = ctypes.create_unicode_buffer(256)
    rect = wt.RECT()
    pid = wt.DWORD()
    user32.GetWindowTextW(hwnd, title, 512)
    user32.GetClassNameW(hwnd, cls, 256)
    user32.GetWindowRect(hwnd, ctypes.byref(rect))
    user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
    return {
        "hwnd": int(hwnd),
        "title": title.value,
        "class": cls.value,
        "process": proc_name(pid.value) if pid.value else "",
        "rect": [rect.left, rect.top, rect.right, rect.bottom],
    }


def foreground():
    return window_info(user32.GetForegroundWindow())


def focus(hwnd):
    return bool(user32.SetForegroundWindow(hwnd))


def drag(hwnd):
    """模拟按住标题栏拖动，与原版 WebView2 window.drag 一致。"""
    WM_NCLBUTTONDOWN = 0x00A1
    HTCAPTION = 2
    user32.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
    return bool(user32.PostMessageW(int(hwnd), WM_NCLBUTTONDOWN, HTCAPTION, 0))


def resize(hwnd, edge):
    """模拟拖拽窗口边沿缩放，与原版 WebView2 window.resizeStart 一致。"""
    WM_NCLBUTTONDOWN = 0x00A1
    ht = {
        "topLeft": 13, "top": 12, "topRight": 14,
        "left": 10, "right": 11,
        "bottomLeft": 16, "bottom": 15, "bottomRight": 17,
    }.get(edge)
    if ht is None:
        return False
    user32.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
    return bool(user32.PostMessageW(int(hwnd), WM_NCLBUTTONDOWN, ht, 0))


def topmost(hwnd):
    """把窗口提到 HWND_TOPMOST，确保压过无边框/全屏游戏窗口。"""
    HWND_TOPMOST = -1
    SWP_NOSIZE = 0x0001
    SWP_NOMOVE = 0x0002
    SWP_NOACTIVATE = 0x0010
    SWP_SHOWWINDOW = 0x0040
    return bool(user32.SetWindowPos(
        int(hwnd), HWND_TOPMOST, 0, 0, 0, 0,
        SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE | SWP_SHOWWINDOW,
    ))


def click(x, y):
    user32.SetCursorPos(int(x), int(y))
    time.sleep(0.05)
    down = INPUT(type=0, u=INPUT_UNION(mi=MOUSEINPUT(dwFlags=0x0002)))
    up = INPUT(type=0, u=INPUT_UNION(mi=MOUSEINPUT(dwFlags=0x0004)))
    arr = (INPUT * 2)(down, up)
    return user32.SendInput(2, arr, ctypes.sizeof(INPUT)) == 2


def key(vk):
    down = INPUT(type=1, u=INPUT_UNION(ki=KEYBDINPUT(wVk=int(vk))))
    up = INPUT(type=1, u=INPUT_UNION(ki=KEYBDINPUT(wVk=int(vk), dwFlags=0x0002)))
    arr = (INPUT * 2)(down, up)
    return user32.SendInput(2, arr, ctypes.sizeof(INPUT)) == 2


def main():
    action = sys.argv[1] if len(sys.argv) > 1 else "list"
    if action == "list":
        result = {"ok": True, "windows": list_windows()}
    elif action == "snapshot":
        result = {"ok": True, "windows": list_windows(), "foreground": foreground()}
    elif action == "foreground":
        result = {"ok": True, "window": foreground()}
    elif action == "focus":
        result = {"ok": focus(int(sys.argv[2]))}
    elif action == "topmost":
        result = {"ok": topmost(int(sys.argv[2]))}
    elif action == "drag":
        result = {"ok": drag(int(sys.argv[2]))}
    elif action == "resize":
        result = {"ok": resize(int(sys.argv[2]), sys.argv[3])}
    elif action == "click":
        result = {"ok": click(int(sys.argv[2]), int(sys.argv[3]))}
    elif action == "key":
        result = {"ok": key(int(sys.argv[2]))}
    else:
        result = {"ok": False, "error": "unknown action"}
    sys.stdout.write(json.dumps(result, ensure_ascii=False))


if __name__ == "__main__":
    main()
