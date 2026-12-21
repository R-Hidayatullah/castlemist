"""Download the public GW2 endpoints used by CastleMist and import them into gw2index."""

import argparse
import json
import subprocess
import time
from pathlib import Path
from urllib.error import HTTPError, URLError
from urllib.parse import urlencode
from urllib.request import Request, urlopen

ROOT = Path(__file__).resolve().parents[1]
ENDPOINTS = (
    "skins", "items", "outfits", "mounts/skins", "skills", "achievements", "maps",
    "colors", "specializations", "traits", "professions", "achievements/categories",
    "currencies", "finishers", "gliders", "guild/upgrades", "homestead/decorations",
    "mailcarriers", "masteries", "minis", "novelties", "pets", "pvp/amulets",
    "pvp/heroes", "pvp/ranks", "skiffs", "wvw/abilities", "wvw/objectives", "wvw/upgrades",
)


def fetch(endpoint, lang, ids=None):
    query = {"v": "latest", "lang": lang}
    if ids is not None:
        query["ids"] = ",".join(map(str, ids))
    url = f"https://api.guildwars2.com/v2/{endpoint}?{urlencode(query)}"
    for attempt in range(6):
        time.sleep(0.22)
        try:
            with urlopen(Request(url, headers={"User-Agent": "castlemist/1.0"}), timeout=45) as response:
                result = json.load(response)
                if not isinstance(result, list):
                    raise ValueError(f"Unexpected response for {endpoint}")
                return result
        except (URLError, TimeoutError) as exc:
            delay = 2 ** attempt
            if isinstance(exc, HTTPError):
                if exc.code < 500 and exc.code != 429:
                    raise
                delay = max(delay, int(exc.headers.get("Retry-After", "0")))
            if attempt == 5:
                raise
            time.sleep(delay)


def download(folder, lang):
    for endpoint in ENDPOINTS:
        ids = fetch(endpoint, lang)
        print(f"{endpoint} ({len(ids)} IDs)", flush=True)
        rows = []
        for offset in range(0, len(ids), 200):
            rows.extend(fetch(endpoint, lang, ids[offset:offset + 200]))
        if not rows or not all(isinstance(row, dict) and "id" in row for row in rows):
            raise ValueError(f"No usable objects for {endpoint}")
        path = folder / ("skins/all_skins.json" if endpoint == "skins"
                         else f"data/{endpoint.replace('/', '__')}.json")
        path.parent.mkdir(parents=True, exist_ok=True)
        temp = path.with_suffix(".json.tmp")
        temp.write_text(json.dumps(rows, ensure_ascii=False), encoding="utf-8")
        temp.replace(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dump", type=Path, default=ROOT / "dumps/gw2_data")
    parser.add_argument("--index", type=Path, default=ROOT / "dumps/index/gw2_index.db")
    parser.add_argument("--indexer", type=Path, default=ROOT / "build/release/bin/gw2index.exe")
    parser.add_argument("--lang", default="en", choices=["en", "de", "fr", "es", "zh"])
    parser.add_argument("--refresh", action="store_true", help="download the supported public endpoints first")
    args = parser.parse_args()
    if not args.indexer.is_file() or not args.index.is_file():
        parser.error("Build gw2index and create the archive index first")
    if args.refresh:
        download(args.dump, args.lang)
    return subprocess.call([args.indexer, "--out", args.index, "--api-dir", args.dump])


if __name__ == "__main__":
    raise SystemExit(main())
