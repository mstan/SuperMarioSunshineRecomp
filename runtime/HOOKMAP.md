# GMSE01 widescreen hook map

GMSE01 revision 0. Addresses refer to the original DOL (sha1
a6782903ef79d4196c8489ecb1b57decb5b3728f, at disc offset 0x1E000).
Decomp references are doldecomp/sms @ 1ba4e45f (CC0). Every hooked address
was checked in the DOL: first word `7C0802A6` (mflr r0), previous word
`4E800020` (blr), last word of the symbol's extent `4E800020`. The second
word is listed to make each expectation unique. "Scope" means
`dr_native_ui_view_begin/end`; C = centered (anchor 0, scale = pixel
aspect), I = identity/full window (scale 1). Every hook is a no-op when
pixel aspect <= 1.

| Area | Guest address (symbol) | Prologue / epilogue | Guest offsets used (decomp source) | Expected words / guard | Risks |
|---|---|---|---|---|---|
| 3D view + culling | 80299838 `TMarDirector::direct` | Pro: latch one scale for the frame; if `mSetupDone`, widen `gpCamera->mAspect` = base x scale. Epi: restore base if the field still holds our value. | director+0x260 `mSetupDone` (System/MarDirector.hpp:351; DOL `lbz r0,0x260(r26)` @80299858). gpCamera 8040D0A8 (ctor `stw r31,-0x7118(r13)` @80025E58, r13=804141C0). mAspect cam+0x4C (JDrama/JDRCamera.hpp:109; DOL `stfs f0,0x4c(r22)` @802B8BA4). Projection built from it in CUE_MOVE (Camera/cameragc.cpp:961, copied to graphics :986-994; demo cameras CameraDemo.cpp:101,129). | `7C0802A6 90010004`. Identity: vtable +0 = 803ACDE8 and +0x20 = 803ACE0C (CPolarSubCamera ctor @80025D14..80025D98). Expected value: game constant 0x3FAC40B3 (=660*0.9134614f/448, constant at 80416B74 = 3F69D89C) or our last write; a value in (G, 8G] is treated as a stale expansion and rebased on G; anything else is left untouched. | Not restored if the frame is abandoned by an interpreter fallback (next entry recomputes from the remembered base, no compounding). A snapshot taken mid-frame holds the widened value; recovered by the stale-expansion rule. Wider culling changes gameplay state, not only drawing: `LIVE_FLAG_CLIPPED_OUT` gates animation calc and joint positions (liveactor.cpp:369-436), enemy recycling (`TEnemyManager::getFarOutEnemy`, enemymanager.cpp:440), `TChorobei`/`TCannonDom::perform` (cannon.cpp:98,197), NPC particles (NpcBase.cpp:701); the camera's near-plane wall check also uses mAspect (CameraBGCheck.cpp:44, `calcInHouseNo_`, feeding unk2C8 read by direct @80299CBC). Simulation therefore depends on window shape; replay reproduces it because the latched view is recorded per field (machine_session.inc:25-30, :586-589); netplay would need an agreed aspect. Paused frames do not rebuild the projection (CUE_MOVE blocked), so a resize while paused shows until unpause. |
| 3D, first frame of an area | 802B76F4 `TMarDirector::setupObjects` | Epi: apply the widening (setupObjects runs inside direct after its prologue). | Formula at System/MarDirectorSetupObjects.cpp:323-331. Single caller: `bl` @802998B8 in direct. | `7C0802A6 3C80803B`; same guards as above. | None beyond the row above. |
| Culling | 802260CC `SetViewFrustumClipCheckPerspective` | Not hooked: every caller passes `gpCamera->mAspect` (MarioUtil/DrawUtil.cpp:624; callers AnimalManager.cpp:34, NpcManager.cpp:312, livemanager.cpp:45, fishoid/DebuTelesa/pakkun/conductor/gesso/elecNokonoko/enemyAttachment), so it follows the widened field. | 11 `bl` callers found in the DOL. | `7C0802A6 90010004` (recorded only). | Caches fovy/aspect (DrawUtil.cpp:627); a changed aspect recomputes. |
| Screen-projected effects | 8022BA74 `SMS_GetLightPerspectiveForEffectMtx`, mirrors, water, particles, lens flare | Not hooked: all read gpCamera aspect during the same frame (MarioUtil/MtxUtil.cpp:418-421; Map/MapMirror.cpp:37,53,66; Player/ModelWaterManager.cpp:1823; System/EmitterViewObj.cpp:49,176; Camera/lensflare.cpp:95). | — | — | Mirror texture keeps its size, so reflections lose horizontal resolution. Lens flare sprites are drawn in a stretched full-screen ortho and become wider ovals. |
| Heat haze | 8019F83C `TShimmer::perform` | Not hooked. Uses the full-EFB screen texture and the camera effect matrix (Map/Shimmer.cpp:28-49), both widened together. | — | `7C0802A6 90010004` (recorded only). | Needs in-game check (Sirena/Corona heat). |
| HUD pass | 8014083C `TGCConsole2::perform` | Pro (cue & CUE_DRAW only): mode=HUD, capture the pass coordinate map from graphics (r5), reset piece list, open C scope. Epi: close, restore mode. Message ticker (`J2DTextBox::draw(x,y)` with scissor `unk544`, not via J2DPane::draw) stays in C. | graphics+0x54 viewport, +0x74 projection, +0xB4 view (JDrama/JDRGraphics.hpp:49-52; DOL `stw r5,0x54(r3)` @802F9568; TOrthoProj::perform `addi r31,r30,0x74` @802F7874, `addi r3,r30,0xb4` @802F789C). Draw order GC2D/GCConsole2.cpp:4833-4866. | `7C0802A6 90010004`; vtable 803C0304 (ctor @8014FC0C). | `performMovement`/`performCalcAnim` are inlined here; only the CUE_DRAW call opens a scope. |
| HUD pieces, backdrops, title card edges | 802CB6D4 `J2DPane::draw(x,y,ctx,isOrtho)` | Pro: recompute this pane's global bounds as draw() will, map ortho->EFB with ctx. HUD: the outermost pane narrower than 3/4 of 640 opens a scope anchored by the third its center lies in (-1/0/+1), descendants inherit; record the piece. HUD/menu: a childless pane spanning the full width opens I. Title: msk1/msk2/wp_l/wp_r open I; their direct children reopen C. Epi: close, clear ownership. | pane+0x0C visible, +0x14 mBounds, +0x24 mGlobalBounds, +0xD0 child list (+0xD8 count), +0xE0 link list -> parent tree, parent = tree+0xC (J2D/J2DPane.hpp:121-139; JSupport/JSUList.hpp:28-48,177-212; J2DPane.cpp:166-224; DOL loads @802CB898-802CB8E0). The context (r6) is not read. | `7C0802A6 3D00803E`. No writes. Only active in HUD, menu and title modes. Bounds are mapped to the EFB through graphics->mProjMtx (+0x74) and mViewportRect (+0x54) captured at the pass entry, not through the context's ortho, which these passes never load (J2DOrthoGraph::setPort 802ED180 is called only from 802CFF9C and JUTConsole; no hooked pass calls GXSetProjection). In TMarDirector the projection is "Group 2D"'s TOrthoProj 0..600 x 16..464 (initECDisp 8029B8D4..8029B990; constants 80416600..80416624), so 600-wide layouts span the 640-wide EFB. | Hot path (every pane); cost is one mode test outside those modes. A piece whose center crosses a third during an animation jumps anchors (same as the port). |
| FLUDD gauge | 801492A4 `drawWaterBack`, 801441E0 `drawWater`, 80144840 `drawJuice` | Pro (only in HUD mode): open a scope anchored like the HUD piece containing the tank pane (walk up from `unk29C` pane, outermost ancestor < 3/4 width, thirds of the EFB through the pass map; default +1). Epi: close. | console+0x29C TBoundPane* (GCConsole2.hpp:257; DOL `lwz r3,0x29c(r31)` @80144584), TBoundPane+0 pane (BoundPane.hpp:26), pane+0x24 global bounds. Fills are orthographic raw GX quads (GCConsole2.cpp:1895,3285,3382). | `7C0802A6 90010004` x3. Callers all inside perform (@80143F34, @801441AC, @80144104/3C/74/88). | The port classes a perspective HUD draw as the tank; in GMSE01 these fills are ortho. drawWaterBack runs before the HUD screen, so it uses last frame's bounds. |
| HUD 2D particles | 80288DB8 `TEmitterViewObj::perform`, 80329610 `JPADraw::draw` | perform: flag "4D2 drawing" when `unk10 == gpEmitterManager4D2` (8040E1E4) and CUE_DRAW, and capture its graphics' projection, viewport and view translation. JPADraw: emitter = this-0x30; map its position to the EFB with that; if within 16 px of a HUD piece (also in EFB) recorded this or last frame, use that piece's anchor, else C. Epi: close. | view+0x10 manager (EmitterViewObj.hpp:102; DOL `lwz r3,0x10(r28)` @80288E34); emitter+0x30 JPADraw (DOL `addi r3,r3,0x30` @803250B8), emitter+0x160 global translation (JPAEmitter.hpp:339; DOL @803252D0). 4D2 placed in "Group 2D" under ortho 0..600 x 16..464 (System/MarDirectorInitECT.cpp:213-236). | `7C0802A6 90010004` (both). No writes. | Particles and panes share the "Group 2D" projection, so both are mapped the same way. File select/save sparkles share 4D2 and stay centered by design. |
| Fades and wipes | 8013FC88 `TSMSFader::draw` | gameLoop call (lr = 802A62CC): reset host draw state, open nothing (no scope can be open: direct has returned). Other callers (TShineFader, TSMSFader::perform inside lists): open I. Epi: close. | Call site: vtable slot +0x28 = 8013FC88, `blrl` @802A62C8 after GXSetViewport/Scissor/ortho (System/Application.cpp:848-861). | `7C0802A6 90010004`; TSMSFader vtable 803BFFC8 (recorded; no writes, so not checked). | Circle/iris and corner wipes are stretched to ovals (port behaves the same). |
| Sunglasses tint | 8017D354 `TSunGlass::draw` | Pro: open I. Epi: close. | Draws the viewport rect (GC2D/SunGlass.cpp:30-90). | `7C0802A6 90010004`. | Defensive: normally unscoped already. |
| In-wall blue screen | 8018E78C `TMapDrawWall::perform` | Pro (CUE_DRAW): open I. Epi: close. | Quad -n..640+n (Map/MapDraw.cpp:18-60). | `7C0802A6 90010004`. | Defensive: normally unscoped already. |
| Stage title card, GO!, Shine Get, Too Bad | 80171CA0 `TConsoleStr::perform` | Pro (CUE_DRAW): mode=title, capture the four edge panes, open C. Epi: close. Edge panes then draw in I via the J2DPane hook; their children (names) return to C. | **ConsoleStr.hpp:97-104 offset comments assume 9/5 shine/miss letters; GMSE01 compiles 6/7 (ConsoleStr.hpp:74-78), 4 bytes less**: masks at +0x28C/+0x290, wipers +0x294/+0x298, story titles +0x29C/+0x2A0, display state +0x2B4 (DOL TConsoleStr::load @80172660, @801726A4, @801726CC, @801725F4; perform `lwz r0,0x2b4(r31)` @80171CDC). TExPane+0 mPane (ExPane.hpp:131). Screen at +0x14 (DOL @801724A4). | `7C0802A6 90010004`; vtable 803C0C78 (ctor @80172850). No writes. | Deviation from the brief: pane-rect widening inside the C scope cannot cover the margins because the pass's viewport scissor is transformed with the scope (the screen is a J2DSetScreen, mbClipToParent false, so J2D sets no pane scissor of its own); drawing the edge panes in I needs no guest writes. Children that move with a sliding wiper would detach from it (in-game check). If wp_l/wp_r carry edge artwork it is stretched horizontally. NX widens the same panes by 110 (ConsoleStr.cpp:163-176). |
| Title card load | 80172418 `TConsoleStr::load` | Not hooked (nothing persistent is changed). | — | `7C0802A6 3CA08039` (recorded only). | — |
| Pause menu | 80155788 `TPauseMenu2::perform` | Pro (CUE_DRAW): mode=menu, open C. Epi: close. | PauseMenu2.cpp:446-509. | `7C0802A6 90010004`. | Full-width childless panes (dimming) go to I; to verify which panes exist. |
| Dialogue | 80151C88 `TTalk2D2::perform` | As pause menu. | Talk2D2.cpp:1229; raw quad at global bounds (:1924) stays in the scope. | `7C0802A6 90010004`. | — |
| Save prompts | 80162028 `TCardSave::perform` | As pause menu. | CardSave.cpp:371; scissor :2428 transforms with the scope. | `7C0802A6 90010004`. | — |
| File select, title logo, options | 8016CBA8 `TCardLoad::perform` | As pause menu. Covers `TOptionControl::draw` (only caller `bl` @8016D918). | CardLoad.cpp:932-1177. | `7C0802A6 90010004`. | The 3D title scene behind is the widened gameplay camera. |
| Map | 801791D0 `TGuide::perform` | As pause menu: island, markers and cursor centered with original proportions; full-width childless panes (paper, bands, full grid rows) fill the window. | Guide.cpp:798-812. | `7C0802A6 90010004`. | Vertical grid lines stay 4:3 (port copies extra lines; not done here). If the paper has children it stays 4:3 and the paused game shows at the sides. |
| Movies | 802A98B0 `TTHPRender::perform` | Pro (CUE_DRAW): open C (pillarbox). Epi: close. | THPRender.cpp:11-20. | `7C0802A6 90010004`. | If the native THP path draws outside GX geometry, the scope may not apply. |
| Movie subtitles | 80183060 `TMovieSubTitle::perform` | Open C. | MovieSubtitle.cpp:71. | `7C0802A6 90010004`. | — |
| Nintendo logo | 802963F0 `TNintendo2D::perform` | Open C. | System/GCLogoDir.cpp:27. | `7C0802A6 90010004`. | — |
| Progressive scan prompt | 8017DA68 `TProgSelect::perform` | Open C. | ProgSelect.cpp:66-165. | `7C0802A6 90010004`. | — |
| Episode select | 80175EC4 `TSelectDir::direct` | Pro: open C around the whole director frame (2D, its own 4:3 shine camera at 1.3333334, particles). Epi: close. | SelectDir.cpp:173-232 (camera3D :192), :235. | `7C0802A6 90010004`. | Draws, EFB-to-XFB copy and clears all run inside the scope; copies are unaffected by the transform (to verify). |
| Episode select menu | 80172C90 `TSelectMenu::perform` | Menu pass (C with pane rules): the letterbox bands `msk1`/`msk2` are childless 600-wide J2DPictures (0,0,600,166 and 0,314,600,480, read live) and draw in I; the rest stays centered. | SelectMenu.cpp:268-276 (the NX build widens the same panes by 110 px per side), :1199-1202. | `7C0802A6 90010004`. | Found in capture: without this hook the bands were pillarboxed in Fit. |
| Episode select background | 80175560 `TSelectGrad::perform` | Pro (CUE_DRAW): open I inside the C scope. Epi: close. | SelectMenu.cpp:81. | `7C0802A6 90010004`. | — |
| Not hooked | `CPolarSubCamera::perform` 80023004, `GXSetScissor` 80363138, `TMenuDirector` (debug stage list), "Group 2D 2" | Camera handled at the field; scissors follow scopes in the engine; debug menu unreachable in retail; "Group 2D 2" content stays stretched. | — | 80023004: `7C0802A6 90010004` (recorded only). | Unknown 2D objects outside the hooked classes draw stretched. |

## Wipes (all drawn by `TSMSFader::draw`, outside every scope)

| Type (ScrnFader.hpp:17-37) | Handler (hx_wiper.c:199-206) | EFB copy |
|---|---|---|
| 1/2 circle in/out | `Hx_Circle` :563 | 48x48 center copy redrawn in place (`__Hx_FrBufferMorf` :322-366) |
| 3/4 corner circles | `Hx_Test1` :1686 | no |
| 5/6 twisting tiles | `Hx_Test5` :2179 | 64x64 tiles (:2256) |
| 7/8 spiral | `Hx_Test4` :2056 | no |
| 9/10 curved sweep | `Hx_Test2R` :1891 / `Hx_Test2` :1795 | no |
| 11 door | `Hx_Door` :886 | 160x16 strips (:817, :862) |
| 12 logo | `Hx_Logo` :1507 | no (textures) |
| 13 game over | `Hx_GameOver` :1045 | no (texture) |
| 14/15 fade, 16/17 box | `fill_rect` / `draw_wipe_box` (ScrnFader.cpp:15,46) | no |

Every copy and its redraw use the same EFB coordinates at identity, so the
copies stay aligned when stretched. Copying inside a scope would not.

## Open questions (need the Phase 1 build or a capture)

1. Scanout extent (resolved): `SMS_SCANOUT_W/H` = 640x448. The engine
   presents the VI XFB width x ACV height (448 lines, no bars) at 640:448
   with widescreen off, so the ratio is 1 at the original framing.
2. Native body presence (resolved): all 25 entries wrap generated native
   bodies in the GMSE01 build.
3. Coordinate frames (resolved in review): the passes draw under the
   perform list's projection ("Group 2D" 0..600 x 16..464), read from
   graphics->mProjMtx at each pass entry for panes and particles alike.
4. Which pause, map and title screen panes are childless and full-width
   (I) and whether wp_l/wp_r are plain black.
5. Snapshot load mid-frame with a different window shape: covered by
   the stale-expansion rule; not exercised.
6. Bodies entered at a call-return point (cpu->continue_pc, after a miss,
   restart or checkpoint restore) run the entry hooks with the callee's
   registers; the hooks detect it and open nothing (engine-wide: wrap_bodies
   places entry code before the continuation dispatch).
7. Header include paths: the pinned engine's
   `third_party/lle/recompiler/src` and `include`.
