#pragma once

#include <graphics/Export.hpp>

#include <foundry/host/render/DrawTypes.hpp>
#include <graphics/scene/Camera.hpp>
#include <graphics/scene/DiffuseMip.hpp>

#include <memory>
#include <mutex>
#include <vector>

namespace foundry::host::nv2a
{
    class Kelvin;
}

namespace graphics::scene
{
    using PaneVertices = std::vector<std::array<float, 3>>; ///< Live glass triangles in world coordinates.

    /// Position calculation chosen by a retail vertex program.
    enum class Animation
    {
        Skin,  ///< Four-weight character or view model.
        Grass, ///< Wind-driven ground cover.
        Rigid  ///< Item with its own model transform.
    };

    /// Immutable indexed animation stream shared by instances and consecutive frames.
    struct GRAPHICS_API Skin
    {
        /// Interleaved stream of the retail four-weight vertex programs.
        struct Vertex
        {
            std::array<float, 3> Position;       ///< Bind-space location.
            std::array<std::uint8_t, 4> Weights; ///< Normalized blend factors.
            std::array<std::int16_t, 4> Rows;    ///< Offsets into the matrix palette.
            std::uint32_t Normal;                ///< Packed normal.
            std::array<float, 2> UV;             ///< Base texture coordinates.
        };

        /// Grass blades share one strip. Distance selects how much of it a tile draws.
        struct Blade
        {
            std::array<float, 3> Position;     ///< Offset from the clump.
            std::array<std::int16_t, 2> Clump; ///< Translation index and reserved lane.
            std::uint32_t Colour;              ///< Alpha anchors roots against wind.
            std::array<float, 2> UV;           ///< Texture coordinates.
            std::uint32_t Padding;             ///< Absent on the last vertex of the borrowed span.
        };

        /// Lit item with a rigid model transform.
        struct Item
        {
            std::array<float, 3> Position; ///< Local-space position.
            std::uint32_t Normal;          ///< Packed normal.
            std::array<float, 2> UV;       ///< Texture coordinates.
        };

        /// Contiguous part of a sparse indexed stream that contains vertices.
        struct Run
        {
            std::uint32_t First; ///< First referenced vertex.
            std::uint32_t End;   ///< One past the last referenced vertex.
        };

        static_assert(sizeof(Vertex) == 36 && sizeof(Blade) == 32 && sizeof(Item) == 24);
        bool GroundDetail = false;          ///< Low anchored ground cover that receives light without a separate silhouette.
        Animation Kind = Animation::Skin;   ///< Vertex interpretation.
        std::vector<std::byte> Vertices;    ///< Borrowed range copied once for upload.
        std::vector<std::uint16_t> Indices; ///< Triangle strip.
        std::vector<Run> Runs;              ///< Empty for a dense stream.

        /// Validates the referenced bone triplets and records the runs for CPU skinning.
        /// @param vertices Four-weight stream covering this strip's indices.
        /// @return False if an indexed vertex or its palette access is out of bounds.
        bool ValidateSkin(std::span<const std::byte> vertices);
    };

    /// Matrices consumed by the skinned vertex program.
    struct GRAPHICS_API Pose
    {
        Camera::Matrix Clip;                     ///< Local-to-clip dot products in c10 through c13.
        std::array<Camera::Vector, 132> Palette; ///< Affine rows or clump translations starting at c60.
        Camera::Vector Wind;                     ///< Direction and phase bias.
        Camera::Vector Bend;                     ///< Displacement per unit of wind and root weight.

        /// @param camera Camera used to draw this instance.
        /// @return World position of the instance origin.
        std::array<float, 3> Origin(const Camera& camera) const noexcept;
    };

    /// Alpha plane decoded once per bound cutout texture.
    struct Opacity
    {
        std::uint64_t Hash;            ///< Content identity from the texture cache.
        std::uint32_t Format;          ///< Packed texture format and dimensions.
        std::uint32_t Width;           ///< Pixels per row.
        std::uint32_t Height;          ///< Rows per plane.
        std::vector<std::byte> Pixels; ///< Top-level opacity values.
    };

    /// One visible instance, independent of its order in the display list.
    struct Instance
    {
        std::shared_ptr<const Skin> Geometry;      ///< Immutable streams.
        std::shared_ptr<const DiffuseMip> Diffuse; ///< Current base material independent of geometry reuse.
        std::shared_ptr<const Opacity> Mask;       ///< Non-opaque surface, independent of the shared vertex stream.
        std::uint32_t Count = 0;                   ///< Visible strip prefix in this frame.
        std::uint8_t Cutoff = 0;                   ///< First opacity passing the alpha test.
        bool Foreground = false;                   ///< First-person model outside the world camera.
        Pose Transform;                            ///< Per-draw constants.
        std::array<float, 3> Position;             ///< World-space pivot used when associating frames.
        std::array<float, 2> Fade = {};            ///< Last clump and inverse fade interval from c2.
        std::uint32_t Stream = 0;                  ///< Physical position stream shared with resident unit models.
    };

    /// Transfers skinned draws from the NV2A thread to the resolve pass.
    class GRAPHICS_API Poses
    {
    public:
        /// @param frame Renderer frame being recorded.
        /// @param registers Vertex program constants.
        /// @param draw Assembled primitive, borrowed for this call only.
        /// @param foreground Whether the model belongs to the first-person camera.
        /// @param motion Whether temporal reconstruction needs all draw types, or reflections need this first-person draw.
        /// @param mask Opacity for a masked ray instance.
        /// @param modulated Whether the fragment program multiplies opacity by diffuse alpha.
        /// @param diffuse Scene colour texture for secondary rays, when needed.
        /// @return Whether the geometry matched a supported layout and has a recorded pose.
        bool Capture(std::uint64_t frame, const foundry::host::nv2a::Kelvin& registers, const foundry::host::render::DrawCall& draw, bool foreground, bool motion, std::shared_ptr<const Opacity> mask, bool modulated, std::shared_ptr<const DiffuseMip> diffuse) noexcept;
        /// Copies the surviving pane triangles before the title reuses its transient stream.
        /// @param frame Current recording frame.
        /// @param draw Indexed glass draw.
        /// @return False for invalid input or a full batch, leaving the original material intact.
        /// @note Veblensk's glass combiner draws position triples matching the unit zone
        /// pane records in 24-byte vertices, using 32-bit triangle list indices.
        bool CapturePanes(std::uint64_t frame, const foundry::host::render::DrawCall& draw) noexcept;
        /// Releases retained CPU meshes once neither reconstruction nor tracing needs them.
        void Release();
        /// @param frame World pass about to trace.
        /// @param instances Matching world surfaces, preserving the subsequent reconstruction batch.
        /// @param panes Surviving glass, exchanged once at the world pass.
        void CopyActors(std::uint64_t frame, std::vector<Instance>& instances, PaneVertices& panes);
        /// @param frame Frame reaching reconstruction.
        /// @param instances Output vector, exchanged to reuse the previous frame's storage.
        void Take(std::uint64_t frame, std::vector<Instance>& instances);
        /// @param current Current visible instance.
        /// @param candidates Instances from the other frame.
        /// @return Nearest compatible pivot or null after a discontinuity.
        static const Instance* Nearest(const Instance& current, std::span<const Instance> candidates) noexcept;

    private:
        /// One completion queue entry.
        struct Batch
        {
            std::uint64_t Index = UINT64_MAX; ///< Frame owning the copied constants.
            PaneVertices Panes;               ///< Surviving transparent receivers.
            std::vector<Instance> Draws;      ///< Submitted instances.
        };

        /// @param frame Frame being recorded under the transfer lock.
        /// @return Cleared slot on first access for a frame.
        Batch& Current(std::uint64_t frame);
        /// @param draw Validated streams.
        /// @return Shared mesh for this draw, or null for invalid indices.
        /// @note Veblensk's loose rubble uses the clump shader with fully anchored
        /// vertices rising at most 0.21 m over a 1 m radius. Upright grass has
        /// free tips and must remain in the animated visibility mesh.
        std::shared_ptr<const Skin> Find(const foundry::host::render::DrawCall& draw);
        std::mutex mutex;                              ///< Protects transfer of completed batches.
        std::array<Batch, 3> batches;                  ///< Recording, queued and resolving frames.
        std::vector<std::weak_ptr<const Skin>> meshes; ///< Recording-side lookups without retaining unloaded levels.
    };
}
