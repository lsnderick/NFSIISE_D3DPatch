#include "renderer.h"

static struct {
    IDirectDrawSurface *surface;
    DDSURFACEDESC d;
    WORD *shadow, *before;
    WORD *xEdges, *yEdges;
    BOOL direct;
    GameLock descriptor;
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

BOOL framebuffer_start(void)
{
    BOOL native=r.width==r.logicalWidth && r.height==r.logicalHeight;
    lock.direct=native && r.screen.dwGBitMask==0x7e0;
    if (!lock.direct) {
        lock.shadow=alloc_bytes(r.logicalWidth*r.logicalHeight*sizeof(WORD));
        if (!lock.shadow) return FALSE;
    }
    if (native) return TRUE;
    size_t n=r.logicalWidth+1;
    lock.xEdges=alloc_pixels((n+r.logicalHeight+1)*sizeof(WORD));
    if (!lock.xEdges) return TRUE; /* region() can compute edges on demand. */
    lock.yEdges=lock.xEdges+n;
    for (DWORD x=0;x<=r.logicalWidth;++x) lock.xEdges[x]=boundary(x,r.width,r.logicalWidth);
    for (DWORD y=0;y<=r.logicalHeight;++y) lock.yEdges[y]=boundary(y,r.height,r.logicalHeight);
    return TRUE;
}

static void region(BOOL write, WORD *pixels, int stride, DWORD x, DWORD y, DWORD w, DWORD h,
                   WORD *snapshot)
{
    BYTE *origin=lock.d.lpSurface;
    BOOL nativeSize=r.width==r.logicalWidth && r.height==r.logicalHeight;
    BOOL rgb565=r.screen.dwGBitMask==0x7e0;
    BOOL doubleSize=r.width==2*r.logicalWidth && r.height==2*r.logicalHeight;
    for (DWORD row=0;row<h;++row) {
        WORD *line=(WORD *)((BYTE *)pixels+row*stride);
        WORD *saved=snapshot?snapshot+row*w:NULL;
        const WORD *original=write?saved:NULL;
        if (original && !memcmp(original,line,w*2)) continue;
        if (nativeSize) {
            WORD *dst=(WORD *)(origin+(y+row)*lock.d.lPitch);
            dst+=x;
            if (rgb565) {
                if (write) memcpy(dst,line,w*2);
                else memcpy(line,dst,w*2);
            } else if (write) {
                for (DWORD col=0;col<w;++col)
                    if (!original || original[col]!=line[col]) dst[col]=from565(line[col]);
            } else {
                for (DWORD col=0;col<w;++col) line[col]=to565(dst[col]);
            }
            if (!write && saved) memcpy(saved,line,w*2);
            continue;
        }
        int top=lock.yEdges?lock.yEdges[y+row]:boundary(y+row,r.height,r.logicalHeight);
        int bottom=lock.yEdges?lock.yEdges[y+row+1]:boundary(y+row+1,r.height,r.logicalHeight);
        /* During downscaling the last logical row or column can map just
           beyond the surface. Empty write spans have no physical pixels. */
        if (write && top==bottom) continue;
        if (top==(int)r.height) --top;
        WORD *dst=(WORD *)(origin+top*lock.d.lPitch);
        if (!write) {
            /* With no horizontal shrink, every cached left edge is valid.
               Keep the snapshot in the same pass over the logical row. */
            if (lock.xEdges && rgb565 && r.width>=r.logicalWidth) {
                const WORD *edges=lock.xEdges+x;
                if (saved) for (DWORD col=0;col<w;++col) saved[col]=line[col]=dst[edges[col]];
                else for (DWORD col=0;col<w;++col) line[col]=dst[edges[col]];
            } else {
                for (DWORD col=0;col<w;++col) {
                    int left=lock.xEdges?lock.xEdges[x+col]:boundary(x+col,r.width,r.logicalWidth);
                    line[col]=to565(dst[left==(int)r.width?left-1:left]);
                }
                if (saved) memcpy(saved,line,w*2);
            }
            continue;
        }
        /* 640x480 to 1280x960 maps each changed pixel to two pairs.
           Preserve untouched physical samples even within a modified row. */
        if (doubleSize && rgb565) {
            WORD *next=(WORD *)((BYTE *)dst+lock.d.lPitch);
            for (DWORD col=0;col<w;++col) {
                if (original && original[col]==line[col]) continue;
                DWORD pair=line[col]*0x10001u;
                __builtin_memcpy(dst+2*(x+col),&pair,sizeof(pair));
                __builtin_memcpy(next+2*(x+col),&pair,sizeof(pair));
            }
            continue;
        }
        for (DWORD col=0;col<w;++col) {
            if (original && original[col]==line[col]) continue;
            int left=lock.xEdges?lock.xEdges[x+col]:boundary(x+col,r.width,r.logicalWidth);
            int right=lock.xEdges?lock.xEdges[x+col+1]:boundary(x+col+1,r.width,r.logicalWidth);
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
    if (FAILED(hr)) return FALSE;
    lock.surface=s;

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
    free_bytes(lock.xEdges);
    free_bytes(lock.shadow);
    free_bytes(lock.before);
    memset(&lock,0,sizeof(lock));
}

static GameLock *describe(void *pixels, int pitch, DWORD which)
{
    lock.descriptor=(GameLock){pixels,pitch,10,which}; /* Logical RGB565 */
    return &lock.descriptor;
}

/* Two retail callers require a writable pointer even if the driver loses
   its surface. Keep the logical frame available until the next good lock. */
static GameLock *shadow_descriptor(DWORD which)
{
    if (!lock.shadow) lock.shadow=alloc_bytes(r.logicalWidth*r.logicalHeight*sizeof(WORD));
    if (!lock.shadow) {
        engineShutdown();
        MessageBoxA(NULL,"Insufficient memory for the game framebuffer.",
                    "NFS II SE Direct3D",MB_OK|MB_ICONERROR);
        ExitProcess(1);
    }
    return describe(lock.shadow,r.logicalWidth*2,which);
}

/* Window setup only copies the pointer and pitch. Avoid reading the display,
   taking a snapshot and scanning it twice before the first frame. */
GameLock *API engineDescribeBuffer(unsigned buffer)
{
    engineBuffer(buffer);
    DWORD which=buffer-1;
    if (lock.direct && begin_lock(which,0)) {
        GameLock *info=describe(lock.d.lpSurface,lock.d.lPitch,which);
        unlock_surface();
        return info;
    }
    return shadow_descriptor(which);
}

static GameLock *lock_buffer(DWORD which)
{
    if (!begin_lock(which,0)) return NULL;
    if (lock.direct) return describe(lock.d.lpSurface,lock.d.lPitch,which);
    size_t bytes=r.logicalWidth*r.logicalHeight*sizeof(WORD);
    if (!lock.before) lock.before=alloc_pixels(bytes);
    if (!lock.before) { unlock_surface(); return NULL; }
    region(FALSE,lock.shadow,r.logicalWidth*2,0,0,r.logicalWidth,r.logicalHeight,lock.before);
    return describe(lock.shadow,r.logicalWidth*2,which);
}

GameLock *API engineLock(void)
{
    return lock_buffer(r.buffer);
}

GameLock *API engineRequiredLock(void)
{
    GameLock *info=engineLock();
    return info ? info : shadow_descriptor(r.buffer);
}

GameLock *API engineLockBuffer(unsigned buffer)
{
    /* The replay picker saves the visible background. A driver may reject
       the front surface as a 3D target but still allow a DirectDraw lock.
       Keep the last accepted render target and lock the requested surface. */
    engineBuffer(buffer);
    return lock_buffer(buffer-1);
}

BOOL API engineUnlock(GameLock *info)
{
    if (!info) return TRUE;
    if (info!=&lock.descriptor || !lock.surface) return FALSE;
    if (!lock.direct)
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
BOOL API engineRead(DWORD x,DWORD y,DWORD w,DWORD h,void *pixels)
{
    return copy_region(FALSE,r.buffer,x,y,w,h,(int)(2*w),pixels);
}
BOOL API engineWrite(DWORD x,DWORD y,DWORD w,DWORD h,void *pixels)
{
    return copy_region(TRUE,r.buffer,x,y,w,h,(int)(2*w),pixels);
}
