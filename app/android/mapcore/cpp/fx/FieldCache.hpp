// The screen-wide noise fields and the byte tables on the GPU (plan-vector D5.5, D5.6, D10, K17a): set 1's noise_rgba,
// noise_rg, noise_r and noise_canopy (combined image samplers: three R8G8B8A8 UNORM and one R8 UNORM with its mipmaps,
// at the frame's upright device pixels, fx/Fields.hpp's frame's four images), noise_clouds (the sky's field, one R8G8
// UNORM: below) and byte_tables (a storage buffer: the to-linear table, the to-sRGB table and `mat`'s opaque table,
// 64 KB each; fx/ByteTables.hpp, fx/Mat.hpp). The canopy's mipmaps are made from its field on the GPU as it is
// uploaded, each level the mean of the one above, so the app's map can read the canopy on the ground at any zoom
// (shaders/fx/mat.slang's fx_canopy_on_ground). FieldCache is their provider (frame/Globals.hpp), which the world holds
// (World::add_globals): each frame it gives set 1 its bindings (an unchanged one costs a comparison) and asks its
// worker for the fields of the frame's size (made on worker threads, or mapped from cacheDir/fields); when they arrive
// it makes images of their size, binds them and records their upload before the frame's passes. The effects that read
// them (mat, the grain) run once they are bound for the frame's size (FRAME_FIELDS, which the frame keeps in full mode
// alone); until then, and for the moment a resize takes, they are stubbed. Where its owner asks
// (FieldCacheOptions::gpu: the app's map on a GPU, standin/Session.hpp), a size the disk does not hold is made on the
// GPU instead (fx/GpuFields.hpp), after its byte check, before the frame that wants it (make_on_gpu, which the session
// runs behind the crash guard's noise stage): that frame waits for its fields and draws with them, uploaded from the
// GPU's own buffer, and the worker keeps them on disk; where the check fails the worker makes them, as elsewhere. A
// size's images live until the frames that read them have finished (D5.2's two frames in flight), however often the
// size changes: what is let go is counted in the renderer's frame numbers, as each frame's record gives them
// (FrameBuilder::decide runs the update alone), and a frame builder drawing the world finishes its frames before
// another draws it. The shaders read the fields and the tables through shaders/fx/mat.slang.
//
// The sky's field (the clouds', fx/Clouds.hpp) is only a frame's whose sky shows its clouds (sky_shows: sky_layer's
// rects, with weather and the horizon on the frame, in full mode). The first such frame asks a worker of its own for
// the field of its size; the frame that finds it made gives it an image, binds it and records its upload, and from
// that frame on the frames say FRAME_SKY_FIELD and the ground draws the clouds (until then it draws none). Once no
// frame's sky has shown for FieldCacheOptions::sky_kept_frames frames the image, the worker and its bytes go, and
// noise_clouds reads its placeholder again. So a frame that never shows the sky, as every one of the app's map, holds
// no byte of it and makes none; the field is made once a size, as the others, never a frame.
#pragma once

#include "frame/Globals.hpp"
#include "fx/ByteTables.hpp"
#include "fx/Fields.hpp"
#include "fx/GpuFields.hpp"
#include "gpu/Device.hpp"
#include "gpu/Memory.hpp"
#include "gpu/PipelineCache.hpp"
#include "gpu/Pipelines.hpp"
#include "gpu/Sync.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace atlas::fx {

/// The fields' images and the byte tables' buffer on one device.
class FieldImages {
public:
    /// The tables' buffer (written now) and the sampler; no images until the first stage.
    [[nodiscard]] static gpu::Result<std::unique_ptr<FieldImages>> create(const gpu::Device& device);
    FieldImages(const FieldImages&) = delete;
    FieldImages& operator=(const FieldImages&) = delete;
    FieldImages(FieldImages&&) = delete;
    FieldImages& operator=(FieldImages&&) = delete;
    ~FieldImages();

    /// Makes images for `fields` (new ones when the size changed) and copies their bytes into a staging buffer;
    /// record_upload records the rest.
    [[nodiscard]] gpu::Result<void> stage(const ScreenFields& fields);
    /// Makes images for `size` (new ones when the size changed) and takes `bytes`, the frame's four images' planes
    /// (fx/Fields.hpp's plane_offsets) that the GPU made (fx/GpuFields.hpp's), as what record_upload copies into them.
    [[nodiscard]] gpu::Result<void> stage(FieldSize size, std::shared_ptr<const gpu::Buffer> bytes);
    /// Makes the sky's image for `fields` (the sky's set: the clouds') and copies their bytes into a staging buffer;
    /// record_upload records the rest. An image it had goes once the frames before the upload's have finished.
    [[nodiscard]] gpu::Result<void> stage_sky(const ScreenFields& fields);
    /// Lets the sky's image go (once the frames before the next recorded have finished), and its staged bytes.
    void drop_sky();
    /// Whether staged bytes wait for record_upload.
    [[nodiscard]] bool staged() const noexcept { return staging_ != nullptr; }
    /// Records the staged bytes' upload into `cmd`, outside any render pass, as frame `frame`, and the canopy's
    /// mipmaps, then the images made ready for the vertex, fragment and compute stages' reads: the staging buffer is
    /// kept until that frame has finished, and the images the new ones replaced until the frame before it has.
    void record_upload(const vk::raii::CommandBuffer& cmd, const gpu::Sync& sync, std::uint64_t frame);
    /// Lets go of what only frames up to `finished` read (the renderer's frame numbers).
    void collect(std::uint64_t finished) noexcept;

    /// Whether images are made, and their size.
    [[nodiscard]] bool ready() const noexcept { return ready_; }
    [[nodiscard]] FieldSize size() const noexcept { return current_.size; }
    /// Image `image`'s view (0 rgba, 1 rg, 2 r, 3 canopy with its mipmaps; fx/Fields.hpp's placement_of).
    [[nodiscard]] vk::ImageView view(std::uint32_t image) const noexcept;
    /// Image `image` itself (the tests read it back).
    [[nodiscard]] vk::Image image(std::uint32_t image) const noexcept;
    /// Whether the sky's image is made, its size, its view and itself.
    [[nodiscard]] bool sky_ready() const noexcept { return sky_ready_; }
    [[nodiscard]] FieldSize sky_size() const noexcept { return sky_.size; }
    [[nodiscard]] vk::ImageView sky_view() const noexcept;
    [[nodiscard]] vk::Image sky_image() const noexcept;
    [[nodiscard]] vk::Sampler sampler() const noexcept { return *sampler_; }
    /// The canopy's sampler: between its texels and its mipmaps' levels, anisotropic where the device allows it, in
    /// mirror images past its edges (mat.slang's fx_wrap), as the app's map reads it on the ground.
    [[nodiscard]] vk::Sampler canopy_sampler() const noexcept { return *canopy_sampler_; }
    /// The canopy image's mipmap levels for `size` (a level a halving, down to 1 × 1).
    [[nodiscard]] static std::uint32_t canopy_levels(FieldSize size) noexcept;
    [[nodiscard]] vk::Buffer tables() const noexcept { return tables_.handle(); }
    /// The GPU memory held: the images, the tables and what waits to be let go.
    [[nodiscard]] vk::DeviceSize bytes() const noexcept;
    /// How many sizes' images, or staging buffers, wait for their frames to finish (the replaced images once their
    /// replacement's upload is recorded).
    [[nodiscard]] std::size_t retired() const noexcept {
        return retired_.size() + replaced_.size() + sky_replaced_.size();
    }

private:
    explicit FieldImages(const gpu::Device& device) noexcept : device_(device) {}

    /// Images of `size` from now on: new ones when the size changed, the old ones kept for the frames before the
    /// upload's.
    [[nodiscard]] gpu::Result<void> images_for(FieldSize size);

    /// The sky's part of record_upload: the images let go retired, the staged bytes copied.
    void record_sky(const vk::raii::CommandBuffer& cmd, const gpu::Sync& sync, std::uint64_t frame);

    /// A size's four images and their views.
    struct Images {
        FieldSize size;
        std::array<gpu::Image, image_count> images;
        std::array<vk::raii::ImageView, image_count> views{vk::raii::ImageView{nullptr}, vk::raii::ImageView{nullptr},
                                                           vk::raii::ImageView{nullptr}, vk::raii::ImageView{nullptr}};
    };
    /// The sky's image of a size, and its view.
    struct Sky {
        FieldSize size;
        gpu::Image image;
        vk::raii::ImageView view{nullptr};
    };
    /// What waits for the frames that read it to finish.
    struct Retired {
        Images images;
        Sky sky;
        std::shared_ptr<const gpu::Buffer> staging;
        std::uint64_t last_frame = 0;
    };

    const gpu::Device& device_;
    gpu::Buffer tables_;
    vk::raii::Sampler sampler_{nullptr};
    vk::raii::Sampler canopy_sampler_{nullptr};
    bool canopy_mipmaps_ = false; ///< the device blits the canopy's levels
    Images current_;
    bool ready_ = false;
    std::shared_ptr<const gpu::Buffer> staging_; ///< staged bytes waiting for record_upload
    std::vector<Images> replaced_;               ///< the images staging replaced, until record_upload knows the frame
    Sky sky_;
    bool sky_ready_ = false;
    std::shared_ptr<const gpu::Buffer> sky_staging_; ///< the sky's staged bytes waiting for record_upload
    std::vector<Sky> sky_replaced_;                  ///< the sky's images let go, until record_upload knows the frame
    std::vector<Retired> retired_;
};

/// Whether a frame's sky shows its clouds (sky_layer's two rects: in full mode, with weather and the horizon on the
/// frame, the sky not left out): the frames the sky's field is made and kept for, and the ground's rule for drawing
/// them (passes/Sky.cpp).
[[nodiscard]] bool sky_shows(const frame::FrameState& state) noexcept;

/// FieldCache's choices.
struct FieldCacheOptions {
    /// Where the fields are kept (cacheDir/fields); empty: nothing kept, every start makes them.
    std::filesystem::path dir;
    /// The worker's threads, its own among them.
    unsigned threads = 3;
    /// A size the disk does not hold is made on the GPU (fx/GpuFields.hpp) before the frame that wants it, when the
    /// owner calls make_on_gpu (the session, behind the crash guard's noise stage), after the byte check the first
    /// time; where the check fails, or the GPU cannot make them, the worker makes them from then on. False: the worker
    /// always, and make_on_gpu does nothing.
    bool gpu = false;
    /// What the GPU's pipelines are made through (required with `gpu`), and announced to.
    const gpu::PipelineCache* pipelines = nullptr;
    gpu::PipelineWatch* watch = nullptr;
    /// How many frames the sky's field stays after the last frame whose sky showed its clouds.
    std::uint64_t sky_kept_frames = 600;
};

/// The provider of set 1's noise_rgba, noise_rg, noise_r, noise_canopy, noise_clouds and byte_tables.
class FieldCache final : public frame::GlobalProvider {
public:
    [[nodiscard]] static gpu::Result<std::unique_ptr<FieldCache>> create(const gpu::Device& device,
                                                                         FieldCacheOptions options = {});
    ~FieldCache() override;
    FieldCache(const FieldCache&) = delete;
    FieldCache& operator=(const FieldCache&) = delete;
    FieldCache(FieldCache&&) = delete;
    FieldCache& operator=(FieldCache&&) = delete;

    // frame::GlobalProvider
    [[nodiscard]] std::string_view name() const noexcept override { return "fields"; }
    [[nodiscard]] std::span<const frame::Global> bindings() const noexcept override { return bound; }
    void update(const frame::FrameState& state, frame::Globals& globals) override;
    [[nodiscard]] std::uint32_t frame_flags(const frame::FrameState& state) const noexcept override;
    void record(const gpu::FrameContext& frame) override;

    /// Called on a worker's thread when fields are published (cheap and never blocking: the frame loop's wake, which
    /// the world's owner passes here as it does to World::set_wake).
    void set_wake(std::function<void()> wake);
    /// The size the last frame asked for, and whether its fields are bound.
    [[nodiscard]] std::optional<FieldSize> wanted() const noexcept { return wanted_; }
    [[nodiscard]] bool bound_for(FieldSize size) const noexcept;
    [[nodiscard]] FieldWorker& worker() noexcept { return *worker_; }
    /// Whether the sky's field is bound for `size` (FRAME_SKY_FIELD), and its worker: null until a frame whose sky
    /// shows has asked, and again once the field has gone.
    [[nodiscard]] bool sky_bound_for(FieldSize size) const noexcept;
    [[nodiscard]] FieldWorker* sky_worker() noexcept { return sky_worker_.get(); }
    [[nodiscard]] const FieldImages& images() const noexcept { return *images_; }

    /// Whether the GPU is to make the fields of `size` before the frame that wants them (make_on_gpu): its path is on,
    /// and they are neither bound nor kept on disk.
    [[nodiscard]] bool gpu_due(FieldSize size) const;
    /// Makes the fields of `size` on the GPU when they are due, waiting for them: the byte check first, the first
    /// time; then the fields, bound from the next frame on (their upload recorded before its passes), published as the
    /// worker's latest and kept on disk by it. Where the check fails, or the GPU cannot make them, the GPU's path is
    /// off from then on (gpu_off says why) and the worker makes them. False where the device was lost in it.
    bool make_on_gpu(FieldSize size);
    /// Why the GPU's path is off: "" while it is on, or where it was never asked for.
    [[nodiscard]] const std::string& gpu_off() const noexcept { return gpu_off_; }

private:
    FieldCache() = default;
    /// Stages the worker's latest fields when they are new and of `size`.
    void take(FieldSize size);
    /// The sky's field for this frame: asked for, taken and staged where the frame's sky shows; let go once none has
    /// for a while.
    void update_sky(const frame::FrameState& state);
    /// The GPU's path off, as `what` failed with `error`: the worker makes the fields from now on. False where the
    /// device was lost.
    bool gpu_failed(std::string_view what, const gpu::Error& error);

    static constexpr std::array<frame::Global, 6> bound{frame::Global::noise_rgba,   frame::Global::noise_rg,
                                                        frame::Global::noise_r,      frame::Global::noise_canopy,
                                                        frame::Global::noise_clouds, frame::Global::byte_tables};

    std::unique_ptr<FieldImages> images_;
    std::shared_ptr<const FieldDisk> disk_;
    std::unique_ptr<FieldWorker> worker_;
    std::optional<FieldSize> wanted_;
    std::uint64_t taken_version_ = 0;
    std::uint64_t failed_version_ = 0;
    bool uploaded_ = false; ///< the current images hold their fields, or will once the next record has run
    // The sky's field.
    unsigned threads_ = 3;
    std::uint64_t sky_kept_frames_ = 600;
    std::function<void()> wake_;
    std::unique_ptr<FieldWorker> sky_worker_; ///< made by the first frame whose sky shows
    std::uint64_t sky_taken_version_ = 0;
    std::uint64_t sky_failed_version_ = 0;
    bool sky_uploaded_ = false;
    std::uint64_t sky_frame_ = 0; ///< the frames updated, and the last of them whose sky showed
    std::uint64_t sky_seen_ = 0;
    // The GPU's path (FieldCacheOptions::gpu).
    const gpu::Device* device_ = nullptr;
    bool gpu_ = false;
    const gpu::PipelineCache* pipelines_ = nullptr;
    gpu::PipelineWatch* watch_ = nullptr;
    std::unique_ptr<GpuFields> gpu_fields_; ///< made, and its byte check passed, at the first make_on_gpu
    std::string gpu_off_;
};

} // namespace atlas::fx
