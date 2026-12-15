#pragma once

#include <graphics/scene/Camera.hpp>
#include <graphics/scene/Fixture.hpp>

namespace runner::d3d::layout
{
    struct Light;
}

namespace graphics::raster
{
    /// The nearest visible light volumes for one view, in stable priority order.
    class LightSet
    {
    public:
        using Vector = scene::Camera::Vector; ///< Four shader components.

        /// One local light in eye space.
        struct Source
        {
            Vector Position;               ///< Origin and range in metres.
            Vector Colour;                 ///< Radiance and spotlight falloff.
            Vector Cone = { 0, 0, 0, -1 }; ///< Unit axis and outer half-angle cosine.
            Vector Shape = { 0, 0, 0, 1 }; ///< Distance coefficients and inner half-angle cosine.
            float Score = 0;               ///< Squared distance divided by relative brightness.
        };

        std::array<Source, 8> Sources = {}; ///< Shader slots.
        unsigned Count = 0;                 ///< Number of occupied slots.

        /// @param camera Current scene transform.
        /// @param light Enabled XDK light record.
        void Add(const scene::Camera& camera, const runner::d3d::layout::Light& light) noexcept;

        /// @param camera Current scene transform.
        /// @param point World position and radius.
        /// @param tint Normalized RGB and strength.
        void Add(const scene::Camera& camera, const Vector& point, const Vector& tint) noexcept;

        /// @param camera Active eye.
        /// @param fixture Light extracted from resident geometry.
        void Add(const scene::Camera& camera, const scene::Fixture& fixture) noexcept;

    private:
        /// @param source Candidate in view space.
        /// @param weight Relative brightness for particle emitters.
        void Insert(Source source, float weight) noexcept;
    };
}
