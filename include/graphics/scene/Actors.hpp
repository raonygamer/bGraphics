#pragma once

#include <graphics/scene/Poses.hpp>

namespace graphics::scene
{
    /// Triangles visible to the world camera and cells close enough to receive their occlusion.
    struct Actors
    {
        using Point = std::array<float, 3>;              ///< World position in metres.
        using Grid = std::array<std::uint32_t, 32 * 32>; ///< Wrapped two-metre voxels with X packed into each word.
        std::vector<Point> Positions;                    ///< Skinned and rigid positions shared by triangles.
        std::vector<std::uint32_t> Indices;              ///< Non-degenerate strip triangles.
        Point Minimum = {};                              ///< Minimum of the world bounds of all submitted models.
        Point Maximum = {};                              ///< Maximum of the world bounds of all submitted models.
        Grid Nearby = {};                                ///< Conservative receiver mask for the current poses.

        /// @param instances World-space models submitted this frame.
        /// @param camera Unjittered camera used by the vertex programs.
        /// @param radius Trace reach for cache exclusion, or zero for uncached tracing.
        void Assemble(std::span<const Instance> instances, const Camera& camera, float radius);
    };
}
