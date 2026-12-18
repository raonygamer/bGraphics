#pragma once
#include <array>
#include <cstdint>
#include <graphics/raster/LightSet.hpp>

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
        bool Reflective = false;          ///< A scene draw wrote the reflection mask.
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

        float Waves = 1;   ///< Surface gradient multiplier.
        float Swell = 1;   ///< Gradient multiplier of traced water, which keeps its waves when the raster waves are off.
        float Speed = 1;   ///< Rate of wave motion.
        float Scale = 1;   ///< Spatial period multiplier.
        float Water = 1;   ///< Water reflection gain.
        float Fade = 0;    ///< Particle depth range in metres.
        float Opacity = 1; ///< Opacity after intersection fading.

        /// @return Whether a particle draw needs custom shading.
        bool SoftParticles() const noexcept
        {
            return Fade > 0 || Opacity != 1;
        }

        /// @return Whether the ambient visibility filter contributes.
        bool HasOcclusion() const noexcept
        {
            return Mode != Occlusion::Off && Strength > 0;
        }

        /// @return Whether to replace the water draw and its original wave overlay.
        bool ReplacesWater() const noexcept
        {
            return TraceWater || (Enhanced && (Waves > 0 || Water > 0));
        }

        /// @return Whether to collect emitters and shade their surroundings.
        bool HasLights() const noexcept
        {
            return Enhanced && Lights > 0;
        }

        bool TraceReflections = false; ///< Reserve opaque reflections for the ray pass.
        bool TracePanes = false;       ///< The late ray pass also covers breakable glass.
        bool Relight = false;          ///< Replace vertex lighting on models that receive traced irradiance.
        float BakedReduction = 0;      ///< Attenuate shared colour and mask gradients on relit models.
        bool TraceMedium = false;      ///< The volume integral replaces the title fog on relit surfaces.
        bool Unbaked = false;          ///< Remove atlas lighting on recognised scenery.
        bool ReplaceMaps = false;      ///< Use traced radiance in place of environment textures.
        /// The ray pass reflects off the replaced water, which draws only the light the water returns from below.
        bool TraceWater = false;
        bool TraceLights = false;      ///< Particle and title lights feed the ray queries.

        /// @return Whether either lighting path needs the scene emitters.
        bool CollectLights() const noexcept
        {
            return TraceLights || HasLights();
        }

        /// @return Whether to observe translucent draws.
        bool ChangesMaterials() const noexcept
        {
            return CollectLights() || SoftParticles() || ReplacesWater() || (Enhanced && Reflections > 0);
        }

        /// @return Whether directional scattering needs visibility.
        bool HasShafts() const noexcept
        {
            return Enhanced && Shafts > 0 && Density > 0;
        }

        /// @return Whether to prepare directional shadow geometry.
        bool CastsShadows() const noexcept
        {
            return Enhanced && (Shadows > 0 || HasShafts());
        }

        /// @return Whether a unit's lighting or geometry is required.
        bool NeedsLevel() const noexcept
        {
            return CastsShadows() || ReplacesWater() || HasLights();
        }

        /// @return Whether the world needs a raster pass.
        bool Active() const noexcept
        {
            return HasOcclusion() || CastsShadows() || (Enhanced && (Lights > 0 || Saturation != 1 || Bounce > 0 || Reflections > 0));
        }
    };
}
