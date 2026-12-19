#pragma once

#include <foundry/GPointer.hpp>
#include <foundry/Padding.hpp>
#include <foundry/black/UnitFile.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

/// Static meshes in BLACK's relocated unit data.
namespace black
{
    using foundry::GPointer;
    using foundry::Padding;

    /// Colours of an indexed texture.
    /// @note A D3D palette resource, whose high two bits hold the log reduction from 256 entries. The disc files keep the same record.
    struct TexturePalette
    {
        std::uint32_t Common; ///< Resource flags and size.
        std::uint32_t Data;   ///< Physical mapping of A8R8G8B8 entries.

        /// @return Number of entries.
        std::uint32_t GetCount() const noexcept
        {
            return 256u >> (Common >> 30);
        }
    };

    /// Xbox texture and BLACK dictionary name after relocation.
    struct UnitTexture
    {
        std::uint32_t Common;             ///< D3D resource flags.
        std::uint32_t Data;               ///< Physical mapping.
        Padding<4> Unknown8;              ///< D3D lock state.
        std::uint32_t Format;             ///< Packed Xbox texture format.
        Padding<4> Unknown10;             ///< Size of a linear texture.
        GPointer<TexturePalette> Palette; ///< Colours of an indexed format.
        Padding<0x34 - 0x18> Unknown18;   ///< Title metadata.
        std::uint32_t Encoding;           ///< Unpacked format.
        std::uint32_t Width;              ///< Base mip width.
        std::uint32_t Height;             ///< Base mip height.
        Padding<4> Unknown40;             ///< Texture metadata.
        std::array<char, 32> Name;        ///< Bounded dictionary entry.
    };

    static_assert(sizeof(UnitTexture) == 0x64 && offsetof(UnitTexture, Palette) == 0x14 && offsetof(UnitTexture, Encoding) == 0x34);

    /// Material prefix used to classify streamed surfaces.
    struct UnitMaterial
    {
        static constexpr std::uint8_t Blended = 0x0E; ///< Blending modes, including layered lightmapped floors.
        /// @note The class 10 window strips in Vratska and the outdoor streaks in Naszran use material 0x0100150a. Local floodlights in Spetriniv use 0x0100050a.
        static constexpr std::uint8_t LightSheet = 0x10;
        static constexpr std::uint8_t Cutout = 0x20; ///< Uses a coverage mask.
        static constexpr std::uint8_t Distant = 15;  ///< Coarse terrain and bridge duplicates in Treneska.
        std::uint8_t Class;                          ///< Shader family.
        std::uint8_t Flags;                          ///< Draw classification.
        Padding<2> Unknown2;                         ///< Material metadata.
        GPointer<UnitTexture> Texture;               ///< Primary surface or baked atlas.
        GPointer<UnitTexture> Diffuse;               ///< Surface after an atlas in classes 1 and 8.

        /// @return Whether material alpha mixes baked surface layers over solid geometry.
        bool Layered() const noexcept
        {
            return (Class == 1 || Class == 8) && Flags == 2;
        }

        /// @return Whether the batch belongs in the full-detail visibility mesh.
        bool Occludes() const noexcept
        {
            // The distant shells intersect the detailed ground. Rays launched
            // between the two surfaces would see a ceiling over open terrain.
            return Class != Distant && (Layered() || (Flags & Cutout) || !(Flags & Blended));
        }
    };

    /// Indexed primitive range in a zone batch.
    struct UnitDraw
    {
        static constexpr std::uint32_t List = 5;  ///< Three independent indices per triangle.
        static constexpr std::uint32_t Strip = 6; ///< Alternating winding with degenerate joins.
        std::array<float, 4> Maximum;             ///< Upper bounds.
        std::array<float, 4> Minimum;             ///< Lower bounds.
        std::uint32_t Primitive;                  ///< Primitive topology.
        std::uint32_t Count;                      ///< Index count in the low word.
        GPointer<std::uint16_t> Indices;          ///< Batch-relative indices.
        Padding<4> Unknown2C;                     ///< Draw trailer.
    };

    /// @note The class 10 shader at 0x16E850 reads two colour vectors and the fade distance.
    struct AdditiveParameters
    {
        Padding<16> Unknown0;           ///< Shader state.
        std::array<float, 4> Colour;    ///< First gradient colour.
        std::array<float, 4> Secondary; ///< Second gradient colour.
        float Distance;                 ///< Visibility range.
    };

    /// The model dictionary uses eight-byte shader records, even for the final part.
    /// Unlike the zone format there is no following lightmap or diffuse pointer.
    struct ModelMaterial
    {
        std::uint8_t Class;            ///< Shader family.
        std::uint8_t Flags;            ///< Opacity and blending flags shared with zone draws.
        Padding<2> Unknown2;           ///< Material metadata.
        GPointer<UnitTexture> Texture; ///< Surface or cutout.
    };

    static_assert(sizeof(ModelMaterial) == 8 && offsetof(ModelMaterial, Texture) == 4);

    /// @note Model batches share the last 28 bytes of a zone batch.
    struct ModelBatch
    {
        Padding<4> Common;        ///< Vertex buffer common flags.
        std::uint32_t Physical;   ///< Xbox vertex data.
        Padding<4> Lock;          ///< Lock state.
        GPointer<UnitDraw> Draws; ///< Indexed passes.
        std::uint32_t Count;      ///< Number of passes.
        std::uint32_t Stride;     ///< Bytes per vertex.
        Padding<4> Flags;         ///< Rendering flags.
    };

    /// @note Part descriptors at 0x1640B0 use byte offsets into two separate tables.
    struct ModelPart
    {
        std::int16_t Material;   ///< Offset of the shader.
        std::int16_t Parameters; ///< Offset of its constants.
        std::uint8_t Frame;      ///< Local frame or 255 for model space.
        Padding<1> Flags;        ///< Part flags.
    };

    /// Geometry selected by a destructible component before frustum clipping.
    /// @note USA 0x1D103F selects the record and 0x1D1102 reads its LOD mask.
    struct ModelState
    {
        Padding<0x68> Unknown0;         ///< Behaviour and physics data.
        std::uint64_t Parts;            ///< Highest detail part mask.
        Padding<0xD0 - 0x70> Unknown70; ///< Other detail levels and bounds.
    };

    /// @note Bind transforms are composed through the parent table at 0x1CBCA8.
    struct UnitModel
    {
        using Matrix = decltype(PropPlacement::Matrix); ///< Row-vector affine transform.
        Padding<0x1c> Bounds;                           ///< Model metadata.
        GPointer<ModelBatch> Batches;                   ///< One batch per part.
        GPointer<ModelPart> Parts;                      ///< Part descriptors.
        std::uint32_t Count;                            ///< Number of parts.
        Padding<16> Distances;                          ///< LOD boundaries.
        GPointer<std::byte> Materials;                  ///< Material data.
        std::uint32_t MaterialBytes;                    ///< Size in bytes.
        GPointer<std::byte> Parameters;                 ///< Shader data.
        std::uint32_t ParameterBytes;                   ///< Size in bytes.
        GPointer<const ModelState> States;              ///< Component states shared by instances.
        Padding<8> Unknown4C;                           ///< Other resources.
        GPointer<Matrix> Frames;                        ///< Bind poses.
        GPointer<std::int32_t> Parents;                 ///< Parent indices, with -1 at a root.
        std::uint32_t FrameCount;                       ///< Number of joint matrices.
        Padding<8> Unknown60;                           ///< Component metadata.
        std::uint8_t StateCount;                        ///< Number of damage states.
        std::uint8_t ComponentCount;                    ///< Number of component records.
    };

    /// @note USA 0x1D1020 reads the live component before testing its bounds.
    struct PropComponent
    {
        Padding<4> Unknown0; ///< Component data.
        std::int32_t State;  ///< Index into the model state table, or -1 when absent.
        Padding<4> Unknown8; ///< State flags.
    };

    /// @note USA 0x1C8B25 clears the area visibility flag after a position test.
    ///       0x1BE850 restores it on area changes. 0x1CA5DC tests it before frustum culling.
    ///       The signed state at 0x1CA5EC selects the part mask read at 0x1CA6E8.
    struct CompactModel
    {
        Padding<0x70> Unknown0;            ///< Spatial registration.
        UnitModel::Matrix Root;            ///< World pose supplied to the renderer at 0x1CA798.
        Padding<0x13D - 0xB0> UnknownB0;   ///< Physics and model bindings.
        std::uint8_t Visible;              ///< Whether the current area draws this object.
        Padding<0x1A4 - 0x13E> Unknown13E; ///< Simulation data.
        std::int32_t State;                ///< Current damage state, negative when absent.
    };

    /// Live render state within a resident compound prop.
    /// @note USA 0x1D106A selects a joint or the alternate root at +0x140.
    ///        The draw mask at +0x180 excludes individual offscreen parts.
    struct CompoundModel
    {
        Padding<0x70> Unknown0;                       ///< Spatial registration.
        UnitModel::Matrix Root;                       ///< Current world transform.
        Padding<0x13D - 0xB0> UnknownB0;              ///< Physics and model bindings.
        std::uint8_t Visible;                         ///< Area visibility tested by the raster pass at 0x1D0F8C.
        Padding<2> Unknown13E;                        ///< Other model flags.
        UnitModel::Matrix Body;                       ///< Alternate transform for physical bodies.
        Padding<0x19C - 0x180> Unknown180;            ///< Draw mask and local pose.
        GPointer<const UnitModel::Matrix> Transforms; ///< World pose of each joint.
        GPointer<const PropComponent> Components;     ///< Current damage states.
        Padding<0x1F0 - 0x1A4> Unknown1A4;            ///< Simulation data.
        std::uint32_t UseBody;                        ///< Selects the alternate root.
        Padding<1> Unknown1F4;                        ///< Model flags.
        std::uint8_t Count;                           ///< Number of live component records.
    };

    static_assert(offsetof(UnitModel, StateCount) == 0x68 && offsetof(UnitModel, ComponentCount) == 0x69);
    static_assert(sizeof(ModelState) == 0xD0 && offsetof(UnitModel, States) == 0x48 && sizeof(PropComponent) == 12);
    static_assert(offsetof(CompactModel, Visible) == 0x13D && offsetof(CompactModel, State) == 0x1A4);
    static_assert(offsetof(CompoundModel, Visible) == 0x13D);
    static_assert(offsetof(CompoundModel, Transforms) == 0x19C && offsetof(CompoundModel, Count) == 0x1F5);

    /// Relocated model bundle in a unit.
    struct UnitModels
    {
        /// One resource keyed by the first two placement words.
        struct Entry
        {
            std::array<std::uint32_t, 2> Key; ///< Model identifier.
            GPointer<UnitModel> Model;        ///< Relocated geometry.
            Padding<4> Flags;                 ///< Entry metadata.
        };

        Padding<8> Key;          ///< Bundle identifier.
        std::uint32_t Count;     ///< Number of entries.
        GPointer<Entry> Entries; ///< Relocated dictionary.
    };

    static_assert(sizeof(ModelPart) == 6 && sizeof(ModelBatch) == 0x1C && sizeof(UnitModels::Entry) == 16);
    static_assert(offsetof(UnitModel, Frames) == 0x54 && offsetof(UnitModel, Materials) == 0x38);
    static_assert(offsetof(AdditiveParameters, Distance) == 0x30);

    /// @note Material dispatch at 0x173209 has four saved registers and five stack arguments.
    struct BatchDispatch
    {
        Padding<0x14> Saved;                     ///< Saved registers and return address.
        GPointer<ModelBatch> Batch;              ///< Vertex stream and draw ranges.
        GPointer<UnitMaterial> Material;         ///< Shader class.
        Padding<4> Unknown1C;                    ///< Draw state.
        GPointer<AdditiveParameters> Parameters; ///< Per-material constants.
    };

    /// One material's interleaved vertex stream and its ranges.
    struct UnitBatch
    {
        GPointer<AdditiveParameters> Parameters; ///< Class 10 shader constants.
        GPointer<UnitMaterial> Material;         ///< Rendering flags.
        Padding<4> Unknown8;                     ///< Vertex buffer common field.
        std::uint32_t Physical;                  ///< Physical address stored by Direct3D.
        Padding<4> Unknown10;                    ///< Vertex buffer lock field.
        GPointer<UnitDraw> Draws;                ///< Ranges sharing this vertex buffer.
        std::uint32_t Count;                     ///< Number of ranges.
        std::uint32_t Stride;                    ///< Bytes between positions.
        Padding<4> Unknown20;                    ///< Batch trailer.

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
        GPointer<UnitModels> Models;    ///< Placed model resources.
        Padding<8> Unknown24;           ///< Additional dictionaries.
        GPointer<PropPlacement> Props;  ///< Placed object transforms.
        Padding<0x90 - 0x30> Unknown30; ///< Other resident arrays.
        std::uint16_t Count;            ///< Number of static zones.
        std::uint16_t PropCount;        ///< Number of object placements.
    };

    static_assert(offsetof(UnitGeometry, Zones) == 0x1C && offsetof(UnitGeometry, Count) == 0x90);
    static_assert(offsetof(UnitZone, Batches) == 0x10 && sizeof(UnitZone) == 0x30);
    static_assert(offsetof(UnitBatch, Physical) == 0x0C && offsetof(UnitBatch, Stride) == 0x1C && sizeof(UnitBatch) == 0x24);
    static_assert(offsetof(UnitDraw, Primitive) == 0x20 && offsetof(UnitDraw, Indices) == 0x28 && sizeof(UnitDraw) == 0x30);
}
