"""One command to rebuild the whole PitchKit: fetch verified sources, bake textures, build meshes, validate, publish.

    python Tools\\BuildPitch.py fetch                 # download + verify the CC0 sources into Saved\\PitchKit\\downloads
    python Tools\\BuildPitch.py textures [--what turf,goal,net,sliotar,furniture,environment]
    python Tools\\BuildPitch.py meshes [--only surface,goals,...]
    python Tools\\BuildPitch.py kit                   # assemble Saved\\PitchKit\\build\\kit (import-ready folder)
    python Tools\\BuildPitch.py unreal [--render]     # import the kit into Saved\\StagePitch (idempotent)
    python Tools\\BuildPitch.py shots [--shots a+b]   # in-engine review captures (real RHI) graded to PNG
    python Tools\\BuildPitch.py publish               # atomically replace Saved\\PitchKit\\LATEST with a MANIFEST
    python Tools\\BuildPitch.py all                   # fetch, textures, meshes, kit, unreal, publish

Only the Python standard library is needed here; Blender (4.5, portable) and Unreal Engine 5.7 are driven as
subprocesses, one at a time. Set BLENDER to override the Blender path. Nothing here touches ``Content``,
``Source`` or ``Config`` of the game project, or any running editor: Unreal work happens in the disposable project
``Saved\\StagePitch``.
"""

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import time
import urllib.request
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import BuildPitchCommon as C  # noqa: E402

TOOLS = C.REPO / "Tools"
KIT_DEV = C.BUILD / "kit"

# --- CC0 sources: every external byte is pinned by SHA-256 (see Docs/Sources/Pitch.md) ----------------------------
POLYHAVEN = "https://dl.polyhaven.org/file/ph-assets/Textures/jpg/4k"
SOURCES = [
    {"id": "ambientcg_Grass008_4K-JPG", "provider": "ambientCG", "page": "https://ambientcg.com/a/Grass008",
     "url": "https://ambientcg.com/get?file=Grass008_4K-JPG.zip", "dest": "ambientcg/Grass008_4K-JPG.zip",
     "sha256": "89f9c910f68ea9799a13f54ebd921f2436666de76d2797231a6b6fdfc5eeb83c", "unzip": "ambientcg/Grass008_4K-JPG",
     "licence": "CC0 1.0", "use": "mown turf detail layer (albedo, normal, roughness, AO, displacement)"},
] + [
    {"id": f"polyhaven_baseball_playground_{name}", "provider": "Poly Haven",
     "page": "https://polyhaven.com/a/baseball_playground",
     "url": f"{POLYHAVEN}/baseball_playground/baseball_playground_{name}_4k.jpg",
     "dest": f"polyhaven/baseball_playground/baseball_playground_{name}_4k.jpg", "sha256": digest, "licence": "CC0 1.0",
     "use": "bare trampled soil layer for worn goalmouths and the centre"}
    for name, digest in (
        ("diff", "21aea9d911ebca946011546b2e25ec6ab114611327d8411e09b51a8c92ce156a"),
        ("nor_gl", "883b541a65fdc5b76faec3f1d59cad664cb9e14f2b88c9753d1e4c3a224166fd"),
        ("rough", "b3efcec4e8eaf1c9182c6752c4cb1c95b5bf8fec5464e645269e396b8becb444"),
        ("ao", "a48f077aa4953c5e216036963e265d83bdff76ecaa78d7589b9f684b6e51fecd"),
        ("disp", "90bb664d3c3a53167c369f326a56bfd0cc18250999bce83deb17989aea4b87fa"))
]


def sources_extra():
    """Sources added by later phases live in BuildPitchSources.py when present (kept out of this file's diff)."""
    try:
        import BuildPitchSources as extra
        return list(extra.SOURCES)
    except ImportError:
        return []


def fetch(strict=True):
    for source in SOURCES + sources_extra():
        target = C.DOWNLOADS / source["dest"]
        target.parent.mkdir(parents=True, exist_ok=True)
        if not target.exists():
            C.log(f"download {source['url']}")
            request = urllib.request.Request(source["url"], headers={"User-Agent": "AshfieldPitchKit/1.0 (CC0 fetch)"})
            with urllib.request.urlopen(request, timeout=120) as response, open(target, "wb") as handle:
                shutil.copyfileobj(response, handle)
            time.sleep(1.5)                                   # be polite to the hosts
        digest = C.sha256(target)
        if source.get("sha256") and digest != source["sha256"]:
            raise SystemExit(f"checksum mismatch for {source['id']}: {digest} != {source['sha256']}")
        if not source.get("sha256"):
            C.log(f"UNPINNED {source['id']}: sha256 {digest}")
            if strict:
                raise SystemExit("pin the checksum in BuildPitch.SOURCES before continuing")
        if source.get("unzip"):
            folder = C.DOWNLOADS / source["unzip"]
            if not folder.exists():
                with zipfile.ZipFile(target) as archive:
                    archive.extractall(folder)
        C.log(f"ok {source['id']} {digest[:12]}")


# --- Blender / Unreal subprocesses -----------------------------------------------------------------------------
def blender_path():
    path = Path(os.environ.get("BLENDER") or C.BLENDER_DEFAULT)
    if not path.exists():
        raise SystemExit(f"Blender not found at {path}; set BLENDER")
    return path


def run_blender(script, *args, blend=None, threads=6):
    command = [str(blender_path()), "--background", "--factory-startup", "--python-exit-code", "1", "-t", str(threads)]
    if blend:
        command.append(str(blend))
    command += ["--python", str(TOOLS / script), "--", *args]
    C.log("blender " + " ".join(command[-6:]))
    result = subprocess.run(command)
    if result.returncode:
        raise SystemExit(f"{script} failed with exit code {result.returncode}")


def run_unreal(script, env, render=False, log=None, resolution=None):
    command = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(TOOLS / "BuildPitchStage.ps1"),
               "-Script", str(TOOLS / script), "-Env", ",".join(f"{k}={v}" for k, v in env.items())]
    if render:
        command.append("-Render")
    if log:
        command += ["-Log", str(log)]
    result = subprocess.run(command)
    if result.returncode:
        raise SystemExit(f"{script} failed in Unreal (exit {result.returncode}); see {log or 'build\\unreal.log'}")


# --- kit assembly and publishing --------------------------------------------------------------------------------
def assemble(destination, link=True):
    """Copy (or hard-link) textures, meshes and data into an import-ready folder."""
    destination = Path(destination)
    if destination.exists():
        shutil.rmtree(destination)
    for sub, pattern, source in (("Textures", "T_*.png", C.BUILD / "textures"), ("Meshes", "SM_*.fbx", C.BUILD / "meshes"),
                                 ("Data", "*.json", C.BUILD / "data"), ("Data", "texture_stats.json", C.BUILD / "textures")):
        (destination / sub).mkdir(parents=True, exist_ok=True)
        for item in sorted(source.glob(pattern)) if source.exists() else []:
            target = destination / sub / item.name
            if link:
                try:
                    os.link(item, target)
                    continue
                except OSError:
                    pass
            shutil.copy2(item, target)
    return destination


def publish():
    import BuildPitchManifest as manifest
    staging = C.KIT / f"LATEST.tmp-{int(time.time())}"
    assemble(staging, link=False)
    renders = C.BUILD / "renders"
    if renders.exists():
        (staging / "Renders").mkdir()
        for image in sorted(renders.glob("*.png")):
            shutil.copy2(image, staging / "Renders" / image.name)
    manifest.write(staging)
    problems = manifest.verify(staging)
    if problems:
        shutil.rmtree(staging)
        raise SystemExit("publish aborted:\n  " + "\n  ".join(problems))
    previous = C.KIT / "LATEST.old"
    if previous.exists():
        shutil.rmtree(previous)
    if C.LATEST.exists():
        C.LATEST.rename(previous)
    staging.rename(C.LATEST)
    if previous.exists():
        shutil.rmtree(previous)
    C.log(f"published {C.LATEST}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", choices=["fetch", "textures", "meshes", "kit", "unreal", "shots", "publish", "all"])
    parser.add_argument("--what", default="turf")
    parser.add_argument("--only", default="all")
    parser.add_argument("--render", action="store_true")
    parser.add_argument("--shots", default="broadcast")
    parser.add_argument("--parts", default="turf")
    parser.add_argument("--exposure", default="1.6")
    parser.add_argument("--params", default="")
    args = parser.parse_args()
    C.BUILD.mkdir(parents=True, exist_ok=True)
    command = args.command
    if command in ("fetch", "all"):
        fetch()
    if command in ("textures", "all"):
        run_blender("BuildPitchTextures.py", "--what", args.what if command != "all" else "all",
                    "--out", str(C.BUILD / "textures"))
    if command in ("meshes", "all"):
        run_blender("BuildPitchMeshes.py", "--only", args.only, "--out", str(C.BUILD / "meshes"))
    if command in ("kit", "unreal", "all"):
        assemble(KIT_DEV)
    if command in ("unreal", "all"):
        run_unreal("ImportPitchKit.py", {"ASHFIELD_PITCHKIT": KIT_DEV, "ASHFIELD_PITCH_PARTS": args.parts if command != "all"
                                         else "all"}, render=args.render or command == "all",
                   log=C.BUILD / "unreal.log")
    if command == "shots":
        shots_dir = C.BUILD / "shots"
        shots_dir.mkdir(parents=True, exist_ok=True)
        env = {"PITCH_SHOTS": args.shots, "PITCH_OUT": shots_dir, "PITCH_EV": "0.0"}
        if args.params:
            env["PITCH_PARAMS"] = args.params
        run_unreal("BuildPitchStageShot.py", env, render=True, log=C.BUILD / "shot.log")
        captures = [str(path) for path in shots_dir.glob("*.hdr")]
        run_blender("BuildPitchGrade.py", "--in", *captures, "--out", str(C.BUILD / "renders"), "--exposure", args.exposure)
    if command in ("publish", "all"):
        publish()


if __name__ == "__main__":
    main()
