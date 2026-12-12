#ifndef NFS_RENDERER_H
#define NFS_RENDERER_H
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#include <stdint.h>
#include <stddef.h>

#define API __stdcall
#define DROP(p) do { if (p) { (p)->lpVtbl->Release(p); (p) = NULL; } } while (0)
typedef struct Texture Texture;
typedef struct {
    void *pixels;
    int pitch, format;
    DWORD buffer;
} GameLock;

typedef struct {
    HWND window;
    IDirectDraw2 *dd;
    IDirectDrawSurface *front, *back, *depth;
    IDirect3D2 *d3d;
    IDirect3DDevice2 *device;
    IDirect3DViewport2 *viewport;
    D3DDEVICEDESC caps;
    DDPIXELFORMAT screen;
    DWORD width, height, logicalWidth, logicalHeight;
    float scaleX, scaleY, uvScaleX, uvScaleY, nativeU, nativeV;
    RECT clip;
    BOOL inScene, textured, usingFront, noIndexed;
    int depthMode, bias, fogMode;
    DWORD key, clearColor, clearDepth, buffer;
} Renderer;
extern Renderer r;

void flush(void);
void end_scene(void);
void reset_states(void);
void state(D3DRENDERSTATETYPE which, DWORD value);
BOOL culls_clockwise(void);
BOOL rejects_zero_alpha(void);
BOOL key_disabled(void);
BOOL bind_texture_handle(D3DTEXTUREHANDLE handle);
extern BOOL textureDirty, blankTexture, textureUnavailable, retryTexture, clampPending;
void texture_bind(void);
BOOL select_track_logo(Texture *logo);
enum { MENU_TILE=32, MENU_CELL=MENU_TILE+2, MENU_PAGE=256, MENU_INSET=2,
       MENU_ACROSS=(MENU_PAGE-1)/MENU_CELL, MENU_ROWS=5 };
BOOL select_menu_page(const WORD *pixels, unsigned columns);
BOOL menu_clamped(void);
void texture_formats(void);
void texture_cleanup(void);
void texture_lost(void);
BOOL framebuffer_start(void);
void framebuffer_cleanup(void);
void *memcpy(void *, const void *, size_t);
void *memset(void *, int, size_t);
int memcmp(const void *, const void *, size_t);
void *alloc_bytes(size_t size);
void *alloc_pixels(size_t size);
void free_bytes(void *ptr);
float pow2f_x87(float x);
void restore_gamma(void);
void API engineClip(DWORD x, DWORD y, DWORD right, DWORD bottom);
int API engineBuffer(unsigned buffer);
int API engineShutdown(void);
int API engineState(unsigned setting, DWORD value);
int API engineSelectTexture(Texture *texture);
int API engineResetTextures(void);
void API effectAlpha(void);
void API effectAdd(void);
void API effectDarken(void);
void API effectKeyEnabled(BOOL enabled);
void API effectFogColor(DWORD color);
void texture_address(DWORD u, DWORD v);
void set_gamma(float gamma);
#endif
