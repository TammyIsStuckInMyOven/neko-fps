"""Draw the counter into a per-pixel alpha window, independent of the game's palette."""

import ctypes as ct
from ctypes import wintypes as wt
from functools import lru_cache
from pathlib import Path
import os

from PIL import Image, ImageDraw, ImageFont


FONTS = Path(os.environ["WINDIR"]) / "Fonts"
SCALE = 4


class Badge:
    def __init__(self, size):
        self.scale = size * SCALE / 15
        self.digits = ImageFont.truetype(FONTS / "seguisb.ttf", self.px(17))
        self.unit = ImageFont.truetype(FONTS / "seguisb.ttf", self.px(10))
        self.neko = ImageFont.truetype(FONTS / "consolab.ttf", self.px(15))
        self.symbols = ImageFont.truetype(FONTS / "seguisym.ttf", self.px(12))

    def px(self, value):
        return round(value * self.scale)

    @lru_cache(maxsize=16)
    def face_mask(self, face):
        mask = Image.new("L", (self.px(58), self.px(30)))
        draw = ImageDraw.Draw(mask)
        # Keep the whiskers in place when a wide symbol replaces a narrow eye.
        for index, glyph in enumerate(face.replace("ﾟ", "○")):
            font = self.symbols if glyph in "✧★≧≦" else self.neko
            left, top, right, bottom = font.getbbox(glyph)
            x = self.px(29 + (index - 3) * 8.3)
            y = self.px(16 if index == 3 else 15)
            draw.text((x - (left + right) / 2, y - (top + bottom) / 2),
                      glyph, font=font, fill=255)
        return mask

    def render(self, face, color, fps):
        extra_digits = max(0, len(str(fps)) - 3) if fps is not None else 0
        width = round((136 + extra_digits * 10) * self.scale / SCALE)
        height = round(30 * self.scale / SCALE)
        badge = Image.new("RGBA", (width * SCALE, height * SCALE))
        draw = ImageDraw.Draw(badge)
        draw.rounded_rectangle((0, 0, badge.width - 1, badge.height - 1),
                               radius=self.px(9), fill=(13, 15, 20, 210),
                               outline=(61, 65, 73, 140), width=self.px(0.8))
        badge.paste(color, (self.px(8), 0), self.face_mask(face))
        if fps is None:
            draw.text((self.px(100), self.px(14)), "Ready",
                      font=self.digits, fill="white", anchor="mm")
        else:
            draw.text((badge.width - self.px(32), self.px(15)), str(fps),
                      font=self.digits, fill="white", anchor="rm")
            draw.text((badge.width - self.px(10), self.px(16)), "FPS",
                      font=self.unit, fill="#bec4ce", anchor="rm")
        return badge.resize((width, height), Image.Resampling.LANCZOS)


user = ct.WinDLL("user32", use_last_error=True)
gdi = ct.WinDLL("gdi32", use_last_error=True)
user.CreateWindowExW.argtypes = (wt.DWORD, wt.LPCWSTR, wt.LPCWSTR, wt.DWORD,
                                  ct.c_int, ct.c_int, ct.c_int, ct.c_int,
                                  wt.HWND, wt.HMENU, wt.HINSTANCE, ct.c_void_p)
user.CreateWindowExW.restype = wt.HWND
user.ShowWindow.argtypes = (wt.HWND, ct.c_int)
user.DestroyWindow.argtypes = (wt.HWND,)
user.UpdateLayeredWindow.argtypes = (wt.HWND, wt.HDC, ct.POINTER(wt.POINT), ct.POINTER(wt.SIZE),
                                     wt.HDC, ct.POINTER(wt.POINT), wt.DWORD, ct.c_void_p, wt.DWORD)
gdi.CreateCompatibleDC.argtypes = (wt.HDC,)
gdi.CreateCompatibleDC.restype = wt.HDC
gdi.CreateDIBSection.argtypes = (wt.HDC, ct.c_void_p, wt.UINT, ct.POINTER(ct.c_void_p),
                                 wt.HANDLE, wt.DWORD)
gdi.CreateDIBSection.restype = wt.HBITMAP
gdi.SelectObject.argtypes = (wt.HDC, wt.HANDLE)
gdi.SelectObject.restype = wt.HANDLE
gdi.DeleteObject.argtypes = (wt.HANDLE,)
gdi.DeleteDC.argtypes = (wt.HDC,)


class Overlay:
    def __init__(self):
        # Layered, click-through, tool window, no activation, always on top.
        styles = 0x80000 | 0x20 | 0x80 | 0x08000000 | 0x8
        self.hwnd = user.CreateWindowExW(styles, "STATIC", "Neko FPS", 0x80000000,
                                         0, 0, 0, 0, None, None, None, None)
        if not self.hwnd:
            raise ct.WinError(ct.get_last_error())
        self.dc = gdi.CreateCompatibleDC(None)
        if not self.dc:
            user.DestroyWindow(self.hwnd)
            raise ct.WinError(ct.get_last_error())
        self.bitmap = None
        self.pixels = ct.c_void_p()
        self.dimensions = None
        self.font_size = None
        self.last_frame = None

    def resize(self, width, height):
        # BITMAPINFOHEADER for an uncompressed, top-down, 32-bit DIB.
        header = (wt.DWORD * 10)(40, width, -height, 1 | (32 << 16))
        bitmap = gdi.CreateDIBSection(self.dc, header, 0, ct.byref(self.pixels), None, 0)
        if not bitmap:
            raise ct.WinError(ct.get_last_error())
        previous = gdi.SelectObject(self.dc, bitmap)
        if self.bitmap:
            gdi.DeleteObject(previous)
        self.bitmap = bitmap
        self.dimensions = (width, height)

    def draw(self, bounds, settings, face, color, fps):
        size = settings["size"]
        corner = settings["corner"]
        opacity = settings["opacity"]
        frame = (bounds.left, bounds.top, bounds.right, bounds.bottom, size, corner,
                 opacity, face, color, fps)
        if self.last_frame == frame:
            return
        if self.font_size != size:
            self.badge = Badge(size)
            self.font_size = size
        image = self.badge.render(face, color, fps)
        if self.dimensions != image.size:
            self.resize(*image.size)
        pixels = image.convert("RGBa").tobytes("raw", "BGRa")
        ct.memmove(self.pixels, pixels, len(pixels))
        x = bounds.right - image.width - 16 if corner in (0, 1) else bounds.left + 16
        y = bounds.bottom - image.height - 16 if corner in (1, 2) else bounds.top + 16
        blend = (ct.c_ubyte * 4)(0, 0, round(opacity * 2.55), 1)
        if not user.UpdateLayeredWindow(self.hwnd, None, wt.POINT(x, y), wt.SIZE(*image.size),
                                        self.dc, wt.POINT(), 0, blend, 2):
            raise ct.WinError(ct.get_last_error())
        if self.last_frame is None:
            user.ShowWindow(self.hwnd, 4)  # SW_SHOWNOACTIVATE
        self.last_frame = frame

    def hide(self):
        if self.last_frame is not None:
            user.ShowWindow(self.hwnd, 0)
            self.last_frame = None

    def close(self):
        user.DestroyWindow(self.hwnd)
        gdi.DeleteDC(self.dc)
        if self.bitmap:
            gdi.DeleteObject(self.bitmap)
