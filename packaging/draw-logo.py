"""Draws Wincast's app icon (an original design) and writes:
  packaging/logo.png        1024 x 1024 master, read by make-assets.ps1 for the MSIX logos
  src/res/wincast.ico       16-256 px, the exe / window / tray icon
  packaging/out/logo-preview.png   every candidate at several sizes on dark and light backgrounds

    python packaging/draw-logo.py            # the chosen design ("cast")
    python packaging/draw-logo.py --preview  # also the comparison sheet with all candidates

The mark: a rounded square in Wincast's blue-violet with a white launch chevron and a spark, i.e. "type, and it goes".
"""
import math
import os
import sys

from PIL import Image, ImageDraw, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SS = 4  # supersampling


def lerp(a, b, t):
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(len(a)))


def squircle_mask(size, radius_frac=0.235):
    m = Image.new("L", (size, size), 0)
    d = ImageDraw.Draw(m)
    r = int(size * radius_frac)
    d.rounded_rectangle([0, 0, size - 1, size - 1], radius=r, fill=255)
    return m


def gradient(size, top_left, bottom_right):
    g = Image.new("RGBA", (size, size))
    px = g.load()
    for y in range(size):
        for x in range(size):
            t = (x + y) / (2 * (size - 1))
            px[x, y] = lerp(top_left, bottom_right, t) + (255,)
    return g


def gradient_fast(size, top_left, bottom_right):
    small = gradient(64, top_left, bottom_right)
    return small.resize((size, size), Image.BICUBIC)


def thick_polyline(d, pts, width, fill):
    d.line(pts, fill=fill, width=width, joint="curve")
    r = width / 2
    for (x, y) in (pts[0], pts[-1]):
        d.ellipse([x - r, y - r, x + r, y + r], fill=fill)


def base_tile(S, c1, c2):
    tile = gradient_fast(S, c1, c2)
    # soft top highlight
    hl = Image.new("L", (S, S), 0)
    ImageDraw.Draw(hl).ellipse([-S * 0.3, -S * 0.75, S * 1.3, S * 0.42], fill=46)
    hl = hl.filter(ImageFilter.GaussianBlur(S * 0.06))
    white = Image.new("RGBA", (S, S), (255, 255, 255, 255))
    tile = Image.composite(white, tile, hl)
    out = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    out.paste(tile, (0, 0), squircle_mask(S))
    return out


def draw_cast(size):
    """Chevron + spark (the chosen design)."""
    S = size * SS
    img = base_tile(S, (64, 112, 255), (122, 72, 236))
    d = ImageDraw.Draw(img)
    w = int(S * 0.115)
    thick_polyline(d, [(S * 0.27, S * 0.28), (S * 0.49, S * 0.50), (S * 0.27, S * 0.72)], w, (255, 255, 255, 255))
    # spark: a four-point star up and to the right
    cx, cy, R = S * 0.71, S * 0.50, S * 0.14
    star = []
    for i in range(8):
        a = math.pi / 4 * i - math.pi / 2
        rr = R if i % 2 == 0 else R * 0.34
        star.append((cx + rr * math.cos(a), cy + rr * math.sin(a)))
    d.polygon(star, fill=(255, 255, 255, 255))
    return img.resize((size, size), Image.LANCZOS)


def draw_prompt(size):
    """W of two chevrons."""
    S = size * SS
    img = base_tile(S, (30, 30, 46), (58, 58, 84))
    d = ImageDraw.Draw(img)
    w = int(S * 0.10)
    col = (124, 140, 255, 255)
    thick_polyline(d, [(S * 0.20, S * 0.32), (S * 0.35, S * 0.70), (S * 0.50, S * 0.40)], w, (255, 255, 255, 255))
    thick_polyline(d, [(S * 0.50, S * 0.40), (S * 0.65, S * 0.70), (S * 0.80, S * 0.32)], w, col)
    return img.resize((size, size), Image.LANCZOS)


DESIGNS = {"cast": draw_cast, "prompt": draw_prompt}


def write_outputs(draw):
    master = draw(1024)
    master.save(os.path.join(ROOT, "packaging", "logo.png"))
    sizes = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]
    frames = [draw(s) for s in sizes]
    frames[-1].save(os.path.join(ROOT, "src", "res", "wincast.ico"), format="ICO",
                    sizes=[(s, s) for s in sizes], append_images=frames[:-1])


def preview():
    sizes = [16, 24, 32, 48, 96, 256]
    cell = 280
    W = cell * len(sizes)
    sheet = Image.new("RGBA", (W, cell * 2 * len(DESIGNS)), (0, 0, 0, 255))
    row = 0
    for name, draw in DESIGNS.items():
        for bg in ((32, 32, 32, 255), (243, 243, 243, 255)):
            band = Image.new("RGBA", (W, cell), bg)
            for i, s in enumerate(sizes):
                ic = draw(s)
                shown = ic.resize((s * 2, s * 2), Image.NEAREST) if s <= 48 else ic
                band.alpha_composite(shown, (i * cell + (cell - shown.width) // 2, (cell - shown.height) // 2))
            ImageDraw.Draw(band).text((8, 6), name, fill=(128, 128, 128, 255))
            sheet.alpha_composite(band, (0, row * cell))
            row += 1
    os.makedirs(os.path.join(ROOT, "packaging", "out"), exist_ok=True)
    out = os.path.join(ROOT, "packaging", "out", "logo-preview.png")
    sheet.convert("RGB").save(out)
    print(out)


if __name__ == "__main__":
    choice = "cast"
    for a in sys.argv[1:]:
        if a.startswith("--design="):
            choice = a.split("=", 1)[1]
    write_outputs(DESIGNS[choice])
    if "--preview" in sys.argv:
        preview()
