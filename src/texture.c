#include "renderer.h"

typedef struct Texture {
    struct Texture *next;
    DWORD addr, end, used, paletteId, lastKey;
    int width, height, format;
    BYTE *source;
    IDirectDrawSurface *surface;
    D3DTEXTUREHANDLE handle;
    BOOL uploaded, keyed, requiresStaging;
} Texture;
static Texture *buckets[127], *selected;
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
static unsigned hash_addr(DWORD a) { return (a>>3)%127; }
static Texture *find_texture(DWORD a)
{
    for (Texture *t=buckets[hash_addr(a)]; t; t=t->next) if (t->addr==a) return t;
    return NULL;
}
static void drop_gpu(Texture *t)
{
    if (t->handle && t==selected) state(D3DRENDERSTATE_TEXTUREHANDLE,0);
    DROP(t->surface);
    t->handle=0;
    t->uploaded=t->keyed=FALSE;
}
static void erase(Texture **link)
{
    Texture *t=*link;
    drop_gpu(t);
    if (selected==t) selected=NULL;
    *link=t->next;
    free_bytes(t->source);
    free_bytes(t);
}
void texture_cleanup(void)
{
    for (unsigned i=0;i<127;++i) while (buckets[i]) erase(&buckets[i]);
    selected=NULL;
    textureDirty=FALSE;
    serial=clockTick=slot=0;
    memset(palettes,0,sizeof(palettes));
}
void texture_lost(void)
{
    for (unsigned i=0;i<127;++i)
        for (Texture *t=buckets[i];t;t=t->next) drop_gpu(t);
    textureDirty=TRUE;
}
static BOOL evict(Texture *protect)
{
    Texture *old=NULL;
    for (unsigned i=0;i<127;++i) for (Texture *t=buckets[i];t;t=t->next)
        if (t!=protect && t->surface && (!old || clockTick-t->used>clockTick-old->used)) old=t;
    if (!old) return FALSE;
    end_scene();
    drop_gpu(old);
    return TRUE;
}
static int max_one(int v) { return v>1?v:1; }
static BOOL dimensions(int lod,int aspect,int *w,int *h)
{
    if ((unsigned)lod>8 || (unsigned)aspect>6) return FALSE;
    *w=*h=256>>lod;
    if (aspect>3) *w=max_one(*w>>(aspect-3));
    if (aspect<3) *h=max_one(*h>>(3-aspect));
    return TRUE;
}
DWORD API grTexCalcMemRequired(int small,int large,int aspect,int fmt)
{
    int start=small<large?small:large, stop=small>large?small:large;
    DWORD size=0;
    if (start<0 || stop>8) return 0;
    for (int lod=start;lod<=stop;++lod) {
        int w,h;
        if (!dimensions(lod,aspect,&w,&h)) return 0;
        size+=w*h*(fmt>=8?2:1);
    }
    return (size+7)&~7u;
}
DWORD API grTexMinAddress(int tmu) { (void)tmu; return 0; }
DWORD API grTexMaxAddress(int tmu) { (void)tmu; return TMU_BYTES-8; }

void API grTexDownloadMipMap(int unit,DWORD a,int both,const TexInfo *info)
{
    (void)unit; (void)both;
    int w,h;
    if (!info || !info->data || !dimensions(info->largeLod,info->aspect,&w,&h)) return;
    DWORD size=w*h*(info->format>=8?2:1);
    if (a>=TMU_BYTES || size>TMU_BYTES-a) return;
    Texture *t=find_texture(a);
    if (t && t->width==w && t->height==h && t->format==info->format) {
        flush();
        memcpy(t->source,info->data,size);
        t->uploaded=FALSE;
        if (t==selected) textureDirty=TRUE;
        return;
    }
    /* The engine resets its allocator between scenes. Remove old images
       covering reused texture addresses so memory follows the live set. */
    for (unsigned i=0;i<127;++i) {
        Texture **link=&buckets[i];
        while (*link) {
            if ((*link)->addr<a+size && a<(*link)->end) { flush(); erase(link); }
            else link=&(*link)->next;
        }
    }
    t=alloc_bytes(sizeof(*t));
    if (!t) { diag("Texture bookkeeping",E_OUTOFMEMORY); return; }
    t->source=alloc_bytes(size);
    if (!t->source) { free_bytes(t); diag("Texture backing",E_OUTOFMEMORY); return; }
    t->addr=a; t->end=a+size; t->width=w; t->height=h; t->format=info->format;
    memcpy(t->source,info->data,size);
    unsigned i=hash_addr(a);
    t->next=buckets[i]; buckets[i]=t;
}
void API grTexDownloadTable(int unit,int type,const DWORD *palette)
{
    (void)unit;
    if (type!=2 || !palette) return;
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

static unsigned mask_bits(DWORD m)
{
    unsigned n=0;
    while (m) { m&=m-1; ++n; }
    return n;
}
static const DDPIXELFORMAT *choose_format(int format)
{
    int alpha = format==11?1:format==12 || format==4?4:format==14?8:0;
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
    unsigned v=t->format>=8?((const WORD *)t->source)[pos]:t->source[pos];
    unsigned a=255,red=0,g=0,b=0;
    switch (t->format) {
    case 5: return 0xff000000|(palettes[slot].colors[v]&0xffffff);
    case 14: return ((v&0xff00)<<16)|(palettes[slot].colors[v&255]&0xffffff);
    case 10: red=five(v>>11); g=six((v>>5)&63); b=five(v&31); break;
    case 11: a=(v>>15)*255; red=five((v>>10)&31); g=five((v>>5)&31); b=five(v&31); break;
    case 12: a=(v>>12)*17; red=((v>>8)&15)*17; g=((v>>4)&15)*17; b=(v&15)*17; break;
    case 4: a=(v>>4)*17; red=g=b=(v&15)*17; break;
    case 0: red=(v>>5)*255/7; g=((v>>2)&7)*255/7; b=(v&3)*85; break;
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

    BOOL direct=fmt->dwRGBBitCount==16 && ((t->format==10 && fmt->dwRBitMask==0xf800 && fmt->dwGBitMask==0x7e0) ||
        (t->format==11 && fmt->dwRGBAlphaBitMask==0x8000 && fmt->dwRBitMask==0x7c00) ||
        (t->format==12 && fmt->dwRGBAlphaBitMask==0xf000 && fmt->dwRBitMask==0xf00));
    DWORD lut[256];
    if (t->format==5) for (unsigned i=0;i<256;++i) lut[i]=pack(fmt,palettes[slot].colors[i]|0xff000000);
    for (int y=0;y<h;++y) {
        BYTE *line=(BYTE *)locked.lpSurface+y*locked.lPitch;
        unsigned base=(y*t->height/h)*t->width;
        if (direct && w==t->width) { memcpy(line,t->source+base*2,w*2); continue; }
        for (int x=0;x<w;++x) {
            unsigned pos=base+x*t->width/w;
            DWORD out=t->format==5?lut[t->source[pos]]:pack(fmt,unpack(t,pos));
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
    if (!r.textured || !t || !r.device) { state(D3DRENDERSTATE_TEXTUREHANDLE,0); return; }
    t->used=++clockTick;
    if (!t->uploaded || ((t->format==5 || t->format==14) && t->paletteId!=palettes[slot].id)) {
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
void API grTexSource(int unit,DWORD addr,int both,const TexInfo *info)
{
    (void)unit; (void)both;
    Texture *t=find_texture(addr);
    if (selected!=t) { selected=t; textureDirty=TRUE; }
    if (!info) return;
    r.uvScaleX=(1u<<(info->aspect>3 && info->aspect<=6?info->aspect-3:0))/256.0f;
    r.uvScaleY=(1u<<(info->aspect>=0 && info->aspect<3?3-info->aspect:0))/256.0f;
    r.nativeU=255.0f*r.uvScaleX;
    r.nativeV=255.0f*r.uvScaleY;
}
void API grChromakeyValue(DWORD color) { if (color!=r.key) { r.key=color; textureDirty=TRUE; } }
void API grTexFilterMode(int unit,int min,int mag)
{
    (void)unit;
    BOOL linear=!!(r.caps.dpcTriCaps.dwTextureFilterCaps&D3DPTFILTERCAPS_LINEAR);
    state(D3DRENDERSTATE_TEXTUREMIN,min&&linear?D3DFILTER_LINEAR:D3DFILTER_NEAREST);
    state(D3DRENDERSTATE_TEXTUREMAG,mag&&linear?D3DFILTER_LINEAR:D3DFILTER_NEAREST);
}
void API grTexClampMode(int unit,int s,int t)
{
    (void)unit;
    DWORD u=s?D3DTADDRESS_CLAMP:D3DTADDRESS_WRAP, v=t?D3DTADDRESS_CLAMP:D3DTADDRESS_WRAP;
    if (r.caps.dpcTriCaps.dwTextureAddressCaps&D3DPTADDRESSCAPS_INDEPENDENTUV) {
        state(D3DRENDERSTATE_TEXTUREADDRESSU,u);
        state(D3DRENDERSTATE_TEXTUREADDRESSV,v);
    } else state(D3DRENDERSTATE_TEXTUREADDRESS,u);
}
/* The game configures one TMU, local texture color/alpha and base-level sampling. */
void API grTexCombineFunction(int unit,int fn) { (void)unit; (void)fn; }
void API grTexCombine(int u,int rf,int rs,int af,int as,int ri,int ai)
{ (void)u; (void)rf; (void)rs; (void)af; (void)as; (void)ri; (void)ai; }
void API grTexMipMapMode(int unit,int mode,int blend) { (void)unit; (void)mode; (void)blend; }
