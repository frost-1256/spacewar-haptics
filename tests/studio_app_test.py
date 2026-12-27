# SPDX-License-Identifier: MIT
"""Runs the x64 EpiHapticsStudio.exe on a desktop of its own, so nothing appears on the screen.

    build_host_tests.cmd studio_app
    python studio_app_test.py

There is no driver on a PC: this covers the window, drawing, music capture, the
notification area, files, a second start, autostart, and the way out. The taskbar on that desktop
is a stand-in made here. The program always gets --data, so it never opens the Run key of the
user; the test checks that too.
"""
import ctypes
import json
import pathlib
import sys
import tempfile
import threading
import time
import winreg
from ctypes import wintypes as w

EXE = pathlib.Path(__file__).resolve().parent.parent / "build/test/studio_app/EpiHapticsStudio.exe"
u = ctypes.WinDLL("user32", use_last_error=True)
k = ctypes.WinDLL("kernel32", use_last_error=True)
for f, r, a in [(u.CreateDesktopW, w.HANDLE, [w.LPCWSTR, w.LPVOID, w.LPVOID, w.DWORD, w.DWORD, w.LPVOID]), (u.SetThreadDesktop, w.BOOL, [w.HANDLE]),
                (u.FindWindowW, w.HWND, [w.LPCWSTR, w.LPCWSTR]), (u.PostMessageW, w.BOOL, [w.HWND, w.UINT, w.WPARAM, w.LPARAM]),
                (u.SendMessageTimeoutW, w.LPARAM, [w.HWND, w.UINT, w.WPARAM, w.LPARAM, w.UINT, w.UINT, w.LPVOID]),
                (u.IsWindowVisible, w.BOOL, [w.HWND]),
                (u.ShowWindow, w.BOOL, [w.HWND, ctypes.c_int]), (u.IsIconic, w.BOOL, [w.HWND]), (u.IsZoomed, w.BOOL, [w.HWND]),
                (u.DefWindowProcW, w.LPARAM, [w.HWND, w.UINT, w.WPARAM, w.LPARAM]), (u.DestroyWindow, w.BOOL, [w.HWND]),
                (u.CreateWindowExW, w.HWND, [w.DWORD, w.LPCWSTR, w.LPCWSTR, w.DWORD] + [ctypes.c_int] * 4 + [w.HWND, w.HMENU, w.HINSTANCE, w.LPVOID]),
                (k.WaitForSingleObject, w.DWORD, [w.HANDLE, w.DWORD]), (k.GetExitCodeProcess, w.BOOL, [w.HANDLE, w.LPVOID]),
                (k.TerminateProcess, w.BOOL, [w.HANDLE, w.UINT]),
                (k.CreateProcessW, w.BOOL, [w.LPCWSTR, w.LPWSTR, w.LPVOID, w.LPVOID, w.BOOL, w.DWORD, w.LPVOID, w.LPCWSTR, w.LPVOID, w.LPVOID])]:
    f.restype, f.argtypes = r, a


class Startup(ctypes.Structure):
    _fields_ = [("cb", w.DWORD), ("r", w.LPWSTR), ("desktop", w.LPWSTR), ("title", w.LPWSTR), ("n", w.DWORD * 8), ("show", w.WORD), ("cb2", w.WORD), ("r2", w.LPVOID), ("h", w.HANDLE * 3)]


class Process(ctypes.Structure):
    _fields_ = [("process", w.HANDLE), ("thread", w.HANDLE), ("pid", w.DWORD), ("tid", w.DWORD)]


def check(condition, text):
    print(("ok    " if condition else "FAIL  ") + text)
    if not condition:
        for p in running:
            k.TerminateProcess(p.process, 9)
        sys.exit(1)


def start(*arguments):
    s, p = Startup(), Process()
    s.cb, s.desktop = ctypes.sizeof(s), "WinSta0\\EpiHapticsTest"
    line = ctypes.create_unicode_buffer(" ".join([f'"{EXE}"', "--data", f'"{data}"', *arguments]))
    check(k.CreateProcessW(None, line, None, None, False, 0, None, None, ctypes.byref(s), ctypes.byref(p)), "started " + " ".join(arguments))
    running.append(p)
    return p


def window():
    for _ in range(50):
        h = u.FindWindowW("EpiHapticsStudioWindow", None)
        if h:
            return h
        time.sleep(0.1)
    return None


def alive(h):
    return u.SendMessageTimeoutW(h, 0, 0, 0, 2, 2000, None) != 0 or ctypes.get_last_error() == 0


def ended(p, seconds=8, expected=0):
    code = w.DWORD(99)
    done = k.WaitForSingleObject(p.process, seconds * 1000) == 0
    k.GetExitCodeProcess(p.process, ctypes.byref(code))
    return done and code.value == expected


def state(h):
    answer = ctypes.c_size_t(99)
    u.SendMessageTimeoutW(h, TRAY_STATE, 0, 0, 2, 3000, ctypes.byref(answer))
    return answer.value


def until(condition, seconds=4):
    end = time.time() + seconds
    while time.time() < end:
        if condition():
            return True
        time.sleep(0.05)
    return False


def run_key():
    """The real entry of the user. Only read."""
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r"Software\Microsoft\Windows\CurrentVersion\Run") as key:
            return winreg.QueryValueEx(key, "EpiHapticsStudio")
    except FileNotFoundError:
        return None


PROCEDURE = ctypes.WINFUNCTYPE(w.LPARAM, w.HWND, w.UINT, w.WPARAM, w.LPARAM)


class WindowClass(ctypes.Structure):
    _fields_ = [("style", w.UINT), ("procedure", PROCEDURE), ("a", ctypes.c_int), ("b", ctypes.c_int), ("instance", w.HINSTANCE), ("icon", w.HANDLE), ("cursor", w.HANDLE),
                ("brush", w.HANDLE), ("menu", w.LPCWSTR), ("name", w.LPCWSTR)]


class CopyData(ctypes.Structure):
    _fields_ = [("kind", ctypes.c_size_t), ("size", w.DWORD), ("data", ctypes.c_void_p)]


class Taskbar(threading.Thread):
    """Answers Shell_NotifyIcon() on the desktop of the test."""

    def __init__(self):
        super().__init__(daemon=True)
        self.icons, self.window, self.ready = set(), None, threading.Event()
        self.start()
        self.ready.wait()

    def run(self):
        u.SetThreadDesktop(desktop)

        def procedure(h, message, a, b):
            if message == 0x4A:                 # WM_COPYDATA: signature, NIM_..., NOTIFYICONDATA
                data = ctypes.cast(b, ctypes.POINTER(CopyData)).contents
                signature, action = (ctypes.c_uint32 * 2).from_address(data.data)
                if data.kind != 1 or signature != 0x34753423:
                    return 0
                if action == 0:
                    if self.icons:
                        return 0
                    self.icons.add(1)
                elif action == 2:
                    self.icons.discard(1)
                return 1 if action == 2 or self.icons else 0
            return u.DefWindowProcW(h, message, a, b)

        self.procedure = PROCEDURE(procedure)
        c = WindowClass(0, self.procedure, 0, 0, None, None, None, None, None, "Shell_TrayWnd")
        u.RegisterClassW(ctypes.byref(c))
        self.window = u.CreateWindowExW(0, "Shell_TrayWnd", "", 0x80000000, 0, 0, 1, 1, None, None, None, None)
        self.ready.set()
        message = w.MSG()
        while u.GetMessageW(ctypes.byref(message), None, 0, 0) > 0:
            u.DispatchMessageW(ctypes.byref(message))


OPEN, ENABLED, EXIT, TOUCH, KEYS, MUSIC, COMMAND, DRAWN, TRAY_STATE, TRAY = 100, 101, 102, 110, 111, 112, 0x111, 0x8004, 0x8006, 0x8001
CLOSE, SYSCOMMAND, MINIMIZE = 0x10, 0x112, 0xF020
WANTED, ICON, AUTOSTART, ON = 1, 2, 4, 8
running = []
user_entry = run_key()
desktop = u.CreateDesktopW("EpiHapticsTest", None, None, 0, 0x10000000, None)
check(desktop and u.SetThreadDesktop(desktop), "separate desktop")
with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as data:
    settings = pathlib.Path(data) / "settings.json"
    for option in ("", "--software"):
        app = start(*[option] if option else [])
        h = window()
        check(h and u.IsWindowVisible(h), "window")
        time.sleep(1)
        drawn = ctypes.c_size_t()
        u.SendMessageTimeoutW(h, DRAWN, 0, 0, 2, 2000, ctypes.byref(drawn))
        check(drawn.value > 0, f"drew {drawn.value} pictures without an error")
        for item in (TOUCH, KEYS, MUSIC):       # music: opens the loopback of the default speaker
            u.PostMessageW(h, COMMAND, item, 0)
            time.sleep(1.2 if item == MUSIC else 0.2)
            check(alive(h), f"tray menu item {item}")
        second = start()
        check(ended(second) and window() == h, "a second start only shows the first window")
        u.ShowWindow(h, 6)
        time.sleep(0.5)
        check(alive(h), "minimized")
        u.PostMessageW(h, COMMAND, OPEN, 0)
        time.sleep(0.5)
        check(u.IsWindowVisible(h), "shown again")
        time.sleep(1.5)
        check(settings.exists() and json.loads(settings.read_text("utf-8"))["music"]["on"] == (option == ""), "settings saved while running")
        u.PostMessageW(h, COMMAND, ENABLED, 0)
        u.PostMessageW(h, COMMAND, EXIT, 0)
        check(ended(app), "ends with code 0")
        check(json.loads(settings.read_text("utf-8"))["enabled"] == (option != ""), "last change saved")
    settings.write_text("{ damaged", "utf-8")
    # Logon: the program is there before the taskbar.
    app = start("--tray")
    h = window()
    check(h and alive(h), "starts with a damaged settings file")
    time.sleep(1.5)
    check(not u.IsWindowVisible(h) and not u.IsIconic(h) and state(h) & ~ON == WANTED, "--tray without a taskbar: hidden, and waits for one")
    check(ended(start("--tray")) and not u.IsWindowVisible(h), "a second --tray changes nothing")
    taskbar = Taskbar()
    check(until(lambda: state(h) & ~ON == WANTED | ICON) and taskbar.icons, "the icon follows when the taskbar is there")
    taskbar.icons.clear()
    created = u.RegisterWindowMessageW("TaskbarCreated")
    u.PostMessageW(h, created, 0, 0)
    check(until(lambda: bool(taskbar.icons)), "a new taskbar gets the icon again")
    u.PostMessageW(h, created, 0, 0)
    time.sleep(0.3)
    check(state(h) & ~ON == WANTED | ICON, "an icon that exists already is no failure")

    # Back from the hidden state, in all ways.
    def hidden():
        return until(lambda: not u.IsWindowVisible(h) and state(h) & ~ON == WANTED | ICON and bool(taskbar.icons))

    def shown():
        return until(lambda: u.IsWindowVisible(h) and not u.IsIconic(h) and state(h) & ~ON == 0 and not taskbar.icons)

    check(ended(start()) and shown(), "a second start brings the hidden window back")
    for name, event in (("select", 0x400), ("key", 0x401), ("tap", 0x202), ("double tap", 0x203)):
        u.PostMessageW(h, CLOSE, 0, 0)
        check(hidden() and k.WaitForSingleObject(app.process, 0) != 0, "X hides the window, the program goes on")
        u.PostMessageW(h, TRAY, 0x00100010, 1 << 16 | event)
        check(shown(), f"icon: {name} shows it")
    u.PostMessageW(h, SYSCOMMAND, MINIMIZE, 0)
    check(hidden() and not u.IsIconic(h), "the minimize button hides it without minimizing")
    check(ended(start()) and shown(), "and back")
    u.ShowWindow(h, 6)                          # minimized by the shell, for example Win+D
    check(hidden() and u.IsIconic(h), "minimized from outside: hidden a moment later")
    check(ended(start()) and shown(), "and back, not minimized")
    u.ShowWindow(h, 3)
    u.PostMessageW(h, SYSCOMMAND, MINIMIZE, 0)
    check(hidden(), "a maximized window hides")
    check(ended(start()) and shown() and u.IsZoomed(h), "and comes back maximized")
    u.PostMessageW(h, CLOSE, 0, 0)
    hidden()
    for event in (0x205, 0x7B):                 # both messages of one right click
        u.PostMessageW(h, TRAY, 0, 1 << 16 | event)
    time.sleep(0.5)
    check(alive(h), "tray menu")
    u.PostMessageW(h, 0x1F, 0, 0)               # WM_CANCELMODE closes it
    time.sleep(0.3)
    check(alive(h) and not u.IsWindowVisible(h), "tray menu closed")
    check(state(h) & ON, "background haptics are on")
    u.PostMessageW(h, COMMAND, ENABLED, 0)
    check(until(lambda: not state(h) & ON) and not u.IsWindowVisible(h), "paused from the tray menu, without a window")
    u.PostMessageW(h, COMMAND, ENABLED, 0)
    check(until(lambda: state(h) & ON), "and on again")
    before = settings.read_text("utf-8")
    u.PostMessageW(h, COMMAND, EXIT, 0)
    check(ended(app) and not taskbar.icons, "Exit ends the program and removes the icon")
    check(json.loads(before)["format"] == "EpiHapticsStudio", "settings were saved when it was hidden")

    # A start right after Exit takes over from the one that is still ending.
    app = start()
    h = window()
    check(until(lambda: u.IsWindowVisible(h)), "started again")
    time.sleep(1)
    u.PostMessageW(h, COMMAND, EXIT, 0)
    while u.FindWindowW("EpiHapticsStudioWindow", None):
        pass                                    # now the window is gone, and the threads are still ending
    after = start()
    check(ended(app) and until(lambda: (lambda x: x and u.IsWindowVisible(x))(u.FindWindowW("EpiHapticsStudioWindow", None))), "a start during the exit still gives a window")
    h = window()
    u.PostMessageW(h, COMMAND, EXIT, 0)
    check(ended(after), "ends")

    # Without the background option X is the end, and minimize is minimize.
    options = json.loads(settings.read_text("utf-8"))
    options["app"]["tray"] = False
    settings.write_text(json.dumps(options), "utf-8")
    app = start()
    h = window()
    check(until(lambda: u.IsWindowVisible(h)), "background option off")
    u.PostMessageW(h, SYSCOMMAND, MINIMIZE, 0)
    check(until(lambda: u.IsIconic(h)) and u.IsWindowVisible(h) and state(h) & ~ON == 0, "minimize only minimizes")
    check(ended(start()) and shown(), "a second start restores it")
    u.PostMessageW(h, CLOSE, 0, 0)
    check(ended(app), "X ends the program")

    # Autostart, in the private registry file of --data.
    check(ended(start("--autostart", "on")), "--autostart on")
    app = start("--tray")
    h = window()
    check(until(lambda: state(h) & AUTOSTART), "the program sees it")
    check(ended(start("--autostart", "off")) and until(lambda: not state(h) & AUTOSTART), "--autostart off, also while the program runs")
    check(not u.IsWindowVisible(h), "and no window comes up for it")
    u.PostMessageW(h, COMMAND, EXIT, 0)
    check(ended(app), "ends")
    for wrong in (["--autostart"], ["--autostart", "maybe"]):
        check(ended(start(*wrong), expected=2), "wrong usage: " + " ".join(wrong))
check(run_key() == user_entry, "the Run key of the user is unchanged")
print("studio_app_test passed")
