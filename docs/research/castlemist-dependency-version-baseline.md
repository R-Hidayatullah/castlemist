# Castlemist Dependency Version Baseline

## Purpose

The [v0.6.0 Windows build](../../external/README.md#optional-bgfx-renderer)
used the `bgfx`, `bx` and `bimg` revisions below.

The baseline is intended to provide a reproducible historical dependency set for
the Guild Wars 2 (GW2) renderer reverse-engineering work. The `bgfx` checkout is
the selected reference revision; `bx` and `bimg` were selected by taking the
latest commit on their respective `origin/master` histories whose committer date
is earlier than the selected `bgfx` commit's committer date.

**Important:** Date matching is a practical way to choose historically nearby
dependency snapshots. It does not prove that these exact `bx` and `bimg` commits
were the revisions vendored by ArenaNet.

## Pinned commits

| Repository | Commit | Commit date (committer date) | Subject |
|---|---|---|---|
| `bgfx` | `2529e1abc7fbc26a2fe5344d6f607055bfb63323` | 2024-06-28 08:16:09 -07:00 | Sorted caps. |
| `bx` | `e7ede513dc8b90386960587e348c73b241f7735d` | 2024-06-25 07:19:24 -07:00 | Fix NX support / compilation. (#332) |
| `bimg` | `2afa64c14c1e3dd5d28412ee03bee0dfe7242f03` | 2024-06-15 18:51:11 -07:00 | Fixing OSX build issue (#89) |

### BGFX version identifiers

The selected `bgfx` checkout has the following values in its source headers:

`external/bgfx/src/version.h`:

```c
#define BGFX_REV_NUMBER 8775
#define BGFX_REV_SHA1   "a476c5b9a42d3779af59a0099d4d222fa8898d36"
```

`external/bgfx/include/bgfx/defines.h`:

```c
#define BGFX_API_VERSION UINT32_C(128)
```

Do not confuse the checked-out Git `HEAD` (`2529e1abc7fbc26a2fe5344d6f607055bfb63323`)
with `BGFX_REV_SHA1` (`a476c5b9a42d3779af59a0099d4d222fa8898d36`). They are different
identifiers in this observed checkout: the former is the repository commit, while
the latter is the SHA recorded in `version.h`.

## How the BX and BIMG commits were selected

The selected `bgfx` commit has this committer date:

```text
2024-06-28T08:16:09-07:00
```

The `bx` and `bimg` commits were selected using:

```powershell
$bgfxDate = git -C ./bgfx show -s --format=%cI 2529e1abc7fbc26a2fe5344d6f607055bfb63323

$bxCommit = git -C ./bx rev-list -1 --before="$bgfxDate" origin/master
$bimgCommit = git -C ./bimg rev-list -1 --before="$bgfxDate" origin/master
```

The resulting commits were checked out in detached-HEAD mode. This pins each
dependency to a specific commit rather than following a moving branch.

## Reproduce the checkout

Run these commands from the Castlemist `external` directory. They assume the
repositories have already been cloned and that their remote is named `origin`.

```powershell
git -C ./bgfx fetch origin
git -C ./bx fetch origin
git -C ./bimg fetch origin

git -C ./bgfx checkout --detach 2529e1abc7fbc26a2fe5344d6f607055bfb63323
git -C ./bx checkout --detach e7ede513dc8b90386960587e348c73b241f7735d
git -C ./bimg checkout --detach 2afa64c14c1e3dd5d28412ee03bee0dfe7242f03
```

If starting without the repositories, clone them first:

```powershell
cd path\to\castlemist\external

git clone https://github.com/bkaradzic/bgfx.git
git clone https://github.com/bkaradzic/bx.git
git clone https://github.com/bkaradzic/bimg.git
```

Then run the checkout commands above.

## Verify the checked-out state

Run from the Castlemist `external` directory:

```powershell
foreach ($repo in @("bgfx", "bx", "bimg")) {
    Write-Host "`n===== $repo ====="
    git -C "./$repo" log -1 --format="Commit : %H%nDate   : %cI%nSubject: %s"
    git -C "./$repo" status --short --branch
}
```

Verify the BGFX version macros:

```powershell
Select-String "BGFX_REV_NUMBER|BGFX_REV_SHA1" ./bgfx/src/version.h
Select-String "BGFX_API_VERSION" ./bgfx/include/bgfx/defines.h
```

Expected BGFX values:

```text
BGFX_REV_NUMBER 8775
BGFX_REV_SHA1   a476c5b9a42d3779af59a0099d4d222fa8898d36
BGFX_API_VERSION UINT32_C(128)
```

## Build note

After verifying the dependency commits, return to the Castlemist repository root
and perform a clean CMake configure/build using the project's documented build
instructions. Keep the pinned dependency commits unchanged while diagnosing
build or compatibility issues.

## Scope and caveats

- First recorded on 2026-12-13. All three checkout IDs were rechecked on 2026-12-28.
- The BGFX API version and revision metadata were verified directly from the
  checked-out BGFX headers.
- The full Git commit IDs and committer dates were read from each repository's
  `git log -1`.
- The BX and BIMG selections are date-matched snapshots, not confirmed upstream
  submodule pins or verified ArenaNet vendor revisions.
- Do not update these dependencies to their latest `master` commits without
  intentionally changing and revalidating the Castlemist baseline.
