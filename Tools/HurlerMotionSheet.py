"""Contact sheets for animation QA (Workbench, headless). Rows are views, columns are frames across the clip.

Draws a scrolling ground grid (it moves backwards at the clip's advertised speed, so feet that slide drift against the
grid lines) and an optional QA sliotar following the clip's ball path.
"""

import math
import os
import tempfile
from pathlib import Path

import numpy as np

VIEWS = {"side": (-90, 8), "front": (0, 6), "tq": (-42, 10), "tqb": (-140, 10), "back": (180, 6), "left": (90, 8),
         "top": (0, 80), "low": (-60, -4)}


class Sheet:
    def __init__(self, tile=256, ortho=250.0, target=(0.0, -8.0, 92.0)):
        import bpy
        from mathutils import Vector
        self.bpy = bpy
        self.tile, self.ortho, self.target = tile, ortho, Vector(target)
        scene = bpy.context.scene
        self.scene = scene
        scene.render.resolution_x = scene.render.resolution_y = tile
        scene.render.resolution_percentage = 100
        scene.render.engine = "BLENDER_WORKBENCH"
        scene.render.image_settings.file_format = "PNG"
        scene.render.film_transparent = False
        scene.view_settings.view_transform = "Standard"
        scene.view_settings.look = "None"
        shading = scene.display.shading
        shading.light = "STUDIO"
        shading.color_type = "MATERIAL"
        shading.show_cavity = False
        shading.show_shadows = True
        shading.background_type = "WORLD"
        world = scene.world or bpy.data.worlds.new("SheetWorld")
        scene.world = world
        world.use_nodes = True
        world.node_tree.nodes["Background"].inputs["Color"].default_value = (0.36, 0.38, 0.41, 1)
        world.color = (0.36, 0.38, 0.41)
        cam_data = bpy.data.cameras.new("SheetCamera")
        cam_data.type = "ORTHO"
        cam_data.ortho_scale = ortho
        cam_data.clip_start, cam_data.clip_end = 5, 40000
        self.cam = bpy.data.objects.new("SheetCamera", cam_data)
        bpy.context.collection.objects.link(self.cam)
        scene.camera = self.cam
        self.temp = []
        self._make_ground()
        self.dir = Vector((0, -1, 0))
        self.speed = 0.0
        self.ball = None
        self.folder = tempfile.mkdtemp(prefix="sheet_", dir=str(Path(__file__).resolve().parents[1] / "Saved" / "HurlerMotion" / "scratch"))

    def _material(self, name, color):
        bpy = self.bpy
        mat = bpy.data.materials.new(name)
        mat.diffuse_color = (*color, 1)
        mat.use_nodes = True
        mat.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (*color, 1)
        return mat

    def _make_ground(self):
        bpy = self.bpy
        mesh = bpy.data.meshes.new("SheetGround")
        mesh.from_pydata([(-300, -400, -0.2), (300, -400, -0.2), (300, 400, -0.2), (-300, 400, -0.2)], [], [(0, 1, 2, 3)])
        obj = bpy.data.objects.new("SheetGround", mesh)
        bpy.context.collection.objects.link(obj)
        mesh.materials.append(self._material("SheetGroundMat", (0.17, 0.26, 0.15)))
        self.temp.append(obj)
        self.marks = []
        mark_mat = self._material("SheetMarkMat", (0.85, 0.85, 0.8))
        for i in range(-8, 9):
            m = bpy.data.meshes.new(f"SheetMark{i}")
            m.from_pydata([(-300, -1.2, 0), (300, -1.2, 0), (300, 1.2, 0), (-300, 1.2, 0)], [], [(0, 1, 2, 3)])
            o = bpy.data.objects.new(f"SheetMark{i}", m)
            bpy.context.collection.objects.link(o)
            m.materials.append(mark_mat)
            o.location = (0, i * 50.0, 0.0)
            self.temp.append(o)
            self.marks.append((o, i * 50.0))
        # lateral marks (side-step clips)
        self.lmarks = []
        for i in range(-8, 9):
            m = bpy.data.meshes.new(f"SheetLMark{i}")
            m.from_pydata([(-1.2, -400, 0), (1.2, -400, 0), (1.2, 400, 0), (-1.2, 400, 0)], [], [(0, 1, 2, 3)])
            o = bpy.data.objects.new(f"SheetLMark{i}", m)
            bpy.context.collection.objects.link(o)
            m.materials.append(mark_mat)
            o.location = (i * 50.0, 0, 0.0)
            self.temp.append(o)
            self.lmarks.append((o, i * 50.0))
        sphere = bpy.data.meshes.new("QABall")
        import bmesh
        bm = bmesh.new()
        bmesh.ops.create_uvsphere(bm, u_segments=16, v_segments=10, radius=3.6)
        bm.to_mesh(sphere)
        bm.free()
        ball = bpy.data.objects.new("QA_Sliotar", sphere)
        bpy.context.collection.objects.link(ball)
        sphere.materials.append(self._material("QABallMat", (0.95, 0.35, 0.05)))
        ball.hide_render = True
        self.ball_obj = ball
        self.temp.append(ball)

    def configure(self, clip):
        from mathutils import Vector
        self.speed = clip.speed
        self.dir = Vector((clip.dir[0], clip.dir[1], 0.0))
        self.ball = clip.ball
        self.ball_obj.hide_render = clip.ball is None

    def _place_marks(self, frame):
        t = frame / 60.0
        shift = -self.dir * self.speed * t     # ground moves opposite to the character's motion
        use_long = abs(self.dir.y) >= abs(self.dir.x)
        for o, base in self.marks:
            o.hide_render = not use_long
            o.location = (0, ((base + shift.y) % 400.0) - 200.0 if use_long else base, 0)
        for o, base in self.lmarks:
            o.hide_render = use_long
            o.location = (((base + shift.x) % 400.0) - 200.0 if not use_long else base, 0, 0)

    def _place_camera(self, view, target):
        az, el = VIEWS[view]
        a, e = math.radians(az), math.radians(el)
        from mathutils import Vector
        offset = Vector((math.sin(a) * math.cos(e), -math.cos(a) * math.cos(e), math.sin(e))) * 900.0
        self.cam.location = target + offset
        self.cam.rotation_euler = (target - self.cam.location).to_track_quat("-Z", "Y").to_euler()

    def _tile(self, name):
        bpy = self.bpy
        path = os.path.join(self.folder, name + ".png")
        self.scene.render.filepath = path
        bpy.ops.render.render(write_still=True)
        image = bpy.data.images.load(path)
        px = np.empty(len(image.pixels), dtype=np.float32)
        image.pixels.foreach_get(px)
        size = image.size[0]
        bpy.data.images.remove(image)
        os.remove(path)
        return px.reshape(size, size, 4)

    def render(self, frames, views, out, rig=None, track_root=False, target=None, ortho=None):
        bpy = self.bpy
        from mathutils import Vector
        if ortho:
            self.cam.data.ortho_scale = ortho
        rows = []
        for view in views:
            row = []
            for f in frames:
                self.scene.frame_set(int(f))
                self._place_marks(int(f))
                if self.ball is not None:
                    self.ball_obj.location = tuple(self.ball[min(int(f), len(self.ball) - 1)])
                tgt = Vector(target) if target else self.target
                self._place_camera(view, tgt)
                row.append(self._tile(f"{view}_{f}"))
            rows.append(np.concatenate(row, axis=1))
        sheet = np.concatenate(rows[::-1], axis=0)
        image = bpy.data.images.new("sheet", sheet.shape[1], sheet.shape[0], alpha=True)
        image.pixels.foreach_set(sheet.reshape(-1))
        image.filepath_raw = str(out)
        image.file_format = "PNG"
        image.save()
        bpy.data.images.remove(image)
        return sheet.shape

    def close(self):
        bpy = self.bpy
        for o in self.temp:
            bpy.data.objects.remove(o, do_unlink=True)
        bpy.data.objects.remove(self.cam, do_unlink=True)
        try:
            os.rmdir(self.folder)
        except OSError:
            pass
