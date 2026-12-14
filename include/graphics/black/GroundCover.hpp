#pragma once

#include <foundry/Padding.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

/// BLACK's visibility data in title memory.
namespace black
{
    /// A candidate accepted by the ground-cover pass.
    /// @note USA 0x160921 indexes 16-byte records and stores the LOD in CL and the variation from EDX.
    struct GroundPatch
    {
        std::uint32_t ID;             ///< Patch supplied by the caller.
        float Distance;               ///< Depth used to keep the nearest patches.
        float Scale;                  ///< Fade factor.
        std::uint8_t Detail;          ///< LOD index.
        std::uint8_t Alternate;       ///< Secondary representation requested.
        foundry::Padding<2> UnknownE; ///< Record alignment.
    };

    /// Ground patches visible from the current viewpoint.
    /// @note USA 0x160919 limits the array to 63 and addresses it at EBX + 0x28.
    struct GroundCover
    {
        foundry::Padding<0x28> Unknown0;     ///< Prefix before visible patches.
        std::array<GroundPatch, 63> Patches; ///< Candidates in submission order.
    };

    /// Call frame at the ground patch capacity check.
    /// @note The original append path reads its first argument from EBP + 8 at 0x16091E.
    struct PatchFrame
    {
        foundry::Padding<8> Unknown0; ///< Saved frame and return address.
        std::uint32_t ID;             ///< Patch identifier.
    };

    static_assert(sizeof(GroundPatch) == 16 && offsetof(GroundCover, Patches) == 0x28 && offsetof(PatchFrame, ID) == 8);
}
