"""Corner floodlight pylon: one tapered 12-sided steel mast with ladder, catwalk and a lamp bank facing +X.

The mesh is authored once at the world origin with the lamp bank aiming toward +X (and tilted down at the pitch); the
game spawns four copies positioned and yawed through layout.json.
"""

import math

import numpy as np

import BuildStadiumConfig as C
import BuildStadiumGeo as G
import BuildStadiumParts as PT

MAST_H = C.FLOOD_H
TILT = math.radians(17.0)


def lamp_template():
    """A single LED floodlamp pointing +X: housing, visor, rear fins and a flat emissive face."""
    parts_P, parts_T, mats, smooth = [], [], [], []

    def add(P, T, mat, sm=False):
        parts_T.append(np.asarray(T) + sum(len(p) for p in parts_P))
        parts_P.append(np.asarray(P))
        mats.extend([mat] * len(T))
        smooth.extend([sm] * len(T))

    centres = np.array([[-10.0, 0.0, 0.0]])
    P, T, _ = G._box_arrays(centres, np.array([[34.0, 52.0, 52.0]]), np.zeros(1), 1.6)
    add(P, T, "SteelDark")
    P, T, _ = G._box_arrays(np.array([[-30.0, 0.0, 0.0]]), np.array([[12.0, 40.0, 40.0]]), np.zeros(1), 1.2)
    add(P, T, "SteelDark")
    for z in (-14.0, -4.0, 6.0, 16.0):
        P, T, _ = G._box_arrays(np.array([[-38.0, 0.0, z]]), np.array([[6.0, 46.0, 3.0]]), np.zeros(1), 0.0)
        add(P, T, "SteelGalv")
    P, T, _ = G._box_arrays(np.array([[-3.0, 0.0, 28.0]]), np.array([[46.0, 54.0, 1.8]]), np.zeros(1), 0.0)  # visor
    add(P, T, "SteelDark")
    face = np.array([[8.2, -23.0, -23.0], [8.2, 23.0, -23.0], [8.2, 23.0, 23.0], [8.2, -23.0, 23.0]])
    add(face, [[0, 1, 2], [0, 2, 3]], "LampFace")
    P = np.concatenate(parts_P)
    T = np.concatenate(parts_T)
    UV = G.box_uv(P, T)
    face_idx = len(P) - 4
    UV[face_idx:] = [[0, 0], [1, 0], [1, 1], [0, 1]]
    return P, T, UV, np.array(smooth), mats


def build(seed=31):
    geo = G.Geo("SM_Stadium_Floodlight", seed=seed)
    r0, r1 = 62.0, 29.0
    sections = 5
    z_edges = np.linspace(0.0, MAST_H, sections + 1)
    radii = r0 + (r1 - r0) * (z_edges / MAST_H)
    # concrete plinth and base plate with anchor bolts
    geo.slab(-130, 130, -130, 130, 0.0, 70.0, "ConcreteWall", chamfer=2.5, dirt=0.4)
    geo.slab(-85, 85, -85, 85, 70.0, 76.0, "SteelGalv", chamfer=1.0)
    for sx in (-1, 1):
        for sy in (-1, 1):
            geo.tubes([(sx * 70.0, sy * 70.0, 76.0)], [(sx * 70.0, sy * 70.0, 90.0)], 3.2, "SteelGalv", sides=8)
            geo.boxes([(sx * 70.0, sy * 70.0, 90.0)], [(8.0, 8.0, 3.0)], "SteelGalv", chamfer=0.5)
    # tapered mast in stepped sections (polygonal panels, flat shaded) with flange rings at the joints
    for i in range(sections):
        profile = [(radii[i], 76.0 + z_edges[i]), (radii[i + 1], 76.0 + z_edges[i + 1])]
        geo.lathe(profile, (0.0, 0.0, 0.0), "SteelGalv", sides=12, smooth=False, dirt=0.08)
        if i:
            geo.lathe([(radii[i] + 5.0, 76.0 + z_edges[i] - 2.0), (radii[i] + 5.0, 76.0 + z_edges[i] + 2.0)], (0.0, 0.0, 0.0),
                      "SteelGalv", sides=12, smooth=False, dirt=0.05)
    top_z = 76.0 + MAST_H
    geo.lathe([(r1, top_z), (r1 + 6.0, top_z), (r1 + 6.0, top_z + 4.0), (r1 - 2.0, top_z + 4.0)], (0, 0, 0), "SteelGalv", sides=12,
              smooth=False)
    # access door at the base (recessed panel) on the -X side
    geo.boxes([(-r0 + 1.0, 0.0, 76.0 + 105.0)], [(3.0, 55.0, 190.0)], "SteelDark", chamfer=0.6)
    # safety ladder with rungs and cage hoops on the -X side
    def mast_r(z):
        return r0 + (r1 - r0) * ((z - 76.0) / MAST_H)

    ladder_top = top_z - 150.0
    zs = np.linspace(150.0, ladder_top, 25)
    for yy in (-21.0, 21.0):
        pts = np.stack([-(mast_r(zs) + 12.0), np.full(len(zs), yy), zs], axis=1)
        PT.poly_tube(geo, pts, 2.0, "SteelGalv", sides=6)
    rung_z = np.arange(170.0, ladder_top, 30.0)
    rx = -(mast_r(rung_z) + 12.0)
    geo.tubes(np.stack([rx, np.full(len(rung_z), -21.0), rung_z], 1), np.stack([rx, np.full(len(rung_z), 21.0), rung_z], 1), 1.4,
              "SteelGalv", sides=6)
    ang = np.linspace(-math.pi / 2, math.pi / 2, 12)
    for z in np.arange(330.0, ladder_top, 90.0):
        cx = -(mast_r(z) + 12.0) + 20.0
        pts = np.stack([cx - 38.0 * np.cos(ang), 38.0 * np.sin(ang), np.full(len(ang), z)], axis=1)
        PT.poly_tube(geo, pts, 1.1, "SteelGalv", sides=6)
    # catwalk ring around the mast head
    cat_z = top_z - 260.0
    ring_r = 235.0
    n = 24
    th = np.linspace(0, 2 * math.pi, n, endpoint=False)
    deck = np.stack([ring_r * np.cos(th), ring_r * np.sin(th), np.full(n, cat_z)], axis=1)
    for a in range(n):
        b = (a + 1) % n
        P = np.array([[0.9 * ring_r * np.cos(th[a]), 0.9 * ring_r * np.sin(th[a]), cat_z], [0.9 * ring_r * np.cos(th[b]), 0.9 * ring_r * np.sin(th[b]), cat_z],
                      [(ring_r + 40) * np.cos(th[b]), (ring_r + 40) * np.sin(th[b]), cat_z], [(ring_r + 40) * np.cos(th[a]), (ring_r + 40) * np.sin(th[a]), cat_z]])
        geo.add(P, [[0, 2, 1], [0, 3, 2]], "SteelGalv", dirt=0.0)
    inner = np.stack([r1 * np.cos(th), r1 * np.sin(th), np.full(n, cat_z - 4.0)], axis=1)
    for a in range(0, n, 3):  # support brackets back to the mast
        geo.tubes([inner[a]], [np.array([(ring_r + 20) * math.cos(th[a]), (ring_r + 20) * math.sin(th[a]), cat_z - 50.0])], 3.0, "SteelGalv", sides=6)
        geo.tubes([np.array([(ring_r + 20) * math.cos(th[a]), (ring_r + 20) * math.sin(th[a]), cat_z - 50.0])],
                  [np.array([r1 * math.cos(th[a]), r1 * math.sin(th[a]), cat_z - 110.0])], 3.0, "SteelGalv", sides=6)
    rail = np.stack([(ring_r + 36) * np.cos(th), (ring_r + 36) * np.sin(th), np.full(n, cat_z + 105.0)], axis=1)
    PT.poly_tube(geo, rail, 2.2, "SteelGalv", sides=6, closed=True)
    mid = np.stack([(ring_r + 36) * np.cos(th), (ring_r + 36) * np.sin(th), np.full(n, cat_z + 55.0)], axis=1)
    PT.poly_tube(geo, mid, 1.6, "SteelGalv", sides=6, closed=True)
    posts = np.stack([(ring_r + 36) * np.cos(th), (ring_r + 36) * np.sin(th), np.full(n, cat_z)], axis=1)
    geo.tubes(posts, posts + [0, 0, 105.0], 1.8, "SteelGalv", sides=6)
    geo.slab(-r1 - 6, r1 + 6, -r1 - 6, r1 + 6, cat_z - 8.0, cat_z, "SteelGalv", chamfer=0.0)

    # lamp bank: a tilted lattice frame holding rows of lamps, supported by arms off the mast head
    cols, rows = 8, 4
    pitch_y, pitch_z = 78.0, 66.0
    frame_w, frame_h = cols * pitch_y + 30.0, rows * pitch_z + 30.0
    centre = np.array([r1 + 130.0, 0.0, top_z - 190.0])
    cos_t, sin_t = math.cos(TILT), math.sin(TILT)
    u = np.array([0.0, 1.0, 0.0])                      # across the bank
    n_dir = np.array([cos_t, 0.0, -sin_t])             # aim: forward and slightly downward
    v = np.array([sin_t, 0.0, cos_t])                  # up along the tilted frame
    for sy in range(rows + 1):
        a = centre + u * (-frame_w / 2) + v * (-frame_h / 2 + sy * pitch_z)
        b = centre + u * (frame_w / 2) + v * (-frame_h / 2 + sy * pitch_z)
        geo.beams([a - n_dir * 4.0], [b - n_dir * 4.0], 5.0, 7.0, "SteelGalv", up=v)
    for sx in range(cols + 1):
        a = centre + u * (-frame_w / 2 + sx * pitch_y) + v * (-frame_h / 2)
        b = centre + u * (-frame_w / 2 + sx * pitch_y) + v * (frame_h / 2)
        geo.beams([a - n_dir * 4.0], [b - n_dir * 4.0], 5.0, 7.0, "SteelGalv", up=u)
    for sx in (-1, 1):  # raking arms from the mast head to the frame
        arm_root = np.array([r1 - 2.0, sx * 24.0, top_z - 30.0])
        arm_tip = centre + u * (sx * frame_w * 0.33) - n_dir * 4.0 + v * (frame_h * 0.35)
        geo.beams([arm_root], [arm_tip], 8.0, 8.0, "SteelGalv")
        arm_root2 = np.array([r1 - 2.0, sx * 24.0, top_z - 150.0])
        arm_tip2 = centre + u * (sx * frame_w * 0.33) - n_dir * 4.0 + v * (-frame_h * 0.35)
        geo.beams([arm_root2], [arm_tip2], 8.0, 8.0, "SteelGalv")
    # lamps instanced on the frame, each aimed along n_dir
    P, T, UV, smooth, tri_mat = lamp_template()
    offsets, yaws = [], []
    basis = np.stack([n_dir, u, np.cross(n_dir, u)], axis=1)   # maps lamp local x->aim, y->across, z->up'
    for iy in range(rows):
        for ix in range(cols):
            c = centre + u * (-frame_w / 2 + pitch_y * (ix + 0.5) + 15.0) + v * (-frame_h / 2 + pitch_z * (iy + 0.5) + 15.0)
            offsets.append(c)
    # orient lamps by rotating the template once (all share the same aim) and instancing with no extra yaw
    Pr = (np.asarray(P) @ basis.T)
    geo.instances(Pr, T, UV, smooth, tri_mat, np.array(offsets), ao=1.0, dirt=0.05, var=np.full(len(offsets), 0.5))
    # lightning finial and aviation light
    geo.tubes([(0, 0, top_z + 4.0)], [(0, 0, top_z + 330.0)], 2.2, "SteelGalv", sides=8)
    geo.lathe([(0.0, top_z + 330.0), (8.0, top_z + 336.0), (8.0, top_z + 350.0), (0.0, top_z + 356.0)], (0, 0, 0), "SteelDark", sides=10)
    return dict(geo=geo, aim_dir=n_dir.tolist(), top_z=top_z, lamp_count=len(offsets))


def aim_yaw_blender(x, y):
    """Blender yaw (degrees, CCW from +X) that points the mast's +X axis at the pitch centre from (x, y)."""
    return math.degrees(math.atan2(-y, -x))
