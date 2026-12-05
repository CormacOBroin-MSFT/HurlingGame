"""Far main stand (+Y side): raking concrete bowl, seats, aisle stairs, rails, rear wall, press box and cantilever roof."""

import math

import numpy as np

import BuildStadiumConfig as C
import BuildStadiumGeo as G
import BuildStadiumParts as PT

PIXEL_FONT = {
    "A": ["01110", "10001", "10001", "11111", "10001", "10001", "10001"],
    "S": ["01111", "10000", "10000", "01110", "00001", "00001", "11110"],
    "H": ["10001", "10001", "10001", "11111", "10001", "10001", "10001"],
    "F": ["11111", "10000", "10000", "11110", "10000", "10000", "10000"],
    "I": ["11111", "00100", "00100", "00100", "00100", "00100", "11111"],
    "E": ["11111", "10000", "10000", "11110", "10000", "10000", "11111"],
    "L": ["10000", "10000", "10000", "10000", "10000", "10000", "11111"],
    "D": ["11110", "10001", "10001", "10001", "10001", "10001", "11110"],
}

# roof envelope (cm): towering two-tier GAA cantilever roof casting deep underside shadow
ROOF_TIP_Y, ROOF_ROOT_Y = 5500.0, 7250.0
ROOF_TOP = (1730.0, 2080.0)       # top-chord height at tip / root
ROOF_BOT = (1580.0, 1690.0)       # bottom-chord height at tip / root
TRUSS_X = [-7200.0 + 1200.0 * i for i in range(13)]
ROOF_X0, ROOF_X1 = -7370.0, 7370.0
PANELS = 8
UPPER_ROWS = 8
UPPER_GOING = 80.0
UPPER_RISE = 27.0


def seat_pattern():
    """Palette index per seat: 0 primary (teal), 1 secondary (gold), 2 tertiary (white); array [row][column]."""
    cols = C.FAR_BLOCKS * C.BLOCK_SEATS
    pattern = np.zeros((C.FAR_ROWS, cols), dtype=np.uint8)
    for block in range(3, 15):
        for row in (1, 13):
            pattern[row, block * C.BLOCK_SEATS:(block + 1) * C.BLOCK_SEATS] = 2
    for n, letter in enumerate("ASHFIELD"):
        block = 5 + n
        base = block * C.BLOCK_SEATS + 2
        glyph = PIXEL_FONT[letter]
        for gy, line in enumerate(glyph):
            row = 10 - gy
            for gx, ch in enumerate(line):
                if ch == "1":
                    pattern[row, base + 2 * gx:base + 2 * gx + 2] = 1
    return pattern


def roof_line(y, which):
    lo, hi = (ROOF_TOP if which == "top" else ROOF_BOT)
    return lo + (hi - lo) * (y - ROOF_TIP_Y) / (ROOF_ROOT_Y - ROOF_TIP_Y)


def build():
    Z = C.tread_heights()
    F, GO, ROWS = C.FAR_FRONT_Y, C.GOING, C.FAR_ROWS
    back_y = F + GO * ROWS + 300.0
    bowl = G.Geo("SM_Stadium_MainStand", seed=11)
    roof = G.Geo("SM_Stadium_MainStandRoof", seed=12)
    glass = G.Geo("SM_Stadium_MainStandGlass", seed=13)
    crowd_rows = []

    # ---- concrete blocks (seat terraces) and aisle stair flights ------------------------------------------------------
    pts = [(F, 0.0), (F, Z[0])]
    for r in range(1, ROWS + 1):
        pts.append((F + GO * r, Z[r - 1]))
        if r < ROWS:
            pts.append((F + GO * r, Z[r]))
    pts += [(back_y, Z[ROWS - 1]), (back_y, 0.0)]
    block_poly, block_wear = PT.chamfer_polygon(pts, 2.0)

    ap = [(F - 120, 0.0), (F - 120, 20.0), (F - 80, 20.0), (F - 80, 40.0), (F - 40, 40.0), (F - 40, 60.0), (F + 40, 60.0),
          (F + 40, Z[0]), (F + GO, Z[0])]
    for r in range(2, ROWS + 1):
        y = F + GO * (r - 1)
        zl = Z[r - 1] - (Z[r - 1] - Z[r - 2]) / 2.0
        ap += [(y, zl), (y + 40, zl), (y + 40, Z[r - 1]), (y + GO, Z[r - 1])]
    ap += [(back_y, Z[ROWS - 1]), (back_y, 0.0)]
    aisle_poly, aisle_wear = PT.chamfer_polygon(ap, 1.6)

    for k in range(C.FAR_BLOCKS):
        x0 = C.FAR_X0 + C.AISLE_W + k * C.MODULE_W
        bowl.extrude(block_poly, (x0, 0, 0), (0, 1, 0), (0, 0, 1), (1, 0, 0), C.BLOCK_SEATS * C.SEAT_PITCH,
                     PT.tread_or_wall, cap_mat="ConcreteWall", edge_wear=block_wear)
    for k in range(C.FAR_BLOCKS + 1):
        x0 = C.FAR_X0 + k * C.MODULE_W
        bowl.extrude(aisle_poly, (x0, 0, 0), (0, 1, 0), (0, 0, 1), (1, 0, 0), C.AISLE_W,
                     PT.tread_or_wall, cap_mat="ConcreteWall", edge_wear=aisle_wear)

    # end walls at both stand ends (rising cleanly to enclose both lower and upper tiers)
    uz0 = Z[ROWS - 1] + 315.0
    uz_top = uz0 + UPPER_RISE * (UPPER_ROWS - 1)
    top = [(F - 120, 0.0), (F - 120, 110.0), (F, 190.0), (F + GO * 8.5, Z[8] + 150.0),
           (F + GO * 8.5, uz0 + 120.0), (back_y + 120.0, uz_top + 480.0), (back_y + 120.0, 0.0)]
    wall_poly, wall_wear = PT.chamfer_polygon(top, 2.0)
    for x0 in (C.FAR_X0 - 30.0, C.FAR_X1):
        bowl.extrude(wall_poly, (x0, 0, 0), (0, 1, 0), (0, 0, 1), (1, 0, 0), 30.0, "ConcreteWall", edge_wear=wall_wear)

    # ---- recessed concrete vomitory entry bays along the lower tier --------------------------------------------------
    for vk in (2, 6, 11, 15):
        vx0 = C.FAR_X0 + C.AISLE_W + vk * C.MODULE_W + 170.0
        vx1 = vx0 + 360.0
        vy0, vy1 = F + GO * 2.0, F + GO * 5.2
        vz0 = Z[2]
        bowl.slab(vx0 - 24.0, vx0, vy0, vy1, vz0, vz0 + 225.0, "ConcreteWall", chamfer=1.2)
        bowl.slab(vx1, vx1 + 24.0, vy0, vy1, vz0, vz0 + 225.0, "ConcreteWall", chamfer=1.2)
        bowl.slab(vx0 - 26.0, vx1 + 26.0, vy0 - 15.0, vy1, vz0 + 225.0, vz0 + 252.0, "ConcreteWall", chamfer=1.5)
        bowl.slab(vx0, vx1, vy1 - 24.0, vy1, vz0, vz0 + 225.0, "SteelDark", chamfer=0.5, ao=0.25)

    # ---- upper tier cantilevered deck, fascia, aisle stairs and seats ------------------------------------------------
    uf = F + GO * 8.6
    uback = uf + UPPER_GOING * UPPER_ROWS + 260.0
    uz = [uz0 + UPPER_RISE * r for r in range(UPPER_ROWS)]
    upts = [(uf, uz0 - 82.0), (uf, uz0 + 96.0), (uf + 24.0, uz0 + 96.0), (uf + 24.0, uz0)]
    for r in range(1, UPPER_ROWS + 1):
        upts.append((uf + UPPER_GOING * r, uz[r - 1]))
        if r < UPPER_ROWS:
            upts.append((uf + UPPER_GOING * r, uz[r]))
    upts += [(uback, uz[-1]), (uback, uz0 - 82.0)]
    ublock_poly, ublock_wear = PT.chamfer_polygon(upts, 1.8)
    for k in range(C.FAR_BLOCKS):
        x0 = C.FAR_X0 + C.AISLE_W + k * C.MODULE_W
        bowl.extrude(ublock_poly, (x0, 0, 0), (0, 1, 0), (0, 0, 1), (1, 0, 0), C.BLOCK_SEATS * C.SEAT_PITCH,
                     PT.tread_or_wall, cap_mat="ConcreteWall", edge_wear=ublock_wear)
    for k in range(C.FAR_BLOCKS + 1):
        x0 = C.FAR_X0 + k * C.MODULE_W
        bowl.extrude(ublock_poly, (x0, 0, 0), (0, 1, 0), (0, 0, 1), (1, 0, 0), C.AISLE_W,
                     PT.tread_or_wall, cap_mat="ConcreteWall", edge_wear=ublock_wear)
    # Dark slate fascia band and underside soffit across the full upper deck overhang
    bowl.slab(C.FAR_X0 - 20.0, C.FAR_X1 + 20.0, uf - 18.0, uf + 4.0, uz0 - 88.0, uz0 + 18.0, "FasciaPaint", chamfer=1.5)
    bowl.slab(C.FAR_X0 - 20.0, C.FAR_X1 + 20.0, uf - 20.0, uf - 14.0, uz0 + 18.0, uz0 + 98.0, "ConcreteWall", chamfer=1.0)
    bowl.slab(C.FAR_X0 - 20.0, C.FAR_X1 + 20.0, uf, uback, uz0 - 90.0, uz0 - 80.0, "Soffit", chamfer=0.5, ao=0.35)
    bowl.tubes([[C.FAR_X0, uf - 8.0, uz0 + 114.0]], [[C.FAR_X1, uf - 8.0, uz0 + 114.0]], 2.4, "SteelRail", sides=8)
    # Subtle matte ribbon panels along the upper-tier fascia (matching broadcast stadium tier ribbons)
    for bay in range(24):
        rx0 = C.FAR_X0 + bay * ((C.FAR_X1 - C.FAR_X0) / 24.0) + 8.0
        rx1 = C.FAR_X0 + (bay + 1) * ((C.FAR_X1 - C.FAR_X0) / 24.0) - 8.0
        ry = uf - 19.0
        col = bay % C.ATLAS_COLS
        row = (bay // C.ATLAS_COLS) % C.ATLAS_ROWS
        cw, ch = C.ATLAS_CELL
        s = float(C.ATLAS_SIZE)
        u0, u1 = (col * cw + 6.0) / s, ((col + 1) * cw - 6.0) / s
        vlo, vhi = 1.0 - ((row + 1) * ch - 6.0) / s, 1.0 - (row * ch + 6.0) / s
        quad = np.array([[rx0, ry, uz0 - 62.0], [rx1, ry, uz0 - 62.0], [rx1, ry, uz0 - 4.0], [rx0, ry, uz0 - 4.0]])
        bowl.add(quad, np.array([[0, 1, 2], [0, 2, 3]]), "Hoarding",
                 uv0=np.array([[u0, vlo], [u1, vlo], [u1, vhi], [u0, vhi]]), dirt=0.25, ao=0.75)

    # ---- seats -------------------------------------------------------------------------------------------------------
    template = PT.seat_template()
    pattern = seat_pattern()
    offsets, uv1, var = [], [], []
    rng = bowl.rng
    for r in range(ROWS):
        y_origin = F + GO * (r + 1) - 3.0                 # rear base of the backrest, just in front of the next riser
        for k in range(C.FAR_BLOCKS):
            first = None
            for i in range(C.BLOCK_SEATS):
                x = C.seat_centre_x(k, i)
                col = k * C.BLOCK_SEATS + i
                offsets.append((x, y_origin, Z[r]))
                uv1.append(((col + 0.5) / C.PATTERN_W, (r + 0.5) / C.PATTERN_H))
                var.append(rng.random())
                if first is None:
                    first = (x, y_origin - 22.0, Z[r] + C.SEAT_H)
            crowd_rows.append(dict(stand="MainStand", row=r + 1, block=k, start=C.ue(first), direction=[1.0, 0.0, 0.0],
                                   count=C.BLOCK_SEATS, spacing=C.SEAT_PITCH, facing_yaw_degrees=90.0,
                                   seat_height_cm=round(Z[r] + C.SEAT_H, 2), floor_z_cm=round(Z[r], 2), kind="seat"))
    # Upper-tier seats and crowd rows
    for ur in range(UPPER_ROWS):
        y_origin = uf + UPPER_GOING * (ur + 1) - 3.0
        for k in range(C.FAR_BLOCKS):
            first = None
            for i in range(C.BLOCK_SEATS):
                x = C.seat_centre_x(k, i)
                offsets.append((x, y_origin, uz[ur]))
                uv1.append(((C.PATTERN_SWATCH_COL + 0.5) / C.PATTERN_W, 0.5 / C.PATTERN_H))
                var.append(rng.random())
                if first is None:
                    first = (x, y_origin - 22.0, uz[ur] + C.SEAT_H)
            crowd_rows.append(dict(stand="MainStand", row=ROWS + ur + 1, block=k, start=C.ue(first), direction=[1.0, 0.0, 0.0],
                                   count=C.BLOCK_SEATS, spacing=C.SEAT_PITCH, facing_yaw_degrees=90.0,
                                   seat_height_cm=round(uz[ur] + C.SEAT_H, 2), floor_z_cm=round(uz[ur], 2), kind="seat"))
    P, T, UV, smooth, tri_mat = template
    bowl.instances(P, T, UV, smooth, tri_mat, np.array(offsets), uv1=np.array(uv1), var=np.array(var), ao=0.9, dirt=0.05)

    # ---- front wall balustrade and aisle handrails --------------------------------------------------------------------
    rail_y = F + 14.0
    for k in range(C.FAR_BLOCKS):
        x0 = C.FAR_X0 + C.AISLE_W + k * C.MODULE_W
        x1 = x0 + C.BLOCK_SEATS * C.SEAT_PITCH
        post_x = np.linspace(x0 + 8, x1 - 8, 5)
        base = np.stack([post_x, np.full(5, rail_y), np.full(5, Z[0])], axis=1)
        bowl.tubes(base, base + [0, 0, 92], 2.1, "SteelRail", sides=8)
        for z, rad in ((92.0, 2.6), (60.0, 1.7), (28.0, 1.7)):
            bowl.tubes([[x0 + 4, rail_y, Z[0] + z]], [[x1 - 4, rail_y, Z[0] + z]], rad, "SteelRail", sides=8)
        bowl.slab(x0 + 2, x1 - 2, rail_y - 3, rail_y + 3, Z[0], Z[0] + 1.4, "SteelGalv", chamfer=0.3)

    nosings = [(F - 80, 20.0), (F - 40, 40.0), (F + 0, 60.0), (F + 40, Z[0])]
    for r in range(2, ROWS + 1):
        y = F + GO * (r - 1)
        zl = Z[r - 1] - (Z[r - 1] - Z[r - 2]) / 2.0
        nosings += [(y, zl), (y + 40, Z[r - 1])]
    nosings = np.array(nosings)
    for k in range(C.FAR_BLOCKS + 1):
        xc = C.FAR_X0 + k * C.MODULE_W + C.AISLE_W / 2.0
        line = np.stack([np.full(len(nosings), xc), nosings[:, 0], nosings[:, 1] + 98.0], axis=1)
        PT.poly_tube(bowl, line, 2.3, "SteelRail", sides=10)
        post_idx = np.arange(0, len(nosings), 2)
        pb = np.stack([np.full(len(post_idx), xc), nosings[post_idx, 0], nosings[post_idx, 1]], axis=1)
        bowl.tubes(pb, pb + [0, 0, 98.0], 2.2, "SteelRail", sides=8)
        if k in (0, C.FAR_BLOCKS):  # outer side rails on the end flights
            for sx in ((1 if k == 0 else -1) * (C.AISLE_W / 2.0 - 3.0),):
                side = np.stack([np.full(len(nosings), xc + sx), nosings[:, 0], nosings[:, 1] + 95.0], axis=1)
                PT.poly_tube(bowl, side, 2.0, "SteelRail", sides=8)

    # ---- rear wall, louvres, columns, back-stays --------------------------------------------------------------------
    wall_y0, wall_y1 = uback, uback + 60.0
    z_wall0, z_wall1 = Z[ROWS - 1], 1660.0
    bays = np.array(TRUSS_X)
    for i in range(len(bays) - 1):
        xa = bays[i] + 35.0 if i else C.FAR_X0 - 30.0
        xb = bays[i + 1] - 35.0 if i < len(bays) - 2 else C.FAR_X1 + 30.0
        bowl.slab(xa, xb, wall_y0, wall_y1, z_wall0, 1340.0, "Render", chamfer=1.0)
        bowl.slab(xa, xb, wall_y0 - 0.6, wall_y1, 1340.0, 1360.0, "ConcreteWall", chamfer=0.8)  # band course
        bowl.slab(xa, xb, wall_y0 - 2.0, wall_y1, 1360.0, z_wall1, "SteelDark", chamfer=0.8)  # louvre / ventilation zone
        for zl in np.arange(1372.0, z_wall1 - 6, 16.0):  # louvre blades
            bowl.boxes([[(xa + xb) / 2, wall_y0 - 6.0, zl]], [[xb - xa - 6, 9.0, 3.0]], "SteelDark", chamfer=0.0)
    col_depth = 90.0
    for x in bays:
        x_w = 62.0 if x not in (bays[0], bays[-1]) else 52.0
        bowl.slab(x - x_w / 2, x + x_w / 2, wall_y1, wall_y1 + col_depth, 0.0, 2080.0, "SteelDark", chamfer=1.2)
        bowl.slab(x - x_w / 2 - 12, x + x_w / 2 + 12, wall_y1 - 6, wall_y1 + col_depth + 12, 0.0, 20.0, "ConcreteWall", chamfer=1.0)
    # tubular back-stays from each column head to a foundation
    for x in bays:
        head = np.array([x, wall_y1 + col_depth + 10.0, 2030.0])
        foot = np.array([x, wall_y1 + col_depth + 1150.0, 25.0])
        roof.beams([head], [foot], 24.0, 24.0, "SteelDark", up=(1, 0, 0))
        roof.slab(x - 90, x + 90, foot[1] - 120, foot[1] + 160, 0.0, 28.0, "ConcreteWall", chamfer=1.0)

    # ---- press / commentary box (tucked cleanly under the upper canopy) ---------------------------------------------
    bx0, bx1 = -1600.0, 1600.0
    by0, by1 = uback - 440.0, uback
    bz0 = uz[-1] + 225.0
    roof_mats = ("SteelDark", "SteelDark")
    bowl.slab(bx0, bx1, by0, by1, bz0 - 28.0, bz0, "SteelDark", chamfer=1.5)       # floor slab
    bowl.slab(bx0, bx1, by0, by1, bz0 - 30.0, bz0 - 28.0, "SteelDark", chamfer=0.0)
    bowl.slab(bx0 - 12, bx1 + 12, by0 - 12, by1, bz0 + 265.0, bz0 + 290.0, "SteelDark", chamfer=2.0)  # roof slab
    bowl.slab(bx0 - 14, bx1 + 14, by0 - 26, by0 - 10, bz0 + 266.0, bz0 + 292.0, "SteelDark", chamfer=1.5)  # parapet / fascia
    mullions = np.linspace(bx0, bx1, 21)
    for x in mullions:
        bowl.slab(x - 3.0, x + 3.0, by0 - 3.0, by0 + 5.0, bz0, bz0 + 266.0, "SteelDark", chamfer=0.6)
    bowl.slab(bx0, bx1, by0 - 3.0, by0 + 5.0, bz0, bz0 + 12.0, "SteelDark", chamfer=0.8)       # sill
    bowl.slab(bx0, bx1, by0 - 3.0, by0 + 5.0, bz0 + 256.0, bz0 + 266.0, "SteelDark", chamfer=0.8)  # head
    for sx in (bx0, bx1):
        bowl.slab(sx - 3, sx + 3, by0 - 3.0, by1, bz0, bz0 + 266.0, "SteelDark", chamfer=0.6)
    glass.quad((bx0, by0 + 1.0, bz0 + 12.0), (bx1, by0 + 1.0, bz0 + 12.0), (bx1, by0 + 1.0, bz0 + 256.0),
               (bx0, by0 + 1.0, bz0 + 256.0), "Glass")
    glass.quad((bx0, by0 + 1.0, bz0 + 12.0), (bx0, by0 + 1.0, bz0 + 256.0), (bx1, by0 + 1.0, bz0 + 256.0),
               (bx1, by0 + 1.0, bz0 + 12.0), "Glass")
    hanger_x = np.linspace(bx0 + 150, bx1 - 150, 6)
    for x in hanger_x:
        hy = by0 + 40.0
        bowl.tubes([[x, hy, bz0 + 290.0]], [[x, hy, roof_line(hy, "bot") - 8.0]], 2.5, "SteelGalv", sides=8)

    # ---- roof: dark steel trusses, purlins, dark underside soffit, slate fascia -------------------------------------
    ys = np.linspace(ROOF_TIP_Y, ROOF_ROOT_Y, PANELS + 1)
    zt = np.array([roof_line(y, "top") for y in ys])
    zb = np.array([roof_line(y, "bot") for y in ys])
    for x in TRUSS_X:
        top_p = np.stack([np.full(PANELS + 1, x), ys, zt], axis=1)
        bot_p = np.stack([np.full(PANELS + 1, x), ys, zb], axis=1)
        roof.beams(top_p[:-1], top_p[1:], 17.0, 26.0, "SteelDark")
        roof.beams(bot_p[:-1], bot_p[1:], 17.0, 22.0, "SteelDark")
        roof.beams(top_p, bot_p, 12.0, 12.0, "SteelDark")
        diag_a = [(top_p[i], bot_p[i + 1]) if i % 2 == 0 else (bot_p[i], top_p[i + 1]) for i in range(PANELS)]
        roof.beams([a for a, _ in diag_a], [b for _, b in diag_a], 12.0, 12.0, "SteelDark")
        # base plates and knee gusset at the column
        roof.slab(x - 17, x + 17, ROOF_ROOT_Y - 10, ROOF_ROOT_Y + 55, zt[-1] - 18, zt[-1] + 8, "SteelGalv", chamfer=0.6)
    # longitudinal ties and purlins
    for i in range(1, PANELS + 1):
        roof.beams([[ROOF_X0 + 20, ys[i], zb[i]]], [[ROOF_X1 - 20, ys[i], zb[i]]], 14.0, 14.0, "SteelDark")
    purlin_y = np.linspace(ROOF_TIP_Y + 20, ROOF_ROOT_Y + 160, 14)
    pz = np.array([roof_line(y, "top") + 21.0 for y in purlin_y])
    for y, z in zip(purlin_y, pz):
        roof.beams([[ROOF_X0, y, z]], [[ROOF_X1, y, z]], 8.0, 15.0, "SteelDark", up=(0, 0, 1))
    # plan bracing (tubes) in the end bays and at mid roof
    for ia, ib in ((0, 1), (11, 12)):
        for yi in (2, 5):
            roof.tubes([[TRUSS_X[ia], ys[yi], zb[yi] - 4]], [[TRUSS_X[ib], ys[yi + 2], zb[yi + 2] - 4]], 3.2, "SteelGalv", sides=8)
            roof.tubes([[TRUSS_X[ib], ys[yi], zb[yi] - 4]], [[TRUSS_X[ia], ys[yi + 2], zb[yi + 2] - 4]], 3.2, "SteelGalv", sides=8)

    # roof sheeting plane (flat sheets; the corrugation comes from the material), with translucent strips in the glass mesh
    y_a, y_b = ROOF_TIP_Y - 55.0, ROOF_ROOT_Y + 220.0
    za, zb2 = roof_line(y_a, "top") + 34.0, roof_line(y_b, "top") + 34.0
    strip_w = 110.0
    strips = []
    for bay in range(12):
        cx = TRUSS_X[bay] + 600.0
        if bay % 2 == 0:
            strips.append((cx - strip_w / 2, cx + strip_w / 2))
    edges = [ROOF_X0] + [v for s in strips for v in s] + [ROOF_X1]
    for j in range(0, len(edges), 2):
        xa, xb = edges[j], edges[j + 1]
        _roof_sheet(roof, xa, xb, y_a, y_b, za, zb2, 3.0, "RoofSheet")
    for xa, xb in strips:
        _roof_sheet(glass, xa, xb, y_a, y_b, za + 0.6, zb2 + 0.6, 2.0, "RoofLight")
        for xr in (xa, xb):  # rails either side of the translucent strip
            roof.beams([[xr, y_a, za + 1.5]], [[xr, y_b, zb2 + 1.5]], 4.0, 4.0, "SteelGalv")

    # leading-edge fascia with gutter, end fascias
    tip_z = roof_line(ROOF_TIP_Y, "top")
    fascia = [(ROOF_TIP_Y - 62.0, tip_z - 118.0), (ROOF_TIP_Y - 62.0, tip_z + 52.0), (ROOF_TIP_Y - 38.0, tip_z + 68.0),
              (ROOF_TIP_Y + 80.0, tip_z + 82.0), (ROOF_TIP_Y + 80.0, tip_z + 40.0), (ROOF_TIP_Y - 30.0, tip_z + 26.0),
              (ROOF_TIP_Y - 30.0, tip_z - 100.0)]
    fpoly, fwear = PT.chamfer_polygon(fascia, 3.0)
    roof.extrude(fpoly, (ROOF_X0 - 20.0, 0, 0), (0, 1, 0), (0, 0, 1), (1, 0, 0), ROOF_X1 - ROOF_X0 + 40.0, "FasciaPaint",
                 edge_wear=fwear, dirt=0.0)
    # club name in raised letters on the fascia, facing the pitch
    letters, letter_tris = G.text_arrays(C.CLUB, 112.0, 5.0, 2.6)
    letters = letters + np.array([0.0, ROOF_TIP_Y - 62.0 - 2.5, tip_z - 33.0])
    roof.add(letters, letter_tris, "SignGold", dirt=0.0)
    # end verge flashings
    for x in (ROOF_X0 - 20.0, ROOF_X1 + 20.0):
        side = [(ROOF_TIP_Y - 62.0, roof_line(ROOF_TIP_Y, "top") - 118.0), (y_b, roof_line(y_b, "top") - 12.0),
                (y_b, roof_line(y_b, "top") + 44.0), (ROOF_TIP_Y - 62.0, roof_line(ROOF_TIP_Y, "top") + 52.0)]
        roof.extrude(np.array(side), (x - 3.0, 0, 0), (0, 1, 0), (0, 0, 1), (1, 0, 0), 6.0, "FasciaPaint", dirt=0.0)
    return dict(bowl=bowl, roof=roof, glass=glass, crowd_rows=crowd_rows, treads=Z, pattern=pattern,
                seat_origin=np.array(offsets))


def _roof_sheet(geo, xa, xb, y_a, y_b, za, zb, thickness, mat):
    """A flat, double-sided roof plate of the given thickness between two x stations."""
    p = np.array([[xa, y_a, za], [xb, y_a, za], [xb, y_b, zb], [xa, y_b, zb]])
    n = G.unit(np.cross(p[1] - p[0], p[3] - p[0]))
    lower = p - n * thickness
    upper = p
    uv_top = np.stack([upper[:, 0] * 0.01, upper[:, 1] * 0.01 * 1.02], axis=1)
    geo.add(upper, np.array([[0, 1, 2], [0, 2, 3]]), mat, uv0=uv_top, dirt=0.15, ao=1.0)
    geo.add(lower, np.array([[0, 2, 1], [0, 3, 2]]), "Soffit", uv0=uv_top, dirt=0.20, ao=0.35)
    for a, b in [(0, 1), (1, 2), (2, 3), (3, 0)]:
        q = np.array([upper[a], lower[a], lower[b], upper[b]])  # outward for the counter-clockwise plan outline
        geo.add(q, np.array([[0, 1, 2], [0, 2, 3]]), mat, dirt=0.0)
