"""The ash hurley: shaped bas with a steel band and nails, wrapped grip tape, rubber butt cap (centimetres).

Local frame (identical to the rig's SM_AshfieldHurley): origin at the right-hand grip point, +Z along the handle toward
the bas, +Y the bas face normal, +X the bas width/sweep direction.  Butt end at z = -22, tip at z = +69.8 (91.8 cm).
"""

import math

import numpy as np

import HurlerKitCore as K
import HurlerKitShapes as S

BUTT_Z, TIP_Z = -22.0, 69.8
GRIP_END_Z = 4.0
BAND = (45.2, 48.6)

# z, half-width (x), half-thickness (y), sideways shift (x), superellipse exponent
RINGS = [
    (-22.0, 1.30, 1.10, 0.0, 2.0), (-21.3, 1.62, 1.35, 0.0, 2.1), (-18.0, 1.66, 1.38, 0.0, 2.1), (-8.0, 1.62, 1.34, 0.0, 2.1),
    (0.0, 1.55, 1.30, 0.0, 2.1), (4.0, 1.50, 1.26, 0.0, 2.1), (14.0, 1.42, 1.16, 0.0, 2.1), (26.0, 1.40, 1.12, 0.0, 2.1),
    (38.0, 1.50, 1.16, 0.0, 2.2), (43.0, 1.72, 1.24, 0.05, 2.3), (47.0, 2.15, 1.34, 0.15, 2.5), (50.0, 2.8, 1.42, 0.35, 2.9),
    (53.0, 3.55, 1.48, 0.60, 3.2), (56.0, 4.25, 1.50, 0.95, 3.4), (59.0, 4.85, 1.46, 1.40, 3.5), (62.0, 5.25, 1.38, 1.95, 3.5),
    (65.0, 5.40, 1.24, 2.55, 3.4), (67.2, 5.20, 1.05, 3.05, 3.2), (68.7, 4.60, 0.82, 3.40, 3.0), (69.5, 3.60, 0.60, 3.60, 2.6),
    (69.8, 2.30, 0.38, 3.70, 2.2),
]


def interpolate_rings(spacing=1.25):
    zs = np.array([r[0] for r in RINGS])
    cols = np.array([r[1:] for r in RINGS])
    dense = np.unique(np.concatenate([np.arange(zs[0], zs[-1], spacing), zs]))
    out = np.stack([np.interp(dense, zs, cols[:, k]) for k in range(cols.shape[1])], axis=1)
    return dense, out


def build_hurley(sides=24):
    zs, data = interpolate_rings()
    a, b, shift, expo = data[:, 0], data[:, 1], data[:, 2], data[:, 3]
    ang = np.linspace(0, 2 * math.pi, sides, endpoint=False)
    co, mat_of_row = [], []
    grip = zs <= GRIP_END_Z
    tape = np.where(grip, 0.22, 0.0)
    for i, z in enumerate(zs):
        e = expo[i]
        cx = np.sign(np.cos(ang)) * np.abs(np.cos(ang)) ** (2.0 / e)
        sy = np.sign(np.sin(ang)) * np.abs(np.sin(ang)) ** (2.0 / e)
        for k in range(sides):
            co.append((shift[i] + (a[i] + tape[i]) * cx[k], (b[i] + tape[i]) * sy[k], z))
    co = np.array(co)
    n = len(zs)
    rings = co.reshape(n, sides, 3)
    seg = np.linalg.norm(np.roll(rings, -1, axis=1) - rings, axis=2)
    cum = np.concatenate([np.zeros((n, 1)), np.cumsum(seg, axis=1)], axis=1)      # (n, sides+1) arc length from the seam
    perimeter = cum[:, -1]
    # developable "pelt": each ring is centred on u = 0, v is the distance from the butt (grain runs along v)
    u_cm = cum - 0.5 * perimeter[:, None]
    polys, uv, mats = [], [], []
    for r in range(n - 1):
        zmid = 0.5 * (zs[r] + zs[r + 1])
        if zmid < GRIP_END_Z:
            material = "HurleyGrip"
        elif BAND[0] <= zmid <= BAND[1]:
            material = "HurleyBand"
        else:
            material = "Hurley"
        for s in range(sides):
            s2 = (s + 1) % sides
            polys.append((r * sides + s, r * sides + s2, (r + 1) * sides + s2, (r + 1) * sides + s))
            v0, v1 = zs[r] - BUTT_Z, zs[r + 1] - BUTT_Z
            uv.extend([(u_cm[r, s], v0), (u_cm[r, s + 1], v0), (u_cm[r + 1, s + 1], v1), (u_cm[r + 1, s], v1)])
            mats.append(material)
    # butt cap and tip cap
    for end, ring, material in ((0, 0, "HurleyGrip"), (1, n - 1, "Hurley")):
        centre = len(co)
        co = np.vstack([co, [shift[ring], 0.0, zs[ring]]])
        radius = perimeter[ring] / (2 * math.pi)
        for s in range(sides):
            s2 = (s + 1) % sides
            tri = (centre, ring * sides + s2, ring * sides + s) if end == 0 else (centre, ring * sides + s, ring * sides + s2)
            polys.append(tri)
            a0, a1 = 2 * math.pi * s / sides, 2 * math.pi * (s + 1) / sides
            uv.extend([(0.0, 0.0), (radius * math.cos(a1), radius * math.sin(a1)), (radius * math.cos(a0), radius * math.sin(a0))])
            mats.append(material)
    body = K.Part("hurley", co, polys, mats, np.array(uv), None, True)
    extras = [body]
    # band ridge: thin raised hoops at the band edges, nails (domed heads) on both faces
    for z in BAND:
        i = int(np.argmin(np.abs(zs - z)))
        ring = [(shift[i] + (a[i] + 0.12) * math.cos(t), (b[i] + 0.12) * math.sin(t), z) for t in ang]
        extras.append(S.tube(np.array(ring), 0.16, 6, closed=True, material="HurleyBand", name="band_ridge"))
    i = int(np.argmin(np.abs(zs - 0.5 * (BAND[0] + BAND[1]))))
    for dx in (-0.55, 0.55):
        for sy in (1, -1):
            c = np.array([shift[i] + dx * a[i], sy * (b[i] + 0.16), 0.5 * (BAND[0] + BAND[1])])
            nail = S.uv_sphere(c, 0.26, 5, 8, "HurleyBand", "nail", scale=(1, 1, 0.6))
            extras.append(nail)
    # tape end lip
    i = int(np.argmin(np.abs(zs - GRIP_END_Z)))
    lip = [(shift[i] + (a[i] + 0.3) * math.cos(t), (b[i] + 0.3) * math.sin(t), GRIP_END_Z) for t in ang]
    extras.append(S.tube(np.array(lip), 0.12, 6, closed=True, material="HurleyGrip", name="tape_lip"))
    return extras


def merge_hurley(parts):
    co, polys, mats, uv, smooth = [], [], [], [], []
    offset = 0
    for p in parts:
        co.append(p.co)
        polys.extend(tuple(i + offset for i in poly) for poly in p.polys)
        mats.extend(p.material)
        uv.append(p.uv)
        smooth.extend(p.smooth)
        offset += len(p.co)
    return K.Part("hurley", np.vstack(co), polys, mats, np.vstack(uv), None, smooth)


def hurley_frame(src):
    """Rest-pose mount of the hurley on hurley_grip_r (same maths as BuildHurlerRig.hurley_basis), as a 4x4 matrix."""
    head, tail = src.head["hurley_grip_r"], src.tail["hurley_grip_r"]
    handle = (tail - head) / np.linalg.norm(tail - head)
    along = src.head["middle_01_r"] - src.head["hand_r"]
    along /= np.linalg.norm(along)
    face = along - handle * np.dot(along, handle)
    face /= np.linalg.norm(face)
    sweep = np.cross(face, handle)
    sweep /= np.linalg.norm(sweep)
    m = np.eye(4)
    m[:3, 0], m[:3, 1], m[:3, 2], m[:3, 3] = sweep, face, handle, head
    return m


def mount(part, matrix, name="hurley"):
    out = part.copy(name)
    out.co = part.co @ matrix[:3, :3].T + matrix[:3, 3]
    out.weights = K.rigid_weights(len(out.co), "hurley_grip_r")
    return out
