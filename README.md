# Need for Speed II SE Direct3D Patcher

[Download v1.3](https://github.com/lsnderick/NFSIISE_D3DPatch/releases/download/v1.3/NFSIISE_D3D_Patcher_v1.3.zip) · [Installation](#installation) · [Display settings](#display-settings) · [Upgrading](#upgrading) · [Troubleshooting](#troubleshooting)

The Direct3D Patcher adds native Direct3D 5 support to the **USA edition of Need for Speed II Special Edition**. It creates a separate game executable, `NFS2SED3D.EXE`, that uses your Direct3D graphics card to render menus and races. You can select a fullscreen resolution each time you start the game.

To create the new executable, the patcher needs **`NFS2SEA.EXE`, the original 3Dfx Glide version of the game**. You can run the Direct3D version without a 3Dfx card, Glide drivers or a Glide wrapper.

> **If your game folder contains only `NFS2SEN.EXE`**, Setup installed the software-rendered version. You can [copy the Glide executable from your game CD](#copy-the-glide-executable-from-the-cd) without reinstalling the game.

## Features

- Hardware-accelerated texture mapping, depth buffering and fog using Direct3D 5.
- Seven 4:3 fullscreen resolutions from 640 × 480 to 2048 × 1536.
- Fourteen brightness levels on systems with driver support for gamma adjustment.
- Improved depth accuracy for road markings, signs and other closely spaced surfaces.
- Steadier replay camera views as the camera tracks the car and changes its zoom.
- Support for saving game settings and lap records on drives with more than 2 GiB of free space.
- An optional [Windows XP Fix](#windows-xp-fix) that can reduce audio crackling, though occasional crackling may remain.

## Requirements and supported discs

### System requirements

- A Pentium-class PC running Windows 95, Windows 98 or Windows XP
- DirectX 5 or later
- A Direct3D graphics card and hardware driver that support a 16-bit fullscreen display mode and a 16-bit depth buffer
- An installed copy of the game, the original game CD and write access to the game folder

### Supported editions

The patcher supports **only the USA release of Need for Speed II Special Edition**. Both discs listed below contain the same supported `NFS2SEA.EXE`. The patcher was tested with game files matching these Redump entries.

| Disc | Languages | Redump entry |
| --- | --- | --- |
| Original release, listed as USA, China | English and Spanish | [47221](https://redump.info/disc/47221) |
| USA rerelease | English and Spanish | [16559](https://redump.info/disc/16559) |

The download contains the standalone Win32 patcher. Your game installation supplies the cars, tracks, menus, music and other game files. The original and Direct3D versions share your saved games and records.

## Installation

### Locate the game folder

If the game is already installed, close it and open its folder in Windows Explorer. The default folder on drive C is `C:\Program Files\Electronic Arts\Need For Speed II SE`. If you chose another location, right-click the game's shortcut, select **Properties** and check the **Target** field on the **Shortcut** tab.

For a new installation, insert the game CD and follow the installation prompts. If the CD menu does not open automatically, open **My Computer**, right-click the CD drive, choose **Open** and double-click `AUTORUN.EXE`. When Setup finishes, open the folder where you installed the game.

Check the last letter of each program name. Windows may hide the `.EXE` extension.

| File in the game folder | Purpose |
| --- | --- |
| `NFS2SEA.EXE` | Original 3Dfx Glide version. The patcher reads this file to build the Direct3D version. |
| `NFS2SEN.EXE` | Original software version. Renaming it to `NFS2SEA.EXE` will fail the patcher's file check. |
| `NFS2SED3D.EXE` | Direct3D version created by the patcher. If you already have this file, follow [Upgrading](#upgrading). |

If you already have the original `NFS2SEA.EXE` on your hard drive, continue to [Generate the Direct3D version](#generate-the-direct3d-version).

### Copy the Glide executable from the CD

The original installer checks for 3Dfx hardware. It can skip the Glide executable if it does not detect a supported card. This can happen even with some later 3Dfx cards, including the Voodoo2.

1. Insert the *Need for Speed II SE* CD. Close the game menu if it opens.
2. Open **My Computer**, right-click the CD drive and choose **Open**.
3. Locate `NFS2SEA.EXE` in the first window that opens, alongside `AUTORUN.EXE`. For example, if your CD drive is **D**, the file is `D:\NFS2SEA.EXE`. If extensions are hidden, select **NFS2SEA** with the file type **Application**. The similarly named `NFS2SEA.ICO` is the game icon.
4. Right-click the application and select **Copy**.
5. Open the installed game folder on your hard drive and select **Edit → Paste**. If `NFS2SEN.EXE` is already present, you should now see both programs side by side.

You only need to copy the Glide executable. You can proceed directly to the patcher without running the Glide version.

### Generate the Direct3D version

1. Open the [latest release](https://github.com/lsnderick/NFSIISE_D3DPatch/releases/latest). Under **Assets**, download the ZIP whose name starts with `NFSIISE_D3D_Patcher`.
2. Extract `NFSIISE_D3D_Patcher.exe` from the ZIP and run it.
3. Click **Browse** and select the installed game folder on your hard drive. You can also type the folder path in the **Game folder containing NFS2SEA.EXE** box.
4. If you hear crackling on Windows XP, select [Windows XP Fix](#windows-xp-fix). Leave it unchecked on Windows 95 and 98.
5. Click **Generate**. The patcher verifies the original Glide file, creates the Direct3D executable and checks the result. It creates a settings file if one is needed.
6. When the patcher confirms that the game is ready, click **OK**. The patcher closes.

Your original executables stay in place. The following files are now ready to use.

| File | Purpose |
| --- | --- |
| `NFS2SED3D.EXE` | Starts the game with the built-in Direct3D renderer. |
| `NFS2SED3D.INI` | Stores the resolution selected at startup. |

### Windows XP Fix

The **Windows XP Fix** can reduce audio crackling on Windows XP, but you may still hear it occasionally. The checkbox is off by default. Leave it unchecked if the audio already sounds clear.

With the fix enabled, the game runs on one logical processor and sees a page file of at most 400 MiB. These changes apply only to the game. The patcher leaves your Windows settings unchanged and requires no external compatibility tools.

The patcher saves this choice in `NFS2SED3D.EXE`. To turn the fix on or off later, follow [Upgrading](#upgrading) and choose the setting before you click **Generate**. You can keep your existing `NFS2SED3D.INI`.

**If the audio still crackles**, close the game, note the current hardware acceleration setting for your sound card in Windows XP, then turn it off and restart the game. On one Windows XP test PC, this eliminated the crackling completely, though the sound may have been slightly delayed. This setting can affect other applications, so restore the original setting if needed.

## Starting the game

1. Insert the game CD.
2. Open the game folder and double-click **`NFS2SED3D.EXE`**.
3. Choose a **Screen resolution**. For the first run, start with **640 × 480** to check that the game displays correctly.
4. Click **Play** or press **Enter**. To close the dialog without saving a change, click **Cancel** or press **Esc**.

Use `NFS2SED3D.EXE` each time you play. You only need to run the patcher again to upgrade or recreate the Direct3D files.

To create a desktop shortcut, right-click `NFS2SED3D.EXE` and select **Create Shortcut**. Move the shortcut to the desktop. In its **Properties**, check that **Target** points to `NFS2SED3D.EXE` and **Start in** contains the game folder.

## Display settings

### Resolution

The startup dialog opens with your last selection. Click **Play** to save the new setting. The game records the width in the `[Display]` section of `NFS2SED3D.INI` and calculates the height automatically. To set the resolution manually, close the game, open the INI file in Notepad and replace the `Width` line with one of the entries below.

| Fullscreen resolution | INI setting |
| --- | --- |
| 640 × 480 (default) | `Width=640` |
| 800 × 600 | `Width=800` |
| 1024 × 768 | `Width=1024` |
| 1152 × 864 | `Width=1152` |
| 1280 × 960 | `Width=1280` |
| 1600 × 1200 | `Width=1600` |
| 2048 × 1536 | `Width=2048` |

Higher resolutions increase detail in 3D scenes and require more video memory. Menus and videos retain their original level of detail. The list shows all seven choices. Your graphics card, driver and monitor determine which modes you can use. If the game cannot open a higher mode, it tries **640 × 480** for that session.

### Brightness

During a race, press **F10** to cycle through the fourteen brightness levels. Press **Shift + F10** to cycle in the opposite direction. The visible effect depends on the display driver's support for gamma adjustment.

## Upgrading

1. Close the game. In the game folder, rename the existing `NFS2SED3D.EXE` to a backup name such as `NFS2SED3D-old.EXE`.
2. Keep the original `NFS2SEA.EXE` and your existing `NFS2SED3D.INI` in the folder.
3. Download and extract the [latest patcher](https://github.com/lsnderick/NFSIISE_D3DPatch/releases/latest). Run it, click **Browse** and select the same game folder. If you use **Windows XP Fix**, check it again before you click **Generate**.
4. Start the new `NFS2SED3D.EXE`. Your previous resolution will be selected.

## Troubleshooting

| Symptom | What to do |
| --- | --- |
| The patcher cannot find `NFS2SEA.EXE`. | Check the selected folder. If it contains only the software version, [copy the Glide executable from the CD](#copy-the-glide-executable-from-the-cd). |
| The patcher reports an unsupported file. | Check the [supported editions](#supported-editions). Back up any modified executable and copy a fresh `NFS2SEA.EXE` from the supported CD. |
| A different `NFS2SED3D.EXE` already exists. | Follow [Upgrading](#upgrading) to keep a backup before generating the new version. |
| The patcher cannot create a file or the game cannot save the resolution. | Check that you selected the installation on the hard drive and can write to that folder. If only the INI file is missing, click **Generate** again after correcting the folder permissions. |
| The original game starts without the resolution dialog. | Open `NFS2SED3D.EXE` directly and check the **Target** field of your shortcut. |
| Audio crackles on Windows XP. | Try the [Windows XP Fix](#windows-xp-fix) first. If crackling persists, try disabling hardware acceleration for your sound card as described above. |
| The game starts at 640 × 480 after you select a higher resolution. | Select a lower resolution at the next launch. Check which 16-bit fullscreen modes your graphics driver supports. |
| The game cannot open the display even at 640 × 480. | Check that DirectX 5 or later and the hardware driver for your graphics card are installed. The driver must support a 16-bit depth buffer. |

## Switching back or removing the patch

To play the original game, start `NFS2SEN.EXE` for software rendering or `NFS2SEA.EXE` on a system with Glide support.

To remove the Direct3D version, close the game and delete `NFS2SED3D.EXE`, `NFS2SED3D.INI` and any Direct3D shortcut you created. Keep the original game files and your saved games.

## Building from source

The downloadable patcher is ready to run. To compile it yourself, install **Python 3** and **Zig 0.13.0** on a development machine. Make sure the `zig` command is available in your terminal.

From the repository root, run the following commands. Replace `/path/to/NFS2SEA.EXE` with the path to the original Glide executable from a supported disc.

```sh
python -m pip install pefile==2024.8.26
python tools/build_patcher.py /path/to/NFS2SEA.EXE --zig zig
```

To reproduce a published release, check out its matching release tag first. Then use `python tools/build_patcher.py --from-release` for the second command. This build verifies the renderer and patcher against the checksums in `release/manifest.json`.

Both methods produce `build/NFSIISE_D3D_Patcher.zip`. The ZIP contains only the standalone patcher. Each player uses their own verified copy of the game to generate the Direct3D executable locally.

## License

The [MIT License](LICENSE) covers the original patcher, renderer and build tools developed for this project.

The game, its artwork (including the supplied game icon) and its trademarks belong to their respective owners and fall outside the MIT License. A supported copy of the game is required.
