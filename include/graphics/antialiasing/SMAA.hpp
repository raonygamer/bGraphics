#pragma once

#include <graphics/Export.hpp>

#include <runner/package/Path.hpp>

#include <foundry/host/Context.hpp>
#include <foundry/host/render/DrawTypes.hpp>
#include <foundry/host/render/PassObserver.hpp>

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
    class GRAPHICS_API SMAA final : public foundry::host::render::PassObserver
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
            foundry::host::render::ShaderHandle Vertex;   ///< Fullscreen triangle and tap coordinates.
            foundry::host::render::ShaderHandle Fragment; ///< Per-pixel filter.
        };

        struct Package;
        /// @return Validated program and table data, or empty if a resource is unavailable.
        std::unique_ptr<Package> Load() const;
        /// @param backend Playback backend that owns the live resources.
        /// @param package Prepared table and program data, consumed once.
        void Upload(foundry::host::render::Backend& backend, const Package& package);
        /// @param backend Playback backend.
        /// @param frame Frame just opened.
        void FrameBegin(foundry::host::render::Backend& backend, const foundry::host::render::FrameInfo& frame) override;
        /// @param backend Playback backend between passes.
        /// @param scene Resolved world before foreground composition.
        void BeforeInterface(foundry::host::render::Backend& backend, const foundry::host::render::SceneInfo& scene) override;
        /// @param backend Playback backend between passes.
        /// @param present Final composed frame before HDR conversion.
        void Present(foundry::host::render::Backend& backend, const foundry::host::render::PresentInfo& present) override;
        /// @param backend Owner of the active frame.
        /// @param source Resolved image, also the final destination.
        /// @param size Full pixel extent.
        /// @param format Storage of source.
        void Filter(foundry::host::render::Backend& backend, foundry::host::render::TargetHandle source, foundry::host::render::Extent size, foundry::host::render::Format format);
        /// @param backend Owner of the temporary images.
        /// @param size Required dimensions, empty to release storage.
        void Resize(foundry::host::render::Backend& backend, foundry::host::render::Extent size);

        foundry::host::Context& host;                  ///< Owns the GPU and renderer until after the module stops.
        std::array<Stage, 3> stages = {};              ///< Programs in execution order.
        foundry::host::render::TextureHandle area;     ///< Precomputed pattern coverage.
        foundry::host::render::TextureHandle search;   ///< Endpoint distance correction.
        foundry::host::render::TargetHandle edges;     ///< Luma discontinuities.
        foundry::host::render::TargetHandle weights;   ///< Neighbour influence.
        foundry::host::render::Extent extent;          ///< Dimensions shared by the intermediate targets.
        runner::package::Path assets;                  ///< Package root for explicit activation.
        std::mutex packageMutex;                       ///< Held only while transferring a newly enabled filter.
        std::unique_ptr<Package> pending;              ///< Data in transit to the playback thread.
        bool available = false;                        ///< Registered for ordered playback.
        std::atomic<Layer> requested = { Layer::Off }; ///< Updated by settings on the title thread.
        Layer layer = Layer::Off;                      ///< Playback-thread snapshot.
    };
}
