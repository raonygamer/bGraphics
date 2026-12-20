#pragma once

#include <graphics/scene/Camera.hpp>

#include <array>
#include <cstdint>

namespace graphics::scene
{
    /// Volume whose illumination differs from the previous frame's, as the lighting shader reads it.
    struct LightChange
    {
        /// What happened to the light, in order of how much of the stored light it spoils.
        enum class Event : std::uint32_t
        {
            Altered, ///< It moved or flickered. Only its direct light needs a refresh.
            Faded,   ///< A burst flares or fades, or a light went out. The diffuse history follows it too slowly.
            Appeared ///< It is new, so no stored bounce path holds its light.
        };

        Camera::Vector Sphere;                     ///< Centre and range.
        Event Kind;                                ///< What the shader discards.
        std::array<std::uint32_t, 3> Padding = {}; ///< Keeps the shader's 32-byte stride.
    };

    static_assert(sizeof(LightChange) == 32);
}
