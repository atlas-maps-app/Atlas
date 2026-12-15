// Frames in flight (plan-vector D5.2): two slots, each with its command pool and buffer (reset, never freed), its fence
// and its acquire semaphore, and its slice of the GPU timestamp and statistics queries, read back once its fence has
// signalled (never waited for in the frame loop). The output the frames go to is a swapchain on the phone, or a set of
// offscreen images on hosts; both answer the same few calls.
#pragma once

#include "gpu/Device.hpp"
#include "gpu/Error.hpp"
#include "gpu/Passes.hpp"
#include "gpu/Sync.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace atlas::gpu {

/// The outcome of asking the output for an image.
enum class Acquired : std::uint8_t { ok, suboptimal, out_of_date, timeout, lost };

/// What a presentation really did (VK_GOOGLE_display_timing).
struct PresentedTiming {
    std::uint32_t present_id = 0;
    std::uint64_t desired_ns = 0;
    std::uint64_t actual_ns = 0;
    std::uint64_t earliest_ns = 0;
    std::uint64_t margin_ns = 0;
};

/// Where frames go.
class Output {
public:
    Output() = default;
    Output(const Output&) = delete;
    Output& operator=(const Output&) = delete;
    Output(Output&&) = delete;
    Output& operator=(Output&&) = delete;
    virtual ~Output() = default;

    [[nodiscard]] virtual vk::Extent2D extent() const noexcept = 0;
    [[nodiscard]] virtual vk::Format format() const noexcept = 0;
    /// The frame's colour on it, and why (gpu/Facts.hpp).
    [[nodiscard]] virtual const Colour& colour() const noexcept = 0;
    /// The swapchain it is, for a new one to retire (null offscreen).
    [[nodiscard]] virtual vk::SwapchainKHR swapchain() const noexcept { return {}; }
    /// The presentations completed since the last call, oldest first (a swapchain with VK_GOOGLE_display_timing;
    /// none otherwise).
    virtual void past_timings(std::vector<PresentedTiming>& out) { (void)out; }
    [[nodiscard]] virtual std::span<const vk::Image> images() const noexcept = 0;
    [[nodiscard]] virtual std::span<const vk::ImageView> views() const noexcept = 0;
    /// The layout the main pass leaves the image in.
    [[nodiscard]] virtual vk::ImageLayout final_layout() const noexcept = 0;
    /// Whether the images can be copied from (the frosted backdrops' copies, a readback).
    [[nodiscard]] virtual bool transfer_source() const noexcept = 0;
    /// The rotation the frame applies itself (the surface's current transform; identity offscreen).
    [[nodiscard]] virtual vk::SurfaceTransformFlagBitsKHR transform() const noexcept {
        return vk::SurfaceTransformFlagBitsKHR::eIdentity;
    }
    /// Asks for the next image, signalling `acquired` when it may be written (when acquire_signals() is true).
    [[nodiscard]] virtual Acquired acquire(vk::Semaphore acquired, std::uint32_t& index) = 0;
    /// From now on an acquire still waiting for an image gives it up (a timeout) within a slice of its wait once
    /// `flag` is set, and one asked for then waits for none: the window it draws into is going (standin/Session.hpp's
    /// leave). Null: none. A swapchain's; an offscreen output never waits.
    virtual void give_up_when(const std::atomic<bool>* flag) noexcept { (void)flag; }
    /// Whether acquire() signals its semaphore, so the frame must wait for it (a swapchain); offscreen it does not.
    [[nodiscard]] virtual bool acquire_signals() const noexcept { return true; }
    /// The semaphore that a frame drawn into image `index` signals and the present waits for.
    [[nodiscard]] virtual vk::Semaphore rendered(std::uint32_t index) const noexcept = 0;
    /// Presents image `index` (after its rendered semaphore), at `desired_ns` on the display's clock where the device
    /// can (0: as soon as possible). Offscreen, the image just becomes the latest.
    [[nodiscard]] virtual Acquired present(std::uint32_t index, std::uint64_t frame, std::uint64_t desired_ns) = 0;
};

/// How many quarter turns a surface transform is, 0 to 3: the pre-rotation the frame applies (frame/FrameBuilder.cpp).
[[nodiscard]] inline std::uint32_t quarter_turns_of(vk::SurfaceTransformFlagBitsKHR transform) noexcept {
    using T = vk::SurfaceTransformFlagBitsKHR;
    switch (transform) {
    case T::eRotate90:
    case T::eHorizontalMirrorRotate90: return 1;
    case T::eRotate180:
    case T::eHorizontalMirrorRotate180: return 2;
    case T::eRotate270:
    case T::eHorizontalMirrorRotate270: return 3;
    default: return 0;
    }
}

/// Whether `transform` turns the image a quarter one way or the other: a swapchain's extent is then the window's
/// turned (gpu/Swapchain.cpp).
[[nodiscard]] inline bool quarter_turn(vk::SurfaceTransformFlagBitsKHR transform) noexcept {
    return quarter_turns_of(transform) % 2 == 1;
}

/// The output's size as its window sees it: its extent, turned back where its transform turns a quarter (a phone held
/// sideways). What the session compares with the window's size and what its lines say.
[[nodiscard]] inline vk::Extent2D window_extent(const Output& output) noexcept {
    vk::Extent2D e = output.extent();
    if (quarter_turn(output.transform())) std::swap(e.width, e.height);
    return e;
}

/// The GPU's times of one frame (nanoseconds; zero where the device has no timestamps).
struct GpuTimes {
    std::uint64_t frame = 0;     // the frame number they belong to
    double total_ns = 0;         // first mark to last
    double offscreen_ns = 0;     // the offscreen passes before the main pass
    double main_ns = 0;          // the main pass
    double after_ns = 0;         // what follows the main pass (the frosted backdrops)
    std::uint64_t fragments = 0; // fragment shader invocations (pipelineStatisticsQuery), 0 where unsupported
    bool valid = false;
};

/// The marks a frame writes, in order.
enum class Mark : std::uint8_t { start = 0, offscreen = 1, main = 2, after = 3, count = 4 };

/// One slot of the frames in flight.
struct FrameSlot {
    vk::raii::CommandPool pool{nullptr};
    vk::raii::CommandBuffer cmd{nullptr};
    vk::raii::Fence done{nullptr};
    vk::raii::Semaphore acquired{nullptr};
    std::uint64_t number = 0; // the frame recorded in it last
    bool pending = false;     // submitted and its results not read yet
    std::uint32_t slot = 0;
};

/// The frames in flight.
class Frames {
public:
    static constexpr std::uint32_t in_flight = 2;
    /// The longest the frame loop waits on a device's GPU at once (a slot's previous frame, an image to draw into, a
    /// present's fence), ns: a GPU that never finishes (a hang the driver does not report as a lost device) fails the
    /// frame there and leaves the render thread free, where a wait without end would hold it, and the app with it. A
    /// phone's GPU (integrated or discrete) finishes a frame in milliseconds: 2 s. A rasterizer on the CPU or a virtual
    /// GPU (CI's lavapipe, the emulator's) takes seconds over a whole map's frame under the sanitizers: 60 s.
    [[nodiscard]] static std::uint64_t wait_ns(const Device& device) noexcept;
    /// An acquire's wait for an image goes in slices of this, up to wait_ns in all (acquire_in_slices), so that a
    /// window going gives it up within one: 100 ms. An image not starved comes within the first.
    static constexpr std::uint64_t acquire_slice_ns = 100'000'000;

    [[nodiscard]] static Result<Frames> create(const Device& device);

    /// Waits for the next slot's previous frame (it has had a whole frame to finish), reads its GPU times, resets its
    /// command pool and begins its command buffer for frame `number`. A previous frame not finished within
    /// slot_wait_ns() fails the frame (vk::Result::eTimeout) and leaves the slot as it was: the next begin waits for it
    /// again.
    [[nodiscard]] Result<FrameSlot*> begin(std::uint64_t number);
    /// Writes a timestamp mark.
    void mark(const FrameSlot& slot, Mark mark) const;
    /// Ends the command buffer and submits it: waits for the slot's acquire semaphore (when `acquired`), signals
    /// `rendered` (when given) and the slot's fence.
    [[nodiscard]] Result<void> submit(FrameSlot& slot, bool acquired, vk::Semaphore rendered);
    /// The GPU times of the most recently completed frame.
    [[nodiscard]] const GpuTimes& last_times() const noexcept { return last_; }
    /// How long the last begin waited for its slot's previous frame, ms (0 where it had finished or none was there).
    [[nodiscard]] double waited_ms() const noexcept { return waited_ms_; }
    /// How long a begin waits for its slot's previous frame at most, ns: wait_ns(device), or a test's shorter limit.
    [[nodiscard]] std::uint64_t slot_wait_ns() const noexcept { return slot_wait_ns_; }
#if defined(ATLAS_TESTS)
    /// A test's: a begin waits `most` ns at most, when that is shorter.
    void limit_slot_wait(std::uint64_t most) noexcept { slot_wait_ns_ = std::min(most, slot_wait_ns_); }
    /// A test's: the next begin's slot is taken as holding a frame the GPU never finishes (its fence unsignalled and
    /// nothing submitted to signal it), so that begin waits its bound out, as on a hung GPU; let_go() submits the fence
    /// alone, which the GPU then signals. A held slot's earlier frame is waited for first.
    [[nodiscard]] Result<void> hold_next();
    [[nodiscard]] Result<void> let_go();
    /// A test's: the next submit ends its frame's commands, then fails as a queue that refuses them does (out of device
    /// memory) before they reach the GPU: a frame recorded and never submitted.
    void fail_next_submit() noexcept { fail_submit_ = true; }
#endif
    /// Waits until every submitted frame has finished and reads their times (shutdown, resize, tests): without a
    /// bound, since what follows destroys or remakes what those frames use.
    void drain();

private:
    Frames() = default;
    void read_back(FrameSlot& slot);

    const Device* device_ = nullptr;
    std::array<FrameSlot, in_flight> slots_;
    vk::raii::QueryPool timestamps_{nullptr}; // empty where the queue has no timestamps
    vk::raii::QueryPool statistics_{nullptr}; // empty without pipelineStatisticsQuery
    std::uint32_t next_ = 0;
    std::uint64_t slot_wait_ns_ = 0;
#if defined(ATLAS_TESTS)
    std::uint32_t held_ = in_flight; // the slot hold_next() holds, else in_flight
    bool fail_submit_ = false;       // fail_next_submit
#endif
    double period_ns_ = 1.0;
    std::uint64_t mask_ = 0;
    GpuTimes last_;
    double waited_ms_ = 0;
};

/// What a frame records into, for the content that draws it.
struct FrameContext {
    const vk::raii::CommandBuffer& cmd;
    const FrameSlot& slot;
    std::uint64_t number;
    std::uint32_t image; // the output image
    const MainPass& pass;
    const Output& output;
    const Sync& sync;
    const Frames& frames;
};

/// What the frames draw: the stand-in for VK bench now, the map's frame builder from K7.
///
/// What outlives what. The device outlives the content, and the content every renderer that draws it. What prepare
/// makes has two lives:
/// - the device part, what depends only on the device, the configuration and the main pass's formats and samples (the
///   shader modules, pipelines, layouts, pools and render passes), lives as long as the renderer's frame: it goes at
///   release, as the renderer goes or makes its frame again (another configuration, another format);
/// - the targets, what is sized to the output or made of its images or the main pass's attachments (images,
///   framebuffers, buffers of the output's size, the descriptor writes to them), live no longer than the output they
///   were made for. Where the content keeps them apart (resizes), they go at release_targets before that output goes
///   (an output made again at another size; a window gone while the renderer keeps its frame for the next one) and
///   prepare_targets makes them for the next output; otherwise they go at release, with the device part.
/// So nothing of an output outlives it, and a renderer kept without one (Renderer::release_targets) holds the device
/// part alone. A 10-bit frame goes whole before the crash guard's colour stage closes (standin::Session). Each call
/// comes after the GPU has finished every frame that used what it lets go of.
class Content {
public:
    Content() = default;
    Content(const Content&) = delete;
    Content& operator=(const Content&) = delete;
    Content(Content&&) = delete;
    Content& operator=(Content&&) = delete;
    virtual ~Content() = default;

    /// Makes the device part and the targets for `pass` and `output`; what an earlier prepare made goes first.
    [[nodiscard]] virtual Result<void> prepare(const MainPass& pass, const Output& output) = 0;
    /// Lets go of everything prepare made: the device part, and the targets where they are still there. The renderer
    /// that prepared it calls it as its frame goes, so nothing made for a frame outlives the renderer of it.
    virtual void release() = 0;
    /// Records one frame: the offscreen passes, then Mark::offscreen; the main pass, then Mark::main; what follows it.
    virtual void record(const FrameContext& frame) = 0;

    /// Whether what prepare made holds the device part apart from the targets: then an output made again at another
    /// size with the same formats, or given again after one went, lets go of the targets alone (release_targets) and
    /// makes them again (prepare_targets), and no module and no pipeline is made. No by default: the renderer releases
    /// and prepares it whole, as for another configuration.
    [[nodiscard]] virtual bool resizes() const noexcept { return false; }
    /// Lets go of the targets alone. The device part stays, for prepare_targets, or for release with the frame.
    virtual void release_targets() {}
    /// Makes again what release_targets let go of, for `pass` (resized, of the formats and samples it was prepared for)
    /// and `output`: no shader module and no pipeline.
    [[nodiscard]] virtual Result<void> prepare_targets(const MainPass& pass, const Output& output) {
        (void)pass;
        (void)output;
        return {};
    }
};

/// An acquire's wait for an image in slices (Output::give_up_when): `once(ns)` asks for one, waiting at most `ns`, and
/// is called again for as long as it answers with a timeout (eTimeout, or eNotReady), each call waiting at most
/// `slice_ns`, `bound_ns` in all. A set `give_up` ends the wait at the next slice, a timeout; set already, no call is
/// made. Any other answer comes back at once, as it was given; the last timeout comes back once the bound is spent.
template <typename Once>
[[nodiscard]] vk::ResultValue<std::uint32_t> acquire_in_slices(std::uint64_t bound_ns, std::uint64_t slice_ns,
                                                               const std::atomic<bool>* give_up, const Once& once) {
    std::uint64_t waited = 0;
    while (true) {
        if (give_up != nullptr && give_up->load(std::memory_order_relaxed)) return {vk::Result::eTimeout, 0};
        const std::uint64_t ns = std::min(slice_ns, bound_ns - waited);
        vk::ResultValue<std::uint32_t> answer = once(ns);
        if (answer.result != vk::Result::eTimeout && answer.result != vk::Result::eNotReady) return answer;
        waited += ns;
        if (waited >= bound_ns) return answer;
    }
}

/// One drawn frame, as the frame loop saw it.
struct FrameReport {
    Acquired status = Acquired::ok;
    std::uint64_t number = 0;
    std::uint32_t image = 0;
    double record_ms = 0; // recording the commands
    double cpu_ms = 0;    // from the start of the frame to the present returning
    double wait_ms = 0;   // of cpu_ms, waiting: for the slot's previous frame (the GPU) and the output's image
    GpuTimes gpu;         // the most recent frame the GPU finished (one or two frames earlier)
};

/// The frame loop's GPU half: the main pass of one configuration on one output, the frames in flight, the content.
class Renderer {
public:
    /// The renderer of `configuration` on `output`, drawing `content` (which outlives it; the output lives until
    /// retarget gives the renderer another or release_targets lets go of it). `watch` (the crash guard) is
    /// told before the renderer lets go of a frame (its main pass and what it prepared in the content), and whose frame
    /// its work is (PipelineWatch::frame_of): a frame's making, drawing and going are its configuration's, until the
    /// renderer goes.
    [[nodiscard]] static Result<std::unique_ptr<Renderer>> create(const Device& device, Output& output,
                                                                  Content& content, const Configuration& configuration,
                                                                  PipelineWatch* watch = nullptr);
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    Renderer(Renderer&&) = delete;
    Renderer& operator=(Renderer&&) = delete;
    /// Waits for the frames in flight, then lets go of the frame, announced (announce_release): what it prepared in
    /// the content (Content::release), then its main pass.
    ~Renderer();

    /// Draws one frame, presented at `desired_ns` where the output can say when (0: as soon as possible).
    [[nodiscard]] Result<FrameReport> draw(std::uint64_t desired_ns);
    /// Whether the last draw recorded its frame and then failed to submit it: what the content moved on as it recorded
    /// (its kept results, the layouts it tracks, the uploads it let go of) is not what the GPU holds, nor is the
    /// output's (an image acquired and not presented, its semaphore signalled), so only a rebuild of what was made on
    /// the device makes them agree again (standin::Session takes the path of a lost device).
    [[nodiscard]] bool unsubmitted() const noexcept { return unsubmitted_; }
    /// Switches the configuration (VK bench): waits for the frames in flight, then remakes the main pass and the
    /// content.
    [[nodiscard]] Result<void> reconfigure(const Configuration& configuration);
    /// The output was remade (a resize, a rotation), or one is given again after release_targets (a window back):
    /// waits for the frames in flight, then, where the frame keeps its parts apart (keeps()) and the new output has the
    /// formats and the final layout it was made for, lets go of the frame's targets alone (announced, announce_release:
    /// `targets`; gone already after release_targets) and makes them again: the main pass's attachments and
    /// framebuffers, the content's parts sized to the output; its pipelines stay. Otherwise it remakes the main pass
    /// and the content, as reconfigure does.
    [[nodiscard]] Result<void> retarget(Output& output);
    /// Whether the frame holds its parts apart (Content::resizes) and has all of them: then its targets can go alone,
    /// and a new output with the same formats needs no module and no pipeline (retarget).
    [[nodiscard]] bool keeps() const noexcept { return pass_ && whole_ && content_.resizes(); }
    /// The output goes, and the frame waits for another (a window gone, its surface with it): waits for the frames in
    /// flight, then, where keeps(), lets go of the frame's targets alone, announced (`targets`), as a resize does. What
    /// depends only on the device, the configuration and the formats stays: the content's device parts, the main
    /// pass's render pass, the frames in flight's pools, fences and semaphores. Nothing of the output is held after
    /// it, so the output may go; nothing is drawn until retarget gives the renderer one again. Where the frame does not
    /// keep its parts apart, nothing changes: the caller lets the renderer go.
    void release_targets();
    /// Waits for every frame in flight (before the output or the device goes away).
    void drain();

    [[nodiscard]] const Configuration& configuration() const noexcept { return pass_->spec().config; }
    [[nodiscard]] const MainPass& pass() const noexcept { return *pass_; }
    [[nodiscard]] const Frames& frames() const noexcept { return *frames_; }
    [[nodiscard]] Frames& frames() noexcept { return *frames_; }
    [[nodiscard]] std::uint64_t frame_count() const noexcept { return number_; }

private:
    Renderer(const Device& device, Output& output, Content& content, PipelineWatch* watch);
    [[nodiscard]] Result<void> remake(const Configuration& configuration);
    /// Lets go of the frame drawn so far (announced first, if there is one): the content's prepared objects, the pass.
    void release_frame();
    /// Lets go of the frame's targets (announced first) where they are made: the content's parts sized to the output,
    /// the main pass's attachments and framebuffers.
    void let_go_of_targets();
    /// Lets go of the frame's targets (let_go_of_targets), then makes them again for the output.
    [[nodiscard]] Result<void> resize_targets();
    /// What the frame's pass and the content's device parts were made for, of the output: they hold for a new output
    /// with the same.
    struct Made {
        vk::Format format = vk::Format::eUndefined;
        vk::ImageLayout final_layout = vk::ImageLayout::eUndefined;
        bool transfer_source = false;
        friend bool operator==(const Made&, const Made&) = default;
    };
    [[nodiscard]] static Made made_of(const Output& output) noexcept;

    const Device& device_;
    Output* output_;
    Content& content_;
    PipelineWatch* watch_ = nullptr;
    Sync sync_;
    std::unique_ptr<Frames> frames_;
    std::unique_ptr<MainPass> pass_;
    bool prepared_ = false;    // the content holds what this renderer prepared for pass_
    bool whole_ = false;       // and all of it: the last prepare, or prepare_targets, succeeded
    bool targets_ = false;     // the frame's targets are made (not let go of with an output, or by a failed resize)
    Made made_;                // what the frame was made for (retarget)
    bool unsubmitted_ = false; // unsubmitted()
    std::uint64_t number_ = 0;
};

} // namespace atlas::gpu
