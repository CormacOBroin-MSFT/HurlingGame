"""UV unwrapping, island density control, packing and tiling UVs for the Ashfield hurler kit (Blender operators + numpy)."""

import math

import bmesh
import bpy
import numpy as np

import HurlerKitCore as K


def _active_uv(mesh):
    return mesh.uv_layers.active or mesh.uv_layers.new(name="UVMap")


def read_uv(mesh):
    buffer = np.empty(len(mesh.loops) * 2)
    _active_uv(mesh).data.foreach_get("uv", buffer)
    return buffer.reshape(-1, 2)


def write_uv(mesh, uv):
    _active_uv(mesh).data.foreach_set("uv", np.asarray(uv, dtype=np.float64).reshape(-1))


def _edit(obj):
    bpy.context.scene.tool_settings.use_uv_select_sync = True
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")


def mark_seams(obj, edge_pairs):
    me = obj.data
    lookup = {(min(e.vertices), max(e.vertices)): e.index for e in me.edges}
    for a, b in edge_pairs:
        i = lookup.get((min(a, b), max(a, b)))
        if i is not None:
            me.edges[i].use_seam = True


def unwrap_part(part, method="smart", seams=None, angle=66.0, margin=0.002, iterations=10):
    """Return a copy of ``part`` with fresh UVs. method: smart | conformal | angle | stretch."""
    obj = K.object_from_part(part, "uv_tmp")
    if seams is not None:
        mark_seams(obj, seams)
    _edit(obj)
    if method == "smart":
        bpy.ops.uv.smart_project(angle_limit=math.radians(angle), island_margin=margin, area_weight=0.0,
                                 correct_aspect=True, scale_to_bounds=False)
    else:
        kind = {"conformal": "CONFORMAL", "angle": "ANGLE_BASED", "stretch": "MINIMUM_STRETCH"}[method]
        bpy.ops.uv.unwrap(method=kind, fill_holes=True, correct_aspect=True, margin=margin, iterations=iterations)
    bpy.ops.object.mode_set(mode="OBJECT")
    out = part.copy()
    out.uv = read_uv(obj.data)
    K.remove_object(obj)
    return out


def class_seams(part, classes):
    """Edges between faces of different classes (list of vertex-index pairs) for use as UV seams."""
    edge_faces = {}
    for fi, poly in enumerate(part.polys):
        m = len(poly)
        for i in range(m):
            a, b = poly[i], poly[(i + 1) % m]
            edge_faces.setdefault((a, b) if a < b else (b, a), []).append(fi)
    return [k for k, fs in edge_faces.items() if len(fs) == 2 and classes[fs[0]] != classes[fs[1]]]


def pelt_unwrap(part, classes, method="angle", margin=0.002):
    """Unwrap with seams along class boundaries (front/back panels, trim bands, ...) in centimetre-true proportions."""
    return unwrap_part(part, method=method, seams=class_seams(part, classes), margin=margin)


def face_island_ids(part):
    """Island index per face, from UV connectivity across shared edges."""
    n = len(part.polys)
    parent = list(range(n))

    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    edge_faces = {}
    loop = 0
    for fi, poly in enumerate(part.polys):
        m = len(poly)
        for i in range(m):
            a, b = poly[i], poly[(i + 1) % m]
            edge_faces.setdefault((a, b) if a < b else (b, a), []).append((fi, loop + i, loop + (i + 1) % m, a))
        loop += m
    uv = part.uv
    for (a, b), items in edge_faces.items():
        if len(items) != 2:
            continue
        (f0, l00, l01, a0), (f1, l10, l11, a1) = items
        if a0 == a1:
            u10, u11 = uv[l10], uv[l11]
        else:
            u10, u11 = uv[l11], uv[l10]
        if np.abs(uv[l00] - u10).max() < 1e-6 and np.abs(uv[l01] - u11).max() < 1e-6:
            parent[find(f0)] = find(f1)
    roots = {}
    ids = np.zeros(n, dtype=np.int64)
    for fi in range(n):
        ids[fi] = roots.setdefault(find(fi), len(roots))
    return ids


def polygon_areas(co, polys):
    areas = np.zeros(len(polys))
    for i, poly in enumerate(polys):
        p = co[list(poly)]
        c = np.cross(p[1:-1] - p[0], p[2:] - p[0])
        areas[i] = 0.5 * np.linalg.norm(c, axis=1).sum()
    return areas


def uv_areas(uv, polys):
    areas = np.zeros(len(polys))
    loop = 0
    for i, poly in enumerate(polys):
        m = len(poly)
        p = uv[loop:loop + m]
        x, y = p[:, 0], p[:, 1]
        areas[i] = 0.5 * abs(np.dot(x, np.roll(y, -1)) - np.dot(y, np.roll(x, -1)))
        loop += m
    return areas


def loop_faces(polys):
    return np.repeat(np.arange(len(polys)), [len(p) for p in polys])


def normalise_density(part, weights_by_face, reference=None):
    """Rescale every UV island so texel density = weight * reference (UV units per cm). Returns (part, islands, reference)."""
    ids = face_island_ids(part)
    a3 = polygon_areas(part.co, part.polys)
    auv = uv_areas(part.uv, part.polys)
    lf = loop_faces(part.polys)
    count = ids.max() + 1
    area3 = np.bincount(ids, weights=a3, minlength=count)
    areauv = np.bincount(ids, weights=auv, minlength=count)
    scale_now = np.sqrt(np.maximum(areauv, 1e-12) / np.maximum(area3, 1e-12))
    wface = np.asarray(weights_by_face, dtype=np.float64)
    wisland = np.bincount(ids, weights=wface * a3, minlength=count) / np.maximum(area3, 1e-12)
    if reference is None:
        reference = float(np.sqrt(areauv.sum() / area3.sum()))
    target = wisland * reference
    factor = target / np.maximum(scale_now, 1e-12)
    degenerate = (areauv < 1e-9) | (area3 < 1e-9)
    factor[degenerate] = 1.0
    # scale each island about its UV centroid
    loop_island = ids[lf]
    centre = np.zeros((count, 2))
    cnt = np.bincount(loop_island, minlength=count)
    for k in range(2):
        centre[:, k] = np.bincount(loop_island, weights=part.uv[:, k], minlength=count) / np.maximum(cnt, 1)
    out = part.copy()
    out.uv = (part.uv - centre[loop_island]) * factor[loop_island][:, None] + centre[loop_island]
    return out, ids, reference


def pack(part, margin=0.004, rotate=True):
    """Pack all islands of ``part`` into the unit square with Blender's packer (uniform scale, relative density kept)."""
    obj = K.object_from_part(part, "pack_tmp")
    write_uv(obj.data, part.uv)
    _edit(obj)
    bpy.ops.uv.pack_islands(rotate=rotate, margin=margin, rotate_method="ANY", shape_method="CONCAVE")
    bpy.ops.object.mode_set(mode="OBJECT")
    out = part.copy()
    out.uv = read_uv(obj.data)
    K.remove_object(obj)
    return out


def tiling_uv(part, tile_cm=10.0):
    """Second UV channel: island-wise constant world scale (one UV unit = tile_cm), for tiling micro detail."""
    ids = face_island_ids(part)
    a3 = polygon_areas(part.co, part.polys)
    auv = uv_areas(part.uv, part.polys)
    lf = loop_faces(part.polys)
    count = ids.max() + 1
    cm_per_uv = np.sqrt(np.bincount(ids, weights=a3, minlength=count) /
                        np.maximum(np.bincount(ids, weights=auv, minlength=count), 1e-12))
    loop_island = ids[lf]
    centre = np.zeros((count, 2))
    cnt = np.bincount(loop_island, minlength=count)
    for k in range(2):
        centre[:, k] = np.bincount(loop_island, weights=part.uv[:, k], minlength=count) / np.maximum(cnt, 1)
    phase = np.stack([(np.arange(count) * 0.381966) % 1.0, (np.arange(count) * 0.618034) % 1.0], axis=1)
    out = (part.uv - centre[loop_island]) * (cm_per_uv[loop_island] / tile_cm)[:, None] + phase[loop_island]
    return out


def layout_stats(part):
    ids = face_island_ids(part)
    a3 = polygon_areas(part.co, part.polys)
    auv = uv_areas(part.uv, part.polys)
    count = ids.max() + 1
    cover = auv.sum()
    return {"islands": int(count), "uv_coverage": float(cover),
            "texels_per_cm_at_4k": float(4096 * math.sqrt(auv.sum() / a3.sum()))}


def draw_layout(part, size=1024, color=(1, 1, 1), canvas=None, face_colors=None):
    if canvas is None:
        canvas = np.full((size, size, 3), 0.06, np.float32)
    segs = {}
    loop = 0
    for fi, poly in enumerate(part.polys):
        m = len(poly)
        uvs = part.uv[loop:loop + m]
        col = tuple(face_colors[fi]) if face_colors is not None else color
        for i in range(m):
            a, b = uvs[i], uvs[(i + 1) % m]
            segs.setdefault(col, []).append(((a[0] * (size - 1), (1 - a[1]) * (size - 1)),
                                             (b[0] * (size - 1), (1 - b[1]) * (size - 1))))
        loop += m
    for col, lines in segs.items():
        K.draw_lines(canvas, lines, col)
    return canvas
