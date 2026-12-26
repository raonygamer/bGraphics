#pragma once

#include <graphics/Export.hpp>

#include <graphics/scene/Mesh.hpp>
#include <graphics/scene/Poses.hpp>
#include <graphics/scene/PropSet.hpp>

#include <span>

namespace graphics::scene
{
    /// Shadow casters and the cells close enough to receive their occlusion.
    struct GRAPHICS_API Actors
    {
        using Point = std::array<float, 3>;              ///< World position in metres.
        using Grid = std::array<std::uint32_t, 32 * 32>; ///< Wrapped two-metre voxels with X packed into each word.
        std::vector<Point> Positions;                    ///< Skinned and rigid positions shared by triangles.
        std::vector<std::uint32_t> Indices;              ///< Non-degenerate strip triangles.

        /// An optional three-word stream parallel to Positions.
        struct Attribute
        {
            std::array<float, 2> UV; ///< Unwrapped diffuse texture coordinates.
            std::uint32_t Map;       ///< Dimensions and word offset into the texel region.
        };

        static_assert(sizeof(Attribute) == 12);
        std::vector<Attribute> Attributes;                   ///< Empty when only geometry is required.
        std::vector<std::shared_ptr<const DiffuseMip>> Maps; ///< Distinct bound mips in texel order.
        std::uint32_t Texels = 0;                            ///< Total number of words following the attributes.
        Canopy Plants;                                       ///< Masked geometry in the current world pose.
        std::shared_ptr<const PropSet> Props;                ///< Resident rigid instances used by the combined structure.
        Point Minimum = {};                                  ///< Lower extent of changed solids.
        Point Maximum = {};                                  ///< Upper extent of changed solids.
        Point WindLow = {};                                  ///< Minimum vertex of wind-driven geometry.
        Point WindHigh = {};                                 ///< Maximum vertex of wind-driven geometry.
        bool Changed = false;                                ///< A solid entered, moved or left the visible set.
        std::uint32_t ForegroundStart = 0;                   ///< First triangle of the first-person model, which follows every world model.
        bool Wind = false;                                   ///< A wind-displaced strip is visible.
        std::uint64_t Layout = 0;                            ///< Version of actor topology, UVs and texture bindings independent of pose.
        std::uint64_t Revision = 0;                          ///< Geometry generation of the opaque batch.
        std::uint64_t PlantRevision = 0;                     ///< Geometry and coverage generation of the masked batch.
        std::uint64_t PlantLayout = 0;                       ///< Last generation that changed cutout topology or coverage.
        Grid Sway = {};                                      ///< Receivers near wind-driven vegetation.
        Grid Moving = {};                                    ///< Cells invalidated by moving or disappearing models.
        Grid Nearby = {};                                    ///< Conservative receiver mask for the current poses.

        /// @param instances World-space models submitted this frame.
        /// @param camera Unjittered camera used by the vertex programs.
        /// @param radius Trace reach for cache exclusion, or zero for uncached tracing.
        /// @param parts Live opaque parts that can cast shadows outside the view.
        void Assemble(std::span<const Instance> instances, const Camera& camera, float radius, const std::shared_ptr<const PropSet>& parts = {});

    private:
        /// @param parts Immutable placements ordered by pool and part.
        /// @param radius Ambient reach for cache invalidation.
        void UpdateProps(const std::shared_ptr<const PropSet>& parts, float radius);

        /// Visibility and transform of a model on the preceding frame.
        struct Solid
        {
            std::shared_ptr<const Skin> Shape;         ///< Stable stream identity.
            Camera::Matrix Rows;                       ///< Model to world transform.
            Point Low;                                 ///< Lower bound.
            Point High;                                ///< Upper bound.
            std::shared_ptr<const Opacity> Mask;       ///< Material on a cutout.
            std::uint32_t Count;                       ///< Visible strip prefix.
            std::uint8_t Cutoff;                       ///< First passing opacity.
            std::shared_ptr<const DiffuseMip> Diffuse; ///< Draw material from the previous batch.
            std::uint32_t First = 0;                   ///< First vertex in the opaque batch's positions.
            bool Foreground = false;                   ///< First-person model, traced by reflection rays only.
            bool Retained = false;                     ///< Already matched to one unchanged instance.

            /// @param instance Draw to compare with the saved transform.
            /// @param rows Current world transform.
            /// @return Whether both draws produce identical rigid geometry and coverage.
            bool Matches(const Instance& instance, const Camera::Matrix& rows) const noexcept;

            /// @param instance Skinned draw to compare with this one.
            /// @param now Its vertices in world space.
            /// @param before Positions of the batch this model was drawn in.
            /// @return Whether both draws place every vertex alike, with the same coverage.
            bool Rests(const Instance& instance, std::span<const Point> now, std::span<const Point> before) const noexcept;
        };

        /// Immutable part of an accepted cutout strip, in acceleration input order.
        struct Strip
        {
            std::shared_ptr<const Skin> Shape;   ///< Vertex attributes and topology.
            std::shared_ptr<const Opacity> Mask; ///< Source of the opacity plane.
            std::uint32_t Count;                 ///< Strip prefix after distance culling.
            std::array<float, 2> Fade;           ///< Clump opacity can change without shortening the strip.
            std::uint8_t Cutoff;                 ///< First passing opacity.
        };

        std::vector<Strip> strips;  ///< Inputs shared across wind poses.
        std::vector<Solid> opaque;  ///< Previously drawn solid objects.
        std::vector<Solid> leaves;  ///< Rigid cutouts in the previous batch.
        std::vector<Solid> current; ///< Reused storage for matching instances.
        std::vector<Point> rested;  ///< Positions of the previous opaque batch, which skinned models are matched against.

        /// @param instances Draws visible to the world camera.
        /// @param camera Unjittered world transform.
        /// @param radius Radius of influence for cached visibility.
        /// @param masked Assemble the coverage-tested batch.
        void AssembleBatch(std::span<const Instance> instances, const Camera& camera, float radius, bool masked);

        /// @param instance Opaque model or character.
        /// @param rows Model to world affine transform.
        /// @param low Minimum of referenced vertices.
        /// @param high Maximum of referenced vertices.
        /// @return Whether the model could be transformed.
        bool AppendModel(const Instance& instance, const Camera::Matrix& rows, Point& low, Point& high);

        /// Rebuilds the strip topology and UV stream when the visible model set changes.
        void UpdateLayout();

        /// @param low Lower extent of the affected surface.
        /// @param high Upper extent of the affected surface.
        void Include(const Point& low, const Point& high);

        /// @param range Current strip after removing degenerate triangles.
        /// @param radius Reach of ambient queries around each connected run.
        void MarkWind(const Canopy::Range& range, float radius);

        /// @param instance Alpha-tested tree or grass patch.
        /// @param rows Model to world affine transform.
        /// @param low Minimum of referenced vertices.
        /// @param high Maximum of referenced vertices.
        /// @return Whether any triangles were appended.
        bool AppendPlants(const Instance& instance, const Camera::Matrix& rows, Point& low, Point& high);
        std::vector<std::pair<const Opacity*, std::uint32_t>> offsets; ///< Plane offsets during one assembly.
    };
}
