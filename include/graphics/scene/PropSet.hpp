#pragma once

#include <graphics/Export.hpp>

#include <graphics/scene/Camera.hpp>
#include <memory>
#include <span>
#include <vector>

namespace graphics::scene
{
    /// Immutable local-space triangles from one part of a resident unit model.
    struct GRAPHICS_API PropMesh
    {
        using Point = std::array<float, 3>; ///< Model-space coordinates in metres.
        std::uint32_t Stream = 0;           ///< Physical start of the position stream.
        std::uint32_t Surface = 0;          ///< First material word in the unit table. Zero for geometry-only builds.
        std::uint32_t Mask = UINT32_MAX;    ///< First triangle in unit coverage data, or UINT32_MAX for opaque geometry.
        std::vector<Point> Positions;       ///< Shared by all placements of the part.
        std::vector<std::uint32_t> Indices; ///< Non-degenerate triangle list.
        Point Centre = {};                  ///< Centre of the local bounding box.
        Point Half = {};                    ///< Half extents of the local bounding box.

        /// @param indices One independent indexed draw.
        /// @param strip Whether successive triangles share two vertices.
        void Append(std::span<const std::uint16_t> indices, bool strip);

        /// @param vertices Packed vertices covering the smallest referenced index range.
        /// @param stride Byte distance between successive positions.
        /// @return Whether positions and indices were validated and rebased.
        bool Decode(std::span<const std::byte> vertices, unsigned stride);

        /// @param table Shared mip and surface records of the resident unit.
        /// @param colour Average RGB with optional mip index in the upper byte.
        /// @param vertices Packed vertices beginning at the first decoded position.
        /// @param stride Byte distance between successive positions.
        void Describe(std::vector<std::uint32_t>& table, std::uint32_t colour, std::span<const std::byte> vertices, unsigned stride);
    };

    /// One current placement of a part, independent of the raster draw list.
    struct GRAPHICS_API RigidPart
    {
        std::shared_ptr<const PropMesh> Shape; ///< Shared geometry from the resident dictionary.
        Camera::Matrix Rows;                   ///< Three model-to-world dot products.
        std::uint64_t ID;                      ///< Resident index, pool, object index and part number, in that order.

        /// @return Stable snapshot index of the owning unit.
        unsigned Slot() const noexcept
        {
            return static_cast<unsigned>(ID >> 31);
        }

        /// @param bank Physical descriptor bank containing the part's opacity.
        /// @param coverage Bias of its local coverage records after packing.
        /// @return 24-bit ray instance tag selecting a rigid prop, its bank and the first coverage record.
        std::uint32_t Tag(unsigned bank, std::uint32_t coverage) const noexcept
        {
            if (Shape->Mask == UINT32_MAX)
                return 7;
            return 7 | (bank << 3) | ((Shape->Mask + coverage + 1) << 4);
        }

        /// @param transform Title's row-vector transformation in world space.
        /// @return Whether the transform is finite and invertible.
        bool SetPose(const Camera::Matrix& transform) noexcept;

        /// @param low Minimum of the transformed bounding box.
        /// @param high Maximum of the transformed bounding box.
        void Bounds(PropMesh::Point& low, PropMesh::Point& high) const noexcept;

        /// @param other Part in another snapshot.
        /// @return Whether the same placement still occupies the same space.
        bool operator==(const RigidPart& other) const = default;
    };

    /// A pose snapshot published only on placement, damage or motion changes.
    struct GRAPHICS_API PropSet
    {
        std::vector<RigidPart> Parts;       ///< Live instances ordered by ID.
        std::vector<std::uint32_t> Streams; ///< Sorted, unique sources already represented in Parts.

        /// @param parts Live model parts in pool order.
        explicit PropSet(std::span<const RigidPart> parts);

        /// @param stream Physical vertex array address.
        /// @return Whether the draw is already represented by a live model.
        bool Contains(std::uint32_t stream) const noexcept;
    };
}
