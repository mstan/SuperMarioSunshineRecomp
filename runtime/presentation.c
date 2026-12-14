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
 * The only guest write is the main camera's aspect field. It is guarded by
 * object identity (gpCamera, both vtables) and by its expected value, and is
 * restored when the director frame ends. Every scope is closed in reverse
 * order on every exit path of its hooked function. With no expansion
 * (pixel aspect <= 1) no hook opens a scope, and the only possible write
 * repairs a widened aspect no unhooked run can hold (a checkpoint captured
 * mid-frame).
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

#define WORD(a) dr_native_memory_read(cpu,mem,(a),4,true,cpu->work)
#define BYTE(a) dr_native_memory_read(cpu,mem,(a),1,true,cpu->work)
#define SWORD(a) ((int32_t)WORD(a))
#define FLOAT(a) dr_native_float32(WORD(a))
#define SET(a,v) dr_native_memory_write(cpu,mem,(a),4,(v),true,cpu->work)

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
 * coordinate map, saved[7]: which map saved[3..6] holds (SAVED_*). */
enum { SAVED_NONE, SAVED_MAP, SAVED_PMAP };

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
        return;
    }
    const float s=scale();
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
    case KIND_FADER:
        saved[1]=ui.mode;ui.mode=MODE_NONE;
        saved[0]=dr_native_ui_view_begin(cpu,1.f,0.f);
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
    (void)mem;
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
