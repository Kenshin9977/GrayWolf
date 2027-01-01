# Building GrayWolf

## Requirements

- Visual Studio 2022 (or its Build Tools) with **Desktop development with C++** (toolset v143)
  and a Windows 10/11 SDK.
- [vcpkg](https://github.com/microsoft/vcpkg) in **classic mode**, with the environment variable
  `VCPKG_ROOT` set to its folder: the projects read it (`src/Directory.Build.props`) and the build
  stops with an error when it is not set.
- Git, and Git Bash for `tools/build.sh`.

Dependencies, all with the triplet `x64-windows-static-md` (static libs, dynamic CRT):

```
vcpkg install opus directxtex[dx11] directxtk spdlog casclib libflac libogg miniaudio zlib cli11 miniz libdeflate lz4 xxhash lzo nlohmann-json stb tinygltf wolff nanosvg "imgui[docking-experimental,dx11-binding,win32-binding]" --triplet x64-windows-static-md --overlay-ports=vcpkg-overlay-ports
```

`wolff` (the fast file reader, its own repository: github.com/Kenshin9977/wolff) is fetched by the
overlay port at the commit it pins. To build from a local checkout instead, set `WOLFF_SOURCE_DIR`
and `VCPKG_KEEP_ENV_VARS=WOLFF_SOURCE_DIR` (`vcpkg-overlay-ports/wolff/portfile.cmake`).

FFmpeg (the video preview) is librempeg, an FFmpeg fork with the Bink 2 decoder, as a pinned
prebuilt build from github.com/Kenshin9977/librempeg-windows-builds, not compiled here:
`pwsh tools/fetch-ffmpeg.ps1` downloads it, checks its SHA-256 and unpacks its headers, import libs
and DLLs into `x64\ffmpeg`.
GrayWolf delay-loads the DLLs and runs without them (video then unavailable). The build copies them
into an `ffmpeg` folder beside the exe; `GRAYWOLF_FFMPEG_DIR` names another folder to load them from.

Those DLLs are under the GNU GPL, version 3 or later (librempeg's Bink 2 decoder is).
`LIBREMPEG-LICENSE.txt` (the licence) and `LIBREMPEG-SOURCE.txt` (the commit they were built from
and the configure line) are copied beside them, with `LIBREMPEG-LICENSE-x265.txt` (x265, linked in) and
`LIBREMPEG-LICENSE-nv-codec-headers.txt` / `LIBREMPEG-LICENSE-AMF.txt` (the MIT headers of the NVIDIA and AMD
GPU encoders; their runtimes are the graphics driver's): keep them in anything you distribute. A new pin
changes the tag, the name and the SHA-256 in `tools/fetch-ffmpeg.ps1` together.

## Sources

```
git clone https://github.com/Kenshin9977/GrayWolf.git GrayWolf
cd GrayWolf
git submodule update --init --depth 1
```

Do not use `--recursive`: DirectXShaderCompiler is used for its headers only. The OpenAssetTools
submodule's static libraries are built once, by `tools/build-oat.ps1`: the first build of
`GrayWolf.vcxproj` runs it when they are missing (several minutes; it fetches premake). The CI
workflow's "Build the OpenAssetTools libs" step (`.github/workflows/build.yml`) is the same recipe.

## Build

```
tools/build.sh [Dev|Release] [--show-warnings]
```

It builds `src/GrayWolf/GrayWolf.sln` (x64) with MSBuild. `Dev` (the default) has no
whole-program optimisation and rebuilds one file in seconds; `Release` (LTCG) is for a
distributed build. The exe lands in `src/GrayWolf/x64/<Dev|Release>/GrayWolf.exe`, with the
zonekit profiles copied beside it (`zonekit/profiles`). The profiles are Wolff's (`profiles/` in
its repository): the build takes them from `WOLFF` (a wolff checkout) when set, else from a
`../wolff` checkout beside GrayWolf, else from the installed package (`share/wolff/profiles`).
Rebuild after changing a table.

Wolff finds the games' decryption keys itself (Black Ops II's and Call of Duty Online's in their
exe, WWII's downloaded once from Scobalula's s2_ff_killer) and caches them in
`%LOCALAPPDATA%\wolff\keys.json`.

At run time, fast files need Oodle beside the exe: `oo2core_8_win64.dll` (Cold War) or
`oo2core_6_win64.dll`, both shipped with the games.

## The GUI's tests

`GrayWolf.exe ui-test --out <dir> --report <file>` clicks through the GUI hidden and checks every
window's layout at several sizes (`--filter`, `--size`, `--captures`; exit code 5 on a failure, with a
capture of the screen). It has its own settings file and folders, and no network. It is in a Dev build
only, once `pwsh tools/fetch-imgui-test.ps1` has put Dear ImGui with its
[Test Engine](https://github.com/ocornut/imgui_test_engine) in `x64\imgui-test`: a vcpkg root of its
own, since the engine changes imgui itself. Without that folder, and in Release and in CI, the build is
the usual one and has no `ui-test`. The engine has its own licence (free for individuals and open source
projects, see its `copyright` file): do not distribute a build that contains it.
