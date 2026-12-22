This standalone patcher adds native Direct3D 5 rendering to the USA edition of *Need for Speed II Special Edition* on Windows 95, 98 and XP. Choose from seven fullscreen resolutions up to 2048 × 1536.

## What's new in v1.4

- The generated game no longer changes 3Dfx driver settings at startup. It also removes obsolete Glide error messages and the unused PowerVR renderer.
- The renderer reuses vertices when clipping polygons at the edges of the screen and groups more triangles into each Direct3D draw call.
- The renderer skips redundant tile uploads and reduces the work needed to convert textures and scale the screen. The patch keeps the existing texture quality, filtering and depth precision.

## Installation

Extract `NFSIISE_D3D_Patcher_v1.4.zip` and run `NFSIISE_D3D_Patcher.exe`. Select the folder containing the original `NFS2SEA.EXE` and click **Generate**. Launch `NFS2SED3D.EXE` to choose a resolution and play.

**Upgrading from an earlier version?** Rename your existing `NFS2SED3D.EXE` before generating the new one. Keep `NFS2SED3D.INI` to preserve your resolution setting.

**Windows XP audio** — If you hear crackling, select **Windows XP Fix** before clicking **Generate**. It can reduce crackling, though some may remain. [Disabling sound hardware acceleration](https://github.com/lsnderick/NFSIISE_D3DPatch#windows-xp-fix) may help, but can introduce a slight audio delay. Leave the checkbox unchecked on Windows 95 and 98.

[Installation guide](https://github.com/lsnderick/NFSIISE_D3DPatch#installation) · [Copy the original executable from the CD](https://github.com/lsnderick/NFSIISE_D3DPatch#copy-the-glide-executable-from-the-cd)
