// What the app has chosen, as the core takes it (frame/Chosen.hpp).
#include "frame/Chosen.hpp"

namespace atlas::frame {

std::expected<ChosenRead, std::string> read_chosen_block(std::span<const std::byte> block) {
    (void)block;
    return std::unexpected("not read yet");
}

bool pin_gives_way(std::span<const ShownShape> shown, std::uint32_t key, double bound_px) noexcept {
    (void)shown;
    (void)key;
    (void)bound_px;
    return false;
}

} // namespace atlas::frame
