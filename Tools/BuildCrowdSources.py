"""Fetch and verify the CC0 source material used by the crowd kit (Poly Haven overcast sky, ambientCG fabric references).

    python Tools/BuildCrowdSources.py [--only ID,ID] [--write-docs]

Raw downloads stay in Saved/CrowdKit/downloads (never committed). Every fetch records URL, byte size and SHA-256 in
Saved/CrowdKit/downloads/sources.json; ``--write-docs`` refreshes the ledger table in Docs/Sources/Crowd.md from it.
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
DOWNLOADS = REPO / "Saved" / "CrowdKit" / "downloads"
LEDGER = DOWNLOADS / "sources.json"
DOC = REPO / "Docs" / "Sources" / "Crowd.md"
USER_AGENT = "AshfieldCrowdBuild/1.0 (CC0 asset fetch; contact: repository owner)"

# Poly Haven licence: CC0 (https://polyhaven.com/license)
POLYHAVEN_HDRIS = {"overcast_soil_puresky": ("2k", "hdr", "flat overcast Irish daylight for QA renders")}
# ambientCG licence: CC0 1.0 (https://docs.ambientcg.com/license/). Luminance structure reference for fabric detail normals.
AMBIENTCG = {
    "Fabric069": ("1K-JPG", "denim weave reference for the jeans detail"),
    "Fabric084": ("1K-JPG", "microfibre fleece reference"),
    "Fabric031": ("1K-JPG", "coarse wool reference for knitwear and scarves"),
    "Fabric070": ("1K-JPG", "sportswear mesh reference for jerseys"),
}
MAPS = ("Color", "NormalGL", "Roughness", "AmbientOcclusion")


def request(url):
    return urllib.request.Request(url, headers={"User-Agent": USER_AGENT})


def download(url, target):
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
    LEDGER.parent.mkdir(parents=True, exist_ok=True)
    LEDGER.write_text(json.dumps(ledger, indent=1, sort_keys=True), encoding="utf-8")


def fetch_hdri(asset, resolution, extension, role, ledger):
    listing = json.loads(urllib.request.urlopen(request(f"https://api.polyhaven.com/files/{asset}"), timeout=60).read())
    entry = listing["hdri"][resolution][extension]
    target = DOWNLOADS / f"{asset}_{resolution}.{extension}"
    if not target.exists():
        print(f"downloading {entry['url']}")
        download(entry["url"], target)
        time.sleep(1.5)
    md5 = hashlib.md5(target.read_bytes()).hexdigest()
    if md5 != entry["md5"]:
        raise RuntimeError(f"{asset}: MD5 {md5} does not match Poly Haven's {entry['md5']}")
    ledger[asset] = {"source": "Poly Haven", "url": entry["url"], "page": f"https://polyhaven.com/a/{asset}",
                     "attribute": f"{resolution} {extension}", "bytes": target.stat().st_size, "sha256": sha256_of(target),
                     "md5_verified": md5, "licence": "CC0 1.0", "role": role}
    print(f"{asset}: ok sha256 {ledger[asset]['sha256'][:16]}...")


def fetch_ambientcg(asset, attribute, role, ledger):
    archive = DOWNLOADS / f"{asset}_{attribute}.zip"
    url = f"https://ambientcg.com/get?file={asset}_{attribute}.zip"
    if not archive.exists():
        print(f"downloading {url}")
        download(url, archive)
        time.sleep(1.5)
    out = DOWNLOADS / "maps" / asset
    out.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(archive) as bundle:
        for name in bundle.namelist():
            stem = Path(name).stem
            kind = stem.split("_", 2)[-1] if "_" in stem else stem
            if Path(name).suffix.lower() in (".jpg", ".png") and kind in MAPS and not (out / Path(name).name).exists():
                (out / Path(name).name).write_bytes(bundle.read(name))
    ledger[asset] = {"source": "ambientCG", "url": url, "page": f"https://ambientcg.com/a/{asset}", "attribute": attribute,
                     "bytes": archive.stat().st_size, "sha256": sha256_of(archive), "licence": "CC0 1.0", "role": role}
    print(f"{asset}: ok sha256 {ledger[asset]['sha256'][:16]}...")


def write_docs(ledger):
    lines = ["| Asset | Source | Archive | Bytes | SHA-256 | Licence | Used for |", "|---|---|---|---:|---|---|---|"]
    for asset, item in sorted(ledger.items()):
        lines.append(f"| [{asset}]({item['page']}) | {item['source']} | `{item['attribute']}` | {item['bytes']:,} | "
                     f"`{item['sha256']}` | {item['licence']} | {item['role']} |")
    begin, end = "<!-- BEGIN LEDGER -->", "<!-- END LEDGER -->"
    text = DOC.read_text(encoding="utf-8")
    head, rest = text.split(begin, 1)
    tail = rest.split(end, 1)[1]
    DOC.write_text(f"{head}{begin}\n" + "\n".join(lines) + f"\n{end}{tail}", encoding="utf-8")
    print(f"updated {DOC}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--only", default="")
    parser.add_argument("--write-docs", action="store_true")
    args = parser.parse_args()
    only = {n for n in args.only.split(",") if n}
    ledger = load_ledger()
    for asset, (res, ext, role) in POLYHAVEN_HDRIS.items():
        if not only or asset in only:
            fetch_hdri(asset, res, ext, role, ledger)
            save_ledger(ledger)
    for asset, (attribute, role) in AMBIENTCG.items():
        if not only or asset in only:
            fetch_ambientcg(asset, attribute, role, ledger)
            save_ledger(ledger)
    if args.write_docs:
        write_docs(ledger)


if __name__ == "__main__":
    sys.exit(main())
