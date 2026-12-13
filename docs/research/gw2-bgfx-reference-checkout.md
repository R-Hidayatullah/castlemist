# Guild Wars 2 bgfx Reference Checkout

## Purpose

This note records the bgfx source checkout to use as the reference when
matching the Guild Wars 2 (GW2) binary analyzed in this project.

The target is the checkout whose `src/version.h` reports:

``` c
#define BGFX_REV_NUMBER 8775
#define BGFX_REV_SHA1   "a476c5b9a42d3779af59a0099d4d222fa8898d36"
```

and whose API definition is:

``` c
#define BGFX_API_VERSION UINT32_C(128)
```

## Recommended checkout

Use this Git commit as the checkout target:

``` text
2529e1abc7fbc26a2fe5344d6f607055bfb63323
```

This is the commit that was observed to contain the `version.h` metadata
shown above while retaining API version 128.

``` bash
git clone https://github.com/bkaradzic/bgfx.git
cd bgfx
git checkout 2529e1abc7fbc26a2fe5344d6f607055bfb63323
```

**Important:** Do not mistake the value of `BGFX_REV_SHA1` for the
checkout commit in this case. The checked-out `HEAD` is
`2529e1abc7fbc26a2fe5344d6f607055bfb63323`, whereas the SHA recorded in
`BGFX_REV_SHA1` is `a476c5b9a42d3779af59a0099d4d222fa8898d36`.

## Why the two commit hashes differ

The observed checkout produces this combination:

  --------------------------------------------------------------------------------
  Item                                Value
  ----------------------------------- --------------------------------------------
  Checked-out Git `HEAD`              `2529e1abc7fbc26a2fe5344d6f607055bfb63323`

  `BGFX_REV_NUMBER` in                `8775`
  `src/version.h`                     

  `BGFX_REV_SHA1` in `src/version.h`  `a476c5b9a42d3779af59a0099d4d222fa8898d36`

  `BGFX_API_VERSION`                  `128`
  --------------------------------------------------------------------------------

`BGFX_REV_SHA1` is a value stored in the generated version header. It
should not automatically be assumed to equal the current checkout's
`HEAD`: the header can retain metadata from the commit at which it was
last generated, even when later commits are checked out.

Therefore, for this specific observed source tree, use
`2529e1abc7fbc26a2fe5344d6f607055bfb63323` as the Git checkout commit.
Treat `a476c5b9a42d3779af59a0099d4d222fa8898d36` as the SHA recorded by
that tree's version metadata.

## Verification

After checkout, verify the actual repository state and the header
values:

``` bash
git rev-parse HEAD

grep -E 'BGFX_REV_NUMBER|BGFX_REV_SHA1' src/version.h
grep -n 'BGFX_API_VERSION' include/bgfx/defines.h
```

Expected values:

``` text
HEAD:
2529e1abc7fbc26a2fe5344d6f607055bfb63323

src/version.h:
#define BGFX_REV_NUMBER 8775
#define BGFX_REV_SHA1   "a476c5b9a42d3779af59a0099d4d222fa8898d36"

include/bgfx/defines.h:
#define BGFX_API_VERSION UINT32_C(128)
```

On Windows Command Prompt, if `grep` is unavailable, use:

``` bat
git rev-parse HEAD
findstr "BGFX_REV_NUMBER BGFX_REV_SHA1" src\version.h
findstr "BGFX_API_VERSION" include\bgfx\defines.h
```

Do not regenerate `src/version.h` before recording these values.
Regenerating it may replace the stored revision metadata with values
derived from the currently checked-out `HEAD`.

## Comparison with the other observed checkout

A second tested checkout produced different revision metadata:

  -----------------------------------------------------------------------------------------------------------------
  Item                    First checkout (recommended)                 Second checkout
  ----------------------- -------------------------------------------- --------------------------------------------
  Git `HEAD`              `2529e1abc7fbc26a2fe5344d6f607055bfb63323`   `a02d9b541bafc4c1d5b59509b234bc4223f73690`

  `BGFX_REV_NUMBER`       `8775`                                       `8762`

  `BGFX_REV_SHA1`         `a476c5b9a42d3779af59a0099d4d222fa8898d36`   `f37ffe9750e1e701f3cffecb9eea1c2ce076073e`

  API version target      `128`                                        Not established by this comparison
  -----------------------------------------------------------------------------------------------------------------

For matching the GW2 binary described in this project, prefer the first
checkout because it is the observed tree with revision 8775 and API
version 128.

## GW2 reverse-engineering reference

The relevant target identifiers are:

-   bgfx API version: **128**
-   bgfx revision metadata: **8775**
-   version-header SHA: `a476c5b9a42d3779af59a0099d4d222fa8898d36`
-   recommended Git checkout: `2529e1abc7fbc26a2fe5344d6f607055bfb63323`

The API version, revision number, and Git commit are different
identifiers. Keep them separate when documenting or reproducing the
reference environment.

The checkout and header values above are based on the observed
repository results recorded for this project. Re-run the verification
commands against the actual clone before using it as a definitive
source-level match for the GW2 binary.
