#pragma once

#include <foundry/GPointer.hpp>
#include <foundry/Padding.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

/// Static meshes in BLACK's relocated unit data.
namespace black
{
    using foundry::GPointer;
    using foundry::Padding;

    /// Xbox texture and BLACK dictionary name after relocation.
    struct UnitTexture
    {
        std::uint32_t Common;         ///< D3D resource flags.
        std::uint32_t Data;           ///< Physical mapping.
        Padding<4> Unknown8;          ///< D3D lock state.
        std::uint32_t Format;         ///< Packed Xbox texture format.
        Padding<0x34 - 16> Unknown10; ///< Title metadata.
        std::uint32_t Encoding;       ///< Unpacked format.
        std::uint32_t Width;          ///< Base mip width.
        std::uint32_t Height;         ///< Base mip height.
        Padding<4> Unknown40;         ///< Texture metadata.
        std::array<char, 32> Name;    ///< Bounded dictionary entry.
    };

    /// Material prefix used to exclude glass, foliage and particles from opaque triangle queries.
    struct UnitMaterial
    {
        static constexpr std::uint8_t Blended = 0x0E; ///< Translucent passes.
        static constexpr std::uint8_t Cutout = 0x20;  ///< Uses a coverage mask.
        std::uint8_t Class;                           ///< Shader family.
        std::uint8_t Flags;                           ///< Draw classification.
        Padding<2> Unknown2;                          ///< Material metadata.
        GPointer<UnitTexture> Texture;                ///< Primary surface or baked atlas.
        GPointer<UnitTexture> Diffuse;                ///< Surface after an atlas in classes 1 and 8.
    };

    /// Indexed primitive range in a zone batch.
    struct UnitDraw
    {
        static constexpr std::uint32_t List = 5;  ///< Three independent indices per triangle.
        static constexpr std::uint32_t Strip = 6; ///< Alternating winding with degenerate joins.
        std::array<float, 4> Minimum;             ///< Lower bounds.
        std::array<float, 4> Maximum;             ///< Upper bounds.
        std::uint32_t Primitive;                  ///< Primitive topology.
        std::uint32_t Count;                      ///< Index count in the low word.
        GPointer<std::uint16_t> Indices;          ///< Batch-relative indices.
        Padding<4> Unknown2C;                     ///< Draw trailer.
    };

    /// One material's interleaved vertex stream and its ranges.
    struct UnitBatch
    {
        Padding<4> Unknown0;             ///< Batch header.
        GPointer<UnitMaterial> Material; ///< Rendering flags.
        Padding<4> Unknown8;             ///< Vertex buffer common field.
        std::uint32_t Physical;          ///< Physical address stored by Direct3D.
        Padding<4> Unknown10;            ///< Vertex buffer lock field.
        GPointer<UnitDraw> Draws;        ///< Ranges sharing this vertex buffer.
        std::uint32_t Count;             ///< Number of ranges.
        std::uint32_t Stride;            ///< Bytes between positions.
        Padding<4> Unknown20;            ///< Batch trailer.

        /// @param address Location of this batch in title memory.
        /// @return Vertex data in the same physical mapping window as the containing batch.
        GPointer<std::byte> Vertices(GPointer<UnitBatch> address) const noexcept
        {
            return GPointer<std::byte>((Physical & 0x0FFFFFFFu) | (address.GetAddress() & 0xF0000000u));
        }
    };

    /// Geometry stream for one visibility zone.
    struct UnitZone
    {
        Padding<0x10> Unknown0;      ///< Visibility data.
        GPointer<UnitBatch> Batches; ///< Material groups.
        std::uint32_t Count;         ///< Number of batches.
        Padding<0x18> Unknown18;     ///< Other zone resources.
    };

    /// Root of the resident unit in World::Slots.
    /// @note USA unit loader and the level geometry layout used by blackout-rt's UnitMesh reader.
    struct UnitGeometry
    {
        Padding<0x1C> Unknown0;         ///< Unit header.
        GPointer<UnitZone> Zones;       ///< Relocated zone array.
        Padding<0x90 - 0x20> Unknown20; ///< Other resident arrays.
        std::uint16_t Count;            ///< Number of static zones.
    };

    static_assert(offsetof(UnitGeometry, Zones) == 0x1C && offsetof(UnitGeometry, Count) == 0x90);
    static_assert(offsetof(UnitZone, Batches) == 0x10 && sizeof(UnitZone) == 0x30);
    static_assert(offsetof(UnitBatch, Physical) == 0x0C && offsetof(UnitBatch, Stride) == 0x1C && sizeof(UnitBatch) == 0x24);
    static_assert(offsetof(UnitDraw, Primitive) == 0x20 && offsetof(UnitDraw, Indices) == 0x28 && sizeof(UnitDraw) == 0x30);
}
