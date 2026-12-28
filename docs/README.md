# Documentation

Start with the [Windows setup and feature guide](../README.md#get-started-on-windows).
For bugs and outstanding research, see [TODO.md](../TODO.md).

## Using the browser

| Task | Guide |
| --- | --- |
| Find a model by name | [API import](../README.md#find-models-by-name) and [offline catalog](research/asset-names.md) |
| Compare two versions of the archive | [Game Update Tracker](game-update-tracker.md) |
| Follow texture streams and missing language files | [MFST Browser](../README.md#browse-asset-manifests) and [coverage](research/gw2-manifest-coverage.md) |
| Find a species, line of dialogue or voice clip | [NPC Browser](research/gw2-npc-browser.md) |
| Preview equipment and skin infusions | [Character import](../README.md#load-an-equipped-gw2-character) and [Hero Equipment](research/gw2-hero-panel-rendering.md) |
| Inspect a map or decoration layout | [Map previews](../README.md#map-previews) and [Homestead XML](research/homestead-layout.md) |
| Query texture formats and mip levels | [Texture index](texture-index.md) |

## Working on castlemist

| document | read it when |
| -------- | ------------ |
| [architecture.md](architecture.md) | before adding anything -- which layer owns what, and the one rule (extraction on a worker thread, rendering on the UI thread) that shapes the rest |
| [building.md](building.md) | first build, or when a build fails in a way the compiler will not explain |
| [testing.md](testing.md) | writing a test, or working out why one skipped instead of running |
| [generating-data.md](generating-data.md) | the index, struct template, string keys and Bink runtime that unlock features |
| [tools](../tools/README.md) | CLI programs, viewers and Python helpers |
| [MCP](../mcp/README.md) | archive, index and RenderDoc servers |
| [struct-template.md](struct-template.md) | making `gw2_packfile.json` step by step: `gw2dat_cli gen-template`, Ghidra or IDA |

## The formats

The [research index](research/README.md) groups notes by format and links to
the evidence behind the parsers. Check which build a measurement describes
before comparing IDs, addresses or counts.

**A format fact belongs next to the code that depends on it.** The comment in
`packfile.cpp` saying pointer width comes from the version word is worth more
than the same sentence in a document nobody opens. The notes hold the
*investigation*: what was tried, what was measured, what turned out to be a
dead end.

**Say why, not just what.** "Opaque materials are alpha-cutout at 0.25 and the
output alpha is a stencil id" is the fact. That treating it as opacity is what
made every model look see-through is the reason anyone will ever need the fact.
