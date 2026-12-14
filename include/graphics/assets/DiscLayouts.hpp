#pragma once
#include <cstddef>
#include <cstdint>

/// How the containers of the US disc (default.xbe SHA1 c5bfed25449c8212d7a976f15246e87ead57713f) describe what their
/// materials bind. Read from the game's load-time fix-ups; offsets are stored relative and relocated by the game.
namespace graphics::assets::layouts
{
    /// Zone and model tables of Unit_NN.bin.
    /// @note The USA loader relocates these fields at 0x1D3290.
    struct UnitHeader
    {
        std::uint8_t Unknown0[0x1C];  ///< Unmapped bytes in the disc record.
        std::uint32_t Zones;          ///< 0x1C, ZoneCount of them
        std::uint32_t Models;         ///< 0x20, a Dictionary of Model
        std::uint8_t Unknown24[0x1C]; ///< Unmapped bytes in the disc record.
        std::uint32_t Scatter;        ///< 0x40
        std::uint8_t Unknown44[0x4C]; ///< Unmapped bytes in the disc record.
        std::uint16_t ZoneCount;      ///< 0x90
        std::uint16_t Unknown92;      ///< Unmapped bytes in the disc record.
    };

    /// StUnit, fpguns and the second block of StLevel (0xB5E10)
    struct StageBlock
    {
        std::uint8_t Unknown0[0x20]; ///< Unmapped bytes in the disc record.
        std::uint32_t Models;        ///< 0x20, relative to the block
    };

    /// Root of the stage unit geometry.
    struct StageUnitHeader
    {
        std::uint32_t Unknown0[2]; ///< Unmapped bytes in the disc record.
        std::uint32_t Block;       ///< 0x08, a StageBlock (0x1DAF10)
    };

    /// StLevel.bin (0xB6030)
    struct StageLevelHeader
    {
        std::uint32_t Unknown0[3]; ///< Unmapped bytes in the disc record.
        std::uint32_t Block;       ///< 0x0C, a StageBlock
        std::uint32_t Unknown10;   ///< Unmapped bytes in the disc record.
        std::uint32_t Models;      ///< 0x14
    };

    /// guns*.bin (0xB5F20)
    struct GunsHeader
    {
        std::uint32_t TextureSource; ///< Texture dictionary.
        std::uint32_t Models;        ///< Model dictionary.
    };

    /// LevelDat.bin (0x1D6EF0)
    struct LevelDataHeader
    {
        std::uint8_t Unknown0[0x39C]; ///< Unmapped bytes in the disc record.
        std::uint32_t Models;         ///< 0x39C
    };

    /// Offset table mapping names to model records.
    struct Dictionary
    {
        std::uint32_t Unknown0[2]; ///< Unmapped bytes in the disc record.
        std::uint32_t Count;       ///< 0x08
        std::uint32_t Entries;     ///< 0x0C, relative to the dictionary
    };

    /// One model reference relative to its dictionary.
    struct DictionaryEntry
    {
        std::uint32_t Unknown0[2]; ///< Unmapped bytes in the disc record.
        std::uint32_t Value;       ///< 0x08, relative to the dictionary
        std::uint32_t UnknownC;    ///< Unmapped bytes in the disc record.
    };

    /// 0x1640B0. Offsets are relative to the model
    struct Model
    {
        std::uint8_t Unknown0[0x20];  ///< Unmapped bytes in the disc record.
        std::uint32_t Parts;          ///< 0x20, PartCount of ModelPart
        std::uint32_t PartCount;      ///< 0x24
        std::uint8_t Unknown28[0x10]; ///< Unmapped bytes in the disc record.
        std::uint32_t Materials;      ///< 0x38
        std::uint8_t Unknown3C[0x10]; ///< Unmapped bytes in the disc record.
        std::uint32_t Names;          ///< 0x4C, NameCount offsets of texture names
        std::uint32_t NameCount;      ///< 0x50
    };

    /// Submesh referencing its parent material table.
    struct ModelPart
    {
        std::int16_t Material;     ///< from Model::Materials
        std::uint16_t Unknown2[2]; ///< Unmapped bytes in the disc record.
    };

    /// 0x16130. Zone offsets are relative to the zone
    struct Zone
    {
        std::uint8_t Unknown0[0x10];  ///< Unmapped bytes in the disc record.
        std::uint32_t Batches;        ///< 0x10
        std::uint32_t BatchCount;     ///< Number of zone batches.
        std::uint8_t Unknown18[0x18]; ///< Unmapped bytes in the disc record.
    };

    /// One zone draw and its relative material offset.
    struct ZoneBatch
    {
        std::uint32_t Unknown0;      ///< Unmapped bytes in the disc record.
        std::int32_t Material;       ///< 0x04, relative to the zone
        std::uint8_t Vertices[0x1C]; ///< Vertex description.
    };

    /// 0x15A50: a mesh scattered over a unit, with one texture by name
    struct Scatter
    {
        std::uint8_t Unknown0[0x30]; ///< Unmapped bytes in the disc record.
        std::uint32_t Name;          ///< 0x30, relative to the section
    };

    static_assert(offsetof(UnitHeader, Scatter) == 0x40 && offsetof(UnitHeader, ZoneCount) == 0x90);
    static_assert(offsetof(LevelDataHeader, Models) == 0x39C);
    static_assert(offsetof(Model, Materials) == 0x38 && offsetof(Model, NameCount) == 0x50);
    static_assert(sizeof(DictionaryEntry) == 0x10 && sizeof(ModelPart) == 6);
    static_assert(sizeof(Zone) == 0x30 && sizeof(ZoneBatch) == 0x24);
}
