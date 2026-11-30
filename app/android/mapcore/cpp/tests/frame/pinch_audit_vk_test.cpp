// The app's pinch as the phone draws it (a tool, run only with ATLAS_PINCH_OUT set): the map of a place at the phone's
// own frame (ATLAS_PINCH_SIZE, S1's 1080 x 2400 at 2.625 by default), the camera pinched from ATLAS_PINCH_FROM in to
// ATLAS_PINCH_TO metres over ATLAS_PINCH_FRAMES frames without rest, then at rest, each frame's pack named as the app
// names it (PackList.choose with MapController's hold: the pack drawn kept while the camera moves, HOLD_FIT at rest);
// each frame's CPU (the session's draw, stage F, the recording), counts, GPU work and tiles logged. Then, at each of
// ATLAS_PINCH_REST's distances, the frame complete at rest and each pass's draws, dispatches, triangles and instances.
//
// The map: the windows of an N x N block of L14 places around the target (ATLAS_PINCH_BLOCK, 5), built anywhere's way
// from a region's raw.json (ATLAS_REGIONS_DIR, ATLAS_PINCH_REGION: grachten) into <out>/windows (kept there and used
// again), and, with ATLAS_TILES_DIR, the bundled Westerkerk and canal ring before them, as the APK lists them (a window
// only where no bundled pack listed holds its place whole, as the phone builds them).
// ATLAS_PINCH_TILES names folders of packs taken from a country's tiles instead (`<z>-<x>-<y>.atlas`: places' windows
// and frame cells' levels' tiles, ENGINE.md one pack per country, step 7), listed as windows within ATLAS_PINCH_RADIUS
// km of the target (40), with ATLAS_PINCH_BLOCK=0 and ATLAS_PINCH_PACKS=none for them alone.
// ATLAS_PINCH_PLACE: "lat,lon,bearing,pitch" (52.3735,4.8755,22,48: west of the Westerkerk); ATLAS_PINCH_HEAPS: the
// heaps' budget in MB instead of the device's; ATLAS_PINCH_FAR: the cover's farthest reach in km instead of the
// world's (12: as before a frame cell's levels); ATLAS_PINCH_FADE: how long a tile fades in, seconds, instead of the
// cover's 0.18 (a frame here takes seconds, the phone's 16.7 ms, so the cover's fade ends within one of these frames
// and a longer one spans as many as the phone's does); ATLAS_PINCH_WORLD: a folder of the world's packs (world.idx, its
// parts and world-globe.atlas, world_vk_test's ATLAS_WORLD_DIR) listed after the rest, drawn beyond 18 km;
// ATLAS_PINCH_BUDGET: the triangle governor's budget in millions of triangles a frame instead of the device's (a budget
// no view meets, 1000, measures each frame's plan with the bias 0); ATLAS_PINCH_OUTWARD: the pinch back out to the
// start after;
// ATLAS_PINCH_CYCLES: that many pinches there and back, each summed up, at rest at the start between them (the frame
// complete, no tile waiting for room).
//
// To compare the packs' cuts (each alone at the same cameras): ATLAS_PINCH_PACKS names the bundled packs listed
// ("amsterdam,grachten" by default, "none" for none), ATLAS_PINCH_BLOCK=0 lists no windows, ATLAS_PINCH_KIT builds the
// windows in a tradition's kit (nl_amsterdam: the Dutch windows' look until 27 October) instead of the New looks, and
// ATLAS_PINCH_WINDOWS names the folder they are kept in (<out>/windows, or <out>/windows-<kit>). ATLAS_PINCH_COST: at
// each rest, what the frame drew kind by kind (the ranks' rows: buildings and parts, trees, things, region items,
// doors), and what each pass costs the GPU, measured as the phone's switches do, by leaving it out (FrameOptions::
// passes): the median of three frames' GPU time and fragments with every pass, then with each pass that drew alone
// (beside the composite: what it shades with nothing hiding it) and without it (what the frame saves, the fragments it
// hid from the others counted against it), and without the facades' detail (style::camera_part::facade_detail).
// ATLAS_PINCH_OFF: the parts every frame leaves out, as the app's switches do ("cloud_shadows,water": alpha 19's
// defaults, "water" the water's light; also trees, shadows, facades, and each part by its own name, the water's surface
// as water_surface). ATLAS_PINCH_MOMENT: "night" (the live map's night with the hour's weather: its lit streets and
// their glow, the lamps' pools, the lit windows) or "wet-night" (the same in rain: the rain's streaks, the streets' wet
// cores, the drizzle's rings on the water) instead of the sunny moment. ATLAS_PINCH_HASH: each frame's decisions of the
// water's reflections and the ground's words hashed, to hold two builds to the same ones. ATLAS_PINCH_STILL: at each
// rest, that many frames more, each one logged (stage F's spread at the view). ATLAS_PINCH_SHAPES: the most chunks of
// the walls' and of the near cells' kept lists a frame draws from shape records (passes/Kept.cpp; 0: every kept
// primitive decided at each point, as before the records), instead of as many as its frame slot's last frame kept; at
// each rest the kept triangles are logged, those drawn from records, and the records' bytes. ATLAS_PINCH_SHAPES=cycle:
// at each rest the ATLAS_PINCH_STILL frames go two at a time (a frame slot each) without the walls and roofs, then
// decided at each point, then from records, over and over, each line naming its frame and the earlier one its GPU times
// are (FrameRecord::gpu_frame), so that the three are measured side by side whatever else runs (cycle-alone: the
// buildings pass alone, beside the composite). At each rest the frame cells' levels' tiles drawn are logged, the heaps'
// bytes the resident tiles hold by level and pass, and the buildings' shade by level (of their samples in the cells
// drawn that face the sun, those in another's shadow). After the pinch (in, held, and out with ATLAS_PINCH_OUTWARD),
// each part's stage F (median and 95th percentile), its frames that drew no tile, those that left a window's place
// within 12 km without a tile (what alpha 23 drew) and the most such places a frame, of its moving frames' drawn tiles
// those whose ground moved under a pixel since the frame before (the levels' apart from the windows', with their
// fills), and the tiles built more than once over it or that found no room in the heaps. ATLAS_PINCH_FINGER: that many
// frames at the pinch's end under a finger (not at rest) before the frames held at rest, its last frame not at rest
// either. Each frame's line names its ripple: made, kept (the last frame's result stands) or off; ATLAS_PINCH_RIPPLE=
// every makes it every frame, as before its key took what it reads alone (Ground::make_ripple_always), to measure
// what the kept results save. ATLAS_PINCH_FILLS_OFF: the kinds of fill every frame leaves out, by
// geometry::FillKind's names (road, rail, big ...: a kind's share of a picture). ATLAS_PINCH_LEAST=0: the app's map's
// streets and big roads as they lie, without their edges by their coverage (Ground::draw_least_width), the far
// flicker's base; ATLAS_PINCH_LEAST_PX: the least width they are drawn at, device px (Ground::least_width_px; 2);
// ATLAS_PINCH_THIN=0: its water narrower than 1.5 device px as it lies (Ground::draw_thin_water).
// ATLAS_PINCH_MARKS=0: a tile fading in drawn whole over the settled tiles' streets, without their marks
// (Ground::draw_marks), the stacked streets' base. Each frame's line names its ground tiles by level, those kept under
// that fade in themselves (a chain), and the settled tiles whose ground a settled ancestor's lies over (by the cells
// the ground draws: all of a tile drawing itself), and of those the ones whose ancestor the cover draws for other
// places. ATLAS_PINCH_THIN_WALLS=0: the levels' tiles' walls narrower than 2.5 device px on the samples as every other
// wall (Buildings::draw_thin_walls), the far flicker's base. ATLAS_PINCH_PAN: at each of its distances, a slow pan from
// the frame at rest (ATLAS_PINCH_PAN_STEP px a frame at the target, 0.5, over ATLAS_PINCH_PAN_FRAMES frames, 12), each
// frame written (pan_<d>_<k>.ppm) unless ATLAS_PINCH_PAN_KEEP=0, its stage F, holes, tiles built and each pass's stage
// T summed up; ATLAS_PINCH_PAN_REST=1 decides each of its frames as at rest (the ground's area test, the pack's hold).
// ATLAS_PINCH_GRAIN=0: the Look settings' grain off (the paper's grain and the materials', MapFrame::set_screen).
// ATLAS_PINCH_ARRIVE=<n>: ATLAS_PINCH_TILES' packs handed over n a frame before the pinch, nearest the target first,
// as the app hands its windows and levels' tiles over as they come (each set_packs the whole list so far), each frame
// at the pinch's start at rest with the world's threads then let finish; each frame's set_packs milliseconds and the
// active pack's tallest solid scanned whole at each of its zooms (sun::scene_maxh, as SunGlobals::maxh scanned a pack
// it had not seen) logged with the tiles' line (the sun's scenes), and the `vk packs` lines say each composition's
// stage T.
// ATLAS_PINCH_LOOK=a22: the phone's default colours, the Map look's Alpha 22 (the red tiles as tiles_red, each guessed
// flat roof one of three mid greys) with the Tone off, where the core's own default is today's palette with TONE; the
// phone's default parts are ATLAS_PINCH_OFF's to name.
// ATLAS_PINCH_RANKS=every: the frames' ranks over the rows of the resident tiles not drawn too, as before the ranks
// knew the tiles drawn (FrameBuilder::rank_undrawn); =cycle: the ATLAS_PINCH_STILL and ATLAS_PINCH_FINGER frames two
// with them, two without, over and over (the second of each two has the order of its kind from the first), so that the
// two are measured side by side whatever else runs. Each frame's line ends with its ranks: the rows ranked of the
// table's, those of tiles not drawn (left out, or ranked with them), the insertion pass's moves, and the item table's
// room where it changed. ATLAS_PINCH_RESERVE=0: the item table without its room made at rest (World::reserve_items),
// as before it.
// The probe numbers-probe's switches (palette's jobs 0b and 0c; never for landing): ATLAS_PINCH_MASK=every makes the
// soft shadows' mask every frame (Ground::make_mask_always), =cycle the ATLAS_PINCH_STILL frames two with it made and
// two kept, and each rest's still frames are summed up by their mask (their fragments, GPU time, stage F and
// dispatches); ATLAS_PINCH_SUN=whole builds every sun scene whole (SunGlobals::keep_parts(false)), and each pan says
// the sun's work over it and the process's CPU time; ATLAS_PINCH_UPLOADS=1 logs each frame's dispatches by pass and the
// sun's texels written; ATLAS_PINCH_SETTLE_LOG=1 logs the frames of each rest's settling (a tile's fade at a still
// camera). Each rest waits for the sun as well (settle): its workers idle, nothing published since the frame before and
// no tile's bits cross-fading (SunGlobals::fading), as buildings_vk_test's draw does, since those fades run on the
// sun's own clock and a rest captured while one runs differs run to run.
#include "base/arena.hpp"
#include "base/pymath/PyMath.hpp"
#include "frame/MapFrame.hpp"
#include "frame/Ranks.hpp"
#include "gpu/Guard.hpp"
#include "gpu/Offscreen.hpp"
#include "load/Window.hpp"
#include "osm/Overpass.hpp"
#include "passes/Ground.hpp"
#include "passes/Walls.hpp"
#include "scene/Cells.hpp"
#include "scene/Cover.hpp"
#include "scene/ItemTable.hpp"
#include "scene/Packs.hpp"
#include "scene/Residency.hpp"
#include "scene/SunGlobals.hpp"
#include "scene/World.hpp"
#include "standin/Session.hpp"
#include "sun/Buckets.hpp"
#include "sun/Samples.hpp"
#include "tests/base/require.hpp"
#include "tests/gpu/gpu_fixture.hpp"
#include "tests/gpu/session_fixture.hpp"
#include "tests/ground/ground_support.hpp"
#include "tests/load/query.hpp"
#include "tiles/Grid.hpp"
#include "tiles/WorldIndex.hpp"
#include "tiles/layers/Buildings.hpp"
#include "twin/building/BuildingShader.hpp"
#include "twin/building/BuildingTile.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <system_error>
#include <thread>
#include <tuple>
#include <unistd.h>
#include <vector>

#if !defined(__ANDROID__)

using namespace atlas;

namespace {

namespace fs = std::filesystem;

[[nodiscard]] std::string environment(const char* name) {
    const char* v = std::getenv(name); // NOLINT(concurrency-mt-unsafe): read before the test's threads
    return v == nullptr ? std::string() : std::string(v);
}

[[nodiscard]] std::vector<double> numbers(const std::string& text) {
    std::vector<double> out;
    std::stringstream s(text);
    std::string item;
    while (std::getline(s, item, ',')) {
        if (!item.empty()) out.push_back(std::stod(item));
    }
    return out;
}

/// An offscreen window that keeps its images, to read the frames back.
class KeptWindow final : public standin::SessionWindow {
public:
    [[nodiscard]] gpu::Result<vk::raii::SurfaceKHR> surface(const gpu::Instance& /*instance*/) override {
        return vk::raii::SurfaceKHR{nullptr};
    }
    [[nodiscard]] gpu::Result<std::unique_ptr<gpu::Output>> output(const gpu::Device& device,
                                                                   vk::SurfaceKHR /*surface*/, vk::Extent2D wanted,
                                                                   const gpu::Output* /*old*/, gpu::Depth depth,
                                                                   gpu::Compression /*compression*/) override {
        auto images = gpu::Offscreen::create(device, wanted, 3, depth);
        if (!images) return std::unexpected(images.error());
        kept = images->get();
        return std::unique_ptr<gpu::Output>(std::move(*images));
    }
    gpu::Offscreen* kept = nullptr;
};

/// amsterdam.py's sunny moment of 1 October 2026, 16:00, as Kotlin writes it with the hour's weather
/// (tests/frame/map_frame_vk_test.cpp's): the live map's moment wherever the forecast came, whose weather turns on the
/// facades' flat detail within 760 m, the material faces, the deep windows and the church windows.
[[nodiscard]] style::ThemeBlock sunny() {
    namespace flag = style::theme_flag;
    style::ThemeBlock b{};
    b.version = style::theme_block_version;
    b.flags = environment("ATLAS_PINCH_DRY").empty()
                  ? flag::weather | flag::shadow_blur | flag::cloud_shadows | flag::water_gradient | flag::wet_set
                  : 0U;
    b.year = 2026;
    b.month = 10;
    b.day = 1;
    b.hour = 16;
    b.minute = 0;
    b.moment = style::MomentName::sunny;
    b.weather_code = 2;
    b.sky_top = {.r = 0x7F, .g = 0xA6, .b = 0xDA, .a = 255};
    b.sky_horizon = {.r = 0xDC, .g = 0xE7, .b = 0xF2, .a = 255};
    b.haze = {.r = 0xDF, .g = 0xE6, .b = 0xEE, .a = 255};
    b.sun = {.r = 0xFF, .g = 0xEB, .b = 0xCB, .a = 255};
    b.ambient = {.r = 0x93, .g = 0xA6, .b = 0xCC, .a = 255};
    b.ground = {.r = 0xD6, .g = 0xCF, .b = 0xC2, .a = 255};
    b.road = {.r = 0xC9, .g = 0xC1, .b = 0xB4, .a = 255};
    b.water = {.r = 0x4F, .g = 0x75, .b = 0x90, .a = 255};
    b.water_top = {.r = 0xA6, .g = 0xBF, .b = 0xD4, .a = 255};
    b.water_bottom = {.r = 0x2D, .g = 0x50, .b = 0x6C, .a = 255};
    b.shadow = {.r = 0x27, .g = 0x30, .b = 0x5A, .a = 255};
    b.haze_max = 0.22 * 0.85;
    b.sun_k = 1.0;
    b.amb_k = 0.6;
    b.sky_k = 1.0;
    b.shadow_opacity = 0.32;
    b.shadow_blur = 0.6;
    b.cloud_shadows = 0.42;
    const double len = std::sqrt((0.5307 * 0.5307) + (0.2779 * 0.2779) + (0.8006 * 0.8006));
    b.sun_vector = {0.5307 / len, 0.2779 / len, 0.8006 / len};
    b.sun_azimuth = 213.5;
    b.sun_elevation = 16.1;
    b.cloud = 0.42;
    b.cloud_low = 0.1;
    b.wind = 14.0;
    b.gust = 27.0;
    b.wind_direction = 225.0;
    b.temperature = 14.2;
    b.pressure = 1012.5;
    b.visibility = 24000.0;
    b.humidity = 72.0;
    return b;
}

/// The phone's frame: its pixels and density.
struct Screen {
    vk::Extent2D size{.width = 1080, .height = 2400};
    double density = 2.625;
};

[[nodiscard]] Screen screen_of(const std::string& text) {
    Screen s;
    if (text.empty()) return s;
    const auto x = text.find('x');
    const auto at = text.find('@');
    s.size.width = static_cast<std::uint32_t>(std::stoul(text.substr(0, x)));
    s.size.height = static_cast<std::uint32_t>(std::stoul(text.substr(x + 1, at - x - 1)));
    s.density = std::stod(text.substr(at + 1));
    return s;
}

/// The camera MapController publishes over (`lat`, `lon`): the map's bearing and pitch (degrees from straight down),
/// `distance` metres, the frame in whole dp as MapController.liveView rounds it.
[[nodiscard]] style::CameraState camera(const Screen& s, double lat, double lon, double bearing, double pitch,
                                        double distance, bool rest) {
    style::CameraState c{};
    c.version = style::camera_state_version;
    c.latitude = lat;
    c.longitude = lon;
    c.bearing = bearing;
    c.pitch = pitch;
    c.distance = distance;
    const double w_dp = std::max(1.0, std::round(s.size.width / s.density));
    const double h_dp = std::max(1.0, std::round(s.size.height / s.density));
    c.principal_x = w_dp / 2.0;
    c.principal_y = h_dp * 0.5;
    c.density = s.density;
    c.width_px = s.size.width;
    c.height_px = s.size.height;
    c.width_dp = static_cast<std::uint32_t>(w_dp);
    c.height_dp = static_cast<std::uint32_t>(h_dp);
    c.flags = rest ? style::camera_flag::rest : 0U;
    c.pack_id = 0;
    return c;
}

/// One pack as the app's PackList lists it: its box (south, west, north, east) and its views' distances.
struct Listed {
    frame::MapPack pack;
    std::string id;
    std::array<double, 4> box{};
    std::vector<double> distances;
};

/// PackList.choose: of the packs whose box holds the target, the one whose views fit the distance best (the smaller
/// box on a tie); the pack drawn now (`held`) stays while no other fits better by more than `hold_fit`.
[[nodiscard]] const Listed* choose(const std::vector<Listed>& listed, double lat, double lon, double distance,
                                   const Listed* held, double hold_fit) {
    const Listed* best = nullptr;
    double best_fit = 1e300;
    const Listed* kept = nullptr;
    double kept_fit = 1e300;
    const auto area = [](const Listed& a) { return (a.box[2] - a.box[0]) * (a.box[3] - a.box[1]); };
    for (const Listed& l : listed) {
        if (lat < l.box[0] || lat > l.box[2] || lon < l.box[1] || lon > l.box[3]) continue;
        double fit = 1e300;
        for (const double v : l.distances)
            fit = std::min(fit, std::fabs(pymath::strict::log(std::max(distance, 1.0) / v)));
        if (held == &l) {
            kept = &l;
            kept_fit = fit;
        }
        const bool tie = std::fabs(fit - best_fit) <= 1e-9;
        if (best == nullptr || (!tie && fit < best_fit) || (tie && area(l) < area(*best))) {
            best = &l;
            best_fit = std::min(fit, best_fit);
        }
    }
    return kept != nullptr && kept_fit <= best_fit + hold_fit ? kept : best;
}

/// Each pass's counts of the last frame: `pass <name> draws <n> dispatches <n> triangles <n> instances <n>` and its
/// kinds' triangles.
[[nodiscard]] std::string pass_counts(const frame::FrameBuilder& builder) {
    std::string out;
    for (const frame::PassCounters& p : builder.counters()) {
        const frame::Count& c = p.total();
        out += std::format("  pass {:<12} draws {:>4} dispatches {:>3} triangles {:>8} instances {:>7}", p.pass(),
                           c.draws, c.dispatches, c.triangles, c.instances);
        for (const frame::KindCount& k : p.kinds()) {
            out += std::format(" | {} {}d {}t {}i", k.kind, k.count.draws + k.count.dispatches, k.count.triangles,
                               k.count.instances);
        }
        out += '\n';
    }
    return out;
}

/// The windows' decide stages the last frame ran (their dispatches' kinds: passes/Windows.cpp), its facades' records
/// and its window records (a shop's glazing among them), as the draws count them.
[[nodiscard]] std::string decided(const frame::FrameBuilder& builder) {
    std::string stages;
    std::uint64_t facades = 0;
    std::uint64_t records = 0;
    for (const frame::PassCounters& p : builder.counters()) {
        for (const frame::KindCount& k : p.kinds()) {
            if (k.count.dispatches > 0 && (k.kind == "windows" || k.kind.starts_with("window "))) {
                stages += stages.empty() ? std::string(k.kind) : std::format(", {}", k.kind);
            }
            if (k.kind == "facades") facades += k.count.instances;
            if (k.kind == "window frames") records += k.count.triangles / (shaders::BUILDING_WINDOW_FRAME_VERTICES / 3);
        }
    }
    return std::format("decided [{}], {} facades, {} window records", stages.empty() ? "none" : stages, facades,
                       records);
}

/// The rows the last frame drew, kind by kind (the ranks' order: buildings and parts, trees, things, region items,
/// doors): `drew building 812, tree 140, thing 2311`.
[[nodiscard]] std::string drawn_kinds(const frame::FrameBuilder& builder, const scene::ItemTable& items) {
    std::map<std::string, std::uint32_t> by;
    const std::span<const std::uint16_t> kind = items.kind();
    for (const std::uint32_t row : builder.ranks().order()) {
        if (row < kind.size()) ++by[std::string(builder.selectors().name(kind[row]))];
    }
    std::string out = "drew";
    for (const auto& [name, n] : by) out += std::format("{} {} {}", out.size() > 4 ? "," : "", name, n);
    return by.empty() ? "drew nothing" : out;
}

/// The last frame's stage F part by part, the parts of 0.1 ms or more: `stage F: scene 1.2, ranks 3.4, doors 2.1`.
[[nodiscard]] std::string stage_f_parts(const frame::FrameBuilder& builder) {
    const frame::FrameBuilder::StageFParts& p = builder.stage_f_parts();
    std::string out =
        std::format("stage F: scene {:.1f}, globals {:.1f}, ranks {:.1f}", p.scene_ms, p.globals_ms, p.ranks_ms);
    for (std::size_t i = 0; i < p.pass_ms.size() && i < builder.passes().size(); ++i) {
        if (p.pass_ms[i] >= 0.1) out += std::format(", {} {:.1f}", builder.passes()[i]->name(), p.pass_ms[i]);
    }
    return out;
}

/// The last frame's ranks and the item table's room: `ranks 5120 rows of 20480 (18112 live), 3072 of tiles not drawn
/// left out, 12 moves; items' room 32768`, the room's growths since `growths` (the frame before's) after it, and the
/// world's reserve at rest where this frame made one.
[[nodiscard]] std::string ranks_line(const frame::FrameBuilder& builder, const scene::World* world, bool every,
                                     std::uint64_t growths) {
    const frame::Ranks& r = builder.ranks();
    std::string out = std::format("; ranks {} rows", r.order().size());
    const scene::ItemTable* items = world != nullptr ? world->items() : nullptr;
    if (items == nullptr) return out;
    out += std::format(" of {} ({} live), {} of tiles not drawn {}, {} moves{}; items' room {}", items->rows(),
                       items->live(), r.undrawn(), every ? "ranked with them" : "left out", r.moves(),
                       r.sorted_fully() ? ", sorted fully" : "", items->capacity());
    if (items->growths() != growths) out += std::format(", grown {} time(s)", items->growths() - growths);
    if (world->items_reserve_ms() > 0.0) out += std::format(", made at rest in {:.2f} ms", world->items_reserve_ms());
    return out;
}

/// The process's CPU time so far, its user and system time together, in seconds (getrusage).
[[nodiscard]] double process_cpu_seconds() {
    rusage u{};
    getrusage(RUSAGE_SELF, &u);
    return static_cast<double>(u.ru_utime.tv_sec + u.ru_stime.tv_sec) +
           (static_cast<double>(u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1.0e6);
}

/// The middle of `v` (its upper middle for an even count).
[[nodiscard]] double median(std::vector<double> v) {
    if (v.empty()) return 0.0;
    std::ranges::sort(v);
    return v[v.size() / 2];
}

/// The frame's ground pass, or null.
[[nodiscard]] const passes::Ground* ground_of(const frame::FrameBuilder& builder) {
    const passes::Ground* ground = nullptr;
    for (const std::unique_ptr<frame::Pass>& p : builder.passes()) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): the pass named "ground" is passes::Ground
        if (p->name() == "ground") ground = static_cast<const passes::Ground*>(p.get());
    }
    return ground;
}

/// What the last frame's ground select cost in CPU time, its team's helpers' with the render thread's
/// (Ground::select_ms): `; the ground's select 4.2 ms of CPU`.
[[nodiscard]] std::string ground_cpu(const frame::FrameBuilder& builder) {
    const passes::Ground* ground = ground_of(builder);
    return ground != nullptr ? std::format("; the ground's select {:.1f} ms of CPU", ground->select_ms()) : "";
}

/// A tile's ground as the last frame decided it (passes::DrawnTile): its level, the cells it drew for, its fills and
/// its own camera, so that each moving frame's tiles are held against the frame before's (the pinch's motion).
struct GroundView {
    const geometry::GroundTile* ground = nullptr;
    std::uint64_t cells = 0;
    std::uint8_t z = 0;
    view::Camera cam;
};

/// The last frame's drawn tiles' grounds (none kept under one fading in: they decide nothing of their own).
[[nodiscard]] std::vector<GroundView> ground_views(const frame::FrameBuilder& builder) {
    std::vector<GroundView> out;
    const passes::Ground* ground = ground_of(builder);
    if (ground == nullptr) return out;
    for (const passes::DrawnTile& t : ground->decided().tiles) {
        if (t.under || t.cam == nullptr) continue;
        out.push_back({.ground = t.ground, .cells = t.cells, .z = t.tile->key.z, .cam = *t.cam});
    }
    return out;
}

/// How far a tile's ground moved on the screen from `before` to `now` (device px, the frame's CSS px times
/// `density`): the most any corner of its drawn cells' boxes moved (what its decisions test), infinity where one lies
/// nearer than the near plane in either frame.
[[nodiscard]] double moved_px(const GroundView& before, const GroundView& now, double density) {
    double most = 0;
    for (std::size_t c = 0; c < geometry::max_cells; ++c) {
        const geometry::CellBox& b = now.ground->cells.at(c);
        if (((now.cells >> c) & 1U) == 0 || b.empty()) continue;
        for (const double x : {b.x0, b.x1}) {
            for (const double y : {b.y0, b.y1}) {
                for (const double z : {b.z0, b.z1}) {
                    const view::Vec3 k0 = before.cam.cam({x, y, z});
                    const view::Vec3 k1 = now.cam.cam({x, y, z});
                    if (k0.z < before.cam.near() || k1.z < now.cam.near()) {
                        return std::numeric_limits<double>::infinity();
                    }
                    const view::Vec2 s0 = before.cam.pc(k0);
                    const view::Vec2 s1 = now.cam.pc(k1);
                    most = std::max(most, pymath::hypot(s1.x - s0.x, s1.y - s0.y));
                }
            }
        }
    }
    return most * density;
}

/// What the last frame's ground decided of the water's reflections (ATLAS_PINCH_HASH), FNV-1a over each element's
/// fields, its faces' corners, its circles and streaks, and the ground's words for the GPU (Ground::words_hash), so two
/// builds' pinches can be held to the same decisions: `reflections <hash> <elements>, words <hash>`.
[[nodiscard]] std::string reflections_hash(const frame::FrameBuilder& builder) {
    const passes::Ground* ground = ground_of(builder);
    if (ground == nullptr) return "reflections none";
    const passes::GroundFrame& f = ground->decided();
    std::uint64_t h = 0xCBF2'9CE4'8422'2325ULL;
    const auto put = [&h](std::uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            h ^= (v >> (8 * i)) & 0xFFU;
            h *= 0x100'0000'01B3ULL;
        }
    };
    const auto put_d = [&put](double v) { put(std::bit_cast<std::uint64_t>(v)); };
    for (const passes::Reflection& e : f.reflections) {
        put(static_cast<std::uint64_t>(e.kind));
        put(e.tile);
        put(e.count);
        put(e.colour);
        put(e.lit);
        put(e.unlit);
        put(e.sample);
        put(e.sampled ? 1U : 0U);
        for (const std::int32_t v : e.region) put(static_cast<std::uint32_t>(v));
        put(e.anchor);
        for (std::uint32_t k = 0; k < e.count; ++k) {
            if (e.kind == passes::Reflection::Kind::tree) {
                const passes::ReflectionCircle& c = f.reflection_circles[e.first + k];
                put_d(c.cx);
                put_d(c.cy);
                put_d(c.r);
            } else if (e.kind == passes::Reflection::Kind::streak) {
                const passes::ReflectionStreak& s = f.reflection_streaks[e.first + k];
                for (const double v : {s.cx, s.cy, s.rx, s.ry, s.opacity}) put_d(v);
            } else {
                const passes::ReflectionFace& q = f.reflection_faces[e.first + k];
                put(q.n);
                for (const view::Vec3& c : q.q) {
                    put_d(c.x);
                    put_d(c.y);
                    put_d(c.z);
                }
            }
        }
    }
    return std::format("reflections {:016x} {}, words {:016x}", h, f.reflections.size(), ground->words_hash());
}

} // namespace

TEST_CASE("pinch audit: the app's pinch at the phone's frame, each frame's CPU and each pass's counts") {
    const std::string out = environment("ATLAS_PINCH_OUT");
    if (out.empty()) {
        MESSAGE("ATLAS_PINCH_OUT is not set: no pinch drawn here");
        return;
    }
    if (!test::open_session()) return;
    const Screen screen = screen_of(environment("ATLAS_PINCH_SIZE"));
    const std::vector<double> place = environment("ATLAS_PINCH_PLACE").empty()
                                          ? std::vector<double>{52.3735, 4.8755, 22.0, 48.0}
                                          : numbers(environment("ATLAS_PINCH_PLACE"));
    REQUIRE(place.size() == 4);
    const double lat = place[0];
    const double lon = place[1];
    const double bearing = place[2];
    const double pitch = place[3];
    const double from = environment("ATLAS_PINCH_FROM").empty() ? 3000.0 : std::stod(environment("ATLAS_PINCH_FROM"));
    const double to = environment("ATLAS_PINCH_TO").empty() ? 300.0 : std::stod(environment("ATLAS_PINCH_TO"));
    const int steps = environment("ATLAS_PINCH_FRAMES").empty() ? 90 : std::stoi(environment("ATLAS_PINCH_FRAMES"));
    const int finger = environment("ATLAS_PINCH_FINGER").empty() ? 0 : std::stoi(environment("ATLAS_PINCH_FINGER"));
    const auto block = static_cast<std::uint32_t>(
        environment("ATLAS_PINCH_BLOCK").empty() ? 5UL : std::stoul(environment("ATLAS_PINCH_BLOCK")));
    const std::vector<double> rests = numbers(environment("ATLAS_PINCH_REST"));
    fs::create_directories(out);

    // The packs as the APK and the phone list them: the bundled ones first, then the windows by name.
    std::vector<Listed> listed;
    std::uint64_t number = 0;
    const std::string bundled =
        environment("ATLAS_PINCH_PACKS").empty() ? "amsterdam,grachten" : environment("ATLAS_PINCH_PACKS");
    if (const std::string tiles_dir = environment("ATLAS_TILES_DIR"); !tiles_dir.empty()) {
        const auto add = [&](const char* id, std::array<double, 4> box, std::vector<double> distances) {
            if (std::format(",{},", bundled).find(std::format(",{},", id)) == std::string::npos) return;
            Listed l;
            l.pack.number = ++number;
            l.pack.ref.id = id;
            l.pack.ref.kind = tiles::PackKind::bundled;
            l.pack.ref.path = (fs::path(tiles_dir) / (std::string(id) + ".atlas")).string();
            l.id = id;
            l.box = box;
            l.distances = std::move(distances);
            listed.push_back(std::move(l));
        };
        add("amsterdam", {52.371, 4.878, 52.378, 4.891}, {430.0});
        add("grachten", {52.36, 4.872, 52.393, 4.922}, {2700.0, 2300.0, 1600.0});
    }
    if (block > 0) {
        const std::string regions = environment("ATLAS_REGIONS_DIR");
        const std::string region =
            environment("ATLAS_PINCH_REGION").empty() ? "grachten" : environment("ATLAS_PINCH_REGION");
        // the windows in a tradition's kit (ATLAS_PINCH_KIT) instead of the New looks, kept apart
        const std::string kit = environment("ATLAS_PINCH_KIT");
        const fs::path folder = !environment("ATLAS_PINCH_WINDOWS").empty()
                                    ? fs::path(environment("ATLAS_PINCH_WINDOWS"))
                                : kit.empty() ? fs::path(out) / "windows"
                                              : fs::path(out) / ("windows-" + kit);
        fs::create_directories(folder);
        const tiles::TileKey centre = tiles::tile_of(14, static_cast<std::int32_t>(std::lround(lat * 1e7)),
                                                     static_cast<std::int32_t>(std::lround(lon * 1e7)));
        std::optional<osm::Document> doc;
        std::string text;
        const std::uint32_t half = block / 2;
        const std::size_t bundled_count = listed.size();
        for (std::uint32_t dy = 0; dy < block; ++dy) {
            for (std::uint32_t dx = 0; dx < block; ++dx) {
                const tiles::TileKey k(14, centre.x - half + dx, centre.y - half + dy);
                // as the phone builds them (World::wanted_windows): none where a bundled pack's box holds the place
                // whole
                const std::array<std::int32_t, 4> place_box = tiles::tile_box(k);
                const bool held_whole = std::any_of(
                    listed.begin(), listed.begin() + static_cast<std::ptrdiff_t>(bundled_count), [&](const Listed& p) {
                        return p.box[0] <= place_box[0] / 1e7 && p.box[1] <= place_box[1] / 1e7 &&
                               place_box[2] / 1e7 <= p.box[2] && place_box[3] / 1e7 <= p.box[3];
                    });
                if (held_whole) continue;
                const fs::path file = folder / std::format("14-{}-{}.atlas", k.x, k.y);
                if (!fs::exists(file)) {
                    if (!doc) {
                        REQUIRE(!regions.empty());
                        std::ifstream in(fs::path(regions) / region / "raw.json", std::ios::binary);
                        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
                        REQUIRE(!text.empty());
                        auto read = osm::read_overpass(std::as_bytes(std::span(text.data(), text.size())));
                        REQUIRE(read.has_value());
                        doc.emplace(std::move(*read));
                    }
                    const auto started = std::chrono::steady_clock::now();
                    load::WindowPlace where = load::place_of(k);
                    if (!kit.empty()) {
                        where.new_looks = false;
                        where.tradition = kit;
                    }
                    const auto built =
                        load::build_window(test::query(*doc, load::window_box(k)), tiles::Sha256Digest{}, k, where);
                    const double ms =
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
                    REQUIRE_MESSAGE(built.has_value(), built.error().what);
                    std::ofstream o(file, std::ios::binary | std::ios::trunc);
                    o.write(reinterpret_cast<const char*>(built->pack.data()), // NOLINT: the pack's bytes as chars
                            static_cast<std::streamsize>(built->pack.size()));
                    MESSAGE(
                        std::format("window 14/{}/{} built in {:.0f} ms, {} bytes", k.x, k.y, ms, built->pack.size()));
                }
                const std::array<std::int32_t, 4> b = tiles::tile_box(k);
                Listed l;
                l.pack.number = ++number;
                l.pack.ref.id = std::format("window/14/{}/{}", k.x, k.y);
                l.pack.ref.kind = tiles::PackKind::window;
                l.pack.ref.path = file.string();
                l.id = l.pack.ref.id;
                l.box = {b[0] / 1e7, b[1] / 1e7, b[2] / 1e7, b[3] / 1e7};
                l.distances = {430.0};
                listed.push_back(std::move(l));
            }
        }
    }
    const std::size_t tiles_first = listed.size(); // ATLAS_PINCH_TILES' packs, from here to tiles_end
    // ATLAS_PINCH_TILES: folders of packs as the phone keeps what it took from a country's tiles (each
    // `<z>-<x>-<y>.atlas`: a place's window, L14, or a frame cell's level's tile, L13 or L12), listed as the app lists
    // them (windows, named by their tiles) where they lie within ATLAS_PINCH_RADIUS km of the target (40 by default)
    if (const std::string dirs = environment("ATLAS_PINCH_TILES"); !dirs.empty()) {
        const double radius =
            1000.0 * (environment("ATLAS_PINCH_RADIUS").empty() ? 40.0 : std::stod(environment("ATLAS_PINCH_RADIUS")));
        const double cos_lat = pymath::cos(pymath::radians(lat));
        std::stringstream folders(dirs);
        std::string folder;
        std::vector<std::pair<std::string, tiles::TileKey>> found;
        while (std::getline(folders, folder, ',')) {
            for (const fs::directory_entry& e : fs::directory_iterator(folder)) {
                const std::string name = e.path().filename().string();
                // `<z>-<x>-<y>.atlas`, three numbers and nothing else
                std::array<std::uint32_t, 3> zxy{};
                const char* at = name.data();
                const char* const end = name.data() + name.size();
                bool read = name.ends_with(".atlas");
                for (std::size_t i = 0; read && i < zxy.size(); ++i) {
                    const auto [next, ec] = std::from_chars(at, end, zxy.at(i));
                    read = ec == std::errc{} && next < end && *next == (i < 2 ? '-' : '.');
                    at = next + 1;
                }
                if (!read || std::string_view(at - 1, end) != ".atlas") continue;
                const auto [z, x, y] = zxy;
                const tiles::TileKey k(static_cast<std::uint8_t>(z), x, y);
                const std::array<std::int32_t, 4> b = tiles::tile_box(k);
                const double dlat = std::max({0.0, b[0] / 1e7 - lat, lat - b[2] / 1e7}) * 110540.0;
                const double dlon = std::max({0.0, b[1] / 1e7 - lon, lon - b[3] / 1e7}) * 111320.0 * cos_lat;
                if (pymath::hypot(dlat, dlon) <= radius) found.emplace_back(e.path().string(), k);
            }
        }
        // in a fixed order: the far level's tiles, the coarse level's, then the windows, each by row and column
        std::ranges::sort(found, [](const auto& a, const auto& b) {
            return std::tuple{a.second.z, a.second.y, a.second.x} < std::tuple{b.second.z, b.second.y, b.second.x};
        });
        for (const auto& [path, k] : found) {
            const std::array<std::int32_t, 4> b = tiles::tile_box(k);
            Listed l;
            l.pack.number = ++number;
            l.pack.ref.id = std::format("window/{}/{}/{}", k.z, k.x, k.y);
            l.pack.ref.kind = tiles::PackKind::window;
            l.pack.ref.path = path;
            l.id = l.pack.ref.id;
            l.box = {b[0] / 1e7, b[1] / 1e7, b[2] / 1e7, b[3] / 1e7};
            l.distances = {430.0};
            listed.push_back(std::move(l));
        }
        MESSAGE(std::format("{} packs listed from {}", found.size(), dirs));
    }
    const std::size_t tiles_end = listed.size();
    REQUIRE(!listed.empty());
    std::vector<frame::MapPack> packs;
    packs.reserve(listed.size());
    for (const Listed& l : listed) packs.push_back(l.pack);
    // ATLAS_PINCH_WORLD: the world's packs as the app lists them (ranges of their parts, and the globe), after the rest
    if (const std::string world = environment("ATLAS_PINCH_WORLD"); !world.empty()) {
        std::ifstream in(fs::path(world) / "world.idx", std::ios::binary);
        const std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::vector<std::byte> bytes(raw.size());
        for (std::size_t i = 0; i < raw.size(); ++i) bytes[i] = static_cast<std::byte>(raw[i]);
        const std::optional<tiles::WorldIndex> index = tiles::read_world_index(bytes);
        ATLAS_REQUIRE(index.has_value(), std::format("{}/world.idx is not the world's index", world));
        for (const tiles::WorldEntry& e : index->entries) {
            frame::MapPack p;
            p.number = ++number;
            p.ref.id = tiles::world_pack_id(e);
            p.ref.kind = tiles::PackKind::world_mid;
            p.ref.path = (fs::path(world) / index->parts.at(e.part).first).string();
            p.ref.offset = e.offset;
            p.ref.length = e.length;
            packs.push_back(std::move(p));
        }
        frame::MapPack globe;
        globe.number = ++number;
        globe.ref.id = std::string(tiles::world_globe_id);
        globe.ref.kind = tiles::PackKind::world_base;
        globe.ref.path = (fs::path(world) / tiles::world_globe_file).string();
        packs.push_back(std::move(globe));
        MESSAGE(std::format("{} world packs and the globe listed from {}", index->entries.size(), world));
    }

    const fs::path guard = fs::temp_directory_path() / std::format("atlas-pinch-{}", ::getpid());
    fs::create_directories(guard);
    // ATLAS_PINCH_VALIDATE: under the validation layer (with VK_LAYER_GPUAV_ENABLE=1, its GPU-assisted checks of each
    // shader's buffer accesses, which lavapipe would otherwise let pass where a phone's GPU faults)
    auto started = gpu::start_guarded({.guard_dir = guard,
                                       .cache_file = guard / "pipelines.bin",
                                       .system = "host-test-system",
                                       .build = "pinch-audit",
                                       .validation = !environment("ATLAS_PINCH_VALIDATE").empty(),
                                       .present = true,
                                       // ATLAS_PINCH_DYNAMIC: the dynamic route with local reads, the PowerVR's, which
                                       // lavapipe's properties forbid (the GPU tests' fixture forces it alike)
                                       .force_local_read = !environment("ATLAS_PINCH_DYNAMIC").empty(),
                                       .spirv = 42});
    REQUIRE_MESSAGE(started.has_value(), started.error().reason);
    {
        const std::string heaps_mb = environment("ATLAS_PINCH_HEAPS");
        const std::string far_km = environment("ATLAS_PINCH_FAR");
        const std::string fade = environment("ATLAS_PINCH_FADE");
        const std::string budget = environment("ATLAS_PINCH_BUDGET");
        frame::MapFrame map(
            2, [] {},
            {.cache_dir = guard,
             .heaps_total = heaps_mb.empty() ? 0U : std::stoull(heaps_mb) << 20U,
             .levels_far = far_km.empty() ? 0.0 : 1000.0 * std::stod(far_km),
             .fade_seconds = fade.empty() ? 0.0 : std::stod(fade),
             .triangle_budget = budget.empty() ? 0U : static_cast<std::uint64_t>(1.0e6 * std::stod(budget))});
        standin::Session session(*started, {.cache_file = guard / "pipelines.bin", .spirv = 42});
        if (environment("ATLAS_PINCH_GRAIN") == "0") map.set_screen(true, true, false);
        // ATLAS_PINCH_ARRIVE: the first list without ATLAS_PINCH_TILES' packs, which come a few a frame (below)
        const std::string arrive = environment("ATLAS_PINCH_ARRIVE");
        {
            std::vector<frame::MapPack> first = packs;
            if (!arrive.empty()) {
                first.erase(first.begin() + static_cast<std::ptrdiff_t>(tiles_first),
                            first.begin() + static_cast<std::ptrdiff_t>(tiles_end));
            }
            MESSAGE(map.set_packs(first));
        }
        CHECK(session.map(&map).empty());
        auto window = std::make_unique<KeptWindow>();
        KeptWindow* kept = window.get();
        std::string why;
        REQUIRE_MESSAGE(session.attach(std::move(window), screen.size, why), why);
        // the moment (ATLAS_PINCH_MOMENT): the sunny one, the live night, or the live night in rain
        style::ThemeBlock shown = sunny();
        {
            const std::string moment = environment("ATLAS_PINCH_MOMENT");
            style::ThemeBlock theme = sunny();
            if (moment == "night" || moment == "wet-night") theme = test::night_weather();
            if (moment == "wet-night") {
                theme.flags |= style::theme_flag::wet | style::theme_flag::wet_set;
                theme.weather_code = 61; // rain
                theme.rain = 1.2;
                theme.wind = 22.0;
                theme.gust = 38.0;
                theme.wind_direction = 225.0;
                theme.cloud = 1.0;
                theme.humidity = 94.0;
            }
            REQUIRE((moment.empty() || moment == "sunny" || moment == "night" || moment == "wet-night"));
            // ATLAS_PINCH_LOOK=a22: the phone's default colours (SettingsStore's DEFAULT_PALETTE and DEFAULT_TONE_ON:
            // mapview's Preset.ALPHA_22, the Tone's strength 0 as ThemeBlock.kt writes it)
            const std::string look = environment("ATLAS_PINCH_LOOK");
            REQUIRE((look.empty() || look == "a22"));
            if (look == "a22") {
                style::PaletteBlock palette{};
                palette.flags = style::palette_flag::flat_greys;
                palette.colours.at(80) = 0x0100'0000U | 0x9E5038U; // mapview's Slot.RED_TILES, as 0x01RRGGBB
                map.set_palette(palette);
                theme.flags |= style::theme_flag::tone_strength;
                theme.tone = 0.0F;
                MESSAGE("the look: alpha 22's palette, the Tone off");
            }
            map.set_theme(theme);
            shown = theme;
        }
        // the validation layer's messages since the last call (ATLAS_PINCH_VALIDATE), each kind once with its count
        const auto said = [&](const std::string& when) {
            if (!started->instance) return;
            std::vector<std::pair<std::string, int>> kinds;
            for (const std::string& m : started->instance->messages().take()) {
                const std::string key = m.substr(0, 400);
                const auto it = std::ranges::find_if(kinds, [&key](const auto& k) { return k.first == key; });
                if (it != kinds.end()) {
                    ++it->second;
                } else {
                    kinds.emplace_back(key, 1);
                }
            }
            for (const auto& [m, n] : kinds) MESSAGE(std::format("validation {} ({}x): {}", when, n, m));
        };
        // the parts every frame leaves out (ATLAS_PINCH_OFF), as the app's switches name them
        std::uint64_t always_off = 0U;
        {
            namespace part = style::camera_part;
            const std::string named = std::format(",{},", environment("ATLAS_PINCH_OFF"));
            for (const auto& [name, bits] :
                 {std::pair{"trees", part::trees}, std::pair{"shadows", part::building_shadows | part::park_shadows},
                  std::pair{"cloud_shadows", part::cloud_shadows}, std::pair{"water", part::water_light},
                  std::pair{"facades", part::facade_detail}}) {
                if (named.find(std::format(",{},", name)) != std::string::npos) always_off |= bits;
            }
            // and each part by its own name (style::camera_part's, bit by bit): windows, window_depth, plinths ...;
            // the water's surface as water_surface, as "water" names the water's light (alpha 19's defaults above)
            constexpr std::array<const char*, 56> each{"ground",
                                                       "water_surface",
                                                       "canopy",
                                                       "ground_lines",
                                                       "setts",
                                                       "ground_text",
                                                       "quays",
                                                       "sky",
                                                       "building_shadows",
                                                       "park_shadows",
                                                       "cloud_shadows",
                                                       "reflections",
                                                       "ripple",
                                                       "glitter",
                                                       "rings",
                                                       "glints",
                                                       "water_streaks",
                                                       "lit_streets",
                                                       "wet_cores",
                                                       "lamp_pools",
                                                       "lamp_halos",
                                                       "lamp_streaks",
                                                       "rain",
                                                       "golden_wash",
                                                       "walls",
                                                       "roofs",
                                                       "roof_edges",
                                                       "windows",
                                                       "window_depth",
                                                       "shop_glazing",
                                                       "church_windows",
                                                       "material_faces",
                                                       "hoist_beams",
                                                       "kit_details",
                                                       "doors",
                                                       "house_numbers",
                                                       "trees",
                                                       "leaf_filters",
                                                       "furniture",
                                                       "region_items",
                                                       "labels",
                                                       "routes",
                                                       "markers",
                                                       "location",
                                                       "frosted",
                                                       "shadow_blur",
                                                       "near_cells",
                                                       "kept_cull",
                                                       "plinths",
                                                       "cornices",
                                                       "quay_waterlines",
                                                       "quay_tops",
                                                       "shopfronts",
                                                       "terraces",
                                                       "open_glows",
                                                       "sun"};
            for (std::size_t i = 0; i < each.size(); ++i) {
                if (named.find(std::format(",{},", each.at(i))) != std::string::npos) always_off |= 1ULL << i;
            }
            MESSAGE(std::format("parts left out: {:#x}", always_off));
        }
        const Listed* held = nullptr;
        // the last frame's tiles' grounds and the frame before's, and whether the last was drawn at rest
        std::vector<GroundView> views_before;
        std::vector<GroundView> views_now;
        bool drawn_rest = false;
        // the map's buildings pass (none before its first frame)
        const auto buildings = [&]() -> passes::Buildings* {
            const frame::FrameBuilder* b = map.builder();
            if (b == nullptr) return nullptr;
            for (const std::unique_ptr<frame::Pass>& p : b->passes()) {
                // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): "buildings" is passes::Buildings
                if (p->name() == "buildings") return &static_cast<passes::Buildings&>(*p);
            }
            return nullptr;
        };
        // the map's ground pass (none before its first frame), its ripple made every frame where ATLAS_PINCH_RIPPLE
        // says so
        const auto ground = [&]() -> passes::Ground* {
            const frame::FrameBuilder* b = map.builder();
            if (b == nullptr) return nullptr;
            for (const std::unique_ptr<frame::Pass>& p : b->passes()) {
                // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): "ground" is passes::Ground
                if (p->name() == "ground") return &static_cast<passes::Ground&>(*p);
            }
            return nullptr;
        };
        const bool ripple_always = environment("ATLAS_PINCH_RIPPLE") == "every";
        // ATLAS_PINCH_MASK=every: the soft shadows' mask made again every frame, its last result never standing
        // (Ground::make_mask_always, as before the mask's key); =cycle: the ATLAS_PINCH_STILL frames two with it made,
        // two with it kept, over and over, side by side whatever else runs. ATLAS_PINCH_SUN=whole: every sun scene
        // built whole, no tile's part taken from the scene before (SunGlobals::keep_parts(false), as before the kept
        // parts). The probe numbers-probe's (palette's job 0b), not for landing.
        const bool mask_every = environment("ATLAS_PINCH_MASK") == "every";
        const bool mask_cycle = environment("ATLAS_PINCH_MASK") == "cycle";
        bool mask_always = mask_every;
        const bool sun_whole = environment("ATLAS_PINCH_SUN") == "whole";
        if (mask_every) MESSAGE("the soft shadows' mask made every frame");
        if (mask_cycle) MESSAGE("the still frames two with the soft shadows' mask made, two with it kept");
        if (sun_whole) MESSAGE("every sun scene built whole");
        // ATLAS_PINCH_UPLOADS=1: each logged frame's dispatches by pass and the bytes its CPU wrote that the tool can
        // see; ATLAS_PINCH_SETTLE_LOG=1: the frames of each rest's settling logged too (a tile's fade at a still
        // camera, with ATLAS_PINCH_FADE). The probe's (palette's job 0c), not for landing.
        const bool uploads_log = environment("ATLAS_PINCH_UPLOADS") == "1";
        const bool settle_log = environment("ATLAS_PINCH_SETTLE_LOG") == "1";
        // what each logged frame was, by its number (its mask made, kept or off; its stage F; its dispatches, by pass;
        // the sun's texels it wrote), and the GPU's numbers by the frame they are of (FrameRecord::gpu_frame: GPU
        // results are read late), for the still frames' sums
        struct Logged {
            std::string mask;
            double stage_f = 0.0;
            std::uint32_t dispatches = 0;
            std::string by_pass;
            std::size_t sun_texels = 0;
        };
        std::map<std::uint64_t, Logged> logged;
        std::map<std::uint64_t, std::pair<double, double>> gpu_of; // its GPU ms and thousands of fragments
        // the kinds of fill every frame leaves out (ATLAS_PINCH_FILLS_OFF), by geometry::FillKind's names
        std::uint32_t fills_off = 0U;
        {
            const std::string named = std::format(",{},", environment("ATLAS_PINCH_FILLS_OFF"));
            constexpr std::array<const char*, 11> kinds{"land",   "canopy", "area",   "road",    "rail", "big",
                                                        "marine", "water",  "runway", "taxiway", "bars"};
            static_assert(static_cast<std::size_t>(geometry::FillKind::bars) + 1 == kinds.size());
            for (std::size_t i = 0; i < kinds.size(); ++i) {
                if (named.find(std::format(",{},", kinds.at(i))) != std::string::npos) fills_off |= 1U << i;
            }
            if (fills_off != 0U) MESSAGE(std::format("fills left out: {:#x}", fills_off));
        }
        // the app's map's thin streets at their own width (ATLAS_PINCH_LEAST=0)
        const bool least_width = environment("ATLAS_PINCH_LEAST") != "0";
        if (!least_width) MESSAGE("the streets and big roads as they lie, their edges the samples' own");
        // their least width, device px (ATLAS_PINCH_LEAST_PX; the pass's 2 by default)
        const float least_px =
            environment("ATLAS_PINCH_LEAST_PX").empty() ? 0.0F : std::stof(environment("ATLAS_PINCH_LEAST_PX"));
        if (least_px > 0.0F) MESSAGE(std::format("their least width {:.2f} device px", least_px));
        // and its thin water as it lies (ATLAS_PINCH_THIN=0)
        const bool thin_water = environment("ATLAS_PINCH_THIN") != "0";
        if (!thin_water) MESSAGE("the water as it lies, however thin");
        // a tile fading in drawn whole over the settled streets (ATLAS_PINCH_MARKS=0)
        const bool marks = environment("ATLAS_PINCH_MARKS") != "0";
        if (!marks) MESSAGE("the settled streets unmarked: a tile fading in drawn whole over them");
        // the most chunks of the walls' and near cells' lists drawn from shape records (ATLAS_PINCH_SHAPES), else as
        // the pass sizes them
        std::optional<std::uint32_t> most_shape_chunks;
        const bool shapes_alone = environment("ATLAS_PINCH_SHAPES") == "cycle-alone";
        const bool shapes_cycle = environment("ATLAS_PINCH_SHAPES") == "cycle" || shapes_alone;
        if (const std::string most = environment("ATLAS_PINCH_SHAPES"); !most.empty() && !shapes_cycle) {
            std::uint32_t n = 0;
            std::from_chars(most.data(), most.data() + most.size(), n);
            most_shape_chunks = n;
            MESSAGE(std::format("at most {} chunks of the walls' and near cells' lists drawn from shape records", n));
        }
        // the ranks over the rows of the tiles not drawn too (ATLAS_PINCH_RANKS), and the item table's room made at
        // rest or not (ATLAS_PINCH_RESERVE)
        const bool ranks_cycle = environment("ATLAS_PINCH_RANKS") == "cycle";
        bool rank_every = environment("ATLAS_PINCH_RANKS") == "every";
        const bool reserve_items = environment("ATLAS_PINCH_RESERVE") != "0";
        // the target moved from the place by this many metres east and north (ATLAS_PINCH_PAN's frames)
        double moved_east = 0.0;
        double moved_north = 0.0;
        // a frame at `d` with the parts `off` leaves out (style::camera_part), the pack named as MapController names
        // it; its line in the log
        const auto draw = [&](const std::string& tag, double d, bool rest, bool log, std::uint64_t off = 0U) {
            if (passes::Buildings* p = buildings(); p != nullptr) p->most_shape_chunks(most_shape_chunks);
            map.rank_undrawn(rank_every);
            if (map.world() != nullptr) map.world()->reserve_items(reserve_items);
            const std::uint64_t growths =
                map.world() != nullptr && map.world()->items() != nullptr ? map.world()->items()->growths() : 0U;
            // ATLAS_PINCH_THIN_WALLS=0: the levels' thin walls on the samples as every other wall, the far flicker's
            // base (Buildings::draw_thin_walls)
            if (passes::Buildings* p = buildings(); p != nullptr) {
                p->draw_thin_walls(environment("ATLAS_PINCH_THIN_WALLS") != "0");
            }
            const double at_lat = lat + (moved_north / 111'320.0);
            const double at_lon = lon + (moved_east / (111'320.0 * pymath::strict::cos(pymath::radians(lat))));
            style::CameraState c = camera(screen, at_lat, at_lon, bearing, pitch, d, rest);
            c.parts |= off | always_off;
            held = choose(listed, at_lat, at_lon, d, held, rest ? 0.3 : 1e300);
            c.pack_id = held != nullptr ? held->pack.number : 0;
            passes::Ground* g = ground();
            if (g != nullptr) g->make_ripple_always(ripple_always);
            if (g != nullptr) g->make_mask_always(mask_always);
            if (map.world() != nullptr && map.world()->sun() != nullptr) map.world()->sun()->keep_parts(!sun_whole);
            if (g != nullptr) g->leave_out_fills(fills_off);
            if (g != nullptr) g->draw_least_width(least_width);
            if (g != nullptr && least_px > 0.0F) g->least_width_px(least_px);
            if (g != nullptr) g->draw_thin_water(thin_water);
            if (g != nullptr) g->draw_marks(marks);
            const std::uint64_t ripples = g != nullptr ? g->ripple_makes() : 0U;
            const std::uint64_t masks = g != nullptr ? g->mask_makes() : 0U;
            const auto at = std::chrono::steady_clock::now();
            const standin::Drawn s = session.draw(c, {});
            // the world (and its sun) is made in the first frame: its scenes built from then on are told too
            if (map.world() != nullptr && map.world()->sun() != nullptr) map.world()->sun()->keep_parts(!sun_whole);
            if (s.stale) session.remake();
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - at).count();
            const frame::FrameBuilder* b = map.builder();
            drawn_rest = rest;
            views_before = std::move(views_now);
            views_now = b != nullptr ? ground_views(*b) : std::vector<GroundView>{};
            if (log) {
                // the frame's ripple: made, the last frame's kept, or none drawn
                const passes::Ground* drawn_by = ground();
                const char* ripple = drawn_by == nullptr || !drawn_by->drew_ripple()              ? "off"
                                     : drawn_by->ripple_makes() != (drawn_by == g ? ripples : 0U) ? "made"
                                                                                                  : "kept";
                // the frame's soft shadows' mask the same way, and what the still frames' sums take of the frame
                const char* mask = drawn_by == nullptr || !drawn_by->drew_soft()            ? "off"
                                   : drawn_by->mask_makes() != (drawn_by == g ? masks : 0U) ? "made"
                                                                                            : "kept";
                {
                    Logged& l = logged[s.record.frame];
                    l.mask = mask;
                    l.stage_f = b != nullptr ? b->stage_f_ms() : 0.0;
                    if (b != nullptr) {
                        for (const frame::PassCounters& p : b->counters()) {
                            const std::uint32_t n = p.total().dispatches;
                            l.dispatches += n;
                            if (n > 0) l.by_pass += std::format("{}{} {}", l.by_pass.empty() ? "" : ", ", p.pass(), n);
                        }
                    }
                    const scene::SunGlobals* sun = map.world() != nullptr ? map.world()->sun() : nullptr;
                    l.sun_texels = sun != nullptr ? sun->stats().texels : 0U;
                    if ((s.record.flags & standin::frame_flag::gpu) != 0U) {
                        gpu_of[s.record.gpu_frame] = {s.record.gpu_ms, static_cast<double>(s.record.fragments_k)};
                    }
                }
                // the tiles drawn at their fade, and those kept under them (ENGINE.md's fades); of those kept under,
                // the ones fading in themselves (a chain); the ground's tiles by level; and the settled tiles whose
                // ground a settled ancestor's ground lies over, by the cells the ground draws of each (Ground's
                // decide: a tile drawing itself all of its cells, a stand-in ancestor or a tile kept under its cells
                // alone; a pack's tiles), of them those whose ancestor is drawn for other places alone (the cells the
                // cover gives it lie beside them)
                std::size_t fading = 0;
                std::size_t under = 0;
                std::size_t chained = 0;
                std::size_t stacked = 0;
                std::size_t beside = 0;
                std::map<int, std::size_t, std::greater<>> levels;
                if (b != nullptr && b->state().cover != nullptr) {
                    const std::span<const scene::CoverTile> drawn_tiles = b->state().cover->with_under();
                    const auto ground_cells = [](const scene::CoverTile& c) {
                        return !c.under && c.drawn->key == c.key ? ~std::uint64_t{0} : c.cells;
                    };
                    // the cells of an ancestor of `n` cells a side `up` levels over the cells `mine` (bit r · nf + c)
                    // of its descendant (x, y) of `nf` a side
                    const auto over_cells = [](std::uint32_t n, std::uint32_t up, std::uint32_t x, std::uint32_t y,
                                               std::uint32_t nf, std::uint64_t mine) {
                        if (n == 0 || n > 8 || nf == 0 || nf > 8 || up >= 16) return std::uint64_t{0};
                        const std::uint64_t side = std::uint64_t{1} << up;
                        const std::uint64_t across = side * nf; // the descendant's cells across the ancestor
                        const std::uint64_t ox = (x & (side - 1)) * nf;
                        const std::uint64_t oy = (y & (side - 1)) * nf;
                        std::uint64_t bits = 0;
                        for (std::uint32_t r = 0; r < nf; ++r) {
                            for (std::uint32_t c = 0; c < nf; ++c) {
                                if (((mine >> ((r * nf) + c)) & 1U) == 0U) continue;
                                const std::uint64_t c0 = (ox + c) * n / across;
                                const std::uint64_t c1 = (((ox + c + 1) * n) - 1) / across;
                                const std::uint64_t r0 = (oy + r) * n / across;
                                const std::uint64_t r1 = (((oy + r + 1) * n) - 1) / across;
                                for (std::uint64_t rr = r0; rr <= r1; ++rr) {
                                    for (std::uint64_t cc = c0; cc <= c1; ++cc)
                                        bits |= std::uint64_t{1} << ((rr * n) + cc);
                                }
                            }
                        }
                        return bits;
                    };
                    // (0: no settled ancestor's ground over t's; 1: one's, over cells the cover gives it there; 2: one
                    // drawn whole for other places alone)
                    const auto over_settled = [&](const scene::CoverTile& t) {
                        if (t.drawn == nullptr) return 0;
                        const std::uint64_t mine = ground_cells(t);
                        int found = 0;
                        for (const scene::CoverTile& a : drawn_tiles) {
                            if (a.place.scale.w < 1.0F || a.drawn == nullptr || a.drawn->pack != t.drawn->pack) {
                                continue;
                            }
                            const tiles::TileKey& fine = t.drawn->key;
                            const tiles::TileKey& coarse = a.drawn->key;
                            if (coarse.z >= fine.z) continue;
                            const auto up = static_cast<std::uint32_t>(fine.z - coarse.z);
                            if ((fine.x >> up) != coarse.x || (fine.y >> up) != coarse.y) continue;
                            const std::uint64_t over =
                                over_cells(a.drawn->cells_per_side, up, fine.x, fine.y, t.drawn->cells_per_side, mine);
                            if ((a.cells & over) != 0U) return 1;
                            if ((ground_cells(a) & over) != 0U) found = 2;
                        }
                        return found;
                    };
                    for (const scene::CoverTile& t : drawn_tiles) {
                        under += t.under ? 1 : 0;
                        fading += !t.under && t.place.scale.w < 1.0F ? 1 : 0;
                        chained += t.under && t.place.scale.w < 1.0F ? 1 : 0;
                        ++levels[t.key.z];
                        const int over = t.place.scale.w >= 1.0F ? over_settled(t) : 0;
                        stacked += over != 0 ? 1 : 0;
                        beside += over == 2 ? 1 : 0;
                    }
                }
                std::string by_level;
                for (const auto& [z, n] : levels) {
                    by_level += std::format("{}L{} {}", by_level.empty() ? "" : ", ", z, n);
                }
                MESSAGE(std::format(
                    "{} {:6.0f} m: named {} drew {}, complete {}, frame {:.0f} ms (stage F {:.1f}, "
                    "record {:.1f}), {} draws {}k triangles, gpu {:.0f} ms {}k fragments, {} tiles "
                    "fading over {} kept under ({} chained; ground tiles {}; {} settled under a settled "
                    "ancestor's ground, {} of them beside its places); {}; {}; {}; gpu before the main "
                    "pass {:.1f} ms, in it "
                    "{:.1f}, after it {:.1f}; frame {}, gpu of frame {}; ripple {}; mask {}",
                    tag, d, held != nullptr ? held->id : "-", map.drawn_pack(), map.complete(), ms,
                    b != nullptr ? b->stage_f_ms() : 0.0, b != nullptr ? b->record_ms() : 0.0, s.record.draws,
                    s.record.triangles_k, s.record.gpu_ms, s.record.fragments_k, fading, under, chained,
                    by_level.empty() ? "none" : by_level, stacked, beside,
                    b != nullptr ? decided(*b) : std::string("no frame"), map.tiles_line(),
                    b != nullptr ? stage_f_parts(*b) + ground_cpu(*b) + ranks_line(*b, map.world(), rank_every, growths)
                                 : std::string(),
                    s.record.gpu_offscreen_ms, s.record.gpu_main_ms, s.record.gpu_after_ms, s.record.frame,
                    s.record.gpu_frame, ripple, mask));
                if (!environment("ATLAS_PINCH_HASH").empty() && b != nullptr) {
                    MESSAGE(std::format("{} {:6.0f} m: {}", tag, d, reflections_hash(*b)));
                }
                if (const passes::Buildings* p = buildings(); p != nullptr) {
                    MESSAGE(std::format("{} {:6.0f} m: the thin walls' list of up to {} chunks", tag, d,
                                        p->thin_wall_chunks()));
                }
                // the sun's texels are 8 bytes each (SunGlobals::prepare's copy into its buffer); the engine counts a
                // frame's other uploads nowhere
                if (uploads_log) {
                    const Logged& l = logged[s.record.frame];
                    MESSAGE(std::format("{} {:6.0f} m: {} dispatches ({}); the sun's texels written {} ({} bytes)", tag,
                                        d, l.dispatches, l.by_pass.empty() ? std::string("none") : l.by_pass,
                                        l.sun_texels, l.sun_texels * 8));
                }
            }
            return s;
        };
        // at rest until complete and every tile the cover asks for is drawn (a level's tiles count for no frame's
        // completeness, and the windows standing in for them make it complete: from 5 km out to 10 km at once the
        // rest ended with seventeen windows standing in for the levels), at most four minutes, then three frames more,
        // the last one's counts logged
        const auto settled = [&] {
            const scene::Cover* cover = map.world() != nullptr ? map.world()->cover() : nullptr;
            return map.complete() && (cover == nullptr || (cover->requests().empty() && cover->holes() == 0));
        };
        const auto settle = [&](double d) {
            const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(240);
            int n = 0;
            while (std::chrono::steady_clock::now() < until) {
                n += draw("settle", d, true, settle_log).drawn ? 1 : 0;
                if (settled() && n > 4) break;
                if (!map.animating() && map.world() != nullptr) map.world()->residency().wait_idle();
            }
            MESSAGE(std::format("settled at {:.0f} m after {} frames{}", d, n,
                                settled() ? "" : ", the cover still asking"));
            // then until the sun has settled, as buildings_vk_test's draw does: bits the last frames asked for or a
            // tile's first bits fade in over sun::fade_seconds of the sun's own clock, so frames 50 ms apart, at most
            // 200 of them; the three rests after must leave the sun as it was, or the rest's capture is not settled
            scene::SunGlobals* sun = map.world() != nullptr ? map.world()->sun() : nullptr;
            const auto sun_work = [sun] {
                const scene::SunStats st = sun != nullptr ? sun->stats() : scene::SunStats{};
                return std::array<std::uint64_t, 4>{st.scenes, st.failed, st.runs, st.cached};
            };
            int more = 0;
            bool sun_settled = sun == nullptr;
            while (sun != nullptr && more < 200) {
                const std::array<std::uint64_t, 4> before = sun_work();
                (void)draw("settle", d, true, false);
                ++more;
                sun->wait_idle();
                if (!sun->fading() && sun_work() == before && settled()) {
                    sun_settled = true;
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(50)); // the fades' clock is the sun's own
            }
            const std::array<std::uint64_t, 4> at_rest = sun_work();
            for (int k = 0; k < 3; ++k) (void)draw("rest", d, true, k == 2);
            if (sun != nullptr) sun->wait_idle();
            const bool stayed = sun == nullptr || (!sun->fading() && sun_work() == at_rest);
            MESSAGE(std::format("the sun at {:.0f} m: {} after {} more frames; over the three rests it {}", d,
                                sun_settled ? "settled" : "NOT settled", more,
                                stayed ? "stayed settled" : "MOVED (published or fading)"));
        };
        // the heaps' bytes the resident tiles hold, by level and pass (MB), and the places' plan
        const auto heaps_by_level = [&](double d) {
            const frame::FrameBuilder* b = map.builder();
            if (b == nullptr || map.world() == nullptr) return;
            std::map<std::pair<std::uint8_t, std::string>, std::uint64_t> bytes;
            std::map<std::uint8_t, std::pair<std::size_t, std::uint64_t>> tiles;
            for (const std::shared_ptr<const scene::ResidentTile>& t : map.world()->residency().resident()) {
                ++tiles[t->key.z].first;
                for (std::size_t i = 0; i < t->passes.size() && i < b->passes().size(); ++i) {
                    for (const scene::HeapRange& r : t->passes[i].ranges) {
                        if (!r) continue;
                        bytes[{t->key.z, std::string(b->passes()[i]->name())}] += r.size;
                        tiles[t->key.z].second += r.size;
                    }
                }
            }
            // ATLAS_PINCH_SIZES: the buildings' and the ground's words by section (bytes, by level)
            std::map<std::pair<std::uint8_t, std::string>, std::uint64_t> sections;
            std::map<std::uint8_t, std::array<int, 3>> grid_steps; // a lean level's largest steps, 2^e m as e
            if (!environment("ATLAS_PINCH_SIZES").empty()) {
                for (const std::shared_ptr<const scene::ResidentTile>& t : map.world()->residency().resident()) {
                    for (std::size_t i = 0; i < t->passes.size() && i < b->passes().size(); ++i) {
                        const std::string_view name = b->passes()[i]->name();
                        const auto add = [&](std::string_view what, std::uint64_t n) {
                            sections[{t->key.z, std::format("{}.{}", name, what)}] += n;
                        };
                        if (name == "buildings") {
                            if (const auto* w = t->passes[i].cpu_as<passes::BuildingTile>()) {
                                add("prims", 16ULL * (w->cells_at - w->prims_at));
                                add("cells", 16ULL * (w->windows_at - w->cells_at));
                                add("windowed", 16ULL * (w->faces_at - w->windows_at));
                                add("faces", 16ULL * (w->colours_at - w->faces_at));
                                add("colours", 16ULL * (w->reveals_at - w->colours_at));
                                add("reveals", 16ULL * (w->facades_at - w->reveals_at));
                                add("facades", 16ULL * (w->rows_at - w->facades_at));
                                add("rows", 16ULL * (w->vectors - w->rows_at));
                                if (w->lean) {
                                    auto [it, first] = grid_steps.try_emplace(t->key.z, std::array<int, 3>{});
                                    for (std::size_t a = 0; a < 3; ++a) {
                                        const int e = w->grid_steps.at(a);
                                        it->second.at(a) = first ? e : std::max(it->second.at(a), e);
                                    }
                                }
                            }
                        } else if (name == "ground") {
                            if (const auto* g = t->passes[i].cpu_as<geometry::GroundTile>()) {
                                const geometry::GroundLayout& l = g->layout;
                                // geometry::pack's records: a vertex 3 words, a fill 5, a thin edge 7, a polyline 4,
                                // a shadow's point 2 and its record 5; the lines' points every word before the
                                // polylines
                                add("vertices", 12ULL * l.vertices.count);
                                add("above", 4ULL * l.above.count);
                                add("below", 4ULL * l.below.count);
                                add("canopy", 4ULL * l.canopy.count);
                                add("fans", 4ULL * l.fans.count);
                                add("thin", 4ULL * geometry::thin_words * l.thin.count);
                                add("fills", 20ULL * l.fills.count);
                                add("points", 4ULL * l.lines_at.first);
                                add("lines_at", 16ULL * l.lines_at.count);
                                add("shadow_points", 8ULL * l.shadow_points.count);
                                add("shadows", 20ULL * l.shadows.count);
                                add("shadow_draw", 4ULL * l.shadow_draw.count);
                                add("woods_draw", 4ULL * l.woods_draw.count);
                            }
                        }
                    }
                }
            }
            std::string lines;
            for (const auto& [z, n] : tiles) {
                lines += std::format("\n  L{}: {} tiles, {:.1f}:", z, n.first, static_cast<double>(n.second) / 1.0e6);
                for (const auto& [k, v] : bytes) {
                    if (k.first == z && v >= 50'000U) {
                        lines += std::format(" {} {:.1f}", k.second, static_cast<double>(v) / 1.0e6);
                    }
                }
                std::string parts;
                for (const auto& [k, v] : sections) {
                    if (k.first == z && v >= 10'000U) {
                        parts += std::format(" {} {:.2f}", k.second, static_cast<double>(v) / 1.0e6);
                    }
                }
                if (const auto it = grid_steps.find(z); it != grid_steps.end()) {
                    parts += std::format(" (lean, the grid's largest steps {} m, {} m and {} m)",
                                         std::ldexp(1.0, it->second[0]), std::ldexp(1.0, it->second[1]),
                                         std::ldexp(1.0, it->second[2]));
                }
                if (!parts.empty()) lines += std::format("\n    sections:{}", parts);
            }
            const scene::Heaps& h = *map.world()->heaps();
            MESSAGE(
                std::format("heaps at {:.0f} m by level and pass (MB): {}; {:.1f} free in pieces of {:.1f} at most{}",
                            d, map.tiles_line(), static_cast<double>(h.free_bytes()) / 1.0e6,
                            static_cast<double>(h.largest_free()) / 1.0e6, lines));
        };
        // the buildings' shade by level: the tiles drawn, those drawn with their sun bits, and of the samples of their
        // buildings in the cells drawn that face the sun, those in another's shadow (made again as the sun's scene made
        // them: the drawn tile at its level, in its pack's region; a level's tile without bits draws them lit, by day)
        const auto shade_by_level = [&](double d) {
            if (map.world() == nullptr || map.world()->cover() == nullptr) return;
            scene::World& w = *map.world();
            const sun::Sun light = sun::bucket_of(shown).sun;
            struct Shade {
                std::size_t tiles = 0;
                std::size_t bits = 0;
                std::size_t facing = 0;
                std::size_t shaded = 0;
            };
            std::map<std::uint8_t, Shade> by;
            tiles::Zstd zstd;
            tiles::TileDecoder decoder;
            Arena arena(std::size_t{4} << 20U, Growth::grows, "the pinch audit's shade");
            std::vector<std::byte> raw;
            for (const scene::CoverTile& t : w.cover()->tiles()) {
                Shade& s = by[t.drawn->key.z];
                ++s.tiles;
                if (!t.sun || !t.sun->now || t.sun_base == scene::no_sun) continue;
                const std::vector<tiles::StoreHit> hits = w.store().find(t.drawn->key);
                const auto hit = std::ranges::find_if(
                    hits, [&t](const tiles::StoreHit& h) { return h.pack && h.pack->id == t.drawn->pack; });
                if (hit == hits.end() || hit->pack->pack.style() == nullptr) continue;
                arena.reset();
                const auto tile = w.store().decode(*hit, zstd, decoder, arena, raw);
                if (!tile) continue;
                const sun::SunTile st = sun::make_tile(*tile, *hit->pack->pack.head(),
                                                       sun::region_of(*hit->pack->pack.style()), t.drawn->level, {});
                const sun::TileSamples& m = st.samples;
                const sun::TileBits& bits = *t.sun->now;
                // made at another level (the quays' samples after the crowns' may differ: their decks are the halo's)
                if (bits.crowns_from != m.crowns_first) continue;
                ++s.bits;
                // the records of the cells drawn (every one of a layer without cells)
                const auto drawn_of = [&](tiles::LayerId id) {
                    std::vector<std::uint8_t> in;
                    const tiles::Layer* l = tile->layer(id);
                    if (l == nullptr) return in;
                    in.assign(l->count, l->cell_first.size() < 2 ? 1 : 0);
                    for (std::size_t c = 0; c + 1 < l->cell_first.size() && c < 64; ++c) {
                        if (((t.cells >> c) & 1U) == 0) continue;
                        const auto [first, last] = l->cell(c);
                        for (std::uint32_t i = first; i < last && i < l->count; ++i) in[i] = 1;
                    }
                    return in;
                };
                const std::vector<std::uint8_t> buildings = drawn_of(tiles::LayerId::building);
                const std::vector<std::uint8_t> parts = drawn_of(tiles::LayerId::part);
                for (std::uint32_t i = 0; i < m.crowns_first; ++i) {
                    const std::uint32_t f = m.face[i];
                    if (f == sun::no_face || (m.nx[f] * light.x) + (m.ny[f] * light.y) + (m.nz[f] * light.z) <= 0) {
                        continue;
                    }
                    const std::vector<std::uint8_t>& in = m.source[i] == sun::Source::part ? parts : buildings;
                    if (m.owner[i] >= in.size() || in[m.owner[i]] == 0) continue;
                    ++s.facing;
                    if (!bits.bit(i)) ++s.shaded;
                }
            }
            std::string lines;
            for (const auto& [z, s] : by) {
                lines += std::format(
                    "\n  L{}: {} tiles drawn, {} with their bits; of their buildings' samples in the "
                    "cells drawn that face the sun {} of {} in a shadow ({:.1f}%)",
                    z, s.tiles, s.bits, s.shaded, s.facing,
                    s.facing > 0 ? 100.0 * static_cast<double>(s.shaded) / static_cast<double>(s.facing) : 0.0);
            }
            MESSAGE(std::format("shade at {:.0f} m:{}", d, lines));
        };
        // the places the heaps' plan gave a coarser level than their distance asks for (Cover::Placed::coarsened):
        // each one's distance from the eye, the tile drawing it, and the buildings of its L13 its L12 leaves out, with
        // the breadth of the largest (the square root of its footprint) and how many are over a pixel across on the S1
        // phone at that distance (its focal length of 1,407 dp)
        const auto coarsened_at = [&](double d) {
            if (map.world() == nullptr || map.world()->cover() == nullptr) return;
            scene::World& w = *map.world();
            constexpr double focal = 1407.0 * 2.625;
            tiles::Zstd zstd;
            tiles::TileDecoder decoder;
            Arena arena(std::size_t{4} << 20U, Growth::grows, "the pinch audit's coarsened places");
            std::vector<std::byte> raw;
            // the buildings of tile `k` of pack `pack` over place `place`: each one's footprint (m²) by its OSM id
            const auto over = [&](std::string_view pack, const tiles::TileKey& k, const tiles::TileKey& place) {
                std::map<std::int64_t, double> out;
                const std::vector<tiles::StoreHit> hits = w.store().find(k);
                const auto hit = std::ranges::find_if(
                    hits, [pack](const tiles::StoreHit& h) { return h.pack && h.pack->id == pack; });
                if (hit == hits.end()) return out;
                arena.reset();
                const auto tile = w.store().decode(*hit, zstd, decoder, arena, raw);
                if (!tile) return out;
                const tiles::Layer* l = tile->layer(tiles::LayerId::building);
                if (l == nullptr || l->cell_first.size() < 2) return out;
                const std::size_t cells = l->cell_first.size() - 1;
                const auto n = static_cast<std::uint8_t>(std::lround(std::sqrt(static_cast<double>(cells))));
                const std::uint64_t mask =
                    scene::cells_over(n, static_cast<std::uint32_t>(place.z - k.z), place.x, place.y);
                const tiles::Frame& frame = hit->pack->pack.head()->frame;
                for (std::size_t c = 0; c < cells && c < 64; ++c) {
                    if (((mask >> c) & 1U) == 0) continue;
                    const auto [first, last] = l->cell(c);
                    for (std::uint32_t i = first; i < last && i < l->count; ++i) {
                        const tiles::RingView r = l->ring(tiles::building::ring, i);
                        double a = 0.0;
                        for (std::size_t j = 0; j < r.size(); ++j) {
                            const std::size_t k2 = (j + 1) % r.size();
                            a += (frame.x(r.lon[j]) * frame.z(r.lat[k2])) - (frame.x(r.lon[k2]) * frame.z(r.lat[j]));
                        }
                        out[l->integer(tiles::building::id, i)] = std::abs(a) / 2.0;
                    }
                }
                return out;
            };
            std::string lines;
            for (const scene::Cover::Placed& p : w.cover()->placed()) {
                if (!p.coarsened) continue;
                const auto all = over(p.pack, tiles::TileKey(13, p.place.x >> 1U, p.place.y >> 1U), p.place);
                const auto kept = over(p.pack, tiles::TileKey(12, p.place.x >> 2U, p.place.y >> 2U), p.place);
                std::size_t left = 0;
                std::size_t seen = 0;
                double largest = 0.0;
                for (const auto& [id, area] : all) {
                    if (kept.contains(id)) continue;
                    ++left;
                    if (std::sqrt(area) * focal / p.d > 1.0) ++seen;
                    largest = std::max(largest, std::sqrt(area));
                }
                lines +=
                    std::format("\n  {}/{}/{} at {:.0f} m, drawn from {}/{}/{}: of its L13's {} buildings its L12 "
                                "keeps {} and leaves out {}, {} of them over a pixel across (the largest {:.0f} m, "
                                "{:.1f} px)",
                                p.place.z, p.place.x, p.place.y, p.d, p.tile.z, p.tile.x, p.tile.y, all.size(),
                                all.size() - left, left, seen, largest, largest * focal / p.d);
            }
            MESSAGE(std::format("places given a coarser level at {:.0f} m: {}{}", d, w.cover()->coarsened(), lines));
        };
        settle(from);
        said(std::format("at {:.0f} m", from));
        heaps_by_level(from);
        // each part of the pinch: its frames' stage F, those that drew no tile, those that left a window's place
        // within 12 km without a tile and the most such places a frame; each tile's builds (by when it was published)
        struct Part {
            std::string name;
            std::vector<double> stage_f;
            std::size_t frames = 0;
            std::size_t blank = 0;
            std::size_t holed = 0;
            std::size_t most_holes = 0;
            // its moving frames' drawn tiles (tile-frames) and those whose ground moved under a pixel since the frame
            // before (the same tile over the same cells), the levels' (L13 and coarser) first, then the windows'; their
            // fills; each level tile-frame's motion (device px)
            std::array<std::size_t, 2> moving{};
            std::array<std::size_t, 2> under{};
            std::array<std::size_t, 2> fills{};
            std::array<std::size_t, 2> fills_under{};
            std::vector<double> moved;
        };
        std::vector<Part> parts;
        std::map<std::pair<std::string, std::uint64_t>, std::set<double>> builds;
        scene::ResidencyStats before{};
        const int cycles = environment("ATLAS_PINCH_CYCLES").empty() || environment("ATLAS_PINCH_OUTWARD").empty()
                               ? 1
                               : std::max(1, std::stoi(environment("ATLAS_PINCH_CYCLES")));
        const auto track = [&](Part& part) {
            ++part.frames;
            if (const frame::FrameBuilder* b = map.builder()) part.stage_f.push_back(b->stage_f_ms());
            for (const GroundView& now : drawn_rest ? std::span<const GroundView>() : std::span(views_now)) {
                const auto was = std::ranges::find_if(
                    views_before, [&](const GroundView& v) { return v.ground == now.ground && v.cells == now.cells; });
                const double px = was != views_before.end() ? moved_px(*was, now, screen.density)
                                                            : std::numeric_limits<double>::infinity();
                const std::size_t k = now.z <= 13 ? 0 : 1;
                ++part.moving.at(k);
                part.fills.at(k) += now.ground->fills.size();
                if (px < 1.0) {
                    ++part.under.at(k);
                    part.fills_under.at(k) += now.ground->fills.size();
                }
                if (k == 0) part.moved.push_back(px);
            }
            if (map.world() == nullptr || map.world()->cover() == nullptr) return;
            const scene::Cover& cover = *map.world()->cover();
            if (cover.tiles().empty()) ++part.blank;
            if (cover.near_holes() > 0) ++part.holed;
            part.most_holes = std::max(part.most_holes, cover.near_holes());
            for (const std::shared_ptr<const scene::ResidentTile>& t : map.world()->residency().resident()) {
                builds[{t->pack, t->key.packed()}].insert(t->published);
            }
        };
        // ATLAS_PINCH_ARRIVE: ATLAS_PINCH_TILES' packs n a frame, nearest the target first (by their tiles' middles)
        if (!arrive.empty()) {
            const std::size_t per = std::max<std::size_t>(1, std::stoul(arrive));
            const std::vector<Listed> all = listed;
            std::vector<std::size_t> order;
            for (std::size_t i = tiles_first; i < tiles_end; ++i) order.push_back(i);
            const double cos_lat = pymath::cos(pymath::radians(lat));
            std::ranges::stable_sort(order, {}, [&all, lat, lon, cos_lat](std::size_t i) {
                const std::array<double, 4>& b = all[i].box; // south, west, north, east
                return pymath::hypot(((b[0] + b[2]) / 2 - lat) * 110540.0,
                                     ((b[1] + b[3]) / 2 - lon) * 111320.0 * cos_lat);
            });
            listed.erase(listed.begin() + static_cast<std::ptrdiff_t>(tiles_first), listed.end());
            std::vector<frame::MapPack> now(packs.begin(), packs.begin() + static_cast<std::ptrdiff_t>(tiles_first));
            const std::vector<frame::MapPack> after(packs.begin() + static_cast<std::ptrdiff_t>(tiles_end),
                                                    packs.end());
            std::vector<double> set_ms;
            double scanned_ms = 0;
            for (std::size_t k = 0; k < order.size(); k += per) {
                held = nullptr; // the list grows: what it named is named again
                for (std::size_t j = k; j < std::min(order.size(), k + per); ++j) {
                    listed.push_back(all[order[j]]);
                    now.push_back(packs[order[j]]);
                }
                std::vector<frame::MapPack> list = now;
                list.insert(list.end(), after.begin(), after.end());
                const auto at = std::chrono::steady_clock::now();
                const std::string answer = map.set_packs(list);
                set_ms.push_back(
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - at).count());
                // what it opened, and any it could not
                std::size_t opened = 0;
                std::string refused;
                {
                    std::stringstream lines(answer);
                    for (std::string line; std::getline(lines, line);) {
                        if (line.ends_with(" opened") || line.ends_with(" listed")) {
                            ++opened;
                        } else if (!line.ends_with(" kept")) {
                            refused += (refused.empty() ? "" : "; ") + line;
                        }
                    }
                }
                (void)draw(std::format("arrive {:3d}", k / per), from, true, true);
                scene::World* w = map.world();
                if (w == nullptr) continue;
                w->residency().wait_idle();
                w->pack_stage().wait_idle();
                if (w->sun() != nullptr) w->sun()->wait_idle();
                // the active pack's tallest solid at each of its zooms as a pack not seen before was scanned
                double scan = 0;
                if (const tiles::StorePack* a = w->active(); a != nullptr && a->pack.head() != nullptr) {
                    for (const std::uint8_t z : a->pack.head()->levels) {
                        const auto t0 = std::chrono::steady_clock::now();
                        const tiles::Result<double> maxh = sun::scene_maxh(a->pack, 0, z);
                        scan +=
                            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                        CHECK(maxh.has_value());
                    }
                }
                scanned_ms += scan;
                MESSAGE(std::format("arrive {:3d}: {} packs, set_packs {:.2f} ms opening {}{}, active {}, its tallest "
                                    "scanned whole in {:.1f} ms; {}",
                                    k / per, list.size(), set_ms.back(), opened,
                                    refused.empty() ? std::string() : " (refused: " + refused + ")",
                                    w->active() != nullptr ? w->active()->id : "-", scan, map.tiles_line()));
            }
            listed = all;
            held = nullptr;
            MESSAGE(std::format("arrived: {} packs in {} lists, set_packs median {:.2f} ms, most {:.2f}, all {:.1f}; "
                                "the active packs' tallest scanned whole in {:.1f} ms",
                                order.size(), set_ms.size(), median(set_ms),
                                set_ms.empty() ? 0.0 : *std::ranges::max_element(set_ms),
                                std::accumulate(set_ms.begin(), set_ms.end(), 0.0), scanned_ms));
        }
        for (int cycle = 1; cycle <= cycles; ++cycle) {
            parts.clear();
            builds.clear();
            before = map.world() != nullptr ? map.world()->residency().stats() : scene::ResidencyStats{};
            const std::string round = cycles > 1 ? std::format("pinch {}: ", cycle) : std::string();
            parts.push_back({.name = std::format("{}{:.0f} to {:.0f} m", round, from, to)});
            for (int i = 0; i <= steps; ++i) {
                const double t = static_cast<double>(i) / steps;
                const double d = from * pymath::strict::pow(to / from, t);
                (void)draw(std::format("in {:3d}", i), d, i == steps && finger == 0, true);
                track(parts.back());
            }
            said("in the pinch");
            if (finger > 0) {
                parts.push_back({.name = std::format("{}under a finger at {:.0f} m", round, to)});
                for (int i = 0; i < finger; ++i) {
                    if (ranks_cycle) rank_every = (i / 2) % 2 == 0;
                    (void)draw(std::format("finger {:2d}{}", i,
                                           !ranks_cycle ? ""
                                           : rank_every ? " every"
                                                        : " drawn"),
                               to, false, true);
                    track(parts.back());
                }
                if (ranks_cycle) rank_every = false;
                said(std::format("under a finger at {:.0f} m", to));
            }
            parts.push_back({.name = std::format("{}held at {:.0f} m", round, to)});
            for (int i = 0; i < 20; ++i) {
                (void)draw(std::format("held {:2d}", i), to, true, true);
                track(parts.back());
            }
            said(std::format("held at {:.0f} m", to));
            if (!environment("ATLAS_PINCH_OUTWARD").empty()) {
                parts.push_back({.name = std::format("{}{:.0f} to {:.0f} m", round, to, from)});
                for (int i = 0; i <= steps; ++i) {
                    const double t = static_cast<double>(i) / steps;
                    const double d = to * pymath::strict::pow(from / to, t);
                    (void)draw(std::format("out {:3d}", i), d, i == steps, true);
                    track(parts.back());
                }
            }
            {
                std::string lines;
                for (Part& part : parts) {
                    std::ranges::sort(part.stage_f);
                    const std::size_t n = part.stage_f.size();
                    const double p95 = n == 0 ? 0.0 : part.stage_f.at(std::min(n - 1, ((95 * n) + 99) / 100 - 1));
                    lines +=
                        std::format("\n  {}: {} frames, stage F median {:.1f} ms, p95 {:.1f}, most {:.1f}; {} drew no "
                                    "tile; {} left a window's place within 12 km without a tile, {} at most",
                                    part.name, part.frames, median(part.stage_f), p95,
                                    n == 0 ? 0.0 : part.stage_f.back(), part.blank, part.holed, part.most_holes);
                    if (part.moving[0] + part.moving[1] > 0) {
                        lines += std::format("; moving, the tiles whose ground moved under a pixel since the frame "
                                             "before: the levels' {} of {} ({} of {} fills, a level tile's motion "
                                             "median {:.1f} px), the windows' {} of {} ({} of {} fills)",
                                             part.under[0], part.moving[0], part.fills_under[0], part.fills[0],
                                             median(part.moved), part.under[1], part.moving[1], part.fills_under[1],
                                             part.fills[1]);
                    }
                }
                const scene::ResidencyStats after =
                    map.world() != nullptr ? map.world()->residency().stats() : scene::ResidencyStats{};
                std::size_t again = 0;
                std::size_t most = 0;
                std::string keys;
                for (const auto& [k, times] : builds) {
                    most = std::max(most, times.size());
                    if (times.size() < 2) continue;
                    ++again;
                    const tiles::TileKey key = tiles::TileKey::unpack(k.second);
                    if (keys.size() < 2000) keys += std::format(" {}/{}/{}x{}", key.z, key.x, key.y, times.size());
                }
                MESSAGE(
                    std::format("the pinch:{}\n  {} tiles built, {} builds that found no room, {} cancelled; {} of {} "
                                "tiles built more than once, at most {} times:{}",
                                lines, after.built - before.built, after.failed - before.failed,
                                after.cancelled - before.cancelled, again, builds.size(), most, keys));
            }
            // between the pinches, at rest at the start: the frame complete, no tile waiting for room
            if (cycle < cycles) {
                settle(from);
                const scene::Cover* cover = map.world() != nullptr ? map.world()->cover() : nullptr;
                MESSAGE(std::format("back at rest at {:.0f} m after pinch {}: complete {}, missing {}, waiting {}",
                                    from, cycle, map.complete(), cover != nullptr ? cover->missing() : 0,
                                    map.world() != nullptr ? map.world()->residency().stats().waiting : 0));
                heaps_by_level(from);
            }
        }
        for (const double d : rests) {
            settle(d);
            said(std::format("at rest at {:.0f} m", d));
            if (const frame::FrameBuilder* b = map.builder(); b != nullptr) {
                MESSAGE(std::format("passes at {:.0f} m (rest, complete {}):\n{}", d, map.complete(), pass_counts(*b)));
            }
            // what the GPU's cull kept of the buildings' triangles, those drawn from shape records and the records'
            // bytes (passes/Kept.cpp), the frame done
            if (const passes::Buildings* p = buildings(); p != nullptr) {
                started->device->wait_idle();
                const passes::Buildings::KeptCounts k = p->kept_counts();
                MESSAGE(std::format("kept at {:.0f} m: walls {} of {}, near cells {} of {}, roofs {} of {} triangles; "
                                    "from shape records {}, {} and {}; {:.2f} MiB of records written and read, their "
                                    "buffers {:.2f} MiB",
                                    d, k.kept[0], k.submitted[0], k.kept[1], k.submitted[1], k.kept[2], k.submitted[2],
                                    k.shaped[0], k.shaped[1], k.shaped[2],
                                    static_cast<double>(k.shape_bytes) / (1 << 20),
                                    static_cast<double>(k.shape_memory) / (1 << 20)));
            }
            // the frame cells' levels' tiles drawn (what a phone takes from the country's tiles for this view)
            if (map.world() != nullptr && map.world()->cover() != nullptr) {
                std::map<std::tuple<std::uint8_t, std::uint32_t, std::uint32_t>, std::size_t> levels;
                for (const scene::CoverTile& t : map.world()->cover()->tiles()) {
                    const tiles::TileKey& k = t.drawn->key;
                    if (k.z == 12 || k.z == 13) ++levels[{k.z, k.x, k.y}];
                }
                std::string keys;
                for (const auto& [k, n] : levels) {
                    keys += std::format(" {}-{}-{}", std::get<0>(k), std::get<1>(k), std::get<2>(k));
                }
                MESSAGE(std::format("levels drawn at {:.0f} m: {} tiles:{}", d, levels.size(), keys));
            }
            heaps_by_level(d);
            shade_by_level(d);
            coarsened_at(d);
            // ATLAS_PINCH_STILL: that many frames more at rest, each one logged (stage F's spread at the view)
            if (const std::string still = environment("ATLAS_PINCH_STILL"); !still.empty()) {
                int count = 0;
                std::from_chars(still.data(), still.data() + still.size(), count);
                // (ATLAS_PINCH_SHAPES=cycle: without the walls and roofs, decided at each point, from records, two
                // frames each, so that each frame from records follows one decided at each point in its slot; with
                // cycle-alone the buildings pass draws alone, beside the composite)
                constexpr std::array<const char*, 3> modes{"bare", "points", "records"};
                if (const frame::FrameBuilder* b = map.builder(); shapes_alone && b != nullptr) {
                    std::uint64_t alone = 0;
                    for (std::size_t i = 0; i < b->counters().size(); ++i) {
                        const std::string_view name = b->counters()[i].pass();
                        if (name == "buildings" || name == "composite") alone |= std::uint64_t{1} << i;
                    }
                    map.set_passes(alone);
                }
                std::vector<std::uint64_t> still_frames;
                for (int k = 0; k < count; ++k) {
                    const std::size_t mode = shapes_cycle ? static_cast<std::size_t>(k / 2) % modes.size() : 2;
                    if (shapes_cycle) most_shape_chunks = mode == 1 ? std::optional<std::uint32_t>(0) : std::nullopt;
                    const std::uint64_t bare = mode == 0 ? style::camera_part::walls | style::camera_part::roofs : 0U;
                    if (ranks_cycle) rank_every = (k / 2) % 2 == 0;
                    if (mask_cycle) mask_always = (k / 2) % 2 == 0;
                    const std::string tag =
                        shapes_cycle  ? std::format("still {:3d} {}", k, modes.at(mode))
                        : ranks_cycle ? std::format("still {:3d} {}", k, rank_every ? "every" : "drawn")
                        : mask_cycle  ? std::format("still {:3d} {}", k, mask_always ? "made" : "kept")
                                      : std::format("still {:3d}", k);
                    still_frames.push_back(draw(tag, d, true, true, bare).record.frame);
                }
                if (ranks_cycle) rank_every = false;
                if (shapes_cycle) most_shape_chunks = std::nullopt;
                if (shapes_alone) map.set_passes(~std::uint64_t{0});
                mask_always = mask_every;
                // the still frames' GPU numbers come with later frames: a few more at rest, until each frame has its
                // own
                const auto all_read = [&] {
                    return std::ranges::all_of(still_frames, [&](std::uint64_t f) { return gpu_of.contains(f); });
                };
                for (int k = 0; k < 4 && !all_read(); ++k) (void)draw(std::format("still +{}", k + 1), d, true, true);
                // the still frames summed up by their soft shadows' mask (made, kept, off): each group's frames and the
                // medians of its fragments, its GPU time, its stage F and its dispatches
                {
                    std::map<std::string, std::array<std::vector<double>, 4>> groups;
                    std::size_t unread = 0;
                    for (const std::uint64_t f : still_frames) {
                        const auto lf = logged.find(f);
                        const auto gf = gpu_of.find(f);
                        if (lf == logged.end() || gf == gpu_of.end()) {
                            ++unread;
                            continue;
                        }
                        std::array<std::vector<double>, 4>& v = groups[lf->second.mask];
                        v[0].push_back(gf->second.second);
                        v[1].push_back(gf->second.first);
                        v[2].push_back(lf->second.stage_f);
                        v[3].push_back(static_cast<double>(lf->second.dispatches));
                    }
                    std::string line;
                    for (const auto& [state, v] : groups) {
                        line +=
                            std::format("{}{} {} frames, {:.0f}k fragments, gpu {:.0f} ms, stage F {:.1f} ms, {:.0f} "
                                        "dispatches",
                                        line.empty() ? "" : "; ", state, v[0].size(), median(v[0]), median(v[1]),
                                        median(v[2]), median(v[3]));
                    }
                    if (groups.contains("made") && groups.contains("kept")) {
                        const double made = median(groups.at("made")[0]);
                        const double keeps = median(groups.at("kept")[0]);
                        if (made > 0.0) {
                            line += std::format("; a frame that keeps its mask shades {:.0f}k fragments fewer than one "
                                                "that makes it, {:.1f} % of its runs",
                                                made - keeps, 100.0 * (made - keeps) / made);
                        }
                    }
                    MESSAGE(std::format("still at {:.0f} m by the soft shadows' mask (medians): {}{}", d,
                                        line.empty() ? std::string("no frame") : line,
                                        unread > 0 ? std::format("; {} frames' GPU numbers not read", unread)
                                                   : std::string()));
                }
            }
            if (!environment("ATLAS_PINCH_COST").empty()) {
                const frame::FrameBuilder* b = map.builder();
                REQUIRE(b != nullptr);
                REQUIRE(map.world() != nullptr);
                const std::string kinds = drawn_kinds(*b, *map.world()->items());
                // the passes that drew this frame (the composite stays: it makes the picture)
                std::vector<std::pair<std::string, std::size_t>> drew;
                for (std::size_t i = 0; i < b->counters().size(); ++i) {
                    const frame::Count& c = b->counters()[i].total();
                    const std::string_view name = b->counters()[i].pass();
                    if (name != "composite" && c.draws + c.dispatches > 0) drew.emplace_back(name, i);
                }
                // the median of three frames' GPU time and fragments, after three (the GPU's are an earlier frame's)
                const auto cost = [&](std::uint64_t passes, std::uint64_t off) {
                    map.set_passes(passes);
                    std::vector<double> ms;
                    std::vector<double> fragments;
                    for (int k = 0; k < 6; ++k) {
                        const standin::Drawn f = draw("cost", d, true, false, off);
                        if (k < 3) continue;
                        ms.push_back(static_cast<double>(f.record.gpu_ms));
                        fragments.push_back(f.record.fragments_k);
                    }
                    map.set_passes(~std::uint64_t{0});
                    return std::pair{median(ms), median(fragments)};
                };
                const auto [all_ms, all_fragments] = cost(~std::uint64_t{0}, 0U);
                std::string lines =
                    std::format("  every pass: gpu {:.0f} ms, {:.0f}k fragments\n", all_ms, all_fragments);
                std::uint64_t composite = 0;
                for (std::size_t i = 0; i < b->counters().size(); ++i) {
                    if (b->counters()[i].pass() == "composite") composite |= std::uint64_t{1} << i;
                }
                for (const auto& [name, i] : drew) {
                    const auto [alone_ms, alone_fragments] = cost(composite | (std::uint64_t{1} << i), 0U);
                    const auto [ms, fragments] = cost(~(std::uint64_t{1} << i), 0U);
                    lines += std::format("  {:<12} alone gpu {:6.0f} ms {:7.0f}k fragments; saves {:6.0f} ms {:7.0f}k "
                                         "(without it: {:.0f} ms, {:.0f}k)\n",
                                         name, alone_ms, alone_fragments, all_ms - ms, all_fragments - fragments, ms,
                                         fragments);
                }
                const auto [nothing_ms, nothing_fragments] = cost(composite, 0U);
                lines += std::format("  {:<12} alone gpu {:6.0f} ms {:7.0f}k fragments\n", "composite", nothing_ms,
                                     nothing_fragments);
                const auto [no_facades_ms, no_facades_fragments] =
                    cost(~std::uint64_t{0}, style::camera_part::facade_detail);
                lines += std::format("  {:<12} saves {:6.0f} ms {:7.0f}k (without it: {:.0f} ms, {:.0f}k)\n", "facades",
                                     all_ms - no_facades_ms, all_fragments - no_facades_fragments, no_facades_ms,
                                     no_facades_fragments);
                for (int k = 0; k < 4; ++k) (void)draw("rest", d, true, k == 3);
                MESSAGE(std::format("cost at {:.0f} m: {}\n{}", d, kinds, lines));
            }
            auto pixels = kept->kept->read(kept->kept->latest());
            REQUIRE_MESSAGE(pixels.has_value(), pixels.error().text());
            CHECK(gpu::write_ppm(*pixels, (fs::path(out) / std::format("rest_{:.0f}.ppm", d)).string()));
            // ATLAS_PINCH_PARTS: each part the phone's switches leave out, alone, its frame's draws, triangles and
            // fragments (the GPU's counts are an earlier frame's: the fourth frame's line is the part's)
            if (!environment("ATLAS_PINCH_PARTS").empty()) {
                namespace part = style::camera_part;
                for (const auto& [name, off] :
                     {std::pair{"trees", part::trees}, std::pair{"shadows", part::building_shadows},
                      std::pair{"cloud shadows", part::cloud_shadows}, std::pair{"water light", part::water_light},
                      std::pair{"facade detail", part::facade_detail}}) {
                    for (int k = 0; k < 4; ++k) (void)draw(std::format("without {}", name), d, true, k == 3, off);
                }
                for (int k = 0; k < 4; ++k) (void)draw("with every part", d, true, k == 3);
            }
        }
        // ATLAS_PINCH_PAN: at each of its distances, the frame settled at rest, then the map panned across the screen
        // (the target moved to the bearing's right) by ATLAS_PINCH_PAN_STEP px a frame at the target (0.5) over
        // ATLAS_PINCH_PAN_FRAMES moving frames (12), and at rest again where the pan ended, each frame written as
        // pan_<d>_<k>.ppm (rest and end the two at rest), to compare frame after frame what a slow pan moves under
        // a pixel; ATLAS_PINCH_PAN_KEEP=0 writes none (a long pan's frames, each logged: stage F, the tiles built
        // and the places left without a tile as the map moves on)
        const bool keep_frames = environment("ATLAS_PINCH_PAN_KEEP") != "0";
        const bool pan_rest = environment("ATLAS_PINCH_PAN_REST") == "1";
        for (const double d : numbers(environment("ATLAS_PINCH_PAN"))) {
            const double step =
                environment("ATLAS_PINCH_PAN_STEP").empty() ? 0.5 : std::stod(environment("ATLAS_PINCH_PAN_STEP"));
            const int frames =
                environment("ATLAS_PINCH_PAN_FRAMES").empty() ? 12 : std::stoi(environment("ATLAS_PINCH_PAN_FRAMES"));
            const double focal = 1407.0 * screen.density; // the camera's focal length, px
            const auto write = [&](const std::string& name) {
                if (!keep_frames) return;
                auto pixels = kept->kept->read(kept->kept->latest());
                REQUIRE_MESSAGE(pixels.has_value(), pixels.error().text());
                CHECK(gpu::write_ppm(*pixels, (fs::path(out) / std::format("pan_{:.0f}_{}.ppm", d, name)).string()));
            };
            moved_east = 0.0;
            moved_north = 0.0;
            settle(d);
            write("rest");
            // what the pan cost: its frames' stage F, the tiles built meanwhile and each pass's stage T for them
            REQUIRE(map.world() != nullptr);
            const scene::Residency& residency = map.world()->residency();
            const std::vector<std::pair<double, std::uint64_t>> times0 = residency.pass_times();
            const scene::ResidencyStats stats0 = residency.stats();
            // and the sun's work over it, its workers left to finish after it, with the process's CPU time
            scene::SunGlobals* pan_sun = map.world()->sun();
            const scene::SunStats sun0 = pan_sun != nullptr ? pan_sun->stats() : scene::SunStats{};
            const double cpu0 = process_cpu_seconds();
            std::vector<double> stage_f;
            std::size_t holed = 0;
            for (int k = 1; k <= frames; ++k) {
                const double s = k * step * d / focal;
                moved_east = s * pymath::strict::cos(pymath::radians(bearing));
                moved_north = -s * pymath::strict::sin(pymath::radians(bearing));
                (void)draw(std::format("pan {:2d}", k), d, pan_rest, true);
                if (const frame::FrameBuilder* b = map.builder()) stage_f.push_back(b->stage_f_ms());
                if (map.world()->cover() != nullptr && map.world()->cover()->holes() > 0) ++holed;
                write(std::format("{:02d}", k));
            }
            {
                const std::vector<std::pair<double, std::uint64_t>> times1 = residency.pass_times();
                const scene::ResidencyStats stats1 = residency.stats();
                std::ranges::sort(stage_f);
                const std::size_t n = stage_f.size();
                const double p95 = n == 0 ? 0.0 : stage_f.at(std::min(n - 1, ((95 * n) + 99) / 100 - 1));
                const std::uint64_t built = stats1.built - stats0.built;
                std::string by;
                double total = 0.0;
                for (std::size_t i = 0; i < times1.size() && i < times0.size(); ++i) {
                    const double ms = times1[i].first - times0[i].first;
                    total += ms;
                    if (ms < 0.05) continue;
                    const frame::FrameBuilder* b = map.builder();
                    const std::string name = i == 0 ? std::string("decode")
                                             : b != nullptr && i - 1 < b->passes().size()
                                                 ? std::string(b->passes()[i - 1]->name())
                                                 : std::format("pass {}", i - 1);
                    by += std::format(", {} {:.0f} ms ({:.1f} a tile)", name, ms,
                                      built > 0 ? ms / static_cast<double>(built) : 0.0);
                }
                MESSAGE(std::format("pan at {:.0f} m: {} frames, stage F median {:.1f} ms, p95 {:.1f}, most {:.1f}; "
                                    "{} frames with a hole; {} tiles built ({} found no room, {} cancelled), the "
                                    "workers' stage T {:.0f} ms{}",
                                    d, n, median(stage_f), p95, n == 0 ? 0.0 : stage_f.back(), holed, built,
                                    stats1.failed - stats0.failed, stats1.cancelled - stats0.cancelled, total, by));
            }
            {
                if (pan_sun != nullptr) pan_sun->wait_idle();
                const scene::SunStats sun1 = pan_sun != nullptr ? pan_sun->stats() : scene::SunStats{};
                MESSAGE(std::format(
                    "pan at {:.0f} m, the sun {}: {} scenes built in {:.0f} ms ({} kept as built with tiles made "
                    "whole, "
                    "{:.0f} ms), their tiles' parts {} taken from the scene before and {} made ({} of those made "
                    "again), "
                    "{} runs in {:.0f} ms over {} tiles, the tallest solids {:.0f} ms ({} tiles decoded); the "
                    "process's "
                    "CPU {:.1f} s over the pan and the sun's work after it",
                    d, sun_whole ? "with every scene built whole" : "with its parts kept", sun1.scenes - sun0.scenes,
                    sun1.scenes_ms - sun0.scenes_ms, sun1.wholes - sun0.wholes, sun1.wholes_ms - sun0.wholes_ms,
                    sun1.parts_kept - sun0.parts_kept, sun1.parts_made - sun0.parts_made,
                    sun1.parts_remade - sun0.parts_remade, sun1.runs - sun0.runs, sun1.runs_ms - sun0.runs_ms,
                    sun1.run_tiles - sun0.run_tiles, sun1.maxh_ms - sun0.maxh_ms, sun1.maxh_tiles - sun0.maxh_tiles,
                    process_cpu_seconds() - cpu0));
            }
            (void)draw("pan end", d, true, true);
            write("end");
            moved_east = 0.0;
            moved_north = 0.0;
        }
    }
    std::error_code ec;
    fs::remove_all(guard, ec);
}

#endif
