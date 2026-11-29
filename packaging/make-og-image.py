"""The link preview image for the website (Open Graph / Twitter card), 1200 x 630 PNG.

    python packaging/make-og-image.py  -> site/og.png

Dark background, the logo, the one-line pitch, and a simple controller with the wheel above it.
Drawn at twice the size and scaled down, so the edges are smooth. Needs Pillow and the Segoe UI fonts.
"""
import math
import os

from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LOGO = os.path.join(ROOT, "packaging", "logo.png")
OUT = os.path.join(ROOT, "site", "og.png")
W, H = 1200, 630
S = 2  # drawing scale
BOLD = "C:/Windows/Fonts/seguisb.ttf"
REGULAR = "C:/Windows/Fonts/segoeui.ttf"

TEXT = (236, 238, 244)
MUTED = (160, 168, 186)
LINE = (70, 78, 110)
BODY = (38, 43, 62)
BODY_EDGE = (82, 92, 130)
ACCENT_A = (102, 140, 255)   # the logo's blue
ACCENT_B = (124, 82, 238)    # the logo's violet


def px(v):
    return int(round(v * S))


def background():
    # dark, with a soft violet glow behind the controller
    small = Image.new("RGB", (2, 2))
    small.putpixel((0, 0), (17, 19, 28)); small.putpixel((1, 0), (24, 22, 44))
    small.putpixel((0, 1), (14, 16, 24)); small.putpixel((1, 1), (30, 24, 58))
    bg = small.resize((W * S, H * S), Image.BICUBIC).convert("RGBA")
    glow = Image.new("RGBA", bg.size, (0, 0, 0, 0))
    ImageDraw.Draw(glow).ellipse([px(700), px(60), px(1180), px(600)], fill=(110, 80, 240, 70))
    glow = glow.filter(ImageFilter.GaussianBlur(px(90)))
    return Image.alpha_composite(bg, glow)


def gradient_fill(size, a, b):
    w, h = size
    small = Image.new("RGB", (2, 2))
    small.putpixel((0, 0), a); small.putpixel((1, 0), a)
    small.putpixel((0, 1), b); small.putpixel((1, 1), b)
    return small.resize((w, h), Image.BICUBIC).convert("RGBA")


def wheel(canvas, cx, cy, r_out, r_in, slices=8, picked=1):
    layer = Image.new("RGBA", canvas.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    box = [px(cx - r_out), px(cy - r_out), px(cx + r_out), px(cy + r_out)]
    d.ellipse(box, fill=(34, 38, 56, 235), outline=BODY_EDGE + (255,), width=px(2))
    step = 360 / slices
    # the picked slice, in the logo's gradient
    mask = Image.new("L", canvas.size, 0)
    md = ImageDraw.Draw(mask)
    start = -90 - step / 2 + picked * step
    md.pieslice(box, start + 1.5, start + step - 1.5, fill=255)
    md.ellipse([px(cx - r_in), px(cy - r_in), px(cx + r_in), px(cy + r_in)], fill=0)
    size = (box[2] - box[0], box[3] - box[1])
    layer.paste(gradient_fill(size, ACCENT_A, ACCENT_B), (box[0], box[1]), mask.crop(box))
    # slice dividers
    for i in range(slices):
        a = math.radians(-90 - step / 2 + i * step)
        d.line([px(cx + r_in * math.cos(a)), px(cy + r_in * math.sin(a)),
                px(cx + r_out * math.cos(a)), px(cy + r_out * math.sin(a))], fill=LINE + (255,), width=px(2))
    # a dot in the middle of each slice
    for i in range(slices):
        a = math.radians(-90 + i * step)
        rr = (r_in + r_out) / 2
        x, y = cx + rr * math.cos(a), cy + rr * math.sin(a)
        c = (255, 255, 255, 255) if i == picked else (120, 128, 156, 255)
        d.ellipse([px(x - 7), px(y - 7), px(x + 7), px(y + 7)], fill=c)
    # centre: where the stick points
    d.ellipse([px(cx - r_in), px(cy - r_in), px(cx + r_in), px(cy + r_in)], fill=(24, 27, 40, 255), outline=LINE + (255,), width=px(2))
    a = math.radians(-90 + picked * step)
    tip = (cx + (r_in - 12) * math.cos(a), cy + (r_in - 12) * math.sin(a))
    d.line([px(cx), px(cy), px(tip[0]), px(tip[1])], fill=(255, 255, 255, 230), width=px(5))
    d.ellipse([px(cx - 9), px(cy - 9), px(cx + 9), px(cy + 9)], fill=(255, 255, 255, 255))
    return Image.alpha_composite(canvas, layer)


def controller(canvas, cx, cy):
    layer = Image.new("RGBA", canvas.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    # body: two grips and a bridge, merged into one mask so the outline goes around the whole shape
    mask = Image.new("L", canvas.size, 0)
    md = ImageDraw.Draw(mask)
    md.rounded_rectangle([px(cx - 170), px(cy - 70), px(cx + 170), px(cy + 40)], radius=px(55), fill=255)
    for side in (-1, 1):
        gx = cx + side * 125
        md.ellipse([px(gx - 72), px(cy - 72), px(gx + 72), px(cy + 72)], fill=255)
        # the grips hang down and out
        md.polygon([(px(gx - 70), px(cy)), (px(gx + 70), px(cy)),
                    (px(gx + side * 40 + 38), px(cy + 105)), (px(gx + side * 40 - 38), px(cy + 105))], fill=255)
        md.ellipse([px(gx + side * 40 - 40), px(cy + 62), px(gx + side * 40 + 40), px(cy + 142)], fill=255)
    edge = mask.filter(ImageFilter.MaxFilter(px(3) | 1))
    layer.paste(Image.new("RGBA", canvas.size, BODY_EDGE + (255,)), (0, 0), edge)
    layer.paste(Image.new("RGBA", canvas.size, BODY + (255,)), (0, 0), mask)
    d = ImageDraw.Draw(layer)
    # sticks
    for (x, y) in ((cx - 125, cy - 8), (cx + 62, cy + 38)):
        d.ellipse([px(x - 30), px(y - 30), px(x + 30), px(y + 30)], fill=(26, 29, 44, 255), outline=LINE + (255,), width=px(2))
        d.ellipse([px(x - 17), px(y - 17), px(x + 17), px(y + 17)], fill=(58, 64, 92, 255))
    # D-pad
    x, y = cx - 62, cy + 38
    d.rounded_rectangle([px(x - 26), px(y - 8), px(x + 26), px(y + 8)], radius=px(3), fill=(70, 78, 108, 255))
    d.rounded_rectangle([px(x - 8), px(y - 26), px(x + 8), px(y + 26)], radius=px(3), fill=(70, 78, 108, 255))
    # face buttons, A lit
    x, y = cx + 125, cy - 8
    for (dx, dy, lit) in ((0, -26, False), (26, 0, False), (-26, 0, False), (0, 26, True)):
        c = ACCENT_A + (255,) if lit else (70, 78, 108, 255)
        d.ellipse([px(x + dx - 11), px(y + dy - 11), px(x + dx + 11), px(y + dy + 11)], fill=c)
    # View and Menu
    for dx in (-26, 26):
        d.rounded_rectangle([px(cx + dx - 10), px(cy - 36), px(cx + dx + 10), px(cy - 26)], radius=px(5), fill=(70, 78, 108, 255))
    # shadow under the controller
    shadow = Image.new("RGBA", canvas.size, (0, 0, 0, 0))
    shadow.paste(Image.new("RGBA", canvas.size, (0, 0, 0, 120)), (0, px(18)), mask)
    shadow = shadow.filter(ImageFilter.GaussianBlur(px(18)))
    canvas = Image.alpha_composite(canvas, shadow)
    return Image.alpha_composite(canvas, layer)


def wrap(draw, text, font, width):
    words, lines, cur = text.split(), [], ""
    for w in words:
        t = (cur + " " + w).strip()
        if draw.textlength(t, font=font) <= width:
            cur = t
        else:
            lines.append(cur)
            cur = w
    lines.append(cur)
    return lines


def main():
    canvas = background()

    # right: the wheel above a controller, joined by a faint line (the wheel opens from the pad)
    cx = 970
    d = ImageDraw.Draw(canvas)
    d.line([px(cx), px(330), px(cx), px(372)], fill=LINE + (255,), width=px(2))
    canvas = wheel(canvas, cx, 190, 150, 52, picked=1)
    canvas = controller(canvas, cx, 440)

    # left: logo, name, pitch
    logo = Image.open(LOGO).convert("RGBA").resize((px(76), px(76)), Image.LANCZOS)
    canvas.alpha_composite(logo, (px(72), px(72)))
    d = ImageDraw.Draw(canvas)
    d.text((px(168), px(110)), "Wincast", font=ImageFont.truetype(BOLD, px(40)), fill=TEXT, anchor="lm")

    head = ImageFont.truetype(BOLD, px(58))
    y = 210
    for line in wrap(d, "Use your whole Windows PC from a game controller.", head, px(620)):
        d.text((px(72), px(y)), line, font=head, fill=TEXT)
        y += 72
    sub = ImageFont.truetype(REGULAR, px(28))
    y += 22
    d.text((px(72), px(y)), "Free, open source, about 10 MB.", font=sub, fill=MUTED)
    d.text((px(72), px(y + 40)), "Also a keyboard launcher with an optional private AI.", font=sub, fill=MUTED)

    small = ImageFont.truetype(REGULAR, px(22))
    d.text((px(72), px(H - 64)), "bgempala.github.io/wincast", font=small, fill=(120, 128, 150))

    out = canvas.resize((W, H), Image.LANCZOS).convert("RGB")
    out.save(OUT, optimize=True)
    print(OUT, out.size, os.path.getsize(OUT), "bytes")


if __name__ == "__main__":
    main()
