"""Geometry builders for the hurler kit: tubes, lofts, caps, mirroring (numpy; centimetres)."""

import math

import numpy as np

import HurlerKitCore as K

# --------------------------------------------------------------------------------------------------------------------
# curve frames and tubes
# --------------------------------------------------------------------------------------------------------------------


def _unit(v):
    n = np.linalg.norm(v, axis=-1, keepdims=True)
    n[n < 1e-12] = 1.0
    return v / n


def curve_frames(points, closed=False, up=None):
    """Parallel-transport frames (T, N, B) along a polyline."""
    p = np.asarray(points, dtype=np.float64)
    n = len(p)
    if closed:
        t = np.roll(p, -1, axis=0) - np.roll(p, 1, axis=0)
    else:
        t = np.empty_like(p)
        t[1:-1] = p[2:] - p[:-2]
        t[0] = p[1] - p[0]
        t[-1] = p[-1] - p[-2]
    t = _unit(t)
    ref = np.array([0.0, 0.0, 1.0]) if up is None else np.asarray(up, dtype=np.float64)
    if abs(np.dot(t[0], ref)) > 0.95:
        ref = np.array([1.0, 0.0, 0.0])
    nrm = np.zeros_like(p)
    nrm[0] = _unit(ref - t[0] * np.dot(ref, t[0]))
    for i in range(1, n):
        axis = np.cross(t[i - 1], t[i])
        s = np.linalg.norm(axis)
        c = np.dot(t[i - 1], t[i])
        v = nrm[i - 1]
        if s > 1e-9:
            k = axis / s
            v = v * c + np.cross(k, v) * s + k * np.dot(k, v) * (1 - c)
        nrm[i] = _unit(v - t[i] * np.dot(v, t[i]))
    b = np.cross(t, nrm)
    return t, nrm, b


def tube(points, radius, sides=8, closed=False, caps=(True, True), ellipse=(1.0, 1.0), up=None, uv_length_scale=1.0,
         material="Cage", name="tube", smooth=True, twist=0.0):
    """Swept tube along a polyline. ``radius`` scalar or per-point; ``ellipse`` scales the (normal, binormal) radii.

    UVs are in centimetres (u around the circumference, v along the centre line) so texel density stays uniform."""
    p = np.asarray(points, dtype=np.float64)
    n = len(p)
    radius = np.broadcast_to(np.asarray(radius, dtype=np.float64), (n,)).copy()
    t, nrm, b = curve_frames(p, closed, up)
    ang = np.linspace(0, 2 * math.pi, sides, endpoint=False) + twist
    ring = (np.cos(ang)[None, :, None] * nrm[:, None, :] * ellipse[0] +
            np.sin(ang)[None, :, None] * b[:, None, :] * ellipse[1])
    co = (p[:, None, :] + ring * radius[:, None, None]).reshape(-1, 3)
    polys, uvs = [], []
    rows = n if closed else n - 1
    length = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(p, axis=0), axis=1))])
    if closed:
        length = np.concatenate([length, [length[-1] + np.linalg.norm(p[0] - p[-1])]])
    girth = 2 * math.pi * float(radius.mean()) * 0.5 * (ellipse[0] + ellipse[1])
    for r in range(rows):
        r2 = (r + 1) % n
        for s in range(sides):
            s2 = (s + 1) % sides
            polys.append((r * sides + s, r * sides + s2, r2 * sides + s2, r2 * sides + s))
            u0, u1 = s / sides * girth, (s + 1) / sides * girth
            v0, v1 = length[r], length[r + 1]
            uvs.extend([(u0, v0), (u1, v0), (u1, v1), (u0, v1)])
    extra_co = []
    if not closed:
        cap_r = float(radius.mean()) * 0.5 * (ellipse[0] + ellipse[1])
        for end, flag in ((0, caps[0]), (n - 1, caps[1])):
            if not flag:
                continue
            centre_index = len(co) + len(extra_co)
            extra_co.append(p[end])
            ids = [end * sides + s for s in range(sides)]
            for s in range(sides):
                a, c = ids[s], ids[(s + 1) % sides]
                tri = (centre_index, c, a) if end == 0 else (centre_index, a, c)
                polys.append(tri)
                a0, a1 = 2 * math.pi * s / sides, 2 * math.pi * (s + 1) / sides
                uvs.extend([(0.0, 0.0), (cap_r * math.cos(a1), cap_r * math.sin(a1)), (cap_r * math.cos(a0), cap_r * math.sin(a0))])
    if extra_co:
        co = np.vstack([co, np.array(extra_co)])
    return K.Part(name, co, polys, material, np.array(uvs), None, smooth)


def circle_path(centre, normal, radius, count=24, start=None):
    normal = _unit(np.asarray(normal, dtype=np.float64))
    ref = np.array([0.0, 0.0, 1.0]) if abs(normal[2]) < 0.9 else np.array([1.0, 0.0, 0.0])
    u = _unit(np.cross(normal, ref))
    v = np.cross(normal, u)
    ang = np.linspace(0, 2 * math.pi, count, endpoint=False)
    return np.asarray(centre) + radius * (np.cos(ang)[:, None] * u + np.sin(ang)[:, None] * v)


def torus(centre, normal, major, minor, major_count=18, minor_count=6, material="Boots", name="torus"):
    path = circle_path(centre, normal, major, major_count)
    return tube(path, minor, minor_count, closed=True, material=material, name=name)


def uv_sphere(centre, radius, rings=12, segments=16, material="Eyes", name="sphere", scale=(1, 1, 1), yaw=0.0):
    """UV sphere; UVs in centimetres (equirectangular) so small parts keep the atlas texel density."""
    co = []
    polys = []
    uvs = []
    for r in range(rings + 1):
        phi = math.pi * r / rings
        for s in range(segments + 1):
            theta = 2 * math.pi * s / segments
            co.append((math.sin(phi) * math.cos(theta) * scale[0], math.sin(phi) * math.sin(theta) * scale[1],
                       math.cos(phi) * scale[2]))
    co = np.array(co) * radius + np.asarray(centre)
    stride = segments + 1
    width, height = 2 * math.pi * radius, math.pi * radius
    for r in range(rings):
        for s in range(segments):
            a, b = r * stride + s, r * stride + s + 1
            c, d = (r + 1) * stride + s + 1, (r + 1) * stride + s
            polys.append((a, d, c, b))
            uvs.extend([(s / segments * width, (1 - r / rings) * height), (s / segments * width, (1 - (r + 1) / rings) * height),
                        ((s + 1) / segments * width, (1 - (r + 1) / rings) * height), ((s + 1) / segments * width, (1 - r / rings) * height)])
    return K.Part(name, co, polys, material, np.array(uvs), None, True)


# --------------------------------------------------------------------------------------------------------------------
# loops, strips, caps
# --------------------------------------------------------------------------------------------------------------------


def ordered_boundary_loops(polys):
    """Boundary loops as ordered vertex lists, oriented so the surface is on their left (face winding)."""
    directed = {}
    count = {}
    for poly in polys:
        m = len(poly)
        for i in range(m):
            a, b = poly[i], poly[(i + 1) % m]
            key = (min(a, b), max(a, b))
            count[key] = count.get(key, 0) + 1
    for poly in polys:
        m = len(poly)
        for i in range(m):
            a, b = poly[i], poly[(i + 1) % m]
            if count[(min(a, b), max(a, b))] == 1:
                directed.setdefault(a, []).append(b)
    loops, seen = [], set()
    for start in sorted(directed):
        if start in seen:
            continue
        loop = [start]
        seen.add(start)
        current = start
        while True:
            options = [v for v in directed.get(current, []) if v not in seen or v == start]
            if not options:
                break
            nxt = options[0]
            if nxt == start:
                break
            loop.append(nxt)
            seen.add(nxt)
            current = nxt
        if len(loop) >= 3:
            loops.append(loop)
    return loops


def ear_clip(points2d):
    """Triangulate a simple polygon (list of 2D points, any winding). Returns triangles of indices."""
    pts = np.asarray(points2d, dtype=np.float64)
    n = len(pts)
    area = 0.5 * np.sum(pts[:, 0] * np.roll(pts[:, 1], -1) - pts[:, 1] * np.roll(pts[:, 0], -1))
    idx = list(range(n)) if area > 0 else list(range(n))[::-1]

    def cross(o, a, b):
        return (pts[a][0] - pts[o][0]) * (pts[b][1] - pts[o][1]) - (pts[a][1] - pts[o][1]) * (pts[b][0] - pts[o][0])

    def inside(a, b, c, p):
        d1, d2, d3 = cross(a, b, p), cross(b, c, p), cross(c, a, p)
        return d1 >= -1e-12 and d2 >= -1e-12 and d3 >= -1e-12

    tris = []
    guard = 0
    while len(idx) > 3 and guard < 20000:
        guard += 1
        clipped = False
        for k in range(len(idx)):
            a, b, c = idx[k - 1], idx[k], idx[(k + 1) % len(idx)]
            if cross(a, b, c) <= 1e-12:
                continue
            if any(inside(a, b, c, p) for p in idx if p not in (a, b, c)):
                continue
            tris.append((a, b, c))
            del idx[k]
            clipped = True
            break
        if not clipped:
            break
    if len(idx) == 3:
        tris.append(tuple(idx))
    return tris if area > 0 else [(a, c, b) for a, b, c in tris]


def link_rings(ring_a, ring_b, closed=True):
    """Quads linking two vertex-index rings of equal length (ring_a bottom, ring_b top order matters for normals)."""
    m = len(ring_a)
    quads = []
    for i in range(m if closed else m - 1):
        j = (i + 1) % m
        quads.append((ring_a[i], ring_a[j], ring_b[j], ring_b[i]))
    return quads


def mirror_part(part, name=None, swap_bones=True):
    """Mirror across x=0 (left <-> right), flipping winding, UV order and bone weights."""
    co = part.co * np.array([-1.0, 1.0, 1.0])
    polys, uv, smooth, material = [], [], [], []
    loop = 0
    for poly, mat, sm in zip(part.polys, part.material, part.smooth):
        m = len(poly)
        polys.append(tuple(reversed(poly)))
        uv.extend(part.uv[loop:loop + m][::-1])
        loop += m
        smooth.append(sm)
        material.append(mat)
    weights = None
    if part.weights is not None:
        weights = np.zeros_like(part.weights)
        for i, bone in enumerate(K.BONES):
            other = bone[:-2] + ("_r" if bone.endswith("_l") else "_l") if bone.endswith(("_l", "_r")) else bone
            if other not in K.BONE_INDEX:
                other = bone
            weights[:, K.BONE_INDEX[other]] = part.weights[:, i]
    return K.Part(name or part.name, co, polys, material, np.array(uv), weights, smooth)


def smoothstep(x, e0, e1):
    t = np.clip((np.asarray(x, dtype=np.float64) - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3 - 2 * t)


def assign_weights_from_source(part, src, rigid=None):
    """Weights by nearest surface point on the athlete, or 100% to one bone if ``rigid`` is given."""
    if rigid:
        part.weights = K.rigid_weights(len(part.co), rigid)
    else:
        part.weights = src.project(part.co)["weights"]
    return part
