#pragma once

#include <graphics/Export.hpp>

#include <runner/package/Path.hpp>

#include <graphics/gpu/Dispatch.hpp>
#include <graphics/gpu/LightBuffer.hpp>
#include <graphics/raster/Options.hpp>
#include <graphics/raster/Shadows.hpp>

namespace graphics::raster
{
    /// Ordered screen-space passes sharing a single resolved depth image.
    class GRAPHICS_API Renderer
    {
    public:
        /// @param pass Recording context for device discovery.
        /// @param directory Packaged shader directory.
        Renderer(const gpu::Pass& pass, const runner::package::Path& directory);
        /// Drains pending uses before the last resources disappear.
        ~Renderer();
        /// @param slot Completed frame.
        /// @param idle Last frame omitted the effect.
        /// @return True once every command from the last active frame has completed.
        bool Retire(std::uint64_t slot, bool idle);
        /// @param backend Provides a resolved colour snapshot after ambient visibility.
        /// @param geometry Resident unit snapshot or null during streaming.
        /// @param pass Current depth and output.
        /// @param info Attachments and scene extent.
        /// @param atmosphere Scene parameters and mask availability captured at submission.
        /// @param camera Lens including the active sampling offset.
        /// @param options Current configuration.
        /// @param lights Dynamic world emitters.
        void Record(foundry::host::render::Backend& backend, const gpu::Pass& pass, const foundry::host::render::PassInfo& info, const scene::Camera& camera, Options options, const Environment& atmosphere, const scene::Geometry* geometry, const LightSet& lights);

    private:
        std::uint32_t lastSlot = UINT32_MAX; ///< Most recent use. Empty after its completion fence.
        struct Targets;
        runner::package::Path path;                              ///< Packaged material shaders.
        gpu::Device device;                                      ///< Allocation and format limits.
        std::unique_ptr<Shadows> shadows;                        ///< Optional directional program.
        bool fallback = false;                                   ///< Use contact shadows on devices without layered depth support.
        std::vector<std::unique_ptr<gpu::LightBuffer>> emitters; ///< Per-slot light records.
        gpu::Dispatch programs;                                  ///< Cached programs and per-frame descriptors.
        std::shared_ptr<Targets> active;                         ///< Current resolution.
        std::vector<std::shared_ptr<Targets>> pending;           ///< Frames retaining images across resolution changes.
    };
}
