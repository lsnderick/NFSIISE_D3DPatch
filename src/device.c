#define INITGUID
#include "renderer.h"

Renderer r;
static BOOL ownCoop, switchedMode;
static HWND temporaryWindow;
static DDSURFACEDESC previous;
static DWORD initialCoop;
static const char *stage;
static DWORD states[64];
static BYTE valid[64];
static const DWORD widths[] = {640,800,1024,1152,1280,1600,2048};
static DWORD displayWidth = 640;

void reset_states(void) { memset(valid, 0, sizeof(valid)); }

void state(D3DRENDERSTATETYPE which, DWORD value)
{
    if (!r.device || (valid[which] && states[which] == value)) return;
    flush();
    HRESULT hr = IDirect3DDevice2_SetRenderState(r.device, which, value);
    if (SUCCEEDED(hr)) {
        valid[which] = 1;
        states[which] = value;
    }
}

BOOL culls_clockwise(void)
{
    return valid[D3DRENDERSTATE_CULLMODE] && states[D3DRENDERSTATE_CULLMODE] == D3DCULL_CW;
}

BOOL key_disabled(void)
{
    return valid[D3DRENDERSTATE_COLORKEYENABLE] && !states[D3DRENDERSTATE_COLORKEYENABLE];
}

BOOL menu_clamped(void)
{
    if (clampPending) texture_address(D3DTADDRESS_CLAMP,D3DTADDRESS_CLAMP);
    if (r.caps.dpcTriCaps.dwTextureAddressCaps&D3DPTADDRESSCAPS_INDEPENDENTUV)
        return valid[D3DRENDERSTATE_TEXTUREADDRESSU] && valid[D3DRENDERSTATE_TEXTUREADDRESSV] &&
               states[D3DRENDERSTATE_TEXTUREADDRESSU]==D3DTADDRESS_CLAMP &&
               states[D3DRENDERSTATE_TEXTUREADDRESSV]==D3DTADDRESS_CLAMP;
    return valid[D3DRENDERSTATE_TEXTUREADDRESS] &&
           states[D3DRENDERSTATE_TEXTUREADDRESS]==D3DTADDRESS_CLAMP;
}

/* With this blend mode, a zero-alpha texel produces zero fragment alpha.
   Only discard geometry when the driver accepted the corresponding states. */
BOOL rejects_zero_alpha(void)
{
    return (r.caps.dpcTriCaps.dwAlphaCmpCaps & D3DPCMPCAPS_GREATER) &&
           valid[D3DRENDERSTATE_ALPHATESTENABLE] && states[D3DRENDERSTATE_ALPHATESTENABLE] &&
           valid[D3DRENDERSTATE_ALPHAFUNC] && states[D3DRENDERSTATE_ALPHAFUNC]==D3DCMP_GREATER &&
           valid[D3DRENDERSTATE_TEXTUREMAPBLEND] && states[D3DRENDERSTATE_TEXTUREMAPBLEND]==D3DTBLEND_MODULATEALPHA;
}

BOOL bind_texture_handle(D3DTEXTUREHANDLE handle)
{
    state(D3DRENDERSTATE_TEXTUREHANDLE, handle);
    return valid[D3DRENDERSTATE_TEXTUREHANDLE] && states[D3DRENDERSTATE_TEXTUREHANDLE] == handle;
}

static BYTE *retail_image(void)
{
    BYTE *base=(BYTE *)GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS32 *nt=(void *)(base+((IMAGE_DOS_HEADER *)base)->e_lfanew);
    if (nt->FileHeader.TimeDateStamp==0x342709e1 && nt->OptionalHeader.AddressOfEntryPoint==0x9aa10)
        return base;
    return NULL;
}

static HRESULT direct_draw(void)
{
    /* The game can reserve exclusive mode on its window thread. Reuse its
       DirectDraw2 reference while it owns the cooperative level. */
    BYTE *base=retail_image();
    if (base) {
        IDirectDraw2 *existing = *(IDirectDraw2 **)(base + 0xd30a0);
        initialCoop = *(DWORD *)(base + 0xd3094);
        if (existing && (initialCoop & DDSCL_EXCLUSIVE)) {
            IDirectDraw2_AddRef(existing);
            r.dd = existing;
            return DD_OK;
        }
    }
    IDirectDraw *dd1 = NULL;
    stage = "DirectDrawCreate";
    HRESULT hr = DirectDrawCreate(NULL, &dd1, NULL);
    if (FAILED(hr)) return hr;
    stage = "DirectDraw2 interface";
    hr = IDirectDraw_QueryInterface(dd1, &IID_IDirectDraw2, (void **)&r.dd);
    DROP(dd1);
    if (FAILED(hr)) return hr;
    stage = "SetCooperativeLevel";
    hr = IDirectDraw2_SetCooperativeLevel(r.dd, r.window, DDSCL_FULLSCREEN | DDSCL_EXCLUSIVE);
    ownCoop = SUCCEEDED(hr);
    return hr;
}

#define TRY(label, expr) do { stage = (label); HRESULT h_ = (expr); if (FAILED(h_)) return h_; } while (0)

static HRESULT open_mode(HWND window, DWORD w, DWORD h, DWORD lw, DWORD lh)
{
    if (!window) {
        /* The display probe may run before the engine creates its window. */
        temporaryWindow=CreateWindowExA(0,"STATIC","NFS II SE Direct3D",WS_POPUP,
                                        0,0,w,h,NULL,NULL,GetModuleHandleA(NULL),NULL);
        if (!temporaryWindow) { stage="Create display window"; return E_FAIL; }
        ShowWindow(temporaryWindow,SW_SHOW);
        window=temporaryWindow;
    }
    r.window = window;
    r.width = w;
    r.height = h;
    r.logicalWidth = lw;
    r.logicalHeight = lh;
    r.scaleX = (float)w / lw;
    r.scaleY = (float)h / lh;
    r.uvScaleX = r.uvScaleY = 1.0f / 256.0f;
    r.nativeU = r.nativeV = 255.0f / 256.0f;
    TRY("DirectDraw cooperative level", direct_draw());
    previous.dwSize = sizeof(previous);
    TRY("GetDisplayMode", IDirectDraw2_GetDisplayMode(r.dd, &previous));
    TRY("Direct3D 5 interface", IDirectDraw2_QueryInterface(r.dd, &IID_IDirect3D2, (void **)&r.d3d));
    TRY("16-bit display mode", IDirectDraw2_SetDisplayMode(r.dd, w, h, 16, 0, 0));
    switchedMode = TRUE;

    DDSURFACEDESC d = {0};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
    d.dwBackBufferCount = 1;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_3DDEVICE | DDSCAPS_FLIP |
                       DDSCAPS_COMPLEX | DDSCAPS_VIDEOMEMORY;
    TRY("Primary flip chain", IDirectDraw2_CreateSurface(r.dd, &d, &r.front, NULL));
    DDSCAPS attached = {DDSCAPS_BACKBUFFER};
    TRY("Back buffer", IDirectDrawSurface_GetAttachedSurface(r.front, &attached, &r.back));
    DDSURFACEDESC back = {0};
    back.dwSize = sizeof(back);
    TRY("Back buffer dimensions", IDirectDrawSurface_GetSurfaceDesc(r.back, &back));
    r.screen = back.ddpfPixelFormat;
    if (back.dwWidth != w || back.dwHeight != h || r.screen.dwRGBBitCount != 16 ||
        !((r.screen.dwRBitMask == 0xf800 && r.screen.dwGBitMask == 0x7e0) ||
          (r.screen.dwRBitMask == 0x7c00 && r.screen.dwGBitMask == 0x3e0)) ||
        r.screen.dwBBitMask != 0x1f) {
        stage = "16-bit RGB back buffer";
        return DDERR_INVALIDMODE;
    }
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_ZBUFFERBITDEPTH;
    d.dwWidth = w;
    d.dwHeight = h;
    d.dwBackBufferCount = 0;
    d.dwZBufferBitDepth = 16;
    d.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_VIDEOMEMORY;
    TRY("16-bit depth buffer", IDirectDraw2_CreateSurface(r.dd, &d, &r.depth, NULL));
    TRY("Attach depth buffer", IDirectDrawSurface_AddAttachedSurface(r.back, r.depth));
    TRY("Direct3D HAL", IDirect3D2_CreateDevice(r.d3d, &IID_IDirect3DHALDevice, r.back, &r.device));
    D3DDEVICEDESC emu = {0};
    emu.dwSize = r.caps.dwSize = offsetof(D3DDEVICEDESC, dwMaxTextureRepeat);
    TRY("Device capabilities", IDirect3DDevice2_GetCaps(r.device, &r.caps, &emu));
    TRY("Create viewport", IDirect3D2_CreateViewport(r.d3d, &r.viewport, NULL));
    TRY("Attach viewport", IDirect3DDevice2_AddViewport(r.device, r.viewport));
    D3DVIEWPORT2 vp = {sizeof(vp), 0, 0, w, h, -1, 1, 2, 2, 0, 1};
    TRY("Set viewport", IDirect3DViewport2_SetViewport2(r.viewport, &vp));
    TRY("Select viewport", IDirect3DDevice2_SetCurrentViewport(r.device, r.viewport));
    r.buffer = 1; /* CreateDevice selected the back buffer. */
    if (!framebuffer_start()) {
        stage = "Logical framebuffer allocation";
        return E_OUTOFMEMORY;
    }
    texture_formats();
    reset_states();
    state(D3DRENDERSTATE_SHADEMODE, D3DSHADE_GOURAUD);
    state(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    state(D3DRENDERSTATE_TEXTUREPERSPECTIVE, TRUE);
    state(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
    state(D3DRENDERSTATE_ZENABLE, TRUE);
    state(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
    state(D3DRENDERSTATE_SPECULARENABLE, FALSE);
    state(D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
    state(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
    r.depthMode = 1;
    r.clearDepth = 65535;
    engineClip(0, 0, lw, lh);
    return DD_OK;
}

static BOOL ini_path(char *path)
{
    DWORD n = GetModuleFileNameA(NULL, path, MAX_PATH);
    if (!n || n >= MAX_PATH) return FALSE;
    while (n && path[n-1] != '\\' && path[n-1] != '/') --n;
    if (!n || n + sizeof("NFS2SED3D.INI") > MAX_PATH) return FALSE;
    memcpy(path+n, "NFS2SED3D.INI", sizeof("NFS2SED3D.INI"));
    return TRUE;
}

static INT_PTR CALLBACK resolution_dialog(HWND dialog, UINT msg, WPARAM w, LPARAM param)
{
    if (msg == WM_INITDIALOG) {
        char label[24];
        for (unsigned i=0; i<ARRAYSIZE(widths); ++i) {
            wsprintfA(label, "%lu x %lu", widths[i], widths[i]*3/4);
            if (SendDlgItemMessageA(dialog, 100, CB_ADDSTRING, 0, (LPARAM)label)<0) {
                EndDialog(dialog, -1);
                return TRUE;
            }
        }
        SendDlgItemMessageA(dialog, 100, CB_SETCURSEL, param, 0);
        return TRUE;
    }
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(w) == IDCANCEL)) {
        EndDialog(dialog, 0);
        return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(w) == IDOK) {
        unsigned i = SendDlgItemMessageA(dialog, 100, CB_GETCURSEL, 0, 0);
        if (i < ARRAYSIZE(widths)) EndDialog(dialog, widths[i]);
        return TRUE;
    }
    return FALSE;
}

/* Run once before the game opens any windows or switches display modes.
   Keep the choice in memory across menu, video and race display resets. */
void API engineChooseResolution(void)
{
    char path[MAX_PATH];
    BOOL havePath = ini_path(path);
    DWORD saved = havePath ? GetPrivateProfileIntA("Display", "Width", 640, path) : 640;
    unsigned index = 0;
    for (unsigned i=0; i<ARRAYSIZE(widths); ++i)
        if (saved == widths[i]) index=i;
    displayWidth = widths[index];
    INT_PTR choice = DialogBoxParamA(GetModuleHandleA(NULL), MAKEINTRESOURCEA(1),
                                     NULL, resolution_dialog, index);
    if (!choice) ExitProcess(0);
    if (choice == -1) {
        MessageBoxA(NULL, "Could not open the resolution dialog. The game will use the current setting.",
                    "NFS II SE Direct3D", MB_OK | MB_ICONEXCLAMATION);
        return;
    }
    displayWidth = (DWORD)choice;
    if (displayWidth == saved && havePath) return;
    char value[12];
    wsprintfA(value, "%lu", displayWidth);
    if (!havePath || !WritePrivateProfileStringA("Display", "Width", value, path))
        MessageBoxA(NULL, "Could not save NFS2SED3D.INI. The selected resolution will apply to this session.",
                    "NFS II SE Direct3D", MB_OK | MB_ICONEXCLAMATION);
}

static void close_display(void);

BOOL API engineOpen(unsigned mode, int buffers, BOOL depth)
{
    static const unsigned short sizes[][2] = {
        {320,200},{640,480},{800,600},{320,200},{320,240},{400,256},{512,384},
        {640,200},{640,350},{640,400},{960,720},{856,480},{512,256}
    };
    (void)buffers; /* The native display uses one front and one back buffer. */
    BYTE *base=retail_image();
    HWND window=base ? *(HWND *)(base+0x161b24) : NULL;
    if (mode >= sizeof(sizes)/sizeof(*sizes)) return FALSE;
    if (r.dd) close_display();
    DWORD w = displayWidth;
    HRESULT hr = open_mode(window, w, w*3/4, sizes[mode][0], sizes[mode][1]);
    if (FAILED(hr)) {
        close_display();
        if (w != 640) {
            hr = open_mode(window, 640, 480, sizes[mode][0], sizes[mode][1]);
            if (FAILED(hr)) close_display();
        }
    }
    if (FAILED(hr)) {
        char message[200];
        wsprintfA(message, "%s failed (0x%08lX).\r\nDirectX 5 or later and a 16-bit Direct3D hardware driver are required.", stage, (DWORD)hr);
        MessageBoxA(window, message, "NFS II SE Direct3D", MB_OK | MB_ICONERROR);
        /* The retail startup path dereferences its framebuffer after a failed
           open. The display and cooperative level have already been restored. */
        if (retail_image()) ExitProcess(1);
        return FALSE;
    }
    state(D3DRENDERSTATE_ALPHAREF,16);
    state(D3DRENDERSTATE_TEXTUREMAPBLEND,D3DTBLEND_MODULATE);
    effectAlpha();
    engineState(2,1);
    engineState(3,1);
    engineState(8,2);
    engineState(4,0);
    engineState(6,1);
    engineState(10,depth?2:0);
    engineState(13,0);
    engineState(14,0xffffffffu);
    engineState(15,0);
    set_gamma(1.0f);
    return TRUE;
}

static void close_display(void)
{
    end_scene();
    restore_gamma();
    framebuffer_cleanup();
    texture_cleanup();
    if (r.viewport && r.device) IDirect3DDevice2_DeleteViewport(r.device, r.viewport);
    DROP(r.viewport);
    DROP(r.device);
    DROP(r.d3d);
    if (r.back && r.depth) IDirectDrawSurface_DeleteAttachedSurface(r.back, 0, r.depth);
    DROP(r.depth);
    DROP(r.back);
    DROP(r.front);
    if (r.dd && switchedMode) {
        if (ownCoop) IDirectDraw2_RestoreDisplayMode(r.dd);
        else IDirectDraw2_SetDisplayMode(r.dd, previous.dwWidth, previous.dwHeight,
                                         previous.ddpfPixelFormat.dwRGBBitCount, 0, 0);
    }
    if (ownCoop && r.dd) IDirectDraw2_SetCooperativeLevel(r.dd, r.window, DDSCL_NORMAL);
    DROP(r.dd);
    if (temporaryWindow) { DestroyWindow(temporaryWindow); temporaryWindow=NULL; }
    memset(&r, 0, sizeof(r));
    ownCoop = switchedMode = FALSE;
    reset_states();
}

/* Score used by the game's renderer selector. Probe the default driver for
   the same Direct3D HAL that open_mode subsequently requests. */
static HRESULT CALLBACK detect_hal(GUID *id, char *description, char *name,
                                   D3DDEVICEDESC *hardware, D3DDEVICEDESC *software, void *found)
{
    (void)description; (void)name; (void)hardware; (void)software;
    if (!id || memcmp(id,&IID_IDirect3DHALDevice,sizeof(*id))) return D3DENUMRET_OK;
    *(BOOL *)found=TRUE;
    return D3DENUMRET_CANCEL;
}

int API engineProbe(void)
{
    IDirectDraw *dd=NULL;
    IDirect3D2 *d3d=NULL;
    BOOL found=FALSE;
    if (SUCCEEDED(DirectDrawCreate(NULL,&dd,NULL)) &&
        SUCCEEDED(IDirectDraw_QueryInterface(dd,&IID_IDirect3D2,(void **)&d3d)))
        IDirect3D2_EnumDevices(d3d,detect_hal,&found);
    DROP(d3d);
    DROP(dd);
    return found?100:0;
}

int API engineShutdown(void)
{
    if (r.dd) close_display();
    else texture_cleanup();
    return 1;
}

/* The retail exit loop keeps its callback-table offset in EDX across calls. */
static int API __attribute__((naked)) shutdown_at_exit(void)
{
    __asm__("pushl %ecx\n\t"
            "pushl %edx\n\t"
            "calll _engineShutdown@0\n\t"
            "popl %edx\n\t"
            "popl %ecx\n\t"
            "retl");
}

int API engineInit(void)
{
    /* NFS II's exit-handler registry takes its callback in EAX (Watcom). */
    typedef int (__attribute__((regparm(1))) *RegisterExit)(int (API *)(void));
    BYTE *base=retail_image();
    if (!base) return 0;
    ((RegisterExit)(base+0xa953f))(shutdown_at_exit);
    return 1;
}

int API engineSelectDisplay(int index) { return index==0; }
void API engineIdle(void) { /* Optional frame boundary in the engine interface. */ }
int API engineSync(unsigned kind)
{
    if (kind==1)
        return r.front && IDirectDrawSurface_GetFlipStatus(r.front,DDGFS_ISFLIPDONE)==DDERR_WASSTILLDRAWING;
    if (kind!=2) end_scene();
    return 0;
}

void API engineFlip(void)
{
    if (!r.front) return;
    end_scene();
    if (retryTexture) textureDirty=TRUE;
    HRESULT hr = IDirectDrawSurface_Flip(r.front, NULL, DDFLIP_WAIT);
    if (hr == DDERR_SURFACELOST) {
        if (SUCCEEDED(IDirectDrawSurface_Restore(r.front)) && SUCCEEDED(IDirectDrawSurface_Restore(r.depth))) {
            texture_lost();
        }
    }
}
