#pragma once

#include <graphics/Export.hpp>
#include <graphics/raster/Options.hpp>
#include <graphics/scene/Camera.hpp>
#include <graphics/scene/Level.hpp>
#include <optional>

namespace graphics::raster
{
    /// Scene constants shared by surface, ambient and volumetric passes at b0.
    struct GRAPHICS_API Lighting
    {
        using Vector = scene::Camera::Vector;   ///< HLSL float4.
        using Rows = std::array<Vector, 6>;     ///< Light-space projection rows for two cascades.
        Vector Lens = {};                       ///< Inverse scales and centre offset.
        Vector Depth = {};                      ///< Perspective depth numerator and bias.
        Vector Viewport = {};                   ///< Origin and dimensions.
        Vector Search = {};                     ///< Ambient radius and filter axis.
        Vector Fog = {};                        ///< Atmospheric falloff.
        Vector FogColour = {};                  ///< Original atmosphere.
        Vector Light = {};                      ///< View-space light direction.
        Vector Colour = {};                     ///< Direct irradiance.
        Vector Controls = {};                   ///< Saturation, occlusion and far depth.
        Vector Strength = {};                   ///< Shadow, reflection, bounce and scattering.
        Rows Shadow = {};                       ///< Eye-space to light-space projections.
        Vector Map = {};                        ///< Map validity, resolution, scattering and radiance.
        Vector Tuning = {};                     ///< Filter radius, step count, reach and smoothing.
        Vector Quality = {};                    ///< Reflection and bounce sampling.
        std::array<Vector, 16> Directions = {}; ///< Packed pairs of diffuse tap directions.
        Vector Local = {};                      ///< Count, intensity, fog and dithering.
        scene::Camera::Matrix World;            ///< View to world for local light queries.
        Vector Volume = {};                     ///< Reduced extent and mapping to output.
        /// @param camera View for the current scene.
        /// @param options Selected raster settings.
        /// @param atmosphere Game fog and lights.
        /// @param width World target width.
        /// @param height World target height.
        Lighting(const scene::Camera& camera, const Options& options, const Environment& atmosphere, unsigned width, unsigned height);

        /// Directional emitter shared by cascade preparation and ray queries.
        struct GRAPHICS_API Sun
        {
            Vector Direction;                            ///< World direction towards the disc.
            Vector Tint;                                 ///< Colour and radiance.
            bool Moon;                                   ///< Night sky.
            std::optional<std::array<float, 3>> Centre;  ///< World position for a finite emitter, absent for directional light.
            Vector Ambient = { .19f, .19f, .19f, .19f }; ///< Shaded irradiance in RGB and its luminance.

            /// @param previous Sky emitter before the camera moved.
            /// @return Whether both views share the same source and radiance.
            bool SameSource(const Sun& previous) const noexcept;
        };

        /// @param camera Scene transform.
        /// @param geometry Units in view, when available.
        /// @return The active unit’s fitted light, then a resident disc or the outdoor fallback.
        static Sun Resolve(const scene::Camera& camera, const scene::Geometry* geometry);

        /// @param camera Scene transform.
        /// @param options User-selected distance and resolution.
        /// @param geometry Active level units, if already loaded.
        /// @return Corresponding world-space to light-space projections.
        Rows Illuminate(const scene::Camera& camera, const Options& options, const scene::Geometry* geometry);
    };

    static_assert(sizeof(Lighting) == 41 * 16);
}
