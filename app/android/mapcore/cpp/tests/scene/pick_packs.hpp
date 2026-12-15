// The packs a test's picks look in (scene/Pick.hpp), as the app's do (frame/MapFrame.cpp's pick).
#pragma once

#include "scene/Pick.hpp"
#include "scene/Residency.hpp"

#include <algorithm>
#include <memory>
#include <span>
#include <vector>

namespace atlas::test {

/// The packs the tiles `resident` came from, each at the zoom of its chunks, once: a pick decodes every tile its ray
/// may meet for each pack it is given, so one named again costs as much again.
[[nodiscard]] inline std::vector<scene::PickPack>
pick_packs(std::span<const std::shared_ptr<const scene::ResidentTile>> resident) {
    std::vector<scene::PickPack> packs;
    for (const std::shared_ptr<const scene::ResidentTile>& tile : resident) {
        if (tile == nullptr) continue;
        const bool known = std::ranges::any_of(
            packs, [&](const scene::PickPack& p) { return p.id == tile->pack && p.z == tile->key.z; });
        if (!known) packs.push_back({.id = tile->pack, .z = tile->key.z});
    }
    return packs;
}

} // namespace atlas::test
