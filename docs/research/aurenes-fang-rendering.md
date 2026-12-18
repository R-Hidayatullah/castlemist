# Aurene's Fang rendering investigation

Prepared 2026-12-17 for the next Castlemist session. Start in the Castlemist repository.

## Task for the next session

Investigate and fix the white blade and missing or black translucent shapes on Aurene's Fang in **Game 1:1**. First reproduce the baseline below. Implement and test checkpoints 1–3, then use the measured results to prioritize the remaining work. Preserve the original AMAT shaders. Keep changes local unless asked to publish. Report the before/after evidence, remaining differences and any tests that could not run.

**Scope of the evidence.** This is a repair plan. The exact GW2 draw sequence for this sword remains unverified. The earlier screenshots also showed the separate **Shader** renderer. Keep its results separate from Game 1:1. Use the same camera, pose, lighting, background, time and quality for comparisons. The reference image shows an equipped, animated weapon in a lit scene. A static bind-pose preview cannot establish parity with that scene.

## Reproduce on this PC

Run the PowerShell blocks in order. The first uses the existing release binaries. Close Castlemist before relinking its executable. The second block saves a baseline outside the repository.

```powershell
$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $HOME 'Documents\castlemist')
$dat = 'C:\Program Files (x86)\Steam\steamapps\common\Guild Wars 2\Gw2.dat'
$client = Join-Path (Split-Path $dat) 'Gw2-64.exe'
$tpl = 'dumps\packfile\gw2_packfile.json'
$bin = 'build\release\bin'
$probe = Join-Path $bin 'gw2bgfx_probe.exe'
$selftest = Join-Path $bin 'gw2bgfx_selftest.exe'
git status --short
git rev-parse --short HEAD
Get-FileHash -LiteralPath $client -Algorithm SHA256
foreach ($path in @($dat, $tpl, $probe, $selftest)) {
    if (!(Test-Path -LiteralPath $path)) { throw "Missing $path" }
}
& $selftest
if ($LASTEXITCODE -ne 0) { throw 'Self-test failed' }
```

```powershell
$out = Join-Path $HOME ('Downloads\fang-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Path $out | Out-Null
function Save-FangProbe([string]$Label) {
    foreach ($variant in @('rigid','skinned')) {
        $options = @('--dat',$dat,'--template',$tpl,'--fileid','2596928','--quality','4')
        if ($variant -eq 'skinned') { $options += '--skinned' }
        $report = Join-Path $out "$Label-$variant.txt"
        & $probe @options | Set-Content -Encoding utf8 -LiteralPath $report
        if ($LASTEXITCODE -ne 0) { throw "Probe failed for $variant" }
        Select-String -LiteralPath $report -Pattern 'MFT row|geosets need|parse failed|ENGINE GLOBAL'
    }
}
Save-FangProbe 'before'
```

Open **build/release/bin/castlemist.exe**. Use **By File ID** and search **2596928**. Select **Preview → Game 1:1**. Record the baseline with Light, Effects and Full-res tex enabled, LOD 0 and bind pose. Repeat with Effects off and isolate the meshes in the table. Disable the grid and transform overlays for comparison. Use the same framing for the separate Shader mode. Record the timer value or freeze it in a diagnostic build for repeatability.

## Known baseline

- Repository HEAD was `975fbf5` with local chat-link resolver work and unrelated external edits. Review current status and preserve existing work.
- Gw2-64.exe SHA-256 was `88B60F4EFC8596A03BCF4FCC9B31DF9E2DAD776D24DD0FE0835A19CE405430F8`. Recheck all build-specific findings if it changes.
- Skin `[&Cs4pAAA=]`, wardrobe ID 10702. File ID 2596928 resolved to base ID 653912, zero-based MFT row 653911. Prefer file ID across patches.
- Seven matching vertex strides, 11 material definitions, 139 bones, 12,246 vertices. Matching stride alone does not prove correct attributes, pose, draw order or GPU bindings.
- The probe enumerates **all** materials. Its rigid and skinned runs force one variant each. Actual draws choose per mesh. The current probe prints `fnBase - 1` under “AMAT baseId”. That is a row number. Material 10's AMAT is **base ID 151730**, printed as 151729. Confirm the PF/AMAT signature before inspecting a package.

| Mesh indices | Material | Vertices | First check |
|---|---:|---:|---|
| 0 | 10 | 3064 | Main prism shader, layer colors and reflection cube |
| 1, 3 | 9 | 1608, 1072 | DDS 1200316, slot 12 and screen constants |
| 2 | 8 | 8 | Screen constants and slot 12 |
| 4, 5 | 7 | 3216, 2144 | Zero opacity constant, pass flags 0x65, color write mask |
| 6 | 6 | 1134 | DDS 234248, slot 12 and screen constants |

These are extracted material assignments. Instrument actual submissions to establish which surfaces draw and which cause the visible artifacts.

## How closely does this follow the client?

1. **Client and archive evidence.** The installed executable contains ImgDds, BgfxTexture, BgfxShader and BgfxDraw code markers. The archive supplies the MODL, AMAT variants and DXBC. Material 10's selected high-quality pass-0 PS 96 uses `layera` at byte 432, reads `cb0[27]` and issues two explicit-LOD cube samples at `t13`. This establishes dependencies of the selected shader. It does not prove which variant the live client submitted.
2. **Prior captured game frame.** [Frame pass order](gw2-frame-pass-order.md) documents normal/depth draws, depth linearization, screen-space lighting, material draws, post-processing/upscale and UI. [Engine uniforms](gw2-engine-uniform-values.md) records `ScreenDims = (1/w, 1/h, w, h)` for a 1344×756 internal target. These measurements are from sample1.rdc. They are not a capture of this sword. In particular, the captured t14 light-buffer path is not a requirement for every material.
3. **Castlemist implementation.** [Game 1:1](../../src/render/gw2bgfx_view.cpp) selects pass 0 with token `0x914C6A8A883B1EE`, binds engine defaults, uses a gray 1×1 reflection cube and white substitutes, then submits to view 0. AMAT pass numbers and frame render stages are different concepts. Do not submit every AMAT pass in sequence.
4. **Still unknown.** Exact equipped variant, scene textures, runtime overrides, blend order, exposure and auxiliary effects. Do not infer these from a screenshot or assume bloom, a particular gamma curve or a global alpha threshold will fix them.

## Implementation checkpoints

### 1. Trace the actual draw and fix the material constant lookup

- [x] In `src/render/gw2bgfx_view.cpp`, add optional one-frame diagnostics at effect selection and submission. Log mesh, material, technique, token, pass, VS/PS, vertex variant, write/depth/blend state, skipped-draw reason, texture source and every unresolved uniform. Capture VS and PS independently. Keep diagnostics off in normal use.
- [x] Reproduce the naming collision in `tools/viewer/gw2bgfx/gr_token.h`. Both `tokenEncode32("layer")` and `tokenEncode32("layera")` are `0x30453DAC`. Trailing “a” contributes zero. The probe prints `layer=(0.408,0.525,1,1)` while PS 96 requests `layera`. Exact decoded-string matching misses it.
- [x] Prefer the shader's explicit constant binding metadata where available. Otherwise match valid material names by numeric token with duplicate detection. Preserve engine-global and matrix handling. Avoid a weapon-specific rename. Add a regression to `tools/viewer/gw2bgfx/selftest.cpp`.
- [x] Verify the PS submission value at byte 432 and compare mesh 0 before/after. Check all four layers. The remaining white highlights still need a matching reference.

### 2. Repair DDS uploads independently

- [x] Dispatch by signature before calling the ATEX parser. Reuse `src/format/dds.cpp` and validate each mip's row pitch and bounds. These three samples are legacy **32-bit uncompressed** DDS with BGRA byte order. Honor the alpha flags. Test a red/blue pattern, opaque X bytes and explicit alpha. Preserve BC and ATEX behavior.
- [x] Check the table below using the same loading logic in the probe and renderer. Keep an explicit diagnostic for unsupported data. Log sampler addressing/filter state and color space. Do not globally force sRGB on normal maps and masks.

| File ID | Material | Size | Mips | DDS pixel flags |
|---|---:|---:|---:|---|
| 234248 | 6 | 128×128 | 8 | 0x41 |
| 1200316 | 9 | 32×32 | 6 | 0x40 |
| 2592479 | 2 | 512×512 | 10 | 0x40 |

Material 2 is absent from the seven mesh assignments. None of these three IDs is directly bound by material 10. Check the effects separately from the blade.

### 3. Restore shader inputs and validate states

- [x] Supply `ScreenDims` for materials 6, 8 and 9 using the preview viewport dimensions. Verify after resize. Compare `src/render/model_renderer.cpp` and `src/render/game_material.cpp`. Check `TexelOffset` against the D3D11 capture notes.
- [ ] Trace global texture indices 35, 33 and 37 to the actual resources for each selected shader. Current bindings include slot 12 white, slot 13 gray cube and slot 15 white. Verify texture dimensions, resource type, mip range, sampler flags and draw timing. Slot 12's exact role remains unconfirmed.
- [x] Inspect material 7's effective RGB/A write mask and depth state. Compare with the [draw-state notes](gw2-amat-draw-state.md) and [effect selection](gw2-amat-effect-selection.md). The selected pass with flags `0x65` writes neither color nor depth and uploads zero opacity.
- [x] Compare a diagnostic directional mipmapped cubemap with the constant gray stand-in. The equipped client's actual environment resource is still unknown.

### 4. Compare with a matching game frame

Use a matching reference capture if available. Match camera, environment, weapon variant and draw state. Compare the same mesh's bound resources, constant buffers, shader bytecode and output before and after blending. Locate the first divergent stage. Only then decide whether additional depth, lighting, particle or post-processing work is needed. Without a matching frame, report the remaining hypotheses explicitly.

## Rebuild and finish

Run in the same PowerShell session after edits.

```powershell
cmake --build build/release --target gw2bgfx_selftest gw2bgfx_probe castlemist -j 4
if ($LASTEXITCODE -ne 0) { throw 'Build failed' }
& $selftest
if ($LASTEXITCODE -ne 0) { throw 'Self-test failed' }
Save-FangProbe 'after'
git diff --check
git status --short
```

- [x] Check both probe reports, the actual draw trace, and matching before/after screenshots. The view harness used the Game 1:1 renderer with a fixed timer and isolated draw submissions.
- [x] Check an unrelated opaque model and Assaulter's Spirit Ward (file ID 1302313) for regressions. Verify the separate Shader mode still works.
- [x] Record changed files, exact tests, unresolved resources and evidence for each claim. Keep the diagnostic artifacts under `$out`. No texture reindex or archive modification is needed.


## Installed client check on 2026-12-17

Static inspection of `Gw2-64.exe`, SHA-256 `88B60F4EFC8596A03BCF4FCC9B31DF9E2DAD776D24DD0FE0835A19CE405430F8`. All addresses below are hexadecimal RVAs relative to the loaded module. Recheck them after a client update. Source names come from embedded diagnostic strings. The client executes compiled code and reads logical assets from `Gw2.dat`. It does not open these C++ source files during a draw.

### Client code

- `ModelFile.cpp` at `D07C10` checks the LOD against geosets and the submodel against the GEOM mesh count. `D06D20` checks the material loading stage. These are independent landmarks.
- In `BgfxDraw.cpp` at `AB3A70`, call site `AB3B1F` calls `AB4C90`, which references the graphics shader cache. One branch calls `C09350` in `BgfxShader.cpp` at `AB4DFD`.
- At `C093DB` the loader sets EDX to `0x58464742` (BGFX), sets R8D to 3 and calls `GrMat.cpp` at `AAB0F0` from `C093E8`. This is the BGFX v3 lookup. A cached draw need not reload the package.
- In the same draw routine, `AB3CD4` calls `C09E40` in `BgfxShader.cpp`. Its checks include technique index and pass bounds. Both this function and the loader call `C0BE20`, which checks shader quality. The call sites establish possible paths. They do not identify the branch taken for this weapon.

### Local archive and probe results

Model file IDs 2596928 and 2876241 share base ID 653912. Its chunks are MODL, SKEL, PRPS, ANIM, GEOM and ROOT. The blade AMAT contains GRMT and BGFX. The index lists two file IDs for each AMAT. Both resolve to the same entry, so this table does not identify which alias the client requested.

| Mesh | Material | AMAT base ID | Indexed file IDs | Probe pass 0 VS / PS, variant 0 |
|---|---|---|---|---|
| 0 | 10 | 151730 | 2198766, 3816938 | 5 / 96 |
| 1, 3 | 9 | 798738 | 2592478, 3819931 | 0 / 11 |
| 2 | 8 | 181789 | 977961, 3817404 | 0 / 33 |
| 4, 5 | 7 | 143304 | 1465535, 3819489 | 0 / 21 |
| 6 | 6 | 549349 | 2038683, 3817113 | 0 / 11 |

For a runtime comparison, start with a frame containing the equipped sword. Match the blade draw by geometry and shader bytecode. Record render target, shader pair, constant buffers, texture views, samplers, blend and depth state. Repeat for the translucent meshes and trace which later passes consume those targets. Keep the repair checklist separate from the client's frame order until that comparison is available.

## Repair results on 2026-12-18

The baseline ran at HEAD `359f377`. The executable hash matched the 2026-12-17 check. Both baseline probes resolved file ID 2596928 to row 653911, matched all seven vertex strides and sent DDS files 234248, 1200316 and 2592479 to the white fallback after an ATEX signature error. The rebuilt probes decoded all three as linear RGBA8 using the DDS mip chain. File 234248 kept its stored alpha. Files 1200316 and 2592479 sampled with alpha 1. The actual Fang draws use the first two files.

Set `CASTLEMIST_BGFX_TRACE` to a writable file path before starting Castlemist to append a trace of the first Game 1:1 frame after loading or resizing. The trace records the selected shader pair per mesh, submitted state, bound texture sources, sampler flags, constant values and unresolved inputs. PS 96 received all four prism layer constants at byte offsets 384, 400, 416 and 432. The last upload was `layera = (0.407843, 0.52549, 1, 1)`. The trace observed four skinned and three rigid draws. Meshes 4 and 5 submitted material 7 with no RGB, alpha or depth writes.

Disassembly shows that materials 6, 8 and 9 sample the red component of global 35 at `t12`, then compute `sample * ScreenDims.w - ScreenDims.z - fragmentDepth` before applying their depth fade. On an 800×600 viewport, white decodes to depth −200. Game 1:1 now supplies a point-sampled, linear R32F background value of `(farPlane + width) / height`. This constant makes the depth fade operate against the preview's empty background. The scene-dependent depth of the blade and other geometry is still unavailable to the effect shaders. The trace confirmed reciprocal dimensions at 800×600 and 640×480, with zero `TexelOffset` as recorded for D3D11.

Blade PS 96 declares global 33 at `t13` as a cube and samples two explicit LODs. It declares global 37 at `t15` as a 2D texture and reads two channels for a variance-style shadow test. The preview supplied its neutral gray cube and white shadow stand-in at view 0 submission. The original client resources, exact sampler bindings and draw order still require a matching equipped Fang capture.

The before and after captures used the real Game 1:1 draw code in a local D3D11 harness, with the same 800×600 viewport, bind pose, orbit, framing, clear color, LOD 0 and shader time of 7 s. The harness isolated each mesh and tested resizing the viewport to 640×480. Meshes 1, 2, 3 and 6 became visible. Meshes 4 and 5 produced no visible pixels in either capture. The complete weapon went from 1,627 to 7,027 non-background pixels at 800×600. The isolated blade retained its 1,627-pixel silhouette and changed 433 pixels. Its near-white highlights persist. An experimental 8×8 directional cubemap with four mips changed 1,069 pixels in the composite, with bright highlights still visible. The release build uses the neutral cube.

The release build completed for `gw2bgfx_selftest`, `gw2bgfx_probe` and `castlemist`. The self-test, both Fang probe variants and `git diff --check` passed. Assaulter's Spirit Ward produced a pixel-identical Game 1:1 frame. The opaque control at base ID 291978 kept all nine draws and the same silhouette. Three DDS assets on that model now use the decoded texture instead of white. The application's headless Shader mode produced a separate 1000×800 screenshot of Aurene's Fang.

Artifacts are in `%TEMP%\fang-20261218-200804` on this PC. The directory contains `before-*.txt`, `after-*.txt`, `final-draw.txt`, the full and isolated BMP captures, `fang-comparison.png`, and the separate `shot_shader.bmp`. Implementation changes are in the Game 1:1 renderer, DDS parser, bgfx binding helpers, probe and self-test, and the tool link dependencies. A matching equipped client capture remains unavailable. The local comparisons use the preview's lighting and omit scene geometry, character attachment, and client post-processing.
