"""Hurling goal for the +X end: posts, goal net and ball-stop net (Blender, centimetres, pitch frame of the briefs).

Dimensions follow ``HurlingPitch.cpp`` / ``HurlingPractice.h``: post axes at x = goal line + 7 = 7,257 (front faces on the
goal line), y = +/-332 (650 cm between the inner faces), 14 cm round tubes 13 m tall, crossbar axis at 257 so its
underside is at 250, goal net behind the posts and 200 cm deep at the ground, ball-stop net at x = 7,875, 2,460 cm wide
and 905 cm high. The look follows the supplied hurling-broadcast reference: tall white uprights with black collars,
a white-framed net box whose rear frame leans back, and a very tall dark-meshed curtain hung from a scalloped cable
between two dark poles that lean slightly back.

Everything is exported in world coordinates with the pivot at the origin and contains no text.
"""

import math

from mathutils import Vector

import BuildPitchCommon as C
import BuildPitchGeo as G

X0 = C.GOAL_LINE + C.POST_HALF_THICKNESS                    # post axis x = 7257
YP = C.POST_OFFSET                                           # post axis |y| = 332
POST_R = C.POST_HALF_THICKNESS                               # 7
ZB = C.CROSSBAR_HEIGHT + C.CROSSBAR_THICKNESS * 0.5          # crossbar axis height = 257 (underside 250)
NET_XF = C.GOAL_NET_FRONT + 2.0                              # net front edge, just behind the post back faces
NET_XB = C.GOAL_NET_FRONT + C.GOAL_NET_DEPTH                 # back of the net at the ground = 7464
ROOF_DEPTH = 140.0                                           # the roof stays level this far back (GAA: at least 90 cm)
NET_XR = NET_XF + ROOF_DEPTH                                 # rear top rail
NET_Z0 = 2.0                                                 # net bottom edge, pegged to the rail on the ground
NET_ZT = ZB - 2.8                                            # net top edge hangs just under the rails
PAINT_UV = (1.0 / 44.0, 1.0 / 88.0)                          # paint tile: 44 cm round x 88 cm along
PAD_R = 10.5
GOAL_NET_UV = 1.0 / 68.0                                     # one 8-cell texture tile = 68 cm: 8.5 cm mesh
STOP_NET_UV = 1.0 / 44.0                                     # 5.5 cm mesh

# Blender material names double as the Unreal slot / instance names.
PAINT, HARDWARE, PADDING, RUBBER = "MI_GoalPaint_White", "MI_GoalHardware_Galvanised", "MI_GoalPadding_Yellow", \
    "MI_GoalRubber_Black"
NET, ROPE = "MI_NetGoal_White", "MI_NetRope_White"
STOP_NET, STOP_PAINT, STRAP = "MI_NetBackstop_Green", "MI_BackstopPaint_DarkSteel", "MI_NetRope_Black"


def wave(u, v, seed=0.0):
    """Smooth deterministic pseudo-noise in about [-1, 1]."""
    return (0.55 * math.sin(7.1 * u + 3.3 * v + seed) + 0.30 * math.sin(13.7 * u - 9.1 * v + 2.0 * seed + 1.3)
            + 0.15 * math.sin(23.9 * u + 17.3 * v + 3.0 * seed + 0.4))


def smoothstep(a, b, x):
    t = max(0.0, min(1.0, (x - a) / (b - a)))
    return t * t * (3.0 - 2.0 * t)


def _tube(bm, points, radius, material, sides=20, **kwargs):
    mean = sum(radius) / len(radius) if isinstance(radius, (list, tuple)) else radius
    kwargs.setdefault("u_scale", mean * math.tau * PAINT_UV[0])
    kwargs.setdefault("v_scale", PAINT_UV[1])
    return G.add_tube(bm, points, radius, sides=sides, material=material, **kwargs)


def _clip(bm, centre, opening, radius, material, axis=(0, 0, 1)):
    """A C-shaped plastic net clip wrapping a tube; ``axis`` is the tube axis, ``opening`` the direction it opens."""
    axis = Vector(axis).normalized()
    opening = Vector(opening).normalized()
    side = axis.cross(opening).normalized()
    pts = []
    for k in range(13):
        a = math.radians(40 + (360 - 80) * k / 12.0)
        pts.append(centre + (opening * math.cos(a) + side * math.sin(a)) * radius)
    G.add_tube(bm, pts, 0.42, sides=6, material=material, cap_start=True, cap_end=True, v_scale=0.0, u_scale=0.0,
               u0=0.5, v0=0.5)


def _peg(bm, base, material):
    """A staple-shaped ground peg holding the net's bottom edge."""
    pts = [base + Vector((-3.0, 0, 0.0)), base + Vector((-3.0, 0, 3.4)), base + Vector((0.0, 0, 4.4)),
           base + Vector((3.0, 0, 3.4)), base + Vector((3.0, 0, 0.0))]
    G.add_tube(bm, pts, 0.38, sides=6, material=material, cap_start=True, cap_end=True, v_scale=0.0, u_scale=0.0,
               u0=0.5, v0=0.5)


# --- goal posts, crossbar and the rear frame ----------------------------------------------------------------------
def build_goal_posts(bm, m):
    paint, hw, pad, rub = m[PAINT], m[HARDWARE], m[PADDING], m[RUBBER]
    stay = Vector((NET_XB - NET_XR, 0.0, NET_Z0 + 1.2 - ZB)).normalized()       # rear stanchion direction
    for side in (-1.0, 1.0):
        y = side * YP
        centre = Vector((X0, y, 0.0))
        # ground sleeve, flange, bolts and a rubber seal
        _tube(bm, [centre, centre + Vector((0, 0, 10.5)), centre + Vector((0, 0, 11.6)), centre + Vector((0, 0, 12.4))],
              [8.9, 8.9, 8.2, 7.2], hw, sides=32, cap_end=True, u_scale=1.0)
        _tube(bm, [centre, centre + Vector((0, 0, 1.0)), centre + Vector((0, 0, 1.5))], [16.2, 16.2, 14.5], hw, sides=40,
              cap_end=True, u_scale=1.0, cap_uv=1.0 / 44.0)
        for k in range(6):
            a = math.tau * (k + 0.5) / 6.0
            G.add_hex_bolt(bm, centre + Vector((math.cos(a) * 12.4, math.sin(a) * 12.4, 1.2)), (0, 0, 1), 2.1, 1.1, hw)
        G.add_torus(bm, centre + Vector((0, 0, 1.9)), (0, 0, 1), 9.3, 0.55, major_sides=32, minor_sides=6, material=rub)
        # the white upright with a telescopic joint, then the black collar and cap at the top
        cap_base = C.POST_HEIGHT - 56.0
        zs = [11.0, 298.0, 299.0, 300.4, 318.4, 319.8, 320.8, cap_base]
        rs = [POST_R, POST_R, POST_R + 0.45, POST_R + 0.55, POST_R + 0.55, POST_R + 0.45, POST_R, POST_R]
        _tube(bm, [centre + Vector((0, 0, z)) for z in zs], rs, paint, sides=32, u_scale=1.0,
              v0=0.37 if side < 0 else 0.0)
        capz = [cap_base + z for z in (0, .8, 2.5, 4.5, 7, 46, 49, 52, 54.4, 55.7, 56)]
        capr = [POST_R + 0.1, POST_R + 0.55, POST_R + 0.78, POST_R + 0.62, POST_R + 0.52, POST_R + 0.52, POST_R + 0.45,
                POST_R - 0.8, POST_R - 2.8, POST_R - 5.2, 0.4]
        _tube(bm, [centre + Vector((0, 0, z)) for z in capz], capr, rub, sides=32, cap_end=True, u_scale=1.0,
              cap_uv=1.0 / 44.0)
        # yellow and black vinyl safety padding with puffed rounded ends, a hook-and-loop ridge and sewn bands
        pz = [13.0, 13.9, 16.0, 24.0, 100.0, 180.0, 198.0, 203.0, 204.4]
        pr = [PAD_R - 1.7, PAD_R - 0.5, PAD_R, PAD_R + 0.15, PAD_R + 0.35, PAD_R + 0.15, PAD_R, PAD_R - 0.6, PAD_R - 1.9]
        _tube(bm, [centre + Vector((0, 0, z)) for z in pz], pr, pad, sides=40, cap_start=True, cap_end=True,
              v_scale=1.0 / sum(pz[i + 1] - pz[i] for i in range(len(pz) - 1)), u_scale=1.0, v0=0.0, cap_uv=0.02,
              hint=(0, -1, 0))
        G.add_tube(bm, [centre + Vector((PAD_R + 0.30, 0.0, z)) for z in (22.0, 100.0, 196.0)], [0.55, 0.65, 0.55],
                   sides=8, material=pad, cap_start=True, cap_end=True, v_scale=0.0, u_scale=0.0, u0=0.5, v0=0.5)
        for z in (34.0, 100.0, 166.0):
            G.add_torus(bm, centre + Vector((0, 0, z)), (0, 0, 1), PAD_R + 0.55, 0.42, major_sides=40, minor_sides=6,
                        material=rub)
        # net clips on the back of the post above the pad
        for z in (214.0, 232.0, 250.0, 268.0):
            _clip(bm, Vector((X0, y, z)), Vector((1, 0, 0)), POST_R + 0.7, rub)
        # crossbar junction: weld bead and two clamp collars with bolts
        G.add_torus(bm, Vector((X0, y - side * POST_R, ZB)), (0, 1, 0), POST_R + 0.35, 0.85, major_sides=40,
                    minor_sides=8, material=paint, v_scale=PAINT_UV[1], u_scale=1.0)
        for dz in (-11.5, 11.5):
            G.add_cylinder(bm, centre + Vector((0, 0, ZB + dz - 1.6)), centre + Vector((0, 0, ZB + dz + 1.6)),
                           POST_R + 0.7, sides=32, material=hw, v_scale=PAINT_UV[1], u_scale=1.0, cap_uv=1.0 / 44.0)
            for k in range(3):
                a = math.radians(80 + k * 100)
                base = Vector((X0 + math.cos(a) * (POST_R + 0.7), y + math.sin(a) * (POST_R + 0.7), ZB + dz))
                G.add_hex_bolt(bm, base, (math.cos(a), math.sin(a), 0), 2.0, 1.2, hw)
        # net support arm: bracket on the back of the post, then a level tube out to the rear frame
        G.add_box(bm, (X0 + POST_R + 0.6, y, ZB), (3.0, 9.0, 13.0), bevel=0.35, material=hw, scale=PAINT_UV)
        for dz in (-4.0, 4.0):
            G.add_hex_bolt(bm, Vector((X0 + POST_R + 2.1, y, ZB + dz)), (1, 0, 0), 1.9, 1.0, hw)
        _tube(bm, [Vector((X0 + POST_R + 0.6, y, ZB)), Vector((NET_XR, y, ZB))], 2.5, paint, sides=20, cap_start=True,
              cap_end=True)
        for x in [NET_XF + 18.0 + 38.0 * k for k in range(4)]:
            _clip(bm, Vector((x, y, ZB)), Vector((0, 0, -1)), 3.2, rub, axis=(1, 0, 0))
        # elbow, leaning rear stanchion, gusset brace, foot, ballast, ring and stakes
        joint = Vector((NET_XR, y, ZB))
        G.add_cylinder(bm, joint - stay * 3.5, joint + stay * 6.5, 3.95, sides=24, material=hw, v_scale=PAINT_UV[1],
                       u_scale=0.5, cap_uv=1.0 / 44.0)
        foot = Vector((NET_XB, y, NET_Z0 + 1.2))
        _tube(bm, [joint + stay * 6.0, foot], 3.2, paint, sides=24, cap_end=True, v0=0.2)
        brace_a = Vector((NET_XR - 52.0, y, ZB - 0.4))
        brace_b = joint + stay * 66.0
        _tube(bm, [brace_a, brace_b], 1.25, paint, sides=12, cap_start=True, cap_end=True)
        G.add_box(bm, (NET_XB, y, 2.8), (28.0, 25.0, 5.2), bevel=0.6, material=rub, scale=PAINT_UV)
        for sx in (-9.0, 9.0):
            for sy in (-8.0, 8.0):
                G.add_hex_bolt(bm, Vector((NET_XB + sx, y + sy, 5.4)), (0, 0, 1), 2.0, 1.0, hw)
        G.add_box(bm, (NET_XB + 22.0, y + side * 6.0, 6.5), (36.0, 22.0, 13.0), bevel=1.6, material=rub, scale=PAINT_UV,
                  segments=3)
        G.add_torus(bm, Vector((NET_XB + 22.0, y + side * 6.0, 13.0)), (0, 1, 0), 3.2, 0.55, major_sides=20,
                    minor_sides=6, material=hw)
        for sx, dy in ((38.0, 20.0), (38.0, -20.0)):
            base = Vector((NET_XB + sx, y + dy * 0.7, 0.0))
            tip = base + Vector((-0.45, side * 0.1, 1.0)).normalized() * 11.0
            G.add_cylinder(bm, base, tip, 0.8, sides=8, material=hw, v_scale=PAINT_UV[1], u_scale=0.2, cap_uv=0.05)
            G.add_torus(bm, tip, tip - base, 1.6, 0.35, major_sides=12, minor_sides=5, material=hw)
        # ground rail under the side net with pegs
        _tube(bm, [Vector((X0 + 12.0, y + side * 0.8, 2.6)), Vector((NET_XB, y + side * 0.8, 2.6))], 1.6, paint, sides=14,
              cap_start=True)
        for k in range(1, 4):
            _peg(bm, Vector((NET_XF + (NET_XB - NET_XF) * k / 4.0, y + side * 5.0, 0.0)), hw)
    # crossbar: a tube between the posts with clamp collars near each end and net clips along its back
    _tube(bm, [Vector((X0, -YP + POST_R - 2.0, ZB)), Vector((X0, YP - POST_R + 2.0, ZB))], POST_R, paint, sides=32,
          cap_start=True, cap_end=True, u_scale=1.0, v0=0.13, hint=(1, 0, 0), cap_uv=1.0 / 44.0)
    for sy in (-1.0, 1.0):
        yy = sy * (YP - POST_R - 11.0)
        G.add_cylinder(bm, Vector((X0, yy - 1.7, ZB)), Vector((X0, yy + 1.7, ZB)), POST_R + 0.7, sides=32, material=hw,
                       v_scale=PAINT_UV[1], u_scale=1.0, cap_uv=1.0 / 44.0)
        for k in range(3):
            a = math.radians(-60 + k * 60)
            base = Vector((X0 + math.cos(a) * (POST_R + 0.7), yy, ZB + math.sin(a) * (POST_R + 0.7)))
            G.add_hex_bolt(bm, base, (math.cos(a), 0, math.sin(a)), 2.0, 1.2, hw)
    for k in range(0, 22):
        yy = -YP + POST_R + 6.0 + k * (2 * YP - 2 * POST_R - 12.0) / 21.0
        _clip(bm, Vector((X0, yy, ZB)), Vector((1, 0, 0)), POST_R + 0.7, rub, axis=(0, 1, 0))
    # rear frame: top rail across the back of the roof, base rail across the ground, both on the stanchions
    _tube(bm, [Vector((NET_XR, -YP - 2.0, ZB)), Vector((NET_XR, YP + 2.0, ZB))], 2.0, paint, sides=16, cap_start=True,
          cap_end=True, v0=0.2)
    for k in range(0, 24):
        yy = -YP + 14.0 + k * (2 * YP - 28.0) / 23.0
        _clip(bm, Vector((NET_XR, yy, ZB)), Vector((0, 0, -1)), 2.7, rub, axis=(0, 1, 0))
    _tube(bm, [Vector((NET_XB, -YP - 1.0, 2.6)), Vector((NET_XB, YP + 1.0, 2.6))], 1.6, paint, sides=14, cap_start=True,
          cap_end=True)
    for k in range(1, 7):
        _peg(bm, Vector((NET_XB + 0.0, -YP + (2 * YP) * k / 7.0, 0.0)), hw)


# --- goal net ------------------------------------------------------------------------------------------------------
def build_goal_net(bm, m):
    """Roof, back and side panels of diamond-mesh netting with natural sag, hung inside the rear frame."""
    net, rope = m[NET], m[ROPE]
    width = 2 * YP

    def roof(u, v):
        sag = 8.5 * math.sin(math.pi * u) ** 0.9 * math.sin(math.pi * v) ** 0.7
        sag += 1.3 * wave(u, v, 0.5) * math.sin(math.pi * u) * math.sin(math.pi * v)
        return Vector((NET_XF + (NET_XR - NET_XF) * v, -YP + width * u, NET_ZT - sag))

    slope = Vector((NET_XB - NET_XR, NET_Z0 - NET_ZT)).normalized()                 # (x, z) along the back panel
    out = Vector((-slope.y, slope.x))                                                # outward, back and up

    def back(u, v):
        bulge = 6.5 * math.sin(math.pi * u) ** 0.8 * math.sin(math.pi * v) ** 0.7
        bulge += 1.2 * wave(u, v, 1.7) * math.sin(math.pi * u) * math.sin(math.pi * v)
        x = NET_XR + (NET_XB - NET_XR) * v + out.x * bulge
        z = NET_ZT + (NET_Z0 - NET_ZT) * v + out.y * bulge
        return Vector((x, -YP + width * u, z))

    def side_panel(sign):
        def f(u, v):
            outward = 5.0 * math.sin(math.pi * u) ** 0.8 * math.sin(math.pi * v) ** 0.7
            outward += 1.1 * wave(u, v, 2.9 + sign) * math.sin(math.pi * u) * math.sin(math.pi * v)
            xt = NET_XF + (NET_XR - NET_XF) * u
            xb = NET_XF + (NET_XB - NET_XF) * u
            return Vector((xt + (xb - xt) * v, sign * (YP + outward), NET_ZT + (NET_Z0 - NET_ZT) * v))
        return f

    kw = dict(uv_scale=GOAL_NET_UV, uv_rotate=45.0, v_from_end=True)
    roof_g = G.add_grid_surface(bm, roof, 38, 14, material=net, uv_origin=(0.13, 0.31), uv_scale=GOAL_NET_UV,
                                uv_rotate=45.0)
    back_g = G.add_grid_surface(bm, back, 38, 16, material=net, flip=True, uv_origin=(0.52, 0.07), **kw)
    left_g = G.add_grid_surface(bm, side_panel(-1.0), 16, 16, material=net, flip=True, uv_origin=(0.77, 0.45), **kw)
    right_g = G.add_grid_surface(bm, side_panel(1.0), 16, 16, material=net, uv_origin=(0.29, 0.83), **kw)

    def border(points, radius=0.5):
        G.add_tube(bm, [p.co.copy() for p in points], radius, sides=6, material=rope, v_scale=1.0 / 20.0, u_scale=1.0)

    border(roof_g[0])                                                                # along the crossbar
    border(roof_g[-1])                                                               # along the top rear rail
    border([row[0] for row in roof_g])
    border([row[-1] for row in roof_g])
    border(back_g[-1])                                                               # along the rear base rail
    for g in (left_g, right_g):
        border([row[0] for row in g])                                                # down the post
        border(g[-1])                                                                # along the side ground rail
        border([row[-1] for row in g])                                               # down the leaning stanchion


# --- ball-stop net and frame -----------------------------------------------------------------------------------------
STOP_X = C.BACKSTOP_X
STOP_HALF = C.BACKSTOP_HALF_WIDTH
STOP_H = C.BACKSTOP_HEIGHT
LEAN = math.tan(math.radians(1.6))                       # the poles lean slightly back, away from the pitch
POLE_BASE_X = STOP_X - 12.0
TOP_Z = STOP_H - 12.0                                    # cable height at the pole tops
CABLE_SAG = 34.0
RINGS = 33                                               # drop rings along the cable, one scallop between each pair
HALF_SPAN = STOP_HALF - 12.0
Z_FLAT = TOP_Z - CABLE_SAG * 0.5 - 24.0                  # height the level rows start from
D_MAX = Z_FLAT - 3.0                                     # the last row lies on the ground rope
NET_ROW_DEPTH = [0, 3, 7, 12, 18, 26, 36, 50, 70, 100, 150, 220, 320, 440, 580, 720, D_MAX]


def pole_x(z):
    return POLE_BASE_X + z * LEAN


def cable_z(u):
    return TOP_Z - 4.0 * CABLE_SAG * u * (1.0 - u)


def cable_x():
    return pole_x(TOP_Z) - 9.5


def _scallop_signs():
    signs = []
    for k in range(RINGS):
        signs.append((1.0 if math.sin(k * 2.399 + 0.7) > -0.15 else -1.0) * (0.55 + 0.45 * abs(math.sin(k * 1.713 + 0.3))))
    return signs


SCALLOP = _scallop_signs()


def top_edge(u):
    """Height of the net's scalloped top edge: it hangs from the drop rings, dipping between them."""
    s = u * RINGS
    f = s - math.floor(s)
    return cable_z(u) - 4.5 - 17.0 * (4.0 * f * (1.0 - f)) ** 0.85


def net_point(u, k):
    """Backstop net surface at span fraction u and row k (rows are level below the scalloped top)."""
    d = NET_ROW_DEPTH[k]
    w = smoothstep(0.0, 90.0, d)
    z = (top_edge(u) - d) * (1.0 - w) + (Z_FLAT - d) * w
    s = min(u * RINGS, RINGS - 1e-6)
    index = int(s)
    f = s - index
    fold = (13.0 * math.exp(-d / 210.0) + 2.4) * SCALLOP[index] * math.sin(math.pi * f) ** 1.2
    billow = 9.0 * math.sin(math.pi * u) ** 0.6 * (0.4 + 0.6 * math.sin(math.pi * min(1.0, d / 830.0)))
    sway = 2.5 * wave(u, d / 830.0, 4.1)
    x_top, x_bottom = cable_x() + 1.0, POLE_BASE_X - 8.0
    edge = smoothstep(0.0, 0.02, u) * smoothstep(0.0, 0.02, 1.0 - u)
    x = x_top + (x_bottom - x_top) * min(1.0, d / D_MAX) + (fold + billow * 0.55 + sway) * edge
    return Vector((x, -HALF_SPAN + 2.0 * HALF_SPAN * u, z))


def build_backstop_net(bm, m):
    net, strap = m[STOP_NET], m[STRAP]
    rows = len(NET_ROW_DEPTH)
    cols = 330
    grid = G.add_grid_surface(bm, lambda u, v: net_point(u, int(round(v * (rows - 1)))), cols, rows - 1, material=net,
                              uv_scale=STOP_NET_UV, uv_origin=(0.21, 0.44), uv_rotate=45.0, v_from_end=True,
                              v_samples=[k / (rows - 1) for k in range(rows)])
    G.add_tube(bm, [p.co.copy() for p in grid[-1]], 0.7, sides=6, material=strap, v_scale=1.0 / 20.0, u_scale=1.0)
    return grid


def build_backstop_frame(bm, m):
    paint, hw, strap, white = m[STOP_PAINT], m[HARDWARE], m[STRAP], m.get(ROPE, m[HARDWARE])
    for side in (-1.0, 1.0):
        y = side * STOP_HALF
        base = Vector((POLE_BASE_X, y, 0.0))
        # concrete footing collar, base plate and anchor bolts
        G.add_tube(bm, [base, base + Vector((0, 0, 4.0)), base + Vector((0, 0, 9.0))], [34.0, 34.0, 30.0], sides=40,
                   material=hw, cap_end=True, v_scale=PAINT_UV[1], u_scale=3.0, cap_uv=1.0 / 44.0)
        G.add_box(bm, (POLE_BASE_X, y, 10.4), (46.0, 46.0, 2.4), bevel=0.5, material=hw, scale=PAINT_UV)
        for sx in (-17.0, 17.0):
            for sy in (-17.0, 17.0):
                G.add_hex_bolt(bm, Vector((POLE_BASE_X + sx, y + sy, 11.6)), (0, 0, 1), 3.2, 2.2, hw)
        # dark steel pole leaning back 1.6 degrees: stout lower tube, telescopic joint, slimmer upper tube
        zs = [11.6, 349.0, 350.5, 352.0, 372.0, 373.5, 375.0, TOP_Z + 6.0, STOP_H - 6.0]
        rs = [9.6, 9.6, 10.1, 10.4, 10.4, 10.1, 8.4, 7.8, 7.4]
        _tube(bm, [Vector((pole_x(z), y, z)) for z in zs], rs, paint, sides=32, u_scale=1.0, v0=0.3 if side < 0 else 0.0,
              hint=(1, 0, 0))
        capz = [STOP_H - 6.0, STOP_H - 4.6, STOP_H - 2.0, STOP_H - 0.5, STOP_H]
        capr = [8.0, 8.5, 8.0, 5.8, 0.4]
        _tube(bm, [Vector((pole_x(z), y, z)) for z in capz], capr, hw, sides=32, cap_end=True, u_scale=1.0,
              cap_uv=1.0 / 44.0)
        # head fitting on the pitch side of the pole top: plate, thimble and shackle for the cable
        hx = pole_x(TOP_Z) - 9.5
        G.add_box(bm, (hx - 2.5, y, TOP_Z), (5.0, 7.0, 12.0), bevel=0.5, material=hw, scale=PAINT_UV)
        G.add_torus(bm, Vector((hx - 6.0, y - side * 1.5, TOP_Z)), (1, 0, 0), 3.6, 0.8, major_sides=20, minor_sides=8,
                    material=hw)
        for dz in (-4.0, 4.0):
            G.add_hex_bolt(bm, Vector((hx - 5.0 + 3.5, y, TOP_Z + dz)), (-1, 0, 0), 2.4, 1.3, hw)
        # black webbing strap down the net edge with ring clips, ground anchor ring
        edge_y = y - side * 12.5
        G.add_box(bm, (net_point(0.0, 5).x + 0.2, edge_y, (TOP_Z - 20.0) * 0.5 + 6.0), (0.5, 7.5, TOP_Z - 40.0),
                  material=strap, scale=1.0 / 40.0)
        for k in range(0, 17):
            z = 24.0 + k * (TOP_Z - 70.0) / 16.0
            G.add_torus(bm, Vector((pole_x(z) - 10.0, edge_y, z)), (1, 0, 0), 2.1, 0.38, major_sides=14, minor_sides=5,
                        material=hw)
        G.add_torus(bm, Vector((POLE_BASE_X - 22.0, y - side * 26.0, 3.0)), (0, 0, 1), 4.8, 0.9, major_sides=20,
                    minor_sides=6, material=hw)
    # top cable: a catenary of wire between the pole heads, with a drop ring at every scallop
    cx = cable_x()
    cable = []
    for i in range(0, 121):
        u = i / 120.0
        cable.append(Vector((cx, -HALF_SPAN - 8.0 + (2 * HALF_SPAN + 16.0) * u, cable_z(u) + 1.4)))
    G.add_tube(bm, cable, 0.75, sides=8, material=hw, cap_start=True, cap_end=True, v_scale=1.0 / 20.0, u_scale=1.0)
    for k in range(0, RINGS + 1):
        u = k / RINGS
        G.add_torus(bm, Vector((cx, -HALF_SPAN + 2 * HALF_SPAN * u, cable_z(u) - 0.8)), (0, 1, 0), 2.5, 0.42,
                    major_sides=16, minor_sides=5, material=hw)
    # vertical support ropes every eighth of the span: white rope with a black sleeve over the top 120 cm
    for j in range(1, 8):
        u = j / 8.0
        pts_rope, pts_sleeve = [], []
        for k in range(len(NET_ROW_DEPTH)):
            p = net_point(u, k)
            p.x -= 2.6
            pts_rope.append(p)
            if NET_ROW_DEPTH[k] <= 120.0:
                pts_sleeve.append(p.copy())
        top = Vector((cx, pts_rope[0].y, cable_z(u) - 3.0))
        pts_rope[0] = top
        G.add_tube(bm, pts_rope, 0.55, sides=6, material=white, v_scale=1.0 / 20.0, u_scale=1.0)
        G.add_tube(bm, [top] + pts_sleeve[1:], 1.35, sides=8, material=strap, cap_start=True, cap_end=True,
                   v_scale=1.0 / 20.0, u_scale=1.0)
    # bottom rope along the ground with pegs
    G.add_tube(bm, [Vector((POLE_BASE_X - 6.0, -HALF_SPAN, 3.0)), Vector((POLE_BASE_X - 6.0, HALF_SPAN, 3.0))], 1.1,
               sides=8, material=strap, cap_start=True, cap_end=True, v_scale=1.0 / 20.0, u_scale=1.0)
    for k in range(0, 13):
        _peg(bm, Vector((POLE_BASE_X - 6.0, -STOP_HALF + 120.0 + k * (2 * STOP_HALF - 240.0) / 12.0, 0.0)), hw)
