"""Shape the pinned CC0 MakeHuman base mesh into an adult male athlete using MakeHuman's own CC0 macro targets.

MakeHuman's licence (LICENSE.md, section C) releases the base mesh, targets and modifiers under CC0 1.0. Only the
public target data is used; none of MakeHuman's AGPL program code is copied. A target is a sparse list of
``vertex_index dx dy dz`` offsets from the base mesh, and MakeHuman blends macro targets with weights that are
products of its gender, age, ethnicity, muscle, weight and proportion sliders. The recipe here is a young adult,
fully male, Caucasian, lean and muscular, with mildly idealised proportions.

    python Tools/MakeMaleBase.py --base base.obj --out base_male.obj [--cache <directory>]

The output keeps every group, face and UV of base.obj, so the joint helper groups move with the body and the rig
builder fits the skeleton to the athlete automatically.
"""

import argparse
import hashlib
import urllib.request
from pathlib import Path

COMMIT = "a8bc2d54ff0ac92e78ff71431b1023eda42bf482"
ROOT = f"https://raw.githubusercontent.com/makehumancommunity/makehuman/{COMMIT}/makehuman/data/targets/"

# path: (git blob SHA-1 reported by the GitHub contents API for the pinned commit, size in bytes)
TARGETS = {
    "macrodetails/caucasian-male-young.target": ("c3b82f92c5ced85599199cd184b0faf3b3fc6881", 396479),
    "macrodetails/universal-male-young-averagemuscle-averageweight.target": ("3f92e2939e50403aa89607e4889639ab337bcead", 604),
    "macrodetails/universal-male-young-averagemuscle-minweight.target": ("0a53c15a2d6cf23120c786d95b36d7a618c61acf", 147071),
    "macrodetails/universal-male-young-maxmuscle-averageweight.target": ("b7c039c7f463fe1f1721b9ab269c7248d9c4f2f7", 147110),
    "macrodetails/universal-male-young-maxmuscle-minweight.target": ("6b21e86b3800e7bd736b8d9aa98cd98040acd334", 150179),
    "macrodetails/proportions/male-young-averagemuscle-averageweight-idealproportions.target": ("c0a95b13bd0d2a78b025da7502f7b5653f917904", 164124),
    "macrodetails/proportions/male-young-averagemuscle-minweight-idealproportions.target": ("dd97298ca50b170fb3ac118f003b35a600b1f3bb", 167077),
    "macrodetails/proportions/male-young-maxmuscle-averageweight-idealproportions.target": ("e52a6aa4c4e8467cc3f64e9eec12e28595769716", 164317),
    "macrodetails/proportions/male-young-maxmuscle-minweight-idealproportions.target": ("e52a6aa4c4e8467cc3f64e9eec12e28595769716", 164317),
}

MUSCLE = 0.72        # 0.5 is average; above it blends toward MakeHuman's max-muscle targets
WEIGHT = 0.36        # below 0.5 blends toward its min-weight (lean) targets
PROPORTIONS = 0.70   # above 0.5 blends toward its idealised proportions


def macro_weights(slider):
    """MakeHuman's three-way slider: (minimum, average, maximum) weights summing to one."""
    low = max(0.0, 1.0 - 2.0 * slider)
    high = max(0.0, 2.0 * slider - 1.0)
    return {"min": low, "average": 1.0 - low - high, "max": high}


def fetch(relative, cache):
    expected_sha, size = TARGETS[relative]
    path = cache / Path(relative).name
    if not path.exists():
        request = urllib.request.Request(ROOT + relative, headers={"User-Agent": "ashfield-hurling"})
        with urllib.request.urlopen(request, timeout=60) as response:
            path.write_bytes(response.read())
    data = path.read_bytes()
    blob = hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest()
    if len(data) != size or blob != expected_sha:
        path.unlink()
        raise RuntimeError(f"{relative} does not match the pinned MakeHuman commit")
    return data.decode("utf-8")


def read_target(text):
    offsets = []
    for line in text.splitlines():
        parts = line.split()
        if len(parts) == 4 and not line.startswith("#"):
            offsets.append((int(parts[0]), float(parts[1]), float(parts[2]), float(parts[3])))
    return offsets


def blend_plan():
    muscle, weight, ideal = macro_weights(MUSCLE), macro_weights(WEIGHT), macro_weights(PROPORTIONS)["max"]
    plan = {"macrodetails/caucasian-male-young.target": 1.0}
    for muscle_name, muscle_key in (("averagemuscle", "average"), ("maxmuscle", "max")):
        for weight_name, weight_key in (("averageweight", "average"), ("minweight", "min")):
            share = muscle[muscle_key] * weight[weight_key]
            plan[f"macrodetails/universal-male-young-{muscle_name}-{weight_name}.target"] = share
            plan[f"macrodetails/proportions/male-young-{muscle_name}-{weight_name}-idealproportions.target"] = share * ideal
    return {name: value for name, value in plan.items() if value > 1e-6}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--base", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--cache", type=Path, default=Path("Saved/MakeHumanTargets"))
    args = parser.parse_args()
    args.cache.mkdir(parents=True, exist_ok=True)
    lines = args.base.read_text(encoding="utf-8").splitlines()
    vertex_lines = [i for i, line in enumerate(lines) if line.startswith("v ")]
    positions = [list(map(float, lines[i].split()[1:4])) for i in vertex_lines]
    for relative, share in blend_plan().items():
        for index, dx, dy, dz in read_target(fetch(relative, args.cache)):
            position = positions[index]
            position[0] += dx * share
            position[1] += dy * share
            position[2] += dz * share
    for i, position in zip(vertex_lines, positions):
        lines[i] = "v {:.6f} {:.6f} {:.6f}".format(*position)
    args.out.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"Wrote {args.out} using {len(blend_plan())} CC0 MakeHuman targets from commit {COMMIT[:10]}.")


if __name__ == "__main__":
    main()
