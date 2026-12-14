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

        bool Enhanced = false;           ///< Additional surface and lighting programs.
        float Saturation = 1;            ///< Surface chroma.
        float Shadows = 1;               ///< Directional visibility contrast.
        float Reflections = 1;           ///< Reflection intensity.
        float Bounce = 1;                ///< Indirect colour strength.
        float Lights = 1;                ///< Local light contribution.
        float Fog = 1;                   ///< Local light scattering.
        float Shafts = 1;                ///< Directional scattering.
        std::uint32_t Resolution = 2048; ///< Texels along each cascade.
        float Softness = 2;              ///< Visibility filter radius.
        float Range = 96;                ///< Half extent of the outer cascade.
        float Coverage = 0.35;           ///< Minimum opacity of a shadow caster.
        bool Smooth = true;              ///< Bilateral shaft smoothing.
        float Steps = 32;                ///< Integration strata per ray.
        float Density = 1;               ///< Scattering coefficient.
        float Extent = 100;              ///< Maximum distance for shafts.
        float March = 24;                ///< Number of reflection depth tests.
        float Reach = 8;                 ///< Reflection ray length.
        float Spread = 3;                ///< Bounce sampling radius.
        float Samples = 8;               ///< Diffuse tap count.

        /// @return Whether the ambient visibility filter contributes.
        bool HasOcclusion() const noexcept
        {
            return Mode != Occlusion::Off && Strength > 0;
        }

        /// @return Whether to prepare directional shadow geometry.
        bool CastsShadows() const noexcept
        {
            return Enhanced && (Shadows > 0 || Shafts > 0);
        }

        /// @return Whether the world needs a raster pass.
        bool Active() const noexcept
        {
            return HasOcclusion() || Enhanced;
        }
    };
}
