#pragma once

#include <graphics/Export.hpp>

#include <graphics/scene/Mesh.hpp>

/// Geometry consumed by inline ray queries.
namespace graphics::rt
{
    /// Shader addresses of one unit's model records in a shared stream.
    struct ModelOffsets
    {
        unsigned Bank = 0;           ///< Descriptor pair selected by the instance.
        std::uint32_t Coverage = 0;  ///< Bias of local-space cutout triangles.
        std::uint32_t Materials = 0; ///< Bias of local-space surface words.

        /// @param surface Original word offset in the unit material table.
        /// @return Packed 24-bit instance record, or zero when the optional surface cannot be represented.
        std::uint32_t GetRecord(std::uint32_t surface) const noexcept
        {
            if (!surface || surface >= 1u << 23 || Materials >= (1u << 23) - surface)
                return 0;
            return ((Materials + surface) << 1) | Bank;
        }
    };

    /// Packs multiple immutable meshes behind one pair of solid and masked descriptors.
    /// @note Only the build borrows these meshes. The resulting buffers outlive the snapshot.
    class GRAPHICS_API GeometryBatch
    {
    public:
        /// One source of world triangles and model attributes.
        struct Member
        {
            const scene::Mesh* Source; ///< Owned by the incoming snapshot.
            unsigned Index;            ///< Stable index in that snapshot.
            std::uint32_t First;       ///< First world-space solid triangle.
            std::uint32_t Materials;   ///< Start in the concatenated material tables.
            std::uint32_t Placed;      ///< Number of preceding local-space cutout triangles.
        };

        /// @param mesh Immutable source with at least one opaque triangle.
        /// @param index Snapshot index.
        /// @param limit Maximum buffer descriptor range in bytes.
        /// @return Whether the mesh fits without losing visibility or truncating a coverage tag.
        bool Append(const scene::Mesh& mesh, unsigned index, std::uint32_t limit);

        /// @param member One of the appended meshes.
        /// @param bank Physical descriptor index.
        /// @return Offsets used by an instance of this member's dictionary.
        ModelOffsets GetOffsets(const Member& member, unsigned bank) const noexcept;

        /// @return The original meshes in upload order.
        std::span<const Member> GetMembers() const noexcept
        {
            return members;
        }

        /// @return Required opaque buffer size in bytes, including the optional maps that fit.
        std::size_t GetSize() const noexcept;

        /// @return Number of packed world vertices.
        std::uint32_t GetVertexCount() const noexcept
        {
            return vertices;
        }

        /// @return Number of opaque triangles.
        std::uint32_t GetTriangleCount() const noexcept
        {
            return triangles;
        }

        /// @return First index in bytes from the start of the stream.
        std::uint32_t GetIndexOffset() const noexcept
        {
            return vertices * 12;
        }

        /// @return First colour in words from the first index, or zero without reflectance.
        std::uint32_t GetColourOffset() const noexcept
        {
            return colours ? triangles * 3 : 0;
        }

        /// @return Tagged word offset from the first index, or zero without surface data.
        std::uint32_t GetMaterialOffset() const noexcept;

        /// @param data Mapped output, at least GetSize() bytes.
        void Write(std::span<std::uint32_t> data) const;

        /// @param storage Temporary combined geometry when several units have cutouts.
        /// @return World-space cards followed by all local-space cards, borrowed until upload.
        const scene::Canopy& GetCutouts(scene::Canopy& storage) const;

    private:
        /// @return Directory size in words. Single-unit streams use their original layout.
        std::uint32_t GetDirectorySize() const noexcept;

        std::vector<Member> members; ///< Sources in this batch.
        std::uint32_t vertices = 0;  ///< Total opaque vertices.
        std::uint32_t triangles = 0; ///< Total opaque faces.
        std::uint32_t cards = 0;     ///< Cutout faces in world space.
        std::uint32_t placed = 0;    ///< Cutout faces in model space.
        std::uint32_t lastMask = 0;  ///< Final model's starting face in the local-space suffix.
        std::uint32_t masks = 0;     ///< Combined coverage data size in bytes, excluding its header.
        std::uint32_t materials = 0; ///< Material tables in words before adding the directory.
        bool colours = false;        ///< At least one source supplies average colours.
        bool textured = false;       ///< Optional UV and material data fit the device range.
    };

    /// Fits a resident scene into the two shader banks before any GPU allocation.
    struct GRAPHICS_API GeometryPlan
    {
        std::array<GeometryBatch, 2> Banks; ///< Physical solid and cutout descriptor pairs.
        std::vector<unsigned> Omitted;      ///< Meshes without room after giving the current area priority.

        /// @param meshes Snapshot of all resident units, borrowed through upload.
        /// @param priority Snapshot indices of the native banks, gameplay first.
        /// @param range Maximum storage buffer descriptor range in bytes.
        /// @param primitives Triangle limit for the combined level structure.
        GeometryPlan(std::span<const std::shared_ptr<const scene::Mesh>> meshes, std::array<unsigned, 2> priority, std::uint32_t range, std::uint64_t primitives);
    };
}
