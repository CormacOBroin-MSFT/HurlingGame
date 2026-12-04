"""Layout of the shared 4096 x 4096 crowd atlas: every UV island of every spectator part has a fixed rectangle here.

Islands are painted by BuildCrowdPaint.py and addressed from the garment builders through ``uv(island, u, v)`` where
``u, v`` are normalised island coordinates (v points up; values slightly outside [0, 1] fall in the padding, which the
painters fill with the pattern's continuation so bilinear filtering and mip-mapping never leak neighbouring islands).
Densities are chosen for an adult at about 6.4-8 texels per centimetre.
"""

SIZE = 4096
PAD = 32


class Island:
    def __init__(self, name, x, y, w, h, pad=PAD, wrap_u=False):
        self.name, self.x, self.y, self.w, self.h, self.pad, self.wrap_u = name, x, y, w, h, pad, wrap_u

    @property
    def inner(self):
        return self.x + self.pad, self.y + self.pad, self.w - 2 * self.pad, self.h - 2 * self.pad

    def uv(self, u, v):
        """Atlas UV (origin bottom-left) for normalised island coordinates."""
        ix, iy, iw, ih = self.inner
        return (ix + u * iw) / SIZE, 1.0 - (iy + (1.0 - v) * ih) / SIZE

    def pixel_rect(self):
        return self.x, self.y, self.w, self.h


ISLANDS = {}


def add(name, x, y, w, h, pad=PAD, wrap_u=False):
    ISLANDS[name] = Island(name, x, y, w, h, pad, wrap_u)
    return ISLANDS[name]


def slot(col, row):
    return col * 1024, row * 1024


# Row 0: heads (8 x 512), eyes + hands + exposed skin, hair
for i, name in enumerate(("head_man_a", "head_man_b", "head_man_old", "head_woman_a",
                          "head_woman_b", "head_woman_old", "head_teen", "head_child")):
    add(name, (i % 4) * 512, (i // 4) * 512, 512, 512, pad=24, wrap_u=True)
x0, y0 = slot(2, 0)
for i in range(8):
    add(f"eye_{i}", x0 + i * 128, y0, 128, 128, pad=8)
add("hand", x0, y0 + 128, 512, 512, pad=16)
add("forearm", x0 + 512, y0 + 128, 256, 320, pad=24, wrap_u=True)
add("calf_skin", x0 + 768, y0 + 128, 256, 448, pad=24, wrap_u=True)
x0, y0 = slot(3, 0)
add("hair_cap", x0, y0, 512, 512, pad=24, wrap_u=True)
add("hair_long", x0 + 512, y0, 512, 1024, pad=24, wrap_u=True)
add("hair_misc", x0, y0 + 512, 512, 512, pad=24)

# Row 1: upper garments, 1024 x 1024 each. Densities ~6.4 texels/cm; torso circumference ~100 cm, sleeve ~30 cm.
JACKET_LAYOUT = (("torso", 0, 0, 704, 448, True), ("sleeve", 704, 0, 288, 448, True),
                 ("collar", 0, 448, 384, 160, True), ("hood", 384, 448, 448, 320, True),
                 ("detail", 0, 608, 384, 416, False), ("pocket", 832, 448, 192, 192, False),
                 ("trim", 832, 640, 192, 384, False))
for col, style in enumerate(("puffer", "parka", "hoodie", "jersey")):
    x0, y0 = slot(col, 1)
    for part, dx, dy, w, h, wrap in JACKET_LAYOUT:
        add(f"{style}.{part}", x0 + dx, y0 + dy, w, h, wrap_u=wrap)

# Row 2: lower garments, coats, footwear and accessories, hats
x0, y0 = slot(0, 2)
add("jeans.hips", x0, y0, 704, 288, wrap_u=True)
add("jeans.leg", x0 + 704, y0, 288, 640, wrap_u=True)
add("jeans.detail", x0, y0 + 288, 704, 352)
add("chinos.hips", x0, y0 + 640, 704, 288, wrap_u=True)
add("chinos.leg", x0 + 704, y0 + 640, 288, 384, wrap_u=True)
x0, y0 = slot(1, 2)
for part, dx, dy, w, h, wrap in JACKET_LAYOUT:
    add(f"coat.{part}", x0 + dx, y0 + dy, w, h, wrap_u=wrap)
x0, y0 = slot(2, 2)
add("shoe_trainer", x0, y0, 320, 320, wrap_u=True)
add("shoe_boot", x0 + 320, y0, 320, 320, wrap_u=True)
add("shoe_brogue", x0 + 640, y0, 320, 320, wrap_u=True)
add("glasses", x0, y0 + 320, 512, 128)
add("shoe_sole", x0 + 512, y0 + 320, 512, 128)
add("bag", x0, y0 + 448, 512, 512)
add("bag_strap", x0 + 512, y0 + 448, 512, 256)
add("misc", x0 + 512, y0 + 704, 512, 256)
x0, y0 = slot(3, 2)
add("beanie", x0, y0, 512, 384, wrap_u=True)
add("flatcap", x0 + 512, y0, 512, 384, wrap_u=True)
add("basecap", x0, y0 + 384, 512, 384, wrap_u=True)
add("hat_misc", x0 + 512, y0 + 384, 512, 384)
add("pompom", x0, y0 + 768, 256, 256)
add("peak", x0 + 256, y0 + 768, 256, 256)

# Row 3: scarves, gloves and the second jersey slot, P2 props
x0, y0 = slot(0, 3)
add("scarf", x0, y0, 1024, 256)
add("scarf_end", x0, y0 + 256, 512, 512)
add("glove", x0 + 512, y0 + 256, 512, 256)
add("track.torso", x0 + 512, y0 + 512, 512, 256, wrap_u=True)
add("track.sleeve", x0, y0 + 768, 256, 256, wrap_u=True)
add("track.leg", x0 + 256, y0 + 768, 256, 256, wrap_u=True)
x0, y0 = slot(1, 3)
for part, dx, dy, w, h, wrap in JACKET_LAYOUT[:4]:
    add(f"jersey2.{part}", x0 + dx, y0 + dy, w, h, wrap_u=wrap)
add("jersey2.detail", x0, y0 + 608, 384, 416)
x0, y0 = slot(2, 3)
add("props", x0, y0, 1024, 1024)
x0, y0 = slot(3, 3)
add("reserved", x0, y0, 1024, 1024)


def island(name):
    return ISLANDS[name]


def overlaps():
    """Pairs of overlapping islands (a layout bug), for the build self-check."""
    items = list(ISLANDS.values())
    bad = []
    for i, a in enumerate(items):
        for b in items[i + 1:]:
            if a.x < b.x + b.w and b.x < a.x + a.w and a.y < b.y + b.h and b.y < a.y + a.h:
                bad.append((a.name, b.name))
        if a.x + a.w > SIZE or a.y + a.h > SIZE:
            bad.append((a.name, "outside atlas"))
    return bad
