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
#define TMU_BYTES (2u * 1024u * 1024u)

typedef struct {
    float x, y, unusedZ, r, g, b, ooz, a, oow, sow, tow;
} GameVertex;
typedef struct {
    int smallLod, largeLod, aspect, format;
    const void *data;
} TexInfo;
typedef struct {
    int size;
    void *pixels;
    int pitch, format, origin;
} LfbInfo;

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
    float scaleX, scaleY, uvScaleX, uvScaleY;
    RECT clip;
    BOOL inScene, textured, usingFront;
    int depthMode, bias, fogMode;
    DWORD key;
} Renderer;
extern Renderer r;

void flush(void);
void end_scene(void);
void reset_states(void);
void state(D3DRENDERSTATETYPE which, DWORD value);
extern BOOL textureDirty;
void texture_bind(void);
void texture_formats(void);
void texture_cleanup(void);
void texture_lost(void);
void framebuffer_cleanup(void);
void diag(const char *operation, HRESULT result);
void *memcpy(void *, const void *, size_t);
void *memset(void *, int, size_t);
int memcmp(const void *, const void *, size_t);
void *alloc_bytes(size_t size);
void free_bytes(void *ptr);
float pow2f_x87(float x);
void restore_gamma(void);
void API grSstWinClose(void);
void API grClipWindow(DWORD x, DWORD y, DWORD right, DWORD bottom);
void API grBufferClear(DWORD color, DWORD alpha, DWORD depth);
#endif
