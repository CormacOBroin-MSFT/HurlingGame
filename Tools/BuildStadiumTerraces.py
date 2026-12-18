"""Near-side standing terrace, the +X end "Hill", crush barriers, gangway rails and chain-link fences."""

import math

import numpy as np

import BuildStadiumConfig as C
import BuildStadiumGeo as G
import BuildStadiumParts as PT

NEAR_X0, NEAR_X1 = -7250.0, 7250.0
NEAR_WALL_H = 110.0
NEAR_STEPS = 9
NEAR_GOING = 70.0
NEAR_RISE = 17.0
NEAR_FIRST_Z = 28.0
NEAR_BACK_WALK = 300.0

END_STEPS = C.END_STEPS
END_GOING = C.END_GOING
END_RISE = C.END_RISE
END_FIRST_Z = 28.0
END_BACK_WALK = 260.0
END_Y0, END_Y1 = -C.END_HALF_Y, C.END_HALF_Y

CANOPY_Z_FRONT, CANOPY_Z_BACK = 515.0, 610.0
CANOPY_BAYS = [NEAR_X0 + 1200.0 * i for i in range(13)]


def stepped_profile(wall_t, wall_h, first_z, steps, going, rise, back_walk, back_wall_h=0.0, back_t=30.0):
    pts = [(0.0, 0.0), (0.0, wall_h), (wall_t, wall_h), (wall_t, first_z)]
    x, z = wall_t, first_z
    for _ in range(steps):
        x += going
        pts.append((x, z))
        z += rise
        pts.append((x, z))
    pts.append((x + back_walk, z))
    if back_wall_h > 0:
        pts += [(x + back_walk, z + back_wall_h), (x + back_walk + back_t, z + back_wall_h)]
    pts.append((x + back_walk + back_t, 0.0))
    return pts, x, z


def tread_geometry(wall_t, first_z, steps, going, rise):
    """Return list of (d_front, d_back, z) tread surfaces in profile distance coordinates."""
    out, x, z = [], wall_t, first_z
    for i in range(steps + 1):
        out.append((x, x + going, z))
        x += going
        z += rise
    return out


def crush_barrier(geo, p0, p1, z_floor, height=100.0, post_every=300.0, mid_rail=True, tread_depth=60.0):
    """A tubular crush barrier between plan points p0 and p1 (x, y) standing on a tread at z_floor."""
    p0, p1 = np.asarray(p0, dtype=np.float64), np.asarray(p1, dtype=np.float64)
    length = np.linalg.norm(p1 - p0)
    n = max(1, int(round(length / post_every)))
    xs = np.linspace(0, 1, n + 1)
    pts = p0[None] + (p1 - p0)[None] * xs[:, None]
    top = np.column_stack([pts, np.full(len(pts), z_floor + height)])
    # long top rail in sections between joints
    geo.tubes(top[:-1], top[1:], 2.4, "SteelRail", sides=8, wear=0.0)
    if mid_rail:
        mid = np.column_stack([pts, np.full(len(pts), z_floor + height * 0.5)])
        geo.tubes(mid[:-1], mid[1:], 1.7, "SteelRail", sides=6)
    along = (p1 - p0) / max(length, 1e-6)
    side = np.array([-along[1], along[0]])
    # each support is a pair of raked legs
    for k in range(len(pts)):
        base = np.array([pts[k, 0], pts[k, 1], z_floor])
        for sgn in (-1.0, 1.0):
            foot = base + np.array([side[0], side[1], 0.0]) * sgn * 16.0
            geo.tubes([foot], [np.array([pts[k, 0], pts[k, 1], z_floor + height - 2.0])], 2.2, "SteelRail", sides=8)
            geo.boxes([foot + [0, 0, 0.5]], [(9.0, 9.0, 1.0)], "SteelGalv", chamfer=0.2)
        geo.tubes([np.array([pts[k, 0], pts[k, 1], z_floor + height - 3.0])],
                  [np.array([pts[k, 0], pts[k, 1], z_floor + height + 2.0])], 3.0, "SteelRail", sides=8)


def handrail_pair(geo, pts_a, pts_b, rise_height=100.0, posts_every=2):
    for pts in (pts_a, pts_b):
        pts = np.asarray(pts, dtype=np.float64)
        rail = pts + [0, 0, rise_height]
        PT.poly_tube(geo, rail, 2.3, "SteelRail", sides=8)
        geo.tubes(pts[::posts_every], pts[::posts_every] + [0, 0, rise_height], 2.2, "SteelRail", sides=8)
        geo.tubes(pts[::posts_every] + [0, 0, rise_height * 0.5], pts[::posts_every] + [0, 0, rise_height * 0.5], 1.0, "SteelRail", sides=4) if False else None


def expansion_joints(geo, plan_fn, treads, xs, joint_w=1.2):
    """Thin dark sealant strips across treads at the given positions along the terrace."""
    for x in xs:
        for d0, d1, z in treads:
            a0, a1 = plan_fn(x, d0 + 1.0), plan_fn(x, d1 - 1.0)
            side = np.array([-(a1[1] - a0[1]), a1[0] - a0[0]])
            side = side / max(np.linalg.norm(side), 1e-6) * 0 if False else side
    return None


def chain_link_run(fence, p0, p1, height=240.0, post_every=250.0, base=0.0, mesh_mat="ChainLink"):
    """Chain-link panel (two-sided masked quads) with top rail, intermediate rails and posts between plan points p0->p1."""
    p0, p1 = np.asarray(p0, dtype=np.float64), np.asarray(p1, dtype=np.float64)
    length = np.linalg.norm(p1 - p0)
    n = max(1, int(round(length / post_every)))
    pts = p0[None] + (p1 - p0)[None] * np.linspace(0, 1, n + 1)[:, None]
    for k in range(n):
        a, b = pts[k], pts[k + 1]
        quad = np.array([[a[0], a[1], base + 8.0], [b[0], b[1], base + 8.0], [b[0], b[1], base + height - 4.0], [a[0], a[1], base + height - 4.0]])
        seg_len = np.linalg.norm(b - a)
        uv = np.array([[0.0, 0.0], [seg_len / 100.0, 0.0], [seg_len / 100.0, (height - 12.0) / 100.0], [0.0, (height - 12.0) / 100.0]])
        for flip in (False, True):
            fence.add(quad, np.array([[0, 2, 1], [0, 3, 2]] if flip else [[0, 1, 2], [0, 2, 3]]), mesh_mat, uv0=uv, dirt=0.0, ao=1.0)
    tops = np.column_stack([pts, np.full(len(pts), base + height)])
    fence.tubes(tops[:-1], tops[1:], 2.4, "SteelGalvFence", sides=8)
    for z in (base + 6.0, base + height * 0.5):
        rail = np.column_stack([pts, np.full(len(pts), z)])
        fence.tubes(rail[:-1], rail[1:], 1.2, "SteelGalvFence", sides=6)
    posts = np.column_stack([pts, np.full(len(pts), base)])
    fence.tubes(posts, posts + [0, 0, height + 6.0], 3.0, "SteelGalvFence", sides=10)
    fence.tubes(posts + [0, 0, height + 6.0], posts + [0, 0, height + 6.0], 0.01, "SteelGalvFence", sides=3) if False else None


def build_near(seed=41):
    geo = G.Geo("SM_Stadium_NearTerrace", seed=seed)
    fence = G.Geo("SM_Stadium_NearFence", seed=seed + 1)
    rows = []
    poly, x_end, z_top = stepped_profile(30.0, NEAR_WALL_H, NEAR_FIRST_Z, NEAR_STEPS, NEAR_GOING, NEAR_RISE, NEAR_BACK_WALK, 0.0)
    poly, wear = PT.chamfer_polygon(poly, 2.0)
    length = NEAR_X1 - NEAR_X0
    bay = 1200.0
    nbays = int(round(length / bay))
    for i in range(nbays):
        x0 = NEAR_X0 + i * bay + (0.8 if i else 0.0)
        geo.extrude(poly, (x0, C.NEAR_FRONT_Y, 0), (0, -1, 0), (0, 0, 1), (1, 0, 0), bay - 0.8, PT.tread_or_wall, cap_mat="ConcreteWall",
                    edge_wear=wear)
    treads = tread_geometry(30.0, NEAR_FIRST_Z, NEAR_STEPS, NEAR_GOING, NEAR_RISE)

    def plan(x, d):
        return (x, C.NEAR_FRONT_Y - d)

    # expansion joints (sealant) across every tread at the bay boundaries
    for i in range(1, nbays):
        x = NEAR_X0 + i * bay
        for d0, d1, z in treads:
            a, b = plan(x, d0 + 1.0), plan(x, d1 - 1.0)
            geo.quad((a[0] - 0.7, a[1], z + 0.05), (a[0] + 0.7, a[1], z + 0.05), (b[0] + 0.7, b[1], z + 0.05), (b[0] - 0.7, b[1], z + 0.05),
                     "Tarmac", dirt=0.2, ao=0.5)
    # painted nosing on every gangway step is added with the gangway rails below
    # crush barriers on treads 2, 5 and 8, each in 3 m spans, leaving gangway gaps
    gangways = [NEAR_X0 + 600.0 + 1200.0 * k for k in range(nbays)]
    gap = 70.0
    for step in (2, 5, 8):
        d0, d1, z = treads[step]
        y = C.NEAR_FRONT_Y - (d0 + d1) / 2.0
        edges = [NEAR_X0 + 20.0] + sum([[g - gap, g + gap] for g in gangways], []) + [NEAR_X1 - 20.0]
        for a, b in zip(edges[0::2], edges[1::2]):
            crush_barrier(geo, (a, y), (b, y), z, height=100.0)
    # gangway handrails (both sides) running down the terrace, plus yellow nosings
    for g in gangways:
        for sgn in (-1, 1):
            pts = np.array([[g + sgn * gap, C.NEAR_FRONT_Y - (d0 + 4.0), z] for d0, d1, z in treads[1:]])
            PT.poly_tube(geo, pts + [0, 0, 98.0], 2.3, "SteelRail", sides=8)
            geo.tubes(pts[::2], pts[::2] + [0, 0, 98.0], 2.2, "SteelRail", sides=8)
        for d0, d1, z in treads:
            geo.quad((g - gap, C.NEAR_FRONT_Y - d0 - 7.0, z + 0.06), (g + gap, C.NEAR_FRONT_Y - d0 - 7.0, z + 0.06),
                     (g + gap, C.NEAR_FRONT_Y - d0 - 0.5, z + 0.06), (g - gap, C.NEAR_FRONT_Y - d0 - 0.5, z + 0.06), "MarkingYellow", dirt=0.0,
                     uv0=np.array([[0, 0], [1.4, 0], [1.4, 0.07], [0, 0.07]]))
    # front-wall railing, a continuous tubular guard rail above the wall
    for i in range(nbays):
        xa, xb = NEAR_X0 + i * bay + 10.0, NEAR_X0 + (i + 1) * bay - 10.0
        y = C.NEAR_FRONT_Y - 15.0
        xs = np.linspace(xa, xb, 5)
        base = np.column_stack([xs, np.full(5, y), np.full(5, NEAR_WALL_H)])
        geo.tubes(base, base + [0, 0, 80.0], 2.0, "SteelRail", sides=8)
        for z in (80.0, 42.0, 10.0):
            geo.tubes([[xa, y, NEAR_WALL_H + z]], [[xb, y, NEAR_WALL_H + z]], 2.2 if z > 50 else 1.5, "SteelRail", sides=8)
    # stewards' walkway: back edge palisade-style rail and a thin steel fence of chain-link at the back wall
    back_y = C.NEAR_FRONT_Y - (x_end + NEAR_BACK_WALK)
    chain_link_run(fence, (NEAR_X0 - 20, back_y - 25.0), (NEAR_X1 + 20, back_y - 25.0), height=240.0, base=z_top)

    # ---- canopy over the rear steps ------------------------------------------------------------------------------------
    front_y = C.NEAR_FRONT_Y - (30 + NEAR_GOING * 4.0)
    root_y = C.NEAR_FRONT_Y - (x_end + NEAR_BACK_WALK - 30.0)
    zf, zb = CANOPY_Z_FRONT, CANOPY_Z_BACK
    for x in CANOPY_BAYS:
        # column at the back, haunched rafter cantilevering toward the pitch
        geo.slab(x - 14.0, x + 14.0, root_y - 14.0, root_y + 14.0, z_top, zb + 5.0, "SteelWhite", chamfer=0.8)
        geo.slab(x - 24.0, x + 24.0, root_y - 24.0, root_y + 24.0, z_top, z_top + 12.0, "SteelGalv", chamfer=0.6)
        top_a, top_b = np.array([x, root_y, zb + 5.0]), np.array([x, front_y, zf + 4.0])
        geo.beams([top_a], [top_b], 14.0, 22.0, "SteelWhite")
        geo.beams([np.array([x, root_y + 4, zb - 28.0])], [top_b + [0, 0, -4.0]], 8.0, 10.0, "SteelWhite")
        mid = (np.array([x, root_y, zb - 28.0]) + top_b) / 2.0 + [0, 0, 6]
    for t in np.linspace(0, 1, 7):
        y = root_y + (front_y - root_y) * t
        z = zb + 5.0 + (zf + 4.0 - zb - 5.0) * t + 14.0
        geo.beams([[NEAR_X0 - 60.0, y, z]], [[NEAR_X1 + 60.0, y, z]], 7.0, 12.0, "SteelWhite")
    y_a, y_b = front_y + 40.0, root_y - 40.0
    z_a, z_b = zf + 4.0 + 14.0 + 12.0, zb + 5.0 + 14.0 + 12.0
    plate = np.array([[NEAR_X0 - 70.0, y_a, z_a], [NEAR_X1 + 70.0, y_a, z_a], [NEAR_X1 + 70.0, y_b, z_b], [NEAR_X0 - 70.0, y_b, z_b]])
    n = G.unit(np.cross(plate[1] - plate[0], plate[3] - plate[0]))
    if n[2] < 0:
        plate = plate[[1, 0, 3, 2]]
        n = -n
    uv = np.stack([plate[:, 0] * 0.01, plate[:, 1] * 0.01], axis=1)
    geo.add(plate, [[0, 1, 2], [0, 2, 3]], "RoofSheet", uv0=uv, dirt=0.1)
    under = plate - n * 3.0
    geo.add(under, [[0, 2, 1], [0, 3, 2]], "RoofSheet", uv0=uv, dirt=0.05, ao=0.9)
    for xe in (NEAR_X0 - 70.0, NEAR_X1 + 70.0):
        quad = np.array([plate[0 if xe < 0 else 1], plate[3 if xe < 0 else 2], under[3 if xe < 0 else 2], under[0 if xe < 0 else 1]])
        geo.add(quad, [[0, 1, 2], [0, 2, 3]] if xe > 0 else [[0, 2, 1], [0, 3, 2]], "RoofSheet", dirt=0.0)
    # fascia and gutter along the leading edge, with downpipes at every column
    fy = y_a
    fascia = [(0.0, -22.0), (0.0, 18.0), (-4.0, 26.0), (16.0, 30.0), (16.0, 8.0), (3.5, 5.0), (3.5, -20.0)]
    fpoly, fw = PT.chamfer_polygon(fascia, 1.5)
    geo.extrude(np.array([[fy - 8.0 + p[0] * -1.0, z_a - 8.0 + p[1]] for p in fpoly]) * [1, 1], (NEAR_X0 - 70.0, 0, 0), (0, 1, 0), (0, 0, 1),
                (1, 0, 0), NEAR_X1 - NEAR_X0 + 140.0, "FasciaPaint", edge_wear=fw, dirt=0.0)
    for x in CANOPY_BAYS:
        geo.tubes([[x + 18.0, root_y + 16.0, zb - 20.0]], [[x + 18.0, root_y + 16.0, z_top + 12.0]], 3.4, "SteelGalv", sides=10)
    # standing crowd rows: one row per tread, between gangways
    for step, (d0, d1, z) in enumerate(treads):
        yc = C.NEAR_FRONT_Y - (d0 + d1) / 2.0
        segments = [NEAR_X0 + 40.0] + sum([[g - gap - 20.0, g + gap + 20.0] for g in gangways], []) + [NEAR_X1 - 40.0]
        for a, b in zip(segments[0::2], segments[1::2]):
            count = int((b - a) // 48.0)
            if count < 2:
                continue
            start = (a + 24.0, yc, z)
            rows.append(dict(stand="NearTerrace", row=step + 1, start=C.ue(start), direction=[1.0, 0.0, 0.0], count=count, spacing=48.0,
                             facing_yaw_degrees=-90.0, seat_height_cm=round(z, 2), floor_z_cm=round(z, 2), kind="standing"))
    return dict(geo=geo, fence=fence, crowd_rows=rows, top_z=z_top)


def build_end(seed=51):
    geo = G.Geo("SM_Stadium_EndTerrace", seed=seed)
    fence = G.Geo("SM_Stadium_EndFence", seed=seed + 1)
    rows = []
    poly, y_end, z_top = stepped_profile(30.0, 110.0, END_FIRST_Z, END_STEPS, END_GOING, END_RISE, END_BACK_WALK, 140.0)
    poly, wear = PT.chamfer_polygon(poly, 2.0)
    length = END_Y1 - END_Y0
    bay = 1000.0
    nbays = int(math.ceil(length / bay))
    bay = length / nbays
    for i in range(nbays):
        y0 = END_Y0 + i * bay + (0.8 if i else 0.0)
        geo.extrude(poly, (C.END_FRONT_X, y0, 0), (1, 0, 0), (0, 0, 1), (0, 1, 0), bay - 0.8, PT.tread_or_wall, cap_mat="ConcreteWall",
                    edge_wear=wear)
    # side retaining walls on both flanks
    side_poly, side_wear = PT.chamfer_polygon([(0.0, 0.0), (0.0, 110.0), (30.0, 180.0)] + [(30.0 + END_GOING * k, END_FIRST_Z + END_RISE * k + 100.0)
                                                  for k in range(1, END_STEPS + 1)] + [(30 + END_GOING * END_STEPS + END_BACK_WALK + 30.0, z_top + 240.0),
                                                                                       (30 + END_GOING * END_STEPS + END_BACK_WALK + 30.0, 0.0)], 2.0)
    for y in (END_Y0 - 30.0, END_Y1):
        geo.extrude(side_poly, (C.END_FRONT_X, y, 0), (1, 0, 0), (0, 0, 1), (0, 1, 0), 30.0, "ConcreteWall", edge_wear=side_wear)
    treads = tread_geometry(30.0, END_FIRST_Z, END_STEPS, END_GOING, END_RISE)

    def plan(y, d):
        return (C.END_FRONT_X + d, y)

    for i in range(1, nbays):
        y = END_Y0 + i * bay
        for d0, d1, z in treads:
            a, b = plan(y, d0 + 1.0), plan(y, d1 - 1.0)
            geo.quad((a[0], a[1] - 0.7, z + 0.05), (b[0], b[1] - 0.7, z + 0.05), (b[0], b[1] + 0.7, z + 0.05), (a[0], a[1] + 0.7, z + 0.05),
                     "Tarmac", dirt=0.2, ao=0.5)
    gangways = [-3700.0, -1850.0, 0.0, 1850.0, 3700.0]
    gap = 70.0
    for step in (3, 7, 11, 15, 19):
        d0, d1, z = treads[step]
        x = C.END_FRONT_X + (d0 + d1) / 2.0
        edges = [END_Y0 + 20.0] + sum([[g - gap, g + gap] for g in gangways], []) + [END_Y1 - 20.0]
        for a, b in zip(edges[0::2], edges[1::2]):
            crush_barrier(geo, (x, a), (x, b), z, height=100.0, post_every=290.0)
    for g in gangways:
        for sgn in (-1, 1):
            pts = np.array([[C.END_FRONT_X + d0 + 4.0, g + sgn * gap, z] for d0, d1, z in treads[1:]])
            PT.poly_tube(geo, pts + [0, 0, 98.0], 2.3, "SteelRail", sides=8)
            geo.tubes(pts[::2], pts[::2] + [0, 0, 98.0], 2.2, "SteelRail", sides=8)
        for d0, d1, z in treads:
            geo.quad((C.END_FRONT_X + d0 + 0.5, g - gap, z + 0.06), (C.END_FRONT_X + d0 + 7.0, g - gap, z + 0.06),
                     (C.END_FRONT_X + d0 + 7.0, g + gap, z + 0.06), (C.END_FRONT_X + d0 + 0.5, g + gap, z + 0.06), "MarkingYellow", dirt=0.0,
                     uv0=np.array([[0, 0], [0.07, 0], [0.07, 1.4], [0, 1.4]]))
    # front-wall guard rail and a 2.4 m chain-link fence on top of the front wall, with mount posts
    posts_y = np.arange(END_Y0, END_Y1 + 1.0, 250.0)
    chain_link_run(fence, (C.END_FRONT_X + 12.0, END_Y0), (C.END_FRONT_X + 12.0, END_Y1), height=240.0, post_every=250.0, base=110.0)
    chain_link_run(fence, (C.END_FRONT_X + 30 + END_GOING * END_STEPS + END_BACK_WALK + 6.0, END_Y0),
                   (C.END_FRONT_X + 30 + END_GOING * END_STEPS + END_BACK_WALK + 6.0, END_Y1), height=200.0, base=z_top + 140.0)
    # standing rows on every tread between gangways, facing the pitch (-X for this end)
    for step, (d0, d1, z) in enumerate(treads):
        xc = C.END_FRONT_X + (d0 + d1) / 2.0
        segments = [END_Y0 + 40.0] + sum([[g - gap - 20.0, g + gap + 20.0] for g in gangways], []) + [END_Y1 - 40.0]
        for a, b in zip(segments[0::2], segments[1::2]):
            count = int((b - a) // 48.0)
            if count < 2:
                continue
            start = (xc, a + 24.0, z)
            rows.append(dict(stand="EndTerracePlusX", row=step + 1, start=C.ue(start), direction=[0.0, -1.0, 0.0], count=count, spacing=48.0,
                             facing_yaw_degrees=180.0, seat_height_cm=round(z, 2), floor_z_cm=round(z, 2), kind="standing",
                             note="+X end; the game rotates the whole end set 180 degrees about Z for the -X end"))
    # Camera clearance bounds (PT P8a): the front wall's fence top, the back fence top and the half-width along Y.
    return dict(geo=geo, fence=fence, crowd_rows=rows, top_z=z_top, back_x=C.END_FRONT_X + 30 + END_GOING * END_STEPS + END_BACK_WALK + 30.0,
                front_x=C.END_FRONT_X, front_fence_top_z=110.0 + 240.0, back_fence_top_z=z_top + 140.0 + 200.0, half_width_y=C.END_HALF_Y)
