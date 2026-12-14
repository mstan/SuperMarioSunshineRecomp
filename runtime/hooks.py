# SPDX-License-Identifier: MIT
"""GMSE01 revision 0. Addresses refer to the original DOL.

Each hooked address is a function entry (first word 7C0802A6 mflr r0,
preceded by a blr); HOOKMAP.md lists the verified words. Entry code runs
before the first guest instruction, so r3..r7 and lr are still the call's,
except when the body is entered at a call-return point (cpu->continue_pc
set after a miss, restart or checkpoint restore); the entry functions then
open nothing and every exit stays balanced.
"""
from native_hook_codegen import wrap_bodies

KIND_HUD, KIND_MENU, KIND_TITLE, KIND_PLAIN, KIND_PLAIN_DIRECT = 1, 2, 3, 4, 5
KIND_STRETCH, KIND_STRETCH_ALWAYS, KIND_FADER, KIND_WATER, KIND_PARTICLES = 6, 7, 8, 9, 10


def after_dol(output, profile, options):
    def scope(kind):
        return (f"""    extern void sms_scope_begin(DrNativeCpu*,u8*,u32,u32*);
    extern void sms_scope_end(DrNativeCpu*,u8*,const u32*);
    u32 sms_scope[8];
    sms_scope_begin(cpu,mem,{kind},sms_scope);""", "sms_scope_end(cpu,mem,sms_scope);")

    hooks = {
        # TMarDirector::direct: widen the main camera for the whole frame
        # (movement, culling, projection, effects), restore on every exit.
        "0x80299838": ("""    extern void sms_frame_begin(DrNativeCpu*,u8*);
    extern void sms_frame_end(DrNativeCpu*,u8*);
    sms_frame_begin(cpu,mem);""", "sms_frame_end(cpu,mem);"),
        # TMarDirector::setupObjects: the first frame of an area sets the
        # aspect here, after direct's entry; widen it before that frame moves.
        "0x802B76F4": ("""    extern void sms_camera_apply(DrNativeCpu*,u8*);""",
                       "sms_camera_apply(cpu,mem);"),
        # J2DPane::draw: HUD pieces by thirds, full-screen backdrops,
        # title card edge panes.
        "0x802CB6D4": ("""    extern void sms_pane_begin(DrNativeCpu*,u8*,u32*);
    extern void sms_pane_end(DrNativeCpu*,u8*,const u32*);
    u32 sms_pane[3];
    sms_pane_begin(cpu,mem,sms_pane);""", "sms_pane_end(cpu,mem,sms_pane);"),
        # JPADraw::draw: 4D2 particles follow their HUD piece.
        "0x80329610": ("""    extern u32 sms_emitter_begin(DrNativeCpu*,u8*);
    extern void dr_native_ui_view_end(DrNativeCpu*,u32);
    const u32 sms_emitter=sms_emitter_begin(cpu,mem);""",
                       "dr_native_ui_view_end(cpu,sms_emitter);"),
    }
    for address, kind in (
        ("0x8014083C", KIND_HUD),             # TGCConsole2::perform (HUD, ticker)
        ("0x801492A4", KIND_WATER),           # TGCConsole2::drawWaterBack
        ("0x801441E0", KIND_WATER),           # TGCConsole2::drawWater
        ("0x80144840", KIND_WATER),           # TGCConsole2::drawJuice
        ("0x80288DB8", KIND_PARTICLES),       # TEmitterViewObj::perform
        ("0x80171CA0", KIND_TITLE),           # TConsoleStr::perform
        ("0x80155788", KIND_MENU),            # TPauseMenu2::perform
        ("0x80151C88", KIND_MENU),            # TTalk2D2::perform (dialogue)
        ("0x80162028", KIND_MENU),            # TCardSave::perform
        ("0x8016CBA8", KIND_MENU),            # TCardLoad::perform (file select, options)
        ("0x801791D0", KIND_MENU),            # TGuide::perform (map)
        ("0x802A98B0", KIND_PLAIN),           # TTHPRender::perform (movies)
        ("0x80183060", KIND_PLAIN),           # TMovieSubTitle::perform
        ("0x802963F0", KIND_PLAIN),           # TNintendo2D::perform (logo)
        ("0x8017DA68", KIND_PLAIN),           # TProgSelect::perform (progressive prompt)
        ("0x80175EC4", KIND_PLAIN_DIRECT),    # TSelectDir::direct (episode select)
        ("0x80172C90", KIND_MENU),            # TSelectMenu::perform (episode select letterbox msk1/msk2)
        ("0x80175560", KIND_STRETCH),         # TSelectGrad::perform (its background)
        ("0x8018E78C", KIND_STRETCH),         # TMapDrawWall::perform (in-wall screen)
        ("0x8017D354", KIND_STRETCH_ALWAYS),  # TSunGlass::draw (sunglasses tint)
        ("0x8013FC88", KIND_FADER),           # TSMSFader::draw (fades and wipes)
    ):
        hooks[address] = scope(kind)
    wrap_bodies(output, hooks)
