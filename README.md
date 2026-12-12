# Need for Speed II SE Direct3D Patcher

Play the **USA edition of Need for Speed II Special Edition** on a Windows 95, 98 or XP PC with a Direct3D graphics card. This standalone Win32 patcher creates a separate game executable with a built-in Direct3D 5 renderer for both menus and races.

The patcher verifies your original `NFS2SEA.EXE` and uses it to build `NFS2SED3D.EXE` in the same folder. Both executables use the cars, tracks, menus, music and save files from your installation. You can launch either version at any time.

[Download the latest patcher](https://github.com/lsnderick/NFSIISE_D3DPatch/releases/latest) · [Installation](#installation) · [Upgrading](#upgrading) · [Display settings](#display-settings)

## Features

- Native Direct3D 5 rendering with hardware texture mapping, depth buffering and fog.
- Five fullscreen resolutions from 640×480 to 1600×1200, with a rotating track map that scales to match.
- Fourteen in-game brightness levels using the display driver's gamma controls where available.
- Support for saving game settings and lap records on drives with more than 2 GiB of free space.

## Requirements and supported discs

The patch supports **only the USA version** of the game. It was tested with game files matching both Redump entries below. Both discs contain the same supported hardware-accelerated `NFS2SEA.EXE`.

| Disc | Languages | Redump entry |
| --- | --- | --- |
| Original release, listed by Redump as USA, China | English and Spanish | [47221](https://redump.info/disc/47221) |
| USA rerelease | English and Spanish | [16559](https://redump.info/disc/16559) |

### System requirements

- Pentium-class PC running Windows 95, 98 or XP
- DirectX 5 or later
- Direct3D graphics card with a hardware driver that supports a 16-bit fullscreen display mode and a 16-bit depth buffer

## Installation

1. Install the game and locate the folder containing the original `NFS2SEA.EXE`. You need write access to this folder.
2. Download the ZIP from the [latest release](https://github.com/lsnderick/NFSIISE_D3DPatch/releases/latest) and extract `NFSIISE_D3D_Patcher.exe`.
3. Run `NFSIISE_D3D_Patcher.exe`, click **Browse**, and select the game folder.
4. Click **Generate**. The patcher verifies the original executable and creates `NFS2SED3D.EXE` and its settings file, `NFS2SED3D.INI`.
5. Insert the game CD and run `NFS2SED3D.EXE`. Choose a resolution, then click **Play** or press **Enter**.

If you create a shortcut, point it to `NFS2SED3D.EXE` and set **Start in** to the game folder.

## Upgrading

1. Rename the existing `NFS2SED3D.EXE` so you can keep it as a backup. Leave `NFS2SEA.EXE` and `NFS2SED3D.INI` in the game folder.
2. Extract and run the latest patcher. Click **Browse**, select the same game folder, and click **Generate**.
3. Launch the new `NFS2SED3D.EXE`. The patcher preserves your existing INI settings.

## Display settings

The resolution dialog opens each time you launch `NFS2SED3D.EXE`. Click **Play** to save your choice and start the game. Click **Cancel** or press **Esc** to exit without changing the saved resolution.

The game stores the selected width under `[Display]` in `NFS2SED3D.INI` and preselects that resolution the next time you play.

| Fullscreen resolution | INI setting |
| --- | --- |
| 640×480 (default) | `Width=640` |
| 800×600 | `Width=800` |
| 1024×768 | `Width=1024` |
| 1280×960 | `Width=1280` |
| 1600×1200 | `Width=1600` |

Higher resolutions require more video memory. The modes you can use depend on your graphics card and driver. If the game cannot open a higher resolution, it retries at 640×480. Menus and videos retain their original level of detail at every resolution.

## Switching back or removing the patch

- **Use the original renderer** by launching `NFS2SEA.EXE`.
- **Remove the patch** by deleting `NFS2SED3D.EXE` and `NFS2SED3D.INI` from the game folder.

## Building from source

To build the patcher on a development machine, install **Python 3** and **Zig 0.13.0**. Make sure the `zig` command is available in your terminal.

From the repository root, run the following commands. Replace `/path/to/NFS2SEA.EXE` with the path to your supported retail executable.

```sh
python -m pip install pefile==2024.8.26
python tools/build_patcher.py /path/to/NFS2SEA.EXE --zig zig
```

The build produces `build/NFSIISE_D3D_Patcher.zip`. The ZIP contains only the standalone Win32 patcher. Each player generates the Direct3D executable locally from their own verified copy of the game.

## License

The [MIT License](LICENSE) covers the original patcher, renderer and build tools developed for this project.

The game, its artwork (including the supplied game icon) and its trademarks belong to their respective owners and fall outside the MIT License. A supported copy of the game is required.
