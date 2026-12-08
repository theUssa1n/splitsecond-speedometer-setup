# Split/Second Speedometer — Setup (`speedo_setup.exe`)

An installer tool (standalone Windows app with an ImGui UI) that prepares the **Split/Second** HUD files for the speedometer. It runs **outside the game** and only modifies HUD data; the speedometer itself is fed to the HUD during gameplay by the `speedo.asi` mod, which lives in its own repository, [splitsecond-speedometer-mod](https://github.com/theUssa1n/splitsecond-speedometer-mod).

## Table of Contents

- [Folder structure](#folder-structure)
- [How it works](#how-it-works)
- [Usage](#usage)
- [Building](#building)
- [License](#license)

## Folder structure

```
splitsecond-speedometer-setup-main/
├── src/                     implementation code
│   ├── main.cpp             Win32 window + D3D11 + ImGui, build detection, CLI switches
│   ├── dc_params.cpp        Retail/DC build: patch .params files and install DialsInfo.gfx
│   └── ark.cpp              Steam build: read/write data\Resident.ark, undo
├── include/                 headers
│   ├── ark.h                Resident.ark archive API
│   ├── dc_params.h          loose-file editing API
│   ├── gfx_inject.h         inject speedometer clip into DialsInfo.gfx (native C++, in memory)
│   ├── speed_rules.h        per-camera-section rules (default Speed Element X/Y values)
│   └── wpath.h              UTF-8 ↔ wide API path helpers
├── resources/               resources embedded in the exe (via .rc)
│   ├── speedo_setup.rc
│   ├── resource.h
│   ├── DialsInfo.gfx        original GFx movie (injection input)
│   └── ark_paths.txt        list of archive paths (for error explanation only)
├── third_party/
│   └── imgui/              Dear ImGui + Win32/DX11 backends (unmodified)
├── LICENSE
├── speedo_setup.vcxproj        Visual Studio project (output: speedo_setup.exe)
├── speedo_setup.vcxproj.filters  Solution Explorer folder grouping
├── speedo_setup.vcxproj.user   local Visual Studio settings (ignored by git)
```

## How it works

The tool detects the build type from the folder structure (no user selection needed) and **writes nothing until the Ready to Patch button is pressed**.

### Retail / DC build (loose files)
- Finds the `Deferred\GameModeHUDs` (or `Data\GameModeHUDs`) folder.
- In each `.params` file, for the `/RaceSetupHUD/<Bumper | Chase | Splitscreen Horizontal | Splitscreen Vertical>:` sections, adds the `Enable Speed Element` and `Speed Element X/Y` keys **only if they don't already exist** (defaults from `speed_rules.h`). The game's own keys are never changed, and manual user settings are preserved across runs.
- Installs `DialsInfo.gfx` into `Deferred\UI\HUD` (or `Data\UI\HUD`).
- Keeps a `.bak` copy of every modified file; re-running is safe.

### Steam build (ark archive)
- Finds `data\Resident.ark` (in the current folder, a `data` subfolder, and one level deeper; never traverses upward).
- Appends new content **to the end of the archive** and points the table entry row at it; nothing else in the archive is moved and a mid-operation failure won't corrupt the archive.
- A small `<ark>.speedo-undo` file is always created to allow reverting; an optional "full backup" option copies the whole archive to `<ark>.speedo-bak`.

### GFX injection
`gfx_inject.h` injects the speedometer clips (`DefineSprite 110/111`, a `DoAction`, and an `ExportAssets`) into a pristine `DialsInfo.gfx` **in memory** with native C++ (not a full file replacement). Both the DC and ark paths share this single implementation so they never diverge.

## Usage

1. Copy `speedo_setup.exe` **next to `SplitSecond.exe`** (game folder) and run it.
2. The build type and paths are shown. If the archive isn't found, point to `data\Resident.ark` with the **Browse** button.
3. Review the options (install GFX, full backup) and press **Ready to Patch**.
4. Then install the `speedo.asi` mod (with an ASI Loader) — see [the mod's README](https://github.com/theUssa1n/splitsecond-speedometer-mod).

> **Note:** this tool can prepare both Retail/DC and Steam builds, but the mod (`speedo.asi`) currently runs on the **cracked Retail/DC** build only. If you patch a Steam build, the mod won't activate until Steam support is added.

Restore (Steam build): from a command line
```bat
speedo_setup.exe --restore "D:\Games\SplitSecond\data\Resident.ark"
```

Other CLI switches (`--ark <path>`, `--report <file>`, `--apply <path>`) are for development/troubleshooting.

> The game must be closed; on access errors, run the tool as administrator.

## Building

### Prerequisites
- Visual Studio 2022 with the "Desktop development with C++" workload (`v143` toolset)
- Windows 10 SDK (for `d3d11`, `dwmapi`, `comdlg32`)
- No separate ImGui install needed; it ships in `third_party/imgui/`.

### Configuration
- Platform: **Win32 (x86)**, `Debug` and `Release` configurations
- Compiled with `/utf-8`; linked libraries: `d3d11.lib; dwmapi.lib; comdlg32.lib`
- Project include paths: `include/`, `resources/`, `third_party/`, and `third_party/imgui/`

### Steps
From Visual Studio: open `speedo_setup.vcxproj` and Build, or:

```bat
msbuild speedo_setup.vcxproj /p:Configuration=Release /p:Platform=Win32
```

Output: `Release\speedo_setup.exe`. The `Release\`, `Debug\`, `obj\`, and `.vs\` folders are build artifacts and ignored by git.

`DialsInfo.gfx` and `ark_paths.txt` are embedded into the exe via `resources/speedo_setup.rc`; the final exe is self-contained.

## License

See the [`LICENSE`](LICENSE) file. Dear ImGui is under its own license in `third_party/imgui/LICENSE.txt`.
