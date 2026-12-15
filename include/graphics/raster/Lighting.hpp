#pragma once
#include <graphics/raster/Options.hpp>
#include <graphics/scene/Camera.hpp>
#include <graphics/scene/Level.hpp>

namespace graphics::raster
{
    /// Scene constants shared by surface, ambient and volumetric passes at b0.
    struct Lighting
    {
        using Vector = scene::Camera::Vector;   ///< HLSL float4.
        using Rows = std::array<Vector, 6>;     ///< Light-space projection rows for two cascades.
        using Lights = std::array<Vector, 8>;   ///< One record per selected point or spot.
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
        Lights Positions = {};                  ///< View positions and radii.
        Lights Colours = {};                    ///< RGB and exponent.
        Lights Cones = {};                      ///< Direction and outer angle cosine.
        Lights Attenuation = {};                ///< Falloff and inner angle cosine.
        Vector Volume = {};                     ///< Reduced extent and mapping to output.
        /// @param camera View for the current scene.
        /// @param options Selected raster settings.
        /// @param atmosphere Game fog and lights.
        /// @param width World target width.
        /// @param height World target height.
        Lighting(const scene::Camera& camera, const Options& options, const Environment& atmosphere, unsigned width, unsigned height);

        /// Directional emitter shared by cascade preparation and ray queries.
        struct Sun
        {
            Vector Direction; ///< World direction towards the disc.
            Vector Tint;      ///< Colour and radiance.
            bool Moon;        ///< Night sky.
        };

        /// @param camera Scene transform.
        /// @param geometry Units in view, when available.
        /// @param lights Local emitters to supplement with fixtures, or null for directional light alone.
        /// @return The nearest celestial emitter, falling back to the original outdoor lighting.
        static Sun Resolve(const scene::Camera& camera, const scene::Geometry* geometry, LightSet* lights);

        /// @param camera Scene transform.
        /// @param options User-selected distance and resolution.
        /// @param geometry Active level units, if already loaded.
        /// @param lights Lights from the draw stream, before level fixtures.
        /// @return Corresponding world-space to light-space projections.
        Rows Illuminate(const scene::Camera& camera, const Options& options, const scene::Geometry* geometry, LightSet lights = {});
    };

    static_assert(sizeof(Lighting) == 69 * 16);
}
