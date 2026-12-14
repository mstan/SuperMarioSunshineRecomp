/* SPDX-License-Identifier: MIT */
/* Host-only pinning test for runtime/presentation.c (no game data).
 * Builds the guest objects the hooks read in a synthetic MEM1, using the
 * GMSE01 layouts listed in HOOKMAP.md, and emulates the engine's scope stack
 * (function_cpu.inc dr_native_ui_view_begin/end, including its LIFO check).
 *
 *   clang -std=c11 -Wall -Wextra -I<engine>/third_party/lle/recompiler/src \
 *         -I<engine>/include tests/presentation_harness.c -lm -o harness
 */
#include "../runtime/presentation.c"
#include <stdio.h>
#include <stdlib.h>

/* ---- engine stand-ins ---------------------------------------------------- */
static u8 *ram;
static unsigned stores,begins,failures;
static float aspect_now=1.f;
static u32 depth;
static float stack_s[64],stack_a[64],cur_s=1.f,cur_a=0.f;

static u32 off(u32 ea) { return (ea&~0x40000000u)-0x80000000u; }
static u32 rd(u32 ea,unsigned n) { u32 v=0; for (unsigned i=0;i<n;++i) v=v<<8|ram[off(ea)+i]; return v; }
static void wr(u32 ea,unsigned n,u32 v) { for (unsigned i=0;i<n;++i) ram[off(ea)+i]=(u8)(v>>(8*(n-1-i))); }
static void wf(u32 ea,float f) { wr(ea,4,dr_native_float32_bits(f)); }

u32 dr_native_load8(DrNativeCpu *c,u32 ea,u64 w) { (void)c;(void)w; return rd(ea,1); }
u32 dr_native_load16(DrNativeCpu *c,u32 ea,u64 w) { (void)c;(void)w; return rd(ea,2); }
u32 dr_native_load32(DrNativeCpu *c,u32 ea,u64 w) { (void)c;(void)w; return rd(ea,4); }
void dr_native_store8(DrNativeCpu *c,u32 ea,u32 v,u64 w) { (void)c;(void)w; ++stores; wr(ea,1,v); }
void dr_native_store16(DrNativeCpu *c,u32 ea,u32 v,u64 w) { (void)c;(void)w; ++stores; wr(ea,2,v); }
void dr_native_store32(DrNativeCpu *c,u32 ea,u32 v,u64 w) { (void)c;(void)w; ++stores; wr(ea,4,v); }
u32 dr_native_read_observed(DrNativeCpu *c,u32 ea,unsigned b,u64 w) { (void)c;(void)ea;(void)b;(void)w; abort(); }
void dr_native_write_observed(DrNativeCpu *c,u32 ea,unsigned b,u32 v,u64 w) { (void)c;(void)ea;(void)b;(void)v;(void)w; abort(); }
u8 *dr_native_mem1_tagged(const DrNativeCpu *c,u32 a,u32 l) { (void)c;(void)a;(void)l; return NULL; }

float dr_native_ui_view_pixel_aspect(uint32_t w,uint32_t h) { (void)w;(void)h; return aspect_now; }
uint32_t dr_native_ui_view_begin(DrNativeCpu *c,float s,float a) {
    (void)c; ++begins;
    if (s==1.f && !depth) return UINT32_MAX;
    if (!(s>0.f) || depth>=64u) { printf("FAIL begin s=%g depth=%u\n",s,depth); ++failures; return UINT32_MAX; }
    stack_s[depth]=cur_s;stack_a[depth]=cur_a;
    cur_s=1.f/s;cur_a=a;
    return depth++;
}
void dr_native_ui_view_end(DrNativeCpu *c,uint32_t t) {
    (void)c;
    if (t==UINT32_MAX) return;
    if (t+1u!=depth) { printf("FAIL end token=%u depth=%u\n",t,depth); ++failures; return; }
    --depth; cur_s=stack_s[t]; cur_a=stack_a[t];
}

/* ---- checks -------------------------------------------------------------- */
#define CHECK(cond,...) do { if (!(cond)) { printf("FAIL %s:%d ",__FILE__,__LINE__); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

static DrNativeCpu cpu;
static u8 *mem;

/* Guest layout (synthetic heap addresses). */
enum {
    DIRECTOR=0x80500000u, CAMERA=0x80501000u, GRAPHICS=0x80502000u,
    CONSOLE=0x80503000u, VIEWOBJ=0x80504000u, MANAGER=0x80505000u,
    EMITTER=0x80506000u, CTX=0x80509000u, PANES=0x80510000u,
};

static void ortho(u32 g,float t,float b,float l,float r) {
    for (unsigned i=0;i<16;++i) wf(g+GFX_PROJ+4*i,0.f);
    wf(g+GFX_PROJ+0x00,2.f/(r-l)); wf(g+GFX_PROJ+0x0C,-(r+l)/(r-l));
    wf(g+GFX_PROJ+0x14,2.f/(t-b)); wf(g+GFX_PROJ+0x1C,-(t+b)/(t-b));
    wf(g+GFX_PROJ+0x28,-0.001f);   wf(g+GFX_PROJ+0x3C,1.f);
    for (unsigned i=0;i<12;++i) wf(g+GFX_VIEW+4*i,(i%5==0) ? 1.f : 0.f);
    wr(g+GFX_VIEWPORT,4,0);wr(g+GFX_VIEWPORT+4,4,0);wr(g+GFX_VIEWPORT+8,4,640);wr(g+GFX_VIEWPORT+12,4,448);
}

/* J2DPane: visible +0xC, mBounds +0x14, mGlobalBounds +0x24, child count
 * +0xD8, tree link list +0xE0 (parent JSUTree, whose object is at +0xC). */
static u32 pane(unsigned i,u32 parent,int x1,int y1,int x2,int y2,u32 children) {
    const u32 p=PANES+i*0x100u;
    wr(p+0xC,1,1);
    wr(p+0x14,4,(u32)x1);wr(p+0x18,4,(u32)y1);wr(p+0x1C,4,(u32)x2);wr(p+0x20,4,(u32)y2);
    wr(p+0xD8,4,children);
    wr(p+0xE0,4,parent ? parent+0xD0u : 0u);
    wr(p+0xD0+0xC,4,p);
    return p;
}

/* Mirrors J2DPane::draw: compute global bounds, then children. */
static void draw_pane(u32 p,int x,int y,float *anchor_seen) {
    cpu.gpr[3]=p;cpu.gpr[4]=(u32)x;cpu.gpr[5]=(u32)y;cpu.gpr[6]=CTX;
    u32 saved[3];
    sms_pane_begin(&cpu,mem,saved);
    if (anchor_seen) *anchor_seen=(depth && cur_s!=1.f) ? cur_a : (depth ? 99.f : -99.f);
    const u32 tree=rd(p+0xE0,4);
    const u32 parent=tree ? rd(tree+0xC,4) : 0;
    const int gx=parent ? (int)rd(parent+0x24,4) : x, gy=parent ? (int)rd(parent+0x28,4) : y;
    wr(p+0x24,4,(u32)((int)rd(p+0x14,4)+gx));wr(p+0x28,4,(u32)((int)rd(p+0x18,4)+gy));
    wr(p+0x2C,4,(u32)((int)rd(p+0x1C,4)+gx));wr(p+0x30,4,(u32)((int)rd(p+0x20,4)+gy));
    sms_pane_end(&cpu,mem,saved);
}

static void setup(void) {
    memset(ram,0,0x01800000u);
    memset(&cpu,0,sizeof cpu);
    cpu.mem1=ram;cpu.mem1_size=0x01800000u;mem=ram;
    memset(&cam,0,sizeof cam);memset(&ui,0,sizeof ui);reset_ui();
    depth=0;cur_s=1.f;cur_a=0.f;stores=0;begins=0;
    /* director with mSetupDone, gpCamera with both vtables and G */
    wr(DIRECTOR+0x260,1,1);
    wr(G_CAMERA,4,CAMERA);wr(CAMERA,4,VT_POLAR_CAMERA);wr(CAMERA+0x20,4,VT_POLAR_JSTAGE);
    wr(CAMERA+CAMERA_ASPECT,4,GAME_ASPECT_BITS);
    ortho(GRAPHICS,16.f,464.f,0.f,600.f);           /* "Group 2D" TOrthoProj */
    wr(CONSOLE,4,VT_GC_CONSOLE2);
    wr(G_EMITTER_4D2,4,MANAGER);wr(VIEWOBJ+0x10,4,MANAGER);
    /* The passes' J2DOrthoGraph(graphics->getViewport()): type 1, bounds and
     * ortho 0,0,640,448. Its ortho is never loaded into GX. */
    wr(CTX+4,4,1);wr(CTX+0x10,4,640);wr(CTX+0x14,4,448);wr(CTX+0xE0,4,640);wr(CTX+0xE4,4,448);
    cpu.gpr[6]=CTX;
}

static void frame_begin(void) { cpu.gpr[3]=DIRECTOR; sms_frame_begin(&cpu,mem); }
static void frame_end(void) { sms_frame_end(&cpu,mem); }
static u32 aspect_bits(void) { return rd(CAMERA+CAMERA_ASPECT,4); }

/* One HUD pass: root screen 600x480 holding a left, right, centre and
 * near-boundary piece plus a 600-wide childless backdrop. */
static void hud_pass(float a[6]) {
    u32 hud[8];
    cpu.gpr[3]=CONSOLE;cpu.gpr[4]=CUE_DRAW;cpu.gpr[5]=GRAPHICS;
    sms_scope_begin(&cpu,mem,KIND_HUD,hud);
    const u32 root=pane(0,0,0,0,600,480,5);
    const u32 left=pane(1,root,20,30,120,60,1), leaf=pane(2,left,0,0,50,20,0);
    const u32 right=pane(3,root,480,30,580,60,0), centre=pane(4,root,250,30,350,60,0);
    const u32 edge=pane(5,root,160,30,250,60,0); /* centre 205: EFB 218.7, middle third */
    const u32 back=pane(6,root,0,0,600,480,0);
    cpu.gpr[3]=root;
    {   /* root, then children in order (as J2DPane::draw recurses) */
        u32 saved[3];
        cpu.gpr[4]=0;cpu.gpr[5]=0;
        sms_pane_begin(&cpu,mem,saved);
        wr(root+0x24,4,0);wr(root+0x28,4,0);wr(root+0x2C,4,600);wr(root+0x30,4,480);
        u32 s2[3];cpu.gpr[3]=left;cpu.gpr[4]=0;cpu.gpr[5]=0;cpu.gpr[6]=CTX;
        sms_pane_begin(&cpu,mem,s2);
        a[0]=depth ? cur_a : -99.f;
        wr(left+0x24,4,20);wr(left+0x28,4,30);wr(left+0x2C,4,120);wr(left+0x30,4,60);
        draw_pane(leaf,0,0,&a[1]);
        sms_pane_end(&cpu,mem,s2);
        draw_pane(right,0,0,&a[2]);
        draw_pane(centre,0,0,&a[3]);
        draw_pane(edge,0,0,&a[4]);
        draw_pane(back,0,0,NULL);
        a[5]=0.f;
        {   /* the backdrop opens a full-window scope */
            cpu.gpr[3]=back;cpu.gpr[4]=0;cpu.gpr[5]=0;
            u32 s3[3];sms_pane_begin(&cpu,mem,s3);
            a[5]=cur_s;
            sms_pane_end(&cpu,mem,s3);
        }
        sms_pane_end(&cpu,mem,saved);
    }
    sms_scope_end(&cpu,mem,hud);
}

int main(void) {
    ram=calloc(1,0x01800000u);
    if (!ram) return 2;
    float a[6];

    /* 1. Off and unavailable: no write, no scope, every frame. */
    const float offs[2]={1.f,0.f};
    for (unsigned k=0;k<2;++k) {
        setup();aspect_now=offs[k];
        for (unsigned f=0;f<3;++f) {
            frame_begin();sms_camera_apply(&cpu,mem);hud_pass(a);frame_end();
            cpu.lr=GAMELOOP_FADER_RETURN;u32 fd[8];sms_scope_begin(&cpu,mem,KIND_FADER,fd);sms_scope_end(&cpu,mem,fd);cpu.lr=0;
        }
        CHECK(stores==0,"off %g stores=%u",offs[k],stores);
        CHECK(begins==0,"off %g begins=%u",offs[k],begins);
        CHECK(aspect_bits()==GAME_ASPECT_BITS,"off aspect %08X",aspect_bits());
    }

    /* 2. 16:9: widen inside the frame, restore exactly, never compound. */
    setup();aspect_now=(16.f/9.f)/(4.f/3.f);
    const u32 wide=dr_native_float32_bits(dr_native_float32(GAME_ASPECT_BITS)*aspect_now);
    for (unsigned f=0;f<3;++f) {
        frame_begin();CHECK(aspect_bits()==wide,"frame %u inside %08X",f,aspect_bits());
        frame_end();CHECK(aspect_bits()==GAME_ASPECT_BITS,"frame %u after %08X",f,aspect_bits());
    }
    frame_begin();                      /* abandoned frame (interpreter fallback) */
    frame_begin();CHECK(aspect_bits()==wide,"abandoned frame compounds %08X",aspect_bits());
    frame_end();CHECK(aspect_bits()==GAME_ASPECT_BITS,"abandoned restore %08X",aspect_bits());

    /* 3. Checkpoint captured mid-frame (stale widened value, no host state). */
    setup();aspect_now=1.f;
    wr(CAMERA+CAMERA_ASPECT,4,dr_native_float32_bits(dr_native_float32(GAME_ASPECT_BITS)*1.5f));
    frame_begin();frame_end();
    CHECK(aspect_bits()==GAME_ASPECT_BITS,"stale value at Off %08X",aspect_bits());
    setup();aspect_now=2.f;
    wr(CAMERA+CAMERA_ASPECT,4,dr_native_float32_bits(dr_native_float32(GAME_ASPECT_BITS)*1.5f));
    frame_begin();
    CHECK(aspect_bits()==dr_native_float32_bits(dr_native_float32(GAME_ASPECT_BITS)*2.f),"stale rebased %08X",aspect_bits());
    frame_end();

    /* 4. Identity: another object at gpCamera is never written. */
    setup();aspect_now=2.f;wr(CAMERA+0x20,4,0x803E1A94u);
    frame_begin();frame_end();
    CHECK(stores==0,"foreign camera written %u",stores);

    /* 5. HUD under the 600-wide "Group 2D" ortho. */
    setup();aspect_now=2.f;
    frame_begin();hud_pass(a);frame_end();
    CHECK(a[0]==-1.f,"left piece anchor %g",a[0]);
    CHECK(a[1]==-1.f,"left child inherits %g",a[1]);
    CHECK(a[2]==1.f,"right piece anchor %g",a[2]);
    CHECK(a[3]==0.f,"centre piece anchor %g",a[3]);
    CHECK(a[4]==0.f,"piece at ortho centre 205 is in the middle third, anchor %g",a[4]);
    CHECK(a[5]==1.f,"600-wide backdrop draws full window, scale %g",a[5]);
    CHECK(depth==0,"scopes left open %u",depth);

    /* 6. A 4D2 particle at the right piece follows it. */
    {
        u32 pv[8];
        frame_begin();hud_pass(a);
        cpu.gpr[3]=VIEWOBJ;cpu.gpr[4]=CUE_DRAW;cpu.gpr[5]=GRAPHICS;
        sms_scope_begin(&cpu,mem,KIND_PARTICLES,pv);
        wf(EMITTER+0x160,575.f);wf(EMITTER+0x164,45.f);   /* inside 480..580 x 30..60 */
        cpu.gpr[3]=EMITTER+0x30u;
        const u32 t=sms_emitter_begin(&cpu,mem);
        CHECK(depth==1 && cur_a==1.f,"particle anchor %g depth %u",cur_a,depth);
        dr_native_ui_view_end(&cpu,t);
        sms_scope_end(&cpu,mem,pv);frame_end();
        CHECK(depth==0,"particle scopes open %u",depth);
    }

    /* 7. Continuation entries interpret no registers and open nothing. */
    setup();aspect_now=2.f;
    cpu.continue_pc=0x80299BA4u;cpu.gpr[3]=DIRECTOR;
    sms_frame_begin(&cpu,mem);
    CHECK(stores==0,"continuation frame wrote %u",stores);
    u32 cs[8];cpu.gpr[3]=CONSOLE;cpu.gpr[4]=CUE_DRAW;cpu.gpr[5]=GRAPHICS;
    sms_scope_begin(&cpu,mem,KIND_MENU,cs);
    CHECK(cs[0]==UINT32_MAX && depth==0,"continuation opened a scope");
    sms_scope_end(&cpu,mem,cs);
    cpu.continue_pc=0;

    /* 8. Title card: edge panes full window, their children centred. */
    setup();aspect_now=2.f;
    {
        const u32 cstr=0x80507000u, ex=0x80508000u;
        wr(cstr,4,VT_CONSOLE_STR);
        const u32 root=pane(0,0,0,0,600,480,2);
        const u32 msk=pane(1,root,0,0,600,60,1), name=pane(2,msk,100,10,500,50,0);
        for (unsigned i=0;i<4;++i) { wr(cstr+0x28C+4*i,4,ex+0x60*i); wr(ex+0x60*i,4,i==0 ? msk : 0); }
        u32 ts[8];
        frame_begin();
        cpu.gpr[3]=cstr;cpu.gpr[4]=CUE_DRAW;cpu.gpr[5]=GRAPHICS;
        sms_scope_begin(&cpu,mem,KIND_TITLE,ts);
        u32 r[3];cpu.gpr[3]=root;cpu.gpr[4]=0;cpu.gpr[5]=0;sms_pane_begin(&cpu,mem,r);
        wr(root+0x24,4,0);wr(root+0x28,4,0);
        u32 m[3];cpu.gpr[3]=msk;sms_pane_begin(&cpu,mem,m);
        CHECK(cur_s==1.f,"mask not full window %g",cur_s);
        wr(msk+0x24,4,0);wr(msk+0x28,4,0);
        u32 n[3];cpu.gpr[3]=name;sms_pane_begin(&cpu,mem,n);
        CHECK(cur_s==0.5f && cur_a==0.f,"name not centred %g %g",cur_s,cur_a);
        sms_pane_end(&cpu,mem,n);sms_pane_end(&cpu,mem,m);sms_pane_end(&cpu,mem,r);
        sms_scope_end(&cpu,mem,ts);frame_end();
        CHECK(depth==0,"title scopes open %u",depth);
    }

    /* 9. The gameLoop fader call opens nothing; other callers open I. */
    setup();aspect_now=2.f;
    {
        u32 fd[8];cpu.lr=GAMELOOP_FADER_RETURN;
        sms_scope_begin(&cpu,mem,KIND_FADER,fd);
        CHECK(fd[0]==UINT32_MAX && depth==0,"gameLoop fader scoped");
        sms_scope_end(&cpu,mem,fd);cpu.lr=0;
    }

    printf(failures ? "presentation harness: %u failure(s)\n" : "presentation harness: pass\n",failures);
    free(ram);
    return failures!=0;
}
