// A window of the map the phone builds itself (load/Window.hpp).
#include "load/Window.hpp"

#include "base/arena.hpp"
#include "base/pymath/PyMath.hpp"
#include "gen/data/tradition_fr_paris.hpp"
#include "gen/data/tradition_gb_terrace.hpp"
#include "gen/data/tradition_it_tuscan.hpp"
#include "gen/data/tradition_nl_amsterdam.hpp"
#include "gen/data/tradition_no_timber.hpp"
#include "load/Countries.hpp"
#include "load/Cut.hpp"
#include "load/PackHead.hpp"
#include "load/PackStyle.hpp"
#include "load/Regions.hpp"
#include "tiles/Container.hpp"
#include "tiles/Grid.hpp"
#include "tiles/Json.hpp"
#include "tiles/PackWriter.hpp"
#include "tiles/SectionWriter.hpp"
#include "tiles/Source.hpp"
#include "tiles/TileWriter.hpp"
#include "tiles/layers/Buildings.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <format>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>

namespace atlas::load {

namespace {

namespace tl = atlas::tiles;

/// regions.py's metres per degree of latitude, and of longitude at the equator.
constexpr double kz = 110540.0;
constexpr double kx_equator = 111320.0;

constexpr std::array<std::uint8_t, 1> window_levels{window_level};

/// A grid integer's degrees.
[[nodiscard]] double degrees(std::int32_t grid) noexcept { return static_cast<double>(grid) / 1e7; }

/// Java's Math.round(v · 10^4) / 10^4: four decimals, a half rounded up (RegionConfig's round).
[[nodiscard]] double round4(double v) noexcept { return std::floor((v * 1e4) + 0.5) / 1e4; }

/// A double written so that it reads back to itself.
[[nodiscard]] std::string exact(double v) {
    std::array<char, 32> buf{};
    const int n = std::snprintf(buf.data(), buf.size(), "%.17g", v);
    return n > 0 ? std::string(buf.data(), static_cast<std::size_t>(n)) : std::string("0");
}

/// A JSON string's text (the names and zones a window writes are plain ASCII).
[[nodiscard]] std::string quoted(std::string_view s) { return std::format("\"{}\"", s); }

/// The traditions compiled into the core, each read once.
struct Traditions {
    struct Entry {
        std::string_view name;
        std::span<const std::uint8_t> bytes;
        std::shared_ptr<const Tradition> read;
    };
    std::array<Entry, 5> entries = {{
        {.name = "fr_paris", .bytes = data::tradition_fr_paris, .read = nullptr},
        {.name = "gb_terrace", .bytes = data::tradition_gb_terrace, .read = nullptr},
        {.name = "it_tuscan", .bytes = data::tradition_it_tuscan, .read = nullptr},
        {.name = "nl_amsterdam", .bytes = data::tradition_nl_amsterdam, .read = nullptr},
        {.name = "no_timber", .bytes = data::tradition_no_timber, .read = nullptr},
    }};

    Traditions() {
        for (Entry& e : entries) {
            auto t = read_tradition(std::as_bytes(e.bytes));
            if (t) e.read = std::move(*t);
        }
    }
};

} // namespace

std::string window_version() { return std::format("{} {}", stage_p_version, style_version()); }

std::array<double, 4> window_box(const tiles::TileKey& tile, double margin) noexcept {
    const std::array<std::int32_t, 4> b = tl::tile_box(tile);
    const double south = degrees(b[0]);
    const double west = degrees(b[1]);
    const double north = degrees(b[2]);
    const double east = degrees(b[3]);
    // the margin along the parallel farthest from the equator, where a degree of longitude is shortest (in pymath, so
    // every phone asks for the same box)
    const double widest = std::min(89.0, std::max(std::abs(south), std::abs(north)));
    const double dlat = margin / kz;
    const double dlon = margin / (kx_equator * pymath::cos(pymath::radians(widest)));
    return {std::max(-90.0, south - dlat), std::max(-180.0, west - dlon), std::min(90.0, north + dlat),
            std::min(180.0, east + dlon)};
}

tiles::Frame frame_of(const tiles::TileKey& tile) noexcept {
    const auto shift = static_cast<std::uint32_t>(tile.z > frame_cell_level ? tile.z - frame_cell_level : 0);
    const tl::TileKey cell(std::min(tile.z, frame_cell_level), tile.x >> shift, tile.y >> shift);
    const tl::GridPoint c = tl::centre_of(tl::tile_box(cell));
    const double lat0 = round4(degrees(c.lat));
    const double lon0 = round4(degrees(c.lon));
    return {.lat0 = lat0, .lon0 = lon0, .kx = kx_equator * pymath::cos(pymath::radians(lat0)), .kz = kz};
}

// a zoo's woods are planted within a window's margin of its outline, so every window they reach holds the zoo
static_assert(zoo_woods_reach <= window_margin);

WindowPlace place_of(const tiles::TileKey& tile) {
    const tl::GridPoint c = tl::centre_of(tl::tile_box(tile));
    const double lat = degrees(c.lat);
    const double lon = degrees(c.lon);
    WindowPlace p;
    p.name = std::format("{}/{}/{}", tile.z, tile.x, tile.y);
    p.frame = frame_of(tile);
    p.region = "window";
    p.country = country_of(lat, lon);
    // The Netherlands follow the renders' New looks, as the bundled Westerkerk does (the user, 27 October: "the new
    // look is more subtle and more advanced", "We cant drop the tradition completely?"): the Dutch kit no more.
    // Elsewhere the country's tradition still gives a city its materials, which the New looks would paint as
    // Amsterdam's brick.
    p.new_looks = draws_new_looks(p.country);
    if (!p.new_looks) p.tradition = tradition_of(p.country);
    // drawn close up, so with the quay walls the buildings line and the doors on their facades, where the renders'
    // regions are cut for a view from afar (the user, 29 October, of the canal ring the Westerkerk is drawn from since
    // alpha 20: "I cannot see any reflections on the water", "Make sure no quality is lost")
    p.close_up = true;
    // the woods about a zoo or a theme park planted, as the renders plant a zoo's or a park's region: today's map drew
    // Artis's woods with their trees where the windows drew them dark and bare (the user, 29 October: "Make sure no
    // quality is lost")
    p.zoo_woods = true;
    p.zone = timezone_of(p.country, lat, lon);
    p.tz_h = tz_hours(p.zone);
    return p;
}

std::shared_ptr<const Tradition> tradition_named(std::string_view name) {
    static const Traditions traditions;
    for (const Traditions::Entry& e : traditions.entries) {
        if (e.name == name) return e.read;
    }
    return nullptr;
}

namespace {

/// The part of window `tb`'s box (tiles::tile_box: south, west, north, east) its data holds, as the data names it
/// (`atlas.box`, osm::Document::box: "south,west,north,east" on the grid): nothing where the data names none, which is
/// every window's but one built from the element packs on the phone, where it does not read, where it holds the whole
/// tile, or none of it.
[[nodiscard]] std::optional<tl::DataBox> data_box(std::string_view text, const std::array<std::int32_t, 4>& tb) {
    if (text.empty()) return std::nullopt;
    std::array<std::int32_t, 4> v{};
    const char* at = text.data();
    const char* const end = at + text.size();
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (i > 0) {
            if (at == end || *at != ',') return std::nullopt;
            ++at;
        }
        const auto [next, error] = std::from_chars(at, end, v.at(i));
        if (error != std::errc{}) return std::nullopt;
        at = next;
    }
    if (at != end) return std::nullopt;
    const tl::DataBox b{.south = std::max(v[0], tb[0]),
                        .west = std::max(v[1], tb[1]),
                        .north = std::min(v[2], tb[2]),
                        .east = std::min(v[3], tb[3])};
    if (b.south >= b.north || b.west >= b.east) return std::nullopt;
    if (b == tl::DataBox{.south = tb[0], .west = tb[1], .north = tb[2], .east = tb[3]}) return std::nullopt;
    return b;
}

/// coastwindows-census, a probe never to land: one line a window on stderr. region_water's counts (coast_census), the
/// scene's water and the land kinds at a water's edge (rings), and on a grid of 16 x 16 points over the window's own
/// tile, how many lie in the sea, in other water, in wetland, in tidal flats (wetland=tidalflat), in sand and on a
/// beach.
void census_line(const Scene& s, const tiles::Frame& frame, const tiles::TileKey& tile) {
    const CoastCensus c = coast_census;
    struct Ring {
        std::span<const V2> pts;
        double x0 = 0;
        double x1 = 0;
        double z0 = 0;
        double z1 = 0;
    };
    const auto boxed = [](std::span<const V2> pts) {
        Ring r{.pts = pts,
               .x0 = std::numeric_limits<double>::infinity(),
               .x1 = -std::numeric_limits<double>::infinity(),
               .z0 = std::numeric_limits<double>::infinity(),
               .z1 = -std::numeric_limits<double>::infinity()};
        for (const V2& p : pts) {
            r.x0 = std::min(r.x0, p.x);
            r.x1 = std::max(r.x1, p.x);
            r.z0 = std::min(r.z0, p.z);
            r.z1 = std::max(r.z1, p.z);
        }
        return r;
    };
    std::vector<Ring> sea;
    std::vector<Ring> water;
    std::vector<Ring> wetland;
    std::vector<Ring> tidal;
    std::vector<Ring> sand;
    std::vector<Ring> beach;
    for (std::size_t i = 0; i < s.water.size(); ++i) {
        if (s.water[i].size() < 3) continue;
        (i < s.sea.size() && s.sea[i] ? sea : water).push_back(boxed(s.water[i]));
    }
    for (const Land& l : s.land) {
        if (l.poly.size() < 3) continue;
        if (l.kind == "wetland") {
            wetland.push_back(boxed(l.poly));
            if (l.tags.is("wetland", "tidalflat")) tidal.push_back(boxed(l.poly));
        } else if (l.kind == "sand") {
            sand.push_back(boxed(l.poly));
        } else if (l.kind == "beach") {
            beach.push_back(boxed(l.poly));
        }
    }
    const auto in = [](const std::vector<Ring>& rings, const V2& p) {
        return std::ranges::any_of(rings, [&](const Ring& r) {
            return r.x0 <= p.x && p.x <= r.x1 && r.z0 <= p.z && p.z <= r.z1 && geometry::pip(p.x, p.z, r.pts);
        });
    };
    const std::array<double, 4> b = window_box(tile, 0.0);
    constexpr int n = 16;
    std::array<int, 6> g{};
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            const double lat = b[0] + ((b[2] - b[0]) * (i + 0.5) / n);
            const double lon = b[1] + ((b[3] - b[1]) * (j + 0.5) / n);
            const V2 p = xz(frame, lat, lon);
            g[0] += in(sea, p) ? 1 : 0;
            g[1] += in(water, p) ? 1 : 0;
            g[2] += in(wetland, p) ? 1 : 0;
            g[3] += in(tidal, p) ? 1 : 0;
            g[4] += in(sand, p) ? 1 : 0;
            g[5] += in(beach, p) ? 1 : 0;
        }
    }
    const std::string line = std::format(
        "coastcensus {}-{}-{} coast={} closed={} dropped={} sample={} most={} buildings={} bays={} sea_rings={} "
        "water_rings={} wetland={} tidalflat={} sand={} beach={} grid_sea={} grid_water={} grid_wetland={} "
        "grid_tidalflat={} grid_sand={} grid_beach={}\n",
        tile.z, tile.x, tile.y, c.coast, c.closed, c.dropped, c.sample, c.most, c.buildings, c.bays, sea.size(),
        water.size(), wetland.size(), tidal.size(), sand.size(), beach.size(), g[0], g[1], g[2], g[3], g[4], g[5]);
    (void)std::fwrite(line.data(), 1, line.size(), stderr);
}

} // namespace

std::expected<BuiltWindow, WindowError> build_window(const osm::Document& doc, const tiles::Sha256Digest& source,
                                                     const tiles::TileKey& tile, const WindowPlace& place) {
    using clock = std::chrono::steady_clock;
    const auto ms = [](clock::time_point a, clock::time_point b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    if (tile.z != window_level) {
        return std::unexpected(WindowError{std::format("a window is a tile of L{}, not of L{}", window_level, tile.z)});
    }
    std::shared_ptr<const Tradition> tradition;
    if (place.tradition) {
        tradition = tradition_named(*place.tradition);
        if (!tradition) return std::unexpected(WindowError{std::format("no tradition {}", *place.tradition)});
    }
    const std::array<double, 4> box = window_box(tile);
    const RegionConfig config{.name = place.region,
                              .frame = place.frame,
                              .bbox = box,
                              .tradition = tradition,
                              .keep_homes = place.new_looks,
                              .close_up = place.close_up,
                              .palette = region_palette(place.region),
                              .park = place.park,
                              .woods = place.woods,
                              .zoo_woods = place.zoo_woods};
    BuiltWindow out;
    const auto t0 = clock::now();
    // One scene at a time (ENGINE.md step 3's budget for a window's memory): the attributes of the scene at tolerance
    // 0, then each tolerance of the live map's bands compared with them as its scene comes, then the scene at tolerance
    // 0 again for the cut. The same tiles as cut_window over every scene at once.
    WindowCut steps(place.frame, tile);
    const auto loaded = [&](double tolerance) -> std::expected<Scene, WindowError> {
        auto scene = load_region(doc, config, tolerance);
        if (scene) return std::move(*scene);
        if (tolerance == 0.0) {
            return std::unexpected(WindowError{std::format("the data does not load: {} at element {}",
                                                           name_of(scene.error().fault), scene.error().element)});
        }
        return std::unexpected(WindowError{std::format("the data does not load at {} m", tolerance)});
    };
    {
        auto base = loaded(0.0);
        if (!base) return std::unexpected(base.error());
        census_line(*base, place.frame, tile);
        if (auto taken = steps.base(*base); !taken) {
            return std::unexpected(WindowError{"the scene does not cut: " + taken.error().what});
        }
    }
    for (const tl::HeadBand& b : region_bands()) {
        if (b.tolerance == 0) continue;
        const double tolerance = tl::keep::tolerances.at(b.tolerance);
        auto other = loaded(tolerance);
        if (!other) return std::unexpected(other.error());
        if (auto compared = steps.compare(*other, tolerance); !compared) {
            return std::unexpected(WindowError{"the scene does not cut: " + compared.error().what});
        }
    }
    auto base = loaded(0.0);
    if (!base) return std::unexpected(base.error());
    out.counts = base->counts;
    out.footprints = static_cast<std::uint32_t>(base->buildings.size() + base->parts.size());
    const auto t1 = clock::now();
    const auto cut = steps.cut(*base);
    if (!cut) return std::unexpected(WindowError{"the scene does not cut: " + cut.error().what});
    const auto t2 = clock::now();
    std::vector<tl::PackTile> tiles;
    for (const tl::TileFill& t : *cut) {
        auto raw = tl::encode_tile(t);
        if (!raw) return std::unexpected(WindowError{"the tile does not encode: " + tl::describe(raw.error())});
        const auto reach = tl::reach_of(t);
        if (!reach) return std::unexpected(WindowError{"the tile has no reach: " + tl::describe(reach.error())});
        std::uint32_t count = 0;
        for (const tl::LayerFill& l : t.layers()) count += l.count();
        out.features += count;
        tiles.push_back(
            {.key = tl::TileKey(t.level(), t.x(), t.y()), .raw = std::move(*raw), .count = count, .reach = *reach});
    }
    const std::string style_version = load::style_version();
    const std::string data = tl::hex(source);
    const std::array<std::int32_t, 4> tb = tl::tile_box(tile);
    const auto head = tl::encode_head({.profile = tl::Profile::region,
                                       .levels = window_levels,
                                       .frame = place.frame,
                                       .region = place.name,
                                       .engine_version = stage_p_version,
                                       .style_version = style_version,
                                       .source = data,
                                       .views = {},
                                       .bands = region_bands(),
                                       .data = data_box(doc.box(), tb)});
    if (!head) return std::unexpected(WindowError{"the head does not encode: " + tl::describe(head.error())});
    // R, as the port's RegionConfig.forBox writes a built region's (without views: a window has none)
    std::string r =
        std::format(R"({{"bbox": [{}, {}, {}, {}], "origin": [{}, {}], "title": {}, "tz": {})", exact(degrees(tb[0])),
                    exact(degrees(tb[1])), exact(degrees(tb[2])), exact(degrees(tb[3])), exact(place.frame.lat0),
                    exact(place.frame.lon0), quoted(place.name), quoted(place.zone));
    if (place.tradition) r += ", \"tradition\": " + quoted(*place.tradition);
    if (place.country) r += ", \"country\": " + quoted(*place.country);
    r += "}";
    const auto r_value = tl::read_json(std::as_bytes(std::span(r.data(), r.size())));
    if (!r_value) return std::unexpected(WindowError{"the region's R does not read"});
    const SceneScalars scalars{
        .region = place.name, .view = place.name, .tradition = place.tradition, .r = r_value->root()};
    const auto style = style_section({.palette = region_palette(place.region),
                                      .state = region_state(place.region, place.tz_h),
                                      .scene = &scalars,
                                      .tradition = tradition.get()});
    if (!style) return std::unexpected(WindowError{"the engine's style file does not read"});
    // the manifest the app reads a render pack by (PackList's readHead: its box, origin, profile, time zone, views),
    // with its tiles' count (a window without features holds none: the app does not list it) and the versions it was
    // built with, under the packer's names for them
    const std::string manifest = std::format(
        R"({{"layout":"render-tiles","payload":{},"profile":"region","bbox":{{"west":{},"south":{},"east":{},"north":{}}},)"
        R"("origin":{{"lat":{},"lon":{}}},"tz":{},"config":{{"views":{{}}}},"chunks":{},"engine_version":{},)"
        R"("style_version":{},"builder":"core window","window":{},"source":"{}"}})",
        tl::payload_version, exact(degrees(tb[1])), exact(degrees(tb[0])), exact(degrees(tb[3])), exact(degrees(tb[2])),
        exact(place.frame.lat0), exact(place.frame.lon0), quoted(place.zone), tiles.size(), quoted(stage_p_version),
        quoted(style_version), quoted(place.name), data);
    auto pack = tl::write_pack(tiles, {.levels = window_levels, .manifest = manifest, .head = *head, .style = *style});
    if (!pack) return std::unexpected(WindowError{"the pack does not write: " + tl::describe(pack.error())});
    out.pack = std::move(*pack);
    const auto t3 = clock::now();
    out.load_ms = ms(t0, t1);
    out.cut_ms = ms(t1, t2);
    out.write_ms = ms(t2, t3);
    return out;
}

std::expected<BuiltWindow, WindowError> build_window(std::span<const std::byte> json, const tiles::TileKey& tile,
                                                     const WindowPlace& place) {
    const auto doc = osm::read_overpass(json);
    if (!doc) {
        return std::unexpected(WindowError{
            std::format("the data does not read: {} at byte {}", osm::name_of(doc.error().fault), doc.error().at)});
    }
    return build_window(*doc, tl::Sha256::of(json), tile, place);
}

std::uint64_t most_windows(const tiles::Tile& tile, const tiles::Frame& frame) {
    namespace bd = tl::building;
    constexpr std::uint8_t variant_levels = tl::slot_of(tl::variant::columns, "levels");
    constexpr std::uint8_t variant_hidden = tl::slot_of(tl::variant::columns, "hidden");
    constexpr double closest_bay = 2.1; // geometry/Walls.cpp's window_cols: 2.9 m for Paris's, 3.4 for modern ones
    const auto storeys = [](std::optional<std::int64_t> levels) -> std::uint64_t {
        return levels && *levels >= 1 && *levels <= bd::most_levels ? static_cast<std::uint64_t>(*levels) : 0;
    };
    // what a record's variants (each at a level of the ladder) give it: the most storeys, and whether one draws it
    struct Varied {
        std::uint64_t storeys = 0;
        bool shown = false;
    };
    std::unordered_map<std::uint64_t, Varied> varied;
    if (const tl::Layer* var = tile.layer(tl::LayerId::variant)) {
        for (std::uint32_t i = 0; i < var->count; ++i) {
            const auto layer = static_cast<std::uint64_t>(var->integer(tl::variant::layer, i));
            const auto index = static_cast<std::uint64_t>(var->integer(tl::variant::index, i));
            Varied& v = varied[(layer << 56U) | index];
            v.storeys = std::max(v.storeys, storeys(var->nullable_integer(variant_levels, i)));
            v.shown = v.shown || !var->boolean(variant_hidden, i).value_or(false);
        }
    }
    std::uint64_t most = 0;
    for (const tl::LayerId id : {tl::LayerId::building, tl::LayerId::part}) {
        const tl::Layer* l = tile.layer(id);
        if (l == nullptr) continue;
        for (std::uint32_t i = 0; i < l->count; ++i) {
            const auto index = static_cast<std::uint64_t>(l->integer(bd::index, i));
            const auto it = varied.find((static_cast<std::uint64_t>(id) << 56U) | index);
            const bool hidden = l->boolean(bd::hidden, i).value_or(false);
            if (hidden && (it == varied.end() || !it->second.shown)) continue;
            const std::uint64_t floors =
                std::max(storeys(l->nullable_integer(bd::levels, i)), it == varied.end() ? 0 : it->second.storeys);
            if (floors == 0) continue;
            const tl::RingView ring = l->ring(bd::ring, i);
            double length = 0.0;
            for (std::size_t k = 0; k < ring.size(); ++k) {
                const std::size_t next = (k + 1) % ring.size();
                length += pymath::hypot(frame.x(ring.lon[next]) - frame.x(ring.lon[k]),
                                        frame.z(ring.lat[next]) - frame.z(ring.lat[k]));
            }
            most += floors * static_cast<std::uint64_t>(length / closest_bay);
        }
    }
    return most;
}

std::expected<PackBuildings, WindowError> buildings_of(std::span<const std::byte> pack) {
    auto opened = tl::Pack::open(std::make_unique<tl::MemorySource>(pack));
    if (!opened) return std::unexpected(WindowError{"the pack does not open: " + tl::describe(opened.error())});
    const tl::RenderHead* head = opened->head();
    if (head == nullptr) return std::unexpected(WindowError{"the pack has no head"});
    PackBuildings out;
    tl::Zstd zstd;
    tl::TileDecoder decoder;
    std::vector<std::byte> raw;
    std::vector<std::byte> scratch;
    for (const tl::ChunkRef& c : opened->chunks().chunks()) {
        if (c.tile.z != window_level) continue;
        atlas::Arena arena(std::size_t{1} << 20U, atlas::Growth::grows, "a window's buildings");
        const auto tile = opened->decode(c, zstd, decoder, arena, raw, scratch);
        if (!tile) return std::unexpected(WindowError{"the tile does not decode: " + tl::describe(tile.error())});
        for (const tl::LayerId id : {tl::LayerId::building, tl::LayerId::part}) {
            if (const tl::Layer* l = tile->layer(id)) out.records += l->count;
        }
        out.most_windows += most_windows(*tile, head->frame);
    }
    return out;
}

} // namespace atlas::load
