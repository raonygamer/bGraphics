#pragma once

#include <graphics/scene/Camera.hpp>
#include <runner/render/DrawTypes.hpp>

#include <memory>
#include <mutex>
#include <vector>

namespace runner::nv2a
{
    class Kelvin;
}

namespace graphics::scene
{
    /// Immutable indexed skin shared by instances and consecutive frames.
    struct Skin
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

        static_assert(sizeof(Vertex) == 36);
        std::vector<Vertex> Vertices;       ///< Indexed range beginning at vertex zero.
        std::vector<std::uint16_t> Indices; ///< Triangle strip.
    };

    /// Matrices consumed by the skinned vertex program.
    struct Pose
    {
        Camera::Matrix Clip;                   ///< Local-to-clip dot products in c10 through c13.
        std::array<Camera::Vector, 129> Bones; ///< Up to 43 affine transforms starting at c60.

        /// @param camera Camera used to draw this instance.
        /// @return World position of the instance origin.
        std::array<float, 3> Origin(const Camera& camera) const noexcept;
    };

    /// One visible instance, independent of its order in the display list.
    struct Instance
    {
        std::shared_ptr<const Skin> Geometry; ///< Immutable streams.
        Pose Transform;                       ///< Per-draw constants.
        std::array<float, 3> Position;        ///< World-space pivot used when associating frames.
    };

    /// Transfers skinned draws from the NV2A thread to the resolve pass.
    class Poses
    {
    public:
        /// @param frame Renderer frame being recorded.
        /// @param registers Vertex program constants.
        /// @param draw Assembled primitive, borrowed for this call only.
        void Capture(std::uint64_t frame, const runner::nv2a::Kelvin& registers, const runner::render::DrawCall& draw) noexcept;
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
            std::vector<Instance> Draws;      ///< Submitted instances.
        };

        /// @param draw Validated streams.
        /// @return Shared mesh for this draw, or null for invalid indices.
        std::shared_ptr<const Skin> Find(const runner::render::DrawCall& draw);
        std::mutex mutex;                              ///< Protects transfer of completed batches.
        std::array<Batch, 3> batches;                  ///< Recording, queued and resolving frames.
        std::vector<std::weak_ptr<const Skin>> meshes; ///< Recording-side lookups without retaining unloaded levels.
    };
}
