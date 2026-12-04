"""Assemble posed, skinned spectators: finalize garment parts, pose through the armature, bake to one static mesh and export.

``Assembler`` owns one body type: it decimates each part to its triangle budget, adds turned rims, maps UVs into the shared
atlas, transfers skin weights from the closest point of the body surface (smoothed over the part), then poses everything
through the same armature with dual-quaternion skinning, so cloth follows the skin. The result is merged into a single mesh
whose origin is the seat position (seated) or the ground contact between the feet (standing), facing Blender -Y.
"""

import math

import bmesh
import bpy
import numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree

import BuildCrowdAtlas as atlas
import BuildCrowdCommon as C
import BuildCrowdGarments as G
from BuildCrowdMesh import Mesh, decimate, from_object, to_object

FBX_OPTIONS = dict(
    axis_forward="-Y", axis_up="Z", apply_scale_options="FBX_SCALE_NONE", global_scale=1.0,
    apply_unit_scale=True, bake_space_transform=False, use_selection=True, add_leaf_bones=False,
    mesh_smooth_type="FACE", use_mesh_modifiers=False, path_mode="AUTO", embed_textures=False, bake_anim=False,
)


class Final:
    """A finalized part: rest positions, triangles, per-corner atlas UVs and dense skin weights."""

    def __init__(self, name, kind, P, T, uv, W, smooth=True):
        self.name, self.kind, self.P, self.T, self.uv, self.W, self.smooth = name, kind, P, T, uv, W, smooth


class Assembler:
    def __init__(self, body):
        self.body = body
        self.rest = G.Rest(body)
        n = len(body.points)
        self.nbones = len(body.weight_names)
        self.index = {name: i for i, name in enumerate(body.weight_names)}
        self.W = np.zeros((n, self.nbones), dtype=np.float32)
        for slot in range(4):
            np.add.at(self.W, (np.arange(n), body.bone_index[:, slot].astype(int)), body.bone_weight[:, slot])
        self.bvh = BVHTree.FromPolygons([tuple(p) for p in self.rest.P], [tuple(f) for f in body.faces])
        self.objects = []

    # --- finalizing parts ---------------------------------------------------------------------------------------------
    def skin_weights(self, P, mesh_edges=None, smooth=2):
        out = np.zeros((len(P), self.nbones), dtype=np.float32)
        for i, p in enumerate(P):
            loc, _, face, _ = self.bvh.find_nearest(Vector(tuple(p)))
            verts = self.body.faces[face]
            d = np.array([np.linalg.norm(self.rest.P[v] - np.array(loc)) for v in verts]) + 0.05
            w = 1.0 / d ** 2
            out[i] = (w[:, None] * self.W[list(verts)]).sum(axis=0) / w.sum()
        if mesh_edges is not None and smooth:
            degree = np.bincount(mesh_edges.ravel(), minlength=len(P)).astype(np.float32)
            degree[degree == 0] = 1
            for _ in range(smooth):
                total = np.zeros_like(out)
                np.add.at(total, mesh_edges[:, 0], out[mesh_edges[:, 1]])
                np.add.at(total, mesh_edges[:, 1], out[mesh_edges[:, 0]])
                out = 0.5 * out + 0.5 * total / degree[:, None]
        return out

    def rigid_weights(self, count, bone):
        out = np.zeros((count, self.nbones), dtype=np.float32)
        out[:, self.index[bone]] = 1.0
        return out

    def finalize(self, part):
        mesh = part.mesh
        if part.target_tris:
            mesh = decimate(mesh, part.target_tris, part.name)
        else:
            mesh = mesh.triangulated()
        if part.rim:
            mesh = mesh.add_rim(part.rim)
        mesh = mesh.triangulated()
        P, T = mesh.v, np.array(mesh.f, dtype=np.int64)
        labels, _ = self.rest.nearest(P)
        ctx = {"P": P, "tris": T, "labels": labels}
        corner = np.zeros((len(T), 3, 2))
        claimed = np.zeros(len(T), dtype=bool)
        for rule in part.rules:
            sel = rule.select(ctx) & ~claimed
            if not sel.any():
                continue
            tri_points = P[T[sel]]
            uv = rule.uv(tri_points.reshape(-1, 3)).reshape(-1, 3, 2)
            if rule.mirror:
                uv[..., 0] = 1.0 - uv[..., 0]
            isl = atlas.island(rule.island)
            if isl.wrap_u:
                spread = uv[..., 0].max(axis=1) - uv[..., 0].min(axis=1)
                wrap = (spread > 0.5)[:, None] & (uv[..., 0] < 0.5)
                uv[..., 0] = np.where(wrap, uv[..., 0] + 1.0, uv[..., 0])
            corner[sel] = np.stack(isl.uv(uv[..., 0], uv[..., 1]), axis=-1)
            claimed |= sel
        if not claimed.all():
            raise RuntimeError(f"{part.name}: {int((~claimed).sum())} faces have no UV rule")
        if part.bone:
            W = self.rigid_weights(len(P), part.bone)
        else:
            W = self.skin_weights(P, mesh.edges(), 2)
        return Final(part.name, part.kind, P, T, corner, W, part.smooth)

    # --- posing and baking --------------------------------------------------------------------------------------------
    def part_object(self, fin):
        mesh = bpy.data.meshes.new(fin.name)
        mesh.from_pydata([tuple(p) for p in fin.P], [], [tuple(t) for t in fin.T])
        mesh.update()
        for poly in mesh.polygons:
            poly.use_smooth = fin.smooth
        obj = bpy.data.objects.new(fin.name, mesh)
        bpy.context.scene.collection.objects.link(obj)
        for name in self.body.weight_names:
            obj.vertex_groups.new(name=name)
        order = np.argsort(-fin.W, axis=1)[:, :4]
        for i in range(len(fin.P)):
            ids = order[i]
            ws = fin.W[i, ids]
            ws = np.where(ws > 0.004, ws, 0.0)
            total = ws.sum()
            if total <= 0:
                continue
            for k, w in zip(ids, ws / total):
                if w > 0:
                    obj.vertex_groups[int(k)].add([i], float(w), "REPLACE")
        mod = obj.modifiers.new("Armature", "ARMATURE")
        mod.object = self.body.rig
        mod.use_deform_preserve_volume = True
        obj.parent = self.body.rig
        self.objects.append(obj)
        return obj

    def clear(self):
        for obj in self.objects:
            mesh = obj.data
            bpy.data.objects.remove(obj)
            bpy.data.meshes.remove(mesh)
        self.objects = []

    def bake(self, finals):
        """Posed positions of every final part (the armature must already be posed)."""
        bpy.context.view_layer.update()
        baked = []
        for fin in finals:
            obj = self.part_object(fin)
            baked.append(np.array(C.evaluated_points(obj), dtype=np.float64))
        return baked

    def body_points(self):
        return np.array(C.evaluated_points(self.body.mesh_object), dtype=np.float64)


def merge(finals, baked):
    """One mesh from all parts: positions, triangles, per-corner UVs and part ids."""
    verts, tris, uvs, part_ids, offset = [], [], [], [], 0
    for k, (fin, P) in enumerate(zip(finals, baked)):
        verts.append(P)
        tris.append(fin.T + offset)
        uvs.append(fin.uv)
        part_ids.append(np.full(len(fin.T), k))
        offset += len(P)
    return np.vstack(verts), np.vstack(tris), np.concatenate(uvs), np.concatenate(part_ids)


def smooth_vertex_normals(V, T):
    fn = np.cross(V[T[:, 1]] - V[T[:, 0]], V[T[:, 2]] - V[T[:, 0]])
    out = np.zeros_like(V)
    for k in range(3):
        np.add.at(out, T[:, k], fn)
    length = np.linalg.norm(out, axis=1, keepdims=True)
    length[length < 1e-12] = 1
    return out / length


def static_object(name, V, T, UV, material=None, colors=None):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata([tuple(p) for p in V], [], [tuple(t) for t in T])
    mesh.update()
    for poly in mesh.polygons:
        poly.use_smooth = True
    layer = mesh.uv_layers.new(name="UVMap")
    layer.data.foreach_set("uv", UV.reshape(-1))
    if colors is not None:
        attr = mesh.color_attributes.new("Col", "FLOAT_COLOR", "POINT")
        attr.data.foreach_set("color", np.concatenate([colors, np.ones((len(colors), 1))], axis=1).reshape(-1))
    if material is not None:
        mesh.materials.append(material)
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(obj)
    return obj


def export_static(path, obj):
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.export_scene.fbx(filepath=str(path), object_types={"MESH"}, **FBX_OPTIONS)


# --- spec -> posed static mesh -------------------------------------------------------------------------------------------------
ARM_GROUPS = ("clavicle_", "upperarm_", "lowerarm_", "hand_", "thumb_", "index_", "middle_", "ring_", "pinky_")
BOB_GROUPS = ("spine_02", "spine_03", "neck", "head", "clavicle_")


def build_parts(asm, spec, seed=0):
    """All parts of one spectator on the rest body (garments depend only on the rest pose)."""
    import BuildCrowdHeadwear as HW
    rest, H = asm.rest, asm.rest.H
    top, bottom = spec.get("top"), spec.get("bottom")
    parts = []
    sleeve = 1.0
    if top:
        parts += G.upper_garment(rest, top, seed)
        sleeve = G.UPPER_STYLES[top]["sleeve"]
    if bottom:
        cover = G.UPPER_STYLES[top]["hem"] * H if top else None
        parts += G.lower_garment(rest, bottom, seed, cover_z=cover)
    parts += G.shoes(rest, spec.get("shoe", "trainer"))
    parts += [G.head_piece(rest)] + G.hand_pieces(rest, sleeve) + G.eyes(rest, f"eye_{spec.get('eye', 0)}")
    fit = HW.HeadFit(rest)
    hat = spec.get("hat")
    if spec.get("hair", "short") != "bald":
        style = spec.get("hair", "short")
        if hat and style in ("quiff", "curly", "short"):
            style = "crop"
        parts += HW.hair(rest, style, fit, seed)
    if hat == "beanie":
        parts += HW.beanie(rest, fit, seed, pompom=spec.get("pompom", False))
    elif hat == "flatcap":
        parts += HW.flat_cap(rest, fit, seed)
    elif hat == "basecap":
        parts += HW.base_cap(rest, fit, seed, backwards=spec.get("backwards", False))
    if spec.get("glasses"):
        parts += HW.glasses(rest, fit, spec["glasses"])
    if spec.get("scarf"):
        parts += HW.scarf(rest, fit, seed)
    return parts


def seat_origin(asm, pose_mode, Bp, V):
    """Origin of the static mesh: seat contact for seated figures, midpoint of the feet on the ground for standing ones."""
    rest = asm.rest
    if pose_mode == "seated":
        sel = np.isin(rest.dom, ("pelvis", "thigh_l", "thigh_r")) & (Bp[:, 1] > Bp[np.isin(rest.dom, ("pelvis",)), 1].mean() - 14)
        c = Bp[sel]
        zmin = c[:, 2].min()
        return np.array([0.0, c[c[:, 2] < zmin + 1.5][:, 1].mean(), zmin])
    zmin = V[:, 2].min()
    return np.array([0.0, V[V[:, 2] < zmin + 1.0][:, 1].mean(), zmin])


def pose_figure(asm, pose, pose_name, **kw):
    """Pose the armature; for seated poses iterate once so the buttocks rest exactly on the seat plane."""
    import BuildCrowdPoses as POSES
    body, rest = asm.body, asm.rest
    hip_above = None
    for _ in range(2):
        mode = POSES.configure(pose, pose_name, body.height, hip_above, **kw)
        pose.apply()
        Bp = asm.body_points()
        if mode != "seated":
            break
        hip = pose.pos("thigh_l")
        sel = np.isin(rest.dom, ("pelvis", "thigh_l", "thigh_r")) & (Bp[:, 1] > hip[1] - 10)
        hip_above = hip[2] - Bp[sel, 2].min()
    return mode, Bp


def vertex_data(asm, finals, V, T):
    """Per-vertex colour channels: R = self-occlusion, G = arm sway weight, B = upper-body bob weight."""
    ids = asm.index
    arm_cols = [i for n, i in ids.items() if n.startswith(ARM_GROUPS)]
    bob_cols = [i for n, i in ids.items() if n.startswith(BOB_GROUPS)]
    W = np.vstack([f.W for f in finals])
    sway = W[:, arm_cols].sum(axis=1)
    bob = W[:, bob_cols].sum(axis=1)
    bvh = BVHTree.FromPolygons([tuple(p) for p in V], [tuple(t) for t in T])
    normals = smooth_vertex_normals(V, T)
    rng = np.random.default_rng(1234)
    dirs = rng.normal(size=(20, 3))
    dirs /= np.linalg.norm(dirs, axis=1, keepdims=True)
    ao = np.ones(len(V))
    for i, (p, n) in enumerate(zip(V, normals)):
        hits = 0
        origin = Vector(tuple(p + n * 0.15))
        for d in dirs:
            if d @ n < 0:
                d = -d
            if bvh.ray_cast(origin, Vector(tuple(d)), 14.0)[0] is not None:
                hits += 1
        ao[i] = 1.0 - hits / len(dirs)
    ao = 0.45 + 0.55 * ao ** 0.8
    return np.stack([ao, np.clip(sway, 0, 1), np.clip(bob, 0, 1)], axis=1)
