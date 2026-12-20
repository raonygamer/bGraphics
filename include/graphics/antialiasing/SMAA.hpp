#pragma once

#include <runner/Context.hpp>
#include <runner/render/DrawTypes.hpp>
#include <runner/render/PassObserver.hpp>

#include <array>
#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>

/// bFoundry delivers the resources and directories of the selected package.
namespace foundry
{
    struct ModContext;
}

/// Render-thread filtering of a resolved frame.
namespace graphics::antialiasing
{
    /// Luma edge detection, area and search weighting, and neighbourhood blending.
    class SMAA final : public runner::render::PassObserver
    {
    public:
        /// @param context Runtime resources available until shutdown.
        explicit SMAA(const foundry::ModContext& context);
        /// Drains the render observer before retiring its programs, tables and targets.
        ~SMAA();

        /// @return True when the renderer and the complete shader package are available.
        bool IsAvailable() const noexcept;
        /// @param enabled Player preference for this filter.
        /// @param foreground Include interface draws in the image to filter.
        void Configure(bool enabled, bool foreground);

    private:
        /// Filter placement, latched at the beginning of each frame.
        enum class Layer
        {
            Off,   ///< No effect.
            Scene, ///< Before the HUD at render resolution.
            Output ///< Include the HUD at presentation resolution.
        };

        /// The two programs needed by one fullscreen pass.
        struct Stage
        {
            runner::render::ShaderHandle Vertex;   ///< Fullscreen triangle and tap coordinates.
            runner::render::ShaderHandle Fragment; ///< Per-pixel filter.
        };

        struct Package;
        /// @return Validated program and table data, or empty if a resource is unavailable.
        std::unique_ptr<Package> Load() const;
        /// @param backend Playback backend that owns the live resources.
        /// @param package Prepared table and program data, consumed once.
        void Upload(runner::render::Backend& backend, const Package& package);
        /// @param backend Playback backend.
        /// @param frame Frame just opened.
        void FrameBegin(runner::render::Backend& backend, const runner::render::FrameInfo& frame) override;
        /// @param backend Playback backend between passes.
        /// @param scene Resolved world before foreground composition.
        void BeforeInterface(runner::render::Backend& backend, const runner::render::SceneInfo& scene) override;
        /// @param backend Playback backend between passes.
        /// @param present Final composed frame before HDR conversion.
        void Present(runner::render::Backend& backend, const runner::render::PresentInfo& present) override;
        /// @param backend Owner of the active frame.
        /// @param source Resolved image, also the final destination.
        /// @param size Full pixel extent.
        /// @param format Storage of source.
        void Filter(runner::render::Backend& backend, runner::render::TargetHandle source, runner::render::Extent size, runner::render::Format format);
        /// @param backend Owner of the temporary images.
        /// @param size Required dimensions, empty to release storage.
        void Resize(runner::render::Backend& backend, runner::render::Extent size);

        runner::Context& host;                         ///< Owns the GPU and renderer until after the module stops.
        std::array<Stage, 3> stages = {};              ///< Programs in execution order.
        runner::render::TextureHandle area;            ///< Precomputed pattern coverage.
        runner::render::TextureHandle search;          ///< Endpoint distance correction.
        runner::render::TargetHandle edges;            ///< Luma discontinuities.
        runner::render::TargetHandle weights;          ///< Neighbour influence.
        runner::render::Extent extent;                 ///< Dimensions shared by the intermediate targets.
        std::filesystem::path assets;                  ///< Package root for explicit activation.
        std::mutex packageMutex;                       ///< Held only while transferring a newly enabled filter.
        std::unique_ptr<Package> pending;              ///< Data in transit to the playback thread.
        bool available = false;                        ///< Registered for ordered playback.
        std::atomic<Layer> requested = { Layer::Off }; ///< Updated by settings on the title thread.
        Layer layer = Layer::Off;                      ///< Playback-thread snapshot.
    };
}
