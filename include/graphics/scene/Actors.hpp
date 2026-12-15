#pragma once

#include <graphics/scene/Mesh.hpp>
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
        Canopy Plants;                                   ///< Masked geometry in the current world pose.
        Point Minimum = {};                              ///< Lower extent of changed solids.
        Point Maximum = {};                              ///< Upper extent of changed solids.
        bool Changed = false;                            ///< A solid entered, moved or left the visible set.
        bool Wind = false;                               ///< A wind-displaced strip is visible.
        std::uint64_t Revision = 0;                      ///< Geometry generation of the opaque batch.
        Grid Moving = {};                                ///< Cells invalidated by moving or disappearing models.
        Grid Nearby = {};                                ///< Conservative receiver mask for the current poses.

        /// @param instances World-space models submitted this frame.
        /// @param camera Unjittered camera used by the vertex programs.
        /// @param radius Trace reach for cache exclusion, or zero for uncached tracing.
        void Assemble(std::span<const Instance> instances, const Camera& camera, float radius);

    private:
        /// Visibility and transform of a model on the preceding frame.
        struct Solid
        {
            std::shared_ptr<const Skin> Shape; ///< Stable stream identity.
            Camera::Matrix Rows;               ///< Model to world transform.
            Point Low;                         ///< Lower bound.
            Point High;                        ///< Upper bound.
        };

        std::vector<Solid> previous; ///< Retains the last positions of removed models.
        std::vector<Solid> current;  ///< Reused storage for matching rigid instances.
        /// @param low Lower extent of the affected surface.
        /// @param high Upper extent of the affected surface.
        void Include(const Point& low, const Point& high);

        /// @param instance Alpha-tested tree or grass patch.
        /// @param rows Model to world affine transform.
        /// @param low Minimum of referenced vertices.
        /// @param high Maximum of referenced vertices.
        /// @return Whether any triangles were appended.
        bool AppendPlants(const Instance& instance, const Camera::Matrix& rows, Point& low, Point& high);
        std::vector<std::pair<const Opacity*, std::uint32_t>> offsets; ///< Plane offsets during one assembly.
    };
}
