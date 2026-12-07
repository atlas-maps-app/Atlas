// The sun worker (sun/Buckets.hpp, sun/BitTiles.hpp): buckets from the theme block, a bucket's run on several threads
// giving one thread's bits, each tile handed on once when its last piece is done, windows tested only where asked;
// the worker publishing the latest request, a run's tiles together at one time with one wake of the frame loop, a
// named moment's tiles kept on disk and read back; the bits a frame draws, fading 300 ms over a swap; a run stopped
// and a worker cancelled (the sun left out), nothing of their bits published; a tile's context, its level in it; a pan
// at a frame's cadence, its stale runs stopped and let end. The host-tsan build runs these with ThreadSanitizer; the
// disk cache's files go to the build folder's scratch (ATLAS_TEST_SCRATCH) and are removed.
#include "base/pymath/PyMath.hpp"
#include "base/pymath/PyRandom.hpp"
#include "style/Theme.hpp"
#include "sun/BitTiles.hpp"
#include "sun/Buckets.hpp"
#include "tests/base/require.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace {

using namespace atlas::sun;
namespace pm = atlas::pymath;
namespace tl = atlas::tiles;

/// A tile of `solids` square solids and `samples` samples drawn from `rnd` (every tenth a crown, the last fifth
/// windows), at column x of the Westerkerk's L14 row, within 200 m of (ox, 0).
SunTile drawn_tile(pm::PyRandom& rnd, std::uint32_t x, int solids, int samples, double ox = 0.0) {
    SunTile t;
    t.key = {14, x, 5384};
    for (int k = 0; k < solids; ++k) {
        const double cx = ox + rnd.uniform(-200.0, 200.0);
        const double cz = rnd.uniform(-200.0, 200.0);
        const double r = rnd.uniform(3.0, 12.0);
        for (const auto& [dx, dz] : {std::pair{-r, -r}, std::pair{r, -r}, std::pair{r, r}, std::pair{-r, r}}) {
            t.solids.x.push_back(cx + dx);
            t.solids.z.push_back(cz + dz);
        }
        t.solids.first.push_back(static_cast<std::uint32_t>(t.solids.x.size()));
        t.solids.h.push_back(rnd.uniform(3.0, 40.0));
        t.solids.min.push_back(0.0);
        t.solids.source.push_back(Source::building);
        t.solids.record.push_back(static_cast<std::uint32_t>(k));
    }
    TileSamples& s = t.samples;
    const int windows = samples / 5;
    for (int i = 0; i < samples - windows; ++i) {
        if (i % 10 == 9) continue; // crowns go after the buildings' samples
        const double a = rnd.uniform(0.0, 2 * pm::pi);
        const std::uint32_t f = s.add_face(pm::cos(a), 0.0, pm::sin(a));
        const auto skip = static_cast<std::uint32_t>(rnd.random() * solids);
        s.add(Kind::wall, Source::building, skip, 0, 0, ox + rnd.uniform(-200.0, 200.0), rnd.uniform(0.0, 30.0),
              rnd.uniform(-200.0, 200.0), f, skip);
    }
    s.crowns_first = s.size();
    for (int i = 0; i < (samples - windows) / 10; ++i) {
        s.add(Kind::crown, Source::tree, static_cast<std::uint32_t>(i), 0, 0, ox + rnd.uniform(-200.0, 200.0), 7.5,
              rnd.uniform(-200.0, 200.0), no_face, no_solid);
        s.crown_r.push_back(rnd.uniform(1.0, 5.0));
    }
    s.crowns_end = s.windows_first = s.size();
    for (int i = 0; i < windows; ++i) {
        const std::uint32_t f = s.add_face(0.0, 0.0, 1.0);
        s.add(Kind::window, Source::building, 0, 0, static_cast<std::uint32_t>(i), ox + rnd.uniform(-200.0, 200.0),
              rnd.uniform(1.0, 20.0), rnd.uniform(-200.0, 200.0), f, no_solid);
    }
    return t;
}

/// `tiles` tiles drawn from PyRandom(99), tile k of `samples` + 37k samples, each its own chunk. `apart`: tile k
/// within 200 m of (k km, 0), beyond the march's reach of the others (else all within 200 m of the origin), and tile
/// `changed`'s chunk another (its context: what its scene holds near it).
std::shared_ptr<const Scene> drawn_scene(int tiles, int samples, bool apart = false, int changed = -1) {
    pm::PyRandom rnd(99);
    std::vector<SunTile> ts;
    std::vector<tl::Sha256Digest> chunks;
    double maxh = 0.0;
    for (int k = 0; k < tiles; ++k) {
        ts.push_back(
            drawn_tile(rnd, 8400 + static_cast<std::uint32_t>(k), 60, samples + (k * 37), apart ? 1000.0 * k : 0.0));
        for (const double h : ts.back().solids.h) maxh = pm::max(maxh, h);
        tl::Sha256Digest d{};
        d[0] = static_cast<std::byte>(k + 1);
        if (k == changed) d[1] = std::byte{0xFF};
        chunks.push_back(d);
    }
    return std::make_shared<const Scene>(std::move(ts), maxh, std::move(chunks));
}

/// Every tile's bits, by its place in the scene, from one run.
std::vector<TileBits> run_all(const Scene& scene, const Bucket& b, unsigned threads, bool windows) {
    std::vector<TileJob> jobs;
    for (std::uint32_t t = 0; t < scene.tiles().size(); ++t) jobs.push_back({t, windows});
    std::vector<TileBits> out(scene.tiles().size());
    std::vector<int> calls(scene.tiles().size());
    std::mutex m;
    run(scene, b, jobs, threads, [&](std::uint32_t t, TileBits bits) {
        const std::lock_guard lock(m);
        out[t] = std::move(bits);
        ++calls[t];
    });
    for (const int c : calls) CHECK(c == 1);
    return out;
}

} // namespace

TEST_CASE("sun: buckets of the theme block, named and live") {
    atlas::style::ThemeBlock b{};
    b.moment = atlas::style::MomentName::sunny;
    b.sun_vector = {0.1, 0.8, std::sqrt(1.0 - 0.65)};
    b.sun_azimuth = 171.3;
    b.sun_elevation = 53.1;
    const Bucket named = bucket_of(b);
    CHECK(named.named);
    CHECK(named.sun == Sun{.x = 0.1, .y = 0.8, .z = std::sqrt(1.0 - 0.65)}); // the port's bits, exactly
    b.moment = atlas::style::MomentName::other;
    const Bucket live = bucket_of(b);
    CHECK(!live.named);
    CHECK(live.sun == sun_vector(171.5, 53.0)); // 0.5° steps
    b.sun_azimuth = 171.6;
    b.sun_elevation = 53.2;
    CHECK(bucket_of(b).key == live.key);
    b.sun_elevation = 0.1; // just up: half a degree, never the set sun
    CHECK(bucket_of(b).sun.y > 0);
    b.sun_vector = {0.0, -1.0, 0.0};
    b.sun_elevation = -3.0;
    CHECK(bucket_of(b).sun == Sun{.x = 0.0, .y = -1.0, .z = 0.0});
    CHECK(bucket_of(Sun{.x = 1.0, .y = 0.0, .z = 0.0}, true).key !=
          bucket_of(Sun{.x = 0.0, .y = 1.0, .z = 0.0}, true).key);
}

TEST_CASE("sun: a bucket's bits on four threads are one thread's, each tile handed on once") {
    const auto scene = drawn_scene(6, 9000);
    const Bucket b = bucket_of(sun_vector(150.0, 25.0), true);
    const std::vector<TileBits> one = run_all(*scene, b, 1, true);
    const std::vector<TileBits> four = run_all(*scene, b, 4, true);
    std::uint64_t lit = 0;
    for (std::size_t t = 0; t < one.size(); ++t) {
        CHECK(one[t].words == four[t].words);
        CHECK(one[t].count == scene->tiles()[t].samples.size());
        CHECK(one[t].bucket == b.key);
        for (std::uint32_t i = 0; i < one[t].count; ++i) {
            CHECK(one[t].bit(i) == sample_lit(scene->grid(), scene->base(t), scene->tiles()[t].samples, i, b.sun));
            lit += one[t].bit(i) ? 1 : 0;
        }
    }
    CHECK(lit > 0);
    // without windows their bits stay 0
    const std::vector<TileBits> bare = run_all(*scene, b, 4, false);
    for (std::size_t t = 0; t < bare.size(); ++t) {
        const TileSamples& s = scene->tiles()[t].samples;
        for (std::uint32_t i = 0; i < s.size(); ++i) {
            CHECK(bare[t].bit(i) == (i < s.windows_first && one[t].bit(i)));
        }
    }
}

TEST_CASE("sun: a sample whose place another tile holds is lit as its face turns to the sun, with no march") {
    // A tower 50 m tall and 10 m square; three samples 20 m north of it, 1 m up: one marched (in its shadow, the sun
    // in the south 45° up), one whose place another tile of the scene holds (no_march: lit, as it faces the sun), and
    // one such turned from the sun (unlit).
    SunTile t;
    t.key = {13, 4207, 2692};
    for (const auto& [x, z] :
         {std::pair{-5.0, -5.0}, std::pair{5.0, -5.0}, std::pair{5.0, 5.0}, std::pair{-5.0, 5.0}}) {
        t.solids.x.push_back(x);
        t.solids.z.push_back(z);
    }
    t.solids.first.push_back(4);
    t.solids.h.push_back(50.0);
    t.solids.min.push_back(0.0);
    t.solids.source.push_back(Source::building);
    t.solids.record.push_back(0);
    TileSamples& s = t.samples;
    const std::uint32_t toward = s.add_face(0.0, 0.0, 1.0);
    const std::uint32_t away = s.add_face(0.0, 0.0, -1.0);
    s.add(Kind::wall, Source::building, 1, 0, 0, 0.0, 1.0, -20.0, toward, no_solid);
    s.add(Kind::wall, Source::building, 1, 0, 0, 0.0, 1.0, -20.0, toward, no_march);
    s.add(Kind::wall, Source::building, 1, 0, 0, 0.0, 1.0, -20.0, away, no_march);
    s.crowns_first = s.crowns_end = s.windows_first = s.size();
    std::vector<SunTile> tiles;
    tiles.push_back(std::move(t));
    const Scene scene(std::move(tiles), 50.0);
    const double r = 0.7071067811865476; // 45° up, toward the south
    const Sun sun{.x = 0.0, .y = r, .z = r};
    const TileSamples& in = scene.tiles()[0].samples;
    CHECK_FALSE(sample_lit(scene.grid(), scene.base(0), in, 0, sun));
    CHECK(sample_lit(scene.grid(), scene.base(0), in, 1, sun));
    CHECK_FALSE(sample_lit(scene.grid(), scene.base(0), in, 2, sun));
}

TEST_CASE("sun: the jobs go nearest first, the visible before the rest, windows within reach") {
    const auto scene = drawn_scene(5, 100);
    tl::Frame frame;
    frame.lat0 = 52.374;
    frame.lon0 = 4.884;
    frame.kx = 67900.0;
    frame.kz = 111300.0;
    const std::vector<std::uint8_t> visible{0, 0, 1, 0, 1};
    const std::vector<TileJob> jobs = nearest_first(*scene, frame, 0.0, 0.0, visible, 1000.0);
    ATLAS_REQUIRE(jobs.size() == 5);
    CHECK((jobs[0].tile == 2 || jobs[0].tile == 4));
    CHECK((jobs[1].tile == 2 || jobs[1].tile == 4));
    CHECK(jobs[0].tile != jobs[1].tile);
}

TEST_CASE("sun: the bits a frame draws: the first at once, a swap fading over 300 ms") {
    BitTiles tiles;
    const tl::TileKey k{14, 8414, 5384};
    CHECK(!tiles.view(k, 0.0).has_value());
    TileBits a;
    a.words = {0b1010U};
    a.count = 4;
    tiles.publish(k, a, 10.0);
    auto v = tiles.view(k, 10.0);
    ATLAS_REQUIRE(v.has_value());
    CHECK(v->weight == 1.0);
    CHECK(v->now->words == a.words);
    TileBits b = a;
    b.words = {0b0110U};
    tiles.publish(k, b, 20.0);
    v = tiles.view(k, 20.0);
    ATLAS_REQUIRE(v.has_value());
    CHECK(v->weight == 0.0);
    CHECK(v->before->words == a.words);
    CHECK(v->now->words == b.words);
    const auto half = tiles.view(k, 20.15);
    const auto done = tiles.view(k, 20.3);
    const auto later = tiles.view(k, 25.0);
    ATLAS_REQUIRE(half.has_value() && done.has_value() && later.has_value());
    CHECK(half->weight == doctest::Approx(0.5));
    CHECK(done->weight == 1.0);
    CHECK(later->before->words == b.words); // the fade over
    CHECK(lit_amount(true, true, 0.3) == 1.0);
    CHECK(lit_amount(false, true, 0.25) == 0.25);
    CHECK(lit_amount(true, false, 0.25) == 0.75);
    std::vector<std::uint32_t> texels;
    const auto w = tiles.texels(k, 20.0, texels);
    ATLAS_REQUIRE(w.has_value());
    CHECK(texels == std::vector<std::uint32_t>{0b0110U, 0b1010U}); // R the new bits, G the old
    // a tile drawn before its first bits takes them from by day: every sample lit in G, its bits in R
    const TileBits day = by_day(b);
    CHECK(day.count == b.count);
    CHECK(day.words == std::vector<std::uint64_t>{~std::uint64_t{0}});
    texels.clear();
    texels_of(
        {.now = std::make_shared<const TileBits>(b), .before = std::make_shared<const TileBits>(day), .weight = 0},
        texels);
    CHECK(texels == std::vector<std::uint32_t>{0b0110U, 0xFFFF'FFFFU});
    tiles.forget(k);
    CHECK(tiles.size() == 0);
}

TEST_CASE("sun: a named moment's tiles are kept on disk and read back") {
    const std::string dir = (std::filesystem::path(ATLAS_TEST_SCRATCH) / "sun-cache").string();
    std::filesystem::remove_all(dir);
    DiskCache cache(dir, 1U << 20U);
    const auto scene = drawn_scene(2, 700);
    const Bucket b = bucket_of(sun_vector(200.0, 40.0), true);
    const std::vector<TileBits> bits = run_all(*scene, b, 2, true);
    const tl::Sha256Digest chunk = *scene->chunk(0);
    CHECK(!cache.load(chunk, 0, b, bits[0].count, true).has_value());
    CHECK(cache.store(chunk, 0, bits[0]));
    const auto back = cache.load(chunk, 0, b, bits[0].count, true);
    ATLAS_REQUIRE(back.has_value());
    CHECK(back->words == bits[0].words);
    CHECK(back->windows);
    CHECK(!cache.load(chunk, 1, b, bits[0].count, true).has_value()); // another level
    CHECK(!cache.load(chunk, 0, bucket_of(sun_vector(201.0, 40.0), true), bits[0].count, true).has_value()); // sun
    CHECK(!cache.load(chunk, 0, b, bits[0].count + 1, true).has_value());                                    // samples
    // a budget of a few files drops the oldest
    const std::uint64_t file = 72 + (8 * bits[0].words.size()); // the head, then the words
    DiskCache small(dir, (3 * file) + 1);
    for (int k = 0; k < 6; ++k) {
        TileBits more = bits[0];
        more.sun = sun_vector(100.0 + k, 30.0);
        CHECK(small.store(chunk, 0, more));
    }
    std::size_t files = 0;
    for (const auto& e : std::filesystem::directory_iterator(dir)) files += e.path().extension() == ".sun" ? 1 : 0;
    CHECK(files <= 3);
    std::filesystem::remove_all(dir);
}

TEST_CASE("sun: the worker publishes the latest request, and a named moment from disk the second time") {
    const std::string dir = (std::filesystem::path(ATLAS_TEST_SCRATCH) / "sun-worker").string();
    std::filesystem::remove_all(dir);
    DiskCache cache(dir);
    BitTiles bits;
    std::atomic<int> ticks{0};
    const auto clock = [&ticks] { return 100.0 + ticks.fetch_add(1); };
    const auto scene = drawn_scene(4, 3000);
    const Bucket b = bucket_of(sun_vector(120.0, 33.0), true);
    std::vector<TileJob> jobs;
    jobs.reserve(4);
    for (std::uint32_t t = 0; t < 4; ++t) jobs.push_back({t, true});
    const std::vector<TileBits> want = run_all(*scene, b, 1, true);
    {
        Worker w(bits, 3, &cache, clock);
        w.request(scene, bucket_of(sun_vector(10.0, 10.0), false), jobs); // replaced by the next if not begun
        w.request(scene, b, jobs);
        w.wait_idle();
        for (std::uint32_t t = 0; t < 4; ++t) {
            const auto v = bits.view(scene->tiles()[t].key, 1e9);
            ATLAS_REQUIRE(v.has_value());
            CHECK(v->now->bucket == b.key);
            CHECK(v->now->words == want[t].words);
        }
        CHECK(w.cached() == 0);
        w.request(scene, b, jobs);
        w.wait_idle();
        CHECK(w.cached() == 4); // every tile from disk
        CHECK(w.runs() >= 2);
    }
    {
        Worker idle(bits, 2, nullptr, clock); // made and stopped with nothing asked
        idle.wait_idle();
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("sun: a run's tiles are published together, at one time, and tell the frame loop once") {
    BitTiles bits;
    const auto scene = drawn_scene(4, 3000);
    std::atomic<int> told{0};
    std::atomic<int> there{0}; // the tiles with bits when last told
    bits.on_publish([&] {
        int n = 0;
        for (std::uint32_t t = 0; t < 4; ++t) n += bits.view(scene->tiles()[t].key, 0.0).has_value() ? 1 : 0;
        there.store(n);
        told.fetch_add(1);
    });
    std::atomic<int> ticks{0};
    const auto clock = [&ticks] { return 100.0 + ticks.fetch_add(1); };
    std::vector<TileJob> jobs;
    jobs.reserve(4);
    for (std::uint32_t t = 0; t < 4; ++t) jobs.push_back({t, true});
    Worker w(bits, 3, nullptr, clock);
    // The first bits: four tiles, one wake, every tile's there by then.
    w.request(scene, bucket_of(sun_vector(120.0, 33.0), false), jobs);
    w.wait_idle();
    CHECK(told.load() == 1);
    CHECK(there.load() == 4);
    // A new bucket: the four swap at the run's one time, so their fades go together, and one wake more.
    w.request(scene, bucket_of(sun_vector(121.0, 33.0), false), jobs);
    w.wait_idle();
    CHECK(told.load() == 2);
    const double swapped = 100.0 + (ticks.load() - 1); // the clock's last time: the run's
    for (std::uint32_t t = 0; t < 4; ++t) {
        const auto at = bits.view(scene->tiles()[t].key, swapped);
        const auto half = bits.view(scene->tiles()[t].key, swapped + (fade_seconds / 2));
        ATLAS_REQUIRE(at.has_value() && half.has_value());
        CHECK(at->weight == 0.0);
        CHECK(half->weight == doctest::Approx(0.5));
    }
}

TEST_CASE("sun: a run stops before its next piece once told, and a cancelled worker publishes nothing of its run, its "
          "next request running as before; cleared, no tile has bits (the sun left out: ENGINE.md's parts)") {
    const auto scene = drawn_scene(4, 3000); // each tile's samples one piece (under 4,096)
    const Bucket b = bucket_of(sun_vector(120.0, 33.0), false);
    std::vector<TileJob> jobs;
    jobs.reserve(4);
    for (std::uint32_t t = 0; t < 4; ++t) jobs.push_back({t, true});
    std::atomic<bool> stop{true};
    std::atomic<int> handed{0};
    const auto count = [&handed](std::uint32_t, const TileBits&) { handed.fetch_add(1); };
    run(*scene, b, jobs, 2, count, &stop); // told before it begins: nothing handed on
    CHECK(handed.load() == 0);
    stop = false;
    run(
        *scene, b, jobs, 1,
        [&](std::uint32_t, const TileBits&) {
            handed.fetch_add(1);
            stop = true; // told as its first tile is done, on the one thread: no piece more
        },
        &stop);
    CHECK(handed.load() == 1);

    BitTiles bits;
    std::atomic<int> told{0};
    bits.on_publish([&told] { told.fetch_add(1); });
    std::atomic<int> ticks{0};
    const auto clock = [&ticks] { return 100.0 + ticks.fetch_add(1); };
    Worker w(bits, 3, nullptr, clock);
    for (int k = 0; k < 8; ++k) {
        // cancelled before it is taken, as it runs, or after it is done: once cancel returns, nothing more comes
        w.request(scene, bucket_of(sun_vector(120.0 + k, 33.0), false), jobs);
        if (k % 2 == 1) std::this_thread::yield();
        w.cancel();
        const int at_cancel = told.load();
        w.wait_idle();
        CHECK(told.load() == at_cancel);
        bits.clear();
        CHECK(bits.size() == 0);
    }
    const Bucket after = bucket_of(sun_vector(130.0, 33.0), false);
    const int before = told.load();
    w.request(scene, after, jobs);
    w.wait_idle();
    CHECK(told.load() == before + 1);
    CHECK(bits.size() == 4);
    for (std::uint32_t t = 0; t < 4; ++t) {
        const auto v = bits.view(scene->tiles()[t].key, 1e9);
        ATLAS_REQUIRE(v.has_value());
        CHECK(v->now->bucket == after.key);
    }
    CHECK(w.run_tiles() >= 4);
    CHECK(w.run_ms() > 0.0);
    bits.clear();
    CHECK(bits.size() == 0);
    CHECK_FALSE(bits.view(scene->tiles()[0].key, 1e9).has_value());

    // A run cancelled as it runs, its first tile done (a named moment's: each tile kept on disk as it is done, so the
    // test sees the run under way): it stops before its next piece, and nothing of what it made is published.
    const std::string dir = (std::filesystem::path(ATLAS_TEST_SCRATCH) / "sun-cancel").string();
    std::filesystem::remove_all(dir);
    {
        DiskCache cache(dir, std::uint64_t{256} << 20U);
        const auto long_scene = drawn_scene(160, 3000); // a piece a tile, one after another on the one thread
        std::vector<TileJob> all;
        all.reserve(160);
        for (std::uint32_t t = 0; t < 160; ++t) all.push_back({t, true});
        BitTiles kept;
        std::atomic<int> published{0};
        kept.on_publish([&published] { published.fetch_add(1); });
        Worker one(kept, 1, &cache, clock);
        const auto files = [&dir] {
            std::error_code ec;
            std::size_t n = 0;
            for (auto it = std::filesystem::directory_iterator(dir, ec);
                 !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
                ++n;
            }
            return n;
        };
        one.request(long_scene, bucket_of(sun_vector(140.0, 33.0), true), all);
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (files() == 0 && std::chrono::steady_clock::now() < until) std::this_thread::yield();
        REQUIRE(files() > 0);
        one.cancel();
        one.wait_idle();
        CHECK(published.load() == 0);
        CHECK(kept.size() == 0);
        CHECK(files() < all.size()); // stopped before its end
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("sun: a run told to wind up before its first piece still makes its first tile whole and hands it on, and no "
          "other") {
    // 6 tiles of 3 pieces each on 2 threads, the wind-up set before the run begins (a run made stale at once, as a
    // stream of requests at a frame's cadence makes each), the last tile asked for first.
    const auto scene = drawn_scene(6, 9000, true);
    const Bucket b = bucket_of(sun_vector(200.0, 6.0), false);
    const std::vector<TileBits> want = run_all(*scene, b, 2, true);
    std::vector<TileJob> jobs;
    for (std::uint32_t t = 6; t-- > 0;) jobs.push_back({t, true});
    const std::size_t first_pieces =
        (std::size_t{scene->tiles()[jobs[0].tile].samples.size()} + piece_samples - 1) / piece_samples;
    REQUIRE(first_pieces == 3);
    const std::atomic<bool> told{true};
    std::mutex m;
    std::vector<std::pair<std::uint32_t, TileBits>> handed;
    const RunEnd end = run(
        *scene, b, jobs, 2,
        [&](std::uint32_t t, TileBits bits) {
            const std::lock_guard lock(m);
            handed.emplace_back(t, std::move(bits));
        },
        nullptr, &told);
    REQUIRE(handed.size() == 1);
    CHECK(handed[0].first == jobs[0].tile);
    CHECK(handed[0].second.words == want[jobs[0].tile].words); // whole, as a whole run makes it
    CHECK(end.late == first_pieces);                           // its own pieces, each begun once told
    CHECK(end.dropped == 0);
}

TEST_CASE("sun: a run a newer request makes stale finishes the tile it is in and begins no other, the rest of that "
          "tile its only pieces once told; it publishes its tiles, the newer run leaves them out, and the newer "
          "scene's bits are a whole run's, word for word") {
    // 48 tiles of 4 pieces each (13,000 to 14,739 samples, windows among them) on 2 threads, a low sun. The run is held
    // at the tests' gate in its tile 12, that tile's first piece taken (Worker::hold_at), and the newer request comes
    // there: no sleep, and no catching it in time. The newer scene holds the same tiles, tile 5's chunk another (so its
    // context: what its scene holds near it), and asks for the first 38 alone, the eye at the other end (its jobs the
    // other way round). The stopped half runs on the library's own default; the base turns the stop off.
    constexpr std::uint32_t count = 48;
    constexpr std::uint32_t kept = 38;
    constexpr std::uint32_t changed = 5;
    constexpr unsigned threads = 2;
    const auto scene = drawn_scene(int{count}, 13000, true);
    const auto newer = drawn_scene(int{count}, 13000, true, int{changed});
    const Bucket b = bucket_of(sun_vector(200.0, 6.0), false);
    std::vector<TileJob> jobs;
    std::size_t pieces = 0;
    std::size_t most = 0; // the most pieces of a tile
    for (std::uint32_t t = 0; t < count; ++t) {
        jobs.push_back({t, true});
        const std::size_t p = (std::size_t{scene->tiles()[t].samples.size()} + piece_samples - 1) / piece_samples;
        pieces += p;
        most = std::max(most, p);
    }
    std::vector<TileJob> newer_jobs;
    for (std::uint32_t t = kept; t-- > 0;) newer_jobs.push_back({t, true});
    REQUIRE(most == 4);
    CHECK(newer->context(changed) != scene->context(changed));
    CHECK(newer->context(changed + 1) == scene->context(changed + 1));

    // A whole run of each, on as many threads: the bits the worker's are held to, and a piece's time (for the message).
    const auto since = [](std::chrono::steady_clock::time_point from) {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    };
    const auto whole_at = std::chrono::steady_clock::now();
    const std::vector<TileBits> want = run_all(*scene, b, threads, true);
    const double whole_ms = since(whole_at);
    const std::vector<TileBits> newer_want = run_all(*newer, b, threads, true);
    for (std::uint32_t t = 0; t < kept; ++t)
        CHECK(newer_want[t].words == want[t].words); // the same tiles, the same bits
    const double piece_ms = whole_ms * threads / static_cast<double>(pieces);

    struct Seen {
        StaleStats stale;                 // the worker's
        double newer_all_ms = 0;          // from the newer request to every bit of the newer scene there
        std::vector<std::uint32_t> first; // the tiles of the first publication (the stale run's), in the scene's order
        std::uint64_t runs = 0;
        std::uint64_t run_tiles = 0;
    };
    constexpr std::size_t held_tile = 12;
    const auto stale_run = [&](bool let_end, Seen& seen) {
        BitTiles bits;
        std::atomic<int> published{0};
        std::mutex m;
        std::vector<std::shared_ptr<const TileBits>> first(count); // the first publication's, on the worker's thread
        bits.on_publish([&] {
            if (published.fetch_add(1) != 0) return;
            const std::lock_guard lock(m);
            for (std::uint32_t t = 0; t < count; ++t) {
                if (const auto v = bits.view(scene->tiles()[t].key, 1e9)) first[t] = v->now;
            }
        });
        std::atomic<int> ticks{0};
        Worker w(bits, threads, nullptr, [&ticks] { return 100.0 + ticks.fetch_add(1); });
        if (let_end) w.stop_stale(false);
        w.hold_at(held_tile, 1);
        w.request(scene, b, jobs);
        ATLAS_REQUIRE(w.wait_held(std::chrono::seconds(60)), "the run never came to the gate");
        const auto asked = std::chrono::steady_clock::now();
        w.request(newer, b, newer_jobs);
        w.let_go();
        w.wait_idle();
        seen.newer_all_ms = since(asked);
        seen.stale = w.stale();
        seen.runs = w.runs();
        seen.run_tiles = w.run_tiles();
        for (std::uint32_t t = 0; t < kept; ++t) {
            const auto v = bits.view(newer->tiles()[t].key, 1e9);
            ATLAS_REQUIRE(v.has_value(), "tile " << t);
            CHECK(v->now->bucket == b.key);
            CHECK(v->now->words == newer_want[t].words);
            CHECK(v->now->context == newer->context(t));
        }
        const std::lock_guard lock(m);
        CHECK(published.load() == 2);
        for (std::uint32_t t = 0; t < count; ++t) {
            if (!first[t]) continue;
            seen.first.push_back(t);
            CHECK(first[t]->bucket == b.key);
            CHECK(first[t]->words == want[t].words); // whole, as a whole run makes it
        }
    };

    Seen stopped;
    stale_run(false, stopped);
    CHECK(stopped.runs == 2);
    CHECK(stopped.stale.stopped == 1);
    // It finished the tile it had begun at the gate and began no other: its tiles, published whole, are its first 13
    // jobs, the tile whose context changed among them, so the newer run makes it again.
    const std::size_t made = stopped.first.size();
    CHECK(made == held_tile + 1);
    REQUIRE(made > changed);
    for (std::size_t k = 0; k < made; ++k) CHECK(stopped.first[k] == k);
    // The newer run left out those it holds with the same context, and made the others alone: no tile made twice but
    // the one whose context changed.
    std::uint64_t same = 0;
    for (std::size_t t = 0; t < std::min<std::size_t>(made, kept); ++t) same += t == changed ? 0 : 1;
    CHECK(stopped.stale.left_out == same);
    CHECK(stopped.run_tiles == made + kept - same);
    // Once told, its threads began the rest of the tile under way (its 3 pieces after the first), and none took the
    // next tile's first: the gate let them go only after the newer request, so each read it before its next piece.
    CHECK(stopped.stale.late == most - 1);
    CHECK(stopped.stale.dropped == 0);

    // The base: the run under way goes to its end, its tiles all made, and the newer run, leaving out what it made,
    // makes again only the tile whose context changed.
    Seen ended;
    stale_run(true, ended);
    CHECK(ended.runs == 2);
    CHECK(ended.stale.stopped == 0);
    CHECK(ended.stale.late == 0);
    CHECK(ended.first.size() == count);
    CHECK(ended.stale.left_out == kept - 1);
    CHECK(ended.run_tiles == count + 1);
    // The stop saves the tiles the stale run had not begun that the newer scene no longer asks for, and no more: those
    // it still asks for, the newer run makes either way.
    CHECK(ended.run_tiles - stopped.run_tiles == count - kept);
    MESSAGE(std::format(
        "a whole run {:.1f} ms ({} pieces on {} threads, a piece {:.2f} ms on the mean); the newer request at the "
        "gate in tile {} (its first piece taken): stopped {:.2f} ms after it, pieces begun once told {}, dropped {}, "
        "{} tiles made and published, {} left out of the newer run, its scene's bits all there {:.1f} ms after the "
        "request; let end, {:.1f} ms after it, {} left out, all there {:.1f} ms after; tiles made in all {} / {}",
        whole_ms, pieces, threads, piece_ms, held_tile, stopped.stale.newer_wait_ms, stopped.stale.late,
        stopped.stale.dropped, made, stopped.stale.left_out, stopped.newer_all_ms, ended.stale.newer_wait_ms,
        ended.stale.left_out, ended.newer_all_ms, stopped.run_tiles, ended.run_tiles));
}

TEST_CASE("sun: a tile's context holds the ladder level it is made at, so its bits made at one level are not there for "
          "it drawn at another") {
    // Chunks' reaches on a row (the grid's units), the march's reach `margin` of them: a and b 20 apart, c alone.
    constexpr std::int32_t margin = 50;
    const auto box = [](std::int32_t west) {
        return tl::GridBox{.south = 0, .west = west, .north = 100, .east = west + 100};
    };
    const auto chunk = [](int k) {
        tl::Sha256Digest d{};
        d[0] = static_cast<std::byte>(k);
        return d;
    };
    const auto at = [](HeldTile t, std::uint8_t level) {
        t.level = level;
        return t;
    };
    const auto of = [](const std::vector<HeldTile>& held, std::size_t own) {
        return contexts(held, own, margin, margin, Region{});
    };
    const HeldTile a{.reach = box(0), .chunk = chunk(1)};
    const HeldTile b{.reach = box(120), .chunk = chunk(2)};
    const HeldTile c{.reach = box(10'000), .chunk = chunk(3)};

    // Alone, taking every cell: at the finest level its chunk (as before the level was hashed: its files on disk
    // kept), at another level another context, each level its own.
    CHECK(of({c}, 1)[0] == c.chunk);
    CHECK(of({at(c, 3)}, 1)[0] != c.chunk);
    CHECK(of({at(c, 3)}, 1)[0] != of({at(c, 4)}, 1)[0]);
    // Beside a tile whose level stays: its own level makes its context another, and the other's holds it.
    const std::vector<tl::Sha256Digest> both = of({a, b}, 2);
    const std::vector<tl::Sha256Digest> a3 = of({at(a, 3), b}, 2);
    CHECK(a3[0] != both[0]);
    CHECK(a3[1] != both[1]);
    // Another pack's tile (after the pack's own) keeps its chunk.
    CHECK(of({a, b}, 1)[1] == b.chunk);

    // c's bits made at the finest level and published by a worker's run: there for c at that level, and not for c
    // drawn at level 3 (the same chunk, alone, every cell), whose samples are made at it.
    pm::PyRandom rnd(5);
    const SunTile fine = drawn_tile(rnd, 8400, 10, 640);
    SunTile coarse = fine;
    coarse.level = 3;
    double maxh = 0.0;
    for (const double h : fine.solids.h) maxh = pm::max(maxh, h);
    const auto at0 = std::make_shared<const Scene>(std::vector{fine}, maxh, of({c}, 1));
    const Scene at3(std::vector{coarse}, maxh, of({at(c, 3)}, 1));
    const Bucket bucket = bucket_of(sun_vector(200.0, 30.0), true);
    BitTiles bits;
    {
        Worker w(bits, 1, nullptr, [] { return 1.0; });
        w.request(at0, bucket, {{.tile = 0}});
        w.wait_idle();
    }
    const TileJob job{.tile = 0};
    CHECK(bits_there(bits, *at0, job, bucket.key, 2.0));
    CHECK_FALSE(bits_there(bits, at3, job, bucket.key, 2.0));
}

TEST_CASE("sun: a tile's context holds its pack's region (the values its samples read), so its bits made in one region "
          "are not there for it in another, and a pack in the port's defaults keeps its contexts") {
    // The level case's row: chunks' reaches (the grid's units), the march's reach `margin` of them, a and b 20 apart,
    // c alone. A pack composed again under its id in another region keeps its tiles' chunks (the region is its style's)
    // while their samples change (Paris's bays on a stone front, a kit's band and eaves, the water's level).
    constexpr std::int32_t margin = 50;
    const auto box = [](std::int32_t west) {
        return tl::GridBox{.south = 0, .west = west, .north = 100, .east = west + 100};
    };
    const auto chunk = [](int k) {
        tl::Sha256Digest d{};
        d[0] = static_cast<std::byte>(k);
        return d;
    };
    const auto of = [](const std::vector<HeldTile>& held, std::size_t own, const Region& region) {
        return contexts(held, own, margin, margin, region);
    };
    const HeldTile a{.reach = box(0), .chunk = chunk(1)};
    const HeldTile b{.reach = box(120), .chunk = chunk(2)};
    const HeldTile c{.reach = box(10'000), .chunk = chunk(3)};
    const Region plain{};

    // Alone, at the finest level, taking every cell: in the defaults its chunk (its files on disk kept), and with each
    // value moved alone, and a kit's two together, a context of its own.
    CHECK(of({c}, 1, plain)[0] == c.chunk);
    const std::array<Region, 7> moved{{{.water_y = -2.0},
                                       {.paris = true},
                                       {.tone = true},
                                       {.no_shadows = true},
                                       {.kit_eaves = 9.5},
                                       {.kit_band = 3.5},
                                       {.kit_eaves = 9.5, .kit_band = 3.5}}};
    std::vector<tl::Sha256Digest> seen{c.chunk};
    for (const Region& r : moved) {
        const tl::Sha256Digest d = of({c}, 1, r)[0];
        CHECK(std::ranges::find(seen, d) == seen.end());
        seen.push_back(d);
    }
    // a kit's eaves of 0 is not no kit
    CHECK(of({c}, 1, Region{.kit_eaves = 0.0})[0] != c.chunk);
    // Beside another of its pack's tiles, both contexts move with the region; another pack's tile keeps its chunk.
    const std::vector<tl::Sha256Digest> both = of({a, b}, 2, plain);
    const std::vector<tl::Sha256Digest> paris = of({a, b}, 2, Region{.paris = true});
    CHECK(paris[0] != both[0]);
    CHECK(paris[1] != both[1]);
    CHECK(of({a, b}, 1, Region{.paris = true})[1] == b.chunk);

    // c's bits made in the defaults and published by a worker's run: there for c in them, and not for c in Paris's
    // values (the same chunk, level and cells), whose samples read the other bays.
    pm::PyRandom rnd(5);
    const SunTile tile = drawn_tile(rnd, 8400, 10, 640);
    double maxh = 0.0;
    for (const double h : tile.solids.h) maxh = pm::max(maxh, h);
    const auto in_plain = std::make_shared<const Scene>(std::vector{tile}, maxh, of({c}, 1, plain));
    const Scene in_paris(std::vector{tile}, maxh, of({c}, 1, Region{.paris = true}));
    const Bucket bucket = bucket_of(sun_vector(200.0, 30.0), true);
    BitTiles bits;
    {
        Worker w(bits, 1, nullptr, [] { return 1.0; });
        w.request(in_plain, bucket, {{.tile = 0}});
        w.wait_idle();
    }
    const TileJob job{.tile = 0};
    CHECK(bits_there(bits, *in_plain, job, bucket.key, 2.0));
    CHECK_FALSE(bits_there(bits, in_paris, job, bucket.key, 2.0));
}

namespace {

/// A strip of `count` tiles drawn from PyRandom(7), tile k of `samples` samples at column 8400 + k of the Westerkerk's
/// L14 row, within 200 m of (k km, 0): beyond the march's reach of one another, so that a tile's bits are its own
/// whatever its scene holds, and only its context tells which neighbours the scene has.
std::vector<std::shared_ptr<const SunTile>> strip_of(int count, int samples) {
    pm::PyRandom rnd(7);
    std::vector<std::shared_ptr<const SunTile>> out;
    out.reserve(static_cast<std::size_t>(count));
    for (int k = 0; k < count; ++k) {
        out.push_back(std::make_shared<const SunTile>(
            drawn_tile(rnd, 8400 + static_cast<std::uint32_t>(k), 60, samples, 1000.0 * k)));
    }
    return out;
}

/// The scene of the strip's tiles [lo, hi), each tile's context its column and whether each neighbour is in the scene,
/// as contexts hashes the chunks within the march's reach of a tile into its own.
std::shared_ptr<const Scene> strip_scene(const std::vector<std::shared_ptr<const SunTile>>& strip, int lo, int hi) {
    std::vector<std::shared_ptr<const SunTile>> parts;
    std::vector<tl::Sha256Digest> chunks;
    double maxh = 0.0;
    for (int k = lo; k < hi; ++k) {
        parts.push_back(strip[static_cast<std::size_t>(k)]);
        for (const double h : parts.back()->solids.h) maxh = pm::max(maxh, h);
        tl::Sha256Digest d{};
        d[0] = static_cast<std::byte>(k & 0xFF);
        d[1] = static_cast<std::byte>(k > lo ? 1 : 0);
        d[2] = static_cast<std::byte>(k + 1 < hi ? 1 : 0);
        d[7] = std::byte{1};
        chunks.push_back(d);
    }
    return std::make_shared<const Scene>(std::move(parts), maxh, std::move(chunks));
}

} // namespace

TEST_CASE("sun: a pan at a frame's cadence, a request each time its scene changes, with stale runs stopped and let "
          "end: the tiles published during it, the longest a visible tile waits for its bits, the visible tiles "
          "drawn by day, and the pan's end to all its bits there") {
    // A strip of 40 tiles of 30,000 samples, the scene the eye's tile, 2 before it and 3 after it visible, and one more
    // each side resident (8 tiles), its bits all there before the pan begins, as a map looked at and then panned; the
    // eye moves a tile along it every `per` frames of 60 a second for 24 tiles. As SunGlobals does at a frame whose
    // scene changed: the tiles gone lose their bits, and the scene's tiles whose bits for the bucket and context are
    // not there are asked for, the visible first, each group nearest the eye first. A step wants three tiles: the one
    // come resident ahead, the one come visible ahead (a neighbour more), and the one left behind at the scene's edge
    // (a neighbour fewer). The second is the one visible: the tile a visible tile's wait is for, the farthest ahead.
    constexpr int count = 40;
    constexpr int scene_tiles = 8;
    constexpr int visible = 6;
    constexpr int steps = 24;
    const auto strip = strip_of(count, 30000);
    const Bucket b = bucket_of(sun_vector(200.0, 6.0), false);
    const auto ms_since = [](std::chrono::steady_clock::time_point from) {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    };
    // A tile's time on a run's threads, from a run of 8.
    const auto tile_ms = [&](unsigned threads) {
        const auto timed = std::chrono::steady_clock::now();
        (void)run_all(*strip_scene(strip, 0, scene_tiles), b, threads, false);
        return ms_since(timed) / scene_tiles;
    };
    const double one_ms = tile_ms(1);
    const double two_ms = tile_ms(2);

    struct Pan {
        std::uint64_t requests = 0;
        std::uint64_t published = 0; // tiles published during the pan
        double longest_wait_ms = 0;  // the longest a visible tile was drawn without its bits for its context
        int longest_wait_at = -1;    // where in the visible six (0 the farthest behind, 5 the farthest ahead)
        std::uint64_t by_day = 0;    // visible tiles drawn by day (no bits), frame by frame, to the last one there
        int most_by_day = 0;         // the most in one frame
        double end_to_all_ms = 0;    // from the pan's last frame to its last scene's bits all there
        std::uint64_t runs = 0;
        std::uint64_t run_tiles = 0; // every run's, to the end
        StaleStats stale;
    };
    const auto pan = [&](bool stop, int per, unsigned threads) {
        Pan p;
        BitTiles bits;
        const auto start = std::chrono::steady_clock::now();
        const auto seconds = [start] {
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        };
        std::atomic<double> last_publish{0.0};
        bits.on_publish([&] { last_publish.store(seconds()); });
        Worker w(bits, threads, nullptr, seconds);
        w.stop_stale(stop);
        // The first scene's bits, all there before the pan's first frame.
        int lo = 1;
        std::shared_ptr<const Scene> scene = strip_scene(strip, lo, lo + scene_tiles);
        std::vector<TileJob> first;
        first.reserve(scene_tiles);
        for (int i = 0; i < scene_tiles; ++i)
            first.push_back({.tile = static_cast<std::uint32_t>(i), .windows = false});
        w.request(scene, b, std::move(first));
        w.wait_idle();
        const std::uint64_t runs_before = w.runs();
        const std::uint64_t tiles_before = w.run_tiles();
        const auto frames_from = std::chrono::steady_clock::now();
        std::vector<double> since(count, -1.0); // when a visible tile was first drawn without its bits (-1: it is not)
        const auto note_wait = [&](int k, double t, int at) {
            const double waited = (t - since[static_cast<std::size_t>(k)]) * 1000.0;
            if (waited > p.longest_wait_ms) {
                p.longest_wait_ms = waited;
                p.longest_wait_at = at;
            }
            since[static_cast<std::size_t>(k)] = -1.0;
        };
        const int frames = steps * per;
        double pan_end = 0.0;
        bool all_there = false;
        for (int f = 0; !all_there; ++f) {
            std::this_thread::sleep_until(frames_from + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                                            std::chrono::duration<double>(f / 60.0)));
            const int eye = 4 + (std::min(f, frames) / per);
            if (eye - 3 != lo) {
                const int was = lo;
                lo = eye - 3;
                for (int k = was; k < was + scene_tiles; ++k) {
                    if (k < lo) {
                        bits.forget(strip[static_cast<std::size_t>(k)]->key); // gone from the scene
                    }
                    // a visible tile left behind unserved: its wait ends as it leaves the view
                    if (k <= lo && since[static_cast<std::size_t>(k)] >= 0) note_wait(k, seconds(), 0);
                }
                scene = strip_scene(strip, lo, lo + scene_tiles);
                std::vector<int> order(scene_tiles);
                for (int i = 0; i < scene_tiles; ++i) order[static_cast<std::size_t>(i)] = i;
                std::ranges::stable_sort(order, {}, [&](int i) {
                    const bool seen = i >= 1 && i <= visible;
                    return std::pair{!seen, std::abs(lo + i - eye)};
                });
                std::vector<TileJob> jobs;
                const double t = seconds();
                for (const int i : order) {
                    const TileJob j{.tile = static_cast<std::uint32_t>(i), .windows = false};
                    if (!bits_there(bits, *scene, j, b.key, t)) jobs.push_back(j);
                }
                if (!jobs.empty()) {
                    w.request(scene, b, std::move(jobs));
                    ++p.requests;
                }
            }
            if (f == frames) {
                pan_end = seconds();
                p.published = w.run_tiles() - tiles_before;
            }
            // What this frame draws its visible tiles with.
            const double t = seconds();
            int by_day = 0;
            bool current_all = true;
            for (int v = 0; v < visible; ++v) {
                const int k = lo + 1 + v;
                const auto view = bits.view(strip[static_cast<std::size_t>(k)]->key, t);
                const bool current = view && view->now->context == scene->context(static_cast<std::size_t>(v) + 1);
                by_day += view ? 0 : 1;
                current_all = current_all && current;
                if (current && since[static_cast<std::size_t>(k)] >= 0) note_wait(k, t, v);
                if (!current && since[static_cast<std::size_t>(k)] < 0) since[static_cast<std::size_t>(k)] = t;
            }
            p.by_day += static_cast<std::uint64_t>(by_day);
            p.most_by_day = std::max(p.most_by_day, by_day);
            if (f >= frames) {
                bool scene_all = current_all;
                for (int i = 0; scene_all && i < scene_tiles; ++i) {
                    const auto view = bits.view(scene->tiles()[static_cast<std::size_t>(i)].key, t);
                    scene_all = view && view->now->context == scene->context(static_cast<std::size_t>(i));
                }
                all_there = scene_all;
                REQUIRE(t - pan_end < 20.0);
            }
        }
        w.wait_idle();
        p.end_to_all_ms = std::max(0.0, last_publish.load() - pan_end) * 1000.0;
        p.runs = w.runs() - runs_before;
        p.run_tiles = w.run_tiles() - tiles_before;
        p.stale = w.stale();
        return p;
    };

    // A step a frame on one thread and on two, and a step every third frame on two: the worker's work of a step (three
    // tiles) against its time, from beyond it to well within it.
    struct Series {
        unsigned threads;
        int per;
    };
    for (const Series s :
         {Series{.threads = 1, .per = 1}, Series{.threads = 2, .per = 1}, Series{.threads = 2, .per = 3}}) {
        CAPTURE(s.threads);
        CAPTURE(s.per);
        const Pan stopped = pan(true, s.per, s.threads);
        const Pan ended = pan(false, s.per, s.threads);
        const double ms = s.threads == 1 ? one_ms : two_ms;
        const double load = 3.0 * ms / (s.per * 1000.0 / 60.0);
        MESSAGE(std::format(
            "a tile every {} frames on {} thread(s) (a step's three tiles {:.1f} times its time; a tile {:.1f} ms): "
            "stopped / let end: requests {} / {}, runs {} / {}, tiles published during the pan {} / {}, made in all "
            "{} / {}, longest visible wait {:.0f} ms (at {}) / {:.0f} ms (at {}), visible tiles drawn by day {} / {} "
            "(most in a frame {} / {}), the pan's end to all there {:.0f} / {:.0f} ms; stopped: {} runs short, {} "
            "left out",
            s.per, s.threads, load, ms, stopped.requests, ended.requests, stopped.runs, ended.runs, stopped.published,
            ended.published, stopped.run_tiles, ended.run_tiles, stopped.longest_wait_ms, stopped.longest_wait_at,
            ended.longest_wait_ms, ended.longest_wait_at, stopped.by_day, ended.by_day, stopped.most_by_day,
            ended.most_by_day, stopped.end_to_all_ms, ended.end_to_all_ms, stopped.stale.stopped,
            stopped.stale.left_out));
    }
}

TEST_CASE("sun: a scene left and come back to within a few frames (a pan back, a pinch across a level), with the run "
          "under way stopped and let end: the tiles made in all against the scene's own, the come-back to rest, and "
          "the scene's tiles left with the bits of the scene left") {
    // Measured, not guarded. A strip of tiles of 30,000 samples; scene A its tiles [0, 8), asked for whole; two frames
    // of 60 a second later scene B: a pan of half a scene ([4, 12): half A's tiles, two of them at an edge of one scene
    // and not the other, so with another context in each) or a pinch across a level (tiles of their own, [20, 28));
    // two frames after that, scene A again. As SunGlobals does at a frame whose scene changed, each request asks for
    // the scene's tiles whose bits for the bucket and context are not there then, and none where all are; the tiles a
    // scene leaves keep their bits (still resident, so soon). A's tiles each made once is no loss: what is made beyond
    // them is the leave's cost, B's tiles and A's made again with B's context. The stop's cost is that, stopped against
    // let end; more than a run's worth (a scene's 8 tiles) is a question for the maintainer. At rest, A's tiles whose
    // bits are not A's are counted too: a run for B under way at the come-back publishes its tiles after A asked, the
    // pan's two at an edge of one scene and not the other among them, made against B, and nothing asks for them again.
    constexpr int count = 28;
    constexpr int scene_tiles = 8;
    const auto strip = strip_of(count, 30000);
    const Bucket b = bucket_of(sun_vector(200.0, 6.0), false);
    const auto ms_since = [](std::chrono::steady_clock::time_point from) {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    };
    struct Back {
        std::uint64_t made = 0; // tiles made in all, every run's
        std::uint64_t runs = 0; // runs in all
        double back_ms = 0;     // from the come-back to the worker's last publication
        int foreign = 0;        // A's tiles whose bits at rest are not A's (made against the scene left)
        StaleStats stale;       // the worker's
    };
    const auto leave_and_back = [&](bool let_end, unsigned threads, int b_lo) {
        Back out;
        BitTiles bits;
        const auto start = std::chrono::steady_clock::now();
        const auto seconds = [start] {
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        };
        std::atomic<double> last_publish{0.0};
        bits.on_publish([&] { last_publish.store(seconds()); });
        Worker w(bits, threads, nullptr, seconds);
        if (let_end) w.stop_stale(false);
        const std::shared_ptr<const Scene> a = strip_scene(strip, 0, scene_tiles);
        const std::shared_ptr<const Scene> away = strip_scene(strip, b_lo, b_lo + scene_tiles);
        const auto ask = [&](const std::shared_ptr<const Scene>& s) {
            std::vector<TileJob> jobs;
            const double t = seconds();
            for (int i = 0; i < scene_tiles; ++i) {
                const TileJob j{.tile = static_cast<std::uint32_t>(i), .windows = false};
                if (!bits_there(bits, *s, j, b.key, t)) jobs.push_back(j);
            }
            if (!jobs.empty()) w.request(s, b, std::move(jobs));
        };
        const auto frames_from = std::chrono::steady_clock::now();
        const auto at_frame = [&](int f) {
            std::this_thread::sleep_until(frames_from + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                                            std::chrono::duration<double>(f / 60.0)));
        };
        ask(a);
        at_frame(2);
        ask(away);
        at_frame(4);
        const double came_back = seconds();
        ask(a);
        w.wait_idle();
        const double t = seconds();
        for (int i = 0; i < scene_tiles; ++i) {
            const TileJob j{.tile = static_cast<std::uint32_t>(i), .windows = false};
            out.foreign += bits_there(bits, *a, j, b.key, t) ? 0 : 1;
        }
        out.made = w.run_tiles();
        out.runs = w.runs();
        out.back_ms = std::max(0.0, last_publish.load() - came_back) * 1000.0;
        out.stale = w.stale();
        return out;
    };

    const auto timed = std::chrono::steady_clock::now();
    (void)run_all(*strip_scene(strip, 0, scene_tiles), b, 1, false);
    const double run_ms = ms_since(timed); // a run of A on one thread
    struct Leave {
        const char* name;
        int b_lo;
    };
    for (const unsigned threads : {1U, 2U}) {
        for (const Leave leave :
             {Leave{.name = "a pan back", .b_lo = 4}, Leave{.name = "a pinch across a level", .b_lo = 20}}) {
            const Back stopped = leave_and_back(false, threads, leave.b_lo);
            const Back ended = leave_and_back(true, threads, leave.b_lo);
            MESSAGE(std::format(
                "{} on {} thread(s) (a run of A {:.0f} ms on one, two frames {:.0f} ms): stopped / let end: tiles made "
                "{} / {} (A's own {}), beyond them {} / {}, the stop's cost {} tiles; runs {} / {}; the come-back to "
                "rest {:.0f} / {:.0f} ms; A's tiles left with B's bits {} / {}; stopped: {} runs short, {} left out",
                leave.name, threads, run_ms, 2000.0 / 60.0, stopped.made, ended.made, scene_tiles,
                static_cast<std::int64_t>(stopped.made) - scene_tiles,
                static_cast<std::int64_t>(ended.made) - scene_tiles,
                static_cast<std::int64_t>(stopped.made) - static_cast<std::int64_t>(ended.made), stopped.runs,
                ended.runs, stopped.back_ms, ended.back_ms, stopped.foreign, ended.foreign, stopped.stale.stopped,
                stopped.stale.left_out));
        }
    }
}
