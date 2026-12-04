"""Hair, headwear, glasses and scarves for crowd members, fitted to each body's measured head sections (rest pose, cm).

Hair is an offset shell of the scalp cut at a style-specific hairline (long styles add lofted locks); hats are lofted rings that
follow the real head cross-section at every height, so they fit adults, teenagers and children alike. Everything returns
``BuildCrowdGarments.Part`` objects (UV rules into atlas islands, rigid to the head or skinned to the nearest body surface).
"""

import math

import numpy as np

from BuildCrowdGarments import Part, UVRule, unit
from BuildCrowdMesh import fbm3, loft, smoothstep, tube, uv_sphere

ALL = lambda c: np.ones(len(c["tris"]), dtype=bool)


class HeadFit:
    """Head cross-sections (centre y, half width, half length) by height and helpers for head-centred angles."""

    def __init__(self, rest):
        self.rest = rest
        lm = rest.head
        mask = np.isin(rest.dom, ("head", "neck")) & (rest.P[:, 2] > lm["chin_z"] - 3.0)
        self.P = rest.P[mask]
        self.eye_z, self.top_z, self.chin_z = lm["eye_z"], lm["top_z"], lm["chin_z"]
        self.yc = lm["yc"]

    def section(self, z):
        z = min(z, self.top_z - 1.2)
        q = self.P[np.abs(self.P[:, 2] - z) < 0.9]
        if len(q) < 8:
            q = self.P[np.argsort(np.abs(self.P[:, 2] - z))[:24]]
        hw = float(np.percentile(np.abs(q[:, 0]), 90))
        y0, y1 = float(np.percentile(q[:, 1], 3)), float(np.percentile(q[:, 1], 97))
        return (y0 + y1) / 2, hw, (y1 - y0) / 2

    def angle(self, p):
        """Degrees around the head axis: 0 at the front (-Y), +90 at the character's left (+X), 180 at the back."""
        return np.degrees(np.arctan2(p[:, 0], -(p[:, 1] - self.yc)))


def cylinder_uv(fit, z0, z1):
    def fn(P):
        ang = np.radians(fit.angle(P))
        return np.stack([(ang / (2 * math.pi) + 0.5) % 1.0, np.clip((P[:, 2] - z0) / (z1 - z0), 0.0, 1.0)], axis=1)
    return fn


def dome(fit, z_band, rise, ease, crown_over=0.0, front_over=0.0, back_over=0.0, lift_back=0.0, steps=7, ring_n=28, power=1.0):
    """Rounded dome of rings that follows the head sections upward from ``z_band``; closed with a cap polygon."""
    rings = []
    angle = np.linspace(0, 2 * math.pi, ring_n, endpoint=False)
    for k in range(steps + 1):
        t = k / steps
        z = z_band + rise * math.sin(t * math.pi / 2 * 0.98) ** power
        yc, hw, hl = fit.section(min(z, fit.top_z - 1.6))
        shrink = math.cos(t * math.pi / 2 * 0.985) ** 0.55
        over = ease + crown_over * math.sin(min(t * 1.4, 1.0) * math.pi / 2)
        ramp = math.sin(min(t * 1.6, 1.0) * math.pi / 2)
        x = -(hw + over) * shrink * np.sin(angle)
        y = (yc - (hl + over) * shrink * np.cos(angle) - front_over * np.maximum(0.0, -np.cos(angle)) * ramp
             + back_over * np.maximum(0.0, np.cos(angle)) * ramp)
        rings.append(np.stack([x, y, z - lift_back * np.maximum(0.0, np.cos(angle)) * (1 - t)], axis=1))
    return loft(rings, cap_end=True)


# --- hair ----------------------------------------------------------------------------------------------------------------
# hairline heights (cm above eye level) at the front / temple / nape, shell ease on top / sides, noise, long-hair extras
HAIR_STYLES = {
    "crop": dict(front=6.6, temple=3.6, nape=-6.0, top=0.45, side=0.30, noise=0.12, tris=420),
    "short": dict(front=7.4, temple=4.2, nape=-5.0, top=1.5, side=0.8, noise=0.35, tris=520),
    "quiff": dict(front=8.2, temple=4.4, nape=-5.2, top=2.8, side=1.0, noise=0.55, tris=640, front_lift=1.6),
    "older": dict(front=8.8, temple=3.5, nape=-4.5, top=0.9, side=0.7, noise=0.30, tris=480, receding=1.0),
    "curly": dict(front=7.6, temple=4.0, nape=-3.5, top=3.4, side=2.3, noise=1.3, tris=700),
    "bob": dict(front=7.4, temple=0.5, nape=-9.0, top=1.8, side=2.2, noise=0.45, tris=720, locks=9.0, arc=62),
    "long": dict(front=7.2, temple=0.2, nape=-8.0, top=1.8, side=1.4, noise=0.5, tris=780, locks=24.0, arc=62),
    "ponytail": dict(front=7.4, temple=3.6, nape=-4.0, top=1.4, side=0.9, noise=0.4, tris=640, tail=15.0),
    "child_short": dict(front=6.8, temple=3.0, nape=-5.0, top=1.4, side=0.9, noise=0.4, tris=420),
    "child_long": dict(front=6.8, temple=0.5, nape=-8.0, top=1.5, side=1.2, noise=0.45, tris=660, locks=13.0, arc=62),
    "bald": None,
}


def hair(rest, style, fit=None, seed=0):
    st = HAIR_STYLES[style]
    if st is None:
        return []
    fit = fit or HeadFit(rest)
    eye_z = fit.eye_z
    mesh = rest.mesh.select(np.isin(rest.dom, ("head", "neck")) & (rest.P[:, 2] > eye_z - 16.0))
    ang = np.abs(fit.angle(mesh.v))
    line = eye_z + np.interp(ang, [0, 30, 55, 85, 115, 180],
                             [st["front"], st["front"] - 0.6, st["temple"], st["temple"] - 0.5, st["nape"] + 2.0, st["nape"]])
    if st.get("receding"):
        line = line + smoothstep(55, 0, ang) * 1.8
    line = line + 0.9 * fbm3(np.column_stack([mesh.v[:, 0], mesh.v[:, 1], mesh.v[:, 2] * 0.0]), 2.2, 3, seed + 3)
    mesh = mesh.clip_field(line - mesh.v[:, 2])
    top_weight = smoothstep(eye_z + 2.0, fit.top_z - 1.0, mesh.v[:, 2])
    ease = st["side"] + (st["top"] - st["side"]) * top_weight
    if st.get("front_lift"):
        ease = ease + st["front_lift"] * smoothstep(45, 0, np.abs(fit.angle(mesh.v))) * top_weight
    base = mesh.v.copy()
    mesh.v = base + mesh.vertex_normals() * (ease + st["noise"] * fbm3(base, 1.6, 3, seed + 7))[:, None]
    mesh.relax(2, 0.4)
    z0, z1 = float(mesh.v[:, 2].min()), float(mesh.v[:, 2].max())
    cap_uv = cylinder_uv(fit, z0 - 1.0, z1 + 1.0)
    rules = [UVRule("hair_cap", ALL, cap_uv)]
    if st.get("locks"):
        loop = max(mesh.boundary_loops(), key=len)
        pts = mesh.v[loop]
        angle = fit.angle(pts)
        keep = np.abs(angle) > st["arc"]
        arc = pts[keep]
        arc_angle = np.where(angle[keep] < 0, angle[keep] + 360.0, angle[keep])
        arc = arc[np.argsort(arc_angle)]
        pick = np.array([arc[int(round(k))] for k in np.linspace(0, len(arc) - 1, 16)])
        out = unit(np.column_stack([pick[:, 0], pick[:, 1] - fit.yc, np.zeros(len(pick))]))
        down = np.array([0.0, 0.0, -1.0])
        length = st["locks"] * (0.75 + 0.25 * np.cos(np.radians(np.linspace(-60, 60, 16))))[:, None]
        locks = loft([pick, pick + down * length * 0.33 + out * 1.5, pick + down * length * 0.70 + out * 2.0,
                      pick + down * length + out * 1.4], closed=False)
        locks.f = [tuple(reversed(f)) for f in locks.f]
        mesh = mesh.merge(locks)
        long_uv = lambda P: np.stack([(np.radians(fit.angle(P)) / (2 * math.pi) + 0.5) % 1.0,
                                      np.clip(1.0 - (P[:, 2] - (z0 - st["locks"] - 2)) / (st["locks"] + 4), 0, 1)], axis=1)
        is_lock = lambda c: c["P"][c["tris"]].mean(axis=1)[:, 2] < z0 - 0.3
        rules = [UVRule("hair_long", is_lock, long_uv)] + rules
    if st.get("tail"):
        yc, hw, hl = fit.section(fit.top_z - 4.0)
        centre = np.array([0.0, yc + hl + 1.2, fit.top_z - 5.0])
        path = np.array([centre, centre + [0, 2.2, -2.5], centre + [0, 3.4, -8.0], centre + [0, 3.0, -st["tail"]]])
        mesh = mesh.merge(tube(path, np.array([1.5, 1.7, 1.5, 0.7]), 7, cap=True)).merge(uv_sphere(centre + [0, 0.6, 0], (3.0, 3.0, 3.0), 5, 8))
    return [Part(f"hair_{style}", mesh, "hair", rules, st["tris"])]


# --- hats --------------------------------------------------------------------------------------------------------------------
def visor(front, z, width, length, thick, sag, bend):
    """Curved stiff peak hanging off the front of a cap: a thin double sheet."""
    cols = np.linspace(-width / 2, width / 2, 9)
    rows = np.linspace(0, length, 4)
    sheet = []
    for r in rows:
        f = r / length
        sheet.append([[x * (1 - 0.18 * f * f), front - r, z + 0.6 + 1.0 * (1 - f) - sag * f ** 1.6 - bend * (x / (width / 2)) ** 2 * (0.4 + 0.6 * f)]
                      for x in cols])
    top = loft(sheet, closed=False)
    under = loft([[[p[0], p[1], p[2] - thick] for p in row] for row in sheet], closed=False)
    under.f = [tuple(reversed(f)) for f in under.f]
    return top.merge(under)


def beanie(rest, fit=None, seed=0, pompom=False, low=0.0):
    fit = fit or HeadFit(rest)
    z_band = fit.eye_z + 0.024 * rest.H - low
    rise = fit.top_z - z_band + 2.2
    mesh = dome(fit, z_band, rise, 1.5, crown_over=0.7, back_over=0.4, lift_back=0.6, steps=6)
    yc, hw, hl = fit.section(z_band + 0.2)
    angle = np.linspace(0, 2 * math.pi, 28, endpoint=False)
    loop = np.stack([-(hw + 1.4) * np.sin(angle), yc - (hl + 1.4) * np.cos(angle), np.full(28, z_band + 0.2)], axis=1)
    out = unit(np.column_stack([loop[:, 0], loop[:, 1] - yc, np.zeros(28)]))
    up = np.array([0.0, 0.0, 1.0])
    cuff = loft([loop - up * 0.4 + out * 0.2, loop + out * 1.1, loop + up * 3.4 + out * 1.1, loop + up * 3.6 + out * 0.2,
                 loop + up * 3.4 + out * -0.2][::-1])
    mesh = mesh.merge(cuff)
    rules = []
    if pompom:
        top = np.array([0.0, yc, z_band + rise + 0.6])
        mesh = mesh.merge(uv_sphere(top, (3.6, 3.6, 3.4), 6, 10))
        rules.append(UVRule("pompom", lambda c: c["P"][c["tris"]].mean(axis=1)[:, 2] > z_band + rise - 0.5, lambda P: np.stack(
            [(np.arctan2(P[:, 0], P[:, 1] - yc) / (2 * math.pi)) % 1.0, np.clip((P[:, 2] - (z_band + rise - 3)) / 9.0, 0, 1)], axis=1)))
    rules.append(UVRule("beanie", ALL, cylinder_uv(fit, z_band - 1.0, z_band + rise + 1.0)))
    return [Part("beanie", mesh, "cloth", rules, 540, bone="head")]


def flat_cap(rest, fit=None, seed=0):
    fit = fit or HeadFit(rest)
    z_band = fit.eye_z + 0.032 * rest.H
    body = dome(fit, z_band, 4.6, 1.0, crown_over=2.4, front_over=1.6, back_over=0.4, steps=5, power=0.8)
    yc, hl = fit.section(z_band + 0.5)[0], fit.section(z_band + 0.5)[2]
    front = yc - hl - 0.4
    mesh = body.merge(visor(front, z_band, 10.5, 6.2, 0.45, 0.9, 0.55))
    is_peak = lambda c: (c["P"][c["tris"]].mean(axis=1)[:, 1] < front + 0.3) & (c["P"][c["tris"]].mean(axis=1)[:, 2] < z_band + 1.2)
    peak_uv = lambda P: np.stack([0.5 + P[:, 0] / 14.0, np.clip((front - P[:, 1]) / 8.0, 0, 1)], axis=1)
    rules = [UVRule("peak", is_peak, peak_uv), UVRule("flatcap", ALL, cylinder_uv(fit, z_band - 1.0, z_band + 7.0))]
    return [Part("flatcap", mesh, "cloth", rules, 460, bone="head")]


def base_cap(rest, fit=None, seed=0, backwards=False):
    fit = fit or HeadFit(rest)
    z_band = fit.eye_z + 0.030 * rest.H
    body = dome(fit, z_band, 7.2, 1.2, crown_over=0.9, back_over=0.3, steps=6, power=0.85)
    yc, hl = fit.section(z_band + 0.5)[0], fit.section(z_band + 0.5)[2]
    front = yc - hl - 0.6
    mesh = body.merge(visor(front, z_band, 16.0, 8.4, 0.4, 2.3, 0.9)).merge(uv_sphere(np.array([0.0, yc, z_band + 7.9]), (0.9, 0.9, 0.6), 3, 6))
    if backwards:
        mesh.v[:, 1] = 2 * yc - mesh.v[:, 1]
    fy = (lambda y: y) if not backwards else (lambda y: 2 * yc - y)
    is_peak = lambda c: (fy(c["P"][c["tris"]].mean(axis=1)[:, 1]) < front + 0.3) & (c["P"][c["tris"]].mean(axis=1)[:, 2] < z_band + 1.8)
    peak_uv = lambda P: np.stack([0.5 + P[:, 0] / 18.0, np.clip(np.abs(front - fy(P[:, 1])) / 9.0, 0, 1)], axis=1)
    rules = [UVRule("peak", is_peak, peak_uv), UVRule("basecap", ALL, cylinder_uv(fit, z_band - 1.0, z_band + 9.0))]
    return [Part("basecap", mesh, "cloth", rules, 560, bone="head")]


# --- glasses -----------------------------------------------------------------------------------------------------------------
def glasses(rest, fit=None, style="round"):
    fit = fit or HeadFit(rest)
    lm = rest.head
    y_front = lm["y_front"] - 0.9
    r = 2.5 if rest.H > 150 else 2.2
    w, h = r * (1.08 if style == "square" else 1.0), r * (0.78 if style == "square" else 1.0)
    side_x = fit.section(lm["eye_z"])[1] + 0.9
    mesh = None
    for sx in (-1, 1):
        cx, cz = sx * lm["eye_x"], lm["eye_z"] - 0.2
        angle = np.linspace(0, 2 * math.pi, 15)
        frame = tube(np.stack([cx + w * np.cos(angle), np.full(15, y_front), cz + h * np.sin(angle)], axis=1), 0.13, 4, cap=False)
        arm = tube(np.array([[cx + sx * w, y_front + 0.2, cz + 0.4], [sx * side_x, y_front + 5.0, cz + 0.5],
                             [sx * side_x, lm["y_back"] - 7.0, cz - 0.4]]), 0.11, 4, cap=True)
        mesh = frame.merge(arm) if mesh is None else mesh.merge(frame).merge(arm)
    bridge = tube(np.array([[-lm["eye_x"] + w, y_front, lm["eye_z"] + 0.4], [0, y_front - 0.5, lm["eye_z"] + 0.9],
                            [lm["eye_x"] - w, y_front, lm["eye_z"] + 0.4]]), 0.13, 4, cap=True)
    mesh = mesh.merge(bridge)
    return [Part("glasses", mesh, "metal", [UVRule("glasses", ALL, lambda P: np.full((len(P), 2), 0.5))], 0, bone="head")]


# --- scarf ----------------------------------------------------------------------------------------------------------------------
def scarf(rest, fit=None, seed=0, long_end=True):
    """Knitted scarf: a thick loop around the neck plus a hanging end; stripes come from the tint masks."""
    fit = fit or HeadFit(rest)
    H = rest.H
    yc, z = rest.j["neck"][1] - 0.3, fit.chin_z - 1.0
    r_a, r_b, tube_r = 0.043 * H, 0.047 * H, 2.1 * H / 180.0 + 0.4
    around = []
    for k in range(31):
        a = 2 * math.pi * (k % 30) / 30
        around.append([-r_a * math.sin(a), yc - r_b * math.cos(a) + 0.4, z + 0.25 * math.cos(a)])
    mesh = tube(np.array(around), tube_r, 8, cap=False)
    if long_end:
        top = np.array([3.2, yc - r_b - tube_r * 0.4, z - 0.2])
        drop = 26.0 * H / 180.0 + 4.0
        path = [top, top + [0.4, -1.6, -8.0], top + [0.2, -2.2, -18.0], top + [0.0, -2.0, -drop]]
        ribbon = loft([[[p[0] - 3.0, p[1], p[2]], [p[0] + 3.0, p[1], p[2]]] for p in path], closed=False)
        back = loft([[[p[0] + 3.0, p[1] + 0.7, p[2]], [p[0] - 3.0, p[1] + 0.7, p[2]]] for p in path], closed=False)
        mesh = mesh.merge(ribbon).merge(back)
    uv = lambda P: np.stack([(np.arctan2(P[:, 0], -(P[:, 1] - yc)) / (2 * math.pi) + 0.5) % 1.0, np.clip((z + 6 - P[:, 2]) / 12.0, 0, 1)], axis=1)
    return [Part("scarf", mesh, "cloth", [UVRule("scarf", ALL, uv)], 380)]
