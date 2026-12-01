// The sun's bits in set 1 (scene/SunGlobals.hpp).
#include "scene/SunGlobals.hpp"

#include "base/arena.hpp"
#include "base/log.hpp"
#include "base/pymath/PyMath.hpp"
#include "base/trace.hpp"
#include "frame/FrameBuilder.hpp"
#include "scene/Cells.hpp"
#include "style/CameraState.hpp"
#include "tiles/Error.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>

#if defined(__ANDROID__)
#include <pthread.h>
#include <sys/resource.h>
#endif

namespace atlas::scene {

namespace {

/// The first texels per half of the buffer (8 bytes each): grown by doubling.
constexpr std::size_t first_capacity = 16'384;

/// Bytes of a texel (R32G32_UINT).
constexpr std::size_t texel_bytes = 8;

[[nodiscard]] double ms_since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

} // namespace

gpu::Result<std::unique_ptr<SunGlobals>> SunGlobals::create(const gpu::Device& device, const tiles::Store& store,
                                                            const Residency& residency, SunOptions options,
                                                            std::function<double()> clock) {
    std::unique_ptr<SunGlobals> s( // NOLINT(cppcoreguidelines-owning-memory): the constructor is private
        new SunGlobals(device, store, residency, std::move(options), std::move(clock)));
    return s;
}

SunGlobals::SunGlobals(const gpu::Device& device, const tiles::Store& store, const Residency& residency,
                       SunOptions options, std::function<double()> clock)
    : device_(device), store_(store), residency_(residency), options_(std::move(options)), clock_(std::move(clock)) {
    if (!options_.cache_dir.empty()) {
        cache_ = std::make_unique<sun::DiskCache>(options_.cache_dir, options_.cache_budget);
    }
    // Every lane's worker may run on the sun's threads: the active pack's lane asks for all of them, the others, less
    // urgent, for half as many (ask), so the threads follow the role as it moves between the lanes.
    const unsigned threads = std::max(1U, options_.threads);
    for (Lane& lane : lanes_) {
        lane.worker = std::make_unique<sun::Worker>(lane.bits, threads, cache_.get(), [this] { return now(); });
    }
    thread_ = std::jthread([this](const std::stop_token& stop) { work(stop); });
}

SunGlobals::~SunGlobals() { stop(); }

void SunGlobals::stop() {
    thread_ = {};                            // the builder stops first: it asks the workers
    for (Lane& l : lanes_) l.worker.reset(); // then the workers, which publish into the bits
}

double SunGlobals::now() const {
    if (clock_) return clock_();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - started_).count();
}

void SunGlobals::prepare(const frame::FrameState& state, const std::shared_ptr<const tiles::StorePack>& pack,
                         std::uint8_t level, Cover& cover, const std::shared_ptr<const tiles::StorePack>& coarser,
                         std::uint8_t coarser_level,
                         std::span<const std::shared_ptr<const tiles::StorePack>> neighbours,
                         std::span<const std::uint8_t> neighbour_levels) {
    // Old buffers go once the frames that read them have finished.
    std::erase_if(retired_, [&](const auto& r) { return state.number >= r.second + gpu::Frames::in_flight; });
    texels_.clear();
    fading_ = false;
    const std::span<CoverTile> drawn = cover.with_under();
    for (CoverTile& c : drawn) {
        c.sun.reset();
        c.sun_base = no_sun;
        c.sun_weight = 1.0F;
    }
    // The sun left out, or every part that reads its bits (ENGINE.md's parts): no lane works, every tile is drawn
    // without bits; drawn again, each pack drawn takes a lane as a new one does.
    if (const bool on = style::camera_part::sun_works(state.camera.parts); on != on_.load()) {
        on_.store(on);
        if (!on) rest();
    }
    if (!on_.load()) {
        last_texels_ = 0;
        return;
    }
    if (!state.view) return;
    // The frame the view's eye is in: the active pack's, which the world draws in.
    const std::optional<view::GroundFrame> eye_frame =
        pack && pack->pack.head() != nullptr ? std::optional(view::frame_of(pack->pack.head()->frame)) : std::nullopt;
    // The packs drawn, each in the lane that holds it already: the neighbours' order changes as the camera moves, and
    // the active pack and a neighbour swap roles as it crosses a frame cell's edge, and neither costs a lane its bits
    // (the role moves, not the bits). A pack new to the frame takes a lane no pack drawn holds, an empty one first.
    struct Want {
        std::shared_ptr<const tiles::StorePack> pack;
        std::uint8_t level = 0;
        LaneOf role = LaneOf::neighbour;
    };
    std::array<Want, 2 + sun_neighbours> wants{};
    wants[0] = {.pack = pack, .level = level, .role = LaneOf::active};
    wants[1] = {.pack = coarser, .level = coarser_level, .role = LaneOf::coarser};
    for (std::size_t i = 0; i < sun_neighbours && i < neighbours.size(); ++i) {
        wants.at(2 + i) = {.pack = neighbours[i],
                           .level = i < neighbour_levels.size() ? neighbour_levels[i] : std::uint8_t{0},
                           .role = LaneOf::neighbour};
    }
    // a frame cell holding its levels alone (a far cell, none of its places' own tiles on the phone) has no lane: its
    // levels' tiles are lit by their facing alone (geometry::build_buildings)
    const auto usable = [](const std::shared_ptr<const tiles::StorePack>& p) {
        return p && p->pack.is_render() && p->pack.head() != nullptr && !p->pack.head()->levels.empty() &&
               !tiles::Store::derived(p->pack.head()->levels[0]);
    };
    std::array<std::optional<std::size_t>, 2 + sun_neighbours> lane_of{}; // per want
    std::array<bool, 2 + sun_neighbours> held{};                          // per lane
    for (std::size_t w = 0; w < wants.size(); ++w) {
        if (!usable(wants.at(w).pack)) continue;
        for (std::size_t k = 0; k < lanes_.size(); ++k) {
            if (!held.at(k) && lanes_.at(k).pack_id == wants.at(w).pack->id) {
                lane_of.at(w) = k;
                held.at(k) = true;
                break;
            }
        }
    }
    for (std::size_t w = 0; w < wants.size(); ++w) {
        if (!usable(wants.at(w).pack) || lane_of.at(w)) continue;
        std::optional<std::size_t> spare;
        for (std::size_t k = 0; k < lanes_.size(); ++k) {
            if (held.at(k)) continue;
            if (!spare || (!lanes_.at(*spare).pack_id.empty() && lanes_.at(k).pack_id.empty())) spare = k;
        }
        if (!spare) break;
        lane_of.at(w) = spare;
        held.at(*spare) = true;
    }
    if (lane_of[0]) active_lane_.store(*lane_of[0]);
    // Each lane's pack, role and level this frame, and its resident tiles at the pack's finest zoom (one look over the
    // residency for every lane).
    std::array<LaneInputs, 2 + sun_neighbours> in{};
    for (std::size_t w = 0; w < wants.size(); ++w) {
        if (!lane_of.at(w)) continue;
        LaneInputs& li = in.at(*lane_of.at(w));
        li.pack = wants.at(w).pack;
        li.role = wants.at(w).role;
        li.level = wants.at(w).level;
    }
    for (const std::shared_ptr<const ResidentTile>& r : residency_.resident()) {
        for (LaneInputs& li : in) {
            if (!li.pack || r->pack != li.pack->id || r->key.z != li.pack->pack.head()->levels[0]) continue;
            li.wanted.push_back(r->key.packed());
            li.levels.emplace_back(r->key.packed(), r->level);
            break;
        }
    }
    for (LaneInputs& li : in) {
        std::ranges::sort(li.wanted);
        std::ranges::sort(li.levels);
    }
    // The other packs' solids each lane's scene holds, worked out again only where a lane's pack, role, level or
    // resident tiles changed.
    if (in != others_from_) {
        const auto started = std::chrono::steady_clock::now();
        for (std::size_t k = 0; k < lanes_.size(); ++k) lanes_.at(k).others = others_of(k, in);
        others_from_ = in;
        others_ms_ = ms_since(started);
    }
    for (std::size_t k = 0; k < lanes_.size(); ++k) {
        if (in.at(k).pack) lanes_.at(k).role = in.at(k).role;
        prepare_lane(lanes_.at(k), state, in.at(k), levels_of(in.at(k), cover), drawn, eye_frame);
    }

    // Every drawn tile's bits, its own pack's lane's: on the CPU, and its texels in the frame slot's half of the
    // buffer. A tile drawn before its first bits is drawn by day, and its first bits cross-fade from by day from their
    // publication (FirstLight; every entry of a tile the same).
    const double t = now();
#if defined(ATLAS_TESTS)
    const bool holding = held_.load(std::memory_order_relaxed);
#endif
    ++prepared_;
    std::vector<std::uint32_t> local(drawn.size(), no_sun);
    for (std::size_t i = 0; i < drawn.size(); ++i) {
        CoverTile& c = drawn[i];
        Lane* lane = nullptr;
        for (Lane& l : lanes_) {
            if (!l.pack_id.empty() && c.drawn->pack == l.pack_id &&
                (c.drawn->key.z == l.fine || tiles::Store::derived(c.drawn->key.z))) {
                lane = &l;
            }
        }
        if (lane == nullptr) continue; // a stand-in ancestor, or a pack without a lane: not in a scene
#if defined(ATLAS_TESTS)
        std::optional<sun::TileView> view = holding ? std::nullopt : lane->bits.view(c.drawn->key, t);
#else
        std::optional<sun::TileView> view = lane->bits.view(c.drawn->key, t);
#endif
        const std::uint64_t key = c.drawn->key.packed();
        if (!view) {
            // by day until its bits come; bits lost mid-fade (the sun off, a hold) fade in anew from their return
            FirstLight& f = lane->first_light[key];
            f.seen = prepared_;
            f.day.reset();
            continue;
        }
        if (const auto light = lane->first_light.find(key); light != lane->first_light.end()) {
            FirstLight& f = light->second;
            if (!f.day || f.day->count != view->now->count) {
                if (!f.day) {
                    f.since = view->came;
#if defined(ATLAS_TESTS)
                    f.since = std::max(f.since, released_.load(std::memory_order_relaxed)); // a hold's end, if later
#endif
                }
                f.day = std::make_shared<const sun::TileBits>(sun::by_day(*view->now));
            }
            const double w = sun::fade_weight(f.since, t);
            if (w < 1.0) {
                f.seen = prepared_;
                view = sun::TileView{.now = view->now, .before = f.day, .weight = w, .came = view->came};
            } else {
                lane->first_light.erase(light);
            }
        }
        c.sun = std::move(view);
        local[i] = static_cast<std::uint32_t>(texels_.size() / 2);
        sun::texels_of(*c.sun, texels_);
        c.sun_weight = static_cast<float>(c.sun->weight);
        if (c.sun->weight < 1.0) fading_ = true;
    }
    // a tile the frame did not draw loses its mark, as the cover forgets its fade: drawn again, it fades in anew
    for (Lane& l : lanes_) {
        std::erase_if(l.first_light, [this](const auto& f) { return f.second.seen != prepared_; });
    }
    const std::size_t needed = texels_.size() / 2;
    last_texels_ = needed;
    if (needed == 0) return;
    if (needed > capacity_) {
        const std::size_t capacity = std::max({needed, 2 * capacity_, first_capacity});
        auto made = device_.memory().buffer(static_cast<vk::DeviceSize>(capacity) * 2 * texel_bytes,
                                            vk::BufferUsageFlagBits::eStorageBuffer, gpu::MemoryUse::upload);
        if (!made) {
            log::warn("vk sun: no buffer for {} texels: {}", capacity, made.error().text());
            for (CoverTile& c : drawn) c.sun_base = no_sun;
            return;
        }
        if (buffer_) retired_.emplace_back(std::move(buffer_), state.number);
        buffer_ = std::move(*made);
        capacity_ = capacity;
    }
    const std::size_t half = (state.slot % 2) * capacity_;
    for (std::size_t i = 0; i < drawn.size(); ++i) {
        if (local[i] != no_sun) drawn[i].sun_base = static_cast<std::uint32_t>(half + local[i]);
    }
    const std::span<std::byte> bytes = buffer_.bytes();
    std::memcpy(bytes.data() + (half * texel_bytes), texels_.data(), texels_.size() * sizeof(std::uint32_t));
    buffer_.flush();
}

void SunGlobals::rest() {
    // The builder's scene under way and its asking dropped (epoch_), every lane's request and scene let go of.
    {
        const std::scoped_lock lock(mutex_);
        ++epoch_;
        for (Lane& l : lanes_) {
            l.next.reset();
            l.scene.reset();
            l.parts = {}; // its tiles' parts go with its scene
        }
    }
    for (Lane& l : lanes_) {
        l.worker->cancel(); // then no bits of its run come
        l.bits.clear();
        l.pack_id.clear();
        l.role = LaneOf::neighbour;
        l.fine = 0;
        l.asked.clear();
        l.wanted.clear();
        l.levels = {};
        l.held.clear();
        l.first_light.clear(); // the by-day copies of tiles mid-fade, which prepare leaves alone while the sun is out
        l.others.clear();
        l.asked_others.clear();
        l.level = 0;
        l.bucket = 0;
        l.have_bucket = false;
    }
    others_from_ = {};
    idle_.notify_all();
}

void SunGlobals::prepare_lane(Lane& lane, const frame::FrameState& state, const LaneInputs& in,
                              const LaneLevels& levels, std::span<const CoverTile> drawn,
                              const std::optional<view::GroundFrame>& eye_frame) {
    const std::shared_ptr<const tiles::StorePack>& pack = in.pack;
    const std::string id = pack ? pack->id : std::string();
    if (id != lane.pack_id) {
        // Another pack, or none: its own tiles from now on.
        for (const Asked& t : lane.asked) lane.bits.forget(tiles::TileKey::unpack(t.key));
        for (const auto& t : lane.held) lane.bits.forget(tiles::TileKey::unpack(t.first));
        lane.asked.clear();
        lane.held.clear();
        lane.first_light.clear();
        lane.wanted.clear();
        lane.levels = {};
        lane.asked_others.clear();
        lane.have_bucket = false;
        lane.pack_id = id;
    }
    if (!pack || !state.view) return;
    lane.fine = pack->pack.head()->levels[0];

    // The scene: the resident tiles of the finest zoom at their own levels and their halo at the cover's, but the
    // windows whose places the levels' tiles take; the coarse level's tiles drawn, each with the cells it takes; and
    // the other packs' solids near them.
    const sun::Bucket bucket = sun::bucket_of(state.theme);
    bool scene_changed = false;
    bool wanted_more = false; // a tile resident that was not
    if (in.wanted != lane.wanted || in.level != lane.level || levels != lane.levels) {
        using Level = std::pair<std::uint64_t, std::uint8_t>;
        std::vector<Asked> asked;
        for (const tiles::TileKey& k : residency_.sun_tiles(pack->id)) {
            if (std::ranges::binary_search(levels.taken, k.packed())) continue;
            const auto it = std::ranges::lower_bound(in.levels, k.packed(), {}, &Level::first);
            const bool resident = it != in.levels.end() && it->first == k.packed();
            asked.push_back({.key = k.packed(), .level = resident ? it->second : in.level});
        }
        asked.insert(asked.end(), levels.tiles.begin(), levels.tiles.end());
        std::ranges::sort(asked);
        // A tile that left the scene keeps the bits of its samples while it is resident at the level they were made at
        // (a window whose place a level's tile draws, a level's tile no longer drawn: either may draw again); one made
        // at another level, or gone, loses them.
        const auto resident_at = [&](std::uint64_t key, std::uint8_t level) {
            const std::vector<Level>& list = tiles::TileKey::unpack(key).z == lane.fine ? in.levels : levels.resident;
            const auto it = std::ranges::lower_bound(list, key, {}, &Level::first);
            return it != list.end() && it->first == key && it->second == level;
        };
        std::vector<Level> held;
        const auto keep_or_forget = [&](std::uint64_t key, std::uint8_t level) {
            const auto it = std::ranges::lower_bound(asked, key, {}, &Asked::key);
            if (it != asked.end() && it->key == key) {
                if (it->level != level) lane.bits.forget(tiles::TileKey::unpack(key));
            } else if (resident_at(key, level)) {
                held.emplace_back(key, level);
            } else {
                lane.bits.forget(tiles::TileKey::unpack(key));
            }
        };
        for (const Asked& old : lane.asked) keep_or_forget(old.key, old.level);
        for (const auto& [key, level] : lane.held) keep_or_forget(key, level);
        std::ranges::sort(held);
        scene_changed = asked != lane.asked;
        // A tile of the halo resident now at the level the scene took it at leaves the scene as it was, but its bits
        // are wanted now, and only the wanted tiles' are made (ask): asked again of the scene as built.
        wanted_more = !std::ranges::includes(lane.wanted, in.wanted);
        lane.asked = std::move(asked);
        lane.held = std::move(held);
        lane.wanted = in.wanted;
        lane.level = in.level;
        lane.levels = levels;
    }
    if (lane.others != lane.asked_others) {
        lane.asked_others = lane.others;
        scene_changed = true;
    }
    if (!lane.asked.empty() && (scene_changed || wanted_more || !lane.have_bucket || bucket.key != lane.bucket)) {
        Build b;
        b.pack = pack;
        b.tiles = lane.asked;
        b.others = lane.asked_others;
        for (const std::uint64_t key : lane.wanted) b.wanted.push_back(tiles::TileKey::unpack(key));
        for (const Asked& t : lane.levels.tiles) b.wanted.push_back(tiles::TileKey::unpack(t.key));
        for (const CoverTile& c : drawn) {
            if (c.drawn->pack == pack->id) b.visible.push_back(c.drawn->key);
        }
        b.bucket = bucket;
        // The eye in the lane's own pack's frame, its scene's metres (a neighbour's frame cell lies kilometres from
        // the active one's): its nearest tiles first, and their windows tested within the windows' reach of it.
        view::Vec3 eye = state.view->camera().eye();
        if (const view::GroundFrame own = view::frame_of(pack->pack.head()->frame); eye_frame && *eye_frame != own) {
            eye = view::convert(*eye_frame, own, eye);
        }
        b.cx = eye.x;
        b.cz = eye.z;
        const double win_d =
            state.placed ? state.placed->number("win_d").value_or(view::default_win_d) : view::default_win_d;
        b.window_reach = win_d * 1.35;
        b.active = lane.role == LaneOf::active;
        {
            const std::scoped_lock lock(mutex_);
            lane.next = std::move(b);
        }
        wake_.notify_one();
        lane.bucket = bucket.key;
        lane.have_bucket = true;
    }
}

void SunGlobals::update(const frame::FrameState& state, frame::Globals& globals) {
    (void)state;
    // Every frame (an unchanged binding costs a comparison): each frame builder drawing the world gets the buffer.
    if (buffer_) globals.buffer(frame::Global::sun_bits, buffer_.handle());
}

void SunGlobals::work(const std::stop_token& stop) {
#if defined(__ANDROID__)
    // Named (the sun's scenes' builder; its lanes' workers are atlas-sun, sun/Buckets.cpp): made on the render thread,
    // it would show under that thread's name in a trace.
    (void)::pthread_setname_np(::pthread_self(), "atlas-sun-scene");
    // Background priority (ENGINE.md gain 8): made on the render thread, this thread would keep its display priority.
    (void)setpriority(PRIO_PROCESS, 0, 10);
#endif
    for (;;) {
        Lane* lane = nullptr;
        Build b;
        std::uint64_t epoch = 0; // the sun's rests as it took the request
        {
            std::unique_lock lock(mutex_);
            const auto asked = [this] {
                return std::ranges::any_of(lanes_, [](const Lane& l) { return l.next.has_value(); });
            };
            if (!wake_.wait(lock, stop, asked)) return;
            // The active pack's lane first.
            if (Lane& first = lanes_.at(active_lane_.load()); first.next) lane = &first;
            for (Lane& l : lanes_) {
                if (lane == nullptr && l.next) lane = &l;
            }
            if (lane == nullptr || !lane->next) continue;
            b = std::move(*lane->next);
            lane->next.reset();
            lane->building = true;
            epoch = epoch_;
        }
        std::shared_ptr<const sun::Scene> scene;
        {
            const std::scoped_lock lock(mutex_);
            scene = lane->scene;
        }
        const bool same =
            scene && b.pack->id == lane->built_pack && b.tiles == lane->built && b.others == lane->built_others;
        // A tile of the scene's halo is its solids alone (ask makes the wanted tiles' bits alone); come resident at the
        // level the scene took it at, the scene stays as built and that tile is made whole.
        const bool whole = same && std::ranges::all_of(b.wanted, [&scene](const tiles::TileKey& k) {
                               const auto t = scene->find(k);
                               return !t || scene->tiles()[*t].whole;
                           });
        if (!same || !whole) {
            const auto started = std::chrono::steady_clock::now();
            std::vector<sun::Deck> decks;
            std::vector<tiles::Sha256Digest> chunks;
            bool made_whole = false;
            Parts parts; // the last scene's tiles' parts, taken again where this one holds them, then this one's
            {
                const std::scoped_lock lock(mutex_);
                parts = std::move(lane->parts);
                lane->parts = {};
            }
            {
                const trace::Section traced("atlas sun scene");
                if (same) {
                    scene = make_whole(*scene, b, *lane, parts);
                    made_whole = scene != nullptr;
                }
                if (!made_whole) scene = build(b, decks, chunks, parts);
            }
            const double ms = ms_since(started);
            const std::scoped_lock lock(mutex_);
            if (scene) {
                if (made_whole) {
                    ++stats_.wholes;
                    stats_.wholes_ms += ms;
                } else {
                    ++stats_.scenes;
                    stats_.scenes_ms += ms;
                }
                if (lane == &lanes_.at(active_lane_.load())) {
                    stats_.scene_ms = ms;
                    stats_.tiles = scene->tiles().size();
                    stats_.resident = b.wanted.size();
                    stats_.others = scene->tiles().size() - b.tiles.size();
                    stats_.solids = 0;
                    stats_.other_solids = 0;
                    for (std::size_t t = 0; t < scene->tiles().size(); ++t) {
                        const std::size_t count = scene->tiles()[t].solids.size();
                        stats_.solids += count;
                        if (t >= b.tiles.size()) stats_.other_solids += count;
                    }
                }
            } else {
                ++stats_.failed;
            }
            if (epoch == epoch_) {
                lane->scene = scene;
                lane->built = b.tiles;
                lane->built_others = b.others;
                lane->built_pack = b.pack->id;
                lane->parts = scene ? std::move(parts) : Parts{};
                if (!made_whole) {
                    lane->built_decks = std::move(decks);
                    lane->built_chunks = std::move(chunks);
                }
            } else {
                scene = nullptr; // the sun was left out meanwhile: the scene is dropped, nothing asked of it
            }
        }
        if (scene) {
            const trace::Section traced("atlas sun test");
            ask(*lane, scene, b);
            // left out while it asked: what it asked goes (rest's cancel may have come before it)
            bool rested = false;
            {
                const std::scoped_lock lock(mutex_);
                rested = epoch != epoch_;
            }
            if (rested) lane->worker->cancel();
        }
        {
            const std::scoped_lock lock(mutex_);
            lane->building = false;
        }
        idle_.notify_all();
    }
}

std::optional<double> SunGlobals::maxh(const std::shared_ptr<const tiles::StorePack>& pack, std::uint8_t zoom,
                                       std::uint8_t level) {
    // The same pack by ownership, never by its identity (the APK's packs have none) or address (a pack let go of and
    // another opened where it was are two).
    const auto same = [&pack](const Tallest& t) { return !t.pack.owner_before(pack) && !pack.owner_before(t.pack); };
    const auto of_id = [&](const Tallest& t) { return t.id == pack->id && t.zoom == zoom && t.level == level; };
    sun::TallestByChunk before; // another pack's of its id
    {
        const std::scoped_lock lock(mutex_);
        for (const Tallest& t : maxh_) {
            if (t.zoom == zoom && t.level == level && same(t)) return t.h;
        }
        if (const auto it = std::ranges::find_if(maxh_, of_id); it != maxh_.end()) before = it->chunks;
    }
    // Each tile's part by its chunk: from the pack's earlier composition where it holds that chunk, else decoded.
    const auto started = std::chrono::steady_clock::now();
    sun::TallestByChunk chunks;
    std::uint64_t decoded = 0;
    const auto h = sun::scene_maxh(pack->pack, level, zoom, before, chunks, decoded);
    if (!h) {
        log::warn("vk sun: the tallest solid of {} at L{} and level {}: {}", pack->id, zoom, level,
                  tiles::describe(h.error()));
        return std::nullopt;
    }
    const double ms = ms_since(started);
    // The ids the store still holds keep theirs (a composition of one comes next); another's goes with its last pack.
    const std::vector<std::shared_ptr<const tiles::StorePack>> open = store_.packs();
    const std::scoped_lock lock(mutex_);
    std::erase_if(maxh_, [&](const Tallest& t) {
        if (of_id(t)) return true; // replaced below
        if (!t.pack.expired()) return false;
        return std::ranges::none_of(open, [&t](const auto& o) { return o->id == t.id; });
    });
    maxh_.push_back({.pack = pack, .id = pack->id, .zoom = zoom, .level = level, .h = *h, .chunks = std::move(chunks)});
    stats_.maxh_ms += ms;
    stats_.maxh_tiles += decoded;
    return *h;
}

std::shared_ptr<const sun::Scene> SunGlobals::build(const Build& b, std::vector<sun::Deck>& decks,
                                                    std::vector<tiles::Sha256Digest>& own, Parts& parts) {
    const tiles::Pack& p = b.pack->pack;
    const tiles::RenderHead* head = p.head();
    const tiles::Style* style = p.style();
    if (head == nullptr || style == nullptr) return nullptr;
    const sun::Region region = sun::region_of(*style);
    tiles::Zstd zstd;
    tiles::TileDecoder decoder;
    Arena arena(std::size_t{4} << 20U, Growth::grows, "the sun's scene");
    std::vector<std::byte> raw;
    auto decode_from = [&](const std::shared_ptr<const tiles::StorePack>& pack, tiles::TileKey key,
                           const tiles::ChunkRef* chunk) -> std::optional<tiles::Tile> {
        if (chunk == nullptr) return std::nullopt;
        arena.reset();
        auto tile = store_.decode({.pack = pack, .chunk = chunk}, zstd, decoder, arena, raw);
        if (!tile) {
            log::warn("vk sun: {}/{}/{} of {}: {}", key.z, key.x, key.y, pack->id, tiles::describe(tile.error()));
            return std::nullopt;
        }
        return *tile;
    };
    // The last scene's parts, each tile's to take again where it was made from the same (its kind, key, chunk, level
    // and cells, in the same frame and region; a whole tile's quay walls checked against the decks once they are all
    // known, below), never copied: the new scene shares it. What this scene does not take goes with the last.
    bool keep = true;
#if defined(ATLAS_TESTS)
    keep = keep_parts_.load(std::memory_order_relaxed);
#endif
    Parts last = std::move(parts);
    parts = {};
    if (!keep || !sun::same_ground(last.frame, last.region, head->frame, region)) last.tiles.clear();
    parts.frame = head->frame;
    parts.region = region;
    std::unordered_map<std::uint64_t, std::vector<std::size_t>> by_key;
    for (std::size_t i = 0; i < last.tiles.size(); ++i) by_key[last.tiles[i].key.packed()].push_back(i);
    const auto take = [&](Part::Kind kind, tiles::TileKey key, const tiles::Sha256Digest& chunk, std::uint8_t level,
                          std::uint64_t live) -> Part* {
        const auto it = by_key.find(key.packed());
        if (it == by_key.end()) return nullptr;
        for (const std::size_t i : it->second) {
            Part& k = last.tiles[i];
            if (k.tile && k.kind == kind && k.chunk == chunk && k.level == level && k.live == live) return &k;
        }
        return nullptr;
    };
    std::uint64_t kept = 0;
    std::uint64_t made = 0;
    std::uint64_t remade = 0;
    // Each tile decoded once where its part is not taken: its bridges (the quays' decks, every tile's before any quay
    // wall is made: the pack's own tiles', then the other packs'), and with them the rest of its part of the scene
    // (sun::start_tile), or its solids alone where no one asks for its bits (the halo's: ask makes the wanted tiles'
    // bits alone); then once every deck is known, the quay walls of the pack's own tiles made whole (sun::finish_tile).
    decks.clear();
    own.clear();
    std::vector<Part>& got = parts.tiles;
    got.reserve(b.tiles.size() + b.others.size());
    std::vector<std::optional<sun::TileStart>> starts(b.tiles.size());
    std::vector<std::pair<std::uint8_t, std::uint8_t>> levels; // each zoom and ladder level its tiles are made at
    for (std::size_t i = 0; i < b.tiles.size(); ++i) {
        const Asked& t = b.tiles[i];
        const tiles::TileKey key = tiles::TileKey::unpack(t.key);
        const tiles::ChunkRef* chunk = p.chunks().find(key);
        if (chunk == nullptr) return nullptr;
        const bool wanted = std::ranges::find(b.wanted, key) != b.wanted.end();
        const Part::Kind kind = wanted ? Part::Kind::whole : Part::Kind::solids;
        if (Part* k = take(kind, key, chunk->sha256, t.level, t.live)) {
            got.push_back(std::move(*k)); // its tile left empty, so it is taken once
            ++kept;
        } else {
            const auto tile = decode_from(b.pack, key, chunk);
            if (!tile) return nullptr;
            Part n{.kind = kind, .key = key, .chunk = chunk->sha256, .level = t.level, .live = t.live};
            sun::collect_decks(*tile, *head, t.level, n.decks);
            if (wanted) {
                sun::TileStart start = sun::start_tile(*tile, *head, region, t.level, t.live);
                n.quays = sun::quay_marks(start);
                starts[i] = std::move(start);
            } else {
                n.tile = std::make_shared<const sun::SunTile>(sun::solids_tile(*tile, head->frame, t.level, t.live));
            }
            for (const sun::Deck& d : n.decks) n.digests.push_back(sun::deck_digest(d));
            got.push_back(std::move(n));
            ++made;
        }
        own.push_back(chunk->sha256);
        const std::pair<std::uint8_t, std::uint8_t> at{key.z, t.level};
        if (std::ranges::find(levels, at) == levels.end()) levels.push_back(at);
    }
    // The other packs' tiles after the pack's own, their solids alone (they want no bits), the march reaching their
    // tallest too. A tile that does not decode is left out (said), the scene made without it.
    std::vector<tiles::Sha256Digest> chunks = own;
    std::vector<const Other*> held;
    for (const Other& o : b.others) {
        if (Part* k = take(Part::Kind::other, o.key, o.chunk, o.level, sun::all_cells)) {
            got.push_back(std::move(*k));
            ++kept;
        } else {
            const auto tile = decode_from(o.pack, o.key, o.pack->pack.chunks().find(o.key));
            if (!tile) continue;
            Part n{.kind = Part::Kind::other, .key = o.key, .chunk = o.chunk, .level = o.level};
            sun::collect_decks(*tile, head->frame, o.level, n.decks);
            sun::SunTile t;
            t.key = o.key;
            t.level = o.level;
            t.solids = sun::solids_of(*tile, head->frame, o.level).solids;
            n.tile = std::make_shared<const sun::SunTile>(std::move(t));
            for (const sun::Deck& d : n.decks) n.digests.push_back(sun::deck_digest(d));
            got.push_back(std::move(n));
            ++made;
        }
        chunks.push_back(o.chunk);
        held.push_back(&o);
    }
    // The scene's decks, every tile's in the scene's order (as a whole build collects them), and their digests.
    std::vector<tiles::Sha256Digest> digests;
    for (const Part& part : got) {
        decks.insert(decks.end(), part.decks.begin(), part.decks.end());
        digests.insert(digests.end(), part.digests.begin(), part.digests.end());
    }
    for (std::size_t i = 0; i < b.tiles.size(); ++i) {
        Part& part = got[i];
        if (std::optional<sun::TileStart>& start = starts[i]; start.has_value()) {
            part.tile = std::make_shared<const sun::SunTile>(sun::finish_tile(std::move(*start), region, decks));
            part.near = sun::near_digest(part.quays, decks, digests);
            continue;
        }
        if (part.kind != Part::Kind::whole || part.quays.empty()) continue;
        // taken: its quay walls hold where the decks near them are the ones they were made against; else it is made
        // again from its chunk, as a whole build makes it
        const tiles::Sha256Digest near = sun::near_digest(part.quays, decks, digests);
        if (near == part.near) continue;
        const auto tile = decode_from(b.pack, part.key, p.chunks().find(part.key));
        if (!tile) return nullptr;
        part.tile =
            std::make_shared<const sun::SunTile>(sun::make_tile(*tile, *head, region, part.level, decks, part.live));
        part.near = near;
        --kept;
        ++made;
        ++remade;
    }
    // The march ends at the scene's tallest solid, as the port's Index takes it: of every level the scene holds, at
    // each zoom it holds tiles of. A frame cell's L13 holds its places' records as stage P derived them from all the
    // cell's windows (without their variants), whether or not the pack holds those windows: the levels come before the
    // windows and stay when the windows' budget trims one, so a tower whose window is not on the phone stands in the
    // L13 alone, and the windows' tallest would end a march below it (sun::Grid refuses such a scene).
    double tallest = 0.0;
    for (const auto& [zoom, level] : levels) {
        const auto h = maxh(b.pack, zoom, level);
        if (!h) return nullptr;
        tallest = pymath::max(tallest, *h);
    }
    for (std::size_t t = b.tiles.size(); t < got.size(); ++t) {
        for (const double h : got[t].tile->solids.h) tallest = pymath::max(tallest, h);
    }
    // What each of the pack's tiles is made against (sun::Scene::context, the disk cache's key): its chunk and the
    // cells it takes, and every other tile of the scene within the march's reach of it with its level and cells, its
    // own pack's or another's, so its bits are made again where a window joins near it, a neighbouring cell's tile
    // comes into the scene, or a place is drawn from another level.
    struct Near {
        tiles::GridBox reach;
        tiles::Sha256Digest chunk;
        std::uint8_t level = 0;
        std::uint64_t live = sun::all_cells;
    };
    std::vector<Near> all;
    all.reserve(got.size());
    for (const Asked& t : b.tiles) {
        const tiles::ChunkRef* c = p.chunks().find(tiles::TileKey::unpack(t.key));
        all.push_back({.reach = c->reach.box, .chunk = c->sha256, .level = t.level, .live = t.live});
    }
    for (const Other* o : held) {
        all.push_back({.reach = o->pack->pack.chunks().find(o->key)->reach.box, .chunk = o->chunk, .level = o->level});
    }
    const auto units = [](double k) { return static_cast<std::int32_t>(std::ceil((sun::reach / k) * 1e7)) + 1; };
    const std::int32_t dlat = units(head->frame.kz);
    const std::int32_t dlon = units(head->frame.kx);
    std::vector<std::tuple<tiles::Sha256Digest, std::uint8_t, std::uint64_t>> near;
    for (std::size_t i = 0; i < b.tiles.size(); ++i) {
        const tiles::GridBox& r = all[i].reach;
        const tiles::Reach around{
            .box = {.south = r.south - dlat, .west = r.west - dlon, .north = r.north + dlat, .east = r.east + dlon}};
        near.clear();
        for (std::size_t j = 0; j < all.size(); ++j) {
            if (j != i && around.meets(all[j].reach)) near.emplace_back(all[j].chunk, all[j].level, all[j].live);
        }
        if (near.empty() && all[i].live == sun::all_cells) continue;
        std::ranges::sort(near);
        tiles::Sha256 h;
        // a tile's cells where it takes some alone (a tile taking every cell hashes as before the levels)
        const auto cells = [&h](std::uint64_t live) {
            if (live == sun::all_cells) return;
            std::array<std::byte, 8> word{};
            for (std::size_t k = 0; k < word.size(); ++k) word.at(k) = static_cast<std::byte>(live >> (8 * k));
            h.update(word);
        };
        h.update(all[i].chunk);
        cells(all[i].live);
        for (const auto& [chunk, level, live] : near) {
            h.update(chunk);
            const std::array<std::byte, 1> lv{static_cast<std::byte>(level)};
            h.update(lv);
            cells(live);
        }
        chunks[i] = h.finish();
    }
    std::vector<std::shared_ptr<const sun::SunTile>> tiles;
    tiles.reserve(got.size());
    for (const Part& part : got) tiles.push_back(part.tile);
    // counted once the scene is had: a build that ends before it (a tile or a tallest not had) kept and made nothing
    {
        const std::scoped_lock lock(mutex_);
        stats_.parts_kept += kept;
        stats_.parts_made += made;
        stats_.parts_remade += remade;
    }
    return std::make_shared<const sun::Scene>(std::move(tiles), tallest, std::move(chunks));
}

std::shared_ptr<const sun::Scene> SunGlobals::make_whole(const sun::Scene& scene, const Build& b, const Lane& lane,
                                                         Parts& parts) {
    const tiles::Pack& p = b.pack->pack;
    const tiles::RenderHead* head = p.head();
    const tiles::Style* style = p.style();
    if (head == nullptr || style == nullptr || lane.built_chunks.size() != b.tiles.size()) return nullptr;
    const sun::Region region = sun::region_of(*style);
    // The scene's tiles were made in its build's frame and region (the parts' ground): a tile made whole here is made
    // in the pack's now, so where those are not the same the scene is built again (build lets the parts go there).
    if (!sun::same_ground(parts.frame, parts.region, head->frame, region)) return nullptr;
    tiles::Zstd zstd;
    tiles::TileDecoder decoder;
    Arena arena(std::size_t{4} << 20U, Growth::grows, "the sun's scene");
    std::vector<std::byte> raw;
    // the scene's parts, shared; the lane's kept parts follow the tiles made whole, where they are the scene's
    std::vector<std::shared_ptr<const sun::SunTile>> tiles;
    tiles.reserve(scene.tiles().size());
    for (std::size_t t = 0; t < scene.tiles().size(); ++t) tiles.push_back(scene.part(t));
    if (parts.tiles.size() != tiles.size()) parts.tiles.clear();
    std::vector<tiles::Sha256Digest> digests;
    for (const Part& part : parts.tiles) digests.insert(digests.end(), part.digests.begin(), part.digests.end());
    if (digests.size() != lane.built_decks.size()) parts.tiles.clear();
    // each tile made whole and its quay edges' marks: the parts follow them, and they are counted made, once the scene
    // is had (a scene not had leaves the parts as built, and the build that follows makes those tiles itself)
    std::vector<std::pair<std::size_t, std::vector<sun::QuayMark>>> made;
    for (std::size_t i = 0; i < b.tiles.size(); ++i) {
        const tiles::TileKey key = tiles::TileKey::unpack(b.tiles[i].key);
        if (tiles[i]->whole || std::ranges::find(b.wanted, key) == b.wanted.end()) continue;
        // made as it would have been in the scene's build: from the chunk it was built from, with the scene's decks
        const tiles::ChunkRef* chunk = p.chunks().find(key);
        if (chunk == nullptr || chunk->sha256 != lane.built_chunks[i]) return nullptr;
        arena.reset();
        auto tile = store_.decode({.pack = b.pack, .chunk = chunk}, zstd, decoder, arena, raw);
        if (!tile) {
            log::warn("vk sun: {}/{}/{} of {}: {}", key.z, key.x, key.y, b.pack->id, tiles::describe(tile.error()));
            return nullptr;
        }
        sun::TileStart start = sun::start_tile(*tile, *head, region, b.tiles[i].level, b.tiles[i].live);
        std::vector<sun::QuayMark> quays = sun::quay_marks(start);
        tiles[i] = std::make_shared<const sun::SunTile>(sun::finish_tile(std::move(start), region, lane.built_decks));
        made.emplace_back(i, std::move(quays));
    }
    if (!parts.tiles.empty()) {
        for (auto& [i, quays] : made) {
            Part& part = parts.tiles[i];
            part.kind = Part::Kind::whole;
            part.tile = tiles[i];
            part.near = sun::near_digest(quays, lane.built_decks, digests);
            part.quays = std::move(quays);
        }
    }
    {
        const std::scoped_lock lock(mutex_);
        stats_.parts_made += made.size();
    }
    return std::make_shared<const sun::Scene>(scene, std::move(tiles));
}

void SunGlobals::ask(Lane& lane, const std::shared_ptr<const sun::Scene>& scene, const Build& b) {
    const tiles::RenderHead& head = *b.pack->pack.head();
    std::vector<std::uint8_t> visible(scene->tiles().size(), 0);
    for (const tiles::TileKey& k : b.visible) {
        if (const auto i = scene->find(k)) visible[*i] = 1;
    }
    std::vector<sun::TileJob> jobs = sun::nearest_first(*scene, head.frame, b.cx, b.cz, visible, b.window_reach);
    const double t = now();
    // Only the pack's own resident tiles (the other packs' come after them, solids alone), and only those whose bits
    // for the bucket, made against what the scene holds near them, are not there yet (windows included where asked).
    std::erase_if(jobs, [&](const sun::TileJob& j) {
        if (j.tile >= b.tiles.size() || !scene->tiles()[j.tile].whole) return true;
        const tiles::TileKey key = scene->tiles()[j.tile].key;
        if (std::ranges::find(b.wanted, key) == b.wanted.end()) return true;
        const auto v = lane.bits.view(key, t);
        return v && v->now->bucket == b.bucket.key && (!j.windows || v->now->windows) &&
               v->now->context == scene->context(j.tile);
    });
    // the active pack's on all the sun's threads, the others on half as many
    const unsigned threads = std::max(1U, options_.threads);
    if (!jobs.empty())
        lane.worker->request(scene, b.bucket, std::move(jobs), b.active ? threads : std::max(1U, threads / 2));
}

void SunGlobals::wait_idle() {
    {
        std::unique_lock lock(mutex_);
        idle_.wait(lock, [this] {
            return std::ranges::none_of(lanes_, [](const Lane& l) { return l.next.has_value() || l.building; });
        });
    }
    for (Lane& l : lanes_) l.worker->wait_idle();
}

const sun::BitTiles& SunGlobals::bits(LaneOf lane) const noexcept {
    if (lane == LaneOf::active) return lanes_.at(active_lane_.load()).bits;
    for (const Lane& l : lanes_) {
        if (!l.pack_id.empty() && l.role == lane) return l.bits;
    }
    return lanes_[0].bits;
}

SunGlobals::LaneLevels SunGlobals::levels_of(const LaneInputs& in, const Cover& cover) const {
    LaneLevels out;
    if (!in.pack || in.pack->kind != tiles::PackKind::window) return out; // a frame cell's windows and levels alone
    const std::string& id = in.pack->id;
    const std::uint8_t fine = in.pack->pack.head()->levels[0];
    for (const std::shared_ptr<const ResidentTile>& r : residency_.resident()) {
        if (r->pack == id && tiles::Store::derived(r->key.z)) out.resident.emplace_back(r->key.packed(), r->level);
    }
    std::ranges::sort(out.resident);
    // the zoom of the tile drawing each place in view, by the place: a place drawn from a level's tile takes its
    // buildings from it, and its window (resident or in the halo) leaves the scene
    using Drawn = std::pair<std::uint64_t, std::uint8_t>;
    std::vector<Drawn> drawn_from;
    for (const Cover::Placed& p : cover.placed()) {
        if (p.pack != id) continue;
        drawn_from.emplace_back(p.place.packed(), p.tile.z);
        if (p.tile.z != fine && tiles::Store::derived(p.tile.z)) out.taken.push_back(p.place.packed());
    }
    std::ranges::sort(drawn_from);
    // each coarse level's tile drawn: the places it draws, and those in it that nothing draws (beyond the view) whose
    // window is not resident; its cells over them
    for (const CoverTile& c : cover.tiles()) {
        const ResidentTile* r = c.drawn;
        if (r == nullptr || r->pack != id || r->key.z != tiles::Store::coarse_level || r->key.z >= fine) continue;
        const std::uint64_t key = r->key.packed();
        if (std::ranges::any_of(out.tiles, [key](const Asked& a) { return a.key == key; })) continue;
        const std::uint32_t gap = fine - r->key.z;
        const std::uint32_t side = 1U << gap;
        std::uint64_t live = 0;
        for (std::uint32_t py = 0; py < side; ++py) {
            for (std::uint32_t px = 0; px < side; ++px) {
                const tiles::TileKey place(fine, (r->key.x << gap) + px, (r->key.y << gap) + py);
                const std::uint64_t at = place.packed();
                const auto it = std::ranges::lower_bound(drawn_from, at, {}, &Drawn::first);
                const bool drawn = it != drawn_from.end() && it->first == at;
                if (drawn ? it->second != r->key.z : std::ranges::binary_search(in.wanted, at)) continue;
                live |= cells_over(r->cells_per_side, gap, place.x, place.y);
                if (!drawn) out.taken.push_back(at);
            }
        }
        const std::uint32_t n = std::uint32_t{r->cells_per_side} * r->cells_per_side;
        const std::uint64_t every = n >= 64 ? sun::all_cells : (std::uint64_t{1} << n) - 1;
        if (live == every) live = sun::all_cells;
        if (live != 0) out.tiles.push_back({.key = key, .level = r->level, .live = live});
    }
    std::ranges::sort(out.tiles);
    std::ranges::sort(out.taken);
    const auto [first, last] = std::ranges::unique(out.taken);
    out.taken.erase(first, last);
    return out;
}

std::vector<SunGlobals::Other> SunGlobals::others_of(std::size_t k, std::span<const LaneInputs> lanes) {
    std::vector<Other> out;
    const LaneInputs& mine = lanes[k];
    // The coarser pack lies under the active one (the canal ring around the Westerkerk): it takes no other pack's
    // solids, nor do the others take its.
    if (!mine.pack || mine.role == LaneOf::coarser || mine.wanted.empty()) return out;
    const tiles::Pack& p = mine.pack->pack;
    const tiles::Frame& f = p.head()->frame;
    // Each resident tile's reach widened by the march's (sun::halo_of's, in grid units of this pack's frame).
    const auto units = [](double k) { return static_cast<std::int32_t>(std::ceil((sun::reach / k) * 1e7)) + 1; };
    const std::int32_t dlat = units(f.kz);
    const std::int32_t dlon = units(f.kx);
    std::vector<tiles::GridBox> boxes;
    for (const std::uint64_t key : mine.wanted) {
        if (const tiles::ChunkRef* c = p.chunks().find(tiles::TileKey::unpack(key))) {
            const tiles::GridBox& b = c->reach.box;
            boxes.push_back(
                {.south = b.south - dlat, .west = b.west - dlon, .north = b.north + dlat, .east = b.east + dlon});
        }
    }
    for (std::size_t j = 0; j < lanes.size(); ++j) {
        const LaneInputs& other = lanes[j];
        if (j == k || !other.pack || other.role == LaneOf::coarser) continue;
        const tiles::Pack& q = other.pack->pack;
        for (const tiles::ChunkRef& c : q.chunks().level(q.head()->levels[0])) {
            // a place this pack holds is its own to cast from
            if (p.chunks().find(c.tile) != nullptr) continue;
            if (std::ranges::none_of(boxes, [&c](const tiles::GridBox& b) { return c.reach.meets(b); })) continue;
            // at the level it is drawn at where it is resident, else at its pack's level
            const auto it = std::ranges::lower_bound(other.levels, c.tile.packed(), {},
                                                     &std::pair<std::uint64_t, std::uint8_t>::first);
            const bool resident = it != other.levels.end() && it->first == c.tile.packed();
            out.push_back(
                {.pack = other.pack, .key = c.tile, .level = resident ? it->second : other.level, .chunk = c.sha256});
        }
    }
    std::ranges::sort(out, [](const Other& a, const Other& b) {
        return a.pack->id != b.pack->id ? a.pack->id < b.pack->id : a.key.packed() < b.key.packed();
    });
    return out;
}

SunStats SunGlobals::stats() const {
    SunStats s;
    {
        const std::scoped_lock lock(mutex_);
        s = stats_;
    }
    for (const Lane& l : lanes_) {
        s.runs += l.worker->runs();
        s.cached += l.worker->cached();
        s.runs_ms += l.worker->run_ms();
        s.run_tiles += l.worker->run_tiles();
    }
    s.texels = last_texels_;
    s.others_ms = others_ms_;
    s.on = on_.load();
    return s;
}

#if defined(ATLAS_TESTS)
namespace {

/// FNV-1a over values, to tell two lists apart in a line (the drift probe).
struct Fnv {
    std::uint64_t h = 1469598103934665603ULL;
    void add(std::uint64_t v) {
        for (unsigned i = 0; i < 8; ++i) {
            h ^= (v >> (8U * i)) & 0xFFU;
            h *= 1099511628211ULL;
        }
    }
    void add(std::string_view text) {
        for (const char c : text) {
            h ^= static_cast<std::uint8_t>(c);
            h *= 1099511628211ULL;
        }
    }
};

} // namespace

std::string SunGlobals::probe() const {
    const auto asked = [](const std::vector<Asked>& v) {
        Fnv f;
        for (const Asked& a : v) {
            f.add(a.key);
            f.add(a.level);
            f.add(a.live);
        }
        return std::format("{} ({:016x})", v.size(), f.h);
    };
    const auto others = [](const std::vector<Other>& v) {
        Fnv f;
        for (const Other& o : v) {
            f.add(o.pack ? std::string_view(o.pack->id) : std::string_view("?"));
            f.add(o.key.packed());
            f.add(o.level);
            for (const std::byte b : o.chunk) f.add(std::to_integer<std::uint64_t>(b));
        }
        return std::format("{} ({:016x})", v.size(), f.h);
    };
    const auto keys = [](const std::vector<std::uint64_t>& v) {
        Fnv f;
        for (const std::uint64_t k : v) f.add(k);
        return std::format("{} ({:016x})", v.size(), f.h);
    };
    std::string out;
    const std::scoped_lock lock(mutex_);
    for (std::size_t k = 0; k < lanes_.size(); ++k) {
        const Lane& l = lanes_.at(k);
        if (l.pack_id.empty() && !l.scene) continue;
        out += std::format(
            "lane {}: {} role {} fine {} level {} bucket {}{} | asked {} wanted {} held {} levels {}/{}/{} others {} "
            "asked_others {} | next {} building {} scene {} built {} built_others {} built_pack {} | bits {}\n",
            k, l.pack_id, static_cast<int>(l.role), l.fine, l.level, l.bucket, l.have_bucket ? "" : " (none)",
            asked(l.asked), keys(l.wanted), l.held.size(), l.levels.tiles.size(), l.levels.taken.size(),
            l.levels.resident.size(), others(l.others), others(l.asked_others), l.next.has_value(), l.building,
            l.scene ? l.scene->tiles().size() : 0, asked(l.built), others(l.built_others), l.built_pack, l.bits.size());
    }
    return out;
}

const sun::BitTiles* SunGlobals::bits_of(std::string_view id) const {
    for (const Lane& l : lanes_) {
        if (!l.pack_id.empty() && l.pack_id == id) return &l.bits;
    }
    return nullptr;
}
#endif

} // namespace atlas::scene
