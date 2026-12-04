"""Fetch and verify the CC0 source material used by the Ashfield stadium (ambientCG PBR sets, Poly Haven skies).

    python Tools\\BuildStadiumSources.py [--only ID,ID] [--write-docs]

Raw downloads stay in Saved\\Stadium\\downloads (never committed). Only the maps listed in MAPS are extracted from each
ambientCG archive, into Saved\\Stadium\\downloads\\maps\\<AssetId>\\. Every fetch records URL, byte size and SHA-256 in
Saved\\Stadium\\downloads\\sources.json; ``--write-docs`` refreshes the table in Docs\\Sources\\Stadium.md from it.
Downloads are sequential with a pause between files, to stay polite to the hosts.
"""

import argparse
import hashlib
import json
import sys
import time
import urllib.request
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
DOWNLOADS = REPO / "Saved" / "Stadium" / "downloads"
MAPS_DIR = DOWNLOADS / "maps"
LEDGER = DOWNLOADS / "sources.json"
DOC = REPO / "Docs" / "Sources" / "Stadium.md"
USER_AGENT = "AshfieldStadiumBuild/1.0 (CC0 asset fetch; contact: repository owner)"

# asset id -> (archive attribute, role in the stadium). ambientCG licence: CC0 1.0 (https://docs.ambientcg.com/license/)
AMBIENTCG = {
    "Concrete034": ("4K-JPG", "smooth cast concrete: walls, risers, fascias"),
    "Concrete037": ("4K-JPG", "fine-aggregate concrete: terrace treads, floors, aprons"),
    "Asphalt031": ("4K-JPG", "tarmac walkway and car park"),
    "CorrugatedSteel005": ("4K-JPG", "profiled roof sheeting with fixings"),
    "Metal038": ("4K-JPG", "dark scratched hot-dip galvanised steel"),
    "Metal052A": ("4K-JPG", "light zinc / painted steel base"),
    "Metal049A": ("4K-JPG", "white painted aluminium, fascia and signs"),
    "Plastic011": ("2K-JPG", "moulded seat plastic micro-surface"),
    "PaintedPlaster017": ("2K-JPG", "rendered / painted blockwork"),
    "Bricks097": ("2K-JPG", "brick for boundary walls and houses"),
    "Wood049": ("2K-JPG", "painted timber benches and posts"),
}
MAPS = ("Color", "NormalGL", "Roughness", "AmbientOcclusion", "Metalness", "Displacement")

# Poly Haven licence: CC0 (https://polyhaven.com/license)
POLYHAVEN_HDRIS = {
    "kloofendal_48d_partly_cloudy_puresky": ("2k", "hdr", "daylight sky for hero renders"),
    "overcast_soil_puresky": ("2k", "hdr", "flat overcast sky for the Irish look"),
}


def request(url):
    return urllib.request.Request(url, headers={"User-Agent": USER_AGENT})


def download(url, target):
    """Stream *url* into *target* (resumable only by deleting a partial file) and return (bytes, sha256)."""
    target.parent.mkdir(parents=True, exist_ok=True)
    digest = hashlib.sha256()
    partial = target.with_suffix(target.suffix + ".part")
    with urllib.request.urlopen(request(url), timeout=120) as response, open(partial, "wb") as handle:
        while True:
            chunk = response.read(1 << 20)
            if not chunk:
                break
            handle.write(chunk)
            digest.update(chunk)
    partial.replace(target)
    return target.stat().st_size, digest.hexdigest()


def sha256_of(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def load_ledger():
    return json.loads(LEDGER.read_text(encoding="utf-8")) if LEDGER.exists() else {}


def save_ledger(ledger):
    LEDGER.write_text(json.dumps(ledger, indent=1, sort_keys=True), encoding="utf-8")


def fetch_ambientcg(asset, attribute, role, ledger):
    archive = DOWNLOADS / f"{asset}_{attribute}.zip"
    url = f"https://ambientcg.com/get?file={asset}_{attribute}.zip"
    if not archive.exists():
        print(f"downloading {url}")
        size, digest = download(url, archive)
        time.sleep(1.5)
    else:
        size, digest = archive.stat().st_size, ledger.get(asset, {}).get("sha256") or sha256_of(archive)
    out = MAPS_DIR / asset
    out.mkdir(parents=True, exist_ok=True)
    extracted = []
    with zipfile.ZipFile(archive) as bundle:
        for name in bundle.namelist():
            stem = Path(name).stem
            kind = stem.split("_", 2)[-1] if "_" in stem else stem
            if Path(name).suffix.lower() in (".jpg", ".png") and kind in MAPS:
                target = out / Path(name).name
                if not target.exists():
                    target.write_bytes(bundle.read(name))
                extracted.append(target.name)
    if "Color" not in " ".join(extracted):
        raise RuntimeError(f"{asset}: archive has no colour map ({archive})")
    ledger[asset] = {
        "source": "ambientCG", "url": url, "page": f"https://ambientcg.com/a/{asset}", "attribute": attribute,
        "bytes": size, "sha256": digest, "licence": "CC0 1.0", "role": role, "maps": sorted(extracted),
    }
    print(f"{asset}: {size / 1e6:.1f} MB sha256 {digest[:16]}... maps {sorted(extracted)}")


def fetch_polyhaven_hdri(asset, resolution, extension, role, ledger):
    listing = json.loads(urllib.request.urlopen(request(f"https://api.polyhaven.com/files/{asset}"), timeout=60).read())
    entry = listing["hdri"][resolution][extension]
    target = DOWNLOADS / "hdri" / Path(entry["url"]).name
    if not target.exists():
        print(f"downloading {entry['url']}")
        size, digest = download(entry["url"], target)
        time.sleep(1.5)
    else:
        size, digest = target.stat().st_size, sha256_of(target)
    md5 = hashlib.md5(target.read_bytes()).hexdigest()
    if md5 != entry["md5"]:
        raise RuntimeError(f"{asset}: MD5 {md5} does not match Poly Haven's {entry['md5']}")
    ledger[asset] = {
        "source": "Poly Haven", "url": entry["url"], "page": f"https://polyhaven.com/a/{asset}",
        "attribute": f"{resolution} {extension}", "bytes": size, "sha256": digest, "md5_verified": md5,
        "licence": "CC0 1.0", "role": role, "maps": [target.name],
    }
    print(f"{asset}: {size / 1e6:.1f} MB sha256 {digest[:16]}... md5 ok")


def write_docs(ledger):
    lines = ["| Asset | Source | Archive | Bytes | SHA-256 | Licence | Used for |", "|---|---|---|---:|---|---|---|"]
    for asset, item in sorted(ledger.items()):
        lines.append(f"| [{asset}]({item['page']}) | {item['source']} | `{item['attribute']}` | {item['bytes']:,} | "
                     f"`{item['sha256']}` | {item['licence']} | {item['role']} |")
    table = "\n".join(lines)
    begin, end = "<!-- BEGIN LEDGER -->", "<!-- END LEDGER -->"
    text = DOC.read_text(encoding="utf-8") if DOC.exists() else f"# Stadium sources\n\n{begin}\n{end}\n"
    head, rest = text.split(begin, 1)
    tail = rest.split(end, 1)[1]
    DOC.write_text(f"{head}{begin}\n{table}\n{end}{tail}", encoding="utf-8")
    print(f"updated {DOC}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--only", default="")
    parser.add_argument("--write-docs", action="store_true")
    args = parser.parse_args()
    only = {name for name in args.only.split(",") if name}
    ledger = load_ledger()
    for asset, (attribute, role) in AMBIENTCG.items():
        if not only or asset in only:
            fetch_ambientcg(asset, attribute, role, ledger)
            save_ledger(ledger)
    for asset, (resolution, extension, role) in POLYHAVEN_HDRIS.items():
        if not only or asset in only:
            fetch_polyhaven_hdri(asset, resolution, extension, role, ledger)
            save_ledger(ledger)
    if args.write_docs:
        write_docs(ledger)


if __name__ == "__main__":
    sys.exit(main())
