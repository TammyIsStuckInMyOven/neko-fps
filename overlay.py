from bisect import bisect_left
import json
from pathlib import Path
from collections import deque
import csv
import threading
import time


STYLES = json.loads(Path(__file__).with_name("styles.json").read_text(encoding="utf-8-sig"))
PERSONALITIES = STYLES["personalities"]
COLORS = STYLES["colors"]


def reaction(fps, personality="Classic", color="Adaptive"):
    band = bisect_left(STYLES["cutoffs"], fps)
    return PERSONALITIES[personality][band], COLORS[color] or STYLES["adaptive"][band]


def blend(start, target, fraction):
    rgb = []
    for offset in (1, 3, 5):
        a = int(start[offset:offset + 2], 16)
        b = int(target[offset:offset + 2], 16)
        rgb.append(round(a + (b - a) * fraction))
    return "#" + bytes(rgb).hex()


class Neko:
    def __init__(self, personality="Classic", color="Adaptive"):
        self.personality = personality
        self.tint = color
        self.current = self.candidate = None
        self.since = self.transition = self.shocked_until = 0
        self.color = self.previous_color = "#ffffff"
        self.history = deque()

    def expression(self, fps, now):
        candidate = reaction(fps, self.personality, self.tint)
        if self.current is None:
            self.current = self.candidate = candidate
            self.color = self.previous_color = candidate[1]
            self.since = now
        if candidate != self.candidate:
            self.candidate = candidate
            self.since = now
        if self.current != candidate and now - self.since >= 1:
            self.current = candidate
            self.previous_color = self.color
            self.transition = now

        # Compare against the recent peak, then give the cat time to recover.
        while self.history and self.history[0][0] < now - 0.85:
            self.history.popleft()
        peak = max((rate for _, rate in self.history), default=fps)
        if now >= self.shocked_until and peak >= 45 and fps < peak * 0.55:
            self.shocked_until = now + 0.75
            self.history.clear()
        self.history.append((now, fps))

        face, target = self.current
        self.color = blend(self.previous_color, target, min(1, (now - self.transition) / 0.4))
        if now < self.shocked_until:
            return "(=ﾟДﾟ=)", COLORS[self.tint] or "#ffabb9"
        if self.current[0] == PERSONALITIES[self.personality][-1] and now % 1.6 < 0.32:
            return PERSONALITIES[self.personality][-2], COLORS[self.tint] or "#fff1a3"
        blink = {"Classic": 0.16, "Sleepy": 0.65, "Chaos": 0.10}
        if now % 5 < blink[self.personality]:
            face = "(=-ω-=)"
        return face, self.color


class FrameRates:
    """Keep one second of presentation times only for the selected process."""

    def __init__(self):
        self.pid = None
        self.chains = {}
        self.lock = threading.Lock()
        self.error = ""

    def select(self, pid):
        with self.lock:
            if self.pid != pid:
                self.pid = pid
                self.chains.clear()

    def read(self, stream):
        columns = None
        for row in csv.reader(stream):
            if not row:
                continue
            if row[0] == "Application":
                columns = {key: row.index(key) for key in
                           ("ProcessID", "SwapChainAddress", "TimeInSeconds")}
                continue
            if row[0].lower().startswith("error:"):
                self.error = row[0]
            if columns is None or self.pid is None:
                continue
            try:
                pid = int(row[columns["ProcessID"]])
                if pid != self.pid:
                    continue
                chain = row[columns["SwapChainAddress"]]
                stamp = float(row[columns["TimeInSeconds"]])
            except (IndexError, ValueError):
                continue
            with self.lock:
                if pid != self.pid:
                    continue
                frames = self.chains.setdefault(chain, deque(maxlen=4096))
                if frames and stamp <= frames[-1][0]:
                    continue
                frames.append((stamp, time.monotonic()))
                while frames[0][0] < stamp - 1:
                    frames.popleft()

    def rate(self):
        now = time.monotonic()
        with self.lock:
            stale = [key for key, frames in self.chains.items() if now - frames[-1][1] > 1.5]
            for key in stale:
                del self.chains[key]
            rates = [(len(frames) - 1) / (frames[-1][0] - frames[0][0])
                     for frames in self.chains.values() if len(frames) >= 2]
        return round(max(rates)) if rates else None
