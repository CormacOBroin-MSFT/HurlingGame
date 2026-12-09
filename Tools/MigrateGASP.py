"""Phase 1.2 automated GASP (Game Animation Sample Project) locomotion migration helper.

Inspects a locally installed Epic Games GASP project directory (e.g. ``C:\\UE\\GASP_5_8`` or
``ASHFIELD_GASP_DIR``), selects ONLY locomotion-relevant assets:
  * Locomotion AnimSequences (walk/jog/run/sprint loops, starts, stops, pivots, turn-in-place, idles, strafes)
  * Pose Search Schemas & Databases
  * Chooser tables & proxy tables
  * Character Blueprint, Character Anim Blueprint, Skeleton / Skeletal Mesh / IK & Control Rigs
  * Motion Trajectory & locomotion movement assets

Explicitly EXCLUDES traversal, parkour, vaulting, climbing, mantle, and slides (plus demo maps / level prototyping).

Supports:
  * ``--dry-run`` (pure Python or UE Python): lists every asset to migrate and every excluded asset without writing.
  * Live migration into ``Content/ThirdParty/GASP/``: copies/migrates selected assets, triggers Unreal AssetRegistry
    rescan + redirector fixup + save when running inside Unreal Editor Python, and automatically generates
    ``Content/ThirdParty/GASP/README.md`` with GASP version, download/migration date, migrated asset counts, and
    the Epic Fab Standard License note.

Examples:
    # Dry-run from standard Python:
    python Tools\\MigrateGASP.py --gasp-dir C:\\UE\\GASP_5_8 --dry-run

    # Live migration inside Unreal Editor Python (recommended for full redirector fixup):
    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
        -Script Tools\\MigrateGASP.py `
        -Project Saved\\Fleet\\Stage\\HurlingGame.uproject `
        -Env "ASHFIELD_GASP_DIR=C:\\UE\\GASP_5_8"
"""

from __future__ import annotations

import argparse
import datetime as dt
import json
import os
import re
import shutil
import sys
from collections import Counter
from pathlib import Path

try:
    import unreal  # type: ignore
except ImportError:
    unreal = None

REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_GASP_SUBPATH = Path("Content") / "ThirdParty" / "GASP"
UE_DEST_MOUNT = "/Game/ThirdParty/GASP"

# Companion package sidecar extensions that travel with a .uasset file.
SIDECAR_EXTENSIONS = (".uexp", ".ubulk", ".uptnl", ".m.ubulk")

# Explicit exclusion tokens checked against lowercased path segments and asset stem tokens.
# Always takes precedence over inclusion rules.
EXCLUDED_KEYWORDS: dict[str, tuple[str, ...]] = {
    "traversal": (
        "traversal",
        "traverse",
        "traversing",
        "traversable",
        "obstacle",
    ),
    "parkour": (
        "parkour",
        "freerun",
        "wallrun",
        "wall_run",
        "balancebeam",
        "balance_beam",
        "zipline",
    ),
    "vaulting": (
        "vault",
        "vaulting",
        "hurdle",
        "hurdling",
    ),
    "climbing": (
        "climb",
        "climbing",
        "ledge",
        "ladder",
        "hang",
        "shimmy",
    ),
    "mantle": (
        "mantle",
        "mantling",
    ),
    "slide": (
        "slide",
        "sliding",
        "crouchslide",
        "crouch_slide",
    ),
    "maps_and_demo": (
        "levelprototyping",
        "demo_map",
        "sandboxmap",
        "sandbox_map",
        "cinematic",
        "sequencer",
        "replay_demo",
    ),
}

EXCLUDED_FOLDER_NAMES = frozenset({
    "maps",
    "levels",
    "levelprototyping",
    "traversal",
    "parkour",
    "vault",
    "vaulting",
    "climb",
    "climbing",
    "mantle",
    "slides",
    "sliding",
    "cinematics",
    "sequencer",
    "developers",
    "collections",
})

# Inclusion token sets by Phase 1.2 asset category.
POSE_SEARCH_PREFIXES = ("pss_", "psd_", "psn_", "psc_")
POSE_SEARCH_TOKENS = (
    "posesearch",
    "pose_search",
    "normalizationset",
    "normalization_set",
    "motionmatching",
    "motion_matching",
)

CHOOSER_PREFIXES = ("cht_", "chp_", "ch_")
CHOOSER_TOKENS = (
    "chooser",
    "proxytable",
    "proxy_table",
    "animationset",
    "animation_set",
)

ANIM_BP_PREFIXES = ("abp_", "ali_", "bp_sandboxcharacter", "sk_", "skm_", "cr_", "ik_", "rtg_")
ANIM_BP_TOKENS = (
    "sandboxcharacter",
    "animbp",
    "anim_bp",
    "animlayer",
    "anim_layer",
    "controlrig",
    "control_rig",
    "ikrig",
    "ik_rig",
    "retargeter",
    "mannequin",
    "quinn",
    "manny",
    "uefn_mannequin",
)

TRAJECTORY_PREFIXES = ("da_", "pda_", "bpi_", "cv_", "curve_")
TRAJECTORY_TOKENS = (
    "trajectory",
    "motiontrajectory",
    "motion_trajectory",
    "movementmodel",
    "movement_model",
    "gait",
    "locomotiondata",
    "locomotion_data",
    "cmc",
    "mover",
    "character_movement",
    "speedcurve",
    "rotationcurve",
    "e_gait",
    "e_movement",
    "e_stance",
    "e_rotation",
    "s_movement",
    "s_character",
)

LOCOMOTION_ANIM_PREFIXES = ("a_", "as_", "am_", "mm_", "m_neutral_", "m_crouch_", "uefn_")
LOCOMOTION_ANIM_KEYWORDS = (
    "walk",
    "jog",
    "run",
    "sprint",
    "loop",
    "cycle",
    "start",
    "stop",
    "pivot",
    "plant",
    "turninplace",
    "turn_in_place",
    "tip_",
    "_tip",
    "idle",
    "strafe",
    "lean",
    "locomotion",
    "backpedal",
    "bwd",
    "fwd",
    "shuffle",
    "decel",
    "accel",
)

CATEGORY_LABELS = {
    "locomotion_anims": "Locomotion AnimSequences",
    "pose_search": "Pose Search Schemas & Databases",
    "chooser": "Chooser Tables",
    "anim_blueprint": "Character & Anim Blueprints / Rigs",
    "trajectory": "Trajectory & Movement Support Assets",
}


def log(msg: str) -> None:
    if unreal is not None:
        unreal.log(f"[MigrateGASP] {msg}")
    else:
        print(f"[MigrateGASP] {msg}")


def log_warn(msg: str) -> None:
    if unreal is not None:
        unreal.log_warning(f"[MigrateGASP] {msg}")
    else:
        print(f"[MigrateGASP] WARNING: {msg}", file=sys.stderr)


def tokenize(text: str) -> list[str]:
    return [tok for tok in re.split(r"[^a-z0-9]+", text.lower()) if tok]


def resolve_gasp_content_root(gasp_dir: Path) -> tuple[Path, Path | None]:
    """Locate the Content directory and optional .uproject file inside ``gasp_dir``."""
    gasp_dir = gasp_dir.expanduser().resolve()
    if not gasp_dir.exists():
        raise FileNotFoundError(
            f"GASP directory does not exist: {gasp_dir}\n"
            "Install UE 5.8 + Epic's Game Animation Sample Project (Fab) and pass --gasp-dir <path> "
            "or set ASHFIELD_GASP_DIR."
        )

    candidates = [
        gasp_dir / "Content",
        gasp_dir / "HurlingGame" / "Content",
    ]
    uproject: Path | None = None

    # Check top-level and 1-level nested .uproject files (e.g. GASP_5_8/GameAnimationSample/GameAnimationSample.uproject).
    for proj in sorted(gasp_dir.glob("*.uproject")):
        uproject = proj
        candidates.insert(0, proj.parent / "Content")
        break
    if uproject is None:
        for proj in sorted(gasp_dir.glob("*/*.uproject")):
            uproject = proj
            candidates.insert(0, proj.parent / "Content")
            break

    for cand in candidates:
        if cand.is_dir():
            return cand, uproject

    # Fallback: caller passed the Content directory itself directly.
    if any(gasp_dir.rglob("*.uasset")):
        return gasp_dir, uproject

    raise FileNotFoundError(
        f"Could not locate a Content/ directory containing .uasset files under {gasp_dir}. "
        f"Checked: {[str(c) for c in candidates]}"
    )


def detect_gasp_version(gasp_dir: Path, uproject: Path | None, explicit_version: str | None) -> str:
    if explicit_version:
        return explicit_version.strip()

    engine_assoc = None
    proj_name = None
    if uproject and uproject.is_file():
        try:
            data = json.loads(uproject.read_text(encoding="utf-8"))
            engine_assoc = str(data.get("EngineAssociation", "")).strip() or None
            proj_name = uproject.stem
        except Exception:  # noqa: BLE001
            pass

    folder_match = re.search(r"5[._]\d+", gasp_dir.name)
    inferred_ver = engine_assoc or (folder_match.group(0).replace("_", ".") if folder_match else "5.8")
    label = proj_name or "Game Animation Sample Project"
    return f"{label} (UE {inferred_ver})"


def check_exclusion(rel_path: Path) -> str | None:
    """Return the exclusion reason if ``rel_path`` matches any excluded traversal/parkour/demo rule, else None."""
    parts_lower = [p.lower() for p in rel_path.parts[:-1]]
    stem_lower = rel_path.stem.lower()
    full_lower = rel_path.as_posix().lower()
    all_tokens = set(tokenize(full_lower))

    for folder in parts_lower:
        if folder in EXCLUDED_FOLDER_NAMES:
            if folder in ("maps", "levels", "levelprototyping", "cinematics", "sequencer", "developers", "collections"):
                return f"excluded_folder:{folder}"
            return f"excluded_feature:{folder}"

    for reason, keywords in EXCLUDED_KEYWORDS.items():
        for kw in keywords:
            if "_" in kw:
                if kw in full_lower:
                    return f"excluded_{reason}:{kw}"
            else:
                if kw in all_tokens or kw in stem_lower:
                    # Keep BP_SandboxCharacter / ABP_SandboxCharacter when filtering sandbox_map.
                    if kw == "sandboxmap" or kw == "sandbox_map":
                        continue
                    return f"excluded_{reason}:{kw}"

    return None


def classify_asset(rel_path: Path) -> tuple[str | None, str | None]:
    """Classify one ``.uasset`` path into (included_category, exclusion_reason)."""
    excl = check_exclusion(rel_path)
    if excl is not None:
        return None, excl

    stem_lower = rel_path.stem.lower()
    posix_lower = rel_path.as_posix().lower()
    tokens = set(tokenize(posix_lower))
    stem_tokens = set(tokenize(stem_lower))

    # 1. Chooser Tables & Proxy Tables (checked before pose_search because CHT_PoseSearchDatabases is a Chooser)
    if stem_lower.startswith(CHOOSER_PREFIXES) or any(t in posix_lower for t in CHOOSER_TOKENS):
        return "chooser", None

    # 2. Pose Search Schemas & Databases
    if stem_lower.startswith(POSE_SEARCH_PREFIXES) or any(t in posix_lower for t in POSE_SEARCH_TOKENS):
        return "pose_search", None

    # 3. Character Blueprint, Anim Blueprint, Skeletons, Rigs
    if stem_lower.startswith(ANIM_BP_PREFIXES) or any(t in stem_lower for t in ANIM_BP_TOKENS):
        # Differentiate SK_ animations vs actual character/rig/anim-bp assets if clearly locomotion anim.
        if stem_lower.startswith(("abp_", "ali_", "bp_", "sk_", "skm_", "cr_", "ik_", "rtg_")):
            return "anim_blueprint", None
        if any(t in stem_tokens for t in ("character", "animbp", "controlrig", "ikrig", "retargeter")):
            return "anim_blueprint", None

    # 4. Trajectory & Movement Support Assets
    if stem_lower.startswith(TRAJECTORY_PREFIXES) or any(t in posix_lower for t in TRAJECTORY_TOKENS):
        return "trajectory", None

    # 5. Locomotion AnimSequences
    in_anim_folder = any(seg in ("animations", "animation", "anims", "anim", "locomotion", "motionmatching") for seg in tokens)
    has_loco_kw = any(kw in stem_lower for kw in LOCOMOTION_ANIM_KEYWORDS)
    has_anim_prefix = stem_lower.startswith(LOCOMOTION_ANIM_PREFIXES)
    if has_loco_kw and (in_anim_folder or has_anim_prefix):
        return "locomotion_anims", None
    if in_anim_folder and has_anim_prefix and not stem_lower.startswith(("m_", "mi_", "t_", "sm_")):
        # Exclude materials/textures/static meshes while keeping locomotion animation packs.
        if has_loco_kw or "locomotion" in posix_lower or "motionmatching" in posix_lower:
            return "locomotion_anims", None

    return None, "unmatched_non_locomotion"


def scan_gasp_content(content_root: Path) -> dict:
    """Walk ``content_root`` and partition all ``.uasset`` files into included categories and excluded lists."""
    included: dict[str, list[dict]] = {cat: [] for cat in CATEGORY_LABELS}
    excluded: list[dict] = []
    excluded_counts: Counter[str] = Counter()

    uassets = sorted(content_root.rglob("*.uasset"))
    for asset_path in uassets:
        rel_path = asset_path.relative_to(content_root)
        category, reason = classify_asset(rel_path)

        size_bytes = asset_path.stat().st_size
        sidecars: list[str] = []
        for ext in SIDECAR_EXTENSIONS:
            sc = asset_path.with_suffix(ext)
            if sc.is_file():
                sidecars.append(sc.name)
                size_bytes += sc.stat().st_size

        entry = {
            "rel_path": rel_path.as_posix(),
            "src_path": str(asset_path),
            "name": asset_path.stem,
            "size_bytes": size_bytes,
            "sidecars": sidecars,
        }
        if category is not None:
            entry["category"] = category
            included[category].append(entry)
        else:
            entry["reason"] = reason or "excluded"
            excluded.append(entry)
            excluded_counts[entry["reason"]] += 1

    total_included = sum(len(v) for v in included.values())
    total_bytes = sum(item["size_bytes"] for items in included.values() for item in items)

    return {
        "content_root": str(content_root),
        "total_scanned_uassets": len(uassets),
        "total_included": total_included,
        "total_included_mb": round(total_bytes / (1024.0 * 1024.0), 2),
        "total_excluded": len(excluded),
        "category_counts": {cat: len(items) for cat, items in included.items()},
        "excluded_reason_counts": dict(excluded_counts.most_common()),
        "included": included,
        "excluded": excluded,
    }


def _copy_asset_with_sidecars(src_uasset: Path, dst_uasset: Path, force: bool) -> bool:
    dst_uasset.parent.mkdir(parents=True, exist_ok=True)
    if dst_uasset.exists() and not force:
        return False
    shutil.copy2(src_uasset, dst_uasset)
    for ext in SIDECAR_EXTENSIONS:
        src_sc = src_uasset.with_suffix(ext)
        if src_sc.is_file():
            shutil.copy2(src_sc, dst_uasset.with_suffix(ext))
    return True


def _unreal_post_migrate_fixup(ue_dest_mount: str) -> dict:
    """Rescan AssetRegistry, fix up redirectors, and save migrated assets inside Unreal Editor Python."""
    if unreal is None:
        return {"ran_in_unreal": False, "redirectors_fixed": 0, "saved": False}

    info: dict = {"ran_in_unreal": True, "redirectors_fixed": 0, "saved": False}
    try:
        registry = unreal.AssetRegistryHelpers.get_asset_registry()
        registry.scan_paths_synchronous([ue_dest_mount], True)
    except Exception as exc:  # noqa: BLE001
        log_warn(f"AssetRegistry scan note: {exc}")

    # Fix up any ObjectRedirectors under /Game/ThirdParty/GASP/.
    try:
        asset_paths = unreal.EditorAssetLibrary.list_assets(ue_dest_mount, recursive=True, include_folder=False)
        redirectors = []
        for asset_path in asset_paths:
            asset_data = unreal.EditorAssetLibrary.find_asset_data(asset_path)
            if asset_data and str(asset_data.asset_class_path.asset_name) == "ObjectRedirector":
                obj = unreal.EditorAssetLibrary.load_asset(asset_path)
                if obj is not None:
                    redirectors.append(obj)
        if redirectors:
            unreal.AssetToolsHelpers.get_asset_tools().fixup_redirectors(redirectors)
            info["redirectors_fixed"] = len(redirectors)
            log(f"Fixed up {len(redirectors)} redirector(s) under {ue_dest_mount}.")
    except Exception as exc:  # noqa: BLE001
        log_warn(f"Redirector fixup note: {exc}")

    try:
        unreal.EditorAssetLibrary.save_directory(ue_dest_mount, only_if_is_dirty=False, recursive=True)
        info["saved"] = True
    except Exception as exc:  # noqa: BLE001
        log_warn(f"Save directory note: {exc}")

    return info


def write_gasp_readme(
    dest_dir: Path,
    gasp_version: str,
    source_dir: Path,
    scan: dict,
    ue_fixup: dict,
    download_date: str | None = None,
) -> Path:
    """Generate ``Content/ThirdParty/GASP/README.md`` documenting version, counts, and Epic Fab license terms."""
    now_utc = dt.datetime.now(dt.timezone.utc)
    date_str = download_date or now_utc.strftime("%Y-%m-%d")
    timestamp_iso = now_utc.strftime("%Y-%m-%dT%H:%M:%SZ")

    rows = []
    for cat_key, label in CATEGORY_LABELS.items():
        rows.append(f"| {label} | {scan['category_counts'].get(cat_key, 0)} |")

    excluded_summary_lines = []
    for reason, count in list(scan["excluded_reason_counts"].items())[:12]:
        excluded_summary_lines.append(f"- `{reason}`: {count}")
    if not excluded_summary_lines:
        excluded_summary_lines.append("- None")

    readme_text = "\n".join([
        "# Game Animation Sample Project (GASP) — Migrated Locomotion Subset",
        "",
        "Generated automatically by `Tools/MigrateGASP.py` (Phase 1.2).",
        "",
        "## Provenance & Metadata",
        "",
        f"- **GASP Version:** {gasp_version}",
        f"- **Download / Migration Date:** {date_str} (`{timestamp_iso}`)",
        f"- **Source Directory:** `{source_dir}`",
        f"- **Destination Mount:** `{UE_DEST_MOUNT}`",
        f"- **Total Migrated Assets:** {scan['total_included']} (`.uasset`, {scan['total_included_mb']:.2f} MB)",
        f"- **Total Excluded Assets:** {scan['total_excluded']} (traversal, parkour, vaulting, climbing, mantle, slides, demo maps)",
        f"- **Unreal Editor Fixup Executed:** {'Yes' if ue_fixup.get('ran_in_unreal') else 'No (standalone copy; run via Invoke-UnrealPython.ps1 or UE Editor Migrate for reference fixup)'}",
        "",
        "## Migrated Asset Counts by Category",
        "",
        "| Category | Count |",
        "|---|---:|",
        *rows,
        f"| **Total Migrated** | **{scan['total_included']}** |",
        "",
        "## Excluded Asset Breakdown (Explicitly Filtered Out)",
        "",
        *excluded_summary_lines,
        "",
        "## License Notice (Epic Fab Standard License)",
        "",
        "These assets originate from Epic Games' **Game Animation Sample Project (GASP)** distributed via Fab",
        "under the **Fab Standard License** / **Unreal Engine End User License Agreement (EULA)**.",
        "",
        "- Licensed exclusively for use within Unreal Engine-based projects.",
        "- Do not redistribute raw third-party GASP source packages outside licensed Unreal Engine derivatives.",
        "- Original copyright and trademarks belong to Epic Games, Inc.",
        "",
        "## Runtime Verification",
        "",
        "Launch `TestPitch` and run the console command below to spawn the migrated GASP reference character",
        "220 cm beside the Ashfield hurler for side-by-side locomotion comparison:",
        "",
        "```text",
        "hurl.Debug.SpawnGASPRef",
        "hurl.Debug.SpawnGASPRef possess",
        "```",
        "",
    ])

    dest_dir.mkdir(parents=True, exist_ok=True)
    readme_path = dest_dir / "README.md"
    readme_path.write_text(readme_text, encoding="utf-8", newline="\n")
    return readme_path


def resolve_default_dest_dir() -> Path:
    if unreal is not None:
        return Path(unreal.Paths.project_content_dir()).resolve() / "ThirdParty" / "GASP"
    return (REPO_ROOT / DEFAULT_GASP_SUBPATH).resolve()


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description=(
            "Phase 1.2 GASP locomotion migration helper: inspects a local GASP UE 5.8 project, "
            "filters locomotion AnimSequences / Pose Search / Chooser / Character AnimBP / Trajectory "
            "(excluding traversal, parkour, vaulting, climbing, mantle, and slides), migrates into "
            "Content/ThirdParty/GASP/, and generates Content/ThirdParty/GASP/README.md."
        )
    )
    parser.add_argument(
        "--gasp-dir",
        type=Path,
        default=Path(os.environ["ASHFIELD_GASP_DIR"]) if os.environ.get("ASHFIELD_GASP_DIR") else None,
        help="Path to the installed GASP project root (e.g. C:\\UE\\GASP_5_8). Falls back to ASHFIELD_GASP_DIR env var.",
    )
    parser.add_argument(
        "--dest-content-dir",
        type=Path,
        default=resolve_default_dest_dir(),
        help="Destination filesystem path for migrated assets (default: Content\\ThirdParty\\GASP).",
    )
    parser.add_argument(
        "--gasp-version",
        type=str,
        default=os.environ.get("ASHFIELD_GASP_VERSION", "") or None,
        help="Override GASP version label recorded in README.md (auto-detected if omitted).",
    )
    parser.add_argument(
        "--download-date",
        type=str,
        default=os.environ.get("ASHFIELD_GASP_DOWNLOAD_DATE", "") or None,
        help="Optional YYYY-MM-DD download date recorded in README.md (defaults to today UTC).",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        default=os.environ.get("ASHFIELD_GASP_DRY_RUN", "").strip() in ("1", "true", "True", "yes"),
        help="Inspect and print what would be migrated/excluded without modifying Content/ThirdParty/GASP/.",
    )
    parser.add_argument(
        "--force",
        action="store_true",
        help="Overwrite existing files in Content/ThirdParty/GASP/ during live migration.",
    )
    parser.add_argument(
        "--report-json",
        type=Path,
        default=None,
        help="Optional path to write a detailed JSON migration plan / report.",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    if args.gasp_dir is None:
        log_warn(
            "No GASP directory specified. Pass --gasp-dir C:\\UE\\GASP_5_8 or set ASHFIELD_GASP_DIR.\n"
            "Example: python Tools\\MigrateGASP.py --gasp-dir C:\\UE\\GASP_5_8 --dry-run"
        )
        return 2

    content_root, uproject = resolve_gasp_content_root(args.gasp_dir)
    gasp_version = detect_gasp_version(args.gasp_dir, uproject, args.gasp_version)
    scan = scan_gasp_content(content_root)

    log(f"Source:  {content_root}")
    log(f"Version: {gasp_version}")
    log(
        f"Scanned {scan['total_scanned_uassets']} .uasset files -> "
        f"{scan['total_included']} to migrate ({scan['total_included_mb']:.2f} MB), "
        f"{scan['total_excluded']} excluded."
    )
    for cat_key, label in CATEGORY_LABELS.items():
        items = scan["included"][cat_key]
        log(f"  [{cat_key:<17}] {len(items):>4}  {label}")

    if scan["excluded_reason_counts"]:
        log("Excluded breakdown:")
        for reason, count in list(scan["excluded_reason_counts"].items())[:10]:
            log(f"  - {reason:<36} {count:>4}")

    if args.dry_run:
        log("DRY RUN: No files copied or modified. Sample assets queued for migration:")
        for cat_key in CATEGORY_LABELS:
            sample = scan["included"][cat_key][:8]
            for item in sample:
                log(f"  + [{cat_key}] {item['rel_path']}")
            remaining = len(scan["included"][cat_key]) - len(sample)
            if remaining > 0:
                log(f"  ... (+{remaining} more in {cat_key})")
        if args.report_json:
            args.report_json.parent.mkdir(parents=True, exist_ok=True)
            args.report_json.write_text(
                json.dumps({"dry_run": True, "gasp_version": gasp_version, **scan}, indent=2),
                encoding="utf-8",
            )
            log(f"Wrote dry-run JSON report: {args.report_json}")
        return 0

    dest_dir: Path = args.dest_content_dir.resolve()
    dest_dir.mkdir(parents=True, exist_ok=True)

    copied = 0
    skipped = 0
    for cat_key, items in scan["included"].items():
        for item in items:
            src_uasset = Path(item["src_path"])
            dst_uasset = dest_dir / Path(item["rel_path"])
            if _copy_asset_with_sidecars(src_uasset, dst_uasset, force=args.force):
                copied += 1
            else:
                skipped += 1

    log(f"Copied {copied} asset(s) into {dest_dir} (skipped {skipped} existing; use --force to overwrite).")

    ue_fixup = _unreal_post_migrate_fixup(UE_DEST_MOUNT)
    if not ue_fixup["ran_in_unreal"]:
        log(
            "Note: Run via Tools\\Invoke-UnrealPython.ps1 (or UE Editor Asset Actions -> Migrate) "
            "to rewrite internal /Game/ package references and run redirector fixup."
        )

    readme_path = write_gasp_readme(
        dest_dir=dest_dir,
        gasp_version=gasp_version,
        source_dir=content_root,
        scan=scan,
        ue_fixup=ue_fixup,
        download_date=args.download_date,
    )
    log(f"Generated {readme_path}")

    if args.report_json:
        args.report_json.parent.mkdir(parents=True, exist_ok=True)
        args.report_json.write_text(
            json.dumps(
                {
                    "dry_run": False,
                    "gasp_version": gasp_version,
                    "dest_dir": str(dest_dir),
                    "readme_path": str(readme_path),
                    "copied": copied,
                    "skipped": skipped,
                    "ue_fixup": ue_fixup,
                    **scan,
                },
                indent=2,
            ),
            encoding="utf-8",
        )
        log(f"Wrote migration JSON report: {args.report_json}")

    return 0


if __name__ == "__main__":
    # When invoked inside UnrealEditor-Cmd without extra CLI args, avoid parsing Unreal's own argv flags.
    cli_argv = [] if (unreal is not None and "--" not in sys.argv) else (
        sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else sys.argv[1:]
    )
    raise SystemExit(main(cli_argv))
