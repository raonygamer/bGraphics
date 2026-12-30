#pragma once

#include <foundry/GPointer.hpp>
#include <foundry/Padding.hpp>
#include <foundry/black/SceneEffects.hpp>
#include <foundry/black/Weapon.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

namespace black
{
    /// Attached and placed effects owned by the title thread.
    /// @note USA 0x17810D and 0x178124 pass the two tables to their update loops. At 0x176C2D the
    ///        attachment pointers follow 0x2300 bytes of instances, indexed by the live list at 0x176C27.
    struct ParticleSystem
    {
        foundry::Padding<0x4E1F0> Unknown0;                                     ///< Other effect pools.
        MuzzleFlash Flash;                                                      ///< First-person billboard passed to 0x16B1E0 at USA 0x178CE0.
        foundry::Padding<0x65690 - 0x4E1F0 - sizeof(MuzzleFlash)> Unknown4E2BC; ///< Unmapped effects before Attached.
        std::array<ParticleEffect, 80> Attached;                                ///< Slots, including inactive records.
        foundry::Padding<0x3440 - 0x2300> Unknown67990;                         ///< Attachments and slot bookkeeping.
        foundry::GPointer<const std::uint16_t> Active;                          ///< Live slot indices.
        foundry::Padding<4> Unknown68AD4;                                       ///< Pool bookkeeping.
        std::uint16_t Count;                                                    ///< Number of live indices.
        foundry::Padding<0x68AF0 - 0x68ADA> Unknown68ADA;                       ///< Attachment bookkeeping.
        /// One-shot effects. USA 0x17812F passes this pool to 0x176950. Its update
        /// indexes 0x70-byte records through the live list. The USA pool reports 768 slots.
        std::array<ParticleEffect, 768> Transient;
        foundry::Padding<0x82AF0 - 0x7DAF0> Unknown7DAF0; ///< Slot tables.
        foundry::GPointer<const std::uint16_t> Playing;   ///< Live transient indices.
        foundry::Padding<4> Unknown82AF4;                 ///< Reverse index.
        std::uint16_t PlayingCount;                       ///< Occupied prefix of Playing.
        std::uint16_t Capacity;                           ///< Limit tested before allocation at USA 0x176650.
        foundry::Padding<0x82B10 - 0x82AFC> Unknown82AFC; ///< Playback bookkeeping.
        std::array<UnitEffects, 2> Units;                 ///< Streamed placements.
    };

    static_assert(offsetof(ParticleSystem, Flash) == 0x4E1F0 && offsetof(ParticleSystem, Attached) == 0x65690);
    static_assert(offsetof(ParticleSystem, Transient) == 0x68AF0 && offsetof(ParticleSystem, Playing) == 0x82AF0);
    static_assert(offsetof(ParticleSystem, PlayingCount) == 0x82AF8 && offsetof(ParticleSystem, Capacity) == 0x82AFA);
    static_assert(offsetof(ParticleSystem, Active) == 0x68AD0 && offsetof(ParticleSystem, Count) == 0x68AD8);
    static_assert(offsetof(ParticleSystem, Units) == offsetof(SceneEffects, Units));
}
