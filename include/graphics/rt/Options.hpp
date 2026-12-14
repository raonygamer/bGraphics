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

    /// Policy for geometry outside the streamed level.
    enum class Mode : std::uint32_t
    {
        Static, ///< Original level-only tracing.
        Full,   ///< Trace the level and visible actors together.
        Cached  ///< Reuse visibility away from moving geometry.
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

        Mode Tracing = Mode::Static; ///< World and actor sampling policy.

        /// @return Whether drawn models are needed for hemisphere queries.
        bool NeedsActors() const noexcept
        {
            return Enabled && Occlusion && Tracing != Mode::Static && (View == Debug::Off || View == Debug::Occlusion);
        }

        /// @return Whether any consumer needs the acceleration structure.
        bool Active() const noexcept
        {
            return Enabled && (Occlusion || View == Debug::Geometry || View == Debug::Alignment);
        }
    };
}
