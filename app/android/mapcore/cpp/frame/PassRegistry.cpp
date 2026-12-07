// The pass registry (frame/PassRegistry.hpp). Created by K7; its registration lines are the coordinator's (plan-vector
// D19): a feature package asks for its pass's line, and the coordinator adds it here, one line per pass.
#include "frame/PassRegistry.hpp"

#include "passes/Chosen.hpp"
#include "passes/Composite.hpp"
#include "passes/Doors.hpp"
#include "passes/Frosted.hpp"
#include "passes/Ground.hpp"
#include "passes/GroundText.hpp"
#include "passes/House.hpp"
#include "passes/Items.hpp"
#include "passes/Labels.hpp"
#include "passes/Markers.hpp"
#include "passes/Overlays.hpp"
#include "passes/Relief.hpp"
#include "passes/Routes.hpp"
#include "passes/Shopfronts.hpp"
#include "passes/Things.hpp"
#include "passes/Trees.hpp"
#include "passes/Walls.hpp"
#include "passes/World.hpp"

#include <algorithm>
#include <array>

namespace atlas::frame {

namespace {

template <class P>
[[nodiscard]] std::unique_ptr<Pass> make() {
    return std::make_unique<P>();
}

// ---- The passes, one line each, in the order the frame records phases that tie (the coordinator's lines).
constexpr std::array registry{
    Registration{.name = "composite", .make = &make<passes::Composite>},    // K7: the composite subpass (D5.4)
    Registration{.name = "frosted", .make = &make<passes::Frosted>},        // K11b: the frosted backdrops (D5.1)
    Registration{.name = "ground", .make = &make<passes::Ground>},          // K9: the ground (D10, D8's shadows)
    Registration{.name = "buildings", .make = &make<passes::Buildings>},    // K10: the buildings (D10), true depth
    Registration{.name = "house", .make = &make<passes::House>},            // ENGINE.md step 6: the asked house
    Registration{.name = "chosen", .make = &make<passes::Chosen>},          // the chosen shapes (frame/Chosen.hpp)
    Registration{.name = "trees", .make = &make<passes::Trees>},            // ENGINE.md step 4: the trees, true depth
    Registration{.name = "things", .make = &make<passes::Things>},          // ENGINE.md step 4: the street furniture
    Registration{.name = "items", .make = &make<passes::Items>},            // ENGINE.md step 4: a region's items
    Registration{.name = "doors", .make = &make<passes::Doors>},            // ENGINE.md step 4: doors and numbers
    Registration{.name = "shopfronts", .make = &make<passes::Shopfronts>},  // ENGINE.md step 4: shops, terraces
    Registration{.name = "ground_text", .make = &make<passes::GroundText>}, // K13: the canal names, the ground's last
    Registration{.name = "routes", .make = &make<passes::Routes>},          // ENGINE.md step 6: routes and areas
    Registration{.name = "markers", .make = &make<passes::Markers>},        // ENGINE.md step 6: updates before labels
    Registration{.name = "labels", .make = &make<passes::Labels>},          // K13: the board's labels (D13)
    Registration{.name = "overlays", .make = &make<passes::Overlays>},      // ENGINE.md step 6: the location's puck
    Registration{.name = "world", .make = &make<passes::World>},            // ENGINE.md step 5: the world
    Registration{.name = "relief", .make = &make<passes::Relief>},          // ENGINE.md part 6: the terrain's light
};

} // namespace

std::span<const Registration> registrations() noexcept { return registry; }

std::vector<std::unique_ptr<Pass>> make_passes(std::span<const std::string_view> only) {
    std::vector<std::unique_ptr<Pass>> out;
    for (const Registration& r : registry) {
        if (only.empty() || std::ranges::find(only, r.name) != only.end()) out.push_back(r.make());
    }
    return out;
}

} // namespace atlas::frame
