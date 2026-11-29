#include "renderer.h"

#define BATCH_SIZE 192
#define SNAP 786432.0f
static D3DTLVERTEX batch[BATCH_SIZE];
static unsigned count;
static D3DPRIMITIVETYPE topology;
static BYTE fogTable[65];
static DWORD fogColor;
static BOOL vertexFog;
static WORD oldGamma[3][256];
typedef BOOL (WINAPI *GammaCall)(HDC, void *);
static GammaCall setGamma;
static BOOL gammaSaved;

void flush(void)
{
    if (!count) return;
    HRESULT h = DD_OK;
    if (!r.inScene) {
        h = IDirect3DDevice2_BeginScene(r.device);
        r.inScene = SUCCEEDED(h);
    }
    if (SUCCEEDED(h)) h = IDirect3DDevice2_DrawPrimitive(r.device, topology, D3DVT_TLVERTEX,
                              batch, count, D3DDP_DONOTCLIP | D3DDP_DONOTUPDATEEXTENTS | D3DDP_WAIT);
    if (FAILED(h) && h != DDERR_SURFACELOST) diag("DrawPrimitive / BeginScene", h);
    count = 0;
}

void end_scene(void)
{
    flush();
    if (r.inScene) {
        HRESULT h = IDirect3DDevice2_EndScene(r.device);
        if (FAILED(h) && h != DDERR_SURFACELOST) diag("EndScene", h);
        r.inScene = FALSE;
    }
}

static int integer(float f)
{
    int n;
    __asm__("fistpl %0" : "=m"(n) : "t"(f) : "st");
    return n;
}
static unsigned byte_value(float f)
{
    int n = integer(f);
    return (unsigned)n <= 255u ? (unsigned)n : n < 0 ? 0u : 255u;
}

static unsigned fog_amount(unsigned q, float alpha)
{
    if (r.fogMode == 1) return byte_value(alpha);
    if (q <= 0x37800000) return fogTable[63]; /* 2^-16 */
    if (q >= 0x3f800000) return fogTable[0];
    unsigned distance = 0x3f800000u - q;
    unsigned i = distance >> 21, frac = (distance >> 13) & 255;
    return (fogTable[i] * (256-frac) + fogTable[i+1] * frac) >> 8;
}

static void convert(D3DTLVERTEX *out, const GameVertex *v)
{
    float q = v->oow;
    union { float f; unsigned u; } bits = {q > 0 ? q : 0};
    out->sx = (v->x - SNAP) * r.scaleX - 0.5f;
    out->sy = (v->y - SNAP) * r.scaleY - 0.5f;
    float z = v->ooz * (1.0f/65535.0f);
    if (r.depthMode == 2) {
        unsigned b = bits.u;
        if (b > 0x3f800000) b = 0x3f800000;
        if (b < 0x37800000) b = 0x37800000;
        z = (float)(0x3f800000u-b) * (1.0f/134217728.0f);
    }
    z += r.bias * (1.0f/65535.0f);
    out->sz = z < 0 ? 0 : z > 1 ? 1 : z;
    out->rhw = q > 0 ? q : 1.0f;
    out->tu = out->tv = 0;
    if (r.textured && q > 0) {
        float w = 1.0f/q;
        out->tu = v->sow * w * r.uvScaleX;
        out->tv = v->tow * w * r.uvScaleY;
    }
    unsigned red = byte_value(v->r), green = byte_value(v->g), blue = byte_value(v->b);
    unsigned f = r.fogMode ? fog_amount(bits.u, v->a) : 0;
    if (f && !vertexFog) {
        red = (red*(255-f) + ((fogColor >> 16)&255)*f + 127)/255;
        green = (green*(255-f) + ((fogColor >> 8)&255)*f + 127)/255;
        blue = (blue*(255-f) + (fogColor&255)*f + 127)/255;
    }
    out->color = (byte_value(v->a)<<24) | (red<<16) | (green<<8) | blue;
    out->specular = (255u - f) << 24;
}

static int flags(const GameVertex *v)
{
    float x = v->x - SNAP, y = v->y - SNAP;
    return (x < r.clip.left) | ((x > r.clip.right)<<1) |
           ((y < r.clip.top)<<2) | ((y > r.clip.bottom)<<3);
}

static GameVertex crossing(const GameVertex *a, const GameVertex *b, unsigned edge)
{
    float ax = a->x - SNAP, ay = a->y - SNAP;
    float bound[] = {r.clip.left, r.clip.right, r.clip.top, r.clip.bottom};
    float t = edge < 2 ? (bound[edge]-ax)/(b->x-a->x) : (bound[edge]-ay)/(b->y-a->y);
#define LERP(field) a->field + t*(b->field-a->field)
    GameVertex o = {LERP(x), LERP(y), 0, LERP(r), LERP(g), LERP(b), LERP(ooz),
                    LERP(a), LERP(oow), LERP(sow), LERP(tow)};
#undef LERP
    if (edge < 2) o.x = SNAP + bound[edge]; else o.y = SNAP + bound[edge];
    return o;
}

static void reserve(D3DPRIMITIVETYPE type, unsigned n)
{
    if (textureDirty) texture_bind();
    if (topology != type || count+n > BATCH_SIZE) flush();
    topology = type;
}

static void tri(const GameVertex *a, const GameVertex *b, const GameVertex *c)
{
    reserve(D3DPT_TRIANGLELIST, 3);
    convert(&batch[count++], a);
    convert(&batch[count++], b);
    convert(&batch[count++], c);
}

void API grDrawTriangle(const GameVertex *a, const GameVertex *b, const GameVertex *c)
{
    if (!r.device) return;
    int fa = flags(a), fb = flags(b), fc = flags(c);
    int outside = fa | fb | fc;
    if (!outside) { tri(a,b,c); return; }
    if (fa & fb & fc) return;
    GameVertex p[2][8];
    p[0][0]=*a; p[0][1]=*b; p[0][2]=*c;
    unsigned n=3, src=0;
    for (unsigned edge=0; edge<4 && n; ++edge) {
        unsigned bit=1u<<edge;
        if (!(outside & bit)) continue;
        unsigned dst=1-src, next=0;
        GameVertex *last=&p[src][n-1];
        int lastOut=flags(last)&bit;
        for (unsigned i=0; i<n; ++i) {
            GameVertex *cur=&p[src][i];
            int nowOut=flags(cur)&bit;
            if (nowOut != lastOut) p[dst][next++] = crossing(last,cur,edge);
            if (!nowOut) p[dst][next++] = *cur;
            last=cur; lastOut=nowOut;
        }
        src=dst; n=next;
    }
    for (unsigned i=2; i<n; ++i) tri(&p[src][0],&p[src][i-1],&p[src][i]);
}

void API grDrawLine(const GameVertex *a, const GameVertex *b)
{
    if (!r.device) return;
    GameVertex p=*a, q=*b;
    for (unsigned edge=0; edge<4; ++edge) {
        int f=flags(&p), g=flags(&q), bit=1<<edge;
        if (f & g) return;
        if (f & bit) p=crossing(&p,&q,edge);
        else if (g & bit) q=crossing(&q,&p,edge);
    }
    reserve(D3DPT_LINELIST,2);
    convert(&batch[count++],&p);
    convert(&batch[count++],&q);
}

void API grDrawPoint(const GameVertex *a)
{
    if (!r.device || flags(a)) return;
    reserve(D3DPT_POINTLIST,1);
    convert(&batch[count++],a);
}

void API grClipWindow(DWORD x, DWORD y, DWORD right, DWORD bottom)
{
    r.clip.left = x < r.logicalWidth ? x : r.logicalWidth;
    r.clip.top = y < r.logicalHeight ? y : r.logicalHeight;
    r.clip.right = right < r.logicalWidth ? right : r.logicalWidth;
    r.clip.bottom = bottom < r.logicalHeight ? bottom : r.logicalHeight;
}

void API grRenderBuffer(int buffer)
{
    BOOL front = buffer == 0;
    if (!r.device || front == r.usingFront) return;
    end_scene();
    HRESULT h = IDirect3DDevice2_SetRenderTarget(r.device, front ? r.front : r.back, 0);
    if (SUCCEEDED(h)) r.usingFront = front;
    else diag("Select render buffer", h);
}

void API grBufferClear(DWORD color, DWORD alpha, DWORD depth)
{
    (void)alpha;
    if (!r.device) return;
    end_scene();
    RECT rect = {integer(r.clip.left*r.scaleX), integer(r.clip.top*r.scaleY),
                 integer(r.clip.right*r.scaleX), integer(r.clip.bottom*r.scaleY)};
    if (rect.right <= rect.left || rect.bottom <= rect.top) return;
    DDBLTFX fx = {0};
    fx.dwSize = sizeof(fx);
    DWORD red=(color>>16)&255, green=(color>>8)&255, blue=color&255;
    fx.dwFillColor = r.screen.dwGBitMask == 0x7e0 ?
        ((red>>3)<<11)|((green>>2)<<5)|(blue>>3) : ((red>>3)<<10)|((green>>3)<<5)|(blue>>3);
    HRESULT h = IDirectDrawSurface_Blt(r.usingFront?r.front:r.back, &rect, NULL, NULL, DDBLT_COLORFILL|DDBLT_WAIT,&fx);
    if (FAILED(h) && h != DDERR_SURFACELOST) diag("Clear color", h);
    if (depth == 65535 && !r.usingFront) {
        D3DRECT box = {.x1=rect.left, .y1=rect.top, .x2=rect.right, .y2=rect.bottom};
        h = IDirect3DViewport2_Clear(r.viewport,1,&box,D3DCLEAR_ZBUFFER);
        if (SUCCEEDED(h)) return;
    }
    fx.dwFillDepth = depth;
    h=IDirectDrawSurface_Blt(r.depth,&rect,NULL,NULL,DDBLT_DEPTHFILL|DDBLT_WAIT,&fx);
    if (FAILED(h) && h != DDERR_SURFACELOST) diag("Clear depth",h);
}

void API grColorCombine(int fn,int factor,int local,int other,int invert)
{
    (void)factor; (void)local; (void)invert;
    BOOL tex = fn == 3 && other == 1;
    if (r.textured != tex) { flush(); r.textured=tex; texture_bind(); }
}
void API grAlphaCombine(int fn,int factor,int local,int other,int invert)
{
    (void)factor; (void)local; (void)invert;
    BOOL modAlpha = fn == 3 && other == 1;
    DWORD caps = r.caps.dpcTriCaps.dwTextureBlendCaps;
    state(D3DRENDERSTATE_TEXTUREMAPBLEND, modAlpha && (caps & D3DPTBLENDCAPS_MODULATEALPHA)
                ? D3DTBLEND_MODULATEALPHA : D3DTBLEND_MODULATE);
}
void API grAlphaBlendFunction(int src,int dst,int sa,int da)
{
    (void)sa; (void)da;
    static const BYTE blend[] = {D3DBLEND_ZERO,D3DBLEND_SRCALPHA,D3DBLEND_SRCCOLOR,
        D3DBLEND_DESTALPHA,D3DBLEND_ONE,D3DBLEND_INVSRCALPHA,D3DBLEND_INVSRCCOLOR,D3DBLEND_INVDESTALPHA};
    if ((unsigned)src>=8 || (unsigned)dst>=8) return;
    state(D3DRENDERSTATE_SRCBLEND,src==2?D3DBLEND_DESTCOLOR:src==6?D3DBLEND_INVDESTCOLOR:blend[src]);
    state(D3DRENDERSTATE_DESTBLEND,blend[dst]);
    state(D3DRENDERSTATE_ALPHABLENDENABLE,src!=4 || dst!=0);
}
void API grAlphaTestFunction(int f)
{
    state(D3DRENDERSTATE_ALPHAFUNC,1+(f&7));
    state(D3DRENDERSTATE_ALPHATESTENABLE,f!=7);
}
void API grAlphaTestReferenceValue(DWORD a) { state(D3DRENDERSTATE_ALPHAREF,a&255); }
void API grCullMode(int mode)
{
    state(D3DRENDERSTATE_CULLMODE, mode==1?D3DCULL_CCW:mode==2?D3DCULL_CW:D3DCULL_NONE);
}
void API grDepthBiasLevel(int bias) { r.bias=(short)bias; }
void API grDepthBufferMode(int m) { r.depthMode=m; state(D3DRENDERSTATE_ZENABLE,!!m); }
void API grDepthMask(BOOL on) { state(D3DRENDERSTATE_ZWRITEENABLE,!!on); }
void API grDepthBufferFunction(int f) { state(D3DRENDERSTATE_ZFUNC,1+(f&7)); }
void API grDitherMode(int m) { state(D3DRENDERSTATE_DITHERENABLE,!!m); }
void API grChromakeyMode(int m) { state(D3DRENDERSTATE_COLORKEYENABLE,!!m); }
void API grFogColorValue(DWORD c) { fogColor=c; state(D3DRENDERSTATE_FOGCOLOR,c & 0xffffff); }
void API grFogMode(int m)
{
    r.fogMode=m&255;
    vertexFog=!!(r.caps.dpcTriCaps.dwRasterCaps & D3DPRASTERCAPS_FOGVERTEX);
    state(D3DRENDERSTATE_FOGENABLE,!!r.fogMode && vertexFog);
}
void API grFogTable(const BYTE *t) { if (t) { memcpy(fogTable,t,64); fogTable[64]=t[63]; } }

void API guFogGenerateExp(BYTE *table,float density)
{
    /* Glide normalizes the exponential curve at the final table entry. */
    if (!table) return;
    if (!(density>0)) { memset(table,0,64); return; }
    float k=-1.44269504f*density;
    float end=1.0f-pow2f_x87(k*(32768.0f*8/5));
    for (int i=0; i<64; ++i) {
        float w=(float)(8u<<(i>>2))/(8-(i&3));
        table[i]=end>0 ? byte_value((1-pow2f_x87(k*w))*255.0f/end) : 0;
    }
}

void restore_gamma(void)
{
    if (!gammaSaved) return;
    HDC dc=GetDC(NULL);
    if (dc) { setGamma(dc,oldGamma); ReleaseDC(NULL,dc); }
    gammaSaved=FALSE;
}

void API grGammaCorrectionValue(float gamma)
{
    if (!r.front || gamma<=0 || gamma>8) return;
    HMODULE gdi=GetModuleHandleA("GDI32.DLL");
    GammaCall read=(GammaCall)GetProcAddress(gdi,"GetDeviceGammaRamp");
    setGamma=(GammaCall)GetProcAddress(gdi,"SetDeviceGammaRamp");
    if (!read || !setGamma) return;
    HDC dc=GetDC(NULL);
    if (!dc) return;
    if (!gammaSaved) gammaSaved=read(dc,oldGamma);
    if (gammaSaved) {
        WORD ramp[3][256];
        for (int i=0; i<256; ++i) {
            float x = i/255.0f, power = 0;
            if (i) {
                __asm__("fld1; flds %1; fyl2x; fstps %0" : "=m"(power) : "m"(x) : "st","st(1)");
                power=pow2f_x87(power/gamma);
            }
            int idx=byte_value(255*power);
            for (int c=0;c<3;++c) ramp[c][i]=oldGamma[c][idx];
        }
        setGamma(dc,ramp);
    }
    ReleaseDC(NULL,dc);
}
