import csv
import os
import ctypes as ct
from ctypes import wintypes as wt
from collections import defaultdict, deque
from pathlib import Path
import subprocess
import threading
import time
import tkinter as tk
import uuid

ROOT = Path(__file__).resolve().parent
SETTINGS = Path(os.environ["LOCALAPPDATA"]) / "NekoFPS" / "corner.txt"


class MonitorInfo(ct.Structure):
    _fields_ = [("size", wt.DWORD), ("bounds", wt.RECT), ("work", wt.RECT), ("flags", wt.DWORD)]


REACTIONS = (
    (30, "(=-ω-=) zz", "#91a0b8"),
    (59, "(=•ω•=)", "#f0bf79"),
    (143, "(=^･ω･^=)", "#b5e0b7"),
    (239, "(=✧ω✧=)", "#8cddeb"),
    (319, "(=⚡ω⚡=)", "#c6aaff"),
    (float("inf"), "☆(=★ω★=)☆", "#ff9fc8"),
)


def reaction(fps):
    return next((face, color) for ceiling, face, color in REACTIONS if fps <= ceiling)


class Counter:
    def __init__(self):
        self.user = ct.windll.user32
        self.user.GetForegroundWindow.restype = wt.HWND
        self.user.GetWindowThreadProcessId.argtypes = (wt.HWND, ct.POINTER(wt.DWORD))
        self.user.GetParent.argtypes = (wt.HWND,)
        self.user.GetParent.restype = wt.HWND
        self.user.MonitorFromWindow.argtypes = (wt.HWND, wt.DWORD)
        self.user.MonitorFromWindow.restype = wt.HANDLE
        self.user.GetMonitorInfoW.argtypes = (wt.HANDLE, ct.POINTER(MonitorInfo))
        self.user.SetWindowPos.argtypes = (wt.HWND, wt.HWND, ct.c_int, ct.c_int,
                                          ct.c_int, ct.c_int, wt.UINT)
        try:
            self.corner = int(SETTINGS.read_text()) % 4
        except (OSError, ValueError):
            self.corner = 0
        self.current_reaction = None
        self.pending_reaction = None
        self.pending_since = 0
        self.foreground = None
        self.visible = True
        self.samples = defaultdict(lambda: deque(maxlen=3000))
        self.lock = threading.Lock()
        self.failure = ""
        self.hidden = False
        self.hotkeys = {}
        self.window = tk.Tk()
        self.window.overrideredirect(True)
        self.window.attributes("-topmost", True, "-alpha", 0.9)
        self.label = tk.Label(self.window, bg="#17171c", fg="#91a0b8",
                              font=("Consolas", 15, "bold"), padx=12, pady=6)
        self.label.pack()
        self.window.update_idletasks()
        hwnd = self.user.GetParent(self.window.winfo_id()) or self.window.winfo_id()
        self.user.GetWindowLongW.argtypes = (wt.HWND, ct.c_int)
        self.user.SetWindowLongW.argtypes = (wt.HWND, ct.c_int, ct.c_long)
        self.hwnd = hwnd
        style = self.user.GetWindowLongW(hwnd, -20)
        self.user.SetWindowLongW(hwnd, -20, style | 0x20 | 0x80 | 0x08000000)

        self.session = "NekoFPS-" + uuid.uuid4().hex
        self.command = [str(ROOT / "PresentMon.exe"), "--session_name", self.session]
        self.capture = subprocess.Popen(
            self.command + ["--output_stdout", "--v1_metrics", "--no_console_stats",
                            "--no_track_input"],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
            encoding="utf-8", errors="replace", creationflags=subprocess.CREATE_NO_WINDOW,
        )
        threading.Thread(target=self.read_frames, daemon=True).start()
        self.window.protocol("WM_DELETE_WINDOW", self.close)

    def read_frames(self):
        header = None
        for line in self.capture.stdout:
            if line.startswith("Application,"):
                header = next(csv.reader([line]))
                continue
            if header is None:
                if line.strip():
                    self.failure = line.strip()
                continue
            row = dict(zip(header, next(csv.reader([line]))))
            try:
                pid = int(row["ProcessID"])
                chain = row["SwapChainAddress"]
                timestamp = float(row["TimeInSeconds"])
            except (KeyError, ValueError):
                continue
            with self.lock:
                self.samples[pid, chain].append((timestamp, time.monotonic()))

    def rate(self, pid):
        now = time.monotonic()
        with self.lock:
            for key in list(self.samples):
                if now - self.samples[key][-1][1] > 3:
                    del self.samples[key]
            rates = []
            for (owner, _), frames in self.samples.items():
                if owner != pid or now - frames[-1][1] > 1.5:
                    continue
                end = frames[-1][0]
                recent = [stamp for stamp, _ in frames if end - stamp <= 1]
                if len(recent) >= 2 and end > recent[0]:
                    rates.append((len(recent) - 1) / (end - recent[0]))
        return round(max(rates)) if rates else None

    def pressed(self, key):
        down = bool(self.user.GetAsyncKeyState(key) & 0x8000)
        fresh = down and not self.hotkeys.get(key, False)
        self.hotkeys[key] = down
        return fresh

    def stable_reaction(self, fps, now):
        candidate = reaction(fps)
        if self.current_reaction is None:
            self.current_reaction = candidate
        if candidate != self.pending_reaction:
            self.pending_reaction = candidate
            self.pending_since = now
        if now - self.pending_since >= 1:
            self.current_reaction = candidate
        return self.current_reaction

    def position(self, foreground):
        monitor = self.user.MonitorFromWindow(foreground, 2)
        info = MonitorInfo(size=ct.sizeof(MonitorInfo))
        if not self.user.GetMonitorInfoW(monitor, ct.byref(info)):
            return
        bounds = info.bounds
        width = self.label.winfo_reqwidth()
        height = self.label.winfo_reqheight()
        x = bounds.right - width - 16 if self.corner in (0, 1) else bounds.left + 16
        y = bounds.bottom - height - 16 if self.corner in (1, 2) else bounds.top + 16
        self.user.SetWindowPos(self.hwnd, None, x, y, width, height, 0x14)

    def update(self):
        control = self.user.GetAsyncKeyState(0x11) & 0x8000
        alt = self.user.GetAsyncKeyState(0x12) & 0x8000
        move = self.pressed(0x76)
        toggle = self.pressed(0x77)
        quit_key = self.pressed(0x78)
        if control and alt and quit_key:
            self.close()
            return
        if control and alt and toggle:
            self.hidden = not self.hidden
        if control and alt and move:
            self.corner = (self.corner + 1) % 4
            SETTINGS.parent.mkdir(parents=True, exist_ok=True)
            SETTINGS.write_text(str(self.corner))

        foreground = self.user.GetForegroundWindow()
        pid = wt.DWORD()
        self.user.GetWindowThreadProcessId(foreground, ct.byref(pid))
        if foreground != self.foreground:
            self.foreground = foreground
            self.current_reaction = None

        window_class = ct.create_unicode_buffer(256)
        self.user.GetClassNameW.argtypes = (wt.HWND, wt.LPWSTR, ct.c_int)
        self.user.GetClassNameW(foreground, window_class, len(window_class))
        desktop = window_class.value in {"Progman", "WorkerW", "Shell_TrayWnd", "Shell_SecondaryTrayWnd"}
        fps = None if desktop else self.rate(pid.value)
        failed = self.capture.poll() is not None
        show = not self.hidden and (failed or fps is not None)
        if show != self.visible:
            self.visible = show
            if show:
                self.window.deiconify()
            else:
                self.window.withdraw()

        if show:
            if failed:
                text, color = "(=;?;=) Capture unavailable", "#ff9fc8"
            else:
                face, color = self.stable_reaction(fps, time.monotonic())
                text = f"{face}  {fps} FPS"
            self.label.configure(text=text, fg=color)
            self.window.update_idletasks()
            self.position(foreground)
        self.window.after(70, self.update)

    def close(self):
        self.window.destroy()
        try:
            subprocess.run(self.command + ["--terminate_existing_session"],
                           capture_output=True, timeout=3,
                           creationflags=subprocess.CREATE_NO_WINDOW)
        finally:
            if self.capture.poll() is None:
                self.capture.terminate()
                self.capture.wait()


if __name__ == "__main__":
    counter = Counter()
    counter.update()
    counter.window.mainloop()
