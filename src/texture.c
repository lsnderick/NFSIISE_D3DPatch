#include "renderer.h"

/* File formats encoded in NFS II's texture allocation requests. */
enum { RGB332=0, PAL8=2, ARGB1555=3, RGB565=4, ARGB4444=7, AI44=8, AP88=9 };
/* Bound retained system-memory images on 16 MiB PCs. The driver allocates
   video surfaces independently and may use more than this amount of VRAM. */
#define SOURCE_BUDGET (2u * 1024u * 1024u)

struct Texture {
    struct Texture *next;
    DWORD used, paletteId, lastKey, bytes;
    float scaleU, scaleV;
    int width, height, format;
    BYTE *source;
    IDirectDrawSurface *surface;
    D3DTEXTUREHANDLE handle;
    BOOL uploaded, keyed, requiresStaging;
};
static Texture *textures, *selected;
static DWORD reservedBytes;
static struct { DWORD colors[256], id; } palettes[16];
static unsigned slot, serial, clockTick;
static DDPIXELFORMAT formats[32];
static unsigned nFormats;
BOOL textureDirty;

static HRESULT CALLBACK enum_format(DDSURFACEDESC *d, void *user)
{
    (void)user;
    DDPIXELFORMAT *p=&d->ddpfPixelFormat;
    if ((p->dwFlags & DDPF_RGB) && (p->dwRGBBitCount==16 || p->dwRGBBitCount==32) &&
        p->dwRBitMask && p->dwGBitMask && p->dwBBitMask && nFormats<32) formats[nFormats++]=*p;
    return D3DENUMRET_OK;
}
void texture_formats(void)
{
    nFormats=0;
    IDirect3DDevice2_EnumTextureFormats(r.device,enum_format,NULL);
}
static void drop_gpu(Texture *t)
{
    if (t->handle && t==selected) state(D3DRENDERSTATE_TEXTUREHANDLE,0);
    DROP(t->surface);
    t->handle=0;
    t->uploaded=t->keyed=FALSE;
}
int API engineResetTextures(void)
{
    /* A race-to-menu transition can retire every race texture at once.
       Finish the scene that used their D3D5 handles before releasing them. */
    end_scene();
    if (selected) state(D3DRENDERSTATE_TEXTUREHANDLE,0);
    selected=NULL;
    while (textures) {
        Texture *t=textures;
        textures=t->next;
        drop_gpu(t);
        free_bytes(t->source);
        free_bytes(t);
    }
    reservedBytes=0;
    textureDirty=TRUE;
    return 1;
}
void texture_cleanup(void)
{
    engineResetTextures();
    textureDirty=FALSE;
    serial=clockTick=slot=0;
    memset(palettes,0,sizeof(palettes));
}
void texture_lost(void)
{
    for (Texture *t=textures;t;t=t->next) drop_gpu(t);
    textureDirty=TRUE;
}
static BOOL evict(Texture *protect)
{
    Texture *old=NULL;
    for (Texture *t=textures;t;t=t->next)
        if (t!=protect && t->surface && (!old || clockTick-t->used>clockTick-old->used)) old=t;
    if (!old) return FALSE;
    end_scene();
    /* Selection is deferred until the next draw. The driver can still
       have the old image bound while we try to allocate its replacement. */
    if (!unbind_for_eviction()) return FALSE;
    drop_gpu(old);
    return TRUE;
}
Texture *API engineAllocTexture(unsigned width,unsigned height,unsigned format,
                                unsigned flags,int levels)
{
    (void)flags;
    (void)levels; /* The renderer uploads the base image supplied by the game. */
    if (!width || !height || width>256 || height>256 || format>AP88) return NULL;
    /* The engine uses power-of-two sizes and supports up to an 8:1 aspect. */
    width=1u<<(31-__builtin_clz(width));
    height=1u<<(31-__builtin_clz(height));
    unsigned longest=width>height?width:height, shortest=width<height?width:height;
    if (longest>8*shortest) return NULL;
    if (format==1 || format==5 || format==6) format=RGB332;
    unsigned bpp=format==ARGB1555 || format==RGB565 || format==ARGB4444 || format==AP88 ? 2:1;
    unsigned bytes=width*height*bpp;
    if (bytes>SOURCE_BUDGET-reservedBytes) return NULL;
    Texture *t=alloc_bytes(sizeof(*t));
    if (!t) return NULL;
    t->width=width; t->height=height; t->format=format; t->bytes=bytes;
    t->scaleU=(float)longest/(256.0f*width);
    t->scaleV=(float)longest/(256.0f*height);
    t->next=textures;
    textures=t;
    reservedBytes+=bytes;
    return t;
}

static void set_palette(const DWORD *palette)
{
    unsigned i=slot;
    for (unsigned n=0;n<16;++n, i=(i+1)%16) {
        if (palettes[i].id && !memcmp(palettes[i].colors,palette,1024)) {
            if (slot!=i) { slot=i; textureDirty=TRUE; }
            return;
        }
    }
    slot=serial%16;
    memcpy(palettes[slot].colors,palette,1024);
    palettes[slot].id=++serial;
    textureDirty=TRUE;
}

Texture *API engineUpdateTexture(Texture *t,const void *pixels,const DWORD *palette)
{
    if (t && pixels) {
        if (t->uploaded) flush();
        if (!t->source) t->source=alloc_bytes(t->bytes);
        if (!t->source) { diag("Texture backing",E_OUTOFMEMORY); return NULL; }
        memcpy(t->source,pixels,t->bytes);
        t->uploaded=FALSE;
        if (selected==t) textureDirty=TRUE;
    }
    if (palette) set_palette(palette);
    return t;
}

static unsigned mask_bits(DWORD m)
{
    unsigned n=0;
    while (m) { m&=m-1; ++n; }
    return n;
}
static const DDPIXELFORMAT *choose_format(int format)
{
    int alpha = format==ARGB1555?1:format==ARGB4444 || format==AI44?4:format==AP88?8:0;
    const DDPIXELFORMAT *best=NULL;
    int score=-10000;
    for (unsigned i=0;i<nFormats;++i) {
        const DDPIXELFORMAT *p=&formats[i];
        int bits=mask_bits(p->dwRGBAlphaBitMask), difference=bits-alpha;
        int s=100-(difference<0?-difference:difference)*4;
        if (alpha && !bits) s-=300;
        if (!alpha && bits) s-=25;
        if (p->dwRGBBitCount==16) s+=14;
        if (!alpha && p->dwGBitMask==0x7e0) s+=2;
        if (s>score) { score=s; best=p; }
    }
    return best;
}
static DWORD component(unsigned value,DWORD mask)
{
    if (!mask) return 0;
    unsigned shift=__builtin_ctz(mask);
    return ((value*(mask>>shift)+127)/255)<<shift;
}
static DWORD pack(const DDPIXELFORMAT *p,DWORD c)
{
    return component(c>>24,p->dwRGBAlphaBitMask)|component((c>>16)&255,p->dwRBitMask)|
           component((c>>8)&255,p->dwGBitMask)|component(c&255,p->dwBBitMask);
}
static unsigned five(unsigned n) { return (n<<3)|(n>>2); }
static unsigned six(unsigned n) { return (n<<2)|(n>>4); }
static DWORD unpack(const Texture *t,unsigned pos)
{
    unsigned v=t->bytes==(unsigned)(t->width*t->height*2)?((const WORD *)t->source)[pos]:t->source[pos];
    unsigned a=255,red=0,g=0,b=0;
    switch (t->format) {
    case PAL8: return 0xff000000|(palettes[slot].colors[v]&0xffffff);
    case AP88: return ((v&0xff00)<<16)|(palettes[slot].colors[v&255]&0xffffff);
    case RGB565: red=five(v>>11); g=six((v>>5)&63); b=five(v&31); break;
    case ARGB1555: a=(v>>15)*255; red=five((v>>10)&31); g=five((v>>5)&31); b=five(v&31); break;
    case ARGB4444: a=(v>>12)*17; red=((v>>8)&15)*17; g=((v>>4)&15)*17; b=(v&15)*17; break;
    case AI44: a=(v>>4)*17; red=g=b=(v&15)*17; break;
    case RGB332: red=(v>>5)*255/7; g=((v>>2)&7)*255/7; b=(v&3)*85; break;
    }
    return (a<<24)|(red<<16)|(g<<8)|b;
}
static int texture_size(int size, DWORD minimum, DWORD maximum)
{
    if (maximum && (DWORD)size>maximum) return (int)maximum;
    if ((DWORD)size<minimum) return (int)minimum;
    return size;
}

static HRESULT load_from_system_memory(IDirectDrawSurface *dest, IDirectDrawSurface *source)
{
    IDirect3DTexture2 *gpu=NULL, *system=NULL;
    HRESULT hr=IDirectDrawSurface_QueryInterface(dest,&IID_IDirect3DTexture2,(void **)&gpu);
    if (SUCCEEDED(hr))
        hr=IDirectDrawSurface_QueryInterface(source,&IID_IDirect3DTexture2,(void **)&system);
    if (SUCCEEDED(hr)) hr=IDirect3DTexture2_Load(gpu,system);
    DROP(system);
    DROP(gpu);
    return hr;
}

static BOOL upload(Texture *t)
{
    const DDPIXELFORMAT *fmt=choose_format(t->format);
    if (!fmt) { diag("No RGB texture format",DDERR_INVALIDPIXELFORMAT); return FALSE; }
    int w=t->width,h=t->height;
    if (r.caps.dpcTriCaps.dwTextureCaps&D3DPTEXTURECAPS_SQUAREONLY) w=h=w>h?w:h;
    w=texture_size(w,r.caps.dwMinTextureWidth,r.caps.dwMaxTextureWidth);
    h=texture_size(h,r.caps.dwMinTextureHeight,r.caps.dwMaxTextureHeight);
    DDSURFACEDESC d={0};
    d.dwSize=sizeof(d);
    d.dwFlags=DDSD_CAPS|DDSD_WIDTH|DDSD_HEIGHT|DDSD_PIXELFORMAT;
    d.dwWidth=w; d.dwHeight=h; d.ddpfPixelFormat=*fmt;
    d.ddsCaps.dwCaps=DDSCAPS_TEXTURE|DDSCAPS_VIDEOMEMORY;
    HRESULT hr;
    end_scene();
    if (!t->surface) {
        do {
            hr=IDirectDraw2_CreateSurface(r.dd,&d,&t->surface,NULL);
        } while ((hr==DDERR_OUTOFVIDEOMEMORY || hr==E_OUTOFMEMORY) && evict(t));
        if (FAILED(hr)) { diag("Texture surface",hr); return FALSE; }
    }
    IDirectDrawSurface *staging=NULL, *writable=t->surface;
    DDSURFACEDESC locked={0};
    locked.dwSize=sizeof(locked);
    hr=DDERR_CANTLOCKSURFACE;
    if (!t->requiresStaging) {
        hr=IDirectDrawSurface_Lock(writable,NULL,&locked,DDLOCK_WAIT|DDLOCK_WRITEONLY,NULL);
        if (hr==DDERR_SURFACELOST && SUCCEEDED(IDirectDrawSurface_Restore(writable)))
            hr=IDirectDrawSurface_Lock(writable,NULL,&locked,DDLOCK_WAIT|DDLOCK_WRITEONLY,NULL);
    }
    if (FAILED(hr)) {
        /* Some early HALs accept texture uploads only through Texture2::Load. */
        d.ddsCaps.dwCaps=DDSCAPS_TEXTURE|DDSCAPS_SYSTEMMEMORY;
        hr=IDirectDraw2_CreateSurface(r.dd,&d,&staging,NULL);
        if (SUCCEEDED(hr)) {
            writable=staging;
            hr=IDirectDrawSurface_Lock(writable,NULL,&locked,DDLOCK_WAIT|DDLOCK_WRITEONLY,NULL);
        }
        if (FAILED(hr)) {
            DROP(staging);
            diag("Texture upload surface",hr);
            drop_gpu(t);
            return FALSE;
        }
    }

    BOOL direct=fmt->dwRGBBitCount==16 && ((t->format==RGB565 && fmt->dwRBitMask==0xf800 && fmt->dwGBitMask==0x7e0) ||
        (t->format==ARGB1555 && fmt->dwRGBAlphaBitMask==0x8000 && fmt->dwRBitMask==0x7c00) ||
        (t->format==ARGB4444 && fmt->dwRGBAlphaBitMask==0xf000 && fmt->dwRBitMask==0xf00));
    DWORD lut[256];
    if (t->format==PAL8) for (unsigned i=0;i<256;++i) lut[i]=pack(fmt,palettes[slot].colors[i]|0xff000000);
    for (int y=0;y<h;++y) {
        BYTE *line=(BYTE *)locked.lpSurface+y*locked.lPitch;
        unsigned base=(y*t->height/h)*t->width;
        if (direct && w==t->width) { memcpy(line,t->source+base*2,w*2); continue; }
        for (int x=0;x<w;++x) {
            unsigned pos=base+x*t->width/w;
            DWORD out=t->format==PAL8?lut[t->source[pos]]:pack(fmt,unpack(t,pos));
            if (fmt->dwRGBBitCount==16) ((WORD *)line)[x]=(WORD)out; else ((DWORD *)line)[x]=out;
        }
    }
    hr=IDirectDrawSurface_Unlock(writable,locked.lpSurface);
    if (SUCCEEDED(hr) && staging) {
        hr=load_from_system_memory(t->surface,staging);
        if (SUCCEEDED(hr)) t->requiresStaging=TRUE;
    }
    DROP(staging);
    if (FAILED(hr)) { diag("Texture upload",hr); drop_gpu(t); return FALSE; }
    if (!t->handle) {
        IDirect3DTexture2 *tex=NULL;
        hr=IDirectDrawSurface_QueryInterface(t->surface,&IID_IDirect3DTexture2,(void **)&tex);
        if (SUCCEEDED(hr)) hr=IDirect3DTexture2_GetHandle(tex,r.device,&t->handle);
        DROP(tex);
        if (FAILED(hr)) { diag("Texture handle",hr); drop_gpu(t); return FALSE; }
    }
    t->uploaded=TRUE;
    t->paletteId=palettes[slot].id;
    return TRUE;
}

void texture_bind(void)
{
    Texture *t=selected;
    textureDirty=FALSE;
    if (!r.textured || !t || !t->source || !r.device) { state(D3DRENDERSTATE_TEXTUREHANDLE,0); return; }
    t->used=++clockTick;
    if (!t->uploaded || ((t->format==PAL8 || t->format==AP88) && t->paletteId!=palettes[slot].id)) {
        if (!upload(t)) { state(D3DRENDERSTATE_TEXTUREHANDLE,0); return; }
    }
    if (!t->keyed || r.key!=t->lastKey) {
        const DDPIXELFORMAT *fmt=choose_format(t->format);
        DWORD pixel=pack(fmt,r.key)&~fmt->dwRGBAlphaBitMask;
        DDCOLORKEY ck={pixel,pixel};
        flush();
        IDirectDrawSurface_SetColorKey(t->surface,DDCKEY_SRCBLT,&ck);
        t->lastKey=r.key; t->keyed=TRUE;
    }
    state(D3DRENDERSTATE_TEXTUREHANDLE,t->handle);
}
int API engineSelectTexture(Texture *t)
{
    BOOL textured=t!=NULL;
    if (selected!=t) {
        selected=t;
        textureDirty=TRUE;
        if (t) {
            r.uvScaleX=t->scaleU; r.uvScaleY=t->scaleV;
            r.nativeU=255.0f*t->scaleU; r.nativeV=255.0f*t->scaleV;
        }
    }
    if (r.textured!=textured) {
        flush();
        r.textured=textured;
        texture_bind();
        BOOL alpha=textured && (r.caps.dpcTriCaps.dwTextureBlendCaps&D3DPTBLENDCAPS_MODULATEALPHA);
        state(D3DRENDERSTATE_TEXTUREMAPBLEND,alpha?D3DTBLEND_MODULATEALPHA:D3DTBLEND_MODULATE);
    }
    return 1;
}

void API effectKeyColor(DWORD color)
{
    if (color!=r.key) { r.key=color; textureDirty=TRUE; }
}

void texture_address(DWORD u,DWORD v)
{
    if (r.caps.dpcTriCaps.dwTextureAddressCaps&D3DPTADDRESSCAPS_INDEPENDENTUV) {
        state(D3DRENDERSTATE_TEXTUREADDRESSU,u);
        state(D3DRENDERSTATE_TEXTUREADDRESSV,v);
    } else state(D3DRENDERSTATE_TEXTUREADDRESS,u);
}

void API effectWrap(void)  { texture_address(D3DTADDRESS_WRAP,D3DTADDRESS_WRAP); }
void API effectClamp(void) { texture_address(D3DTADDRESS_CLAMP,D3DTADDRESS_CLAMP); }
