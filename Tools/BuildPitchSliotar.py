"""The sliotar: 7.0 cm leather ball with the real tennis-ball style seam, a raised dark rib and sewn stitching.

Reference (GAA Official Guide, as summarised by manufacturers): diameter 69-72 mm excluding the rib, rib height
1.8-2.6 mm and width 3.6-5.4 mm. Match balls have two leather cover panels joined along a curved seam (not an equator):
the seam is the classic tennis-ball curve below, which divides the sphere into two congruent panels, one around each
pole. Geometry is built directly from that curve so the panel boundary, rib and stitches coincide exactly.

Origin at the ball centre, radius 3.5 cm, about 6 k triangles, three material slots: leather panels, rib, thread.
"""

import math

import bmesh
import bpy
from mathutils import Vector

import BuildPitchCommon as C
import BuildPitchGeo as G

RADIUS = 3.5
RIB_HEIGHT = 0.22
RIB_WIDTH = 0.45
SEAM_A, SEAM_B = 0.84, 0.16
LEATHER, RIB, THREAD = "MI_Sliotar_Leather", "MI_Sliotar_Rib", "MI_Sliotar_Thread"


def seam(t):
    """Unit-sphere tennis-ball curve (a + b = 1 so every point has radius 1)."""
    a, b = SEAM_A, SEAM_B
    c = 2.0 * math.sqrt(a * b)
    return Vector((a * math.cos(t) + b * math.cos(3 * t), a * math.sin(t) - b * math.sin(3 * t), c * math.sin(2 * t)))


def seam_colatitude_table(samples=4096):
    """Seam colatitude as a function of azimuth (the curve is star-shaped about the poles)."""
    table = []
    for i in range(samples):
        p = seam(math.tau * i / samples)
        table.append((math.atan2(p.y, p.x) % math.tau, math.acos(max(-1.0, min(1.0, p.z)))))
    table.sort()
    return table


def interp_theta(table, phi):
    phi %= math.tau
    lo, hi = 0, len(table) - 1
    while hi - lo > 1:
        mid = (lo + hi) // 2
        if table[mid][0] <= phi:
            lo = mid
        else:
            hi = mid
    a, b = table[lo], table[hi]
    span = (b[0] - a[0]) or 1e-9
    return a[1] + (b[1] - a[1]) * (phi - a[0]) / span


def seam_frame(t):
    """(unit position, tangent, side) on the sphere at curve parameter t."""
    p = seam(t)
    d = (seam(t + 1e-4) - seam(t - 1e-4)).normalized()
    side = p.cross(d).normalized()
    return p, d, side


def cover_panels(bm, material, n_az=80, n_r=10):
    """Two polar-grid panels whose outer rings lie exactly on the seam."""
    table = seam_colatitude_table()
    for pole in (1.0, -1.0):
        rings = [[bm.verts.new((0.0, 0.0, pole * RADIUS))]]
        for j in range(1, n_r + 1):
            ring = []
            for i in range(n_az):
                phi = math.tau * i / n_az
                tb = interp_theta(table, phi)
                theta = tb * (j / n_r) if pole > 0 else math.pi - (math.pi - tb) * (j / n_r)
                ring.append(bm.verts.new(Vector((math.sin(theta) * math.cos(phi), math.sin(theta) * math.sin(phi),
                                                   math.cos(theta))) * RADIUS))
            rings.append(ring)
        faces = []
        for i in range(n_az):
            i2 = (i + 1) % n_az
            faces.append(bm.faces.new((rings[0][0], rings[1][i], rings[1][i2]) if pole > 0 else
                                      (rings[0][0], rings[1][i2], rings[1][i])))
        for j in range(1, n_r):
            for i in range(n_az):
                i2 = (i + 1) % n_az
                faces.append(bm.faces.new((rings[j][i], rings[j + 1][i], rings[j + 1][i2], rings[j][i2]) if pole > 0 else
                                          (rings[j][i], rings[j][i2], rings[j + 1][i2], rings[j + 1][i])))
        for face in faces:
            face.material_index = material
            face.smooth = True


def rib(bm, material, count=128, sides=6):
    """Elliptical section swept along the seam, half-buried in the leather (width 4.5 mm, height 2.2 mm)."""
    layer = G.uv_layer(bm)
    rings, arc, centres = [], [0.0], []
    for i in range(count):
        t = math.tau * i / count
        p, d, side = seam_frame(t)
        centre = p * RADIUS
        centres.append(centre)
        if i:
            arc.append(arc[-1] + (centre - centres[i - 1]).length)
        ring = []
        for k in range(sides):
            a = math.tau * k / sides
            ring.append(bm.verts.new(centre + p * (math.sin(a) * RIB_HEIGHT - 0.02) + side * (math.cos(a) * RIB_WIDTH * 0.5)))
        rings.append(ring)
    total = arc[-1] + (centres[0] - centres[-1]).length
    for i in range(count):
        j = (i + 1) % count
        for k in range(sides):
            k2 = (k + 1) % sides
            face = bm.faces.new((rings[i][k], rings[i][k2], rings[j][k2], rings[j][k]))
            face.material_index = material
            face.smooth = True
            ua, ub = arc[i] / total * 24.0, (arc[j] if j else total) / total * 24.0
            for loop, uv in zip(face.loops, ((ua, k / sides), (ua, (k + 1) / sides), (ub, (k + 1) / sides), (ub, k / sides))):
                loop[layer].uv = uv


def stitches(bm, material):
    """Two dashed rows of cream thread either side of the rib, each stitch a short rounded bar sunk into the leather."""
    perimeter = sum((seam(math.tau * (i + 1) / 400) - seam(math.tau * i / 400)).length for i in range(400)) * RADIUS
    count = int(perimeter / 0.44)
    made = 0
    for side in (-1.0, 1.0):
        for k in range(count):
            t0 = math.tau * k / count
            t1 = t0 + math.tau / count * 0.72
            pts = []
            for f in (0.0, 0.5, 1.0):
                p, d, s = seam_frame(t0 + (t1 - t0) * f)
                pts.append((p * RADIUS + s * side * (RIB_WIDTH * 0.5 + 0.17)).normalized() * (RADIUS + 0.035))
            G.add_tube(bm, [pts[0], pts[2]], [0.03, 0.03], sides=5, material=material, smooth=True, v_scale=0.0,
                       u_scale=0.0, u0=0.5, v0=0.5)
            made += 1
    return made


def build(bm, m):
    cover_panels(bm, m[LEATHER])
    rib(bm, m[RIB])
    return stitches(bm, m[THREAD])


def unwrap(obj):
    """Conformal-unwrap the two leather panels, equalise texel density and pack them into one 0-1 layout."""
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    bpy.context.scene.tool_settings.use_uv_select_sync = True
    bpy.ops.object.mode_set(mode="EDIT")
    work = bmesh.from_edit_mesh(obj.data)
    bpy.ops.mesh.select_all(action="DESELECT")
    for face in work.faces:
        face.select_set(face.material_index == 0)
    work.select_flush(True)
    bmesh.update_edit_mesh(obj.data)
    bpy.ops.uv.unwrap(method="CONFORMAL", margin=0.02)
    bpy.ops.uv.average_islands_scale()
    bpy.ops.object.mode_set(mode="OBJECT")
    obj.select_set(False)
    layout_islands(obj)


def layout_islands(obj):
    """Place the two panel islands side by side in the unit square with an even margin (deterministic)."""
    mesh = obj.data
    layer = mesh.uv_layers.active.data
    groups = {0: [], 1: []}
    for poly in mesh.polygons:
        if poly.material_index == 0:
            groups[0 if mesh.vertices[poly.vertices[0]].co.z > 0 else 1].extend(poly.loop_indices)
    boxes = {}
    for key, loops in groups.items():
        xs, ys = [layer[i].uv.x for i in loops], [layer[i].uv.y for i in loops]
        boxes[key] = (min(xs), min(ys), max(xs), max(ys))
    width = sum(b[2] - b[0] for b in boxes.values())
    height = max(b[3] - b[1] for b in boxes.values())
    margin = 0.03
    scale = min((1.0 - 3 * margin) / width, (1.0 - 2 * margin) / height)
    cursor = margin
    for key in (0, 1):
        x0, y0, x1, y1 = boxes[key]
        ox = cursor - x0 * scale
        oy = 0.5 - (y0 + y1) * 0.5 * scale
        for i in groups[key]:
            uv = layer[i].uv
            layer[i].uv = (uv.x * scale + ox, uv.y * scale + oy)
        cursor += (x1 - x0) * scale + margin


def spherical_normals(obj):
    """Perfect sphere normals on the leather panels (the polar grid would otherwise show faint radial ripples)."""
    mesh = obj.data
    normals = [v.normal.copy() for v in mesh.vertices]
    leather = {v for p in mesh.polygons if p.material_index == 0 for v in p.vertices}
    for index in leather:
        normals[index] = mesh.vertices[index].co.normalized()
    mesh.normals_split_custom_set_from_vertices(normals)


def uv_report(obj):
    """Island bounds and the cm-per-UV scale of the leather panels (the texture bake places the print from this)."""
    mesh = obj.data
    layer = mesh.uv_layers.active.data
    islands = {}
    area3 = area_uv = 0.0
    for poly in mesh.polygons:
        if poly.material_index != 0:
            continue
        key = 0 if mesh.vertices[poly.vertices[0]].co.z > 0 else 1
        pts = [layer[i].uv.copy() for i in poly.loop_indices]
        islands.setdefault(key, []).extend(pts)
        area3 += poly.area
        a = sum(pts[i].x * pts[(i + 1) % len(pts)].y - pts[(i + 1) % len(pts)].x * pts[i].y for i in range(len(pts)))
        area_uv += abs(a) * 0.5
    report = {}
    pole_uv = {0: None, 1: None}
    for poly in mesh.polygons:
        if poly.material_index != 0:
            continue
        for loop_index, vert_index in zip(poly.loop_indices, poly.vertices):
            co = mesh.vertices[vert_index].co
            if abs(co.x) < 1e-5 and abs(co.y) < 1e-5:
                pole_uv[0 if co.z > 0 else 1] = [layer[loop_index].uv.x, layer[loop_index].uv.y]
    for key, pts in islands.items():
        xs, ys = [p.x for p in pts], [p.y for p in pts]
        report[f"panel{key}"] = {"min": [min(xs), min(ys)], "max": [max(xs), max(ys)],
                                  "centre": [(min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2], "pole": pole_uv[key]}
    report["cm_per_uv"] = math.sqrt(area3 / max(area_uv, 1e-9))
    return report
