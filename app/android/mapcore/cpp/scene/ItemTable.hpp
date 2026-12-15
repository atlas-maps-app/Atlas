// The item table (plan-vector D1 "The scene", D6, T7): the painter-order units of the objects group (a building, a
// part, a tree, a lamp, a region item, ...), one row each, in structures of arrays, never per-feature objects. Per row:
// the point and offset the renders sort it by (render/amsterdam.py's gatherItems: Item(cam.cam(p)[2] + offset, ...),
// M1b's reference point and sort offset), the point the radius cut tests, its place in the renders' gather order (its
// list, then its source order: the stable sort's tie-break), its kind (Selectors' detail bands), its painter slots per
// detail band (an upper bound of the primitives it draws at a camera in that band: D6) and its tile.
//
// Rows come from the tiles' stage-T builders as tiles become resident (scene/Residency.hpp) and go with them; the
// render thread alone changes the table, between frames. A freed row is reused; rows keep their numbers while they
// live, so the ranks' order (frame/Ranks.hpp) survives a tile's arrival or departure. The columns grow together, all at
// one size (reserve: an add that finds no room doubles them).
//
// A row's points are its tile's, in its pack frame's metres, as its builder gave them; its place maps them into the
// frame drawn (scene/World.hpp: a place for each pack frame), as the tiles' own geometry is placed where it is drawn,
// so that a change of the frame drawn (a frame cell crossed) moves the places and rewrites no row.
#pragma once

#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace atlas::scene {

/// The detail bands of an item (Selectors.hpp): its kind's distance thresholds split its depth into up to four.
inline constexpr std::size_t bands = 4;

/// An item's flags.
namespace item_flag {
inline constexpr std::uint16_t near_plane = 1; ///< its bounds may reach within the near plane (the clipping variant)
inline constexpr std::uint16_t radius = 2;     ///< the renders' radius cut applies to it (in engine mode)
/// It is masked: a coarser pack's item whose reference point lies inside the active pack's box (D3), never drawn.
inline constexpr std::uint16_t masked = 4;
/// It is drawn only in the app's map (FrameState::grounded): a bridge's railing at the edges of its street as wide as
/// its way there; or only outside it: the renders' railing at the edges of their street half as wide.
inline constexpr std::uint16_t app = 8;
inline constexpr std::uint16_t renders = 16;
} // namespace item_flag

/// What a stage-T builder adds for one item.
struct ItemSpec {
    /// The point the renders sort it by (frame metres: x east, y up, z south) and the offset added to its depth.
    double x = 0;
    double y = 0;
    double z = 0;
    double offset = 0;
    /// The point the radius cut tests (frame metres, x and z).
    double cut_x = 0;
    double cut_z = 0;
    /// Its place in the renders' gather order: its list (buildings 0, parts 1, nodes 2, region items 3, facades 4) in
    /// the high bits, its source order in the low 40 (order_of).
    std::uint64_t order = 0;
    /// Its kind (Selectors' row) and flags.
    std::uint16_t kind = 0;
    std::uint16_t flags = 0;
    /// Its painter slots in each detail band, nearest band first.
    std::array<std::uint32_t, bands> slots{};
    /// The least depth at which it is drawn (gatherItems: 2 m; 3 m for furniture at eye level).
    float min_depth = 2.0F;
    /// The most depth of its cut point on the ground (cut_x, 0, cut_z) at which it may be drawn: beyond it the ranks
    /// leave it out, as a door whose node lies beyond the 75 m the doors pass draws it within (geometry/Doors.cpp);
    /// none for every other kind.
    float max_depth = std::numeric_limits<float>::infinity();
    /// The radius of a sphere about its sort point that holds everything it draws (the frustum test, metres).
    float radius = 0.0F;
    /// The tile it belongs to (Residency's handle).
    std::uint32_t tile = 0;
    /// The cell of its tile its feature lies in, as the pack's cell table has it (bit `cell` of a CoverTile's cells):
    /// what stands up of a tile kept under one fading in draws its cells under that tile alone (scene/Cover.hpp's
    /// upright). Beside `tile`, in the padding before `owner`, so that an item takes no more room.
    std::uint8_t cell = 0;
    /// Its owner, as the likeness harness keys owners (owner_key): the OSM element it draws.
    std::uint64_t owner = 0;
    /// The building it draws, keyed as `owner` is: an outline's own key, a part's outline's (where the part names one,
    /// else its own); 0 for an item of no building. The building the app asks about is drawn by the items of its key
    /// (frame/Ranks.hpp).
    std::uint64_t building = 0;
};

/// A place: the map of a frame's metres into the frame drawn's, x = x0 + sx·x east and z = z0 + sz·z south, y as it is.
/// Every frame is equirectangular (view/Frames.hpp), so this is view::convert's map, to rounding. Place 0 is the frame
/// drawn's own, which moves nothing; a row's until it is given another.
struct ItemPlace {
    double x0 = 0;
    double sx = 1;
    double z0 = 0;
    double sz = 1;

    [[nodiscard]] constexpr double x(double v) const noexcept { return x0 + (sx * v); }
    [[nodiscard]] constexpr double z(double v) const noexcept { return z0 + (sz * v); }
};

/// An owner's key: its kind (AnchorItems' OwnerType: 1 node, 2 way, 3 relation, 4 an area of either, 5 none in OSM) in
/// the top byte and its OSM id below; 0 for none.
inline constexpr std::uint8_t owner_kind_area = 4;
[[nodiscard]] constexpr std::uint64_t owner_key(std::uint8_t kind, std::uint64_t id) noexcept {
    return (std::uint64_t{kind} << 56U) | (id & ((std::uint64_t{1} << 56U) - 1));
}

/// An item's place in the gather order: its list and its source order.
[[nodiscard]] constexpr std::uint64_t order_of(std::uint32_t list, std::uint64_t source) noexcept {
    return (std::uint64_t{list} << 40U) | (source & ((std::uint64_t{1} << 40U) - 1));
}

/// The rows.
class ItemTable {
public:
    /// No row.
    static constexpr std::uint32_t none = std::numeric_limits<std::uint32_t>::max();

    /// Adds an item; returns its row.
    std::uint32_t add(const ItemSpec& item);
    /// Frees a row (its tile left the scene).
    void remove(std::uint32_t row) noexcept;
    /// Rewrites a live row with `item`; the row keeps its number and its place.
    void update(std::uint32_t row, const ItemSpec& item) noexcept;
    /// Sets or clears a live row's flag `flag` (item_flag::masked).
    void set_flag(std::uint32_t row, std::uint16_t flag, bool on) noexcept;
    /// Frees every row of tile `tile`; returns how many.
    std::size_t remove_tile(std::uint32_t tile) noexcept;
    /// Forgets every row (the places stay).
    void clear() noexcept;
    /// Room for `rows` rows in all (in use or free) without the columns growing: a growth moves every column's rows,
    /// about 110 bytes a row, on the render thread, so the world makes the room at rest (scene/World.cpp) and a tile
    /// that arrives in a pinch finds it. Changes no row; never shrinks.
    void reserve(std::size_t rows);
    /// The rows the columns hold room for, and how many times they grew (by reserve, or by an add that found no room).
    [[nodiscard]] std::size_t capacity() const noexcept { return alive_.capacity(); }
    [[nodiscard]] std::uint64_t growths() const noexcept { return growths_; }

    /// Adds a place; returns its number.
    std::uint32_t add_place(const ItemPlace& place);
    /// Moves place `place` (the frame drawn changed): its rows follow it, none rewritten.
    void move_place(std::uint32_t place, const ItemPlace& to) noexcept;
    /// Gives live row `row` place `place`.
    void set_place(std::uint32_t row, std::uint32_t place) noexcept;
    /// The places, by number, and each row's.
    [[nodiscard]] std::span<const ItemPlace> places() const noexcept { return places_; }
    [[nodiscard]] std::span<const std::uint32_t> place() const noexcept { return place_; }

    /// The rows in use and the rows the table holds (in use or free).
    [[nodiscard]] std::size_t live() const noexcept { return live_; }
    [[nodiscard]] std::size_t rows() const noexcept { return x_.size(); }
    [[nodiscard]] bool alive(std::uint32_t row) const noexcept { return row < alive_.size() && alive_[row] != 0; }
    /// How many rows were added or freed since the table was made (the ranks' cue to fix their order).
    [[nodiscard]] std::uint64_t changes() const noexcept { return changes_; }

    // The columns, by row (the points in their tile's pack frame, which the row's place maps into the frame drawn).
    [[nodiscard]] std::span<const double> x() const noexcept { return x_; }
    [[nodiscard]] std::span<const double> y() const noexcept { return y_; }
    [[nodiscard]] std::span<const double> z() const noexcept { return z_; }
    [[nodiscard]] std::span<const double> offset() const noexcept { return offset_; }
    [[nodiscard]] std::span<const double> cut_x() const noexcept { return cut_x_; }
    [[nodiscard]] std::span<const double> cut_z() const noexcept { return cut_z_; }
    [[nodiscard]] std::span<const std::uint64_t> order() const noexcept { return order_; }
    [[nodiscard]] std::span<const std::uint16_t> kind() const noexcept { return kind_; }
    [[nodiscard]] std::span<const std::uint16_t> flags() const noexcept { return flags_; }
    [[nodiscard]] std::span<const float> min_depth() const noexcept { return min_depth_; }
    [[nodiscard]] std::span<const float> max_depth() const noexcept { return max_depth_; }
    [[nodiscard]] std::span<const float> radius() const noexcept { return radius_; }
    [[nodiscard]] std::span<const std::uint32_t> tile() const noexcept { return tile_; }
    [[nodiscard]] std::span<const std::uint64_t> owner() const noexcept { return owner_; }
    [[nodiscard]] std::span<const std::uint64_t> building() const noexcept { return building_; }
    [[nodiscard]] std::span<const std::uint8_t> cell() const noexcept { return cell_; }
    [[nodiscard]] std::span<const std::uint8_t> alive_rows() const noexcept { return alive_; }
    /// Row `row`'s slots in band `band`.
    [[nodiscard]] std::uint32_t slots(std::uint32_t row, std::size_t band) const noexcept {
        return slots_[row * bands + band];
    }

#if defined(ATLAS_TESTS)
    /// A test's broken table: the radii one row short of the other columns.
    void shorten_radii() noexcept { radius_.pop_back(); }
#endif

private:
    std::vector<double> x_, y_, z_, offset_, cut_x_, cut_z_;
    std::vector<std::uint64_t> order_;
    std::vector<std::uint16_t> kind_, flags_;
    std::vector<float> min_depth_, max_depth_, radius_;
    std::vector<std::uint32_t> tile_;
    std::vector<std::uint64_t> owner_;
    std::vector<std::uint64_t> building_;
    std::vector<std::uint8_t> cell_;
    std::vector<std::uint32_t> place_;
    std::vector<std::uint32_t> slots_; // bands per row
    std::vector<std::uint8_t> alive_;
    std::vector<std::uint32_t> free_;
    std::vector<ItemPlace> places_{ItemPlace{}};
    std::size_t live_ = 0;
    std::uint64_t changes_ = 0;
    std::uint64_t growths_ = 0;
};

} // namespace atlas::scene
