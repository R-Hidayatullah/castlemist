"""Import public GW2 data into gw2index or export an equipped character for the editor."""

import argparse
import getpass
import json
import os
import subprocess
import time
from pathlib import Path
from urllib.error import HTTPError, URLError
from urllib.parse import quote, urlencode
from urllib.request import HTTPRedirectHandler, Request, build_opener, urlopen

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


class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


def private_get(endpoint, key):
    request = Request(f"https://api.guildwars2.com/v2/{endpoint}?v=latest", headers={
        "User-Agent": "castlemist/1.0", "Authorization": f"Bearer {key}"
    })
    # Never forward the bearer token to a redirect target.
    with build_opener(NoRedirect).open(request, timeout=45) as response:
        return json.load(response)


def export_character(name, key, output):
    if not name.strip() or name in (".", ".."):
        raise ValueError("Enter a character name")
    prefix = "characters/" + quote(name, safe="")
    core = private_get(prefix + "/core", key)
    tab = private_get(prefix + "/equipmenttabs/active", key)
    # Exclude unrelated account data such as binding, stats and upgrades.
    if not isinstance(core, dict) or not isinstance(tab, dict) or not isinstance(tab.get("equipment"), list):
        raise ValueError("Missing character or active equipment tab")
    result = {k: core[k] for k in ("name", "race", "gender")}
    result["equipment"] = [{k: row[k] for k in ("id", "slot", "skin", "dyes", "infusions") if k in row}
                           for row in tab["equipment"] if isinstance(row, dict)]
    if not result["equipment"]:
        raise ValueError("No active equipment returned")
    output.parent.mkdir(parents=True, exist_ok=True)
    temp = output.with_suffix(output.suffix + ".tmp")
    temp.write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding="utf-8")
    temp.replace(output)
    print(f"Open {output} in Character Creation > Editor tools > API file...")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dump", type=Path, default=ROOT / "dumps/gw2_data")
    parser.add_argument("--index", type=Path, default=ROOT / "dumps/index/gw2_index.db")
    parser.add_argument("--indexer", type=Path, default=ROOT / "build/release/bin/gw2index.exe")
    parser.add_argument("--lang", default="en", choices=["en", "de", "fr", "es", "zh"])
    parser.add_argument("--refresh", action="store_true", help="download the supported public endpoints first")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--list-characters", action="store_true", help="list character names using a private API key")
    mode.add_argument("--character", metavar="NAME", help="export an equipped character using a private API key")
    parser.add_argument("--output", type=Path, default=ROOT / "dumps/character.json",
                        help="character JSON path, separate from the public dump")
    parser.add_argument("--api-key", metavar="KEY",
                        help="GW2 API key (overrides GW2_API_KEY; may be visible in process arguments)")
    args = parser.parse_args()
    if args.list_characters or args.character is not None:
        if args.refresh:
            parser.error("Run --refresh separately to import public data")
        key = (args.api_key or os.getenv("GW2_API_KEY")
               or getpass.getpass("GW2 API key (hidden): ")).strip()
        if not key or not key.isascii() or not key.isprintable():
            parser.error("Enter a valid GW2 API key")
        try:
            if args.list_characters:
                names = private_get("characters", key)
                if not isinstance(names, list) or not all(isinstance(n, str) for n in names):
                    parser.error("Expected a list of character names")
                print(*names, sep="\n")
            else:
                export_character(args.character, key, args.output)
        except HTTPError as error:
            parser.error(f"GW2 API returned HTTP {error.code}. Check the name and account, characters and inventories permissions.")
        except (OSError, ValueError, KeyError):
            parser.error("Could not download or save the character. Check the connection, API response and output path.")
        return 0
    if not args.indexer.is_file() or not args.index.is_file():
        parser.error("Build gw2index and create the archive index first")
    if args.refresh:
        download(args.dump, args.lang)
    return subprocess.call([args.indexer, "--out", args.index, "--api-dir", args.dump])


if __name__ == "__main__":
    raise SystemExit(main())
