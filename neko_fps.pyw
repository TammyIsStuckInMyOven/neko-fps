import ctypes as ct
from ctypes import wintypes as wt
import json
import os
from pathlib import Path
import queue
import subprocess
import sys
import threading
import time
import tkinter as tk
import uuid
import winreg

from PIL import Image, ImageDraw
from pystray import Icon, Menu, MenuItem

from overlay import FrameRates, Neko


ROOT = Path(__file__).resolve().parent
SETTINGS = Path(os.environ["LOCALAPPDATA"]) / "NekoFPS" / "settings.json"
RUN_KEY = r"Software\Microsoft\Windows\CurrentVersion\Run"
TRANSPARENT = "#010203"
OPTIONS = {"corner": (0, 1, 2, 3), "size": (12, 15, 19, 24),
           "opacity": (60, 75, 90, 100), "games": (True, False)}
DEFAULTS = {"corner": 0, "size": 15, "opacity": 90, "games": True}
DESKTOP = {"Progman", "WorkerW", "Shell_TrayWnd", "Shell_SecondaryTrayWnd"}
IGNORED = {"chrome", "msedge", "firefox", "brave", "opera", "vivaldi", "discord",
           "discordptb", "discordcanary", "steam", "steamwebhelper", "explorer",
           "obs64", "spotify", "code", "t3 code", "msedgewebview2", "epicgameslauncher"}


class MonitorInfo(ct.Structure):
    _fields_ = [("size", wt.DWORD), ("bounds", wt.RECT), ("work", wt.RECT), ("flags", wt.DWORD)]


user = ct.windll.user32
kernel = ct.windll.kernel32
user.GetForegroundWindow.restype = wt.HWND
user.GetWindowThreadProcessId.argtypes = (wt.HWND, ct.POINTER(wt.DWORD))
user.GetClassNameW.argtypes = (wt.HWND, wt.LPWSTR, ct.c_int)
user.GetParent.argtypes = (wt.HWND,)
user.GetParent.restype = wt.HWND
user.GetWindowRect.argtypes = (wt.HWND, ct.POINTER(wt.RECT))
user.MonitorFromWindow.argtypes = (wt.HWND, wt.DWORD)
user.MonitorFromWindow.restype = wt.HANDLE
user.GetMonitorInfoW.argtypes = (wt.HANDLE, ct.POINTER(MonitorInfo))
user.SetWindowPos.argtypes = (wt.HWND, wt.HWND, ct.c_int, ct.c_int, ct.c_int, ct.c_int, wt.UINT)
user.GetWindowLongW.argtypes = (wt.HWND, ct.c_int)
user.SetWindowLongW.argtypes = (wt.HWND, ct.c_int, ct.c_long)
kernel.OpenProcess.restype = wt.HANDLE
kernel.QueryFullProcessImageNameW.argtypes = (wt.HANDLE, wt.DWORD, wt.LPWSTR, ct.POINTER(wt.DWORD))
kernel.CloseHandle.argtypes = (wt.HANDLE,)
kernel.CreateMutexW.restype = wt.HANDLE


def load_settings():
    settings = DEFAULTS.copy()
    try:
        saved = json.loads(SETTINGS.read_text())
        if isinstance(saved, dict):
            for key, choices in OPTIONS.items():
                if saved.get(key) in choices:
                    settings[key] = saved[key]
    except (OSError, ValueError):
        try:
            settings["corner"] = int(SETTINGS.with_name("corner.txt").read_text()) % 4
        except (OSError, ValueError):
            pass
    return settings


def launch_command():
    if getattr(sys, "frozen", False):
        return [sys.executable]
    return [sys.executable, str(Path(__file__).resolve())]


def startup_enabled():
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_KEY) as key:
            return bool(winreg.QueryValueEx(key, "NekoFPS")[0])
    except FileNotFoundError:
        return False


def toggle_startup():
    with winreg.CreateKey(winreg.HKEY_CURRENT_USER, RUN_KEY) as key:
        if startup_enabled():
            winreg.DeleteValue(key, "NekoFPS")
        else:
            winreg.SetValueEx(key, "NekoFPS", 0, winreg.REG_SZ,
                              subprocess.list2cmdline(launch_command()))


def process_path(pid):
    handle = kernel.OpenProcess(0x1000, False, pid)
    if not handle:
        return Path()
    try:
        size = wt.DWORD(32768)
        path = ct.create_unicode_buffer(size.value)
        if kernel.QueryFullProcessImageNameW(handle, 0, path, ct.byref(size)):
            return Path(path.value.lower())
        return Path()
    finally:
        kernel.CloseHandle(handle)


def game_window(hwnd, path, bounds):
    if path.stem in IGNORED:
        return False
    if {"steamapps", "games", "gog games", "epic games", "xboxgames", "myvideogames"} & set(path.parts):
        return True
    rect = wt.RECT()
    return (user.GetWindowRect(hwnd, ct.byref(rect)) and
            rect.left <= bounds.left and rect.top <= bounds.top and
            rect.right >= bounds.right and rect.bottom >= bounds.bottom)


def tray_image():
    image = Image.new("RGBA", (64, 64))
    draw = ImageDraw.Draw(image)
    draw.polygon([(6, 33), (6, 5), (25, 19), (39, 19), (58, 5), (58, 33)], fill="#abebce")
    draw.rounded_rectangle((6, 18, 58, 57), radius=17, fill="#abebce")
    for x in (21, 43):
        draw.ellipse((x - 3, 29, x + 3, 37), fill="#18181b")
    draw.line([(26, 41), (29, 44), (32, 41), (35, 44), (38, 41)], fill="#18181b", width=3)
    return image


class Counter:
    def __init__(self):
        self.settings = load_settings()
        self.neko = Neko()
        self.rates = FrameRates()
        self.foreground = None
        self.hidden = False
        self.hotkeys = {}
        self.actions = queue.SimpleQueue()
        self.window = tk.Tk()
        self.window.withdraw()
        self.window.overrideredirect(True)
        self.window.attributes("-topmost", True, "-transparentcolor", TRANSPARENT)
        self.canvas = tk.Canvas(self.window, bg=TRANSPARENT, highlightthickness=0)
        self.canvas.pack()
        self.resize()
        self.window.update_idletasks()
        self.hwnd = user.GetParent(self.window.winfo_id()) or self.window.winfo_id()
        # Transparent to mouse clicks, hidden from Alt+Tab, never activate on show.
        style = user.GetWindowLongW(self.hwnd, -20)
        user.SetWindowLongW(self.hwnd, -20, style | 0x20 | 0x80 | 0x08000000)
        self.window.protocol("WM_DELETE_WINDOW", self.close)
        self.tray = Icon("NekoFPS", tray_image(), "Neko FPS", self.menu())
        self.command = [str(ROOT / "PresentMon.exe"), "--session_name", "NekoFPS-" + uuid.uuid4().hex]
        self.capture = subprocess.Popen(
            self.command + ["--output_stdout", "--v1_metrics", "--no_console_stats",
                            "--no_track_input", "--no_track_gpu", "--no_track_display"],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
            encoding="utf-8", errors="replace", creationflags=subprocess.CREATE_NO_WINDOW)
        self.reader = threading.Thread(target=self.rates.read, args=(self.capture.stdout,), daemon=True)
        self.reader.start()
        self.tray.run_detached()

    def menu(self):
        def action(name, value=None):
            def send(icon, item):
                self.actions.put((name, value))
            return send

        def choices(key, labels):
            def option(value, label):
                return MenuItem(label, action(key, value), radio=True,
                                checked=lambda item: self.settings[key] == value)
            return Menu(*(option(value, label) for value, label in zip(OPTIONS[key], labels)))

        return Menu(
            MenuItem("Show overlay    Ctrl+Alt+F8", action("toggle"),
                     checked=lambda item: not self.hidden, default=True),
            MenuItem("Games only", action("games"), checked=lambda item: self.settings["games"]),
            MenuItem("Corner    Ctrl+Alt+F7", choices("corner", ["Top right", "Bottom right",
                                                                 "Bottom left", "Top left"])),
            MenuItem("Size", choices("size", ["Small", "Medium", "Large", "Extra large"])),
            MenuItem("Opacity", choices("opacity", ["60%", "75%", "90%", "100%"])),
            MenuItem("Start with Windows", action("startup"), checked=lambda item: startup_enabled()),
            Menu.SEPARATOR,
            MenuItem("Quit    Ctrl+Alt+F9", action("quit")))

    def resize(self):
        size = self.settings["size"]
        self.width, self.height = size * 15, size * 2 + 8
        self.window.attributes("-alpha", self.settings["opacity"] / 100)
        self.canvas.configure(width=self.width, height=self.height)
        self.canvas.delete("all")
        self.text_items = []
        for x, anchor in [(size * 4, "center"), (self.width - 5, "e")]:
            pair = []
            for offset in (2, 0):
                pair.append(self.canvas.create_text(
                    x + offset, self.height // 2 + offset, anchor=anchor,
                    font=("Consolas", -round(size * 1.33), "bold"), fill="#101014"))
            self.text_items.append(pair)

    def draw(self, bounds, fps):
        face, color = self.neko.expression(fps, time.monotonic())
        for (shadow, main), text in zip(self.text_items, (face, f"{fps:4} FPS")):
            self.canvas.itemconfigure(shadow, text=text)
            self.canvas.itemconfigure(main, text=text, fill=color)
        corner = self.settings["corner"]
        x = bounds.right - self.width - 16 if corner in (0, 1) else bounds.left + 16
        y = bounds.bottom - self.height - 16 if corner in (1, 2) else bounds.top + 16
        if self.window.state() == "withdrawn":
            self.window.deiconify()
        user.SetWindowPos(self.hwnd, None, x, y, self.width, self.height, 0x14)

    def handle_actions(self):
        modifiers = user.GetAsyncKeyState(0x11) & user.GetAsyncKeyState(0x12) & 0x8000
        for key, name in ((0x76, "corner"), (0x77, "toggle"), (0x78, "quit")):
            down = bool(user.GetAsyncKeyState(key) & 0x8000)
            if modifiers and down and not self.hotkeys.get(key):
                self.actions.put((name, None))
            self.hotkeys[key] = down
        while not self.actions.empty():
            name, value = self.actions.get()
            if name == "quit":
                return False
            try:
                if name == "toggle":
                    self.hidden = not self.hidden
                elif name == "startup":
                    toggle_startup()
                else:
                    if name == "games":
                        value = not self.settings["games"]
                    if name == "corner" and value is None:
                        value = (self.settings["corner"] + 1) % 4
                    self.settings[name] = value
                    self.resize()
                    SETTINGS.parent.mkdir(parents=True, exist_ok=True)
                    temp = SETTINGS.with_suffix(".tmp")
                    temp.write_text(json.dumps(self.settings))
                    temp.replace(SETTINGS)
            except OSError as error:
                self.tray.notify(str(error), "Could not save preference")
            self.tray.update_menu()
        return True

    def update(self):
        if not self.handle_actions():
            self.close()
            return
        if self.capture.poll() is not None:
            self.reader.join(timeout=1)
            self.close()
            if "access denied" in self.rates.error.lower() and not ct.windll.shell32.IsUserAnAdmin():
                kernel.CloseHandle(mutex)
                elevate()
            else:
                user.MessageBoxW(None, self.rates.error or "Frame capture stopped.", "Neko FPS", 0x10)
            return
        hwnd = user.GetForegroundWindow()
        pid = wt.DWORD()
        user.GetWindowThreadProcessId(hwnd, ct.byref(pid))
        if self.foreground != (hwnd, pid.value):
            self.foreground = (hwnd, pid.value)
            self.neko = Neko()
            self.path = process_path(pid.value)
            name = ct.create_unicode_buffer(256)
            user.GetClassNameW(hwnd, name, len(name))
            self.desktop = name.value in DESKTOP
        monitor = user.MonitorFromWindow(hwnd, 2)
        info = MonitorInfo(size=ct.sizeof(MonitorInfo))
        eligible = (hwnd and not self.hidden and not self.desktop
                    and user.GetMonitorInfoW(monitor, ct.byref(info))
                    and (not self.settings["games"] or game_window(hwnd, self.path, info.bounds)))
        self.rates.select(pid.value if eligible else None)
        fps = self.rates.rate()
        if fps is None:
            if self.window.state() != "withdrawn":
                self.window.withdraw()
        else:
            self.draw(info.bounds, fps)
        self.window.after(80, self.update)

    def close(self):
        self.tray.stop()
        self.window.destroy()
        if self.capture.poll() is None:
            try:
                subprocess.run(self.command + ["--terminate_existing_session"],
                               capture_output=True, timeout=3, creationflags=subprocess.CREATE_NO_WINDOW)
            except subprocess.TimeoutExpired:
                pass
            finally:
                if self.capture.poll() is None:
                    self.capture.terminate()
                    self.capture.wait()


def elevate():
    command = launch_command()
    os.environ["PYINSTALLER_RESET_ENVIRONMENT"] = "1"
    ct.windll.shell32.ShellExecuteW.restype = ct.c_void_p
    result = ct.windll.shell32.ShellExecuteW(None, "runas", command[0],
                                             subprocess.list2cmdline(command[1:]), None, 1)
    if not result or result <= 32:
        user.MessageBoxW(None, "Windows needs permission to measure FPS. Reopen Neko FPS to retry.",
                         "Neko FPS", 0x30)


if __name__ == "__main__":
    mutex = kernel.CreateMutexW(None, False, "Local\\NekoFPS.Overlay")
    if not mutex or kernel.GetLastError() == 183:
        sys.exit()
    app = Counter()
    app.window.after(100, app.update)
    app.window.mainloop()
