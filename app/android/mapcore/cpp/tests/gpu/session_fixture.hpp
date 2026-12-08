// Windows for the session's host tests (standin/Session.hpp): what the phone's Bridge hands the session from a
// SurfaceView, made of what a host has. Offscreen images stand in for the swapchain: without a surface, so the colour
// stage's 10 bits are the device's to give (lavapipe draws rgb10a2 offscreen), or on a headless surface where the host
// has one (VK_EXT_headless_surface), so its queries are the phone's and, where the host's WSI makes one (the Linux
// runners' lavapipe), the swapchain itself. Hosts only: the Android build has no offscreen output.
#pragma once

#if !defined(__ANDROID__)

#include "gpu/Offscreen.hpp"
#include "gpu/Swapchain.hpp"
#include "standin/Session.hpp"

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace atlas::test {

/// Offscreen images, as `Offscreen::create` makes them (the old output, if any, is the session's to let go of once this
/// returns, as a swapchain's oldSwapchain is); the next `refuse` of them fail as a driver's refused swapchain does, and
/// only 10-bit ones where `ten_only` (a driver that lists a 10-bit format it cannot make a swapchain of).
inline gpu::Result<std::unique_ptr<gpu::Output>>
offscreen_output(const gpu::Device& device, vk::Extent2D wanted, gpu::Depth depth, int& refuse, bool ten_only = false) {
    const bool ten = depth == gpu::Depth::deepest && gpu::colour_offscreen(device.facts(), depth).ten_bit();
    if (refuse > 0 && (ten || !ten_only)) {
        --refuse;
        return gpu::fail(ten ? "planted: the driver refused the 10-bit swapchain"
                             : "planted: the driver refused the swapchain");
    }
    ATLAS_GPU_LET(images, gpu::Offscreen::create(device, wanted, 3, depth));
    return std::unique_ptr<gpu::Output>(std::move(images));
}

/// A window of offscreen images, without a surface.
class OffscreenWindow final : public standin::SessionWindow {
public:
    /// The next `refuse` outputs fail (a driver refusing the swapchain): 10-bit ones only where `ten_only`.
    explicit OffscreenWindow(int refuse = 0, bool ten_only = false) : refuse_(refuse), ten_only_(ten_only) {}

    [[nodiscard]] gpu::Result<vk::raii::SurfaceKHR> surface(const gpu::Instance& /*instance*/) override {
        return vk::raii::SurfaceKHR{nullptr};
    }
    [[nodiscard]] gpu::Result<std::unique_ptr<gpu::Output>> output(const gpu::Device& device,
                                                                   vk::SurfaceKHR /*surface*/, vk::Extent2D wanted,
                                                                   const gpu::Output* /*old*/, gpu::Depth depth,
                                                                   gpu::Compression compression) override {
        compression_ = compression;
        if (during_) {
            const std::function<void()> during = std::exchange(during_, nullptr);
            during();
            return gpu::fail("planted: the window went while its swapchain was made");
        }
        vk::Extent2D size = wanted;
        if (pinned_.width != 0) {
            size = pinned_;
        } else if (lagging_ && last_wanted_.width != 0) {
            size = last_wanted_;
        }
        last_wanted_ = wanted;
        auto made = offscreen_output(device, size, depth, refuse_, ten_only_);
        if (made) ++made_;
        return made;
    }
    /// Refuses the next `n` outputs from now on (10-bit ones only where the window was made so).
    void refuse(int n) noexcept { refuse_ = n; }
    /// From now on each output is made at the size the one before it was asked for, as a phone's surface that still
    /// reports its last size when the window changes (D9 on the emulator: the swapchain's currentExtent one size
    /// behind); one asked for at the size the one before was asked for is made at it.
    void lag() noexcept { lagging_ = true; }
    /// From now on each output is made at `size`, whatever it is asked for (a surface that never gives the window's).
    void pin(vk::Extent2D size) noexcept { pinned_ = size; }
    /// The next output's making runs `during` first (a session's leave(), said from the UI thread while the swapchain
    /// is made, as jni/Bridge.cpp's detach says it), then is refused, as a making that gave up once the word was said.
    void during_next(std::function<void()> during) { during_ = std::move(during); }
    /// How many outputs it made (the swapchains a phone's window would have had made).
    [[nodiscard]] int made() const noexcept { return made_; }
    /// The compression the last output was asked for (a phone's swapchain's images).
    [[nodiscard]] gpu::Compression compression() const noexcept { return compression_; }
    /// From now on it can be told its frames' rate, as a phone's window on Android 11 or later can, and keeps each.
    void take_rates() noexcept { taking_ = true; }
    bool set_frame_rate(float fps, bool fixed_source) override {
        ++asked_;
        if (taking_)
            rates_.push_back(std::to_string(static_cast<int>(fps)) + (fixed_source ? " fixed-source" : " default"));
        return taking_;
    }
    /// The frame rates it was told, in order (take_rates), each with its compatibility ("120 fixed-source", "60
    /// default"), and how often it was asked to be told one.
    [[nodiscard]] const std::vector<std::string>& rates() const noexcept { return rates_; }
    [[nodiscard]] int asked() const noexcept { return asked_; }

private:
    int refuse_ = 0;
    bool lagging_ = false;
    vk::Extent2D pinned_{};
    vk::Extent2D last_wanted_{};
    std::function<void()> during_;
    bool ten_only_ = false;
    int made_ = 0;
    gpu::Compression compression_ = gpu::Compression::driver;
    bool taking_ = false;
    std::vector<std::string> rates_;
    int asked_ = 0;
};

/// A window on a headless surface: the surface and its queries are real; its output a swapchain where `swapchains`,
/// else offscreen images (this Mac's lavapipe aborts in Mesa's headless WSI making a swapchain).
class HeadlessWindow final : public standin::SessionWindow {
public:
    explicit HeadlessWindow(bool swapchains) : swapchains_(swapchains) {}

    [[nodiscard]] gpu::Result<vk::raii::SurfaceKHR> surface(const gpu::Instance& instance) override {
        return gpu::make_headless_surface(instance);
    }
    [[nodiscard]] gpu::Result<std::unique_ptr<gpu::Output>> output(const gpu::Device& device, vk::SurfaceKHR surface,
                                                                   vk::Extent2D wanted, const gpu::Output* old,
                                                                   gpu::Depth depth,
                                                                   gpu::Compression compression) override {
        if (swapchains_) return SessionWindow::output(device, surface, wanted, old, depth, compression);
        int refuse = 0;
        return offscreen_output(device, wanted, depth, refuse);
    }

private:
    bool swapchains_ = false;
};

/// Whether this host's WSI makes swapchains on a headless surface (not this Mac's lavapipe:
/// tests/gpu/swapchain_vk_test).
[[nodiscard]] inline bool headless_swapchains() noexcept {
#if defined(__APPLE__)
    return false;
#else
    return true;
#endif
}

} // namespace atlas::test

#endif
