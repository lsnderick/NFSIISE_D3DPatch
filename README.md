# Need for Speed II SE Direct3D Patcher

Play the USA version of *Need for Speed II Special Edition* on a vintage Windows PC with a Direct3D graphics card. The patcher reads your original `NFS2SEA.EXE` and creates a separate `NFS2SED3D.EXE` with a built-in Direct3D 5 renderer. The new executable uses the cars, tracks, menus, music and save files from your installation.

## Requirements and supported discs

Install the **USA version only**. The patch was tested with game files corresponding to both Redump entries below. Both contain the same supported hardware-accelerated executable.

| Tested disc | Language | Redump |
| --- | --- | --- |
| Original release, catalogued as USA, China | English, Spanish | [47221](https://redump.info/disc/47221) |
| USA rerelease | English, Spanish | [16559](https://redump.info/disc/16559) |

The game targets Pentium-class PCs running Windows 95, 98 or XP with DirectX 5 or later and a hardware Direct3D driver. The driver must support a 16-bit fullscreen display and a 16-bit depth buffer. Available video memory and driver support determine which resolutions are practical.

## Installation

1. Download the ZIP from [Releases](https://github.com/lsnderick/NFSIISE_D3DPatch/releases/latest) and extract `NFSIISE_D3D_Patcher.exe`.
2. Run the patcher, click **Browse**, and select the writable game folder containing your original `NFS2SEA.EXE`.
3. Click **Generate**. The patcher verifies the original and writes `NFS2SED3D.EXE` and `NFS2SED3D.INI` beside it.
4. Insert the game CD and launch `NFS2SED3D.EXE`. If you use a shortcut, set its working directory to the game folder.
5. Choose a fullscreen resolution and click **Play** or press **Enter**. Click **Cancel** or press **Esc** to exit.

**Upgrading from an earlier version** — Rename your existing `NFS2SED3D.EXE`, then run the new patcher and click **Generate** in the same game folder. The patcher keeps your existing `NFS2SED3D.INI`.

To return to the original renderer, launch the original EXE. To remove the patch, delete the generated EXE and INI.

## Features and settings

- Native Direct3D 5 rendering for races and menus, with hardware texture mapping, depth buffering and fog.
- Choose 640×480, 800×600, 1024×768, 1280×960 or 1600×1200 when the game starts. The game remembers your choice in `NFS2SED3D.INI` as `Width` under `[Display]` and selects it the next time you play.
- Fourteen in-game brightness levels using the display driver's gamma controls where available.
- A rotating track map that scales with the resolution, and support for saving settings and lap records on drives with more than 2 GiB free.

The default is 640×480. If a higher mode fails to open, the game retries at 640×480. Higher resolutions use more video memory. Menus and videos retain their original source detail.

## Building from source

On a development machine, install Python 3 and Zig 0.13.0. From the repository root, run the following with your own supported retail executable.

```sh
python -m pip install pefile==2024.8.26
python tools/build_patcher.py /path/to/NFS2SEA.EXE --zig zig
```

The distributable is `build/NFSIISE_D3D_Patcher.zip`. It contains the standalone Win32 patcher. The patcher reconstructs the Direct3D executable locally from the verified original.

## License

The project's original patcher, renderer and build tools use the [MIT License](LICENSE). The game, its artwork (including the supplied game icon) and trademarks belong to their respective owners and are outside that license. A supported copy of the game is required.
