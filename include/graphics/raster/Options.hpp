#pragma once
#include <array>
#include <cstdint>

/// Screen-space and material effects.
namespace graphics::raster
{
    /// Visibility estimator used before the first-person pass.
    enum class Occlusion : std::uint32_t
    {
        Off,  ///< Original lighting.
        SSAO, ///< Sixteen spiral taps.
        GTAO  ///< Three horizon slices.
    };

    /// Atmosphere observed on programmable scene draws.
    struct Environment
    {
        std::array<float, 4> Fade = {};   ///< Slope, intercept and upper limit of fog.
        std::array<float, 4> Colour = {}; ///< Normalized fog colour.
        bool Classified = false;          ///< Material bits written by the scene.
    };

    /// Settings captured once per world.
    struct Options
    {
        Occlusion Mode = Occlusion::Off; ///< Ambient visibility.
        float Strength = 1;              ///< Occlusion multiplier.
        float Radius = .8f;              ///< Radius in metres.

        /// @return Whether the world needs a raster pass.
        bool Active() const noexcept
        {
            return Mode != Occlusion::Off && Strength > 0;
        }
    };
}
