"""Generate PaperEX.Caffeine app.ico - a Famicom / Xiao Ba Wang style game cartridge.

Run:  python -B Resources/MakeIcon.py
Outputs: Resources/app.ico (multi-size).

Shape language, chosen so it reads as a cartridge and not as a monitor:
  * landscape green shell with rounded corners, grip ribs along the top
  * recessed dark green label that does not touch the shell edges
  * a *narrow* gold edge connector protruding below the shell, with dark pin
    slots - a full-width gold band under the body reads as a monitor stand

Sizes are drawn independently rather than downscaled from one master:
  * 16 px - hand-placed pixel art (MICRO), no resampling at all
  * 20 px+ - supersampled vector art, downsampled with LANCZOS

The label emblem is a polygon, not a pixel grid: a 7x7 grid at 48 px means 2 px
cells with no gutter, which fuses into a single cream blob. Below 40 px the
5-point star turns to mush anyway, so it degrades to a diamond.
"""
from __future__ import annotations

import io
import math
import struct
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter, ImageOps

ROOT = Path(__file__).resolve().parent
ICO_PATH = ROOT / "app.ico"

SIZES = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]

BODY_TOP = (146, 245, 169)
BODY_BOT = (36, 169, 99)
EDGE = (12, 64, 45)
EDGE_LIGHT = (217, 255, 219)
RIB = (25, 132, 76)
LABEL_TOP = (21, 96, 63)
LABEL_BOT = (12, 59, 43)
LABEL_EDGE = (9, 46, 34)
CREAM = (253, 245, 228)
CONNECTOR = (198, 142, 20)
CONNECTOR_TOP = (226, 176, 46)
TEETH = (86, 60, 6)

# 16x16 hand-placed art: '.' clear, 'o' outline, 'h' top highlight, 'y' shell,
# 'r' label, 'c' cream emblem, 'G' connector gold, 't' pin slot.
MICRO = [
    "................",
    "................",
    ".oooooooooooooo.",
    ".ohhhhhhhhhhhho.",
    ".oyyyyyyyyyyyyo.",
    ".oyrrrrrrrrrryo.",
    ".oyrrrccccrrryo.",
    ".oyrrrccccrrryo.",
    ".oyrrrccccrrryo.",
    ".oyrrrrccrrrryo.",
    ".oyyyyyyyyyyyyo.",
    "....oooooooo....",
    "....oGGGGGGo....",
    "....oGtGtGto....",
    "....oooooooo....",
    "................",
]

MICRO_COLORS = {
    ".": (0, 0, 0, 0),
    "o": EDGE + (255,),
    "h": EDGE_LIGHT + (255,),
    "y": (91, 222, 132, 255),
    "r": (14, 79, 55, 255),
    "c": CREAM + (255,),
    "G": CONNECTOR + (255,),
    "t": TEETH + (255,),
}


def _mask(w: int, h: int, radius: float) -> Image.Image:
    m = Image.new("L", (w, h), 0)
    ImageDraw.Draw(m).rounded_rectangle((0, 0, w - 1, h - 1), radius=radius, fill=255)
    return m


def _vgrad(w: int, h: int, top, bottom) -> Image.Image:
    ramp = Image.linear_gradient("L").resize((w, h), Image.BICUBIC)
    return ImageOps.colorize(ramp, top, bottom).convert("RGBA")


def _star_points(cx: float, cy: float, outer: float, inner: float, tips: int) -> list[tuple[float, float]]:
    pts = []
    for i in range(tips * 2):
        radius = outer if i % 2 == 0 else inner
        angle = -math.pi / 2 + i * math.pi / tips
        pts.append((cx + radius * math.cos(angle), cy + radius * math.sin(angle)))
    return pts


def render_micro() -> Image.Image:
    im = Image.new("RGBA", (16, 16), (0, 0, 0, 0))
    px = im.load()
    for y, row in enumerate(MICRO):
        for x, ch in enumerate(row):
            px[x, y] = MICRO_COLORS[ch]
    return im


def render(size: int) -> Image.Image:
    if size <= 16:
        return render_micro()

    ss = 8 if size <= 64 else 4
    S = size * ss
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))

    def P(v: float) -> float:
        return v * S

    # --- layout (fractions of the icon box) --------------------------------
    # Insets are generous on purpose: at 20 px a 1 px green frame is invisible,
    # so the shell must stay ~2 px wider than the label at every size.
    bx0, bx1, by0, by1 = 0.030, 0.970, 0.095, 0.725      # shell, ~1.5 landscape
    body_radius = P(0.062)
    lx0, lx1, ly0, ly1 = 0.150, 0.850, 0.210, 0.615      # label, inset from shell
    label_radius = P(0.030)
    # connector: an inset gold edge connector, as on a real Famicom cart. Keep it
    # clearly narrower than the shell (a full-width gold band underneath reads as
    # a monitor stand) but wide enough that it does not look like a USB plug.
    cx0, cx1, cy0, cy1 = 0.195, 0.805, 0.700, 0.845

    body = (P(bx0), P(by0), P(bx1), P(by1))
    bw, bh = int(round(body[2] - body[0])), int(round(body[3] - body[1]))

    # --- soft drop shadow --------------------------------------------------
    shadow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ImageDraw.Draw(shadow).rounded_rectangle(
        (body[0] + P(0.008), body[1] + P(0.022), body[2] + P(0.008), P(cy1) + P(0.012)),
        radius=body_radius, fill=(0, 0, 0, 90))
    img.alpha_composite(shadow.filter(ImageFilter.GaussianBlur(P(0.014))))

    # --- gold edge connector (drawn first: it sits behind the shell) -------
    conn = (P(cx0), P(cy0), P(cx1), P(cy1))
    d = ImageDraw.Draw(img)
    d.rounded_rectangle(conn, radius=P(0.016), fill=CONNECTOR)
    d.rectangle((conn[0] + P(0.006), conn[1], conn[2] - P(0.006), conn[1] + P(0.014)),
                fill=CONNECTOR_TOP)
    teeth = 5
    span = (conn[2] - conn[0]) * 0.76
    start = (conn[0] + conn[2]) / 2 - span / 2
    step = span / (teeth - 1)
    halfw = P(0.012)
    for i in range(teeth):
        x = start + i * step
        d.rounded_rectangle((x - halfw, conn[1] + P(0.048), x + halfw, conn[3] - P(0.020)),
                            radius=P(0.006), fill=TEETH)
    d.rounded_rectangle(conn, radius=P(0.016), outline=EDGE, width=max(1, round(P(0.009))))

    # --- green shell ------------------------------------------------------
    shell = _vgrad(bw, bh, BODY_TOP, BODY_BOT)
    shell.putalpha(_mask(bw, bh, body_radius))
    img.alpha_composite(shell, (int(body[0]), int(body[1])))
    d = ImageDraw.Draw(img)

    # grip ribs along the top edge (skip when they would just add noise)
    if size >= 32:
        rib_top, rib_bot = P(0.168), P(0.212)
        for i in range(3):
            rx = P(0.400 + i * 0.100)
            half = P(0.016)
            d.rounded_rectangle((rx - half, rib_top, rx + half, rib_bot), radius=half, fill=RIB)
            d.rounded_rectangle((rx - half, rib_top, rx - half + P(0.007), rib_bot),
                                radius=P(0.004), fill=EDGE_LIGHT)

    # --- dark green label ---------------------------------------------------------
    label = (P(lx0), P(ly0), P(lx1), P(ly1))
    lw, lh = int(round(label[2] - label[0])), int(round(label[3] - label[1]))
    lab = _vgrad(lw, lh, LABEL_TOP, LABEL_BOT)
    lab.putalpha(_mask(lw, lh, label_radius))
    img.alpha_composite(lab, (int(label[0]), int(label[1])))
    d.rounded_rectangle(label, radius=label_radius, outline=LABEL_EDGE,
                        width=max(1, round(P(0.009))))

    # --- cream emblem ------------------------------------------------------
    cx = (label[0] + label[2]) / 2
    label_h = label[3] - label[1]
    has_bar = size >= 40
    # keep the emblem comfortably inside the label: 74% of its height, and never
    # smaller than ~5 output pixels, otherwise it collapses to a 2x2 dot
    emblem_h = max(label_h * (0.66 if has_bar else 0.80), P(0.150))
    emblem_h = min(emblem_h, label_h * 0.80)
    emblem_cy = label[1] + label_h * (0.335 if has_bar else 0.50)
    outer = emblem_h / 2
    if size >= 40:
        d.polygon(_star_points(cx, emblem_cy, outer, outer * 0.40, 5), fill=CREAM)
    elif size >= 32:
        d.polygon(_star_points(cx, emblem_cy, outer, outer * 0.44, 4), fill=CREAM)
    else:
        # 20-24 px: a star is 3-4 px across and its thin arms dissolve into the
        # red, leaving a mushy dot. A solid sticker block survives the downscale.
        hw, hh = max(P(0.030), emblem_h * 0.52), emblem_h * 0.44
        d.rounded_rectangle((cx - hw, emblem_cy - hh, cx + hw, emblem_cy + hh),
                            radius=hh * 0.45, fill=CREAM)

    if has_bar:
        bar_w = label_h * 0.26
        bar_top = label[1] + label_h * 0.790
        bar_h = max(P(0.012), label_h * 0.075)
        d.rounded_rectangle((cx - bar_w, bar_top, cx + bar_w, bar_top + bar_h),
                            radius=bar_h / 2, fill=CREAM)

    # --- shell bevel + outline --------------------------------------------
    d.rounded_rectangle((body[0], body[1], body[2], body[1] + P(0.020)),
                        radius=body_radius, fill=EDGE_LIGHT)
    d.rounded_rectangle(body, radius=body_radius, outline=EDGE,
                        width=max(1, round(P(0.010))))

    return img.resize((size, size), Image.LANCZOS)


def dib_bytes(im: Image.Image) -> bytes:
    """Uncompressed 32bpp bottom-up DIB with a 1bpp AND mask (classic ICO entry)."""
    s = im.size[0]
    px = im.load()
    xor = bytearray()
    for y in range(s - 1, -1, -1):
        for x in range(s):
            r, g, b, a = px[x, y]
            xor += bytes((b, g, r, a))
    row = ((s + 31) // 32) * 4
    mask = bytearray()
    for y in range(s - 1, -1, -1):
        bits = bytearray(row)
        for x in range(s):
            if px[x, y][3] == 0:
                bits[x // 8] |= 0x80 >> (x % 8)
        mask += bits
    header = struct.pack("<IiiHHIIiiII", 40, s, s * 2, 1, 32, 0, len(xor) + len(mask), 0, 0, 0, 0)
    return header + bytes(xor) + bytes(mask)


def png_bytes(im: Image.Image) -> bytes:
    buf = io.BytesIO()
    im.save(buf, format="PNG", optimize=True)
    return buf.getvalue()


def write_ico(images: dict[int, Image.Image]) -> None:
    entries, payloads = [], []
    for size in SIZES:
        data = png_bytes(images[size]) if size >= 128 else dib_bytes(images[size])
        entries.append((size, len(data)))
        payloads.append(data)

    out = bytearray(struct.pack("<HHH", 0, 1, len(SIZES)))
    offset = 6 + 16 * len(SIZES)
    for (size, length), data in zip(entries, payloads):
        dim = 0 if size == 256 else size
        out += struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, length, offset)
        offset += len(data)
    for data in payloads:
        out += data
    ICO_PATH.write_bytes(bytes(out))


def main() -> int:
    images = {size: render(size) for size in SIZES}
    write_ico(images)
    print(f"wrote {ICO_PATH} ({ICO_PATH.stat().st_size} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
