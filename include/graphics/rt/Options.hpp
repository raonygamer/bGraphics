#pragma once
#include <cstdint>

namespace graphics::rt
{
    /// Destination of the full-screen composite.
    enum class Debug : std::uint32_t
    {
        Off,       ///< Darken the original picture.
        Geometry,  ///< Trace the static scene with one tint per unit.
        Alignment, ///< Compare raster depth against the closest ray hit.
        Occlusion  ///< Show the filtered visibility.
    };

    /// Parameters copied into each world marker on the title thread.
    struct Options
    {
        bool Enabled = false;      ///< Master switch.
        bool Occlusion = true;     ///< Trace the hemisphere above each surface.
        std::uint32_t Quality = 1; ///< Low through ultra.
        Debug View = Debug::Off;   ///< Diagnostic output.
        float Strength = 1.f;      ///< Darkness multiplier.
        float Radius = 1.5f;       ///< Query distance in world units.

        /// @return Whether any consumer needs the acceleration structure.
        bool Active() const noexcept
        {
            return Enabled && (Occlusion || View == Debug::Geometry || View == Debug::Alignment);
        }
    };
}
