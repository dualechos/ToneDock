"""Puts the README pictures together: python compose.py <screens folder> <backdrop.png> <output folder> [hero|all]
screens folder = output of screens.exe, backdrop = one of make_backdrops.py. Needs Pillow."""
import os
import sys
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

SCREENS, BACKDROP, OUT = sys.argv[1:4]
WHAT = sys.argv[4] if len(sys.argv) > 4 else "all"
HERE = os.path.dirname(os.path.abspath(__file__))
FONTS = os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts")
L = Image.LANCZOS


def font(size, bold=False):
    f = ImageFont.truetype(os.path.join(FONTS, "SegUIVar.ttf"), size)
    f.set_variation_by_name("Semibold Display" if bold else "Regular")
    return f


def rounded(size, r):
    m = Image.new("L", (size[0] * 4, size[1] * 4), 0)
    ImageDraw.Draw(m).rounded_rectangle((0, 0, m.width - 1, m.height - 1), r * 4, fill=255)
    return m.resize(size, L)


def screen(name, width):
    i = Image.open(os.path.join(SCREENS, name + ".png"))
    return i.resize((width, round(i.height * width / i.width)), L) if width != i.width else i


def panel(bg, img, x, y, blur=26, shadow=True):
    """The app panel as Windows shows it: whatever is behind it, blurred and dimmed, then the panel."""
    r = round(img.width * 8 / 424)
    mask = rounded(img.size, r)
    if shadow:
        sh = Image.new("L", bg.size, 0)
        sh.paste(mask, (x, y + 14))
        sh = sh.filter(ImageFilter.GaussianBlur(26)).point(lambda v: v * 6 // 10)
        bg.paste((4, 8, 24), (0, 0), sh)
    pad = blur * 3
    behind = bg.crop((x - pad, y - pad, x + img.width + pad, y + img.height + pad)).filter(ImageFilter.GaussianBlur(blur)).crop((pad, pad, pad + img.width, pad + img.height))
    behind = Image.blend(behind, Image.new("RGB", img.size, (30, 34, 46)), .42)
    behind.paste(img, (0, 0), img)
    bg.paste(behind, (x, y), mask)


def gradient(w, h, a, b):
    g = Image.new("RGB", (2, 2))
    m = tuple((p + q) // 2 for p, q in zip(a, b))
    g.putdata([a, m, m, b])
    return g.resize((w, h), Image.BICUBIC)


def glow(img, x, y, r, color, a):
    m = Image.new("L", (img.width // 8, img.height // 8), 0)
    ImageDraw.Draw(m).ellipse(((x - r) / 8, (y - r) / 8, (x + r) / 8, (y + r) / 8), fill=a)
    img.paste(color, (0, 0), m.filter(ImageFilter.GaussianBlur(r / 18)).resize(img.size, Image.BICUBIC))


def icon(size):
    return Image.open(os.path.join(HERE, "..", "icon", "icon_1024.png")).resize((size, size), L)


def chips(d, x, y, words, f):
    for t in words:
        w = d.textlength(t, f)
        d.rounded_rectangle((x, y, x + w + 32, y + 40), 20, fill=(255, 255, 255, 30), outline=(255, 255, 255, 70))
        d.text((x + 16, y + 20), t, (235, 242, 255, 255), f, anchor="lm")
        x += w + 44


def title(img, x, y, k=1.0):
    ic = icon(round(104 * k))
    img.paste(ic, (x - 5, y), ic)
    lay = Image.new("RGBA", img.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(lay)
    d.text((x, y + 128 * k), "ToneDock", (255, 255, 255, 255), font(round(92 * k), True))
    d.text((x + 2, y + 256 * k), "Every sound on your PC,", (226, 236, 255, 255), font(round(34 * k)))
    d.text((x + 2, y + 302 * k), "exactly where you want it.", (226, 236, 255, 255), font(round(34 * k)))
    chips(d, x + 2, round(y + 382 * k), ["One-click outputs", "Volume per app", "EQ per app"], font(18))
    img.paste(lay, (0, 0), lay)


def finish(img, name, r=26):
    """Rounded corners, so it sits well on GitHub's light and dark pages."""
    img = img.convert("RGB")
    img.putalpha(rounded(img.size, r))
    img.save(os.path.join(OUT, name), optimize=True)


def hero(name="hero.png"):
    bg = Image.open(BACKDROP).convert("RGB").resize((1600, 800), L)
    eq = screen("eq", 400)
    panel(bg, eq, 1600 - 400 - 130, (800 - eq.height) // 2)
    title(bg, 92, 138)
    finish(bg, name)


def card(name, shot, head, lines, a, b, g, crop=None, width=460):
    img = gradient(1200, 560, a, b)
    glow(img, 930, 150, 330, g, 150)
    glow(img, 760, 520, 260, (70, 120, 255), 110)
    s = screen(shot, width)
    if crop:
        s = s.crop((0, crop[0], s.width, min(crop[1], s.height)))
    panel(img, s, 1200 - s.width - 70, max(40, (560 - s.height) // 2))
    d = ImageDraw.Draw(img)
    d.multiline_text((72, 150), head, (255, 255, 255), font(54, True), spacing=6)
    y = 150 + 74 * (head.count("\n") + 1) + 14
    for t in lines:
        d.text((74, y), t, (208, 221, 246), font(24))
        y += 38
    finish(img, name)


def colors():
    img = gradient(1200, 420, (28, 30, 58), (18, 40, 78))
    glow(img, 300, 80, 300, (90, 80, 220), 120)
    glow(img, 950, 380, 300, (30, 150, 210), 110)
    w, gap = 340, 26
    for i in range(6):
        s = screen(f"color{i}", w).crop((6, 42, w - 6, 42 + 126)).resize((w, 130), L)
        x, y = 64 + (i % 3) * (w + gap), 112 + (i // 3) * 148
        m = rounded(s.size, 12)
        s.putalpha(ImageChops.multiply(s.getchannel("A"), m))
        behind = Image.blend(img.crop((x, y, x + w, y + 130)), Image.new("RGB", (w, 130), (30, 34, 46)), .3)
        behind.paste(s, (0, 0), s)
        img.paste(behind, (x, y), m)
    ImageDraw.Draw(img).text((66, 42), "Six colors, clear to solid glass, four sizes", (255, 255, 255), font(36, True))
    finish(img, "colors.png")


def cursor(img, x, y, down):
    k = 1.25 if not down else 1.1
    pts = [(0, 0), (0, 17), (4, 13.2), (6.8, 19.4), (9.6, 18.2), (6.9, 12.2), (12.2, 12)]
    big = Image.new("RGBA", (40 * 4, 40 * 4), (0, 0, 0, 0))
    ImageDraw.Draw(big).polygon([((a * k + 4) * 4, (b * k + 4) * 4) for a, b in pts], fill=(255, 255, 255, 255), outline=(20, 24, 34, 255), width=5)
    c = big.resize((40, 40), L)
    if down:
        ring = Image.new("RGBA", (176, 176), (0, 0, 0, 0))
        ImageDraw.Draw(ring).ellipse((8, 8, 168, 168), fill=(255, 255, 255, 60), outline=(255, 255, 255, 150), width=6)
        ring = ring.resize((44, 44), L)
        img.paste(ring, (round(x) - 22, round(y) - 22), ring)
    img.paste(c, (round(x) - 4, round(y) - 4), c)


def demo():
    W, H, w = 960, 800, 416
    base = gradient(W, H, (20, 27, 56), (30, 40, 92))
    glow(base, 760, 330, 300, (52, 140, 240), 120)
    caps = [("Switch outputs\nin one click", ["Headphones, speakers, TV.", "Everything follows right away."]), ("Give one app\nits own EQ", ["Drag the points.", "Other apps stay as they are."])]
    frames = []
    for n, line in enumerate(open(os.path.join(SCREENS, "mouse.txt"))):
        mx, my, down, cap = (float(v) for v in line.split())
        s = screen(f"f{n:03d}", w)
        k = w / 424
        x, y = W - w - 48, H - s.height - 22 if s.height > 700 else (H - s.height) // 2 + 60
        f = base.copy()
        panel(f, s, x, y, shadow=False)
        d = ImageDraw.Draw(f)
        h, sub = caps[int(cap)]
        d.multiline_text((56, 292), h, (255, 255, 255), font(46, True), spacing=4)
        for i, t in enumerate(sub):
            d.text((58, 424 + i * 34), t, (206, 219, 246), font(22))
        cursor(f, x + mx * k, y + my * k, down)
        frames.append(f)
    # A GIF has 256 colors. Left alone, the background takes them all, so the icons and the star get their own share.
    last, x = frames[-1], W - w - 48
    small = last.crop((x + 10, H // 2 - 60, x + 50, H - 30))
    star = last.crop((x + 176, H // 2 - 60, x + 200, H // 2 + 10)).resize((240, 700), Image.NEAREST)
    pal = []
    for part, n in ((last, 140), (frames[10], 30), (small, 70), (star, 15)):
        pal += part.quantize(n, Image.MEDIANCUT).getpalette()[:n * 3]
    holder = Image.new("P", (1, 1))
    holder.putpalette(pal + [0] * (768 - len(pal)))
    q = [f.quantize(palette=holder, dither=Image.NONE) for f in frames]
    q[0].save(os.path.join(OUT, "demo.gif"), save_all=True, append_images=q[1:], duration=70, loop=0, optimize=True)


def social():
    """1280 x 640, the picture shown when someone shares the link. No rounded corners, some sites paint them black."""
    bg = Image.open(BACKDROP).convert("RGB").resize((1280, 640), L)
    m = screen("main", 400)
    panel(bg, m, 1280 - 400 - 84, (640 - m.height) // 2)
    title(bg, 78, 98, .88)
    bg.save(os.path.join(OUT, "social-preview.png"), optimize=True)


os.makedirs(OUT, exist_ok=True)
hero()
if WHAT == "all":
    card("card-eq.png", "eq", "An EQ for\njust one app", ["10 bands, 11 presets, or save your own.", "Boost quiet apps up to 200 %.", "No driver to install."], (22, 24, 60), (40, 36, 110), (120, 90, 255), (316, 647), 520)
    card("card-outputs.png", "main", "Music here,\ngame there", ["Pick an output for each app.", "Windows remembers it.", "Middle-click the tray icon to swap."], (14, 34, 62), (18, 62, 110), (40, 170, 240), None, 372)
    card("card-settings.png", "settings", "Make it\nyours", ["Start with Windows, a shortcut key,", "colors, glass and size.", "Saved in one small text file."], (30, 22, 58), (70, 34, 104), (230, 90, 190), (0, 510), 470)
    colors()
    demo()
    social()
