"""Shared Blender helpers for the Ashfield crowd kit (1 Blender unit = 1 cm, characters face Blender -Y).

* ``Body`` loads one MakeHumanVariants OBJ, scales it to the recipe stature, builds the skinned body mesh, the shared deform
  skeleton (the hurler bone names without the helper sockets) and caches automatic skin weights, so garments, hair and
  accessories generated on the body deform exactly like the skin.
* ``Pose`` is a small forward-kinematics solver working in character axes: aim a bone along a direction, reach a wrist to a
  point (two-bone IK), curl fingers and bend the spine, then bake the posed mesh to plain geometry.
Everything is deterministic and free of Blender-session state, so builders can be run in any order.
"""

import json
import math
import sys
from pathlib import Path

import bmesh
import bpy
import numpy as np
from mathutils import Matrix, Quaternion, Vector
from mathutils.kdtree import KDTree

sys.path.insert(0, str(Path(__file__).resolve().parent))
import MakeHumanVariants as mhv  # noqa: E402

REPO = Path(__file__).resolve().parents[1]
CROWD = REPO / "Saved" / "CrowdKit"
BUILD = CROWD / "build"
BODIES = BUILD / "bodies"
SIDES = ("l", "r")
FINGERS = ("thumb", "index", "middle", "ring", "pinky")
WEIGHT_CACHE = BUILD / "weights_adult_man.npz"


def reset_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    units = scene.unit_settings
    units.system, units.scale_length, units.length_unit = "METRIC", 0.01, "CENTIMETERS"
    return scene


def load_obj(path):
    vertices, uv, groups, current = [], [], {}, None
    with open(path, encoding="utf-8") as lines:
        for line in lines:
            parts = line.split()
            if not parts:
                continue
            kind, data = parts[0], parts[1:]
            if kind == "v":
                vertices.append(Vector(tuple(map(float, data[:3]))))
            elif kind == "vt":
                uv.append(tuple(map(float, data[:2])))
            elif kind == "g":
                current = groups.setdefault(data[0], [])
            elif kind == "f":
                current.append([tuple(int(i) - 1 for i in item.split("/")[:2]) for item in data])
    return vertices, uv, groups


def bone_table():
    """(bone, parent, head joint, tail joint) in hierarchy order. Names follow the hurler skeleton contract."""
    rows = [("pelvis", "root", "pelvis", "spine-3"), ("spine_01", "pelvis", "spine-3", "spine-2"),
            ("spine_02", "spine_01", "spine-2", "spine-1"), ("spine_03", "spine_02", "spine-1", "neck"),
            ("neck", "spine_03", "neck", "head"), ("head", "neck", "head", "head-2")]
    for side in SIDES:
        rows += [(f"clavicle_{side}", "spine_03", f"{side}-clavicle", f"{side}-shoulder"),
                 (f"upperarm_{side}", f"clavicle_{side}", f"{side}-shoulder", f"{side}-elbow"),
                 (f"lowerarm_{side}", f"upperarm_{side}", f"{side}-elbow", f"{side}-hand"),
                 (f"hand_{side}", f"lowerarm_{side}", f"{side}-hand", f"{side}-hand-2")]
        for number, finger in enumerate(FINGERS, 1):
            for link in range(1, 4):
                parent = f"hand_{side}" if link == 1 else f"{finger}_{link - 1:02}_{side}"
                rows.append((f"{finger}_{link:02}_{side}", parent, f"{side}-finger-{number}-{link}",
                             f"{side}-finger-{number}-{link + 1}"))
        rows += [(f"thigh_{side}", "pelvis", f"{side}-upper-leg", f"{side}-knee"),
                 (f"calf_{side}", f"thigh_{side}", f"{side}-knee", f"{side}-ankle"),
                 (f"foot_{side}", f"calf_{side}", f"{side}-ankle", f"{side}-foot-1"),
                 (f"ball_{side}", f"foot_{side}", f"{side}-foot-1", f"{side}-foot-2")]
    return rows


class Body:
    """One body type at rest: skinned mesh, skeleton, joint positions (cm) and per-vertex region data."""

    def __init__(self, name, height_cm=None):
        self.name = name
        self.recipe = mhv.RECIPES[name]
        verts, self.uv, self.groups = load_obj(BODIES / f"{name}.obj")
        self.raw = verts
        body_faces = self.groups["body"]
        base = [verts[i] for face in body_faces for i, _ in face]
        floor = min(v.y for v in base)
        self.height = height_cm or self.recipe["height_cm"]
        self.scale = self.height / (max(v.y for v in base) - floor)
        self.floor = floor
        self.used = sorted({i for face in body_faces for i, _ in face})
        self.index = {old: new for new, old in enumerate(self.used)}
        self.faces = [[self.index[i] for i, _ in face] for face in body_faces]
        self.points = [self.convert(verts[i]) for i in self.used]
        self.mesh_object = None
        self.rig = None

    def convert(self, p):
        return Vector((p.x, -p.z, p.y - self.floor)) * self.scale

    def joint(self, name):
        unique = {index for face in self.groups["joint-" + name] for index, _ in face}
        return self.convert(sum((self.raw[i] for i in unique), Vector()) / len(unique))

    def build(self, link=True):
        mesh = bpy.data.meshes.new(f"{self.name}_body")
        mesh.from_pydata([tuple(p) for p in self.points], [], self.faces)
        mesh.update()
        for poly in mesh.polygons:
            poly.use_smooth = True
        obj = bpy.data.objects.new(f"{self.name}_body", mesh)
        bpy.context.scene.collection.objects.link(obj)
        self.mesh_object = obj
        self.build_rig()
        self.apply_weights()
        return self

    def build_rig(self):
        data = bpy.data.armatures.new(f"{self.name}_rig")
        rig = bpy.data.objects.new(f"{self.name}_Armature", data)
        bpy.context.scene.collection.objects.link(rig)
        bpy.context.view_layer.objects.active = rig
        rig.select_set(True)
        bpy.ops.object.mode_set(mode="EDIT")
        edit = data.edit_bones
        root = edit.new("root")
        root.head, root.tail = (0, 0, 0), (0, 0, 22)
        root.use_deform = False
        for name, parent, head, tail in bone_table():
            bone = edit.new(name)
            bone.head, bone.tail = self.joint(head), self.joint(tail)
            bone.parent = edit[parent]
            bone.use_connect = (bone.head - bone.parent.tail).length < 0.001
        bpy.ops.object.mode_set(mode="OBJECT")
        self.rig = rig
        self.bone_names = [row[0] for row in bone_table()]

    def apply_weights(self):
        """Automatic weights are computed once on the adult man and reused (identical topology) for every body type."""
        if not WEIGHT_CACHE.exists():
            if self.name != "adult_man":
                raise RuntimeError("Build the adult_man body first so the weight cache exists")
            self.compute_weights()
        cache = np.load(WEIGHT_CACHE, allow_pickle=True)
        names = list(cache["names"])
        bones, weights = cache["bones"], cache["weights"]
        obj = self.mesh_object
        for name in names:
            obj.vertex_groups.new(name=name)
        for slot in range(bones.shape[1]):
            for vertex in range(bones.shape[0]):
                w = weights[vertex, slot]
                if w > 0:
                    obj.vertex_groups[int(bones[vertex, slot])].add([vertex], float(w), "REPLACE")
        self.weight_names = names
        self.bone_index, self.bone_weight = bones, weights
        mod = obj.modifiers.new("Armature", "ARMATURE")
        mod.object = self.rig
        mod.use_deform_preserve_volume = True
        obj.parent = self.rig

    def compute_weights(self):
        obj, rig = self.mesh_object, self.rig
        bpy.ops.object.select_all(action="DESELECT")
        obj.select_set(True)
        rig.select_set(True)
        bpy.context.view_layer.objects.active = rig
        bpy.ops.object.parent_set(type="ARMATURE_AUTO")
        names = [g.name for g in obj.vertex_groups]
        count = len(obj.data.vertices)
        bones = np.zeros((count, 4), dtype=np.int16)
        weights = np.zeros((count, 4), dtype=np.float32)
        for v in obj.data.vertices:
            ranked = sorted(((g.weight, g.group) for g in v.groups), reverse=True)[:4]
            total = sum(w for w, _ in ranked)
            if total <= 0:
                raise RuntimeError(f"Vertex {v.index} has no weights")
            for slot, (w, group) in enumerate(ranked):
                bones[v.index, slot], weights[v.index, slot] = group, w / total
        WEIGHT_CACHE.parent.mkdir(parents=True, exist_ok=True)
        np.savez(WEIGHT_CACHE, names=np.array(names), bones=bones, weights=weights)
        obj.parent = None
        obj.modifiers.clear()
        obj.vertex_groups.clear()
        bpy.data.objects.remove(obj)  # rebuilt from the cache by apply_weights for a clean, identical result
        self.mesh_object = bpy.data.objects.new(f"{self.name}_body", self._fresh_mesh())
        bpy.context.scene.collection.objects.link(self.mesh_object)

    def _fresh_mesh(self):
        mesh = bpy.data.meshes.new(f"{self.name}_body")
        mesh.from_pydata([tuple(p) for p in self.points], [], self.faces)
        mesh.update()
        for poly in mesh.polygons:
            poly.use_smooth = True
        return mesh

    def dominant_bone(self):
        """Name of the strongest influence of every body vertex."""
        names = self.weight_names
        return [names[int(self.bone_index[v, 0])] for v in range(len(self.points))]

    def weights_of(self, vertex):
        return [(self.weight_names[int(self.bone_index[vertex, s])], float(self.bone_weight[vertex, s]))
                for s in range(4) if self.bone_weight[vertex, s] > 0]

    def hand_frame(self, side):
        wrist, knuckle = self.joint(f"{side}-hand"), self.joint(f"{side}-hand-2")
        middle, thumb = self.joint(f"{side}-finger-3-1"), self.joint(f"{side}-finger-1-1")
        along = (middle - wrist).normalized()
        toward_thumb = thumb - middle
        toward_thumb = (toward_thumb - along * toward_thumb.dot(along)).normalized()
        normal = along.cross(toward_thumb) if side == "l" else toward_thumb.cross(along)
        return {"centre": wrist + (knuckle - wrist) * 0.5, "along": along, "thumb": toward_thumb,
                "normal": normal.normalized()}


def kd_tree(points):
    tree = KDTree(len(points))
    for i, p in enumerate(points):
        tree.insert(p, i)
    tree.balance()
    return tree


def evaluated_points(obj):
    """World-space vertex positions of an object after its modifiers (armature pose included)."""
    graph = bpy.context.evaluated_depsgraph_get()
    evaluated = obj.evaluated_get(graph)
    mesh = evaluated.to_mesh()
    points = [evaluated.matrix_world @ v.co for v in mesh.vertices]
    evaluated.to_mesh_clear()
    return points
