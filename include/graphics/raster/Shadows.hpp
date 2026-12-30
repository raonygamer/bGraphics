#pragma once

#include <graphics/Export.hpp>

#include <runner/package/Path.hpp>

#include <graphics/gpu/Programs.hpp>
#include <graphics/raster/Lighting.hpp>

namespace graphics::raster
{
    /// Two directional depth cascades and immutable per-unit caster buffers.
    class GRAPHICS_API Shadows
    {
    public:
        /// @param device Renderer device.
        /// @param pass Scope for device function lookup.
        /// @param path Packaged shader directory.
        Shadows(const gpu::Device& device, const gpu::Pass& pass, const runner::package::Path& path);
        /// Releases depth pipelines and layouts after idle.
        ~Shadows();
        /// @param slot Completed submission.
        /// @param idle Whether to release current maps.
        /// @return True once the map and all submitted draws have retired.
        bool Retire(std::uint64_t slot, bool idle);
        /// @param pass Recording scope.
        /// @param geometry Active units with shadow coverage.
        /// @param rows World-to-shadow transforms.
        /// @param options Shadow distance, size and opacity.
        /// @return Two-layer depth image ready for sampling.
        VkImageView Record(const gpu::Pass& pass, const scene::Geometry& geometry, const Lighting::Rows& rows, const Options& options);

    private:
        struct Map;
        struct Casters;

        /// Resources awaiting completion of a frame.
        struct Frame
        {
            std::shared_ptr<Map> Depth;                  ///< Cascades shared in submission order.
            std::vector<std::shared_ptr<Casters>> Units; ///< Opaque and cutout triangles in resident order.
        };

        /// @param path Shader directory.
        /// @param cutouts True for alpha-tested material ranges.
        /// @return Pipeline for the selected vertex stream.
        VkPipeline CreatePipeline(const runner::package::Path& path, bool cutouts);
        /// Releases partially or completely initialized resources.
        void Destroy() noexcept;
        const gpu::Device& device;             ///< Allocation domain of the raster renderer.
        PFN_vkCmdBeginRenderingKHR begin = {}; ///< Dynamic rendering entry.
        PFN_vkCmdEndRenderingKHR end = {};     ///< Dynamic rendering exit.
        VkDescriptorSetLayout set = {};        ///< Packed opacity plane.
        VkPipelineLayout layout = {};          ///< Projection and material constants.
        VkPipeline opaque = {};                ///< Opaque depth only.
        VkPipeline foliage = {};               ///< Coverage-tested depth.
        Frame current;                         ///< Current device geometry and depth.
        std::vector<Frame> pending;            ///< Held through slot completion.
    };
}
