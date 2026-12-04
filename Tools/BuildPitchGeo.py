"""Small bmesh toolkit used by the PitchKit builders (Blender 4.5, centimetres).

Everything adds geometry to a caller-owned ``bmesh`` and sets ``material_index`` and UVs per face, so a whole asset
(many parts, several materials) becomes one object with clean UVs. Tubes are swept along polylines with
parallel-transport frames; boxes and other parts are box-projected in world centimetres so texture density stays
constant.
"""

import math

import bmesh
from mathutils import Matrix, Vector


def uv_layer(bm):
    return bm.loops.layers.uv.active or bm.loops.layers.uv.new("UVMap")


def frame_from_axis(axis, hint=None):
    """Orthonormal (u, v) perpendicular to ``axis`` with u x v = axis."""
    axis = Vector(axis).normalized()
    helper = Vector(hint) if hint is not None else (Vector((0, 0, 1)) if abs(axis.z) < 0.95 else Vector((1, 0, 0)))
    u = axis.cross(helper).normalized()
    v = axis.cross(u).normalized()
    return u, v


def _set_uv(face, layer, coords):
    for loop, uv in zip(face.loops, coords):
        loop[layer].uv = uv


def add_tube(bm, points, radii, sides=16, material=0, cap_start=False, cap_end=False, smooth=True, closed=False,
             u_scale=1.0, v_scale=1.0 / 88.0, u0=0.0, v0=0.0, hint=None, cap_uv=None):
    """Sweep a circle along a polyline. u runs round the tube (0..u_scale), v along it in cm * v_scale.

    ``radii`` is a scalar or one radius per point. Returns the list of rings (lists of verts).
    """
    pts = [Vector(p) for p in points]
    count = len(pts)
    if not isinstance(radii, (list, tuple)):
        radii = [radii] * count
    tangents = []
    for index in range(count):
        if closed:
            before, after = pts[index - 1], pts[(index + 1) % count]
            tangent = (after - pts[index]).normalized() + (pts[index] - before).normalized()
        elif index == 0:
            tangent = pts[1] - pts[0]
        elif index == count - 1:
            tangent = pts[-1] - pts[-2]
        else:
            tangent = (pts[index + 1] - pts[index]).normalized() + (pts[index] - pts[index - 1]).normalized()
        tangents.append(tangent.normalized())
    u, v = frame_from_axis(tangents[0], hint)
    frames = [(u, v)]
    for index in range(1, count):
        rotation = tangents[index - 1].rotation_difference(tangents[index])
        frames.append(((rotation @ frames[-1][0]).normalized(), (rotation @ frames[-1][1]).normalized()))
    rings = []
    for index in range(count):
        fu, fv = frames[index]
        ring = []
        for side in range(sides):
            angle = math.tau * side / sides
            ring.append(bm.verts.new(pts[index] + (fu * math.cos(angle) + fv * math.sin(angle)) * radii[index]))
        rings.append(ring)
    arc = [0.0]
    for index in range(1, count):
        arc.append(arc[-1] + (pts[index] - pts[index - 1]).length)
    layer = uv_layer(bm)
    segments = count if closed else count - 1
    for index in range(segments):
        nxt = (index + 1) % count
        for side in range(sides):
            side2 = (side + 1) % sides
            face = bm.faces.new((rings[index][side], rings[index][side2], rings[nxt][side2], rings[nxt][side]))
            face.material_index = material
            face.smooth = smooth
            ua, ub = u0 + u_scale * side / sides, u0 + u_scale * (side + 1) / sides
            va = v0 + arc[index] * v_scale
            vb = v0 + (arc[index + 1] if not (closed and nxt == 0) else arc[-1] + (pts[0] - pts[-1]).length) * v_scale
            _set_uv(face, layer, ((ua, va), (ub, va), (ub, vb), (ua, vb)))
    for flag, at, sign in ((cap_start, 0, -1.0), (cap_end, count - 1, 1.0)):
        if flag and not closed:
            _add_cap(bm, pts[at], tangents[at], frames[at], radii[at], sides, material, sign, layer, cap_uv)
    return rings


def _add_cap(bm, centre, tangent, frame, radius, sides, material, sign, layer, cap_uv):
    fu, fv = frame
    ring = [bm.verts.new(centre + (fu * math.cos(math.tau * s / sides) + fv * math.sin(math.tau * s / sides)) * radius)
            for s in range(sides)]
    middle = bm.verts.new(centre)
    scale = cap_uv or 1.0 / 88.0
    for side in range(sides):
        side2 = (side + 1) % sides
        verts = (middle, ring[side], ring[side2]) if sign > 0 else (middle, ring[side2], ring[side])
        face = bm.faces.new(verts)
        face.material_index = material
        face.smooth = False
        coords = []
        for vert in verts:
            rel = vert.co - centre
            coords.append((0.5 + rel.dot(fu) * scale, 0.5 + rel.dot(fv) * scale))
        _set_uv(face, layer, coords)


def add_cylinder(bm, start, end, radius, sides=16, **kwargs):
    kwargs.setdefault("cap_start", True)
    kwargs.setdefault("cap_end", True)
    return add_tube(bm, [start, end], radius, sides=sides, **kwargs)


def add_torus(bm, centre, axis, major, minor, major_sides=32, minor_sides=8, material=0, **kwargs):
    """Ring of tube radius ``minor`` whose centreline is a circle of radius ``major`` around ``axis``."""
    u, v = frame_from_axis(axis)
    pts = [Vector(centre) + (u * math.cos(math.tau * i / major_sides) + v * math.sin(math.tau * i / major_sides)) * major
           for i in range(major_sides)]
    return add_tube(bm, pts, minor, sides=minor_sides, material=material, closed=True, **kwargs)


def box_projected_uv(face, layer, scale, offset=(0.0, 0.0)):
    """Project a face onto the plane of its dominant axis; ``scale`` is a float or (u, v) tiles per cm."""
    su, sv = (scale, scale) if not isinstance(scale, (tuple, list)) else scale
    normal = face.normal
    ax = max(range(3), key=lambda i: abs(normal[i]))
    for loop in face.loops:
        co = loop.vert.co
        if ax == 0:
            uv = (co.y, co.z)
        elif ax == 1:
            uv = (co.x, co.z)
        else:
            uv = (co.x, co.y)
        loop[layer].uv = (uv[0] * su + offset[0], uv[1] * sv + offset[1])

def add_box(bm, centre, size, rotation=None, bevel=0.0, material=0, scale=1.0 / 88.0, offset=(0.0, 0.0), segments=2):
    """Box (optionally rotated by a 3x3 matrix) with optional bevel and box-projected UVs in world cm."""
    before = set(bm.faces)
    verts = bmesh.ops.create_cube(bm, size=1.0)["verts"]
    matrix = Matrix.Translation(Vector(centre))
    if rotation is not None:
        matrix = matrix @ rotation.to_4x4()
    matrix = matrix @ Matrix.Diagonal((size[0], size[1], size[2], 1.0))
    bmesh.ops.transform(bm, matrix=matrix, verts=verts)
    bevel_faces = set()
    if bevel > 0:
        edges = list({e for v in verts for e in v.link_edges})
        result = bmesh.ops.bevel(bm, geom=edges, offset=bevel, segments=segments, affect="EDGES", profile=0.5)
        bevel_faces = set(result["faces"])
    bm.normal_update()
    layer = uv_layer(bm)
    for face in [f for f in bm.faces if f not in before]:
        face.material_index = material
        face.smooth = face in bevel_faces
        box_projected_uv(face, layer, scale, offset)
    return verts


def add_hex_bolt(bm, base, direction, across_flats=2.2, height=1.0, material=0, scale=1.0 / 88.0):
    """A hex bolt head sitting on a surface at ``base``, pointing along ``direction``."""
    d = Vector(direction).normalized()
    radius = across_flats / math.sqrt(3.0)
    return add_tube(bm, [base, Vector(base) + d * height], radius, sides=6, material=material, cap_end=True,
                    smooth=False, v_scale=scale, u_scale=radius * math.tau * scale, cap_uv=scale)

def add_grid_surface(bm, func, nu, nv, material=0, smooth=True, uv_scale=1.0 / 80.0, flip=False, uv_origin=(0.0, 0.0),
                     u_samples=None, v_samples=None, uv_rotate=0.0, v_from_end=False):
    """Quad grid over (u, v) in [0,1]^2 from ``func(u, v) -> Vector``; UVs follow arc length in cm * uv_scale.

    ``u_samples`` / ``v_samples`` override the even spacing (monotonic lists from 0 to 1). ``uv_rotate`` turns the
    texture by that many degrees (45 turns a square mesh into a diamond mesh). `v_from_end` measures the v arc
    length from the last row instead of the first, so cords stay level near a cut or scalloped first row.
    Returns the vertex grid [iv][iu].
    Because UVs are arc lengths, the knotted cells keep their physical size wherever the surface sags or bulges.
    """
    us = list(u_samples) if u_samples is not None else [i / nu for i in range(nu + 1)]
    vs = list(v_samples) if v_samples is not None else [i / nv for i in range(nv + 1)]
    nu, nv = len(us) - 1, len(vs) - 1
    grid = [[bm.verts.new(func(us[iu], vs[iv])) for iu in range(nu + 1)] for iv in range(nv + 1)]
    ucoord = [[0.0] * (nu + 1) for _ in range(nv + 1)]
    vcoord = [[0.0] * (nu + 1) for _ in range(nv + 1)]
    for iv in range(nv + 1):
        for iu in range(1, nu + 1):
            ucoord[iv][iu] = ucoord[iv][iu - 1] + (grid[iv][iu].co - grid[iv][iu - 1].co).length
    for iu in range(nu + 1):
        for iv in range(1, nv + 1):
            vcoord[iv][iu] = vcoord[iv - 1][iu] + (grid[iv][iu].co - grid[iv - 1][iu].co).length
    if v_from_end:
        for iu in range(nu + 1):
            total = vcoord[nv][iu]
            for iv in range(nv + 1):
                vcoord[iv][iu] = total - vcoord[iv][iu]
    layer = uv_layer(bm)
    ca, sa = math.cos(math.radians(uv_rotate)), math.sin(math.radians(uv_rotate))
    for iv in range(nv):
        for iu in range(nu):
            a, b, c, d = grid[iv][iu], grid[iv][iu + 1], grid[iv + 1][iu + 1], grid[iv + 1][iu]
            verts = (a, d, c, b) if flip else (a, b, c, d)
            face = bm.faces.new(verts)
            face.material_index = material
            face.smooth = smooth
            lookup = {id(a): (iv, iu), id(b): (iv, iu + 1), id(c): (iv + 1, iu + 1), id(d): (iv + 1, iu)}
            coords = []
            for vert in verts:
                jv, ju = lookup[id(vert)]
                s, t = ucoord[jv][ju] * uv_scale, vcoord[jv][ju] * uv_scale
                coords.append((uv_origin[0] + s * ca - t * sa, uv_origin[1] + s * sa + t * ca))
            _set_uv(face, layer, coords)
    return grid

def catenary_points(start, end, sag, count):
    """Polyline from start to end hanging under gravity (parabola approximation) with ``sag`` cm at mid-span."""
    start, end = Vector(start), Vector(end)
    pts = []
    for i in range(count + 1):
        t = i / count
        p = start.lerp(end, t)
        p.z -= 4.0 * sag * t * (1.0 - t)
        pts.append(p)
    return pts
