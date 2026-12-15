// The frame's check on the phones' Bionic (ENGINE.md's checks: VK facts' hash lines): what the app's map packs and
// decides for one settled frame, held bit for bit to the host build's on each phone and on the emulator. The frame is
// the app's over the APK's bundled Westerkerk (tiles/amsterdam.atlas) at the engine references' home (amsterdam.py's
// main camera: 430 m, bearing 52°, map pitch 52°) on S1 (1080 × 2400 px at 1080/412), at rest, at the sunny moment of
// 1 October 2026, 16:00 (the port's sun bits), in full mode, with the app's map's choices (its screen fields on the
// ground, FrameOptions::grounded; the coarser pack around the active one; the drawn pack's profile on the theme:
// frame/MapFrame.hpp), settled without drawing (FrameBuilder::decide: the world's tiles built and drawn, their sun bits
// in, every fade over).
//
// What is hashed (SHA-256), each part apart, so that a difference says where it lies:
//   - stage T's, a part a pass: for every tile drawn, the heaps' bytes the GPU reads, exactly as many as the pass
//   packed
//     (the buildings' with the light the frame wrote over them, but for the rows their items took in the item table,
//     which follow the order the workers finish in), and the pass's cells, numbers and triangles;
//   - stage F's: `block`, the frame's block, but for the frame's number and the item table's length, which follow how
//     the world settled; `tiles`, the tiles drawn with their cells, fades, places and sun bits; `order`, the painter's
//     order, each item by what it is (its tile, its kind, its place in the gather order, its owner, its building) with
//     its first slot, its detail, its band and its depth in double; `slots`, the kinds' thresholds and where each
//     pass's ground slots begin.
// The vertex stage's maths, which the GPU does, is not in it, nor the passes' own lists of a frame.
//
// The frame's passes are the ground, the buildings, the trees, the street furniture and the composite. The canal names
// are shaped under the platform's kerning rule (text::platform_rounding, which VK facts measures with Android's Paint),
// so they are left out: VK facts' text.glyphs line holds their shaping to Android's. The check makes no noise fields.
// It needs a device for the heaps and draws nothing. The host build computes the same (tests/frame/
// frame_check_test.cpp), and frame_check_expected is its hash. The twin's check (frame/TwinCheck.hpp) takes the same
// camera and moment.
#pragma once

#include "gpu/Device.hpp"
#include "gpu/PipelineCache.hpp"
#include "style/CameraState.hpp"
#include "style/Theme.hpp"
#include "tiles/Store.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace atlas::frame {

/// The passes the check's frame has (frame/PassRegistry.cpp's names).
inline constexpr std::array<std::string_view, 5> frame_check_passes{"composite", "ground", "buildings", "trees",
                                                                    "things"};

/// The check's camera: the engine references' home on S1 at rest, as the app writes it (no engine mode; the world's
/// choice of pack).
[[nodiscard]] style::CameraState frame_check_camera() noexcept;

/// The check's moment: amsterdam.py's sunny moment of 1 October 2026, 16:00, as Kotlin writes it (tests/style/
/// ThemeTest.cpp's values), its sun the port's bits (sun::bundled_sun).
[[nodiscard]] style::ThemeBlock frame_check_theme() noexcept;

/// What the check hashed.
struct FrameCheck {
    /// A part: a pass's name, or `block`, `tiles`, `order` or `slots`, and its SHA-256's first 8 bytes (big-endian).
    struct Part {
        std::string name;
        std::uint64_t hash = 0;
    };
    std::uint64_t hash = 0;   ///< the parts' digests, in their order, hashed the same way
    std::vector<Part> parts;  ///< stage T's, in the passes' order, then stage F's
    std::uint32_t frames = 0; ///< frames decided, the check's own the last
    std::size_t tiles = 0;    ///< tiles drawn
    std::size_t bytes = 0;    ///< the heaps' bytes they hold
    std::size_t items = 0;    ///< items in the painter's order
    std::size_t samples = 0;  ///< the tiles' sun samples
    std::size_t lit = 0;      ///< of them, those the sun is on
};

/// The frame's check over `westerkerk` (the bundled Westerkerk's render pack) on `device`, its frame builder's
/// pipelines through `cache` (none are made: nothing is drawn). It runs the world's two workers and its sun, and takes
/// a few seconds of a phone's cores.
[[nodiscard]] gpu::Result<FrameCheck> frame_check(const gpu::Device& device, const gpu::PipelineCache& cache,
                                                  tiles::PackRef westerkerk);

/// The host build's hash of the frame's check; 0 until its first run has named it.
inline constexpr std::uint64_t frame_check_expected = 0;

/// A check's parts, as `<name> <hash>, <name> <hash>, …`.
[[nodiscard]] std::string parts_of(const FrameCheck& check);

/// `frame <hash> ok`, or `frame <hash> FAIL expected <hash>: <its parts>`, or `frame unavailable: <why>`.
[[nodiscard]] std::string frame_line(const gpu::Device& device, const gpu::PipelineCache& cache,
                                     tiles::PackRef westerkerk);

} // namespace atlas::frame
