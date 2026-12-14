#pragma once

#include <foundry/Padding.hpp>

#include <cstddef>

namespace black
{
    /// Particle range data used by the particle visibility pass.
    /// @note The comparison at USA 0x16DF94 multiplies the particle cutoff in EDI by XMM1.
    struct ParticleRange
    {
        foundry::Padding<0xC4> Unknown0; ///< Particle data before the cutoff.
        float FarCut;                    ///< Unscaled cutoff.
    };

    /// Particle culling frustum.
    /// @note USA 0x16DF9E reads the second cutoff at EDX + 0x88.
    struct ParticleFrustum
    {
        foundry::Padding<0x88> Unknown0; ///< Unmapped view parameters.
        float FarCut;                    ///< Maximum distance from the camera.
    };

    static_assert(offsetof(ParticleRange, FarCut) == 0xC4 && offsetof(ParticleFrustum, FarCut) == 0x88);
}
