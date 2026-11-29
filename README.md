# Need for Speed II SE – Direct3D 5

`NFS2D3D.EXE` adds native Direct3D 5 rendering to the Windows version of *Need for Speed II Special Edition*. It runs alongside the original executable and uses the cars, tracks, menus and sound from your installation. The renderer is built into the EXE.

## Installation

1. Install a supported edition of the game and insert its CD.
2. Extract `NFS2D3D.EXE` into the game folder alongside `NFS2SEA.EXE` and `INSTALL.WIN`. If you want to select a resolution, also copy `NFS2D3D.INI`. You can keep the INI from an earlier build.
3. Start `NFS2D3D.EXE`. If you create a shortcut, set its working directory to the game folder.

If you are upgrading from the DLL-based test build, the new EXE can run with `NFS2D3D.DLL` removed. To keep both builds for comparison, rename the older EXE before extracting the new one and keep its DLL. The original shortcuts still start the original game.

## Display settings

The default is 640×480. Set `Width` under `[Display]` in `NFS2D3D.INI` and restart the game. The height follows the selected width.

| Width | Fullscreen resolution |
| ---: | --- |
| 640 | 640×480 |
| 800 | 800×600 |
| 1024 | 1024×768 |
| 1280 | 1280×960 |
| 1600 | 1600×1200 |

The card and driver must support the selected 16-bit display mode and a 16-bit depth buffer. If opening a higher mode fails, the renderer retries at 640×480. The two color buffers and depth buffer alone need about 1.76 MiB at 640×480 and 10.99 MiB at 1600×1200, before textures and driver overhead. Some menus and videos use fixed-resolution source images.

If graphics initialization fails, the error dialog identifies the operation. `NFS2D3D.LOG` in the working directory records the graphics error code, including a higher-mode failure before a successful 640×480 fallback.

Brightness has 14 settings. An arrow-key tap moves one level. The renderer uses the fullscreen driver's gamma control when available, with a Windows gamma-ramp fallback. The curves are calculated at build time. The renderer updates the driver when the level changes and restores the saved desktop ramp when the display closes.

If the game closes unexpectedly, check `NFS2D3D.LOG` in the game folder. When a fault reaches the game's exception filter, the log includes the exception code, fault address and executable base.

## Compatibility

| Source executable | Supported edition |
| --- | --- |
| `NFS2SEA.EXE` | Original USA/China release, English/Spanish |
| `NFS2SEA.EXE` | USA rerelease, English/Spanish |

Both editions use the same hardware-accelerated executable. The build tool verifies its SHA-256 digest before generating the Direct3D version.

The renderer targets a first-generation Pentium, Windows 95/98/XP and a Direct3D 5 hardware driver. It uses DirectDraw 2 and the DirectX 5 `IDirect3DDevice2` interface. Race performance, driver compatibility and operation within 16 MB of system RAM still need testing on vintage hardware.

## Rendering

The hardware renderer consumes the game’s own display, state, texture, framebuffer and geometry requests. It selects the Direct3D HAL on the default display adapter. Material effects select their Direct3D blend and addressing states directly. Textures have per-image handles, and framebuffer locks return the game’s pixel pointer and pitch directly from the active surface when its format and size match.

The game submits its screen-space vertices directly to the built-in renderer. The renderer keeps the engine's packed vertex colors and prepares texture coordinates once for shared vertices inside the viewport. Triangle fans and strips of six or more triangles, including quad strips, can share vertices through 16-bit indices. At a viewport edge the renderer interpolates clipped vertices with perspective correction. Draws are batched in their original order. If a driver rejects an indexed draw, the renderer can submit the same triangles through `DrawPrimitive`.

Each draw uses up to one texture. The hardware driver controls how its physical texture units execute the draw. The renderer uploads the highest-detail texture level in a driver-supported format. The renderer retains up to 2 MiB of source image data in system memory for updates and recovery after surface loss. DirectDraw allocates the video surfaces independently. Fog uses the latest curve supplied by the game. On cards without vertex fog, the renderer blends fog into the vertex colors.

## Building from source

On a development computer, install Python 3, Zig 0.13.0 and the Python package `pefile`. Run the following commands from the repository root with your retail executable as input.

```sh
python -m pip install pefile==2024.8.26
python tools/build.py --zig zig
python tools/make_exe.py /path/to/NFS2SEA.EXE build/NFS2D3D.EXE
python tests/check_image.py /path/to/NFS2SEA.EXE build/NFS2D3D.EXE
```

The generator writes to a new output file. Choose an unused output filename for subsequent builds. Copy the generated EXE and optional INI to the game folder. The intermediate renderer image is needed only on the development computer. The retail game files belong to their respective rights holders.

### NFS III renderer reference

The NFS III `D3DA.DLL` triangle-fan routine (RVA `0x1414`) builds 16-bit indices and submits a triangle list to `IDirect3DDevice2::DrawIndexedPrimitive`. NFS II's built-in renderer uses this technique with its own vertex format, clipping and material states. For example, an unclipped strip of 64 triangles needs 66 transformed vertices and 192 indices, totaling 2,496 bytes of submitted geometry. Expanding the same strip to 192 vertices takes 6,144 bytes. The frame-rate impact depends on the card, driver and scene.
