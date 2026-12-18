"""Build the Ashfield stadium in Blender, save the .blend, export FBX meshes, layout.json and crowd_rows.json.

    blender --background --python-exit-code 1 -t 6 --python Tools\\BuildStadium.py -- [--phase 1] [--out <dir>]
            [--no-blend] [--no-fbx] [--render broadcast,aerial,...] [--samples 64]

Textures must already exist in <out>\\Textures (python venv: Tools\\BuildStadiumTextures.py).  Everything is deterministic.
Phases: 1 far main stand + perimeter + floodlights; 2 near terrace + end terraces; 3 details; 4 surroundings.
"""

import argparse
import json
import math
import sys
import time
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))

import bpy  # noqa: E402
import numpy as np  # noqa: E402

import BuildStadiumConfig as C  # noqa: E402
import BuildStadiumGeo as G  # noqa: E402
import HurlerCommon as HC  # noqa: E402

REPO = TOOLS.parent
DEFAULT_OUT = REPO / "Saved" / "Stadium" / "build"


def parse():
    parser = argparse.ArgumentParser()
    parser.add_argument("--phase", type=int, choices=(1, 2, 3), default=3)
    parser.add_argument("--out", default=str(DEFAULT_OUT))
    parser.add_argument("--no-blend", action="store_true")
    parser.add_argument("--no-fbx", action="store_true")
    parser.add_argument("--render", default="")
    parser.add_argument("--samples", type=int, default=64)
    parser.add_argument("--width", type=int, default=1920)
    parser.add_argument("--sky", default="kloofendal_48d_partly_cloudy_puresky_2k.hdr")
    parser.add_argument("--lighting", default="overcast", choices=("overcast", "sunny"))
    parser.add_argument("--device", default="GPU")
    return parser.parse_args(sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else [])


def collection(name):
    col = bpy.data.collections.get(name) or bpy.data.collections.new(name)
    if name not in bpy.context.scene.collection.children:
        bpy.context.scene.collection.children.link(col)
    return col


def reset_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    HC.use_centimetres()
    scene = bpy.context.scene
    scene.unit_settings.system = "METRIC"
    scene.unit_settings.scale_length = 0.01
    scene.unit_settings.length_unit = "CENTIMETERS"


def build_scene(args, tex_dir):
    import BuildStadiumMainStand as MS
    import BuildStadiumPerimeter as PM
    import BuildStadiumFloodlights as FL
    import BuildStadiumMaterials as BM

    reset_scene()
    t0 = time.time()
    mats = BM.build_all(tex_dir)
    meshes = []       # (object, geo, collection name)
    layout_instances = {}
    crowd_rows = []
    info = {"phase": args.phase}

    def add(geo, coll, location=(0, 0, 0)):
        obj = G.to_object(geo, collection(coll), {s: mats[s] for s in geo.slots if s in mats})
        for s in geo.slots:
            if s not in mats:
                raise RuntimeError(f"No material built for slot {s} of {geo.name}")
        meshes.append((obj, geo, coll))
        return obj

    # ---- phase 1 ---------------------------------------------------------------------------------------------------------
    stand = MS.build()
    add(stand["bowl"], "MainStand")
    add(stand["roof"], "MainStand")
    add(stand["glass"], "MainStand")
    crowd_rows += stand["crowd_rows"]
    per = PM.build()
    add(per["per"], "Perimeter")
    add(per["glass"], "Perimeter")
    info["ballstop_pole_sockets_ue"] = per["info"]["ballstop_pole_sockets"]
    # The game builds the ball-stop nets (AHurlingPitch: GoalLine + 625 cm, 9.05 m high); their bounds keep cameras clear.
    info["ballstop"] = dict(x=C.BALLSTOP_X, half_width_y=1230.0, top_z=905.0)
    fl = FL.build()
    origin_light = add(fl["geo"], "Floodlights")
    names = ["Floodlight_NE", "Floodlight_NW", "Floodlight_SE", "Floodlight_SW"]
    layout_instances["SM_Stadium_Floodlight"] = []
    for name, (x, y) in zip(names, C.FLOOD_POS):
        o = bpy.data.objects.new(name, origin_light.data)
        collection("Floodlights").objects.link(o)
        o.location = (x, y, 0)
        o.rotation_euler = (0, 0, math.radians(FL.aim_yaw_blender(x, y)))
        layout_instances["SM_Stadium_Floodlight"].append(dict(
            name=name, location=C.ue((x, y, 0)), yaw_degrees=C.ue_yaw(FL.aim_yaw_blender(x, y)),
            note="lamp bank faces mesh +X; yaw aims it at the pitch centre", lamp_height_cm=round(fl["top_z"] - 190.0, 1)))
    info["lamp_aim"] = fl["aim_dir"]
    # ---- phase 2: near terrace and +X end terrace -------------------------------------------------------------------------
    if args.phase >= 2:
        import BuildStadiumTerraces as TR
        near = TR.build_near()
        add(near["geo"], "NearTerrace")
        add(near["fence"], "NearTerrace")
        crowd_rows += near["crowd_rows"]
        end = TR.build_end()
        add(end["geo"], "EndTerrace")
        add(end["fence"], "EndTerrace")
        crowd_rows += end["crowd_rows"]
        info["end_terrace"] = dict(top_z=end["top_z"], back_x=end["back_x"], front_x=end["front_x"],
                                   front_fence_top_z=end["front_fence_top_z"], back_fence_top_z=end["back_fence_top_z"],
                                   half_width_y=end["half_width_y"], mirrored_by_game="rotate 180 degrees about Z for the -X end")

    if args.phase >= 3:
        import BuildStadiumDetails as DT
        board = DT.scoreboard()
        add(board["geo"], "Scoreboard")
        info["scoreboard"] = dict(centre_ue=C.ue(board["position"]), facing="toward the pitch (-X in Blender/Unreal)",
                                  panels=["ScorePanel (4 emissive blank quads, UV 0-1 each)"], **board["bounds"])
        flag = DT.flags()
        add(flag["poles"], "Flags")
        add(flag["flag"], "Flags")
        layout_instances["flagpole_tops_ue"] = [C.ue((p["x"], p["y"], p["z"])) for p in flag["layout"]]
        details = DT.small_props()
        add(details["geo"], "Details")

    print(f"scene built in {time.time() - t0:.1f}s")
    return dict(meshes=meshes, layout_instances=layout_instances, crowd_rows=crowd_rows, info=info, mats=mats)


def is_nanite(name):
    """Glass, chain-link fence, flags and other masked/translucent/two-sided meshes stay out of Nanite."""
    return not name.endswith(("Glass", "Fence", "Flags"))


def triangle_stats(meshes):
    stats = []
    for obj, geo, coll in meshes:
        lo, hi = geo.bounds()
        stats.append(dict(name=obj.name, collection=coll, triangles=geo.triangles, vertices=geo.count,
                          slots=[f"Stadium_{s}" for s in geo.slots], nanite=is_nanite(obj.name),
                          bounds_min=[round(float(v), 3) for v in lo], bounds_max=[round(float(v), 3) for v in hi]))
    return stats


def export_fbx(out_dir, meshes):
    mesh_dir = Path(out_dir) / "Meshes"
    mesh_dir.mkdir(parents=True, exist_ok=True)
    for obj, geo, coll in meshes:
        HC.check_units()
        bpy.ops.object.select_all(action="DESELECT")
        obj.select_set(True)
        bpy.context.view_layer.objects.active = obj
        path = mesh_dir / f"{obj.name}.fbx"
        bpy.ops.export_scene.fbx(filepath=str(path), object_types={"MESH"}, bake_anim=False, colors_type="LINEAR", **HC._COMMON)
        print(f"fbx {path.name} {path.stat().st_size / 1e6:.1f} MB, {geo.triangles} triangles")


def write_json(out_dir, built):
    out = Path(out_dir)
    meshes = []
    for obj, geo, coll in built["meshes"]:
        meshes.append(dict(asset=f"SM_{obj.name[3:]}" if obj.name.startswith("SM_") else obj.name, file=f"Meshes/{obj.name}.fbx",
                           location=[0, 0, 0], yaw_degrees=0, nanite=is_nanite(obj.name), collision="none",
                           triangles=geo.triangles, materials=[f"MI_Stadium_{s}" for s in geo.slots],
                           rotate_for_minus_x_end=obj.name.startswith("SM_Stadium_End")))
    layout = dict(
        version=1, units="cm",
        convention=("All positions and yaws are in Unreal coordinates (x, y_ue = -y_blender, z; yaw in Unreal degrees). Every "
                    "mesh is authored in world space with its pivot at the origin: spawn each at (0,0,0), yaw 0."),
        pitch=dict(goal_line_x=C.GOAL_X, touchline_y=C.TOUCH_Y, runoff=C.RUNOFF),
        meshes=meshes, instances=built["layout_instances"], info=built["info"],
        interface=dict(
            kerb_inner_y=C.KERB_Y0, kerb_inner_x=C.KERB_X0, walkway_top_z=C.WALK_Z,
            note=("Perimeter kerb and tarmac start 5.0 m beyond the touchlines (y=+/-4,750) and 7,950 cm along x; the tarmac top is "
                  "+1.0 cm and the kerb top +1.4 cm. Trim the turf mesh to that rectangle or keep it below +0.5 cm.")))
    (out / "layout.json").write_text(json.dumps(layout, indent=1))
    (out / "crowd_rows.json").write_text(json.dumps(dict(
        version=1, units="cm", convention=layout["convention"],
        fields="start = centre of the first seat pan surface (z = seat_height_cm); direction = unit vector along the row; "
               "facing_yaw_degrees = Unreal yaw the seated person faces; floor_z_cm = tread under the feet.",
        rows=built["crowd_rows"]), indent=0))
    print("wrote layout.json and crowd_rows.json,", len(built["crowd_rows"]), "rows")


def save_blend(built):
    art = REPO / "Art"
    art.mkdir(exist_ok=True)
    path = art / "AshfieldStadium.blend"
    bpy.ops.file.make_paths_relative() if False else None
    bpy.ops.wm.save_as_mainfile(filepath=str(path), compress=True)
    print(f"saved {path} {path.stat().st_size / 1e6:.1f} MB")


def main():
    args = parse()
    out = Path(args.out).resolve()
    tex_dir = out / "Textures"
    built = build_scene(args, tex_dir)
    stats = triangle_stats(built["meshes"])
    total = sum(s["triangles"] for s in stats)
    print(json.dumps(stats, indent=0))
    print("TOTAL TRIANGLES", total)
    out.mkdir(parents=True, exist_ok=True)
    (out / "stats.json").write_text(json.dumps(dict(meshes=stats, total_triangles=total), indent=1))
    if not args.no_fbx:
        export_fbx(out, built["meshes"])
        write_json(out, built)
    if args.render:
        import BuildStadiumRender as BR
        BR.render_views(args, out, [v for v in args.render.split(",") if v])
    if not args.no_blend:
        save_blend(built)


main()
