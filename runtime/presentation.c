/* SPDX-License-Identifier: MIT */
/* Super Mario Sunshine widescreen presentation.
 * GMSE01 revision 0. Addresses refer to the original DOL.
 *
 * Model: the EFB stays 640 wide and is stretched to the window. The main
 * camera's aspect is widened for the duration of each TMarDirector frame,
 * so projection, frustum culling, particles and screen-projected effects
 * all see the same wider view. 2D passes run inside dr_native_ui_view
 * scopes so they keep their proportions; anything drawn outside a scope
 * (fades, wipes, full-screen tints) is stretched across the window.
 *
 * Guest writes: the main camera's aspect field, guarded by object identity
 * (gpCamera, both vtables) and by its expected value, restored when the
 * director frame ends; and, for the length of one TSMSFader::draw, the
 * wiper's width (hx_wiper.c), so circles, tiles and other shaped wipes are
 * drawn at 4:3 proportions while their black reaches the window edges, plus
 * the game-over mask's texture width read by its aspect formula. Both are
 * guarded by their expected values and restored at the end of the draw.
 * Arguments of the circle helpers are scaled so the opened shape still
 * covers the wider window. Every scope is closed in reverse order on every
 * exit path of its hooked function. With no expansion (pixel aspect <= 1)
 * no hook opens a scope, and the only possible writes repair a widened
 * value no unhooked run can hold (a checkpoint captured mid-frame).
 *
 * The widened aspect also widens the game's own actor clipping, which
 * gameplay reads (enemy recycling, some enemy behaviour, the camera's wall
 * check). The latched view is recorded per field, so a session replay
 * reproduces it; see HOOKMAP.md.
 *
 * Field offsets were read from the DOL; HOOKMAP.md lists the decomp
 * (doldecomp/sms, CC0) source for each. The TConsoleStr offsets follow the
 * GMSE01 array sizes (the header's offset comments assume larger arrays).
 * Technique reference: chasem-dev/sms-pc-port (MIT) widescreen patches. */
#include "backend/native_function_abi.h"
#include "backend/native_function_fp.h"
#include "gcnllr/native_ui_view.h"
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define WORD(a) dr_native_memory_read(cpu,mem,(a),4,true,cpu->work)
#define BYTE(a) dr_native_memory_read(cpu,mem,(a),1,true,cpu->work)
#define SWORD(a) ((int32_t)WORD(a))
#define FLOAT(a) dr_native_float32(WORD(a))
#define SET(a,v) dr_native_memory_write(cpu,mem,(a),4,(v),true,cpu->work)
#define HALF(a) dr_native_memory_read(cpu,mem,(a),2,true,cpu->work)
#define SET16(a,v) dr_native_memory_write(cpu,mem,(a),2,(v),true,cpu->work)

/* The scanout the engine presents at Off: VI XFB width x ACV height. SMS
 * renders 448 lines (SMSGetGameVideoHeight 802A8C44), and the composed
 * present shows them at 640:448, so the ratio is 1 at the original framing. */
#define SMS_SCANOUT_W 640u
#define SMS_SCANOUT_H 448u
#define EFB_W 640.f

/* .sbss globals (r13 = 0x804141C0) */
#define G_CAMERA        0x8040D0A8u /* gpCamera */
#define G_EMITTER_4D2   0x8040E1E4u /* gpEmitterManager4D2 */
/* vtables (.data) */
#define VT_POLAR_CAMERA 0x803ACDE8u /* CPolarSubCamera at +0x00 */
#define VT_POLAR_JSTAGE 0x803ACE0Cu /* JStage::TCamera base at +0x20 */
#define VT_GC_CONSOLE2  0x803C0304u
#define VT_CONSOLE_STR  0x803C0C78u
/* TApplication::gameLoop returns here from mFader->draw (blrl 802A62C8). */
#define GAMELOOP_FADER_RETURN 0x802A62CCu
/* hx_wiper.c's static HxWiper hx (.bss): width, height, halfWidth,
 * halfHeight (Hx_ResetWipe 801821C0..801821EC; Hx_CameraInit 80182D60 builds
 * its centred ortho from width >> 1 and a fixed 640-wide viewport). */
#define HX_WIPER        0x803F43C0u
#define HX_WIDTH        0x0u
#define HX_HEIGHT       0x4u
#define HX_HALF_WIDTH   0x8u
#define HX_TYPE         0x11u /* u8 wipe type (ScrnFader.hpp WipeType) */
#define HX_MAX_WIDTH    640u
/* img_wx (u16 .sbss), set by Hgx_init_tobj_resource 80182B58 and read by
 * Hxs_GameOver's aspect, (width / height) / (img_wx / img_wy) @80180A6C. */
#define IMG_WX          0x8040DE20u
#define GAMEOVER_TEX_RETURN 0x80180888u /* Hxs_GameOver: bl 80182B58 @80180884 */
/* Hx_GetFrBuffer 80182A20 (buffer, left, top, width, height) callers that
 * draw the copy over a quarter of the wiper width (Hxs_FrBufferMorf2B
 * bl @8018102C, Hxs_FrBufferMorf2 bl @80181210); the others (circle blur
 * 8017E1E4, tiles 80182558) draw it over its own width. */
#define DOOR_COPY_RETURN_B 0x80181030u
#define DOOR_COPY_RETURN   0x80181214u

/* JDrama::TLookAtCamera::mAspect. The only writer in GMSE01 is
 * TMarDirector::setupObjects (stfs 802B8BA4): 660*0.9134614f/448. */
#define CAMERA_ASPECT   0x4Cu
#define GAME_ASPECT_BITS 0x3FAC40B3u /* 1.3457245f */

#define CUE_DRAW 0x8u

/* JDrama::TGraphics: viewport TRect (s32 x1,y1,x2,y2), projection Mtx44,
 * view Mtx (TOrthoProj::perform 802F7874..802F78B8, JDRGraphics.hpp:49-52). */
#define GFX_VIEWPORT 0x54u
#define GFX_PROJ     0x74u
#define GFX_VIEW     0xB4u

enum {
    KIND_HUD=1,          /* TGCConsole2::perform */
    KIND_MENU,           /* pause, dialogue, card save/load, map */
    KIND_TITLE,          /* TConsoleStr::perform (title card, GO!, Shine Get) */
    KIND_PLAIN,          /* perform(cue,graphics): centered, no pane rules */
    KIND_PLAIN_DIRECT,   /* director with no cue argument, centered */
    KIND_STRETCH,        /* perform(cue,graphics): full window */
    KIND_STRETCH_ALWAYS, /* draw(...) with no cue argument: full window */
    KIND_FADER,          /* TSMSFader::draw */
    KIND_WATER,          /* FLUDD gauge fills, anchored with the tank */
    KIND_PARTICLES,      /* TEmitterViewObj::perform */
};
enum { MODE_NONE, MODE_HUD, MODE_MENU, MODE_TITLE, MODE_PLAIN };

/* One TSMSFader::draw at a time (it does not recurse). */
static struct {
    u32 mode;             /* 0, WIPE_WIDEN or WIPE_ZOOM */
    u32 base[4],written[4]; /* hx width, height, halves before and during the draw */
    float radius;         /* circle radius scale */
    float sweep;          /* sweep magnification */
    bool tex;
    u32 tex_base,tex_written;
} wipe;

static struct {
    u32 camera,base,written;
    bool active;
    bool in_frame;
    float frame_scale;
} cam;

typedef struct { float x1,y1,x2,y2,anchor; } Piece;
/* EFB position = a * (pass coordinate) + b, per axis. */
typedef struct { float ax,bx,ay,by; } Map;
static const Map MAP_IDENTITY={1.f,0.f,1.f,0.f};
static struct {
    u32 mode;
    u32 frame;
    Map map;             /* J2D pass coordinates -> EFB */
    Map pmap;            /* 4D2 particle coordinates -> EFB */
    u32 piece_owner;     /* pane that opened the current HUD piece */
    Piece piece[32];
    u32 pieces,piece_frame;
    bool particles;
    u32 edge[4];         /* msk1, msk2, wp_l, wp_r */
    u32 stretch_owner;   /* edge pane drawn in a full-window scope */
} ui;

static bool ptr_ok(const DrNativeCpu *cpu,u32 p,unsigned bytes) {
    return p>=0x80000000u && p<0x81800000u && !(p&3u) && dr_native_mem1(cpu,p,bytes);
}

static float live_scale(void) {
    const float s=dr_native_ui_view_pixel_aspect(SMS_SCANOUT_W,SMS_SCANOUT_H);
    return s>0.f ? s : 1.f;
}

/* One value per TMarDirector frame so the camera and every scope agree. */
static float scale(void) { return cam.in_frame ? cam.frame_scale : live_scale(); }

static float third(float center) {
    return center<EFB_W/3.f ? -1.f : center>EFB_W*2.f/3.f ? 1.f : 0.f;
}

static void reset_ui(void) {
    ui.mode=MODE_NONE;ui.piece_owner=0;ui.particles=false;ui.stretch_owner=0;
    ui.map=MAP_IDENTITY;ui.pmap=MAP_IDENTITY;
}

/* The 2D passes never load their J2DOrthoGraph's own ortho: setPort
 * (802ED180) is reached only from J2DScreen::draw's null-context path and
 * JUTConsole, and none of the hooked passes calls GXSetProjection. GX keeps
 * the projection the perform list set, which TOrthoProj::perform also stores
 * in graphics->mProjMtx. In TMarDirector that is "Group 2D"'s 0..600 x
 * 16..464 ortho (TMarDirector::initECDisp 8029B8D4..8029B990), so a 600-wide
 * layout covers the 640-wide EFB. Map that projection onto the viewport. */
static Map graphics_map(DrNativeCpu *cpu,u8 *mem,u32 g,bool view) {
    if (!ptr_ok(cpu,g,0xE4)) return MAP_IDENTITY;
    const float m00=FLOAT(g+GFX_PROJ+0x00),m03=FLOAT(g+GFX_PROJ+0x0C);
    const float m11=FLOAT(g+GFX_PROJ+0x14),m13=FLOAT(g+GFX_PROJ+0x1C);
    const float m30=FLOAT(g+GFX_PROJ+0x30),m31=FLOAT(g+GFX_PROJ+0x34);
    const float m32=FLOAT(g+GFX_PROJ+0x38),m33=FLOAT(g+GFX_PROJ+0x3C);
    const int32_t vx1=SWORD(g+GFX_VIEWPORT),vy1=SWORD(g+GFX_VIEWPORT+4);
    const int32_t vx2=SWORD(g+GFX_VIEWPORT+8),vy2=SWORD(g+GFX_VIEWPORT+12);
    if (m30!=0.f || m31!=0.f || m32!=0.f || m33!=1.f || !isfinite(m00) || !isfinite(m03) ||
        !isfinite(m11) || !isfinite(m13) || !(m00>0.f) || m11==0.f || vx2<=vx1 || vy2<=vy1)
        return MAP_IDENTITY;
    const float hw=(float)(vx2-vx1)*0.5f,hh=(float)(vy2-vy1)*0.5f;
    Map m={m00*hw,(float)vx1+(m03+1.f)*hw,-m11*hh,(float)vy1+(1.f-m13)*hh};
    if (view) {
        /* JPA draws through graphics->mViewMtx (a translation here). */
        m.bx+=m.ax*FLOAT(g+GFX_VIEW+0x0C);
        m.by+=m.ay*FLOAT(g+GFX_VIEW+0x1C);
    }
    return m;
}

/* A body entered at a call-return point (cpu->continue_pc) after a miss,
 * restart or checkpoint restore did not receive its arguments: r3..r7 and
 * lr hold whatever the callee left. The hooks run before the body's own
 * continuation dispatch, so they must not interpret registers then. */
static bool continuation(const DrNativeCpu *cpu) { return cpu->continue_pc!=0; }

/* ---- Main camera ------------------------------------------------------ */

static bool camera_ok(DrNativeCpu *cpu,u8 *mem,u32 c) {
    return ptr_ok(cpu,c,0x260) && WORD(c)==VT_POLAR_CAMERA && WORD(c+0x20)==VT_POLAR_JSTAGE;
}

/* A value no GMSE01 code writes: the only writer of +0x4C is setupObjects
 * (G, or 1.1375 under PAL), the JSG setter 802F771C is unreferenced except by
 * its vtable thunk 800263D8, and nothing in the DOL calls that slot. */
static bool stale_expansion(u32 bits) {
    const float v=dr_native_float32(bits),g=dr_native_float32(GAME_ASPECT_BITS);
    return v>g*1.001f && v<=g*8.f;
}

/* Base: our own write keeps the remembered base; the game's value is adopted;
 * a value that can only be a stale expansion (a checkpoint captured mid-frame)
 * falls back to the game's constant, including with no expansion, since an
 * unhooked run can never hold it. Anything else is left alone. */
void sms_camera_apply(DrNativeCpu *cpu,u8 *mem) {
    if (!cam.in_frame) return;
    const u32 c=WORD(G_CAMERA);
    if (!camera_ok(cpu,mem,c)) { cam.active=false; return; }
    const u32 cur=WORD(c+CAMERA_ASPECT);
    const bool ours=cam.active && cam.camera==c && cur==cam.written;
    const float s=cam.frame_scale;
    if (s<=1.f) {
        if (ours) SET(c+CAMERA_ASPECT,cam.base);
        else if (stale_expansion(cur)) SET(c+CAMERA_ASPECT,GAME_ASPECT_BITS);
        cam.active=false;
        return;
    }
    u32 base=cur;
    if (ours) base=cam.base;
    else if (cur!=GAME_ASPECT_BITS) {
        const float v=dr_native_float32(cur);
        if (!(v>0.5f && v<8.f)) { cam.active=false; return; }
        if (stale_expansion(cur)) base=GAME_ASPECT_BITS;
    }
    const u32 widened=dr_native_float32_bits(dr_native_float32(base)*s);
    if (cur!=widened) SET(c+CAMERA_ASPECT,widened);
    cam.camera=c;cam.base=base;cam.written=widened;cam.active=true;
}

static void camera_restore(DrNativeCpu *cpu,u8 *mem) {
    if (!cam.active) return;
    const u32 c=WORD(G_CAMERA);
    if (c==cam.camera && camera_ok(cpu,mem,c) && WORD(c+CAMERA_ASPECT)==cam.written)
        SET(c+CAMERA_ASPECT,cam.base);
    cam.active=false;
}

/* TMarDirector::direct entry/exit. Before setupObjects has run, gpCamera
 * may still name the previous director's freed camera: leave it alone. */
void sms_frame_begin(DrNativeCpu *cpu,u8 *mem) {
    if (continuation(cpu)) return;
    const u32 director=cpu->gpr[3];
    reset_ui();
    ++ui.frame;
    cam.frame_scale=live_scale();
    cam.in_frame=true;
    if (ptr_ok(cpu,director,0x264) && BYTE(director+0x260)) sms_camera_apply(cpu,mem);
}

void sms_frame_end(DrNativeCpu *cpu,u8 *mem) {
    camera_restore(cpu,mem);
    cam.in_frame=false;
    reset_ui();
}

/* ---- Shaped wipes ----------------------------------------------------- */

/* The wipes lay out every shape in hx space (0..width x 0..height) and
 * Hx_CameraInit maps that space onto the fixed 640-wide viewport.
 *
 * Widen (every type but the spiral): width = base x pixel aspect, so hx
 * units are square on the window. Shapes keep 4:3 proportions around the
 * window centre and full-width strokes (0..width) still reach both edges
 * (the NX widescreen build widens the same camera). The helpers that size a
 * shape for the original corners are scaled (sms_wipe_radius,
 * sms_wipe_sweep) and each copy reads the EFB columns its redraw covers
 * (sms_wipe_copy_begin).
 *
 * Zoom (spiral, types 7/8): Hx_Test4 starts its spiral at (width >> 1) + 200
 * and winds it 552 units inwards, so a widened width would leave the centre
 * open. Instead the height shrinks by the pixel aspect with the width kept:
 * the whole 4:3 spiral is magnified about the centre and still closes. The
 * zoomed height is odd for an original 480 and even for 448 (the only
 * heights Hx_ResetWipe receives: 801400A0 and the 802A8BA8.. getters), so a
 * stale zoom from a checkpoint captured mid-draw can be undone. */
enum { WIPE_WIDEN=1, WIPE_ZOOM=2 };
#define HX_ZOOM_MAX_HEIGHT 448u

static void hx_read(DrNativeCpu *cpu,u8 *mem,u32 v[4]) {
    for (unsigned i=0;i<4;++i) v[i]=WORD(HX_WIPER+4u*i);
}
static void hx_write(DrNativeCpu *cpu,u8 *mem,const u32 v[4],const u32 old[4]) {
    for (unsigned i=0;i<4;++i) if (v[i]!=old[i]) SET(HX_WIPER+4u*i,v[i]);
}

/* Undo values only our own writes produce. */
static void hx_repair(u32 v[4]) {
    if (v[0]>HX_MAX_WIDTH && v[0]<=HX_MAX_WIDTH*8u && !(v[0]&1u) && v[2]==v[0]/2u) {
        v[0]=HX_MAX_WIDTH;v[2]=HX_MAX_WIDTH/2u;
    }
    if (v[1]>=16u && v[1]<HX_ZOOM_MAX_HEIGHT && v[3]==v[1]>>1 && v[0]<=HX_MAX_WIDTH && v[2]==v[0]/2u) {
        v[1]=(v[1]&1u) ? 480u : 448u;v[3]=v[1]/2u;
    }
}

static void wipe_begin(DrNativeCpu *cpu,u8 *mem,float s) {
    u32 now[4],v[4];
    hx_read(cpu,mem,now);
    if (wipe.mode && !memcmp(now,wipe.written,sizeof now)) memcpy(v,wipe.base,sizeof v);
    else { memcpy(v,now,sizeof v);hx_repair(v); }
    wipe.mode=0;
    const bool known=v[0]>=64u && v[0]<=HX_MAX_WIDTH && v[2]==v[0]/2u &&
                     v[1]>=64u && v[1]<1024u && v[3]==v[1]/2u;
    if (s<=1.f || !known) {
        if (known) hx_write(cpu,mem,v,now);
        return;
    }
    u32 w[4];
    memcpy(w,v,sizeof w);
    const u32 type=BYTE(HX_WIPER+HX_TYPE);
    const u32 zh=2u*(u32)floorf((float)v[1]/s*0.5f)+(v[1]==480u);
    if ((type==7u || type==8u) && (v[1]==480u || v[1]==448u) && zh>=16u && zh<HX_ZOOM_MAX_HEIGHT) {
        w[1]=zh;w[3]=zh>>1;
        wipe.mode=WIPE_ZOOM;
    } else {
        const u32 wide=2u*(u32)lroundf((float)v[0]*0.5f*s);
        if (wide<=v[0] || wide>HX_MAX_WIDTH*8u) { hx_write(cpu,mem,v,now);return; }
        w[0]=wide;w[2]=wide/2u;
        /* Circles were sized to reach the corners of the original space;
         * the sweeps are laid out over it. */
        const float hh=(float)v[1]*0.5f,hw=(float)v[0]*0.5f,ww=(float)wide*0.5f;
        wipe.radius=sqrtf(ww*ww+hh*hh)/sqrtf(hw*hw+hh*hh);
        wipe.sweep=(float)wide/(float)v[0];
        wipe.mode=WIPE_WIDEN;
    }
    hx_write(cpu,mem,w,now);
    memcpy(wipe.base,v,sizeof v);memcpy(wipe.written,w,sizeof w);
}

static void wipe_end(DrNativeCpu *cpu,u8 *mem) {
    if (wipe.tex) {
        if (HALF(IMG_WX)==wipe.tex_written) SET16(IMG_WX,wipe.tex_base);
        wipe.tex=false;
    }
    if (!wipe.mode) return;
    u32 now[4];
    hx_read(cpu,mem,now);
    if (!memcmp(now,wipe.written,sizeof now)) hx_write(cpu,mem,wipe.base,now);
    wipe.mode=0;
}

static bool wipe_widened(DrNativeCpu *cpu,u8 *mem) {
    return wipe.mode==WIPE_WIDEN && !continuation(cpu) &&
           WORD(HX_WIPER+HX_WIDTH)==wipe.written[0];
}

/* Hxs1_Circle(radius), Hxs2_Circle(alpha, inner, outer), Hxs1_Test1(x, y,
 * radius): float arguments f[first..first+count-1]. */
void sms_wipe_radius(DrNativeCpu *cpu,u8 *mem,unsigned first,unsigned count) {
    if (!wipe_widened(cpu,mem)) return;
    for (unsigned i=first;i<first+count && i<14u;++i)
        cpu->fpr[i].lane[0]=(double)((float)cpu->fpr[i].lane[0]*wipe.radius);
}

/* Hxs1_Test2(count, direction, x, y, outer, inner): the sweeps of
 * Hx_Test2/Hx_Test2R draw arcs of a circle whose centre lies off the right
 * edge (x = width + 200 or 250), rasterised one hx row per line. Give the
 * helper the original arc magnified by width / base about the window
 * centre: the same picture covering the widened window, still one line per
 * row. A centre right of the middle is first taken back to the original
 * space relative to the right edge. */
void sms_wipe_sweep(DrNativeCpu *cpu,u8 *mem) {
    if (!wipe_widened(cpu,mem)) return;
    const float f=wipe.sweep,w=(float)wipe.written[0],b=(float)wipe.base[0],hh=(float)wipe.base[1]*0.5f;
    float x=(float)cpu->fpr[1].lane[0];
    if (x>=w*0.5f) x-=w-b;
    cpu->fpr[1].lane[0]=(double)(w*0.5f+f*(x-b*0.5f));
    cpu->fpr[2].lane[0]=(double)(hh+f*((float)cpu->fpr[2].lane[0]-hh));
    cpu->fpr[3].lane[0]=(double)((float)cpu->fpr[3].lane[0]*f);
    cpu->fpr[4].lane[0]=(double)((float)cpu->fpr[4].lane[0]*f);
}

/* Hx_GetFrBuffer: the copy's source is given in hx columns, which the
 * widened camera draws at base / width of an EFB column. Map the source
 * onto the EFB columns its redraw covers: a tile or blur copy spans its own
 * width in hx, a door strip (160 wide) spans a quarter of the wiper. The
 * copy-source register keeps 10 bits, so a left edge past 1023 reaches the
 * engine wrapped; the offset accounts for that. Returns the copy view
 * token for the exit, or UINT32_MAX. */
u32 sms_wipe_copy_begin(DrNativeCpu *cpu,u8 *mem) {
    if (!wipe_widened(cpu,mem)) return UINT32_MAX;
    const u32 left=cpu->gpr[4]&0xFFFFu,width=cpu->gpr[6]&0xFFFFu,w=wipe.written[0];
    const float k=(float)wipe.base[0]/(float)w;
    /* The door strips are redrawn up to width >> 2 (Hxs_FrBufferMorf2) or
     * from the left edge to the right edge (Hxs_FrBufferMorf2B). The copy
     * clears its source, so its span must match that redraw exactly. */
    float span=(float)width;
    if (cpu->lr==DOOR_COPY_RETURN) span=(float)(w>>2);
    else if (cpu->lr==DOOR_COPY_RETURN_B && left<w) span=(float)(w-left);
    if (!width) return UINT32_MAX;
    float ax=k*span/(float)width;
    float bx=(float)left*k-ax*(float)(left&1023u);
    if (span!=(float)width) {
        /* A door strip's redraw ends inside an EFB column; the engine rounds
         * copy edges to the nearest column, so take the inner whole columns
         * or the cleared remainder of the outer one shows as a dark line at
         * internal resolutions above 1x. */
        const float x0=ceilf((float)left*k-1e-3f),x1=floorf(((float)left+span)*k+1e-3f);
        if (!(x1>x0)) return UINT32_MAX;
        ax=(x1-x0)/(float)width;
        bx=x0-ax*(float)(left&1023u);
    }
    return dr_native_copy_view_begin(cpu,ax,bx);
}

/* Hgx_init_tobj_resource: entry notes a call from Hxs_GameOver. */
u32 sms_wipe_texture_begin(DrNativeCpu *cpu,u8 *mem) {
    (void)mem;
    return wipe_widened(cpu,mem) && cpu->lr==GAMEOVER_TEX_RETURN;
}

/* Exit: Hxs_GameOver's aspect uses the integer (width / height); give it
 * the texture width that yields the widened screen's real proportion. */
void sms_wipe_texture_end(DrNativeCpu *cpu,u8 *mem,u32 from_game_over) {
    if (!from_game_over || !wipe_widened(cpu,mem) || wipe.tex) return;
    const u32 width=WORD(HX_WIPER+HX_WIDTH),height=WORD(HX_WIPER+HX_HEIGHT),wx=HALF(IMG_WX),base=wipe.base[0];
    if (!height || !wx || !(base/height)) return;
    const float want=(float)(width/height)*(float)base/((float)(base/height)*(float)width);
    const long v=lroundf((float)wx*want);
    if (v<1 || v>0xFFFF || (u32)v==wx) return;
    SET16(IMG_WX,(u32)v);
    wipe.tex=true;wipe.tex_base=wx;wipe.tex_written=(u32)v;
}

/* ---- Pass scopes ------------------------------------------------------ */

/* The outermost ancestor of a pane narrower than 3/4 of the screen,
 * classified by thirds in the EFB, as the J2DPane rule does. */
static float tank_anchor(DrNativeCpu *cpu,u8 *mem,u32 console) {
    const u32 bound=WORD(console+0x29C);
    u32 pane=ptr_ok(cpu,bound,4) ? WORD(bound) : 0;
    float anchor=1.f;
    for (unsigned depth=0;depth<16 && ptr_ok(cpu,pane,0xE4);++depth) {
        const float x1=ui.map.ax*(float)SWORD(pane+0x24)+ui.map.bx;
        const float x2=ui.map.ax*(float)SWORD(pane+0x2C)+ui.map.bx;
        if (x2>x1 && x2-x1<EFB_W*0.75f) anchor=third((x1+x2)*0.5f);
        const u32 tree=WORD(pane+0xE0);
        pane=ptr_ok(cpu,tree,0x10) ? WORD(tree+0xC) : 0;
    }
    return anchor;
}

/* saved[0]: scope token, saved[1]: previous mode or UINT32_MAX,
 * saved[2]: previous particle flag or UINT32_MAX, saved[3..6]: previous
 * coordinate map, saved[7]: which map saved[3..6] holds (SAVED_*), or
 * SAVED_WIPE for a fader draw that widened the wiper. */
enum { SAVED_NONE, SAVED_MAP, SAVED_PMAP, SAVED_WIPE };

static void save_map(u32 *saved,const Map *m,u32 which) {
    saved[3]=dr_native_float32_bits(m->ax);saved[4]=dr_native_float32_bits(m->bx);
    saved[5]=dr_native_float32_bits(m->ay);saved[6]=dr_native_float32_bits(m->by);
    saved[7]=which;
}

static void load_map(const u32 *saved,Map *m) {
    *m=(Map){dr_native_float32(saved[3]),dr_native_float32(saved[4]),
             dr_native_float32(saved[5]),dr_native_float32(saved[6])};
}

/* A J2D pass: its mode, and its coordinate map taken from graphics (r5). */
static void enter_pass(DrNativeCpu *cpu,u8 *mem,u32 mode,u32 *saved) {
    saved[1]=ui.mode;ui.mode=mode;
    save_map(saved,&ui.map,SAVED_MAP);
    ui.map=graphics_map(cpu,mem,cpu->gpr[5],false);
}

void sms_scope_begin(DrNativeCpu *cpu,u8 *mem,u32 kind,u32 *saved) {
    for (unsigned i=0;i<8;++i) saved[i]=UINT32_MAX;
    saved[7]=SAVED_NONE;
    if (continuation(cpu)) return;
    if (kind==KIND_FADER && cpu->lr==GAMELOOP_FADER_RETURN) {
        /* End of the application frame: nothing may be open here. */
        reset_ui();
        cam.in_frame=false;
        saved[7]=SAVED_WIPE;
        wipe_begin(cpu,mem,live_scale());
        return;
    }
    const float s=scale();
    if (kind==KIND_FADER && s<=1.f) {
        saved[7]=SAVED_WIPE;
        wipe_begin(cpu,mem,s);
        return;
    }
    if (s<=1.f) return;
    const u32 self=cpu->gpr[3],cue=cpu->gpr[4];
    switch (kind) {
    case KIND_HUD:
        if (!(cue&CUE_DRAW) || !ptr_ok(cpu,self,0x554) || WORD(self)!=VT_GC_CONSOLE2) return;
        enter_pass(cpu,mem,MODE_HUD,saved);
        ui.piece_owner=0;ui.pieces=0;ui.piece_frame=ui.frame;
        saved[0]=dr_native_ui_view_begin(cpu,s,0.f);
        return;
    case KIND_MENU:
        if (!(cue&CUE_DRAW)) return;
        enter_pass(cpu,mem,MODE_MENU,saved);
        saved[0]=dr_native_ui_view_begin(cpu,s,0.f);
        return;
    case KIND_PLAIN:
        if (!(cue&CUE_DRAW)) return;
        saved[1]=ui.mode;ui.mode=MODE_PLAIN;
        saved[0]=dr_native_ui_view_begin(cpu,s,0.f);
        return;
    case KIND_PLAIN_DIRECT:
        saved[1]=ui.mode;ui.mode=MODE_PLAIN;
        saved[0]=dr_native_ui_view_begin(cpu,s,0.f);
        return;
    case KIND_TITLE:
        if (!(cue&CUE_DRAW) || !ptr_ok(cpu,self,0x2C0) || WORD(self)!=VT_CONSOLE_STR) return;
        /* GMSE01: masks at 0x28C/0x290, wipers at 0x294/0x298
         * (TExPane::mPane is at +0; see TConsoleStr::load 801725D8..801726CC). */
        for (unsigned i=0;i<4;++i) {
            const u32 ex=WORD(self+0x28C+4*i);
            ui.edge[i]=ptr_ok(cpu,ex,0x54) ? WORD(ex) : 0;
        }
        ui.stretch_owner=0;
        enter_pass(cpu,mem,MODE_TITLE,saved);
        saved[0]=dr_native_ui_view_begin(cpu,s,0.f);
        return;
    case KIND_STRETCH:
        if (!(cue&CUE_DRAW)) return;
        /* fall through */
    case KIND_STRETCH_ALWAYS:
        saved[1]=ui.mode;ui.mode=MODE_NONE;
        saved[0]=dr_native_ui_view_begin(cpu,1.f,0.f);
        return;
    case KIND_FADER:
        saved[1]=ui.mode;ui.mode=MODE_NONE;
        saved[0]=dr_native_ui_view_begin(cpu,1.f,0.f);
        saved[7]=SAVED_WIPE;
        wipe_begin(cpu,mem,s);
        return;
    case KIND_WATER:
        if (ui.mode!=MODE_HUD || !ptr_ok(cpu,self,0x554)) return;
        saved[0]=dr_native_ui_view_begin(cpu,s,tank_anchor(cpu,mem,self));
        return;
    case KIND_PARTICLES:
        if (!(cue&CUE_DRAW) || !ptr_ok(cpu,self,0x14)) return;
        if (WORD(self+0x10)!=WORD(G_EMITTER_4D2)) return;
        saved[2]=ui.particles;ui.particles=true;
        save_map(saved,&ui.pmap,SAVED_PMAP);
        ui.pmap=graphics_map(cpu,mem,cpu->gpr[5],true);
        return;
    }
}

void sms_scope_end(DrNativeCpu *cpu,u8 *mem,const u32 *saved) {
    if (saved[7]==SAVED_WIPE) wipe_end(cpu,mem);
    if (saved[2]!=UINT32_MAX) ui.particles=saved[2]!=0;
    if (saved[7]==SAVED_MAP) load_map(saved,&ui.map);
    else if (saved[7]==SAVED_PMAP) load_map(saved,&ui.pmap);
    if (saved[1]!=UINT32_MAX) {
        if (ui.mode==MODE_HUD) ui.piece_owner=0;
        if (ui.mode==MODE_TITLE) ui.stretch_owner=0;
        ui.mode=saved[1];
    }
    dr_native_ui_view_end(cpu,saved[0]);
}

/* ---- J2DPane::draw(x, y, ctx, isOrtho) -------------------------------- */

/* saved[0]: token, saved[1]: ownership (1 piece, 2 stretch), saved[2]: pane */
void sms_pane_begin(DrNativeCpu *cpu,u8 *mem,u32 *saved) {
    saved[0]=UINT32_MAX;saved[1]=0;saved[2]=0;
    if (continuation(cpu)) return;
    const u32 mode=ui.mode;
    if (mode!=MODE_HUD && mode!=MODE_MENU && mode!=MODE_TITLE) return;
    const float s=scale();
    if (s<=1.f) return;
    const u32 pane=cpu->gpr[3];
    if (!ptr_ok(cpu,pane,0xE4)) return;
    /* draw() skips the pane and all its children when hidden or empty. */
    const int32_t x1=SWORD(pane+0x14),y1=SWORD(pane+0x18),x2=SWORD(pane+0x1C),y2=SWORD(pane+0x20);
    if (!BYTE(pane+0xC) || x1>=x2 || y1>=y2) return;
    const u32 tree=WORD(pane+0xE0);
    const u32 parent=ptr_ok(cpu,tree,0x10) ? WORD(tree+0xC) : 0;
    int32_t ox,oy;
    if (ptr_ok(cpu,parent,0x34)) { ox=SWORD(parent+0x24);oy=SWORD(parent+0x28); }
    else { ox=(int32_t)cpu->gpr[4];oy=(int32_t)cpu->gpr[5]; }
    /* Global bounds as draw() is about to compute them, mapped to the EFB
     * through the projection GX actually uses (see graphics_map). The
     * context's own ortho is never loaded on these paths. */
    const Map *m=&ui.map;
    const float ex1=m->ax*(float)(ox+x1)+m->bx,ex2=m->ax*(float)(ox+x2)+m->bx;
    const float ey1=m->ay*(float)(oy+y1)+m->by,ey2=m->ay*(float)(oy+y2)+m->by;
    const bool leaf=WORD(pane+0xD8)==0;
    saved[2]=pane;

    if (mode==MODE_TITLE) {
        /* The edge masks and wipers cover the window. Widening their panes
         * inside the centered scope would not reach the margins: the pass's
         * viewport scissor is transformed with the scope (and J2D's own
         * scissor, used only by ortho-clipped screens, clamps x >= 0). Draw
         * them in a full-window scope instead. Their direct children return
         * to the centered layout. */
        if (!ui.stretch_owner) {
            for (unsigned i=0;i<4;++i) if (ui.edge[i] && ui.edge[i]==pane) {
                saved[0]=dr_native_ui_view_begin(cpu,1.f,0.f);
                saved[1]=2;ui.stretch_owner=pane;
                return;
            }
        } else if (parent==ui.stretch_owner) {
            saved[0]=dr_native_ui_view_begin(cpu,s,0.f);
        }
        return;
    }
    /* A childless pane spanning the whole screen is a backdrop or tint. */
    if (leaf && ex1<=1.f && ex2>=EFB_W-1.f) {
        saved[0]=dr_native_ui_view_begin(cpu,1.f,0.f);
        return;
    }
    if (mode==MODE_HUD && !ui.piece_owner && ex2-ex1<EFB_W*0.75f) {
        const float anchor=third((ex1+ex2)*0.5f);
        if (anchor!=0.f) saved[0]=dr_native_ui_view_begin(cpu,s,anchor);
        saved[1]=1;ui.piece_owner=pane;
        if (ui.pieces<32) ui.piece[ui.pieces++]=(Piece){ex1,ey1,ex2,ey2,anchor};
    }
}

void sms_pane_end(DrNativeCpu *cpu,u8 *mem,const u32 *saved) {
    (void)mem;
    if (saved[1]==1 && ui.piece_owner==saved[2]) ui.piece_owner=0;
    if (saved[1]==2 && ui.stretch_owner==saved[2]) ui.stretch_owner=0;
    dr_native_ui_view_end(cpu,saved[0]);
}

/* ---- JPADraw::draw(this = emitter + 0x30, camera) ---------------------- */

/* A 4D2 emitter follows the HUD piece it was emitted at (this or the last
 * console draw); others (menu sparkles, GO! trails) stay centered. */
u32 sms_emitter_begin(DrNativeCpu *cpu,u8 *mem) {
    if (!ui.particles || continuation(cpu)) return UINT32_MAX;
    const float s=scale();
    if (s<=1.f) return UINT32_MAX;
    const u32 emitter=cpu->gpr[3]-0x30u;
    float anchor=0.f;
    if (ptr_ok(cpu,emitter,0x170) && ui.piece_frame+1u>=ui.frame) {
        /* Emitter position in the 4D2 pass's projection, mapped to the EFB
         * like the recorded HUD pieces. */
        const float x=ui.pmap.ax*FLOAT(emitter+0x160)+ui.pmap.bx;
        const float y=ui.pmap.ay*FLOAT(emitter+0x164)+ui.pmap.by;
        for (u32 i=0;i<ui.pieces;++i) {
            const Piece *p=&ui.piece[i];
            if (x>=p->x1-16.f && x<=p->x2+16.f && y>=p->y1-16.f && y<=p->y2+16.f) {
                anchor=p->anchor;
                break;
            }
        }
    }
    return dr_native_ui_view_begin(cpu,s,anchor);
}
