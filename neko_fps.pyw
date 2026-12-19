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
import uuid
import winreg

from PIL import Image, ImageDraw
from pystray import Icon, Menu, MenuItem

from hud import Overlay
from overlay import COLORS, PERSONALITIES, FrameRates, Neko, reaction
import updates


ROOT = Path(__file__).resolve().parent
SETTINGS = Path(os.environ["LOCALAPPDATA"]) / "NekoFPS" / "settings.json"
RUN_KEY = r"Software\Microsoft\Windows\CurrentVersion\Run"
OPTIONS = {"corner": (0, 1, 2, 3), "size": (12, 15, 19, 24),
           "opacity": (60, 75, 90, 100), "games": (True, False),
           "personality": tuple(PERSONALITIES), "color": tuple(COLORS), "updates": (True, False)}
DEFAULTS = {"corner": 0, "size": 15, "opacity": 90, "games": True,
            "personality": "Classic", "color": "Adaptive", "updates": True}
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
user.GetWindowRect.argtypes = (wt.HWND, ct.POINTER(wt.RECT))
user.MonitorFromWindow.argtypes = (wt.HWND, wt.DWORD)
user.MonitorFromWindow.restype = wt.HANDLE
user.GetMonitorInfoW.argtypes = (wt.HANDLE, ct.POINTER(MonitorInfo))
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
        self.neko = self.new_neko()
        self.checking = False
        self.installed = None
        self.next_check = time.monotonic() + 5
        self.rates = FrameRates()
        self.foreground = None
        self.hidden = False
        self.hotkeys = {}
        self.actions = queue.SimpleQueue()
        self.window = Overlay()
        self.tray = Icon("NekoFPS", tray_image(), f"Neko FPS {updates.VERSION}", self.menu())
        self.command = [str(ROOT / "PresentMon.exe"), "--session_name", "NekoFPS-" + uuid.uuid4().hex]
        self.capture = subprocess.Popen(
            self.command + ["--output_stdout", "--v1_metrics", "--no_console_stats",
                            "--no_track_input", "--no_track_gpu", "--no_track_display"],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
            encoding="utf-8", errors="replace", creationflags=subprocess.CREATE_NO_WINDOW)
        self.reader = threading.Thread(target=self.rates.read, args=(self.capture.stdout,), daemon=True)
        self.reader.start()
        self.capture_failed = False
        self.ready_from = time.monotonic() + 0.6
        self.tray.run_detached()

    def new_neko(self):
        return Neko(self.settings["personality"], self.settings["color"])

    def check_release(self, manual=False):
        if self.checking or self.installed or not getattr(sys, "frozen", False):
            return
        self.checking = True
        self.next_check = time.monotonic() + 86400

        def download():
            try:
                release = updates.check_for_update()
            except Exception:
                # A network or signature failure must never stop frame capture.
                self.actions.put(("check_failed", manual))
            else:
                self.actions.put(("checked", (manual, release)))

        threading.Thread(target=download, daemon=True).start()

    def finish_check(self, manual, release):
        self.checking = False
        if not manual and not self.settings["updates"]:
            return
        if not release:
            if manual:
                self.tray.notify("You're up to date.")
            return
        version, executable = release
        try:
            updates.install(Path(sys.executable), executable)
        except OSError:
            self.tray.notify("Could not replace the app. Download the ZIP at abdulla.one/neko.")
            return
        self.installed = version
        self.tray.notify(f"Version {version} is installed. Reopen Neko FPS to use it.")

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
            MenuItem("Test overlay", action("preview")),
            MenuItem("Personality", choices("personality", PERSONALITIES)),
            MenuItem("Colour", choices("color", COLORS)),
            MenuItem("Games only", action("games"), checked=lambda item: self.settings["games"]),
            MenuItem("Corner    Ctrl+Alt+F7", choices("corner", ["Top right", "Bottom right",
                                                                 "Bottom left", "Top left"])),
            MenuItem("Size", choices("size", ["Small", "Medium", "Large", "Extra large"])),
            MenuItem("Opacity", choices("opacity", ["60%", "75%", "90%", "100%"])),
            MenuItem("Start with Windows", action("startup"), checked=lambda item: startup_enabled()),
            MenuItem("Automatic updates", action("updates"), checked=lambda item: self.settings["updates"],
                     visible=bool(getattr(sys, "frozen", False))),
            MenuItem(lambda item: self.update_label(), action("check"),
                     enabled=lambda item: not self.checking and not self.installed,
                     visible=bool(getattr(sys, "frozen", False))),
            Menu.SEPARATOR,
            MenuItem("Quit    Ctrl+Alt+F9", action("quit")))

    def update_label(self):
        if self.installed:
            return f"Reopen for v{self.installed}"
        if self.checking:
            return "Checking for updates..."
        return f"Check for updates (v{updates.VERSION})"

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
                elif name == "preview":
                    self.hidden = False
                    self.ready_from = time.monotonic()
                elif name == "startup":
                    toggle_startup()
                elif name == "check":
                    self.check_release(manual=True)
                elif name == "checked":
                    self.finish_check(*value)
                elif name == "check_failed":
                    self.checking = False
                    if value:
                        self.tray.notify("Could not download or verify the release. Try again later.")
                else:
                    if name in ("games", "updates"):
                        value = not self.settings[name]
                    if name == "corner" and value is None:
                        value = (self.settings["corner"] + 1) % 4
                    self.settings[name] = value
                    if name in ("personality", "color"):
                        self.neko = self.new_neko()
                        self.ready_from = time.monotonic()
                    if name == "updates" and value:
                        self.next_check = 0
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
            return False
        if self.capture.poll() is not None:
            self.capture_failed = True
            self.reader.join(timeout=1)
            return False
        hwnd = user.GetForegroundWindow()
        pid = wt.DWORD()
        user.GetWindowThreadProcessId(hwnd, ct.byref(pid))
        if self.foreground != (hwnd, pid.value):
            self.foreground = (hwnd, pid.value)
            self.neko = self.new_neko()
            self.path = process_path(pid.value)
            name = ct.create_unicode_buffer(256)
            user.GetClassNameW(hwnd, name, len(name))
            self.desktop = name.value in DESKTOP
        monitor = user.MonitorFromWindow(hwnd, 2)
        info = MonitorInfo(size=ct.sizeof(MonitorInfo))
        on_screen = not self.hidden and user.GetMonitorInfoW(monitor, ct.byref(info))
        eligible = (hwnd and on_screen and not self.desktop
                    and (not self.settings["games"] or game_window(hwnd, self.path, info.bounds)))
        self.rates.select(pid.value if eligible else None)
        fps = self.rates.rate()
        now = time.monotonic()
        if (getattr(sys, "frozen", False) and self.settings["updates"]
                and now >= self.next_check and not self.installed):
            self.check_release()
            self.tray.update_menu()
        if fps is not None:
            face, color = self.neko.expression(fps, now)
            self.window.draw(info.bounds, self.settings, face, color, fps)
        elif on_screen and 0 <= now - self.ready_from < 3:
            face, color = reaction(60, self.settings["personality"], self.settings["color"])
            self.window.draw(info.bounds, self.settings, face, color, None)
        else:
            self.window.hide()
        return True

    def run(self):
        message = wt.MSG()
        try:
            while self.update():
                while user.PeekMessageW(ct.byref(message), None, 0, 0, 1):
                    user.TranslateMessage(ct.byref(message))
                    user.DispatchMessageW(ct.byref(message))
                time.sleep(0.08)
        finally:
            self.close()

    def close(self):
        self.tray.stop()
        self.window.close()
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
    user.SetProcessDPIAware()
    app = Counter()
    app.run()
    kernel.CloseHandle(mutex)
    if app.capture_failed:
        if "access denied" in app.rates.error.lower() and not ct.windll.shell32.IsUserAnAdmin():
            elevate()
        else:
            user.MessageBoxW(None, app.rates.error or "Frame capture stopped.", "Neko FPS", 0x10)
