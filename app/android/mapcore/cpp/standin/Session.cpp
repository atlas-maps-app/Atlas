// The core's session (standin/Session.hpp).
#include "standin/Session.hpp"

#include "base/build_info.hpp"
#include "base/log.hpp"
#include "gpu/Swapchain.hpp"

#include <chrono>
#include <format>
#include <utility>

namespace atlas::standin {

namespace {

[[nodiscard]] std::uint32_t config_bits(const gpu::Configuration& c, bool texture, bool pills, bool ten_bit) noexcept {
    auto b = static_cast<std::uint32_t>(c.config);
    b |= (c.route == gpu::Route::dynamic ? 1U : 0U) << 3;
    b |= (c.form == gpu::FrameForm::onepass ? 1U : 0U) << 4;
    b |= (c.target == gpu::CompositeTarget::direct ? 1U : 0U) << 5;
    b |= (texture ? 1U : 0U) << 6;
    b |= (pills ? 1U : 0U) << 7;
    return (b << frame_flag::config_shift) | (ten_bit ? frame_flag::ten_bit : 0U);
}

/// CLOCK_MONOTONIC in nanoseconds on Android and Linux (std::chrono::steady_clock): Choreographer's clock, and the
/// records'.
[[nodiscard]] std::int64_t now_ns() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

/// The frames the crash guard's frames stage holds (D5.10).
constexpr std::uint32_t guarded_frames = 120;

} // namespace

std::string build_lines() {
    const std::string_view linker = linker_id();
    return std::format("build: {}\nbuild.linker: {}\n", build_info(), linker.empty() ? "none" : linker);
}

std::string guard_lines(const gpu::Started& started) {
    std::string out =
        std::format("guard: {}\n", started.guard_line.empty() ? std::string("clear") : started.guard_line);
    if (!started.discarded_line.empty()) out += started.discarded_line + "\n";
    if (!started.exit.empty() && !started.guard_line.empty())
        out += std::format("guard.exit: {} (how the process that left the marker ended)\n", started.exit);
    for (const std::string& l : started.guard->state()) out += l + "\n";
    return out;
}

gpu::Result<std::unique_ptr<gpu::Output>> SessionWindow::output(const gpu::Device& device, vk::SurfaceKHR surface,
                                                                vk::Extent2D wanted, const gpu::Output* old,
                                                                gpu::Depth depth, gpu::Compression compression) {
    ATLAS_GPU_LET(swapchain, gpu::Swapchain::create(device, surface, wanted, old, depth, compression));
    return std::unique_ptr<gpu::Output>(std::move(swapchain));
}

Session::Session(gpu::Started& started, SessionOptions options)
    : started_(started), options_(std::move(options)), city_(options_.city) {}

Session::~Session() { close(); }

// ---- The window.

bool Session::attach(std::unique_ptr<SessionWindow> window, vk::Extent2D size, std::string& why) {
    release_window(true); // a window attached over another: the old one goes as at a detach
    if (closed_) {
        why = "the core is closed";
        return false;
    }
    // Off for losses alone: one new try now, the window it came on gone (let go of above, or at the detach since); any
    // other off stays for the session.
    if (!session_off_.empty() && off_losses_.load(std::memory_order_relaxed)) try_again();
    if (!session_off_.empty()) {
        why = session_off_;
        return false;
    }
    window_ = std::move(window);
    wanted_ = size;
    // The surface and its queries, at 8 bits: whether the queue presents to it, its capabilities, formats and present
    // modes, and the frame's colour on it.
    why = behind(gpu::Stage::surface, [&]() -> std::string {
        auto surface = window_->surface(*started_.instance);
        if (!surface) return surface.error().text();
        surface_ = std::move(*surface);
        if (!*surface_) {
            // A window without a surface (a host test's offscreen images): the frame's colour decided afresh for it, as
            // a surface's queries decide it for a phone's window (no driver call: the device's facts as read).
            gpu::decide_colour(started_.device->facts());
            return {};
        }
        if (!started_.device->can_present(*surface_)) return "the device's queue cannot present to this surface";
        gpu::collect_surface(started_.device->facts(), started_.device->physical(), *surface_,
                             started_.device->queue_family());
        return {};
    });
    // The bench's stand-in first, should a device's rebuild have left none (8-bit work, outside the colour stage); then
    // the output: for a window come back during VK bench's colour stage, inside the colour stage again.
    if (why.empty() && mode_ == 1) why = make_standin();
    if (why.empty()) why = make_output();
    if (why.empty()) {
        frame_rate_ = tell_frame_rate();
        std::string_view rate = "not available";
        if (frame_rate_ && !fast_refresh_) {
            rate = "60 default";
        } else if (frame_rate_) {
            rate = moving_ ? "120 fixed-source" : "60 fixed-source";
        }
        log::info("vk surface {} x {} transform {} images {} copy-source {} frame-rate {} colour {} compression {}",
                  output_->extent().width, output_->extent().height, vk::to_string(output_->transform()),
                  output_->images().size(), output_->transfer_source() ? "yes" : "no", rate,
                  gpu::colour_name(output_->format()),
                  compression_ == gpu::Compression::off && started_.device->enabled().swapchain_compression_control
                      ? "off"
                      : "the driver's");
        // VK bench's stand-in at once; the app's map at its first frame (renderer_due_)
        if (mode_ == 1) why = make_renderer();
        renderer_due_ = mode_ == 2;
    }
    if (!why.empty()) {
        // Nothing of the window is held: a refused attach has no detach after it, and the colour stage must not stay
        // open on a window that went (a window that comes back attaches afresh). A frame the app's map kept from the
        // last window is not this one's, and waits for the next.
        release_window(true);
        return false;
    }
    return true;
}

void Session::resize(vk::Extent2D size) {
    wanted_ = size;
    remake_output();
}

void Session::remake() { remake_output(); }

void Session::set_compression(gpu::Compression compression) {
    if (compression == compression_) return;
    compression_ = compression;
    remake_output();
}

void Session::detach() { release_window(true); }

void Session::set_moving(bool moving) {
    if (moving == moving_) return;
    moving_ = moving;
    if (fast_refresh_ && window_ && frame_rate_) tell_frame_rate();
}

void Session::set_fast_refresh(bool on) {
    if (on == fast_refresh_) return;
    fast_refresh_ = on;
    if (window_ && frame_rate_) tell_frame_rate();
}

bool Session::tell_frame_rate() {
    // Without the Fast refresh, 60 with default compatibility whether the map moves or not, as alphas up to 27 said.
    return window_->set_frame_rate(fast_refresh_ && moving_ ? 120.0F : 60.0F, fast_refresh_);
}

void Session::release_window(bool keep) {
    renderer_due_ = false;
    if (keep) {
        keep_renderer();
    } else {
        drop_renderer();
    }
    drop_output();
    close_colour(); // nothing of 10 bits is left: a window come back opens it again (make_output)
    if (*surface_) {
        behind(gpu::Stage::surface, [&] {
            surface_.clear();
            return true;
        });
    }
    window_.reset();
    leaving_.store(false, std::memory_order_relaxed); // the window leave spoke of is gone
}

void Session::drop_renderer() {
    if (!renderer_ && !kept_) return;
    // No frames without a renderer: the frames stage ends with it (its marker taken by the pipelines stage's, then
    // gone), and the next renderer's first draw opens it again. So no marker stays on disk while nothing is drawn: the
    // window gone, mode 0.
    guarding_ = false;
    behind(gpu::Stage::pipelines, [&] {
        if (renderer_) renderer_->drain();
        renderer_.reset();
        kept_.reset(); // drained as the window went
        return true;
    });
}

void Session::keep_renderer() {
    if (!renderer_) return; // none drawn: one kept from an earlier window stays
    // The app's map at 8 bits, its frame whole and holding its parts apart: the rest of it stays for the next window.
    // VK bench's stand-in holds none apart; a 10-bit frame goes whole, before the colour stage closes.
    if (mode_ != 2 || colour_open() || !renderer_->keeps()) {
        drop_renderer();
        return;
    }
    // Nothing is drawn while no window is attached: the frames stage ends here, its marker taken by the pipelines
    // stage's, which goes once the targets have (no marker on disk until the next window's first draw).
    guarding_ = false;
    behind(gpu::Stage::pipelines, [&] {
        renderer_->release_targets();
        return true;
    });
    kept_ = std::move(renderer_);
}

void Session::drop_output() {
    if (!output_) return;
    behind(gpu::Stage::surface, [&] {
        release_output();
        return true;
    });
}

void Session::release_output() {
    if (!output_) return;
    const std::string colour = gpu::colour_name(output_->format());
    const gpu::Announced named = gpu::announce_release(
        {.kind = "swapchain", .detail = colour, .ten_bit = gpu::ten_bit(output_->format())}, started_.guard.get());
    output_.reset();
}

std::string Session::make_output() {
    if (!window_) return "no surface is attached";
    gpu::Facts& facts = started_.device->facts();
    if (depth_ == gpu::Depth::deepest) {
        // VK bench's colour stage: it opens, and the device is asked about 10 bits inside it; then the output at 10
        // bits is made inside it, where the device can draw the frame in them on this surface.
        open_colour();
        if (!colour_open()) {
            // No stage, no 10 bits: the frame takes its 8, saying why.
            facts.deepest = facts.colour;
            facts.deepest.reason = "VK bench's colour stage could not open (its pipeline cache could not be made)";
        } else if (facts.deepest.ten_bit()) {
            const vk::Format asked = facts.deepest.format;
            auto made = behind(gpu::Stage::surface, [&] {
                return window_->output(*started_.device, *surface_, wanted_, nullptr, gpu::Depth::deepest,
                                       compression_);
            });
            if (made) {
                take_output(std::move(*made));
                output_error_.clear();
                facts.deepest = output_->colour();
                if (output_->colour().ten_bit()) return {};
                // An 8-bit one after all (the window's formats are not the ones the facts read): nothing of 10 bits is
                // alive, so the stage closes, and the output stays, the frame's 8 bits outside it.
                close_colour();
                depth_ = gpu::default_depth;
                return {};
            }
            // Refused by the driver: nothing of 10 bits came of it, and the frame takes its 8 bits instead.
            facts.deepest = facts.colour;
            facts.deepest.reason = std::format("the driver refused a swapchain of {} ({}): 8 bits",
                                               gpu::colour_name(asked), made.error().text());
            log::warn("vk swapchain: {}", facts.deepest.reason);
        }
        // Nothing of 10 bits is made: the stage closes, and the frame's 8-bit output is made in its place, outside.
        close_colour();
        depth_ = gpu::default_depth;
    }
    auto made = behind(gpu::Stage::surface, [&] {
        return window_->output(*started_.device, *surface_, wanted_, nullptr, depth_, compression_);
    });
    if (!made) {
        output_error_ = made.error().text();
        return output_error_;
    }
    take_output(std::move(*made));
    output_error_.clear();
    note_colour();
    return {};
}

void Session::take_output(std::unique_ptr<gpu::Output> made) {
    output_ = std::move(made);
    output_->give_up_when(&leaving_);
}

void Session::remake_output() {
    if (!window_ || !started_.device || closed_) return;
    // None for a window going (leave): a resize posted before its destroy, or the remake of a frame that came back out
    // of date once the word was said, would make a swapchain on it inside the detach's wait, and where the driver
    // refused one, the frame kept for the next window would go with it.
    if (leaving_.load(std::memory_order_relaxed)) return;
    if (!output_) {
        // None to make again (refused before): one afresh, the colour stage opening for it at 10 bits (the renderer
        // went with the last one).
        if (std::string why = make_output(); !why.empty()) log::error("vk swapchain: {}", why);
        return;
    }
    std::string why;
    // A new frame (a new size, or the old output out of date): the frames stage ends with the old one, and the new
    // one's first draws open it again under its name.
    new_frame();
    // The old output is retired by the call that makes the new one, and goes once that returns, made or refused:
    // announced as it goes (a 10-bit one inside the colour stage, an 8-bit one inside the surface stage), after the new
    // one's making, which is the stage's alone.
    behind(gpu::Stage::surface, [&] {
        if (renderer_) renderer_->drain();
        auto made = window_->output(*started_.device, *surface_, wanted_, output_.get(), depth_, compression_);
        release_output();
        if (made) {
            take_output(std::move(*made));
        } else {
            why = made.error().text();
        }
        return true;
    });
    if (!why.empty()) {
        output_error_ = why;
        log::error("vk swapchain: {}", why);
        // Nothing to draw into: the frame goes, and with it the last of 10 bits (the old output went above), so the
        // colour stage closes; the next step that needs an output makes one (make_output), the stage opening for it.
        // The app's map makes its frame afresh at the first frame into that one, as after an attach (renderer_due_).
        drop_renderer();
        close_colour();
        renderer_due_ = mode_ == 2;
        return;
    }
    output_error_.clear();
    note_colour();
    if (depth_ == gpu::Depth::deepest && !output_->colour().ten_bit()) {
        // Made again at 8 bits after all (the window's formats changed): the 10-bit frame goes inside the colour stage,
        // which then closes, and the next step draws the frame at 8 outside it.
        drop_renderer();
        close_colour();
        depth_ = gpu::default_depth;
        return;
    }
    if (renderer_) {
        auto retargeted = behind(gpu::Stage::pipelines, [&] { return renderer_->retarget(*output_); });
        if (!retargeted) {
            // The frame goes, and the app's map makes it afresh at the next frame, as after an attach (renderer_due_):
            // once, as there; refused again, the map is off for the session (draw_frame).
            log::error("vk retarget: {}", retargeted.error().text());
            drop_renderer();
            renderer_due_ = mode_ == 2;
        }
    }
}

void Session::new_frame() noexcept {
    guarding_ = false;
    presented_ = 0;
}

void Session::open_colour() {
    if (colour_cache_ || closed_) return;
    started_.guard->enter_colour();
    // The 10-bit frame's pipelines are made through a cache of the stage's own, which goes with it (close_colour): the
    // pipeline cache on disk never holds a 10-bit pipeline, so its writes are the cache stage's.
    auto cache =
        gpu::PipelineCache::open(started_.device->handle(), started_.device->facts(), {}, options_.spirv, false);
    if (!cache) {
        log::error("vk colour stage: {}", cache.error().text());
        started_.guard->leave_colour();
        return;
    }
    colour_cache_ = std::make_unique<gpu::PipelineCache>(std::move(*cache));
    // The device asked about 10 bits (their formats, a tiler's lazily allocated samples), inside the stage.
    started_.device->check_ten_bit();
}

void Session::leave_ten_bits() {
    if (depth_ == gpu::default_depth && !colour_open()) return;
    drop_renderer();
    drop_output();
    close_colour();
    depth_ = gpu::default_depth;
}

void Session::close_colour() {
    if (!colour_cache_) return;
    if (standin_) standin_->use_prepare_cache(nullptr);
    {
        const gpu::Announced named = gpu::announce_release(
            {.kind = "cache", .detail = "(the colour stage's)", .ten_bit = true}, started_.guard.get());
        colour_cache_.reset();
    }
    started_.guard->leave_colour();
}

void Session::note_colour() {
    if (!output_ || !started_.device) return;
    gpu::Facts& facts = started_.device->facts();
    (depth_ == gpu::Depth::deepest ? facts.deepest : facts.colour) = output_->colour();
}

// ---- VK bench.

std::string Session::make_standin() {
    if (standin_) return {};
    // Its fixed pipelines and modules, the city's buffers and the atlas are 8-bit work: a crash in them is the
    // pipelines stage's (Vulkan's ladder), never 10 bits'. Every step makes it before an output of 10 bits opens the
    // colour stage; only one a device's rebuild failed to make again can be missing inside it, and it waits for the
    // stage's end.
    if (colour_open()) return "the stand-in is made at 8 bits, outside VK bench's colour stage";
    std::string why = behind(gpu::Stage::pipelines, [&]() -> std::string {
        if (!city_) city_ = std::make_shared<const City>(City::generate());
        auto standin = StandIn::create(*started_.device, *started_.cache, city_, started_.guard.get());
        if (!standin) return standin.error().text();
        standin_ = std::move(*standin);
        return {};
    });
    // Its pipelines written back before any frame's, so that the write a VK bench cell's frame makes (under the cell's
    // marker) holds that frame's pipelines alone as new.
    if (why.empty()) save_cache();
    return why;
}

std::string Session::make_renderer() {
    if (!output_) return output_error_.empty() ? "no swapchain" : "no swapchain: " + output_error_;
    // The app's map draws what it made (Session::map); VK bench, its stand-in.
    const bool map = mode_ == 2;
    if (map && (map_ == nullptr || !map_->made())) return "the map has nothing to draw with";
    if (!map) {
        if (std::string why = make_standin(); !why.empty()) return why;
    }
    gpu::Content& content = map ? map_->content() : *standin_;
    const bool colour = colour_open();
    new_frame(); // a new frame: its first draws are guarded (the frames stage), under its name
    if (map && kept_) {
        // The frame the map kept as the last window went (keep_renderer): its targets made again for this output, as
        // a resize makes them, no module and no pipeline where the output has the formats the frame was made for
        // (otherwise it is made again whole, as for another format: gpu::Renderer::retarget). Refused, it goes, and a
        // new one is made in its place.
        auto back = behind(gpu::Stage::pipelines, [&] {
            renderer_ = std::move(kept_);
            return renderer_->retarget(*output_);
        });
        if (back) {
            log_configuration();
            save_cache(); // nothing new where no pipeline was made: nothing written
            return {};
        }
        log::error("vk retarget: {}", back.error().text());
        drop_renderer();
    }
    std::string why = behind(gpu::Stage::pipelines, [&]() -> std::string {
        if (!map) {
            // In the colour stage the 10-bit frame's pipelines go through the stage's own cache.
            standin_->use_prepare_cache(colour ? colour_cache_.get() : nullptr);
            standin_->set_pills(pills_);
        }
        auto renderer = gpu::Renderer::create(*started_.device, *output_, content, config_, started_.guard.get());
        if (!renderer) return renderer.error().text();
        renderer_ = std::move(*renderer);
        return {};
    });
    if (!why.empty()) return why;
    if (!map && first_pipelines_ms_ < 0) {
        // This launch's first pipelines, from the cache file as the start found it (a first launch has none).
        first_pipelines_ms_ = standin_->pipelines_ms();
        first_pipelines_ = standin_->pipeline_count();
    }
    log_configuration();
    save_cache();
    return {};
}

std::string Session::bench(int mode, const gpu::Configuration& config, std::uint32_t flags) {
    if (closed_) return "the core is closed";
    if (!session_off_.empty()) return session_off_;
    if (mode == 0) {
        // The app's map is not VK bench's to switch off.
        if (mode_ == 2) return {};
        // VK bench off (its end, or the app leaving: VkBenchScreen's pause), whatever configuration it names: the
        // renderer goes, and out of VK bench's colour stage its 10-bit output too, the stage closing after them. No
        // output is made in their place (the next step that draws makes the one it needs), so nothing reaches the
        // driver but what goes.
        mode_ = 0;
        drop_renderer();
        leave_ten_bits();
        return {};
    }
    const gpu::Facts& facts = started_.device->facts();
    if (!facts.supports(config.config))
        return std::format("this device has no configuration {}", gpu::name_of(config.config));
    if (config.route == gpu::Route::dynamic && !started_.device->enabled().local_read)
        return "this device has no dynamic rendering with local reads";
    // A VK bench cell whose work the driver crashed in (the crash guard turned it off for this driver and build): not
    // drawn, nothing made for it, and VK bench goes on without it. The facts' pick is never refused so: it follows
    // Vulkan's ladder.
    if (const std::string off = started_.guard->cell_off(config); !off.empty())
        return std::format("off (the driver crashed in it: {})", off);
    // VK bench's colour stage: 10 bits where the surface offers them in sRGB, the device draws the frame in them and
    // the crash guard has not turned them off for this driver and build (after its crash in this stage); everything
    // else at the frame's 8.
    const bool ten = mode == 1 && (flags & bench_flag::ten_bit) != 0;
    if (ten && !facts.ten_bit_off.empty()) return "10 bits are off for this driver and build: " + facts.ten_bit_off;
    if (ten && !facts.deepest.ten_bit()) return "no 10 bits here: " + facts.deepest.reason;
    // The stand-in draws into the window: with none attached (gone with an app switch or the screen off, Android 10 to
    // 13's SurfaceView following its visibility) there is nothing to draw in, and nothing changes; a window that comes
    // back draws the bench as it was (attach).
    if (!window_) return "no surface is attached (the window went away)";
    const gpu::Depth depth = ten ? gpu::Depth::deepest : gpu::default_depth;
    if (mode_ == 2) drop_renderer(); // the app's map leaves the window to VK bench (Session::map brings it back)
    mode_ = mode;
    config_ = config;
    pills_ = (flags & bench_flag::pills) != 0;
    texture_ = (flags & bench_flag::texture) != 0;
    // A renderer of the other depth goes first, in its stage.
    if (depth != depth_) drop_renderer();
    if (depth != depth_) {
        // The other depth's output goes in its own stage (the surface stage's at 8 bits, the colour stage's at 10), and
        // the colour stage closes once nothing of 10 bits is left (out of it: the 10-bit frame and output went above,
        // inside it, and its cache goes). The output is made again below at the depth asked for: into the colour
        // stage, it opens and the device is asked about 10 bits inside it; one that cannot draw the frame in them after
        // all, or a driver that refuses the 10-bit swapchain, closes it again, nothing of 10 bits made, and the frame
        // stays at 8 (make_output). So the stage holds 10-bit work alone.
        drop_output();
        close_colour();
        depth_ = depth;
    }
    // The stand-in before any output of 10 bits: its shared objects are 8-bit work, outside the colour stage.
    if (std::string why = make_standin(); !why.empty()) return why;
    std::string unmade; // why no output could be made, if none could
    // The output at the depth asked for, or one that could not be made before (a remake, a rebuild after a loss, mode
    // 0 out of the colour stage).
    if (!output_) unmade = make_output();
    if (!unmade.empty()) log::error("vk swapchain: {}", unmade);
    if (ten && !facts.deepest.ten_bit()) return "no 10 bits here: " + facts.deepest.reason;
    if (!output_) return output_error_.empty() ? "no swapchain" : "no swapchain: " + output_error_;
    if (ten && !output_->colour().ten_bit()) return "no 10 bits here: " + output_->colour().reason;
    if (!renderer_) return make_renderer();
    standin_->set_pills(pills_);
    if (renderer_->configuration() == config_) {
        // Drawn already (a host switch's attach made it for this configuration): its pipelines stand, made once.
        log_configuration();
        return {};
    }
    // A new frame: the frames stage ends with the old one (whose first 120 may not have passed: VK bench's short cells,
    // a slow phone), so that its marker never names the configuration drawn before; the new one's first draws open it
    // again under its own name.
    new_frame();
    auto done = behind(gpu::Stage::pipelines, [&] { return renderer_->reconfigure(config_); });
    if (!done) {
        drop_renderer();
        return done.error().text();
    }
    log_configuration();
    // Its pipelines written back now, as a new renderer's are (make_renderer): the write that first holds a VK bench
    // cell's pipelines is the cell's, under its marker.
    save_cache();
    return {};
}

std::string Session::pipelines() { return time_pipelines(); }

// ---- The app's map (K11).

std::string Session::map(SessionMap* map, bool texture) {
    if (closed_) return "the core is closed";
    if (!session_off_.empty()) return session_off_;
    if (map != map_ && map_ != nullptr) {
        // Another map, or none: the one drawn goes first, its renderer and what it drew with.
        if (mode_ == 2) {
            drop_renderer();
            mode_ = 0;
        }
        release_map();
    }
    map_ = map;
    if (map_ == nullptr) return {};
    if (mode_ == 1) {
        // VK bench gives the window back: its frame goes, and out of its colour stage everything of 10 bits.
        drop_renderer();
        leave_ten_bits();
    }
    if (mode_ == 2 && texture_ != texture) drop_renderer(); // another host: a new frame, logged as such
    mode_ = 2;
    config_ = started_.device->facts().choice;
    pills_ = false;
    texture_ = texture;
    if (!map_->made()) {
        map_->set_gpu_noise(noise_off().empty());
        std::string why = behind(gpu::Stage::pipelines,
                                 [&] { return map_->make(*started_.device, *started_.cache, started_.guard.get()); });
        if (!why.empty()) return why;
    }
    if (!window_) return {}; // drawn once a window is attached
    if (!output_) {
        if (std::string why = make_output(); !why.empty()) return why;
    }
    // the renderer at the map's first frame, as after an attach (renderer_due_)
    if (!renderer_) renderer_due_ = true;
    return {};
}

void Session::release_map() {
    if (map_ == nullptr || !map_->made()) return;
    behind(gpu::Stage::pipelines, [&] {
        map_->release(started_.guard.get());
        return true;
    });
}

std::string Session::time_pipelines() {
    if (!renderer_ || !output_ || !city_) return "vkbench pipelines: no frame is drawn (the bench is off)";
    if (colour_open()) return "vkbench pipelines: not timed in the colour stage (its pipelines are 10-bit ones)";
    save_cache();
    struct Made {
        double ms = 0;
        std::uint32_t count = 0;
        std::size_t bytes = 0;
    };
    // The stand-in's pipelines for the configuration drawn now, made again by a stand-in of their own, from a cache of
    // their own: empty (as a first launch makes them, though the driver may keep shaders this process compiled), or
    // loaded from the cache file as it is saved now (as the next launch makes them). The cache is made and goes in the
    // cache stage, the stand-in in the pipelines stage, each named as it goes.
    gpu::PipelineWatch* watch = started_.guard.get();
    auto make = [&](bool from_file) -> gpu::Result<Made> {
        std::optional<gpu::PipelineCache> cache;
        std::string refused;
        behind(gpu::Stage::cache, [&] {
            auto opened = gpu::PipelineCache::open(started_.device->handle(), started_.device->facts(),
                                                   from_file ? options_.cache_file : std::filesystem::path(),
                                                   options_.spirv, from_file);
            if (opened) {
                cache.emplace(std::move(*opened));
            } else {
                refused = opened.error().text();
            }
            return true;
        });
        if (!cache) return gpu::fail(refused);
        const gpu::PipelineCache& timing = *cache;
        auto made = behind(gpu::Stage::pipelines, [&]() -> gpu::Result<Made> {
            auto standin = StandIn::create(*started_.device, timing, city_, watch);
            if (!standin) return std::unexpected(std::move(standin.error()));
            const gpu::Result<void> prepared = (*standin)->prepare(renderer_->pass(), *output_);
            const Made m{.ms = (*standin)->pipelines_ms(),
                         .count = (*standin)->pipeline_count(),
                         .bytes = timing.loaded_bytes()};
            {
                const gpu::Announced named =
                    gpu::announce_release({.kind = "standin", .detail = "(the pipelines' timing's)"}, watch);
                standin->reset();
            }
            if (!prepared) return std::unexpected(prepared.error());
            return m;
        });
        behind(gpu::Stage::cache, [&] {
            const gpu::Announced named = gpu::announce_release(
                {.kind = "cache",
                 .detail = from_file ? "(the pipelines' timing's, from the file)" : "(the pipelines' timing's, empty)"},
                watch);
            cache.reset();
            return true;
        });
        return made;
    };
    const auto cold = make(false);
    const auto warm = make(true);
    const auto ms = [](const gpu::Result<Made>& m) {
        return m ? std::format("{:.1f} ms ({} made)", m->ms, m->count) : "failed: " + m.error().text();
    };
    return std::format("vkbench pipelines: this launch {:.1f} ms ({} made, cache file {}); again from an empty "
                       "cache {}; again from the cache file {}{}",
                       first_pipelines_ms_ < 0 ? 0.0 : first_pipelines_ms_, first_pipelines_,
                       started_.cache ? started_.cache->status() : std::string("none"), ms(cold), ms(warm),
                       warm ? std::format(" ({} bytes)", warm->bytes) : std::string());
}

void Session::log_configuration() const {
    const gpu::Facts& f = started_.device->facts();
    const gpu::Enabled& e = started_.device->enabled();
    log::info("vk config {} route={} frame={} host={} target={} pills={} colour={}", gpu::name_of(config_.config),
              gpu::name_of(config_.route), gpu::name_of(config_.form), texture_ ? "texture" : "surface",
              gpu::name_of(config_.target), pills_ ? "on" : "off",
              output_ ? gpu::colour_name(output_->format()) : std::string("none"));
    log::info("vk path samples={} lazy={} depth={} sync2={} timing={} shaderfma={} route={} cache={} pipelines "
              "{:.1f} ms ({} made) hint={}",
              static_cast<int>(config_.samples()), config_.lazy() ? "yes" : "no",
              f.depth_stencil == vk::Format::eD24UnormS8Uint ? "d24s8" : "d32s8", e.synchronization2 ? "yes" : "no",
              e.display_timing ? "yes" : "no", e.shader_fma ? "yes" : "no",
              standin_ && standin_->composite_glsl() ? "glsl" : "direct",
              started_.cache && started_.cache->hit() ? "hit" : "miss", standin_ ? standin_->pipelines_ms() : 0.0,
              standin_ ? standin_->pipeline_count() : 0U, hint_);
}

// ---- Frames.

bool Session::drawing() const noexcept {
    const bool content = mode_ == 2 ? map_ != nullptr && map_->ready() : standin_ != nullptr;
    const bool renderer = renderer_ != nullptr || (renderer_due_ && mode_ == 2);
    return !closed_ && renderer && content && output_ != nullptr && session_off_.empty();
}

Drawn Session::draw(const style::CameraState& camera, const FrameTimes& times) {
    // none on a window going (leave): the detach behind this frame lets go of it
    if (!drawing() || leaving_.load(std::memory_order_relaxed)) {
        note_not_drawing();
        return {};
    }
    // health's stuck frame: how long this one has run, until it returns
    frame_since_ns_.store(now_ns(), std::memory_order_relaxed);
    Drawn d = draw_frame(camera, times);
    frame_since_ns_.store(0, std::memory_order_relaxed);
    return d;
}

void Session::note_not_drawing() {
    std::string why = not_drawing_why();
    const std::scoped_lock lock(records_mutex_);
    ++not_drawn_;
    not_drawn_why_ = std::move(why);
}

std::string Session::not_drawing_why() const {
    if (closed_) return "the core is closed";
    if (leaving_.load(std::memory_order_relaxed)) return "the window is going";
    if (!session_off_.empty()) return "the map is off: " + session_off_;
    if (output_ == nullptr) return "no surface";
    if (mode_ == 2) return map_ == nullptr ? "no map" : "the map is not ready";
    return standin_ == nullptr ? "nothing to draw" : "no renderer";
}

Drawn Session::draw_frame(const style::CameraState& camera, const FrameTimes& times) {
    Drawn d;
    if (!renderer_) {
        // the map's first frame: its renderer now, on the frame's thread (renderer_due_)
        renderer_due_ = false;
        if (std::string why = make_renderer(); !why.empty()) {
            turn_off_session("the map's frame could not be made: " + why);
            return d;
        }
    }
    const std::int64_t start = now_ns();
    if (epoch_ns_ == 0) epoch_ns_ = start;
    if (presented_ < guarded_frames && !guarding_) {
        // The frame drawn, named in the frames stage's marker as a release names it: a crash in its first draws says
        // which configuration and colour it was.
        started_.guard->set_drawing(std::format("frame (configuration {} {})", gpu::name_of(renderer_->configuration()),
                                                gpu::colour_name(output_->format())));
        started_.guard->enter(gpu::Stage::frames);
        guarding_ = true;
    }
    const double seconds = static_cast<double>(start - epoch_ns_) / 1e9;
    if (mode_ == 2) {
        map_->next(camera, seconds);
        if (map_->noise_due(camera) && !colour_open()) {
            // The screen fields of a size the disk does not hold, on the GPU, behind the guard's noise stage: the
            // frame waits for them, and draws with them. A device lost in it turns the GPU's noise off for the session
            // (the frame below finds the loss, and the map made again on the new device takes the CPU's).
            if (!behind(gpu::Stage::noise, [&] { return map_->make_noise(camera); })) {
                noise_lost_ = true;
                log::error("vk fields: the device was lost making them on the GPU: the CPU makes them this session");
            }
        }
    } else {
        standin_->set_camera(camera);
        standin_->set_time(seconds);
    }
    auto report = renderer_->draw(static_cast<std::uint64_t>(times.present_ns > 0 ? times.present_ns : 0));
    if (!report || report->status == gpu::Acquired::lost) {
        const bool failed = !report && report.error().code != vk::Result::eErrorDeviceLost;
        if (failed) {
            log::error("a frame failed: {}", report.error().text());
            {
                const std::scoped_lock lock(records_mutex_);
                ++failed_frames_;
                failed_why_ = report.error().text();
            }
            // Recorded and never submitted (gpu::Renderer::unsubmitted): what the frame's recording moved on is not
            // what the GPU holds (the passes' kept results, the layouts they track, the uploads they let go of, the
            // output's image and its semaphore), and only what a lost device's path makes again agrees with it again.
            if (!renderer_->unsubmitted()) return d;
            log::error("vk frame {} was recorded and not submitted: made again as after a lost device",
                       renderer_->frame_count());
        }
        device_lost(failed); // a failed frame comes this far only recorded and not submitted
        d.rebuilt = true;
        return d;
    }
    const std::int64_t end = now_ns();
    FrameRecord& r = d.record;
    r.frame = report->number;
    r.vsync_ns = times.vsync_ns;
    r.start_ns = start;
    r.end_ns = end;
    r.desired_ns = times.present_ns;
    d.wait_ns = static_cast<std::int64_t>(report->wait_ms * 1e6);
    r.gpu_frame = report->gpu.frame;
    r.gpu_ms = static_cast<float>(report->gpu.total_ns / 1e6);
    r.gpu_main_ms = static_cast<float>(report->gpu.main_ns / 1e6);
    r.gpu_offscreen_ms = static_cast<float>(report->gpu.offscreen_ns / 1e6);
    r.gpu_after_ms = static_cast<float>(report->gpu.after_ns / 1e6);
    if (mode_ == 2) {
        const MapCounts m = map_->counts();
        r.record_ms = static_cast<float>(m.record_ms);
        r.prepare_ms = static_cast<float>(m.stage_f_ms);
        r.draws = m.draws;
        r.triangles_k = static_cast<std::uint32_t>(m.triangles / 1000);
    } else {
        const Counters& c = standin_->counters();
        r.record_ms = static_cast<float>(c.record_ms - c.ranks_ms);
        r.prepare_ms = static_cast<float>(c.ranks_ms);
        r.draws = c.draws;
        r.triangles_k = static_cast<std::uint32_t>(c.triangles / 1000);
    }
    r.fragments_k = static_cast<std::uint32_t>(report->gpu.fragments / 1000);
    r.flags = (report->gpu.valid ? frame_flag::gpu : 0U) | (guarding_ ? frame_flag::guarded : 0U) |
              config_bits(config_, texture_, pills_, output_->colour().ten_bit());
    d.stale = report->status == gpu::Acquired::out_of_date || report->status == gpu::Acquired::suboptimal;
    if (report->status == gpu::Acquired::out_of_date || report->status == gpu::Acquired::timeout)
        r.flags |= frame_flag::skipped;
    push_record(r);
    if (guarding_ && ++presented_ >= guarded_frames) {
        // The renderer's first 120 frames passed: the frames stage's marker goes, and the frame loop's per-frame calls
        // run unmarked from here (D5.10) until a frame is made again (a configuration, a size, a device); everything
        // else stays behind its stage. The session's first 120 write the pipeline cache back.
        started_.guard->leave();
        guarding_ = false;
        if (!first_frames_saved_) {
            first_frames_saved_ = true;
            save_cache();
        }
    }
    if (options_.ci_log) {
        log::info("vk frame {} {:.2f} gpu {:.2f}", r.frame, static_cast<double>(end - start) / 1e6,
                  static_cast<double>(r.gpu_ms));
    }
    d.drawn = true;
    return d;
}

void Session::rest() {
    if (closed_) return;
    if (guarding_) {
        started_.guard->leave();
        guarding_ = false;
    }
    // Inside VK bench's colour stage nothing is drawn now either: the stage is left as mode 0 leaves it (the 10-bit
    // frame and output go, then it closes), so no marker stays on disk while the frame loop rests.
    leave_ten_bits();
}

bool Session::trim(int level) {
    const bool hidden = level >= trim_ui_hidden;
    if (hidden) rest();
    save_cache();
    return hidden;
}

void Session::push_record(const FrameRecord& r) {
    // The display's own presentation times (VK_GOOGLE_display_timing) for earlier frames still in the ring.
    timings_.clear();
    if (output_) output_->past_timings(timings_);
    const std::scoped_lock lock(records_mutex_);
    for (const gpu::PresentedTiming& t : timings_) {
        for (std::uint64_t i = published_; i < write_; ++i) {
            FrameRecord& old = ring_[i % ring_.size()];
            if (static_cast<std::uint32_t>(old.frame) == t.present_id) {
                old.presented_ns = static_cast<std::int64_t>(t.actual_ns);
                old.flags |= frame_flag::presented;
            }
        }
    }
    ring_[write_ % ring_.size()] = r;
    ++write_;
    ++count_;
    // A record is final once the display has said when it showed it, or eight frames later.
    while (published_ < write_ &&
           ((ring_[published_ % ring_.size()].flags & frame_flag::presented) != 0 || write_ - published_ > 8)) {
        ++published_;
    }
    if (read_ + ring_.size() < write_) read_ = write_ - ring_.size(); // a reader too slow loses the oldest
}

void Session::publish_records() {
    const std::scoped_lock lock(records_mutex_);
    published_ = write_;
}

std::size_t Session::records(FrameRecord* out, std::size_t capacity) {
    const std::scoped_lock lock(records_mutex_);
    std::size_t n = 0;
    while (read_ != published_ && n < capacity) {
        out[n++] = ring_[read_ % ring_.size()];
        ++read_;
    }
    return n;
}

std::string Session::stats() const {
    FrameRecord r{};
    {
        const std::scoped_lock lock(records_mutex_);
        if (count_ == 0) return "vk no frames";
        r = ring_[(write_ + ring_.size() - 1) % ring_.size()];
    }
    // The allocator's own books: no driver call.
    const double graphics_mb = started_.device ? static_cast<double>(started_.device->memory().allocated()) / 1e6 : 0;
    return std::format(
        "vk frame {} cpu {:.2f} ms gpu {:.2f} ms record {:.2f} ms draws {} triangles {}k graphics {:.1f} MB", r.frame,
        static_cast<double>(r.end_ns - r.start_ns) / 1e6, static_cast<double>(r.gpu_ms),
        static_cast<double>(r.record_ms), r.draws, r.triangles_k, graphics_mb);
}

std::string Session::health() const {
    const std::int64_t since = frame_since_ns_.load(std::memory_order_relaxed);
    const std::string drawing = since == 0 ? std::string("no") : std::format("{} ms", (now_ns() - since) / 1'000'000);
    const std::scoped_lock lock(records_mutex_);
    std::string line = std::format("vk drawing {} failed {} lost {}", drawing, failed_frames_, lost_devices_);
    std::string kinds = unsubmitted_losses_ > 0 ? std::format("{} unsubmitted", unsubmitted_losses_) : std::string();
    if (unmade_losses_ > 0) kinds += std::format("{}{} not made again", kinds.empty() ? "" : ", ", unmade_losses_);
    if (!kinds.empty()) line += " (" + kinds + ")";
    line += std::format(" undrawn {}", not_drawn_);
    if (not_drawn_ > 0) line += std::format(" ({})", not_drawn_why_);
    if (!failed_why_.empty()) line += "\nvk failed: " + failed_why_;
    return line;
}

// ---- Device loss.

void Session::turn_off_session(std::string why, bool losses) {
    log::error("vk {}", why);
    session_off_ = std::move(why);
    off_losses_.store(losses, std::memory_order_relaxed);
}

void Session::device_lost(bool unsubmitted) {
    // Only a frame finds a loss today, and the teardown and rebuild run to their end on its thread, so none is found
    // while they are under way; should one be (a test's: during_loss), it is the loss under way, and counts once.
    if (losing_ || !started_.device || closed_ || !session_off_.empty()) return;
    losing_ = true;
    lose(unsubmitted ? Loss::unsubmitted : Loss::device);
    losing_ = false;
}

void Session::lose(Loss kind, std::string not_made) {
#if defined(ATLAS_TESTS)
    const std::int64_t span = loss_span_ns_;
#else
    const std::int64_t span = loss_span_ns;
#endif
    for (;;) {
        // In a row while each comes within the span of the one before; after a longer rest, the first again. What
        // draws not made again comes at once, in a row whatever the span: so this ends, in losses_off rounds at most.
        const std::int64_t now = now_ns();
        lost_ = kind == Loss::not_made || (lost_ > 0 && now - last_loss_ns_ < span) ? lost_ + 1 : 1;
        last_loss_ns_ = now;
        {
            const std::scoped_lock lock(records_mutex_);
            ++lost_devices_;
            if (kind == Loss::unsubmitted) ++unsubmitted_losses_;
            if (kind == Loss::not_made) ++unmade_losses_;
        }
        // What was made on the lost device goes, each in its stage: the frame and the output (the colour stage's while
        // it is open, which then closes, nothing of 10 bits being left).
        drop_renderer();
        drop_output();
        close_colour();
#if defined(ATLAS_TESTS)
        if (during_loss_) during_loss_("teardown");
#endif
        const bool off = lost_ >= losses_off;
        if (!off) log::error("device lost ({} within {} minutes): rebuilding the device", lost_, loss_span_minutes);
        // Then the stand-in, the map's heaps, the pipeline cache and the lost device, behind the device stage, on the
        // last loss too (on a device that still lives, the world's heaps would stay until the close); the profiles read
        // of it are the physical device's, which stays, and are kept for the device made again (now, or at a try).
        profiles_ = started_.device->facts().profiles;
        profiles_status_ = started_.device->facts().profiles_status;
        behind(gpu::Stage::device, [&] {
            gpu::PipelineWatch* watch = started_.guard.get();
            started_.device->wait_idle(); // a lost device has nothing left to wait for
            if (standin_) {
                const gpu::Announced named =
                    gpu::announce_release({.kind = "standin", .detail = "(the lost device's)"}, watch);
                standin_.reset();
            }
            if (map_ != nullptr) map_->release(watch); // what the app's map drew with, the lost device's
            if (started_.cache) {
                const gpu::Announced named =
                    gpu::announce_release({.kind = "cache", .detail = "(the one on disk, the lost device's)"}, watch);
                started_.cache.reset();
            }
            const gpu::Announced named = gpu::announce_release({.kind = "device", .detail = "(lost)"}, watch);
            started_.device.reset();
            return true;
        });
        if (off) {
            std::string why = std::format("device lost {} times, each within {} minutes of the one before", losses_off,
                                          loss_span_minutes);
            if (kind == Loss::not_made) why += " (the last: " + not_made + ")";
            turn_off_session(why + ": the map is off for this session", true);
            return;
        }
        not_made = rebuild();
        if (not_made.empty() || !session_off_.empty()) return;
        // What draws not made again on the new device: a loss of its own, at once (a device that cannot hold the map
        // would otherwise draw nothing for the rest of the session, and tell the app nothing).
        log::error("vk rebuild: {}: a loss of its own", not_made);
        kind = Loss::not_made;
    }
}

std::string Session::rebuild() {
    // Made again as the start opened it (K6's answer for configuration B among the options), behind the stages a start
    // passes: the device's facts (its choice's queries, without the window's surface, keyed to the system build as a
    // start's are, though the driver is known by now: gpu/Guard.hpp), the device, the cache; whether its queue presents
    // to the window's surface is asked in the surface stage, as at an attach.
    const gpu::DeviceOptions& reopen = started_.device_options;
    auto picked = behind(gpu::Stage::facts, [&] { return gpu::Device::pick(*started_.instance, reopen); });
    if (!picked) {
        turn_off_session("the device could not be made again after its loss: " + picked.error().text());
        return {};
    }
    auto device =
        behind(gpu::Stage::device, [&] { return gpu::Device::open(*started_.instance, std::move(*picked), reopen); });
    if (!device) {
        turn_off_session("the device could not be made again after its loss: " + device.error().text());
        return {};
    }
    started_.device = std::move(*device);
#if defined(ATLAS_TESTS)
    if (during_loss_) during_loss_("rebuild");
#endif
    gpu::Facts& facts = started_.device->facts();
    facts.profiles = profiles_;
    facts.profiles_status = profiles_status_;
    // The guard's verdicts for this driver and build, as the start put them on the first device's facts, and the pick
    // that tells VK bench's cells.
    facts.ten_bit_off = started_.guard->ten_bit_off();
    facts.profiles_off = started_.guard->profiles_off();
    started_.guard->set_pick(facts.choice);
    gpu::decide_colour(facts);
    auto cache = behind(gpu::Stage::cache, [&] {
        return gpu::PipelineCache::open(started_.device->handle(), facts, options_.cache_file, options_.spirv,
                                        !options_.cache_file.empty());
    });
    if (!cache) {
        turn_off_session("the pipeline cache could not be opened again after the device's loss: " +
                         cache.error().text());
        return {};
    }
    started_.cache = std::make_unique<gpu::PipelineCache>(std::move(*cache));
    if (*surface_) {
        // As an attach: whether the new device's queue presents to the window's surface, then its facts with the
        // surface's and the frame's colour on it.
        const bool presents = behind(gpu::Stage::surface, [&] {
            if (!started_.device->can_present(*surface_)) return false;
            gpu::collect_surface(facts, started_.device->physical(), *surface_, started_.device->queue_family());
            return true;
        });
        if (!presents) {
            turn_off_session("the device made again after its loss: its queue cannot present to this surface");
            return {};
        }
    }
    // The stand-in first, at 8 bits in the pipelines stage; then the output (in the colour stage, opened again, at
    // VK bench's 10 bits) and the renderer where there is an output to draw into (no window: at the next attach). What
    // draws not made again is said back, for lose to count as a loss of its own.
    std::string not_made;
    if (mode_ == 1) {
        if (const std::string why = make_standin(); !why.empty()) not_made = "the stand-in not made again: " + why;
    }
    if (mode_ == 2 && map_ != nullptr) {
        map_->set_gpu_noise(noise_off().empty());
        std::string why;
#if defined(ATLAS_TESTS)
        why = planted(Remake::map);
#endif
        if (why.empty()) {
            why = behind(gpu::Stage::pipelines,
                         [&] { return map_->make(*started_.device, *started_.cache, started_.guard.get()); });
        }
        if (!why.empty()) not_made = "the map not made again: " + why;
    }
    if (window_) {
        if (const std::string why = make_output(); !why.empty()) {
            turn_off_session("the swapchain could not be made again after the device's loss: " + why);
            return {};
        }
    }
    if (not_made.empty() && mode_ != 0 && output_ != nullptr) {
        std::string why;
#if defined(ATLAS_TESTS)
        why = planted(Remake::frame);
#endif
        if (why.empty()) why = make_renderer();
        if (!why.empty()) not_made = "the frame not made again: " + why;
    }
    return not_made;
}

void Session::try_again() {
    // The count at losses_off - 1, the try taking a loss's time: one loss more within the span turns the map off again
    // at once. The device, the cache and what draws made again as after a loss, before the window's steps (attach's,
    // after this); what draws not made again is a loss of its own, the losses_off-th.
    log::info("vk the map was off for losses alone: a new try");
    session_off_.clear();
    off_losses_.store(false, std::memory_order_relaxed);
    lost_ = losses_off - 1;
    last_loss_ns_ = now_ns();
    losing_ = true;
    if (const std::string not_made = rebuild(); !not_made.empty() && session_off_.empty()) {
        log::error("vk rebuild: {}: a loss of its own", not_made);
        lose(Loss::not_made, not_made);
    }
    losing_ = false;
}

#if defined(ATLAS_TESTS)
std::string Session::planted(Remake what) {
    if (fail_remakes_ <= 0 || fail_what_ != what) return {};
    --fail_remakes_;
    return "planted";
}
#endif

// ---- Facts, the cache, the close.

void Session::read_profiles() {
    if (profiles_read_ || closed_ || !started_.device || !started_.instance) return;
    gpu::Facts& facts = started_.device->facts();
    if (!facts.profiles_off.empty()) {
        profiles_read_ = true; // off after a crash in them: the facts line says so
        return;
    }
    if (colour_open()) {
        // Never inside VK bench's colour stage, whose marker a crash here would take: read once it closes.
        facts.profiles_status = "not read yet (VK bench's colour stage is open; they are read once it closes)";
        return;
    }
    behind(gpu::Stage::profiles, [&] {
        gpu::read_profiles(facts, *started_.instance, started_.device->physical());
        return true;
    });
    profiles_read_ = true;
    // The facts kept for the honest state, now with the profiles.
    std::string lines;
    for (const std::string& l : gpu::facts_lines(facts)) lines += l + "\n";
    started_.guard->keep_facts(lines);
}

std::string Session::check(std::string_view name, const std::function<std::string(const gpu::Started&)>& check) {
    if (closed_ || !started_.device || !started_.cache)
        return std::format("{}: not run (the session has no device)", name);
    if (const std::string off = started_.guard->checks_off(); !off.empty()) {
        return std::format("{}: off (a check crashed under this driver and build: {})", name, off);
    }
    // Never inside VK bench's colour stage, whose marker a crash here would take.
    if (colour_open()) return std::format("{}: not run (VK bench's colour stage is open)", name);
    return behind(gpu::Stage::checks, [&] { return check(started_); });
}

std::string Session::noise_off() const {
    if (const std::string off = started_.guard->noise_off(); !off.empty()) return off;
    if (noise_lost_) return "the device was lost making the fields on it this session";
    if (started_.device && !started_.device->facts().hardware && !options_.noise_on_cpu) {
        return "a CPU implementation";
    }
    return {};
}

std::string Session::noise(const std::function<std::string(const gpu::Started&, std::string_view off)>& work) {
    if (closed_ || !started_.device || !started_.cache) return work(started_, "the session has no device");
    if (const std::string off = noise_off(); !off.empty()) return work(started_, off);
    // Never inside VK bench's colour stage, whose marker a crash here would take.
    if (colour_open()) return work(started_, "VK bench's colour stage is open");
    return behind(gpu::Stage::noise, [&] { return work(started_, {}); });
}

std::string Session::facts() {
    read_profiles();
    std::string out = build_lines();
    if (!started_.device) {
        // The device was lost and could not be made again (device_lost), or the core is closed: why, and the facts
        // this start kept.
        out += std::format("vulkan: off for this session ({})\n", closed_ ? "the core is closed" : session_off_);
        out += guard_lines(started_);
        out += "kept: the facts below were read before the device was lost\n";
        return out + started_.guard->kept_facts();
    }
    for (const std::string& l : gpu::facts_lines(started_.device->facts())) out += l + "\n";
    out += std::format("pipeline.cache: {}\n", started_.cache ? started_.cache->status() : std::string("none"));
    out += guard_lines(started_);
    if (!session_off_.empty()) out += std::format("vulkan.session: off ({})\n", session_off_);
    return out;
}

void Session::save_cache() {
    // Only when pipelines were made through it since its last write: a trim (each level from TRIM_MEMORY_UI_HIDDEN on
    // arrives as the system makes ready to kill cached processes), the close and the session's first 120 frames
    // mostly find nothing new, and then write nothing and leave no marker. Where pipelines were made, the save reads
    // the driver's data behind the cache stage's marker (a driver call) and writes the file only where that is not
    // what the file holds: a launch whose pipelines all came from the file writes none. Never while VK bench's colour
    // stage is open: nothing of it goes into this cache (its pipelines go through the stage's own), and a crash in the
    // write is the cache stage's to own.
    if (!started_.cache || !started_.cache->changed() || colour_open() || closed_) return;
    behind(gpu::Stage::cache, [&] {
        auto saved = started_.cache->save();
        if (!saved) log::warn("vk pipeline cache not saved: {}", saved.error().text());
        return true;
    });
}

void Session::close() {
    if (closed_) return;
    // The frames stage ends with the session: the stages below take its marker, and the close's goes last.
    guarding_ = false;
    // A frame the app's map kept goes too, before what it drew with.
    release_window(false);
    save_cache(); // the cache's last write: a reset may forget it from now on
    closed_ = true;
    gpu::Guard& guard = *started_.guard;
    guard.enter(gpu::Stage::close);
    if (started_.device) started_.device->wait_idle();
    if (standin_) {
        const gpu::Announced named = gpu::announce_release({.kind = "standin"}, &guard);
        standin_.reset();
    }
    if (map_ != nullptr) map_->release(&guard); // what the app's map drew with
    map_ = nullptr;
    city_.reset();
    if (started_.cache) {
        const gpu::Announced named = gpu::announce_release({.kind = "cache", .detail = "(the one on disk)"}, &guard);
        started_.cache.reset();
    }
    if (started_.device) {
        const gpu::Announced named = gpu::announce_release({.kind = "device", .detail = "(and its allocator)"}, &guard);
        started_.device.reset();
    }
    if (started_.instance) {
        const gpu::Announced named = gpu::announce_release({.kind = "instance"}, &guard);
        started_.instance.reset();
    }
    guard.leave();
}

} // namespace atlas::standin
