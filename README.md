# Need for Speed II SE – Direct3D 5

This project adds a Direct3D hardware renderer to the Windows version of *Need for Speed II Special Edition*. The game runs from a separate executable, `NFS2D3D.EXE`. It uses the track, car, menu and sound files from an existing installation.

## Installation

1. Install the US edition of Need for Speed II SE and insert the game CD.
2. Extract `NFS2D3D.EXE`, `NFS2D3D.DLL` and `NFS2D3D.INI` into the installation folder alongside `NFS2SEA.EXE` and `INSTALL.WIN`.
3. Run `NFS2D3D.EXE` from that folder. If you create a shortcut, set its working directory to the game folder.

The original shortcuts still start the original game. To remove the Direct3D build, delete the three added files.

## Display settings

The default is 640×480. Edit `Width` under `[Display]` in `NFS2D3D.INI` and restart the game. The height follows the selected width.

| Width | Fullscreen resolution |
| ---: | --- |
| 640 | 640×480 |
| 800 | 800×600 |
| 1024 | 1024×768 |
| 1280 | 1280×960 |
| 1600 | 1600×1200 |

The card and driver must support the selected 16-bit display mode, color buffers and 16-bit depth buffer. If the requested mode cannot be created, the renderer retries at 640×480. Higher resolutions consume more video memory. For example, the two color buffers and the depth buffer alone need about 1.76 MiB at 640×480 and 10.99 MiB at 1600×1200, before textures and driver overhead. Some menus and videos originate as fixed-resolution images.

## Compatibility

| Source executable | US edition |
| --- | --- |
| `NFS2SEA.EXE` | Original USA/China release, English/Spanish |
| `NFS2SEA.EXE` | USA rerelease, English/Spanish |

Both releases use the same hardware-accelerated executable. The build tool verifies its SHA-256 signature before generating a Direct3D copy.

The renderer targets a first-generation Pentium and the Win32 interfaces available with Windows 95 and DirectX 5. It uses DirectDraw 2, Direct3D 2 (the DirectX 5 interface), one texture unit and 16-bit rendering. Windows 95/98/XP driver compatibility, frame rate and operation within the original 16 MB system RAM requirement still need physical hardware testing. This is an experimental build. Pixel readback tests in an emulated Direct3D HAL passed at all five resolutions for overlapping triangles, texture upload, 2D framebuffer access and display flipping. The opening sequence displayed with the US rerelease CD data. Menu navigation and a playable race still need verification.

If initialization fails, the error dialog identifies the failed operation. `NFS2D3D.LOG` in the working directory records the graphics operation and error code, including when a higher display mode fails before the 640×480 fallback.

## Building

On a development computer, use Python 3 and Zig 0.13.0. From the repository root, run

```sh
python tools/build.py --zig zig
python tools/make_exe.py /path/to/NFS2SEA.EXE build/NFS2D3D.EXE
```

Copy both files from `build` and the supplied INI into the game folder. The executable generator requires a new output filename and preserves its input. The repository contains the renderer and the generator. The retail game files belong to their respective rights holders.

## How it works

The retail executable resolves its hardware-rendering functions dynamically. Three renderer-library name references direct the generated executable to `NFS2D3D.DLL`. The DLL implements the game's rendering calls using Direct3D 5. It submits transformed triangles in batches, uploads textures in a driver-supported format, and translates the game's framebuffer accesses for the selected display size. Only the highest-detail texture level is uploaded. On hardware without vertex fog support, fog color is approximated in the vertex colors.
