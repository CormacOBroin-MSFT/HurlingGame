"""Reusable parts for the Ashfield stadium: chamfered profiles, the bucket seat, rails and stairs (Blender, cm)."""

import math

import numpy as np

import BuildStadiumGeo as G


def chamfer_polygon(points, c, min_edge=2.0):
    """Chamfer the convex corners of a closed 2D polygon; returns (points, edge_wear) with wear=1 on chamfer edges."""
    pts = np.asarray(points, dtype=np.float64)
    n = len(pts)
    area = 0.5 * np.sum(pts[:, 0] * np.roll(pts[:, 1], -1) - np.roll(pts[:, 0], -1) * pts[:, 1])
    sign = 1.0 if area > 0 else -1.0
    out, wear = [], []
    for i in range(n):
        prev, cur, nxt = pts[i - 1], pts[i], pts[(i + 1) % n]
        e1, e2 = cur - prev, nxt - cur
        l1, l2 = np.linalg.norm(e1), np.linalg.norm(e2)
        cross = e1[0] * e2[1] - e1[1] * e2[0]
        if c > 0 and l1 > min_edge and l2 > min_edge and cross * sign > 1e-9:
            d1, d2 = min(c, 0.45 * l1), min(c, 0.45 * l2)
            out += [cur - e1 / l1 * d1, cur + e2 / l2 * d2]
            wear += [1.0, 0.0]  # the edge leaving the first new point is the chamfer
        else:
            out.append(cur)
            wear.append(0.0)
    return np.array(out), np.array(wear)


def tread_or_wall(edge):
    """Material picker for stepped profiles: shallow edges are treads, steep ones are risers/walls."""
    return "ConcreteTread" if abs(edge[1]) <= abs(edge[0]) else "ConcreteWall"


def _grid_tris(ns, nt, flip=False):
    idx = np.arange(ns * nt).reshape(ns, nt)
    a, b, c, d = idx[:-1, :-1].ravel(), idx[1:, :-1].ravel(), idx[1:, 1:].ravel(), idx[:-1, 1:].ravel()
    tris = np.concatenate([np.stack([a, b, c], 1), np.stack([a, c, d], 1)])
    return tris[:, ::-1] if flip else tris


def seat_template():
    """One stadium bucket seat facing -Y, origin at the rear-bottom centre.  Returns (P, T, UV0, smooth, tri_mat).

    Pan top 45.5 cm above the tread, backrest top 79 cm, 45 cm wide, ~46 cm deep; a moulded shell with thickness and
    two rear brackets, about 160 triangles.
    """
    prof = np.array([(-43.5, 43.8), (-39.5, 45.4), (-30.0, 45.9), (-16.0, 45.7), (-6.0, 46.8), (-2.2, 56.0), (-0.2, 67.5),
                     (2.6, 79.0)])
    halfw = np.array([22.0, 22.4, 22.5, 22.5, 22.3, 21.8, 21.2, 20.4])
    wrap = np.array([0.0, 0.0, 0.0, 0.0, 0.8, 2.0, 3.2, 3.8])
    dish = np.array([0.4, 1.0, 1.7, 1.6, 1.0, 0.0, 0.0, 0.0])
    t = np.linspace(-1, 1, 5)
    X = halfw[:, None] * t[None, :]
    Y = prof[:, 0:1] - wrap[:, None] * t[None, :] ** 2
    Z = prof[:, 1:2] + dish[:, None] * t[None, :] ** 2
    top = np.stack([X, Y, Z], axis=-1)  # (ns, nt, 3)
    ns, nt = top.shape[:2]
    normal = G.unit(np.cross(np.gradient(top, axis=1), np.gradient(top, axis=0)))
    normal = np.where((normal[..., 2:3] - normal[..., 1:2]) < 0, -normal, normal)  # up and/or forward (-Y)
    bottom = top - normal * 2.4
    P_top, P_bot = top.reshape(-1, 3), bottom.reshape(-1, 3)
    quads = 2 * (ns - 1) * (nt - 1)
    T_top = G.fix_winding(P_top, _grid_tris(ns, nt), np.broadcast_to(np.array([0.0, 40.0, 20.0]), (quads, 3)))
    T_bot = G.fix_winding(P_bot, _grid_tris(ns, nt), np.broadcast_to(np.array([0.0, -20.0, 100.0]), (quads, 3)))
    loop = [(i, 0) for i in range(ns)] + [(ns - 1, j) for j in range(1, nt)] + \
           [(i, nt - 1) for i in range(ns - 2, -1, -1)] + [(0, j) for j in range(nt - 2, 0, -1)]
    Ps, Ts = [], []
    for k in range(len(loop)):
        i0, j0 = loop[k]
        i1, j1 = loop[(k + 1) % len(loop)]
        base = len(Ps)
        Ps += [top[i0, j0], top[i1, j1], bottom[i1, j1], bottom[i0, j0]]
        Ts += [[base, base + 1, base + 2], [base, base + 2, base + 3]]
    P_skirt = np.array(Ps)
    centroid = np.concatenate([P_top, P_bot]).mean(axis=0)
    T_skirt = G.fix_winding(P_skirt, np.array(Ts), np.broadcast_to(centroid, (len(Ts), 3)))
    bracket_P, bracket_T = [], []
    for sx in (-1, 1):
        p, tri, _ = G._box_arrays(np.array([[sx * 17.5, -8.0, 22.0]]), np.array([[3.5, 4.0, 43.0]]), np.zeros(1), 0.0)
        bracket_T.append(tri + sum(len(q) for q in bracket_P))
        bracket_P.append(p)
    bracket_P, bracket_T = np.concatenate(bracket_P), np.concatenate(bracket_T)
    n_top, n_skirt = len(P_top), len(P_skirt)
    P = np.concatenate([P_top, P_bot, P_skirt, bracket_P])
    T = np.concatenate([T_top, T_bot + n_top, T_skirt + 2 * n_top, bracket_T + 2 * n_top + n_skirt])
    tri_mat = ["Seat"] * (len(T_top) + len(T_bot) + len(T_skirt)) + ["SteelDark"] * len(bracket_T)
    smooth = np.array([True] * (len(T_top) + len(T_bot)) + [False] * (len(T_skirt) + len(bracket_T)))
    UV = np.zeros((len(P), 2))
    shell = 2 * n_top + n_skirt
    UV[:shell, 0] = P[:shell, 0] * 0.01
    UV[:shell, 1] = (P[:shell, 1] + P[:shell, 2]) * 0.01
    UV[shell:] = G.box_uv(bracket_P, bracket_T)
    return P, T, UV, smooth, tri_mat


def poly_tube(geo, points, radius, mat, sides=10, closed=False, **kw):
    """A tube following a polyline of 3D points (one tube per segment)."""
    pts = np.asarray(points, dtype=np.float64)
    p0, p1 = (pts, np.roll(pts, -1, axis=0)) if closed else (pts[:-1], pts[1:])
    geo.tubes(p0, p1, radius, mat, sides=sides, **kw)
