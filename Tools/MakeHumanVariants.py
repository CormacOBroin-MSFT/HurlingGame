"""Shape the pinned CC0 MakeHuman base mesh into the Ashfield crowd's body types (man, woman, older, teenager, child...).

MakeHuman's licence (LICENSE.md, section C) releases the base mesh, targets and modifiers under CC0 1.0. Only the public
target data is used; none of MakeHuman's AGPL program code is copied. A target is a sparse list of
``vertex_index dx dy dz`` offsets from the base mesh. MakeHuman blends its macro targets with weights that are products of
its gender, age, ethnicity, muscle and weight sliders, and this module reproduces that arithmetic for the macro
(``macrodetails``) and universal muscle/weight targets:

* ``{ethnicity}-{gender}-{age}.target`` weighted by ethnicity x gender x age,
* ``universal-{gender}-{age}-{muscle}-{weight}.target`` weighted by gender x age x muscle x weight,

where age blends baby (1 year), child (10), young (25) and old (90) targets, and muscle/weight blend their minimum,
average and maximum targets. Every downloaded target is verified against the git blob SHA-1 and size that the GitHub
contents API reported for the pinned commit (``BuildCrowdMakeHumanPins.json``, regenerated with ``--refresh-pins``).

    python Tools/MakeHumanVariants.py --base base.obj --out-dir <directory> [--types adult_man,child] [--cache <dir>]

Each output OBJ keeps every group, face and UV of base.obj, so the joint helper groups move with the body and the rig
builder fits the skeleton to every body type automatically. ``HEIGHT_CM`` gives the stature each type is scaled to.
"""

import argparse
import hashlib
import json
import urllib.request
from pathlib import Path

COMMIT = "a8bc2d54ff0ac92e78ff71431b1023eda42bf482"
RAW = f"https://raw.githubusercontent.com/makehumancommunity/makehuman/{COMMIT}/makehuman/data/targets/"
API = f"https://api.github.com/repos/makehumancommunity/makehuman/contents/makehuman/data/targets/%s?ref={COMMIT}"
PINS_FILE = Path(__file__).with_name("BuildCrowdMakeHumanPins.json")
BASE_SHA256 = "8e761e6624b8f54536409135d1636da63b32486a90d4897f84e121d144f6fb4c"

MIN_AGE, MID_AGE, MAX_AGE = 1.0, 25.0, 90.0

# gender: 0 female .. 1 male. ethnicity: (caucasian, african, asian). muscle/weight: 0..1 with 0.5 average.
# height_cm is the stature the body is uniformly scaled to by the rig builder; the macro targets supply the shape.
RECIPES = {
    "adult_man": dict(gender=1.0, age=31, muscle=0.56, weight=0.50, ethnicity=(1, 0, 0), height_cm=180.0),
    "adult_man_heavy": dict(gender=1.0, age=44, muscle=0.46, weight=0.80, ethnicity=(1, 0, 0), height_cm=177.0),
    "adult_woman": dict(gender=0.0, age=29, muscle=0.44, weight=0.46, ethnicity=(1, 0, 0), height_cm=167.0),
    "adult_woman_b": dict(gender=0.0, age=38, muscle=0.40, weight=0.62, ethnicity=(0.6, 0, 0.4), height_cm=163.0),
    "older_man": dict(gender=1.0, age=67, muscle=0.40, weight=0.64, ethnicity=(1, 0, 0), height_cm=172.0),
    "older_woman": dict(gender=0.0, age=66, muscle=0.38, weight=0.58, ethnicity=(1, 0, 0), height_cm=159.0),
    "teen": dict(gender=0.88, age=15, muscle=0.40, weight=0.42, ethnicity=(1, 0, 0), height_cm=170.0),
    "child": dict(gender=0.30, age=9, muscle=0.45, weight=0.50, ethnicity=(1, 0, 0), height_cm=134.0),
    "adult_man_b": dict(gender=1.0, age=27, muscle=0.62, weight=0.46, ethnicity=(0.15, 0.85, 0), height_cm=184.0),
}


def macro_weights(slider):
    """MakeHuman's three-way slider: (minimum, average, maximum) weights summing to one."""
    low = max(0.0, 1.0 - 2.0 * slider)
    high = max(0.0, 2.0 * slider - 1.0)
    return {"min": low, "average": 1.0 - low - high, "max": high}


def age_weights(years):
    """Baby/child/young/old weights for an age in years, following MakeHuman's age slider (1 -> 0, 25 -> 0.5, 90 -> 1)."""
    if years < MID_AGE:
        slider = (years - MIN_AGE) / ((MID_AGE - MIN_AGE) * 2)
    else:
        slider = (years - MID_AGE) / ((MAX_AGE - MID_AGE) * 2) + 0.5
    if slider < 0.5:
        baby = max(0.0, 1.0 - slider * 5.333)
        young = max(0.0, (slider - 0.1875) * 3.2)
        return {"baby": baby, "child": max(0.0, 1.0 - baby - young), "young": young, "old": 0.0}
    old = max(0.0, slider * 2 - 1.0)
    return {"baby": 0.0, "child": 0.0, "young": 1.0 - old, "old": old}


def blend_plan(recipe):
    male = recipe["gender"]
    genders = {"male": male, "female": 1.0 - male}
    ages = age_weights(recipe["age"])
    ethnic = dict(zip(("caucasian", "african", "asian"), recipe["ethnicity"]))
    total = sum(ethnic.values())
    muscle, weight = macro_weights(recipe["muscle"]), macro_weights(recipe["weight"])
    plan = {}
    for gender, gender_share in genders.items():
        for age, age_share in ages.items():
            if gender_share * age_share < 1e-6:
                continue
            for name, share in ethnic.items():
                plan[f"macrodetails/{name}-{gender}-{age}.target"] = gender_share * age_share * share / total
            for muscle_key, muscle_name in (("min", "minmuscle"), ("average", "averagemuscle"), ("max", "maxmuscle")):
                for weight_key, weight_name in (("min", "minweight"), ("average", "averageweight"), ("max", "maxweight")):
                    share = gender_share * age_share * muscle[muscle_key] * weight[weight_key]
                    plan[f"macrodetails/universal-{gender}-{age}-{muscle_name}-{weight_name}.target"] = share
    return {name: value for name, value in plan.items() if value > 1e-6}


def load_pins():
    return json.loads(PINS_FILE.read_text(encoding="utf-8"))


def refresh_pins():
    """Regenerate the pin table from the GitHub contents API for the pinned commit (needs network, no token)."""
    pins = {}
    for directory in ("macrodetails",):
        request = urllib.request.Request(API % directory, headers={"User-Agent": "ashfield-hurling-crowd"})
        with urllib.request.urlopen(request, timeout=60) as response:
            for entry in json.loads(response.read()):
                if entry["type"] == "file" and entry["name"].endswith(".target"):
                    pins[f"{directory}/{entry['name']}"] = [entry["sha"], entry["size"]]
    PINS_FILE.write_text(json.dumps(pins, indent=0, sort_keys=True), encoding="utf-8")
    print(f"Wrote {len(pins)} pins to {PINS_FILE.name} for commit {COMMIT[:10]}")


def fetch(relative, cache, pins):
    expected_sha, size = pins[relative]
    path = cache / Path(relative).name
    if not path.exists():
        request = urllib.request.Request(RAW + relative, headers={"User-Agent": "ashfield-hurling-crowd"})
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


def read_base(path):
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != BASE_SHA256:
        raise RuntimeError(f"{path} is not the pinned MakeHuman base.obj (SHA-256 {BASE_SHA256})")
    lines = data.decode("utf-8").splitlines()
    vertex_lines = [i for i, line in enumerate(lines) if line.startswith("v ")]
    return lines, vertex_lines, [list(map(float, lines[i].split()[1:4])) for i in vertex_lines]


def blend_positions(base_positions, recipe, cache, pins, targets=None):
    positions = [list(p) for p in base_positions]
    for relative, share in blend_plan(recipe).items():
        offsets = targets.get(relative) if targets is not None else None
        if offsets is None:
            offsets = read_target(fetch(relative, cache, pins))
            if targets is not None:
                targets[relative] = offsets
        for index, dx, dy, dz in offsets:
            position = positions[index]
            position[0] += dx * share
            position[1] += dy * share
            position[2] += dz * share
    return positions


def write_variant(lines, vertex_lines, positions, out):
    lines = list(lines)
    for i, position in zip(vertex_lines, positions):
        lines[i] = "v {:.6f} {:.6f} {:.6f}".format(*position)
    out.write_text("\n".join(lines) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--base", type=Path)
    parser.add_argument("--out-dir", type=Path)
    parser.add_argument("--cache", type=Path, default=Path("Saved/MakeHumanTargets"))
    parser.add_argument("--types", default="", help="comma separated recipe names (default: all)")
    parser.add_argument("--refresh-pins", action="store_true")
    args = parser.parse_args()
    if args.refresh_pins:
        refresh_pins()
        return
    if not args.base or not args.out_dir:
        parser.error("--base and --out-dir are required")
    pins = load_pins()
    args.cache.mkdir(parents=True, exist_ok=True)
    args.out_dir.mkdir(parents=True, exist_ok=True)
    lines, vertex_lines, base_positions = read_base(args.base)
    names = [n for n in args.types.split(",") if n] or list(RECIPES)
    targets = {}
    for name in names:
        positions = blend_positions(base_positions, RECIPES[name], args.cache, pins, targets)
        write_variant(lines, vertex_lines, positions, args.out_dir / f"{name}.obj")
        print(f"{name}: {len(blend_plan(RECIPES[name]))} CC0 MakeHuman targets from commit {COMMIT[:10]}")


if __name__ == "__main__":
    main()
