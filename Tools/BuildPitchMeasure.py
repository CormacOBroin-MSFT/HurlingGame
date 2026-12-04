"""Measure the exported goal geometry from the .blend objects (independent of the build constants).

    blender -b kit.blend --python Tools/BuildPitchMeasure.py

Prints the post height, the clear width between the post inner faces, the crossbar underside height, the net front/back
extents and the ball-stop net extents, by inspecting vertex positions of SM_GoalPosts / SM_GoalNet / SM_Backstop*.
"""

import math

import bpy
from mathutils import Vector


def verts(name):
    obj = bpy.data.objects[name]
    return [obj.matrix_world @ v.co for v in obj.data.vertices]


def main():
    posts = verts("SM_GoalPosts")
    # uprights: the ring of vertices at z = 320.8 is the plain 14 cm tube just above the telescopic joint
    tube = [p for p in posts if abs(p.z - 320.8) < 0.05]
    right = [p for p in tube if p.y > 0]
    left = [p for p in tube if p.y < 0]
    inner_right, inner_left = min(p.y for p in right), max(p.y for p in left)
    print(f"MEASURE post inner faces y = {inner_left:.2f} / {inner_right:.2f}; clear width {inner_right - inner_left:.2f} cm")
    print(f"MEASURE post front face x = {min(p.x for p in tube):.2f}, back face x = {max(p.x for p in tube):.2f}, "
          f"diameter {max(p.x for p in tube) - min(p.x for p in tube):.2f}")
    print(f"MEASURE post top z = {max(p.z for p in posts):.2f}")
    bar = [p for p in posts if abs(abs(p.y) - 327.0) < 0.05 and abs(p.x - 7257.0) < 7.5 and 240.0 < p.z < 275.0]
    print(f"MEASURE crossbar tube underside z = {min(p.z for p in bar):.2f}, top z = {max(p.z for p in bar):.2f}")
    fittings = [p for p in posts if abs(p.y) < 320.0 and 240.0 < p.z < 275.0 and abs(p.x - 7257.0) < 9.0]
    print(f"MEASURE lowest crossbar fitting (clip/clamp bolt) z = {min(p.z for p in fittings):.2f}")
    net = verts("SM_GoalNet")
    print(f"MEASURE goal net x {min(p.x for p in net):.1f}..{max(p.x for p in net):.1f}, y {min(p.y for p in net):.1f}.."
          f"{max(p.y for p in net):.1f}, z {min(p.z for p in net):.1f}..{max(p.z for p in net):.1f}")
    for name in ("SM_BackstopNet", "SM_BackstopFrame"):
        v = verts(name)
        print(f"MEASURE {name} x {min(p.x for p in v):.1f}..{max(p.x for p in v):.1f}, y {min(p.y for p in v):.1f}.."
              f"{max(p.y for p in v):.1f}, z {min(p.z for p in v):.1f}..{max(p.z for p in v):.1f}")
    frame = verts("SM_BackstopFrame")

    def ring_centre(z):
        ring = [p for p in frame if abs(p.z - z) < 0.05 and p.y > 1200.0]
        return sum(p.x for p in ring) / len(ring) if ring else None

    low, high = ring_centre(349.0), ring_centre(899.0)
    if low is not None and high is not None:
        print(f"MEASURE backstop pole axis x at z=349 is {low:.1f}, at z=899 is {high:.1f} "
              f"(lean {math.degrees(math.atan2(high - low, 550.0)):.2f} degrees back, away from the pitch)")

main()
