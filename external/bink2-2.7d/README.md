# Bink 2.7d headers

    bink_2_7d.h      Bink 2.7d / Bink 1.300d public API (2017-10-23)
    radtypes_2_7d.h  its type / platform header

These headers come from the Bink 2 SDK (RAD Game Tools). The repository
[includes both files](../README.md) to preserve the layout used by the game.
The newer SDK in `external/bink2/` uses a different layout.

They declare the `BINK` structure, flags and functions. The
[video player](../../src/media/video_player.cpp) uses `GetProcAddress`
to load the entry points from the game's runtime DLL at playback time.
The build requires no import library.

    bink2w64.dll   Bink 2.7p / 1.3009 (2019-09-05)
                   extracted from Gw2.dat, BINARIES 'MZx',
                   baseId 140117 / fileId 1247272

The 2.7d headers and the tested 2.7p runtime both use `sizeof(BINK) == 1744`.
The player decodes KB2i and KB2j streams with that runtime. See the
[video notes](../../docs/research/gw2-bink-video.md) for the tested entries.
