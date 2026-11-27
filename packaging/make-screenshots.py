"""Store screenshots (1920 x 1080 PNG) from wincast_snap's renders.

    build\\Release\\wincast_snap.exe      (run inside build\\snap; renders every screen in both themes)
    python packaging/make-screenshots.py  -> packaging/screenshots/*.png

Each one: the Wincast window cut out of the render's backdrop, on a plain gradient, with a one-line caption.
"""
import os

from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SNAP = os.path.join(ROOT, "build", "snap")
OUT = os.path.join(ROOT, "packaging", "screenshots")
W, H = 1920, 1080
FONT = "C:/Windows/Fonts/seguisb.ttf"

SHOTS = [
    ("01_search", "2_search_dark.png", "window", "Tap the Windows key, type, press Enter", "dark"),
    ("02_ai_chat", "4_chat_dark.png", "window", "An AI assistant on your PC or in the cloud", "dark"),
    ("03_writing", "5_writing_dark.png", "window", "Rewrite, fix or translate text in any app", "dark"),
    ("04_controller", "8_pad_wheel_dark.png", "circle", "Control Windows with a game controller", "dark"),
    ("05_keyboard", "8_pad_keyboard_dark.png", "window", "Type from the couch with the on-screen keyboard", "dark"),
    ("06_light", "2_search_light.png", "window", "Light and dark, like Windows", "light"),
    ("07_welcome", "6_welcome0_dark.png", "window", "Set up in a minute, no account needed", "dark"),
]


def gradient(theme):
    a, b = ((24, 30, 58), (58, 36, 96)) if theme == "dark" else ((226, 232, 250), (238, 228, 250))
    small = Image.new("RGB", (2, 2))
    small.putpixel((0, 0), a); small.putpixel((1, 0), a)
    small.putpixel((0, 1), b); small.putpixel((1, 1), b)
    return small.resize((W, H), Image.BICUBIC)


def cut(im, shape):
    im = im.convert("RGBA")
    if shape == "circle":
        w, h = im.size
        r = int(min(w, h) * 0.495)
        box = (w // 2 - r, h // 2 - r, w // 2 + r, h // 2 + r)
        piece = im.crop(box)
        mask = Image.new("L", piece.size, 0)
        ImageDraw.Draw(mask).ellipse([0, 0, piece.width - 1, piece.height - 1], fill=255)
    else:
        m = 36  # wincast_snap draws the window 36 px in from the edge of its render (snap_main.cpp, margin)
        box = (m, m, im.width - m, im.height - m)
        piece = im.crop(box)
        mask = Image.new("L", piece.size, 0)
        ImageDraw.Draw(mask).rounded_rectangle([0, 0, piece.width - 1, piece.height - 1], radius=9, fill=255)
    piece.putalpha(mask)
    return piece


def compose(name, src, shape, caption, theme):
    canvas = gradient(theme).convert("RGBA")
    piece = cut(Image.open(os.path.join(SNAP, src)), shape)
    max_w, max_h = 1500, 820
    scale = min(max_w / piece.width, max_h / piece.height, 1.6)
    piece = piece.resize((int(piece.width * scale), int(piece.height * scale)), Image.LANCZOS)
    x = (W - piece.width) // 2
    y = 200 + (max_h - piece.height) // 2
    shadow = Image.new("RGBA", canvas.size, (0, 0, 0, 0))
    sm = Image.new("L", canvas.size, 0)
    sm.paste(piece.getchannel("A"), (x, y + 18))
    shadow.putalpha(sm.filter(ImageFilter.GaussianBlur(28)).point(lambda v: int(v * 0.55)))
    canvas.alpha_composite(shadow)
    canvas.alpha_composite(piece, (x, y))
    d = ImageDraw.Draw(canvas)
    font = ImageFont.truetype(FONT, 56)
    tw = d.textlength(caption, font=font)
    d.text(((W - tw) / 2, 78), caption, font=font, fill=(255, 255, 255) if theme == "dark" else (28, 28, 40))
    os.makedirs(OUT, exist_ok=True)
    out = os.path.join(OUT, name + ".png")
    canvas.convert("RGB").save(out)
    return out


if __name__ == "__main__":
    for shot in SHOTS:
        print(compose(*shot))
