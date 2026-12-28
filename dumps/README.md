# dumps/

This folder holds data generated from your local installation and optional
API imports. Git tracks the directory layout and this guide. Keep private
character exports and local databases out of commits.

| directory   | contents                                            | produced by |
| ----------- | --------------------------------------------------- | ----------- |
| `index/` | `gw2_index.db` with archive entries and optional imports | `gw2index` or the main browser |
| `index/` | `gw2_names.db` with content names and model hints | `gw2names` |
| `packfile/` | `gw2_packfile.json` with packfile layouts | Release data pack or `gw2dat_cli gen-template` |
| `gw2_data/` | Public API dump | `tools/gw2_api.py --refresh` |
| `binaries/` | Optional `bink2w64.dll` for movie playback | Local installation |
| `shaders/`  | DXBC blobs and disassembly pulled out of AMAT entries and out of `Gw2-64.exe` | `tools/shaders` |
| `strs/`     | decrypted string tables, `textkeys.csv`, `strs_textbase.csv` | `tools/strs` |
| `textures/` | decoded ATEX/ATEP/ATEU/DDS exports                  | castlemist, `tools/gw2dat_cli` |
| `models/`   | exported MODL geometry, skeletons and animations     | castlemist |
| `captures/` | RenderDoc `.rdc` frame captures used by the renderdoc MCP server | RenderDoc |

## Generating them

See [generating data](../docs/generating-data.md) for all setup options.
From a configured source checkout with the data pack installed, run

```powershell
cmake --build --preset debug --target gw2index
.\build\debug\bin\gw2index.exe --dat "C:\Games\Guild Wars 2\Gw2.dat" --out dumps/index/gw2_index.db --template dumps/packfile/gw2_packfile.json
```

Open the finished index with **File > Open Index DB**. Refresh it after a
game update before using the NPC Browser or comparing snapshots. Regenerate
any optional name catalog against the new archive.
