# Need for Speed II SE – Direct3D 5

`NFS2SED3D.EXE` adds native Direct3D 5 rendering to the Windows version of *Need for Speed II Special Edition*. It runs alongside the original executable and uses the cars, tracks, menus and sound from your installation. The renderer is built into the EXE.

## Installation

1. Install a supported edition of *Need for Speed II Special Edition*.
2. Extract and run `NFSIISE_D3D_Patcher.exe`. Click **Browse** and select the game folder containing your original `NFS2SEA.EXE`, or type the folder path.
3. Click **Generate**. The patcher verifies the original and creates `NFS2SED3D.EXE` and `NFS2SED3D.INI` alongside it. Your original executable stays available.
4. Insert the game CD and run `NFS2SED3D.EXE`. If you create a shortcut, set its working directory to the game folder.

The patcher keeps an existing `NFS2SED3D.INI`. Generating again recognizes an identical output EXE. If a different `NFS2SED3D.EXE` already exists, rename it before generating. The patcher requires write access to the selected folder.

In-game settings and track records use the game’s original save files. The Direct3D executable checks available disk space before saving, including on drives with more than 2 GiB free.

## Display settings

The default is 640×480. Set `Width` under `[Display]` in `NFS2SED3D.INI` and restart the game. The height follows the selected width.

| Width | Fullscreen resolution |
| ---: | --- |
| 640 | 640×480 |
| 800 | 800×600 |
| 1024 | 1024×768 |
| 1280 | 1280×960 |
| 1600 | 1600×1200 |

The card and driver must support the selected 16-bit display mode and a 16-bit depth buffer. If opening a higher mode fails, the renderer retries at 640×480. The two color buffers and depth buffer alone need about 1.76 MiB at 640×480 and 10.99 MiB at 1600×1200, before textures and driver overhead. The rotating track map scales its line width with the selected resolution. Some menus and videos use fixed-resolution source images.

If graphics initialization fails, the error dialog shows the operation and the error code.

Brightness has 14 settings. An arrow-key tap moves one level. The renderer uses the fullscreen driver's gamma control when available, with a Windows gamma-ramp fallback. The curves are calculated at build time. The renderer updates the driver when the level changes and restores the saved desktop ramp when the display closes.

## Compatibility

| Source executable | Supported edition |
| --- | --- |
| `NFS2SEA.EXE` | Original USA/China release, English/Spanish |
| `NFS2SEA.EXE` | USA rerelease, English/Spanish |

Both editions use the same hardware-accelerated executable. The build tool verifies its SHA-256 digest before generating the Direct3D version.

The renderer targets a first-generation Pentium, Windows 95/98/XP and a Direct3D 5 hardware driver. It uses DirectDraw 2 and the DirectX 5 `IDirect3DDevice2` interface. Race performance, driver compatibility and operation within 16 MB of system RAM still need testing on vintage hardware.

## Rendering

The hardware renderer consumes the game’s own display, state, texture, framebuffer and geometry requests. It selects the Direct3D HAL on the default display adapter. Material effects select their Direct3D blend and addressing states directly. The game can lock the active surface directly when its logical resolution and RGB565 layout match the display. Scaled video modes and RGB555 displays use a logical RGB565 buffer for these locks.

The game submits its screen-space vertices directly to the built-in renderer. The renderer keeps the engine's packed vertex colors and prepares texture coordinates once for shared vertices inside the viewport. An unclipped quad uses four vertices and six 16-bit indices. Triangle fans and strips of six or more triangles, including quad strips, also share vertices through indices. At a viewport edge the renderer interpolates clipped vertices with perspective correction. Draws are batched in their original order. If a driver rejects an indexed draw, the renderer can submit the same triangles through `DrawPrimitive`.

Each draw uses up to one texture. The hardware driver controls how its physical texture units execute the draw. The renderer selects texture formats when opening the display and uploads the highest-detail texture level. Matching 16-bit textures go directly to the surface. On drivers that accept 8-bit paletted textures, eligible images keep their original indices and share a DirectDraw palette. RGB color keys, a changing palette or a driver limitation can require an RGB upload. A square-only device can also require an image to be resized during upload.

Blank 32×32 transparent menu tiles share one source image and one hardware texture. When the active alpha test would reject every pixel, the renderer skips the blank quad. The renderer retains up to 2 MiB of source image data in system memory for updates and recovery after surface loss. DirectDraw allocates the video surfaces independently. Fog uses the latest curve supplied by the game. On cards without vertex fog, the renderer blends fog into the vertex colors.

## Building from source

On a development computer, install Python 3, Zig 0.13.0 and the Python package `pefile`. Run the following commands from the repository root with your retail executable as input.

```sh
python -m pip install pefile==2024.8.26
python tools/build_patcher.py /path/to/NFS2SEA.EXE --zig zig
```

Distribute `build/NFSIISE_D3D_Patcher.zip`, which contains the standalone Win32 patcher. The retail executable is a local build input. The patcher includes the new renderer and the instructions for reconstructing the Direct3D version from the player's copy. Python, Zig and DirectX are only needed for their respective development or game-rendering tasks. The patcher itself uses the Windows 95 shell and standard Win32 APIs.

To generate an independent reference EXE on the development computer, run the following commands after building the patcher. Choose a fresh output path.

```sh
python tools/make_exe.py /path/to/NFS2SEA.EXE build/NFS2SED3D.EXE
python tests/check_image.py /path/to/NFS2SEA.EXE build/NFS2SED3D.EXE
```

For the optional rendering tests, install the Python package `unicorn` on the development computer. Run `python tests/check_blank_tiles.py` to check texture sharing and updates. Run `python tests/check_track_info.py build/NFS2SED3D.EXE` to check the selected track's logo on entry and track changes, the shading across all 24 fade frames, and the return to Location.

### NFS III renderer reference

The NFS III `D3DA.DLL` quad routine (RVA `0x4980`) stores four vertices and six indices. Its texture allocator looks up a driver format by source format, and its upload routine supports DirectDraw palettes. Its triangle-fan routine (RVA `0x1414`) builds 16-bit indices and submits a triangle list to `IDirect3DDevice2::DrawIndexedPrimitive`. NFS II's built-in renderer uses this technique with its own vertex format, clipping and material states. For example, an unclipped strip of 64 triangles needs 66 transformed vertices and 192 indices, totaling 2,496 bytes of submitted geometry. Expanding the same strip to 192 vertices takes 6,144 bytes. The frame-rate impact depends on the card, driver and scene.
