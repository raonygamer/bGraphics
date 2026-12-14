#pragma once
#include <graphics/gpu/Dispatch.hpp>
#include <graphics/raster/Options.hpp>
#include <graphics/scene/Camera.hpp>

namespace graphics::raster
{
    /// Ordered screen-space passes sharing a single resolved depth image.
    class Renderer
    {
    public:
        /// @param pass Recording context for device discovery.
        /// @param directory Packaged shader directory.
        Renderer(const gpu::Pass& pass, const std::filesystem::path& directory);
        /// Drains pending uses before the last resources disappear.
        ~Renderer();
        /// @param slot Completed frame.
        /// @param idle Last frame omitted the effect.
        void Retire(std::uint64_t slot, bool idle);
        /// @param pass Current depth and output.
        /// @param info Attachments and scene extent.
        /// @param atmosphere Scene parameters and mask availability captured at submission.
        /// @param camera Lens including the active sampling offset.
        /// @param options Current configuration.
        void Record(const gpu::Pass& pass, const runner::render::PassInfo& info, const scene::Camera& camera, Options options, const Environment& atmosphere);

    private:
        struct Targets;
        gpu::Device device;                            ///< Allocation and format limits.
        gpu::Dispatch programs;                        ///< Cached programs and per-frame descriptors.
        std::shared_ptr<Targets> active;               ///< Current resolution.
        std::vector<std::shared_ptr<Targets>> pending; ///< Frames retaining images across resolution changes.
    };
}
