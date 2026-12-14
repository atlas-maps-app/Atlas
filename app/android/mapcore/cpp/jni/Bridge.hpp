// The façade's native side (plan-vector T9, Appendix D): the JNI entry points of app.atlas.mapcore.Native, registered
// by JNI_OnLoad (jni/Registry.cpp) after the class's ABI matches the library's, and the layouts both sides share.
#pragma once

#include "standin/FrameRecord.hpp"

#include <jni.h>

#include <cstdint>
#include <span>
#include <string>

namespace atlas::jni {

/// The façade's ABI (MapCore.ABI and Native.ABI in Kotlin): an APK built against another core refuses to load it. 2:
/// Native.resetGuard (VK facts' "Reset guard"). 3: Native.create and Native.facts take the app's process exits and
/// this process's start, which the crash guard reads a marker by (gpu/Guard.hpp). 4: Native.map, packs and moment
/// (the app's map, K11). 5: Native.painter (the renderer's painter's order, to compare with true depth). 6:
/// Native.labels (the map's labels drawn by the core, ENGINE.md step 2). 7: Native.screen (the screen's haze and
/// vignette on or off, the app's Look settings). 8: Native.labels' block holds each label at the band's top as well
/// (LBL2), which a grown label is drawn from. 9: Native.twinLine (VK facts' twin check, frame/TwinCheck.hpp). 10:
/// Native.compositeLine (VK facts' composite check, frame/CompositeCheck.hpp). 11: Native.wantedWindows, windowBox
/// and buildWindow (the windows the phone builds, ENGINE.md step 3). 12: Native.windowsInView and mergeWindow (a
/// window built again from Overpass's diff since its data's date). 13: Native.buildWindow and mergeWindow take the
/// window's data as files, which the core maps. 14: Native.windowVersion (a window of another version is built again
/// from its kept data). 15: Native.screen takes the paper grain as well (the app's Look settings). 16:
/// Native.editWindow (the user's own edits written into a window's data, ENGINE.md step 6). 17: the camera state's
/// version 2, 544 bytes, with the location the map shows (its puck drawn by the core, ENGINE.md step 6). 18:
/// Native.markers (the map's markers drawn by the core, ENGINE.md step 6). 19: Native.routes (the map's routes and
/// areas drawn by the core). 20: Native.pick (the building under a point of the view, with its OSM id). 21: Native.ask
/// (the building FillIn asks about, drawn plain in its flat colour and hatched before the answer). 22:
/// Native.coreFieldsLine (the noise fields' check on the core's device, made on the GPU where it passes the byte
/// check). 23: the camera state's version 3, 552 bytes, with the parts of the picture the map leaves out (a switch for
/// every layer and effect, style::camera_part). 24: Native.blurLine (VK facts' blur check, passes/BlurCheck.hpp). 25:
/// Native.painter gone (the phone draws true depth alone since 30 October; the core keeps the painter's order for its
/// own checks), and Native.wantedLevels and levelsInView (a frame cell's levels' tiles the map wants, and those it
/// draws, ENGINE.md one pack per country, step 7). 26: the world's fetch (ENGINE.md step 6): Native.packs' remote world
/// packs by their SHA-256, and Native.worldCache, worldHeld, worldHead, worldWants, worldBlocks and worldKeep. 27: the
/// world's names (ENGINE.md step 5's step 9): Native.namesWanted (the names the frames show without a sprite),
/// Native.names (their sprites, the app's) and Native.testNames (names no tile holds, a test's). 28: the theme block's
/// version 2, which carries the place its sun's azimuth and elevation are of (the moment lights the place the map
/// draws; the world's look takes the terminator from it). 29: the world's waters' names: Native.namesWanted's looks
/// have a fifth, a water's (scene::NameStyle::water), and Native.testNames takes the waters' kinds and a river. 30:
/// Native.ask takes the roof the building is asked about in (FillIn's roof question: its house, scene/House.hpp), and a
/// negative wall for walls whose colour is not asked about. 31: the world a kept country keeps (ENGINE.md step 11):
/// Native.worldKept (its packs' heads and tiles' chunks pinned in the world's cache, what is lacking said) and
/// Native.worldKeptRange (a fetched range of one of them kept). 32: Native.worldDrop says whether the pinned keep stays
/// (a new world's keep is whole before the old world's goes). 33: Native.passes (the passes the map's frames record,
/// by name: VK bench's configurations and its split of the GPU's time by pass), Native.passCounts and
/// Native.publishRecords (every frame record handed on as a measurement ends) and Native.stageF (the map's stage F by
/// part, kept while VK bench asks). 34: the terrain's relief (ENGINE.md part 6, step 2): Native.terrainWants,
/// terrainBlocks and terrainKeep (a country's terrain packs fetched by range, as the world's), Native.terrain (the
/// relief on or off) and Native.terrainSources (the sources of the relief drawn, for the credit line); Native.packs and
/// Native.worldHead take a terrain pack's kind (5). 35: Native.setHidden (the frame loop held while the app's window is
/// hidden) and Native.updateScene (the map's scene updated without a frame while hidden, at each fix of the location
/// followed). 36: Native.updateScene gone again (nothing called it: the screens' location stops at the window's
/// ON_STOP, the event that hides; part 2b's point 6). 37: the camera state's version 4, with the location's look (live,
/// or old: a last known position, its puck drawn grey). 38: FrameSource.on (told at each attach the session takes,
/// after an off of losses alone too, its one new try made at the next attach) and Native.offByLosses (whether the map
/// is off for losses alone, the card's own line).
inline constexpr jint abi = 38;

/// The Kotlin class whose static natives the library registers.
inline constexpr const char* native_class = "app/atlas/mapcore/Native";

/// The frame source's optional upcalls (FrameSource.kt) as the frame loop looks them up at an attach: off, told once
/// when the core turns the map off for the session, and on, told at each attach the session takes. The lookups being
/// optional, a name or signature apart from the interface's would leave the app untold on a phone: :mapcorecheck's
/// FacadeTest looks them up and calls them through the host build's test entry (TestBridge.cpp) as the loop does.
inline constexpr const char* source_off = "off";
inline constexpr const char* source_off_signature = "(Ljava/lang/String;)V";
inline constexpr const char* source_on = "on";
inline constexpr const char* source_on_signature = "()V";

/// The natives of Native, as RegisterNatives takes them.
[[nodiscard]] std::span<const JNINativeMethod> facade_methods() noexcept;

/// Registers the façade's natives on `cls` after checking its static int field ABI; "" on success, else the refusal.
[[nodiscard]] std::string register_facade(JNIEnv* env, jclass cls);

/// The offset tables of the layouts the façade shares with Kotlin (the camera state, the frame records), as text:
/// "<layout> version <v> size <n>" then "<layout>.<field> <offset> <size>" lines.
[[nodiscard]] std::string layout_tables();

/// One frame as the core reports it to VK bench (Native.records, MK/FrameRecords.kt).
using standin::FrameRecord;
namespace frame_flag = standin::frame_flag;

} // namespace atlas::jni
