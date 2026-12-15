#pragma once

#include <foundry/GPointer.hpp>
#include <foundry/Padding.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

namespace black
{
    /// One live particle effect, before billboard generation and visibility tests.
    /// @note USA 0x16FE10 updates the layers at the given world position.
    struct ParticleEffect
    {
        foundry::Padding<0x50> Unknown0;          ///< Layer state.
        std::array<float, 4> Position;            ///< World origin.
        foundry::GPointer<const char> Definition; ///< Template beginning with its fixed-width name.
        foundry::Padding<0x70 - 0x64> Unknown64;  ///< Playback state.
    };

    /// One effect placed by a level unit.
    /// @note USA 0x177F55 tests the definition before calling the common update.
    struct PlacedEffect
    {
        foundry::Padding<0xB0> Unknown0;            ///< Placement data.
        ParticleEffect Effect;                      ///< Current instance.
        foundry::Padding<0x130 - 0x120> Unknown120; ///< Restart state.
    };

    /// Resident placements in one streaming slot.
    struct UnitEffects
    {
        foundry::GPointer<const PlacedEffect> Instances; ///< Contiguous unit data.
        std::uint8_t Count;                              ///< Number of placements.
        foundry::Padding<3> Unknown5;                    ///< Unmapped flags.
    };

    /// Attached and placed effects owned by the title thread.
    /// @note USA 0x17810D and 0x178124 pass the two tables to their update loops. At 0x176C2D the
    ///        attachment pointers follow 0x2300 bytes of instances, indexed by the live list at 0x176C27.
    struct ParticleSystem
    {
        foundry::Padding<0x65690> Unknown0;               ///< Other effect pools.
        std::array<ParticleEffect, 80> Attached;          ///< Slots, including inactive records.
        foundry::Padding<0x3440 - 0x2300> Unknown67990;   ///< Attachments and slot bookkeeping.
        foundry::GPointer<const std::uint16_t> Active;    ///< Live slot indices.
        foundry::Padding<4> Unknown68AD4;                 ///< Pool bookkeeping.
        std::uint16_t Count;                              ///< Number of live indices.
        foundry::Padding<0x82B10 - 0x68ADA> Unknown68ADA; ///< Transient effects.
        std::array<UnitEffects, 2> Units;                 ///< Streamed placements.
    };

    static_assert(sizeof(ParticleEffect) == 0x70 && offsetof(ParticleEffect, Definition) == 0x60);
    static_assert(sizeof(PlacedEffect) == 0x130 && sizeof(UnitEffects) == 8);
    static_assert(offsetof(ParticleSystem, Active) == 0x68AD0 && offsetof(ParticleSystem, Count) == 0x68AD8);
    static_assert(offsetof(ParticleSystem, Units) == 0x82B10);
}
