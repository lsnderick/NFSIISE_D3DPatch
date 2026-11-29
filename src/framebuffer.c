#include "renderer.h"

static struct {
    IDirectDrawSurface *surface;
    DDSURFACEDESC d;
    WORD *shadow, *before;
    BOOL direct;
    DWORD which;
} lock;

static WORD to565(WORD v)
{
    if (r.screen.dwGBitMask==0x7e0) return v;
    return ((v&0x7fe0)<<1) | ((v&0x0200)>>4) | (v&31);
}
static WORD from565(WORD v)
{
    return r.screen.dwGBitMask==0x7e0 ? v : ((v>>1)&0x7fe0)|(v&31);
}

static int boundary(DWORD pos, DWORD physical, DWORD logical)
{
    return (pos*physical + logical-1)/logical;
}

static void region(BOOL write, WORD *pixels, int stride, DWORD x, DWORD y, DWORD w, DWORD h,
                   const WORD *before)
{
    BYTE *origin=lock.d.lpSurface;
    BOOL native = r.width==r.logicalWidth && r.height==r.logicalHeight && r.screen.dwGBitMask==0x7e0;
    for (DWORD row=0;row<h;++row) {
        WORD *line=(WORD *)((BYTE *)pixels+row*stride);
        const WORD *original=before?before+row*w:NULL;
        if (original && !memcmp(original,line,w*2)) continue;
        int top=boundary(y+row,r.height,r.logicalHeight);
        int bottom=boundary(y+row+1,r.height,r.logicalHeight);
        WORD *dst=(WORD *)(origin+top*lock.d.lPitch);
        if (native) {
            if (write) memcpy(dst+x,line,w*2);
            else memcpy(line,dst+x,w*2);
            continue;
        }
        for (DWORD col=0;col<w;++col) {
            int left=boundary(x+col,r.width,r.logicalWidth);
            if (!write) { line[col]=to565(dst[left]); continue; }
            if (original && original[col]==line[col]) continue;
            int right=boundary(x+col+1,r.width,r.logicalWidth);
            WORD color=from565(line[col]);
            for (int py=top;py<bottom;++py) {
                WORD *target=(WORD *)(origin+py*lock.d.lPitch);
                for (int px=left;px<right;++px) target[px]=color;
            }
        }
    }
}
static BOOL begin_lock(DWORD which, DWORD flags)
{
    if (lock.surface || !r.device || which>1) return FALSE;
    end_scene();
    IDirectDrawSurface *s=which==0?r.front:r.back;
    memset(&lock.d,0,sizeof(lock.d));
    lock.d.dwSize=sizeof(lock.d);
    HRESULT hr=IDirectDrawSurface_Lock(s,NULL,&lock.d,DDLOCK_WAIT|flags,NULL);
    if (FAILED(hr)) { if (hr!=DDERR_SURFACELOST) diag("Framebuffer lock",hr); return FALSE; }
    lock.surface=s;
    lock.which=which;
    return TRUE;
}
static BOOL unlock_surface(void)
{
    HRESULT hr=IDirectDrawSurface_Unlock(lock.surface,lock.d.lpSurface);
    lock.surface=NULL;
    return SUCCEEDED(hr);
}
void framebuffer_cleanup(void)
{
    if (lock.surface) unlock_surface();
    free_bytes(lock.shadow);
    free_bytes(lock.before);
    memset(&lock,0,sizeof(lock));
}

BOOL API grLfbLock(int type,DWORD which,int fmt,int origin,BOOL pipeline,LfbInfo *info)
{
    (void)pipeline;
    if (!info || info->size!=sizeof(*info) || origin!=0 || (fmt!=0 && fmt!=255)) return FALSE;
    if (!begin_lock(which,0)) return FALSE;
    lock.direct = r.width==r.logicalWidth && r.height==r.logicalHeight && r.screen.dwGBitMask==0x7e0;
    if (lock.direct) {
        info->pixels=lock.d.lpSurface;
        info->pitch=lock.d.lPitch;
    } else {
        size_t bytes=r.logicalWidth*r.logicalHeight*2;
        if (!lock.shadow) lock.shadow=alloc_bytes(bytes);
        if ((type&1) && !lock.before) lock.before=alloc_bytes(bytes);
        if (!lock.shadow || ((type&1) && !lock.before)) { unlock_surface(); return FALSE; }
        region(FALSE,lock.shadow,r.logicalWidth*2,0,0,r.logicalWidth,r.logicalHeight,NULL);
        if (type&1) memcpy(lock.before,lock.shadow,bytes);
        info->pixels=lock.shadow;
        info->pitch=r.logicalWidth*2;
    }
    info->format=0; info->origin=0;
    return TRUE;
}

BOOL API grLfbUnlock(int type,DWORD which)
{
    if (!lock.surface || lock.which!=which) return FALSE;
    if ((type&1) && !lock.direct)
        region(TRUE,lock.shadow,r.logicalWidth*2,0,0,r.logicalWidth,r.logicalHeight,lock.before);
    return unlock_surface();
}
static BOOL copy_region(BOOL write,DWORD which,DWORD x,DWORD y,DWORD w,DWORD h,int stride,void *pixels)
{
    if (!pixels || x>=r.logicalWidth || y>=r.logicalHeight ||
        w>r.logicalWidth-x || h>r.logicalHeight-y || stride<(int)(2*w)) return FALSE;
    if (!begin_lock(which,write?0:DDLOCK_READONLY)) return FALSE;
    region(write,pixels,stride,x,y,w,h,NULL);
    return unlock_surface();
}
BOOL API grLfbReadRegion(DWORD b,DWORD x,DWORD y,DWORD w,DWORD h,int stride,void *p)
{
    return copy_region(FALSE,b,x,y,w,h,stride,p);
}
BOOL API grLfbWriteRegion(DWORD b,DWORD x,DWORD y,int fmt,DWORD w,DWORD h,int stride,void *p)
{
    return fmt==0 && copy_region(TRUE,b,x,y,w,h,stride,p);
}
