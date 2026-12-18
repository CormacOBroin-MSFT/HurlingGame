"""Details and dressing: scoreboard, flagpoles and flags, bins, steward posts, turnstile block, signage, tunnels, gutters."""

import math

import numpy as np

import BuildStadiumAtlasData as AT
import BuildStadiumConfig as C
import BuildStadiumGeo as G
import BuildStadiumParts as PT
import BuildStadiumMainStand as MS

SCORE_X, SCORE_Y = -9300.0, -400.0  # behind the -X end terrace? no: set below per layout


def scoreboard(seed=61):
    """Electronic scoreboard on a steel frame above the +X end terrace back wall (faces the pitch, -X)."""
    geo = G.Geo("SM_Stadium_Scoreboard", seed=seed)
    cx = C.END_FRONT_X + 30 + C.END_STEPS * C.END_GOING + 260.0 + 150.0     # behind the terrace back wall
    cy = 0.0
    z0 = 760.0                                                              # underside of the cabinet
    W, H, D = 1000.0, 340.0, 60.0
    # twin lattice legs
    for sy in (-1, 1):
        y = cy + sy * (W / 2 - 80.0)
        geo.slab(cx - 50, cx + 50, y - 50, y + 50, 0.0, 22.0, "ConcreteWall", chamfer=1.5, dirt=0.4)
        for dx in (-30.0, 30.0):
            geo.tubes([(cx + dx, y - 30.0, 22.0)], [(cx + dx, y - 30.0, z0 + 20.0)], 5.0, "SteelGalv", sides=10)
            geo.tubes([(cx + dx, y + 30.0, 22.0)], [(cx + dx, y + 30.0, z0 + 20.0)], 5.0, "SteelGalv", sides=10)
        zs = np.linspace(22.0, z0, 8)
        for a, b in zip(zs[:-1], zs[1:]):
            geo.tubes([(cx - 30.0, y - 30.0, a)], [(cx + 30.0, y - 30.0, b)], 2.2, "SteelGalv", sides=6)
            geo.tubes([(cx + 30.0, y + 30.0, a)], [(cx - 30.0, y + 30.0, b)], 2.2, "SteelGalv", sides=6)
        geo.tubes([(cx - 30.0, y - 30.0, 22.0)], [(cx - 30.0, y + 30.0, 22.0)], 2.2, "SteelGalv", sides=6)
    # cabinet body (front face 2 cm behind the panel plane), surround frame bars standing proud of the panels
    body_front = cx - D / 2 + 2.0
    geo.slab(body_front, cx + D / 2, cy - W / 2, cy + W / 2, z0, z0 + H, "SteelDark", chamfer=1.5, dirt=0.15)
    fx = cx - D / 2                                    # panel plane (blank emissive screens)
    frame_front = fx - 4.5
    bars = [(-W / 2, -W / 2 + 40.0, z0, z0 + H), (W / 2 - 40.0, W / 2, z0, z0 + H),
            (-W / 2 + 40.0, W / 2 - 40.0, z0 + H - 25.0, z0 + H), (-W / 2 + 40.0, W / 2 - 40.0, z0, z0 + 12.0),
            (-W / 2 + 40.0, W / 2 - 40.0, z0 + H - 105.0, z0 + H - 90.0), (-W / 2 + 40.0, W / 2 - 40.0, z0 + 45.0, z0 + 55.0),
            (-40.0, 40.0, z0 + 55.0, z0 + H - 105.0)]
    for ya, yb, za, zb in bars:
        geo.slab(frame_front, fx + 1.0, cy + ya, cy + yb, za, zb, "SteelWhite", chamfer=0.6, dirt=0.1)
    panels = [("ScoreHeader", -W / 2 + 40.0, W / 2 - 40.0, z0 + H - 90.0, z0 + H - 25.0),
              ("ScoreLeft", -W / 2 + 40.0, -40.0, z0 + 55.0, z0 + H - 105.0),
              ("ScoreRight", 40.0, W / 2 - 40.0, z0 + 55.0, z0 + H - 105.0),
              ("ScoreFooter", -W / 2 + 40.0, W / 2 - 40.0, z0 + 12.0, z0 + 45.0)]
    uvs = [[0, 0], [1, 0], [1, 1], [0, 1]]
    for name, ya, yb, za, zb in panels:
        quad = np.array([[fx, cy + yb, za], [fx, cy + ya, za], [fx, cy + ya, zb], [fx, cy + yb, zb]])
        geo.add(quad, [[0, 1, 2], [0, 2, 3]], "ScorePanel", uv0=np.array(uvs), dirt=0.0)
    # cooling vents and a maintenance gantry on the back
    for y in np.linspace(-W / 2 + 80.0, W / 2 - 80.0, 6):
        geo.slab(cx + D / 2, cx + D / 2 + 3.0, cy + y - 22.0, cy + y + 22.0, z0 + 120.0, z0 + 190.0, "SteelGalv", chamfer=0.5)
    geo.slab(cx + D / 2, cx + D / 2 + 80.0, cy - W / 2, cy + W / 2, z0 - 4.0, z0 + 2.0, "SteelGalv", chamfer=0.4)
    rail = np.array([[cx + D / 2 + 80.0, cy - W / 2, z0 + 100.0], [cx + D / 2 + 80.0, cy + W / 2, z0 + 100.0]])
    geo.tubes(rail[:1], rail[1:], 2.2, "SteelGalv", sides=6)
    # roof canopy over the top
    geo.slab(cx - D / 2 - 18.0, cx + D / 2 + 18.0, cy - W / 2 - 10.0, cy + W / 2 + 10.0, z0 + H + 8.0, z0 + H + 14.0, "SteelWhite", chamfer=0.8)
    # Camera clearance bounds (PT P8a): canopy front to the back gantry, canopy half-width, underside and canopy top.
    bounds = dict(front_x=cx - D / 2 - 18.0, back_x=cx + D / 2 + 80.0, half_width_y=W / 2 + 10.0, bottom_z=z0, top_z=z0 + H + 14.0)
    return dict(geo=geo, position=(cx, cy, z0), bounds=bounds)


def flags(seed=71):
    """Flagpoles on the main-stand roof (poles) and flat waving flags (static meshes, own geo)."""
    poles = G.Geo("SM_Stadium_Flagpoles", seed=seed)
    flag = G.Geo("SM_Stadium_Flags", seed=seed + 1)
    xs = [-6600.0, -3300.0, -1100.0, 1100.0, 3300.0, 6600.0]
    layout = []
    for i, x in enumerate(xs):
        y = MS.ROOF_TIP_Y + 120.0
        z0 = MS.roof_line(MS.ROOF_TIP_Y, "top") + 80.0
        h = 650.0
        poles.slab(x - 12, x + 12, y - 12, y + 12, z0 - 30.0, z0, "SteelGalv", chamfer=0.8)
        poles.lathe([(5.0, z0), (4.0, z0 + h)], (x, y, 0.0), "SteelWhite", sides=12, smooth=True, dirt=0.1)
        poles.lathe([(0.0, z0 + h), (7.0, z0 + h), (7.0, z0 + h + 14.0), (0.0, z0 + h + 20.0)], (x, y, 0.0), "SignGold", sides=12, smooth=True)
        poles.tubes([(x, y, z0 + 120.0)], [(x + 28.0, y, z0 + 120.0)], 1.4, "SteelGalv", sides=6)
        poles.tubes([(x, y, z0 + h - 40.0)], [(x + 28.0, y, z0 + h - 40.0)], 1.4, "SteelGalv", sides=6)
        # flag: 270 x 180 cm, hung from the pole, rippling in the prevailing wind toward +X
        fw, fh = 270.0, 180.0
        nu, nv = 18, 6
        u = np.linspace(0, 1, nu)[:, None] * np.ones((1, nv))
        v = np.ones((nu, 1)) * np.linspace(0, 1, nv)[None, :]
        phase = i * 1.7
        amp = 16.0 * u * (0.6 + 0.4 * np.sin(v * 3.0 + phase))
        X = x + 30.0 + u * fw * (1.0 - 0.05 * np.sin(u * 6 + phase) ** 2)
        Y = y + amp * np.sin(u * 8.5 - phase) + 8.0 * u * np.sin(v * 4.0)
        Zc = z0 + h - 30.0 - v * fh - 6.0 * u * u
        cloth_uv = np.stack([u, v], axis=-1).reshape(-1, 2)
        uv = np.stack([u, 1.0 - v], axis=-1).reshape(-1, 2)
        design = i % AT.FLAG_CELLS
        uv[:, 0] = (design + uv[:, 0]) / AT.FLAG_CELLS
        flag.grid(X, Y, Zc, "Flag", smooth=True, uv0=uv, uv1=cloth_uv, dirt=0.0, ao=1.0)
        flag.grid(X, Y, Zc, "Flag", smooth=True, flip=True, uv0=uv, uv1=cloth_uv, dirt=0.0, ao=1.0)
        layout.append(dict(x=x, y=y, z=z0 + h))
    return dict(poles=poles, flag=flag, layout=layout)


def bin_template():
    parts = []
    for r0, r1, z0, z1 in ((22.0, 24.0, 0.0, 82.0), (24.0, 26.0, 82.0, 90.0)):
        pass


def small_props(seed=81):
    """Wheelie bins, steward posts, turnstile block, wayfinding signs, cable trays, tunnel doors and gates."""
    geo = G.Geo("SM_Stadium_Details", seed=seed)
    rng = geo.rng
    # concourse-side details are placed near the far stand rear and ends; perimeter dressing near the touchline
    # -- steward posts (standing stands with high-vis tops) along the far hoardings
    for x in (-4000.0, -2300.0, 2300.0, 4000.0, 5800.0, -5800.0):
        y = 5000.0
        geo.tubes([(x, y, C.WALK_Z)], [(x, y, 96.0)], 2.6, "SteelDark", sides=10)
        geo.lathe([(0, 96.0), (11.0, 96.0), (11.0, 108.0), (0, 108.0)], (x, y, 0.0), "SignGold", sides=12, smooth=False)
    # -- litter bins and wheelie bins behind the far stand and at the ends
    for x in np.linspace(-6500.0, 6500.0, 9):
        y = 8000.0
        geo.boxes([(x, y, 55.0)], [(58.0, 70.0, 110.0)], "BinGreen", chamfer=3.0)
        geo.boxes([(x, y + 1.0, 112.0)], [(61.0, 74.0, 6.0)], "BinGreen", chamfer=1.5)
        for wx in (-24.0, 24.0):
            geo.tubes([(x + wx, y + 30.0, 12.0)], [(x + wx, y + 38.0, 12.0)], 9.0, "SteelDark", sides=10)
    # -- turnstile block at the rear corner: a row of rotating gates in a steel housing
    tx, ty = 3500.0, 9300.0
    geo.slab(tx - 800.0, tx + 800.0, ty - 150.0, ty + 150.0, 0.0, 260.0, "Brick", chamfer=1.5)
    geo.slab(tx - 830.0, tx + 830.0, ty - 180.0, ty + 180.0, 260.0, 280.0, "SteelWhite", chamfer=1.5)
    for i in range(6):
        x = tx - 650.0 + i * 260.0
        geo.slab(x - 45.0, x + 45.0, ty - 160.0, ty - 100.0, 0.0, 110.0, "SteelGalv", chamfer=1.0)
        for k in range(3):
            ang = math.radians(k * 120.0 + 20.0)
            geo.tubes([(x, ty - 130.0, 100.0)], [(x + 45.0 * math.cos(ang), ty - 130.0, 100.0 + 45.0 * math.sin(ang))], 2.4, "SteelGalv", sides=8)
        geo.slab(x + 55.0, x + 65.0, ty - 180.0, ty - 90.0, 0.0, 230.0, "SteelGalv", chamfer=0.5)
    geo.slab(tx - 800.0, tx + 800.0, ty - 190.0, ty - 150.0, 0.0, 6.0, "ConcreteWall", chamfer=0.8)
    # -- cable tray and downpipes along the rear wall and under the press box
    wall_y = C.FAR_FRONT_Y + C.GOING * C.FAR_ROWS + 300.0
    for z in (845.0, 905.0):
        geo.beams([[C.FAR_X0, wall_y - 5.0, z]], [[C.FAR_X1, wall_y - 5.0, z]], 20.0, 3.0, "SteelGalv")
    for x in np.linspace(-6600.0, 6600.0, 12):
        geo.tubes([(x, wall_y + 4.0, 30.0)], [(x, wall_y + 4.0, 900.0)], 3.6, "SteelGalv", sides=10)
        geo.boxes([(x, wall_y + 2.0, 20.0)], [(20.0, 14.0, 40.0)], "SteelGalv", chamfer=0.8)
    # -- wayfinding signs on posts and on the rear wall
    sign_rows = []
    for i, name in enumerate(["BLOCK_A", "BLOCK_B", "BLOCK_C", "BLOCK_D", "BLOCK_E", "BLOCK_F"]):
        x = -5100.0 + i * 2050.0
        sign_rows.append((name, x, wall_y - 8.0, 250.0, 0.0))
    for x, name in ((-6000.0, "FIRST AID"), (6000.0, "TOILETS"), (0.0, "PRESS"), (-3000.0, "TUNNEL"), (3000.0, "TURNSTILE")):
        sign_rows.append((name, x, wall_y - 8.0, 330.0, 0.0))
    for name, x, y, z, yaw in sign_rows:
        u0, u1, v0, v1 = AT.sign_uv(name)
        w = 90.0 if name.startswith("BLOCK") else 140.0
        h = 90.0 if name.startswith("BLOCK") else 70.0
        quad = np.array([[x - w / 2, y, z - h / 2], [x + w / 2, y, z - h / 2], [x + w / 2, y, z + h / 2], [x - w / 2, y, z + h / 2]])
        geo.add(quad[::-1], np.array([[0, 2, 1], [0, 3, 2]]), "SignAtlas", uv0=np.array([[u1, v0], [u0, v0], [u0, v1], [u1, v1]]), dirt=0.0)
        geo.slab(x - w / 2 - 2.0, x + w / 2 + 2.0, y, y + 2.5, z - h / 2 - 2.0, z + h / 2 + 2.0, "SteelWhite", chamfer=0.4, dirt=0.1)
    # -- main-stand player tunnel mouth (crisp concrete portal matching major GAA grounds), centred on halfway line
    tx0, tx1 = -210.0, 210.0
    geo.slab(tx0 - 32.0, tx0, C.FAR_FRONT_Y - 125.0, C.FAR_FRONT_Y + 45.0, 0.0, 255.0, "ConcreteWall", chamfer=1.2)
    geo.slab(tx1, tx1 + 32.0, C.FAR_FRONT_Y - 125.0, C.FAR_FRONT_Y + 45.0, 0.0, 255.0, "ConcreteWall", chamfer=1.2)
    geo.slab(tx0 - 34.0, tx1 + 34.0, C.FAR_FRONT_Y - 130.0, C.FAR_FRONT_Y + 45.0, 255.0, 286.0, "ConcreteWall", chamfer=1.6)
    geo.slab(tx0 - 36.0, tx1 + 36.0, C.FAR_FRONT_Y - 134.0, C.FAR_FRONT_Y - 124.0, 276.0, 290.0, "SteelDark", chamfer=0.8)
    # -- lockable steel gates in the end walls
    for gx in (-7280.0, 7280.0):
        geo.slab(gx - 6.0, gx + 6.0, C.FAR_FRONT_Y - 20.0, C.FAR_FRONT_Y + 160.0, 0.0, 230.0, "SteelDark", chamfer=0.8)
        geo.tubes([(gx, C.FAR_FRONT_Y + 30.0, 100.0)], [(gx, C.FAR_FRONT_Y + 60.0, 100.0)], 2.0, "SteelGalv", sides=6)
    return dict(geo=geo)
