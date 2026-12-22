#include "renderer.h"

#define BATCH_SIZE 192
#define SNAP 786432.0f
static D3DTLVERTEX batch[BATCH_SIZE];
static unsigned count, indexCount;
static WORD indices[3*BATCH_SIZE];
static unsigned batchEpoch=1;
static D3DPRIMITIVETYPE topology;
static BYTE fogTable[65];
static DWORD fogColor;
static BOOL vertexFog;
typedef union { DDGAMMARAMP dd; WORD channel[3][256]; } GammaRamp;
static GammaRamp oldGamma;
static IDirectDrawGammaControl *displayGamma;
typedef BOOL (WINAPI *GammaCall)(HDC, void *);
static GammaCall setGamma;
static GammaCall getGamma;
static BOOL gammaResolved, gammaSaved, gammaChanged;
static int appliedStep = -1;
#include "../build/gamma_steps.h"

/* Keep the scratch buffer off the normal flush path. On the first
   indexed draw rejected by an early driver, replay in triangle order. */
static __attribute__((noinline)) void replay_indexed(DWORD flags)
{
    enum { CHUNK=48 };
    D3DTLVERTEX expanded[CHUNK];
    for (unsigned i=0; i<indexCount; i+=CHUNK) {
        unsigned n=indexCount-i;
        if (n>CHUNK) n=CHUNK;
        for (unsigned j=0;j<n;++j) expanded[j]=batch[indices[i+j]];
        if (FAILED(IDirect3DDevice2_DrawPrimitive(r.device,topology,D3DVT_TLVERTEX,
                                                  expanded,n,flags))) return;
    }
    r.noIndexed=TRUE;
}

void flush(void)
{
    if (!count) return;
    /* A rejected handle must never draw this batch with the previous image. */
    HRESULT h = textureUnavailable ? E_FAIL : DD_OK;
    if (!r.inScene && SUCCEEDED(h)) {
        h = IDirect3DDevice2_BeginScene(r.device);
        r.inScene = SUCCEEDED(h);
    }
    DWORD flags=D3DDP_DONOTCLIP | D3DDP_DONOTUPDATEEXTENTS | D3DDP_WAIT;
    if (SUCCEEDED(h) && indexCount) {
        h=IDirect3DDevice2_DrawIndexedPrimitive(r.device,topology,D3DVT_TLVERTEX,
                                                batch,count,indices,indexCount,flags);
        if (FAILED(h) && h!=DDERR_SURFACELOST) {
            replay_indexed(flags);
        }
    } else if (SUCCEEDED(h))
        IDirect3DDevice2_DrawPrimitive(r.device,topology,D3DVT_TLVERTEX,batch,count,flags);
    indexCount=0;
    count = 0;
    if (!++batchEpoch) ++batchEpoch;
}

void end_scene(void)
{
    flush();
    if (clampPending) texture_address(D3DTADDRESS_CLAMP,D3DTADDRESS_CLAMP);
    if (r.inScene) {
        IDirect3DDevice2_EndScene(r.device);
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

static unsigned fog_amount(unsigned q)
{
    if (q <= 0x37800000) return fogTable[63]; /* 2^-16 */
    if (q >= 0x3f800000) return fogTable[0];
    unsigned distance = 0x3f800000u - q;
    unsigned i = distance >> 21, frac = (distance >> 13) & 255;
    return (fogTable[i] * (256-frac) + fogTable[i+1] * frac) >> 8;
}

/* Geometry callbacks receive the game's screen-space vertices before the
   former hardware frontend expanded colors and premultiplied coordinates. */
typedef struct {
    float x, y, z, q;
    DWORD color, reserved;
    float u, v;
} EngineVertex;
_Static_assert(sizeof(EngineVertex)==32, "retail vertex stride");

typedef union { float f; int32_t bits; } ScreenCoord;
static int32_t clipBounds[4];

typedef struct {
    const EngineVertex *v;
    ScreenCoord x, y;           /* snapped, biased coordinates */
    unsigned outside, epoch, index;
} Corner;

/* The retail x87 store rounds a biased position onto the subpixel grid.
   The four biased viewport bounds are positive IEEE floats. A signed
   integer comparison against each bound gives the same ordering for
   finite coordinates, including positions far off the left/top edges. */
static unsigned outcode(ScreenCoord x, ScreenCoord y)
{
    return (x.bits<clipBounds[0]) | ((x.bits>clipBounds[1])<<1) |
           ((y.bits<clipBounds[2])<<2) | ((y.bits>clipBounds[3])<<3);
}

static Corner corner_at(const EngineVertex *v, float xpos, float ypos)
{
    ScreenCoord x={.f=xpos+SNAP}, y={.f=ypos+SNAP};
    Corner c={v,x,y,outcode(x,y),0,0};
    return c;
}

static Corner corner(const EngineVertex *v)
{
    return corner_at(v, v->x, v->y);
}

static unsigned q_bits(float q)
{
    union { float f; unsigned u; } bits={q>0?q:0};
    return bits.u;
}

static float vertex_depth(float z, float q)
{
    /* The game clips at q=1 near the camera. Reciprocal distance is
       affine in screen space, so Direct3D interpolates the same depth
       across a plane regardless of its triangulation or clipping. */
    if (r.depthMode==2) z=1.0f-q;
    else z *= 65536.0f/65535.0f;
    z += r.bias*(1.0f/65535.0f);
    return z<0?0:z>1?1:z;
}

static void fogged_colors(D3DTLVERTEX *out, DWORD color, float q)
{
    unsigned f=r.fogMode==1 ? color>>24 : fog_amount(q_bits(q));
    out->specular=(255u-f)<<24;
    if (f && !vertexFog) {
        unsigned red=(((color>>16)&255)*(255-f)+((fogColor>>16)&255)*f+127)/255;
        unsigned green=(((color>>8)&255)*(255-f)+((fogColor>>8)&255)*f+127)/255;
        unsigned blue=((color&255)*(255-f)+(fogColor&255)*f+127)/255;
        color=(color&0xff000000)|(red<<16)|(green<<8)|blue;
    }
    out->color=color;
}

static inline void vertex_colors(D3DTLVERTEX *out, DWORD color, float q)
{
    if (r.fogMode) fogged_colors(out,color,q);
    else {
        out->color=color;
        out->specular=0xff000000u;
    }
}

static void prepare_vertex(D3DTLVERTEX *out, const Corner *c)
{
    const EngineVertex *v=c->v;
    out->sx=(c->x.f-SNAP)*r.scaleX-0.5f;
    out->sy=(c->y.f-SNAP)*r.scaleY-0.5f;
    out->sz=vertex_depth(v->z,v->q);
    BOOL positive=v->q>0;
    out->rhw=positive?v->q:1.0f;
    if (r.textured && positive) {
        out->tu=v->u*r.nativeU;
        out->tv=v->v*r.nativeV;
    } else out->tu=out->tv=0;
    vertex_colors(out,v->color,v->q);
}

static void prepare_draw_state(void)
{
    if (clampPending) texture_address(D3DTADDRESS_CLAMP,D3DTADDRESS_CLAMP);
    if (textureDirty) texture_bind();
}

static void reserve(D3DPRIMITIVETYPE type, unsigned n)
{
    prepare_draw_state();
    if (topology!=type || count+n>BATCH_SIZE || indexCount+n>3*BATCH_SIZE) flush();
    if (indexCount)
        for (unsigned i=0;i<n;++i) indices[indexCount++]=(WORD)(count+i);
    topology=type;
}

/* Adjacent primitives in strips, fans and quads can copy shared TL vertices
   while they are still in the batch. A flush invalidates the saved offsets. */
static void emit_corner(Corner *c)
{
    if (c->epoch==batchEpoch) batch[count]=batch[c->index];
    else {
        prepare_vertex(&batch[count],c);
        c->index=count;
        c->epoch=batchEpoch;
    }
    ++count;
}

typedef struct {
    float x,y,z,q,uq,vq;
    float red,green,blue,alpha;
} ClipVertex;

static ClipVertex clip_vertex(const Corner *c)
{
    const EngineVertex *v=c->v;
    ClipVertex p={c->x.f,c->y.f,v->z,v->q,
                  v->u*(255.0f*v->q),v->v*(255.0f*v->q),
                  (float)((v->color>>16)&255),(float)((v->color>>8)&255),
                  (float)(v->color&255),(float)(v->color>>24)};
    return p;
}

static BOOL outside_edge(const ClipVertex *v, unsigned edge)
{
    ScreenCoord pos={.f=edge<2?v->x:v->y};
    return edge&1 ? pos.bits>clipBounds[edge] : pos.bits<clipBounds[edge];
}

static ClipVertex intersect(const ClipVertex *a, const ClipVertex *b, unsigned edge)
{
    const float bounds[]={r.clip.left,r.clip.right,r.clip.top,r.clip.bottom};
    float bound=bounds[edge];
    float t=edge<2?(bound-(a->x-SNAP))/(b->x-a->x):(bound-(a->y-SNAP))/(b->y-a->y);
#define INTERP(member) a->member+t*(b->member-a->member)
    ClipVertex p={INTERP(x),INTERP(y),INTERP(z),INTERP(q),INTERP(uq),INTERP(vq),
                  INTERP(red),INTERP(green),INTERP(blue),INTERP(alpha)};
#undef INTERP
    if (edge<2) p.x=SNAP+bound; else p.y=SNAP+bound;
    return p;
}

static void emit_clipped(const ClipVertex *v)
{
    D3DTLVERTEX *out=&batch[count++];
    out->sx=(v->x-SNAP)*r.scaleX-0.5f;
    out->sy=(v->y-SNAP)*r.scaleY-0.5f;
    out->sz=vertex_depth(v->z,v->q);
    BOOL positive=v->q>0;
    out->rhw=positive?v->q:1.0f;
    if (r.textured && positive) {
        float w=1.0f/v->q;
        out->tu=v->uq*w*r.uvScaleX;
        out->tv=v->vq*w*r.uvScaleY;
    } else out->tu=out->tv=0;
    DWORD color=(byte_value(v->alpha)<<24)|(byte_value(v->red)<<16)|
                (byte_value(v->green)<<8)|byte_value(v->blue);
    vertex_colors(out,color,v->q);
}

/* Preserve earlier ordinary triangles when an indexed primitive joins the
   batch. A driver may switch to ordinary draws during the capacity flush. */
static BOOL reserve_indexed(unsigned vertices, unsigned addedIndices)
{
    prepare_draw_state();
    if (topology!=D3DPT_TRIANGLELIST || count+vertices>BATCH_SIZE ||
        indexCount+addedIndices>3*BATCH_SIZE) flush();
    if (r.noIndexed) return FALSE;
    topology=D3DPT_TRIANGLELIST;
    if (!indexCount)
        for (unsigned i=0;i<count;++i) indices[indexCount++]=(WORD)i;
    return TRUE;
}

static void fan_indices(WORD first, unsigned n, BOOL reverse)
{
    for (unsigned i=1; i+1<n; ++i) {
        indices[indexCount++]=first;
        indices[indexCount++]=first+i+reverse;
        indices[indexCount++]=first+i+1-reverse;
    }
}

static void clipped_triangle(const Corner *a, const Corner *b, const Corner *c, unsigned edges)
{
    /* Intersecting a convex polygon with one half-plane adds at most
       two crossings and one corner. Move pointers, not ten-float vertices. */
    ClipVertex pool[3+2*4];
    const ClipVertex *poly[2][8];
    pool[0]=clip_vertex(a); pool[1]=clip_vertex(b); pool[2]=clip_vertex(c);
    for (unsigned i=0;i<3;++i) poly[0][i]=pool+i;
    unsigned used=3;
    unsigned n=3, src=0;
    for (unsigned edge=0;edge<4 && n;edge++) {
        unsigned bit=1u<<edge;
        if (!(edges&bit)) continue;
        unsigned dst=1-src,next=0;
        const ClipVertex *last=poly[src][n-1];
        BOOL lastOut=outside_edge(last,edge);
        for (unsigned i=0;i<n;++i) {
            const ClipVertex *v=poly[src][i];
            BOOL out=outside_edge(v,edge);
            if (lastOut!=out) {
                if (used==sizeof(pool)/sizeof(*pool) || next==8) return;
                pool[used]=intersect(last,v,edge);
                poly[dst][next++]=pool+used++;
            }
            if (!out) {
                if (next==8) return;
                poly[dst][next++]=v;
            }
            last=v; lastOut=out;
        }
        n=next; src=dst;
    }
    if (n<3) return;
    if (n>3 && !r.noIndexed && reserve_indexed(n,3*(n-2))) {
        fan_indices((WORD)count,n,FALSE);
        for (unsigned i=0;i<n;++i) emit_clipped(poly[src][i]);
        return;
    }
    reserve(D3DPT_TRIANGLELIST,3*(n-2));
    unsigned first=count;
    emit_clipped(poly[src][0]);
    emit_clipped(poly[src][1]);
    emit_clipped(poly[src][2]);
    for (unsigned i=3;i<n;i++) {
        batch[count]=batch[first];
        batch[count+1]=batch[count-1];
        count+=2;
        emit_clipped(poly[src][i]);
    }
}

static void triangle(Corner *a, Corner *b, Corner *c)
{
    unsigned outside=a->outside|b->outside|c->outside;
    if (!outside) {
        reserve(D3DPT_TRIANGLELIST,3);
        emit_corner(a); emit_corner(b); emit_corner(c);
    } else if (!(a->outside&b->outside&c->outside)) clipped_triangle(a,b,c,outside);
}

void API engineTriangle(const EngineVertex *a, const EngineVertex *b, const EngineVertex *c)
{
    if (!r.device) return;
    Corner p=corner(a),q=corner(b),s=corner(c);
    unsigned outside=p.outside|q.outside|s.outside;
    if (!outside) {
        reserve(D3DPT_TRIANGLELIST,3);
        prepare_vertex(&batch[count++],&p);
        prepare_vertex(&batch[count++],&q);
        prepare_vertex(&batch[count++],&s);
    } else if (!(p.outside&q.outside&s.outside)) clipped_triangle(&p,&q,&s,outside);
}

void API engineQuad(const EngineVertex *a, const EngineVertex *b,
                    const EngineVertex *c, const EngineVertex *d)
{
    if (!r.device || (blankTexture && rejects_zero_alpha())) return;
    Corner p=corner(a),q=corner(b),s=corner(c),t=corner(d);
    if (!(p.outside|q.outside|s.outside|t.outside) && !r.noIndexed && reserve_indexed(4,6)) {
        WORD first=(WORD)count;
        prepare_vertex(&batch[count++],&p);
        prepare_vertex(&batch[count++],&q);
        prepare_vertex(&batch[count++],&s);
        prepare_vertex(&batch[count++],&t);
        fan_indices(first,4,FALSE);
        return;
    }
    triangle(&p,&q,&s); triangle(&p,&s,&t);
}

void API engineQuadList(int n, const EngineVertex *base, const DWORD *idx)
{
    for (int i=0;i<n;i++,idx+=4) engineQuad(base+idx[0],base+idx[1],base+idx[2],base+idx[3]);
}

typedef struct {
    DWORD tag, width, height, left, top, right, bottom;
    BYTE depth, format, buffer, flags;
    const BYTE *image;
    DWORD reserved, pitch;
    const DWORD *rowOffset, *columnOffset;
} MenuWindow;

/* Software menus normally overwrite the same texture after every quad.
   Three groups of five rows each fit a single indexed draw per page. Replicate
   the old 255/256 sampling span inside each padded cell. */
BOOL API engineMenuFrame(const MenuWindow *frame, Texture *tile, EngineVertex *quad)
{
    if (!r.device || !tile || frame->width!=640 || frame->height!=480 ||
        frame->left || frame->top || frame->right!=640 || frame->bottom!=480 ||
        frame->depth!=16 || frame->pitch!=1280 || !frame->image ||
        !frame->rowOffset || !frame->columnOffset || !menu_clamped()) return FALSE;
    const WORD *pixels=(const WORD *)(frame->image+frame->rowOffset[0]+frame->columnOffset[0]);
    const float span=MENU_TILE*(255.0f/256)/MENU_PAGE;
    BOOL complete=TRUE;
    _Static_assert(4*MENU_ACROSS*MENU_ROWS<=BATCH_SIZE,"menu page must fit one batch");
    BOOL visible=!r.clip.left && !r.clip.top && r.clip.right>=640 && r.clip.bottom>=480;
    for (unsigned i=0;i<4;++i) {
        quad[i].color=0xffffffff;
        if (!(quad[i].q>0)) visible=FALSE;
    }
    for (unsigned x=0;x<20;x+=MENU_ACROSS) {
        unsigned columns=20-x;
        if (columns>MENU_ACROSS) columns=MENU_ACROSS;
        for (unsigned y=0;y<15;y+=MENU_ROWS) {
            if (!select_menu_page(pixels+(y*640+x)*MENU_TILE,columns)) {
                complete=FALSE;
                goto restore;
            }
            /* All tile corners are integral and the page uses normalized
               UVs. Reuse the four depth, reciprocal W and fog values. */
            unsigned cells=columns*MENU_ROWS;
            BOOL page=visible && !r.noIndexed && r.nativeU==1 && r.nativeV==1 &&
                      reserve_indexed(4*cells,6*cells);
            D3DTLVERTEX corners[4];
            if (page) for (unsigned k=0;k<4;++k) {
                corners[k].sz=vertex_depth(quad[k].z,quad[k].q);
                corners[k].rhw=quad[k].q;
                vertex_colors(corners+k,quad[k].color,quad[k].q);
            }
            for (unsigned i=0;i<columns;++i) {
                float u=(i*MENU_CELL+MENU_INSET)*(1.0f/MENU_PAGE);
                quad[0].u=quad[3].u=u;
                quad[1].u=quad[2].u=u+span;
                quad[0].x=quad[3].x=(float)((x+i)*MENU_TILE);
                quad[1].x=quad[2].x=quad[0].x+MENU_TILE;
                if (page) {
                    corners[0].sx=corners[3].sx=quad[0].x*r.scaleX-0.5f;
                    corners[1].sx=corners[2].sx=quad[1].x*r.scaleX-0.5f;
                    corners[0].tu=corners[3].tu=u;
                    corners[1].tu=corners[2].tu=u+span;
                }
                for (unsigned j=0;j<MENU_ROWS;++j) {
                    float v=(j*MENU_CELL+1)*(1.0f/MENU_PAGE);
                    quad[0].v=quad[1].v=v;
                    quad[2].v=quad[3].v=v+span;
                    quad[0].y=quad[1].y=(float)((y+j)*MENU_TILE);
                    quad[2].y=quad[3].y=quad[0].y+MENU_TILE;
                    if (page) {
                        corners[0].sy=corners[1].sy=quad[0].y*r.scaleY-0.5f;
                        corners[2].sy=corners[3].sy=quad[2].y*r.scaleY-0.5f;
                        corners[0].tv=corners[1].tv=v;
                        corners[2].tv=corners[3].tv=v+span;
                        fan_indices((WORD)count,4,FALSE);
                        for (unsigned k=0;k<4;++k) batch[count++]=corners[k];
                    } else engineQuad(quad,quad+1,quad+2,quad+3);
                }
            }
        }
    }
restore:
    /* Small menu images and the fallback also use this quad. */
    quad[0].u=quad[3].u=quad[0].v=quad[1].v=0;
    quad[1].u=quad[2].u=quad[2].v=quad[3].v=1;
    engineSelectTexture(tile);
    return complete;
}

/* The Track Info wipe uses a 32-pixel grid. The retail fade sets the
   brightness of the two edges of each column, then shades between them. */
void API engineTrackLogoGrid(Texture *logo, int phase)
{
    if (!select_track_logo(logo)) return;
    EngineVertex quad[4] = {
        {.z=1, .q=1, .u=0, .v=0}, {.z=1, .q=1, .u=1, .v=0},
        {.z=1, .q=1, .u=1, .v=1}, {.z=1, .q=1, .u=0, .v=1}
    };
    int intensity=2*phase-7;
    for (int x=0; x<640 && intensity>0; x+=32, intensity-=12) {
        unsigned left=intensity>255 ? 255 : intensity;
        int next=intensity-12;
        unsigned right=next>255 ? 255 : next>0 ? next : 0;
        quad[0].color=quad[3].color=0xff000000 | (left*0x010101);
        quad[1].color=quad[2].color=0xff000000 | (right*0x010101);
        quad[0].x=quad[3].x=(float)x;
        quad[1].x=quad[2].x=(float)(x+32);
        for (int y=0; y<480; y+=32) {
            quad[0].y=quad[1].y=(float)y;
            quad[2].y=quad[3].y=(float)(y+32);
            engineQuad(quad, quad+1, quad+2, quad+3);
        }
    }
}

void API engineTriangleList(int n, const EngineVertex *base, const DWORD *idx)
{
    for (int i=0;i<n;i++,idx+=3) engineTriangle(base+idx[0],base+idx[1],base+idx[2]);
}

static WORD shared_index(Corner *c)
{
    if (c->epoch!=batchEpoch) {
        c->epoch=batchEpoch;
        c->index=count++;
        prepare_vertex(&batch[c->index],c);
    }
    return (WORD)c->index;
}

static void shared_triangle(Corner *a, Corner *b, Corner *c)
{
    if (a->outside || b->outside || c->outside || r.noIndexed || !reserve_indexed(3,3)) {
        triangle(a,b,c);
        return;
    }
    indices[indexCount++]=shared_index(a);
    indices[indexCount++]=shared_index(b);
    indices[indexCount++]=shared_index(c);
}

static void strip(unsigned n, const EngineVertex *base, const DWORD *idx)
{
    Corner corners[3]={corner(base+idx[0]),corner(base+idx[1])};
    Corner *a=corners,*b=corners+1,*c=corners+2;
    for (unsigned i=0;i<n;i++) {
        *c=corner(base+idx[i+2]);
        Corner *second=(i&1)?c:b, *third=(i&1)?b:c;
        if (n>=6 && !r.noIndexed) shared_triangle(a,second,third);
        else triangle(a,second,third);
        Corner *old=a; a=b; b=c; c=old;
    }
}

void API engineTriangleStrip(int n, const EngineVertex *base, const DWORD *idx)
{
    if (r.device && n>0) strip((unsigned)n,base,idx);
}

void API engineQuadStrip(int n, const EngineVertex *base, const DWORD *idx)
{
    if (r.device && n>0) strip(2u*(unsigned)n,base,idx);
}

void API engineTriangleFan(int n, const EngineVertex *base, const DWORD *idx)
{
    if (!r.device || n<=0) return;
    Corner first=corner(base+idx[0]),pair[2];
    pair[0]=corner(base+idx[1]);
    for (int i=0;i<n;i++) {
        unsigned prev=(unsigned)i&1,next=1-prev;
        pair[next]=corner(base+idx[i+2]);
        if (n>=6 && !r.noIndexed) shared_triangle(&first,&pair[prev],&pair[next]);
        else triangle(&first,&pair[prev],&pair[next]);
    }
}

/* Keep both snapped components materialized between successive line
   intersections. Retaining an x87 intermediate changes corner clipping. */
static unsigned clip_flags(const ClipVertex *v)
{
    return outcode((ScreenCoord){.f=v->x},(ScreenCoord){.f=v->y});
}

static void line(Corner *a, Corner *b)
{
    if (a->outside&b->outside) return;
    if (!(a->outside|b->outside)) {
        reserve(D3DPT_LINELIST,2);
        emit_corner(a); emit_corner(b);
        return;
    }
    ClipVertex p=clip_vertex(a),q=clip_vertex(b);
    for (unsigned edge=0;edge<4;edge++) {
        unsigned f=clip_flags(&p),g=clip_flags(&q),bit=1u<<edge;
        if (f&g&bit) return;
        if (f&bit) p=intersect(&p,&q,edge);
        else if (g&bit) q=intersect(&q,&p,edge);
    }
    reserve(D3DPT_LINELIST,2);
    emit_clipped(&p); emit_clipped(&q);
}

void API engineLine(const EngineVertex *a, const EngineVertex *b)
{
    if (!r.device) return;
    Corner p=corner(a),q=corner(b);
    line(&p,&q);
}

static void hud_polygon(Corner *polygon, unsigned n, BOOL counterclockwise)
{
    /* Reflect the winding when needed without changing the driver's state. */
    BOOL reverse = counterclockwise != culls_clockwise();
    /* Reuse the center and adjoining corners of fully visible strokes.
       Clipped triangles still need their interpolated edge vertices. */
    if (!r.noIndexed) {
        unsigned outside=0;
        for (unsigned i=0; i<n; ++i) outside |= polygon[i].outside;
        if (!outside && reserve_indexed(n, 3*(n-2))) {
            WORD first=(WORD)count;
            for (unsigned i=0; i<n; ++i) prepare_vertex(&batch[count++],&polygon[i]);
            fan_indices(first,n,reverse);
            return;
        }
    }
    for (unsigned i = 1; i + 1 < n; ++i) {
        if (reverse) triangle(polygon, &polygon[i+1], &polygon[i]);
        else triangle(polygon, &polygon[i], &polygon[i+1]);
    }
}

/* The race panel in the retail HUD layouts has two parallel three-part
   strokes. Their coordinates describe the lower edge of each row. Match
   the spans independently of the player's vertical viewport offset. */
static BOOL panel_border(const EngineVertex *a, const EngineVertex *b)
{
    if (a->color != 0xff101010 || b->color != a->color) return FALSE;
    if (a->y == b->y)
        return (a->x == 0 && b->x == 136) || (a->x == 170 && b->x == 639);
    return a->x == 136 && b->x == 170 && a->y - b->y == 34;
}

/* The flat HUD draws in logical pixels. The course map places four of these
   strokes side by side. A hardware line stays one *display* pixel wide. */
void API engineHudLine(const EngineVertex *a, const EngineVertex *b)
{
    if (!r.device) return;
    if (panel_border(a, b)) {
        /* Share vertical edges at the two bends. Square caps here would
           widen the diagonal and leave a step at the end of each row. */
        float left = a->x == 0 ? 0 : a->x - 1;
        float right = b->x == 639 ? 640 : b->x - 1;
        Corner row[] = {
            corner_at(a, left, a->y - 1), corner_at(b, right, b->y - 1),
            corner_at(b, right, b->y), corner_at(a, left, a->y)
        };
        hud_polygon(row, 4, FALSE);
        return;
    }
    /* Keep the full logical pixel at both endpoints when testing the map. */
    if ((a->x > r.clip.right && b->x > r.clip.right) ||
        (a->x + 1 < r.clip.left && b->x + 1 < r.clip.left) ||
        (a->y > r.clip.bottom && b->y > r.clip.bottom) ||
        (a->y + 1 < r.clip.top && b->y + 1 < r.clip.top)) return;

    if (r.scaleX == 1.0f && r.scaleY == 1.0f) {
        engineLine(a, b);
        return;
    }

    if (a->x > b->x || (a->x == b->x && a->y > b->y)) {
        const EngineVertex *swap = a;
        a = b;
        b = swap;
    }

    /* Sweep a logical pixel square from endpoint to endpoint. The square
       caps also keep adjacent strokes joined through bends in the route. */
    BOOL rising = b->y < a->y;
    float topA = a->y + (rising ? 1 : 0), bottomA = a->y + (rising ? 0 : 1);
    float topB = b->y + (rising ? 1 : 0), bottomB = b->y + (rising ? 0 : 1);
    Corner polygon[6];
    unsigned n = 0;
    polygon[n++] = corner_at(a, a->x, topA);
    if (a->x == b->x || a->y == b->y) {
        /* The swept shape is an axis-aligned rectangle. */
        polygon[n++] = corner_at(a, b->x + 1, topA);
        polygon[n++] = corner_at(b, b->x + 1, bottomB);
        polygon[n++] = corner_at(b, a->x, bottomB);
    } else {
        polygon[n++] = corner_at(a, a->x + 1, topA);
        polygon[n++] = corner_at(b, b->x + 1, topB);
        polygon[n++] = corner_at(b, b->x + 1, bottomB);
        polygon[n++] = corner_at(b, b->x, bottomB);
        polygon[n++] = corner_at(a, a->x, bottomA);
    }
    hud_polygon(polygon, n, rising);
}

void API engineLineList(int n, const EngineVertex *base, const DWORD *idx)
{
    for (int i=0;i<n;i++,idx+=2) engineLine(base+idx[0],base+idx[1]);
}

void API engineLineStrip(int n, const EngineVertex *base, const DWORD *idx)
{
    if (!r.device || n<=0) return;
    Corner pair[2];
    pair[0]=corner(base+idx[0]);
    for (int i=0;i<n;i++) {
        unsigned prev=(unsigned)i&1,next=1-prev;
        pair[next]=corner(base+idx[i+1]);
        line(&pair[prev],&pair[next]);
    }
}

void API enginePoint(const EngineVertex *v)
{
    if (!r.device) return;
    Corner p=corner(v);
    if (p.outside) return;
    reserve(D3DPT_POINTLIST,1);
    prepare_vertex(&batch[count++],&p);
}

void API engineIndexedPoints(int n, const EngineVertex *base, const DWORD *idx)
{
    for (int i=0;i<n;i++) enginePoint(base+idx[i]);
}

void API enginePoints(int n, const EngineVertex *base)
{
    for (int i=0;i<n;i++) enginePoint(base+i);
}

void API engineClip(DWORD x, DWORD y, DWORD right, DWORD bottom)
{
    r.clip.left = x < r.logicalWidth ? x : r.logicalWidth;
    r.clip.top = y < r.logicalHeight ? y : r.logicalHeight;
    r.clip.right = right < r.logicalWidth ? right : r.logicalWidth;
    r.clip.bottom = bottom < r.logicalHeight ? bottom : r.logicalHeight;
    clipBounds[0]=((ScreenCoord){.f=SNAP+r.clip.left}).bits;
    clipBounds[1]=((ScreenCoord){.f=SNAP+r.clip.right}).bits;
    clipBounds[2]=((ScreenCoord){.f=SNAP+r.clip.top}).bits;
    clipBounds[3]=((ScreenCoord){.f=SNAP+r.clip.bottom}).bits;
}

int API engineBuffer(unsigned buffer)
{
    if (!r.device || (buffer!=1 && buffer!=2)) return 0;
    BOOL front = buffer==1;
    if (front != r.usingFront) {
        end_scene();
        HRESULT h = IDirect3DDevice2_SetRenderTarget(r.device, front ? r.front : r.back, 0);
        if (FAILED(h)) return 0;
        r.usingFront = front;
    }
    r.buffer=buffer-1;
    return 1;
}

void API engineClear(void)
{
    DWORD color=r.clearColor, depth=r.clearDepth;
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
    IDirectDrawSurface_Blt(r.usingFront?r.front:r.back, &rect, NULL, NULL, DDBLT_COLORFILL|DDBLT_WAIT,&fx);
    if (depth == 65535 && !r.usingFront) {
        D3DRECT box = {.x1=rect.left, .y1=rect.top, .x2=rect.right, .y2=rect.bottom};
        HRESULT h = IDirect3DViewport2_Clear(r.viewport,1,&box,D3DCLEAR_ZBUFFER);
        if (SUCCEEDED(h)) return;
    }
    fx.dwFillDepth = depth;
    IDirectDrawSurface_Blt(r.depth,&rect,NULL,NULL,DDBLT_DEPTHFILL|DDBLT_WAIT,&fx);
}

static void blend(D3DBLEND src, D3DBLEND dst)
{
    state(D3DRENDERSTATE_SRCBLEND,src);
    state(D3DRENDERSTATE_DESTBLEND,dst);
    state(D3DRENDERSTATE_ALPHABLENDENABLE,TRUE);
}

void API effectAlpha(void)  { blend(D3DBLEND_SRCALPHA,D3DBLEND_INVSRCALPHA); }
void API effectAdd(void)    { blend(D3DBLEND_SRCALPHA,D3DBLEND_ONE); }
void API effectDarken(void) { blend(D3DBLEND_ZERO,D3DBLEND_INVSRCALPHA); }

void API effectFogColor(DWORD color)
{
    fogColor=color;
    state(D3DRENDERSTATE_FOGCOLOR,color & 0xffffff);
}

static void fog_enable(BOOL enabled)
{
    r.fogMode=enabled?2:0;
    vertexFog=!!(r.caps.dpcTriCaps.dwRasterCaps & D3DPRASTERCAPS_FOGVERTEX);
    state(D3DRENDERSTATE_FOGENABLE,enabled && vertexFog);
}

void API effectFogOn(void) { fog_enable(TRUE); }
void API effectFogTable(const BYTE *t)
{
    if (t) { memcpy(fogTable,t,64); fogTable[64]=t[63]; }
}

/* The setting numbers belong to the game's renderer interface. Consume them
   here, where the corresponding Direct3D states and CPU vertex fields live. */
int API engineState(unsigned setting, DWORD value)
{
    union { DWORD bits; float f; } argument={.bits=value};
    switch (setting) {
    case 1: return engineSelectTexture((Texture *)value);
    case 2:
        state(D3DRENDERSTATE_CULLMODE,value==1?D3DCULL_CCW:value==2?D3DCULL_CW:D3DCULL_NONE);
        break;
    case 3: {
        DWORD filter=value && (r.caps.dpcTriCaps.dwTextureFilterCaps&D3DPTFILTERCAPS_LINEAR)
                     ? D3DFILTER_LINEAR : D3DFILTER_NEAREST;
        state(D3DRENDERSTATE_TEXTUREMIN,filter);
        state(D3DRENDERSTATE_TEXTUREMAG,filter);
        break;
    }
    case 4: r.clearColor=value; break;
    case 6: state(D3DRENDERSTATE_DITHERENABLE,!!value); break;
    case 8:
        if (value>2) return 0;
        effectKeyEnabled(value==1);
        state(D3DRENDERSTATE_ALPHAFUNC,value?D3DCMP_GREATER:D3DCMP_ALWAYS);
        state(D3DRENDERSTATE_ALPHATESTENABLE,!!value);
        break;
    case 10:
        if (value>2) return 0;
        state(D3DRENDERSTATE_ZENABLE,!!value);
        if (value) {
            r.depthMode=value;
            r.clearDepth=65535;
        }
        state(D3DRENDERSTATE_ZFUNC,value?D3DCMP_LESSEQUAL:D3DCMP_ALWAYS);
        state(D3DRENDERSTATE_ZWRITEENABLE,!!value);
        break;
    case 13:
        fog_enable(!!value);
        /* Curves come from the engine's explicit fog-table updates. */
        return !value;
    case 14: effectFogColor(value); break;
    case 15: texture_address(D3DTADDRESS_CLAMP,value?D3DTADDRESS_WRAP:D3DTADDRESS_CLAMP); break;
    case 101: set_gamma(argument.f); break;
    case 102: r.bias=(short)(int)argument.f; break;
    case 103: break; /* The engine's flip interval was unused by the Direct3D display. */
    default: return 0;
    }
    return 1;
}

void API effectFogCurve(BYTE *table,float density)
{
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
    if (gammaChanged) {
        if (displayGamma) IDirectDrawGammaControl_SetGammaRamp(displayGamma,0,&oldGamma.dd);
        else {
            HDC dc=GetDC(NULL);
            if (dc) { setGamma(dc,&oldGamma); ReleaseDC(NULL,dc); }
        }
    }
    DROP(displayGamma);
    gammaSaved=gammaChanged=FALSE;
    gammaResolved=FALSE;
    appliedStep=-1;
}

int API engineBrightnessLevel(float gamma)
{
    if (!(gamma>1.0f)) return 1;
    if (gamma>=2.3f) return 14;
    return 1+(int)((gamma-1.0f)*10.0f+0.5f);
}

int API engineStepBrightness(float *gamma, BOOL decrease)
{
    int step=engineBrightnessLevel(*gamma)-1+(decrease?-1:1);
    if (step<0) step=13;
    if (step>13) step=0;
    *gamma=(10+step)/10.0f;
    set_gamma(*gamma);
    return 1;
}

void set_gamma(float gamma)
{
    if (!r.front || !(gamma>=1.0f && gamma<=2.301f)) return;
    /* Retail brightness is 1.0 through 2.3 in tenths. The game stores a
       float and can submit the same value repeatedly during menu redraws. */
    int step=engineBrightnessLevel(gamma)-1;
    if (step==appliedStep || (!step && !gammaChanged)) return;
    if (!gammaResolved) {
        HRESULT hr=IDirectDrawSurface_QueryInterface(r.front,&IID_IDirectDrawGammaControl,
                                                    (void **)&displayGamma);
        if (SUCCEEDED(hr)) {
            gammaSaved=SUCCEEDED(IDirectDrawGammaControl_GetGammaRamp(displayGamma,0,&oldGamma.dd));
            if (!gammaSaved) DROP(displayGamma);
        }
        HMODULE gdi=GetModuleHandleA("GDI32.DLL");
        if (gdi) {
            getGamma=(GammaCall)GetProcAddress(gdi,"GetDeviceGammaRamp");
            setGamma=(GammaCall)GetProcAddress(gdi,"SetDeviceGammaRamp");
        }
        gammaResolved=TRUE;
    }
    if (!displayGamma && (!getGamma || !setGamma)) return;
    HDC dc=NULL;
    if (!gammaSaved) {
        dc=GetDC(NULL);
        if (!dc) return;
        gammaSaved=getGamma(dc,&oldGamma);
    }
    if (gammaSaved) {
        GammaRamp ramp;
        for (unsigned c=0;c<3;++c)
            for (unsigned i=0;i<256;++i) ramp.channel[c][i]=oldGamma.channel[c][gammaSteps[step][i]];
        BOOL applied=displayGamma &&
                     SUCCEEDED(IDirectDrawGammaControl_SetGammaRamp(displayGamma,0,&ramp.dd));
        if (!applied && setGamma) {
            if (!dc) dc=GetDC(NULL);
            if (dc && setGamma(dc,&ramp)) {
                DROP(displayGamma);
                applied=TRUE;
            }
        }
        if (applied) {
            appliedStep=step;
            gammaChanged=step!=0;
        }
    }
    if (dc) ReleaseDC(NULL,dc);
}
