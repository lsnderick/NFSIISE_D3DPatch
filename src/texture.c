#include "renderer.h"

/* File formats encoded in NFS II's texture allocation requests. */
enum { RGB332=0, PAL8=2, ARGB1555=3, RGB565=4, ARGB4444=7, AI44=8, AP88=9 };
/* Bound retained system-memory images on 16 MiB PCs. The driver allocates
   video surfaces independently and may use more than this amount of VRAM. */
#define SOURCE_BUDGET (2u * 1024u * 1024u)

struct Texture {
    struct Texture *next;
    struct Texture *older;
    DWORD paletteId, lastKey, bytes;
    float scaleU, scaleV;
    int width, height, format;
    BYTE *source;
    IDirectDrawSurface *surface;
    D3DTEXTUREHANDLE handle;
    BYTE uploaded, keyed, requiresStaging, indexed8, preferRGB;
    struct Texture *newer;
};
/* The front end allocates separate handles for its 32 x 32 tiles. Blank
   ARGB1555 tiles can share both the recovery pixels and the Direct3D surface.
   Keep their logical handles independent so any one tile can be edited. */
static BYTE blankPixels[32*32*2];
static Texture blankTile = {.width=32, .height=32, .format=ARGB1555,
                            .bytes=sizeof(blankPixels), .source=blankPixels};
/* One disposable video surface for the software-composited menu. It borrows
   the current frame only during upload and needs no recovery pixel buffer. */
static Texture menuPage = {.width=MENU_PAGE, .height=MENU_PAGE, .format=RGB565,
                           .scaleU=1.0f/255, .scaleV=1.0f/255};
static unsigned pageColumns;
static BOOL pageDisabled;
static Texture *textures, *selected;
static Texture *oldest, *newest;
static DWORD reservedBytes;
static struct { DWORD colors[256], id; IDirectDrawPalette *dd; } palettes[16];
static unsigned slot, serial;
/* Opaque, one-bit alpha, four-bit alpha and eight-bit alpha. */
static const unsigned alphaBits[] = {0,1,4,8};
static DDPIXELFORMAT formats[4], indexedFormat;
static int formatScores[4];
static DWORD packedPalette[256], packedAlpha[256], packedId;
static int packedFormat=-1;
BOOL textureDirty, blankTexture, textureUnavailable, retryTexture, clampPending;

static unsigned format_class(int format)
{
    if (format==ARGB1555) return 1;
    if (format==ARGB4444 || format==AI44) return 2;
    return format==AP88 ? 3 : 0;
}

static BOOL native_layout(const DDPIXELFORMAT *p, int format)
{
    if (p->dwRGBBitCount!=16) return FALSE;
    DWORD a=p->dwRGBAlphaBitMask, red=p->dwRBitMask, green=p->dwGBitMask, blue=p->dwBBitMask;
    if (format==RGB565) return !a && red==0xf800 && green==0x07e0 && blue==0x001f;
    if (format==ARGB1555) return a==0x8000 && red==0x7c00 && green==0x03e0 && blue==0x001f;
    return format==ARGB4444 && a==0xf000 && red==0x0f00 && green==0x00f0 && blue==0x000f;
}

static HRESULT CALLBACK enum_format(DDSURFACEDESC *d, void *user)
{
    (void)user;
    const DDPIXELFORMAT *p=&d->ddpfPixelFormat;
    if ((p->dwFlags & DDPF_PALETTEINDEXED8) && p->dwRGBBitCount==8 &&
        !(p->dwFlags & (DDPF_ALPHAPIXELS | DDPF_FOURCC))) indexedFormat=*p;
    if (!(p->dwFlags & DDPF_RGB) || (p->dwRGBBitCount!=16 && p->dwRGBBitCount!=32) ||
        !p->dwRBitMask || !p->dwGBitMask || !p->dwBBitMask) return D3DENUMRET_OK;
    int bits=0;
    for (DWORD m=p->dwRGBAlphaBitMask;m;m&=m-1) ++bits;
    static const int preferred[]={RGB565,ARGB1555,ARGB4444,AP88};
    for (unsigned i=0;i<4;++i) {
        int alpha=(int)alphaBits[i], difference=bits-alpha;
        int score=100-4*(difference<0?-difference:difference);
        if (alpha && !bits) score-=300;
        if (!alpha && bits) score-=25;
        if (p->dwRGBBitCount==16) score+=14;
        if (!alpha && p->dwGBitMask==0x7e0) score+=2;
        /* Break equivalent quality scores in favor of a byte-for-byte upload. */
        score=2*score+native_layout(p,preferred[i]);
        if (score>formatScores[i]) { formats[i]=*p; formatScores[i]=score; }
    }
    return D3DENUMRET_OK;
}

void texture_formats(void)
{
    memset(formats,0,sizeof(formats));
    memset(&indexedFormat,0,sizeof(indexedFormat));
    for (unsigned i=0;i<4;++i) formatScores[i]=-10000;
    packedFormat=-1;
    IDirect3DDevice2_EnumTextureFormats(r.device,enum_format,NULL);
}
/* Only resident surfaces participate in eviction. A texture can keep its
   recovery image and logical handle long after leaving this list. */
static void unlink_resident(Texture *t)
{
    if (t->older) t->older->newer=t->newer;
    else if (oldest==t) oldest=t->newer;
    if (t->newer) t->newer->older=t->older;
    else if (newest==t) newest=t->older;
    t->older=t->newer=NULL;
}

static void touch_resident(Texture *t)
{
    if (t==newest) return;
    if (t->newer) unlink_resident(t);
    t->older=newest;
    if (newest) newest->newer=t;
    else oldest=t;
    newest=t;
}

static void drop_gpu(Texture *t)
{
    unlink_resident(t);
    if (t->handle && t==selected) state(D3DRENDERSTATE_TEXTUREHANDLE,0);
    DROP(t->surface);
    t->handle=0;
    t->uploaded=t->keyed=t->indexed8=FALSE;
}
int API engineResetTextures(void)
{
    /* A race-to-menu transition can retire every race texture at once.
       Finish the scene that used their D3D5 handles before releasing them. */
    end_scene();
    if (selected) state(D3DRENDERSTATE_TEXTUREHANDLE,0);
    selected=NULL;
    blankTexture=textureUnavailable=retryTexture=FALSE;
    while (textures) {
        Texture *t=textures;
        textures=t->next;
        drop_gpu(t);
        if (t->source!=blankPixels) free_bytes(t->source);
        free_bytes(t);
    }
    drop_gpu(&blankTile);
    drop_gpu(&menuPage);
    pageDisabled=FALSE;
    menuPage.requiresStaging=FALSE;
    for (unsigned i=0;i<16;++i) DROP(palettes[i].dd);
    blankTile.requiresStaging=FALSE;
    reservedBytes=0;
    textureDirty=TRUE;
    return 1;
}
void texture_cleanup(void)
{
    engineResetTextures();
    textureDirty=FALSE;
    serial=slot=0;
    packedFormat=-1;
    memset(palettes,0,sizeof(palettes));
}
void texture_lost(void)
{
    if (selected) state(D3DRENDERSTATE_TEXTUREHANDLE,0);
    while (oldest) drop_gpu(oldest);
    textureDirty=TRUE;
}
static BOOL evict(Texture *protect)
{
    /* Reclaim the disposable menu page before evicting reusable artwork. */
    Texture *old=menuPage.surface ? &menuPage : oldest;
    if (old && old==protect) old=old->newer;
    if (!old) return FALSE;
    end_scene();
    /* Selection is deferred until the next draw. The driver can still
       have the old image bound while we try to allocate its replacement. */
    if (!bind_texture_handle(0)) return FALSE;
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
    DROP(palettes[slot].dd);
    memcpy(palettes[slot].colors,palette,1024);
    palettes[slot].id=++serial;
    textureDirty=TRUE;
}

Texture *API engineUpdateTexture(Texture *t,const void *pixels,const DWORD *palette)
{
    if (t && pixels) {
        /* Repeated small tile updates often leave the pixels untouched.
           A discarded surface still needs an upload, even for identical data. */
        if (t->uploaded && t->source && t->source!=blankPixels &&
            t->bytes<=sizeof(blankPixels) && !memcmp(t->source,pixels,t->bytes)) {
            if (palette) set_palette(palette);
            return t;
        }
        BOOL blank=t->format==ARGB1555 && t->width==32 && t->height==32 &&
                   !memcmp(pixels,blankPixels,sizeof(blankPixels));
        if (blank && t->surface) {
            end_scene();
            if (bind_texture_handle(0)) {
                drop_gpu(t);
                textureDirty=TRUE;
            } else blank=FALSE;
        }
        if (blank) {
            if (t->source!=blankPixels) free_bytes(t->source);
            t->source=blankPixels;
        } else {
            if (t->uploaded) flush();
            if (!t->source || t->source==blankPixels) {
                BYTE *source=alloc_pixels(t->bytes);
                if (!source) return NULL;
                t->source=source;
            }
            memcpy(t->source,pixels,t->bytes);
        }
        t->uploaded=FALSE;
        if (selected==t) {
            blankTexture=blank && formats[1].dwRGBAlphaBitMask;
            textureDirty=TRUE;
        }
    }
    if (palette) set_palette(palette);
    return t;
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
/* A P8 driver samples RGB palette entries. Match the channel precision of the
   RGB surface otherwise selected by this driver, including before filtering. */
static IDirectDrawPalette *native_palette(void)
{
    if (palettes[slot].dd) return palettes[slot].dd;
    const DDPIXELFORMAT *p=&formats[0];
    /* Legacy MODULATE has different alpha semantics on RGB and RGBA surfaces. */
    if (p->dwRGBAlphaBitMask) return NULL;
    BOOL rgb565=native_layout(p,RGB565);
    BOOL rgb555=p->dwRGBBitCount==16 && p->dwRBitMask==0x7c00 &&
                p->dwGBitMask==0x3e0 && p->dwBBitMask==0x1f;
    BOOL rgb888=p->dwRGBBitCount==32 && p->dwRBitMask==0xff0000 &&
                p->dwGBitMask==0xff00 && p->dwBBitMask==0xff;
    if (!(rgb565 || rgb555 || rgb888)) return NULL;
    PALETTEENTRY entries[256];
    for (unsigned i=0;i<256;++i) {
        DWORD c=palettes[slot].colors[i];
        unsigned red=(c>>16)&255, green=(c>>8)&255, blue=c&255;
        if (!rgb888) {
            red=five((red*31+127)/255);
            blue=five((blue*31+127)/255);
            green=rgb565?six((green*63+127)/255):five((green*31+127)/255);
        }
        entries[i]=(PALETTEENTRY){red,green,blue,0};
    }
    HRESULT hr=IDirectDraw2_CreatePalette(r.dd,DDPCAPS_8BIT|DDPCAPS_ALLOW256,
                                          entries,&palettes[slot].dd,NULL);
    return SUCCEEDED(hr)?palettes[slot].dd:NULL;
}

static DWORD unpack(int format,unsigned v)
{
    unsigned a=255,red=0,g=0,b=0;
    switch (format) {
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

/* Give each tile its own clamped border. Bilinear filtering then sees the
   same edge texels as on the individual 32 x 32 Direct3D textures. */
static void write_menu_page(const DDSURFACEDESC *lock)
{
    const WORD *src=(const WORD *)menuPage.source;
    BYTE *dst=lock->lpSurface;
    for (unsigned y=0;y<MENU_ROWS;++y) {
        for (unsigned line=0;line<MENU_CELL;++line) {
            unsigned row=line==0 ? 0 : line==MENU_CELL-1 ? MENU_TILE-1 : line-1;
            const WORD *in=src+(y*MENU_TILE+row)*640;
            /* Leave one extra texel before the border to align DWORD copies. */
            WORD *out=(WORD *)dst+MENU_INSET-1;
            for (unsigned x=0;x<pageColumns;++x) {
                out[0]=in[0];
                /* A constant 16 DWORDs, with no byte tail or call per tile row. */
                WORD *to=out+1;
                const WORD *from=in;
                unsigned words=MENU_TILE/2;
                __asm__ volatile("rep movsl" : "+D"(to), "+S"(from), "+c"(words) : : "memory");
                out[MENU_CELL-1]=in[MENU_TILE-1];
                in+=MENU_TILE;
                out+=MENU_CELL;
            }
            dst+=lock->lPitch;
        }
    }
}

/* Each source format has one fixed destination until texture_formats().
   Split alpha and color for AP88 so both tables stay at 256 entries. */
static void prepare_lookup(int format,const DDPIXELFORMAT *fmt)
{
    DWORD id=(format==PAL8 || format==AP88)?palettes[slot].id:0;
    if (packedFormat==format && packedId==id) return;
    if (format==AP88) {
        for (unsigned i=0;i<256;++i) {
            packedPalette[i]=pack(fmt,palettes[slot].colors[i]&0xffffff);
            packedAlpha[i]=component(i,fmt->dwRGBAlphaBitMask);
        }
    } else {
        for (unsigned i=0;i<256;++i) packedPalette[i]=pack(fmt,unpack(format,i));
    }
    packedFormat=format;
    packedId=id;
}

static void lookup_row(BYTE *line,const BYTE *src,int width,BOOL wide,BOOL alpha)
{
    if (alpha) {
        if (wide) for (int x=0;x<width;++x)
            ((DWORD *)line)[x]=packedPalette[src[2*x]] | packedAlpha[src[2*x+1]];
        else for (int x=0;x<width;++x)
            ((WORD *)line)[x]=(WORD)(packedPalette[src[2*x]] | packedAlpha[src[2*x+1]]);
    } else {
        if (wide) for (int x=0;x<width;++x) ((DWORD *)line)[x]=packedPalette[src[x]];
        else for (int x=0;x<width;++x) ((WORD *)line)[x]=(WORD)packedPalette[src[x]];
    }
}

static void write_pixels(const Texture *t, const DDPIXELFORMAT *fmt, const DDSURFACEDESC *lock,
                         int w, int h)
{
    if (t==&menuPage) {
        write_menu_page(lock);
        return;
    }
    BYTE *line=lock->lpSurface;
    BOOL indexed=fmt==&indexedFormat;
    BOOL direct=indexed || native_layout(fmt,t->format);
    unsigned pixelBytes=indexed?1u:2u;
    if (direct && w==t->width && h==t->height) {
        unsigned rowBytes=pixelBytes*w;
        if (lock->lPitch==(LONG)rowBytes) memcpy(line,t->source,t->bytes);
        else for (int y=0;y<h;++y,line+=lock->lPitch)
            memcpy(line,t->source+y*rowBytes,rowBytes);
        return;
    }
    BOOL lookup=!direct && (t->format==PAL8 || (w*h>=256 &&
                 (t->format==RGB332 || t->format==AI44 || t->format==AP88)));
    if (lookup) prepare_lookup(t->format,fmt);
    BOOL twoBytes=t->bytes==(unsigned)(t->width*t->height*2);
    /* Advance to floor(x*sourceWidth/w) without a division per texel.
       Driver minimum sizes and square-only textures can require resampling. */
    int step=t->width/w, remainder=t->width%w;
    for (int y=0;y<h;++y,line+=lock->lPitch) {
        unsigned pos=(h==t->height?y:y*t->height/h)*t->width;
        if (direct && w==t->width) { memcpy(line,t->source+pixelBytes*pos,pixelBytes*w); continue; }
        if (lookup && w==t->width) {
            lookup_row(line,t->source+(twoBytes?2*pos:pos),w,fmt->dwRGBBitCount==32,t->format==AP88);
            continue;
        }
        int error=0;
        for (int x=0;x<w;++x) {
            DWORD pixel;
            if (indexed) pixel=t->source[pos];
            else if (direct) pixel=((const WORD *)t->source)[pos];
            else if (lookup && twoBytes) pixel=packedPalette[t->source[2*pos]] | packedAlpha[t->source[2*pos+1]];
            else if (lookup) pixel=packedPalette[t->source[pos]];
            else pixel=pack(fmt,unpack(t->format,twoBytes?((const WORD *)t->source)[pos]:t->source[pos]));
            if (indexed) line[x]=(BYTE)pixel;
            else if (fmt->dwRGBBitCount==16) ((WORD *)line)[x]=(WORD)pixel;
            else ((DWORD *)line)[x]=pixel;
            pos+=step;
            error+=remainder;
            if (error>=w) { ++pos; error-=w; }
        }
    }
}

static BOOL upload(Texture *t,const DDPIXELFORMAT *fmt,IDirectDrawPalette *palette)
{
    if (!fmt->dwSize) return FALSE;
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
        } while ((hr==DDERR_OUTOFVIDEOMEMORY || hr==E_OUTOFMEMORY) && t!=&menuPage && evict(t));
        if (FAILED(hr)) return FALSE;
    }
    if (palette && !t->indexed8 && FAILED(IDirectDrawSurface_SetPalette(t->surface,palette))) {
        drop_gpu(t);
        return FALSE;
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
        if (SUCCEEDED(hr) && palette) hr=IDirectDrawSurface_SetPalette(staging,palette);
        if (SUCCEEDED(hr)) {
            writable=staging;
            hr=IDirectDrawSurface_Lock(writable,NULL,&locked,DDLOCK_WAIT|DDLOCK_WRITEONLY,NULL);
        }
        if (FAILED(hr)) {
            DROP(staging);
            drop_gpu(t);
            return FALSE;
        }
    }

    write_pixels(t,fmt,&locked,w,h);
    hr=IDirectDrawSurface_Unlock(writable,locked.lpSurface);
    if (SUCCEEDED(hr) && staging) {
        hr=load_from_system_memory(t->surface,staging);
        if (SUCCEEDED(hr)) t->requiresStaging=TRUE;
    }
    DROP(staging);
    if (FAILED(hr)) { drop_gpu(t); return FALSE; }
    if (!t->handle) {
        IDirect3DTexture2 *tex=NULL;
        hr=IDirectDrawSurface_QueryInterface(t->surface,&IID_IDirect3DTexture2,(void **)&tex);
        if (SUCCEEDED(hr)) hr=IDirect3DTexture2_GetHandle(tex,r.device,&t->handle);
        DROP(tex);
        if (FAILED(hr)) { drop_gpu(t); return FALSE; }
    }
    t->indexed8=palette!=NULL;
    t->uploaded=TRUE;
    t->paletteId=palettes[slot].id;
    return TRUE;
}

static BOOL bind_selected(Texture *t)
{
    if (t && t->source==blankPixels) t=&blankTile;
    if (!r.textured || !t || !t->source || !r.device) return bind_texture_handle(0);
    const DDPIXELFORMAT *fmt=&formats[format_class(t->format)];
    BOOL paletteChanged=(t->format==PAL8 || t->format==AP88) && t->paletteId!=palettes[slot].id;
    /* An RGB color key can match several unrelated palette indices. A texture
       that needs keying or a changing palette uses the original RGB path. */
    if (t->indexed8 && (paletteChanged || !key_disabled())) {
        end_scene();
        if (!bind_texture_handle(0)) return FALSE;
        drop_gpu(t);
        t->preferRGB=TRUE;
    }
    if (!t->uploaded || paletteChanged) {
        BOOL ready=FALSE;
        if (t->format==PAL8 && indexedFormat.dwSize && palettes[slot].id &&
            !t->preferRGB && (t->indexed8 || !t->surface) && key_disabled()) {
            IDirectDrawPalette *palette=native_palette();
            ready=palette && upload(t,&indexedFormat,palette);
            if (!ready) t->preferRGB=TRUE;
        }
        if (!ready && !upload(t,fmt,NULL)) return FALSE;
    }
    touch_resident(t);
    if (t->indexed8) {
        if (bind_texture_handle(t->handle)) return TRUE;
        end_scene();
        if (!bind_texture_handle(0)) return FALSE;
        drop_gpu(t);
        t->preferRGB=TRUE;
        if (!upload(t,fmt,NULL)) return FALSE;
        touch_resident(t);
    }
    if ((!t->keyed || r.key!=t->lastKey) && !key_disabled()) {
        DWORD pixel=pack(fmt,r.key)&~fmt->dwRGBAlphaBitMask;
        DDCOLORKEY ck={pixel,pixel};
        flush();
        HRESULT hr=IDirectDrawSurface_SetColorKey(t->surface,DDCKEY_SRCBLT,&ck);
        t->keyed=SUCCEEDED(hr);
        if (t->keyed) t->lastKey=r.key;
        else retryTexture=TRUE;
    }
    if (bind_texture_handle(t->handle)) return TRUE;
    end_scene();
    return bind_texture_handle(t->handle);
}

void texture_bind(void)
{
    /* Retire a failed batch before accepting a new handle. Retry on the
       next selection or frame instead of re-uploading for every triangle. */
    if (textureUnavailable) flush();
    retryTexture=FALSE;
    textureDirty=FALSE;
    if (!bind_selected(selected)) {
        flush();
        textureUnavailable=retryTexture=TRUE;
    } else textureUnavailable=FALSE;
}
int API engineSelectTexture(Texture *t)
{
    BOOL textured=t!=NULL;
    if (retryTexture) textureDirty=TRUE;
    if (selected!=t) {
        selected=t;
        blankTexture=t && t->source==blankPixels && formats[1].dwRGBAlphaBitMask;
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

BOOL select_track_logo(Texture *logo)
{
    if (!logo || !logo->source || !r.device) return FALSE;
    engineSelectTexture(logo);
    if (textureDirty) texture_bind();
    return !textureUnavailable && logo->uploaded && logo->handle;
}

BOOL select_menu_page(const WORD *pixels, unsigned columns)
{
    if (pageDisabled || !native_layout(&formats[0],RGB565) ||
        texture_size(MENU_PAGE,r.caps.dwMinTextureWidth,r.caps.dwMaxTextureWidth)!=MENU_PAGE ||
        texture_size(MENU_PAGE,r.caps.dwMinTextureHeight,r.caps.dwMaxTextureHeight)!=MENU_PAGE)
        return FALSE;
    pageColumns=columns;
    menuPage.source=(BYTE *)pixels;
    menuPage.uploaded=FALSE;
    textureDirty=TRUE;
    engineSelectTexture(&menuPage);
    if (textureDirty) texture_bind();
    menuPage.source=NULL;
    if (!textureUnavailable && menuPage.uploaded) return TRUE;
    pageDisabled=TRUE;
    drop_gpu(&menuPage);
    return FALSE;
}

void API effectKeyEnabled(BOOL on)
{
    BOOL wasDisabled=key_disabled();
    state(D3DRENDERSTATE_COLORKEYENABLE,!!on);
    if (on && selected && wasDisabled) textureDirty=TRUE;
}

void API effectKeyColor(DWORD color)
{
    if (color!=r.key) { r.key=color; textureDirty=TRUE; }
}

void texture_address(DWORD u,DWORD v)
{
    clampPending=FALSE;
    if (r.caps.dpcTriCaps.dwTextureAddressCaps&D3DPTADDRESSCAPS_INDEPENDENTUV) {
        state(D3DRENDERSTATE_TEXTUREADDRESSU,u);
        state(D3DRENDERSTATE_TEXTUREADDRESSV,v);
    } else state(D3DRENDERSTATE_TEXTUREADDRESS,u);
}

void API effectWrap(void)  { texture_address(D3DTADDRESS_WRAP,D3DTADDRESS_WRAP); }
/* The next material may immediately request wrap again. Restore clamp
   only at the next actual draw or at the scene boundary. */
void API effectClamp(void) { clampPending=TRUE; }
