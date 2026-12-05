"""Perimeter: kerb, tarmac walkway, LED-style hoardings on steel frames, dugouts, officials' table, camera platforms."""

import math

import numpy as np

import BuildStadiumConfig as C
import BuildStadiumGeo as G
import BuildStadiumParts as PT

UP = np.array([0.0, 0.0, 1.0])


def atlas_rect(design):
    col, row = design % C.ATLAS_COLS, design // C.ATLAS_COLS
    cw, ch = C.ATLAS_CELL
    s = float(C.ATLAS_SIZE)
    inset = 3.0
    return ((col * cw + inset) / s, ((col + 1) * cw - inset) / s,
            1.0 - ((row + 1) * ch - inset) / s, 1.0 - (row * ch + inset) / s)


def design_sequence(count, rng):
    seq = []
    for _ in range(count):
        while True:
            d = int(rng.integers(0, C.HOARD_DESIGNS))
            if d not in seq[-4:]:
                break
        seq.append(d)
    return seq


def board_line(per, start, end, toward, count, rng, skip=()):
    """Hoarding boards along start->end (plan points at the board face); *toward* points from the boards to the pitch.

    Each board is one box whose pitch-facing face carries the design-atlas art directly (no separate screen quad), so there
    are no coplanar layers to z-fight once Nanite quantises vertex positions.
    """
    start, end = np.asarray(start, dtype=np.float64), np.asarray(end, dtype=np.float64)
    toward3 = np.array([toward[0], toward[1], 0.0])
    along = (end - start) / np.linalg.norm(end - start)
    right = np.cross(-toward3, UP)
    designs = design_sequence(count, rng)
    length = np.linalg.norm(end - start) / count
    depth, h, raise_ = C.HOARD_DEPTH, C.HOARD_H, C.HOARD_RAISE
    axis_x = abs(along[0]) > 0.5
    face_index = {(-1, 0): 0, (1, 0): 1, (0, -1): 2, (0, 1): 3}[(int(toward[0]), int(toward[1]))]
    centers, sizes, rects, live = [], [], [], []
    for i in range(count):
        if i in skip:
            continue
        c0 = start + (end - start) * ((i + 0.5) / count)
        c3 = np.array([c0[0], c0[1], 0.0])
        gap = 0.8
        centers.append(c3 + (-toward3) * (depth / 2.0) + [0, 0, raise_ + h / 2])
        sizes.append((length - 2 * gap, depth, h) if axis_x else (depth, length - 2 * gap, h))
        rects.append(atlas_rect(designs[i]))
        live.append(i)
    centers, sizes = np.array(centers), np.array(sizes)
    n = len(centers)
    P, T, _ = G._box_arrays(centers, sizes, np.zeros(n), 0.0)       # 24 vertices and 12 triangles per box
    uv = G.box_uv(P, T)
    mat = np.full(len(T), per.slot("SteelDark"), dtype=np.int32)
    hoard = per.slot("Hoarding")
    for k in range(n):
        t0, v0 = k * 12 + 2 * face_index, k * 24 + 4 * face_index
        mat[t0:t0 + 2] = hoard
        u0, u1, vlo, vhi = rects[k]
        for j in range(4):
            rel = P[v0 + j] - centers[k]
            uv[v0 + j] = (u1 if rel @ right > 0 else u0, vhi if rel[2] > 0 else vlo)
    per.add(P, T, mat, uv0=uv, dirt=0.18, ao=1.0)
    # legs at every joint, with foot plates; kick plate along the base
    joints = [start + (end - start) * (i / count) for i in range(count + 1)]
    for p in joints:
        p3 = np.array([p[0], p[1], 0.0])
        back = p3 + (-toward3) * (depth + 3.0)
        top = back + [0, 0, raise_ + h - 16.0]
        foot = p3 + (-toward3) * (depth + 78.0) + [0, 0, 3.0]
        per.tubes([top], [foot], 2.4, "SteelGalv", sides=8)
        per.tubes([(top + foot) / 2.0], [back + [0, 0, 10.0]], 1.6, "SteelGalv", sides=6)
        per.boxes([foot + [0, 0, -2.0]], [(22.0, 30.0, 1.4) if axis_x else (30.0, 22.0, 1.4)], "SteelGalv", chamfer=0.3)
    kick_c = (start + end) / 2.0
    ln = np.linalg.norm(end - start)
    ksz = (ln, 4.0, raise_ - 1.0) if axis_x else (4.0, ln, raise_ - 1.0)
    per.boxes([np.array([kick_c[0], kick_c[1], 0.0]) + (-toward3) * 6.0 + [0, 0, (raise_ - 1.0) / 2]], [ksz], "SteelDark", chamfer=0.4,
              dirt=0.6)
    return designs


def build(seed=21):
    per = G.Geo("SM_Stadium_Perimeter", seed=seed)
    glass = G.Geo("SM_Stadium_PerimeterGlass", seed=seed + 1)
    rng = per.rng
    info = {}
    X0, X1 = C.HOARD_X, C.HOARD_X
    HY, HX = C.HOARD_Y, C.HOARD_X

    # ---- tarmac bands, kerbs ------------------------------------------------------------------------------------------
    outer_x, outer_y = C.END_FRONT_X, abs(C.FAR_FRONT_Y)
    for sign in (1, -1):
        y0, y1 = (C.KERB_Y1, outer_y) if sign > 0 else (-outer_y, -C.KERB_Y1)
        per.slab(-outer_x, outer_x, y0, y1, -3.0, C.WALK_Z, "Tarmac", chamfer=0.0, dirt=0.0)
        kc = (C.KERB_Y0, C.KERB_Y1) if sign > 0 else (-C.KERB_Y1, -C.KERB_Y0)
        per.slab(-C.KERB_X1, C.KERB_X1, kc[0], kc[1], -3.0, C.KERB_Z, "ConcreteWall", chamfer=0.7, dirt=0.35)
        x0, x1 = (C.KERB_X1, outer_x) if sign > 0 else (-outer_x, -C.KERB_X1)
        per.slab(x0, x1, -C.KERB_Y1, C.KERB_Y1, -3.0, C.WALK_Z, "Tarmac", chamfer=0.0, dirt=0.0)
        kx = (C.KERB_X0, C.KERB_X1) if sign > 0 else (-C.KERB_X1, -C.KERB_X0)
        per.slab(kx[0], kx[1], -C.KERB_Y1, C.KERB_Y1, -3.0, C.KERB_Z, "ConcreteWall", chamfer=0.7, dirt=0.35)

    # expansion joints (dark sealant) across the bands, and a longitudinal saw-cut
    jz = C.WALK_Z + 0.05
    for sign in (1, -1):
        ya, yb = (C.KERB_Y1, outer_y) if sign > 0 else (-outer_y, -C.KERB_Y1)
        for x in np.arange(-8400.0, 8401.0, 400.0):
            per.quad((x - 0.8, ya, jz), (x + 0.8, ya, jz), (x + 0.8, yb, jz), (x - 0.8, yb, jz), "SteelDark", dirt=0.2, ao=0.5)
        per.quad((-8500, sign * 5200 - 0.8, jz), (8500, sign * 5200 - 0.8, jz), (8500, sign * 5200 + 0.8, jz), (-8500, sign * 5200 + 0.8, jz),
                 "SteelDark", dirt=0.2, ao=0.5)
    for sign in (1, -1):
        xa, xb = (C.KERB_X1, outer_x) if sign > 0 else (-outer_x, -C.KERB_X1)
        for y in np.arange(-4400.0, 4401.0, 400.0):
            per.quad((xa, y - 0.8, jz), (xb, y - 0.8, jz), (xb, y + 0.8, jz), (xa, y + 0.8, jz), "SteelDark", dirt=0.2, ao=0.5)

    # painted media line along the long sides (white, 10 cm), worn by the Marking material
    mz = C.WALK_Z + 0.12
    for sign in (1, -1):
        y = sign * 4850.0
        per.quad((-7900, y - 5, mz), (7900, y - 5, mz), (7900, y + 5, mz), (-7900, y + 5, mz), "Marking", dirt=0.0, ao=1.0,
                 uv0=np.array([[-79, -0.05], [79, -0.05], [79, 0.05], [-79, 0.05]]))

    # ---- hoardings -----------------------------------------------------------------------------------------------------
    designs = {}
    designs["far"] = board_line(per, (-HX, HY), (HX, HY), (0, -1), 51, rng)
    designs["near"] = board_line(per, (HX, -HY), (-HX, -HY), (0, 1), 51, rng)
    designs["right"] = board_line(per, (HX, HY), (HX, -HY), (-1, 0), 32, rng)
    designs["left"] = board_line(per, (-HX, -HY), (-HX, HY), (1, 0), 32, rng)
    for cx, cy in ((HX, HY), (-HX, HY), (HX, -HY), (-HX, -HY)):
        per.boxes([(cx + math.copysign(8, cx), cy + math.copysign(8, cy), 56.0)], [(14.0, 14.0, 112.0)], "SteelDark", chamfer=1.0)
    info["hoarding_designs"] = designs

    # sockets for the ball-stop net poles at the end lines (the net frame is built by the pitch kit; see layout.json)
    info["ballstop_pole_sockets"] = []
    for sx in (-1, 1):
        for sy in (-1, 1):
            x, y = sx * C.BALLSTOP_X, sy * 1230.0
            per.slab(x - 32.0, x + 32.0, y - 32.0, y + 32.0, 0.0, 1.8, "ConcreteWall", chamfer=0.5, dirt=0.3)
            per.slab(x - 15.0, x + 15.0, y - 15.0, y + 15.0, 1.8, 3.4, "SteelGalv", chamfer=0.4, dirt=0.2)
            for bx in (-10.5, 10.5):
                for by in (-10.5, 10.5):
                    per.tubes([(x + bx, y + by, 3.4)], [(x + bx, y + by, 5.6)], 1.3, "SteelGalv", sides=6)
            info["ballstop_pole_sockets"].append(C.ue((x, y, 3.4)))

    # ---- dugouts and officials' table (far side) ------------------------------------------------------------------------
    for x0, x1 in ((-1500.0, -900.0), (900.0, 1500.0)):
        _dugout(per, glass, x0, x1, 4925.0, HY - 14.0)
    _official_table(per, 0.0, 4955.0)
    # camera platforms: low photographer podia
    for x, y in ((-4600.0, 4905.0), (4600.0, 4905.0)):
        _platform(per, x, y, 220.0, 150.0, 46.0, face=-1)
    for y in (-1500.0, 1700.0):
        _platform(per, HX - 130.0, y, 150.0, 220.0, 46.0, face=-1, axis="y")
        _platform(per, -HX + 130.0, y, 150.0, 220.0, 46.0, face=1, axis="y")

    # ---- concrete perimeter corner walls enclosing the bowl gaps behind the floodlights -----------------------------
    for sx in (-1.0, 1.0):
        for sy in (-1.0, 1.0):
            # Wall segment running along X from stand end (7280) out to end-terrace back corner (9900)
            wx0, wx1 = (7280.0, 9950.0) if sx > 0 else (-9950.0, -7280.0)
            wy = sy * 5480.0
            per.slab(wx0, wx1, wy - 20.0, wy + 20.0, 0.0, 460.0, "ConcreteWall", chamfer=1.5, dirt=0.7)
            per.slab(wx0 - 8.0, wx1 + 8.0, wy - 26.0, wy + 26.0, 460.0, 482.0, "ConcreteWall", chamfer=1.0, dirt=0.2)
            # Wall segment running along Y at X = +/-8520 closing the flank to the corner wall
            for px in np.linspace(wx0 + 240.0, wx1 - 240.0, 7):
                per.slab(px - 26.0, px + 26.0, wy - 32.0, wy + 32.0, 0.0, 468.0, "ConcreteWall", chamfer=1.2, dirt=0.6)
            # Corner concourse tarmac apron extending cleanly to the corner wall
            cy0, cy1 = (4750.0, 5500.0) if sy > 0 else (-5500.0, -4750.0)
            per.slab(wx0, wx1, cy0, cy1, -3.0, C.WALK_Z, "Tarmac", chamfer=0.0, dirt=0.0)
    return dict(per=per, glass=glass, info=info)


def _dugout(per, glass, x0, x1, y_front, y_back):
    L = x1 - x0
    z_floor = 8.0
    per.slab(x0, x1, y_front, y_back, C.WALK_Z, z_floor, "ConcreteWall", chamfer=1.0, dirt=0.3)
    posts_x = np.linspace(x0 + 5, x1 - 5, 4)
    front = np.stack([posts_x, np.full(4, y_front + 6.0), np.full(4, z_floor)], axis=1)
    rear = np.stack([posts_x, np.full(4, y_back - 6.0), np.full(4, z_floor)], axis=1)
    per.tubes(front, front + [0, 0, 232.0 - z_floor], 3.4, "SteelDark", sides=10)
    per.tubes(rear, rear + [0, 0, 210.0 - z_floor], 3.4, "SteelDark", sides=10)
    per.beams([[x0, y_front + 6.0, 232.0]], [[x1, y_front + 6.0, 232.0]], 7.0, 9.0, "SteelDark")
    per.beams([[x0, y_back - 6.0, 210.0]], [[x1, y_back - 6.0, 210.0]], 7.0, 9.0, "SteelDark")
    for x in posts_x:
        per.beams([[x, y_front + 6.0, 232.0]], [[x, y_back - 6.0, 210.0]], 5.0, 7.0, "SteelDark")
    # arched polycarbonate canopy
    s = np.linspace(0, 1, 9)
    yy = y_front - 14.0 + s * (y_back - y_front + 18.0)
    zz = 233.0 + (211.0 - 233.0) * s + 16.0 * np.sin(math.pi * s)
    X, Y = np.meshgrid([x0 - 8.0, x1 + 8.0], yy, indexing="ij")
    Z = np.stack([zz, zz])
    glass.grid(X, Y, Z, "Glass", smooth=True, flip=True, dirt=0.0, uv0=np.stack([X.ravel() * 0.01, Y.ravel() * 0.01], 1))
    glass.grid(X, Y, Z, "Glass", smooth=True, flip=False, dirt=0.0, uv0=np.stack([X.ravel() * 0.01, Y.ravel() * 0.01], 1))
    # end panels and back panel, lower solid skirt
    for x in (x0 + 1.0, x1 - 1.0):
        glass.quad((x, y_front + 4.0, z_floor + 20.0), (x, y_back - 4.0, z_floor + 20.0), (x, y_back - 4.0, 205.0), (x, y_front + 4.0, 232.0 - 0.0), "Glass")
        glass.quad((x, y_front + 4.0, z_floor + 20.0), (x, y_front + 4.0, 232.0), (x, y_back - 4.0, 205.0), (x, y_back - 4.0, z_floor + 20.0), "Glass")
    per.slab(x0, x1, y_back - 8.0, y_back - 4.0, z_floor, z_floor + 95.0, "SteelDark", chamfer=0.8, dirt=0.3)
    per.slab(x0, x1, y_front + 2.0, y_front + 6.0, z_floor + 0.0, z_floor + 22.0, "SteelDark", chamfer=0.8)
    # bench seats (same moulded shell as the stands), facing the pitch (-Y)
    P, T, UV, smooth, tri_mat = PT.seat_template()
    seats = int(L // 60)
    xs = x0 + (L - (seats - 1) * 60.0) / 2.0 + 60.0 * np.arange(seats)
    offs = np.stack([xs, np.full(seats, y_back - 18.0), np.full(seats, z_floor)], axis=1)
    swatch = ((C.PATTERN_SWATCH_COL + 2 + 0.5) / C.PATTERN_W, 0.5 / C.PATTERN_H)  # tertiary (white) swatch
    per.instances(P, T, UV, smooth, tri_mat, offs, uv1=np.tile(swatch, (seats, 1)), var=np.zeros(seats) + 0.5, ao=0.9, dirt=0.05)
    # painted team-area box on the tarmac in front of the dugout
    mz = C.WALK_Z + 0.12
    for xa, xb, ya, yb in ((x0 - 60, x1 + 60, y_front - 220, y_front - 215), (x0 - 60, x0 - 55, y_front - 220, y_front),
                           (x1 + 55, x1 + 60, y_front - 220, y_front)):
        per.quad((xa, ya, mz), (xb, ya, mz), (xb, yb, mz), (xa, yb, mz), "Marking", dirt=0.0,
                 uv0=np.array([[xa, ya], [xb, ya], [xb, yb], [xa, yb]]) * 0.01)


def _official_table(per, xc, y):
    top_z = 76.0
    per.boxes([(xc, y, top_z - 1.5)], [(220.0, 70.0, 3.0)], "Timber", chamfer=0.6, dirt=0.05)
    for sx in (-1, 1):
        for sy in (-1, 1):
            per.tubes([(xc + sx * 100.0, y + sy * 28.0, C.WALK_Z)], [(xc + sx * 100.0, y + sy * 28.0, top_z - 3.0)], 2.0, "SteelGalv", sides=8)
    P, T, UV, smooth, tri_mat = PT.seat_template()
    xs = xc + np.array([-70.0, 0.0, 70.0])
    offs = np.stack([xs, np.full(3, y + 82.0), np.full(3, C.WALK_Z)], axis=1)
    swatch = ((C.PATTERN_SWATCH_COL + 0 + 0.5) / C.PATTERN_W, 0.5 / C.PATTERN_H)
    per.instances(P, T, UV, smooth, tri_mat, offs, uv1=np.tile(swatch, (3, 1)), var=np.full(3, 0.5), ao=0.9, dirt=0.05)


def _platform(per, x, y, w, d, h, face=-1, axis="x"):
    sx, sy = (w, d) if axis == "x" else (d, w)
    per.boxes([(x, y, h - 2.0)], [(sx, sy, 4.0)], "Timber", chamfer=0.5, dirt=0.15)
    for ix in (-1, 1):
        for iy in (-1, 1):
            per.boxes([(x + ix * (sx / 2 - 6), y + iy * (sy / 2 - 6), h / 2 - 2.0)], [(6.0, 6.0, h - 4.0)], "SteelGalv", chamfer=0.4)
    for sgn in (-1, 1):
        per.boxes([(x, y + sgn * (sy / 2 - 6), h - 8.0)], [(sx - 8.0, 5.0, 8.0)], "SteelGalv", chamfer=0.4)
    for k, zz in enumerate((15.0, 30.0)):
        if axis == "x":
            per.boxes([(x, y + face * (sy / 2 + 18.0 + 22.0 * (1 - k)), zz - 4.0)], [(sx * 0.6, 22.0, 4.0)], "Timber", chamfer=0.4, dirt=0.2)
        else:
            per.boxes([(x + face * (sx / 2 + 18.0 + 22.0 * (1 - k)), y, zz - 4.0)], [(22.0, sy * 0.6, 4.0)], "Timber", chamfer=0.4, dirt=0.2)
