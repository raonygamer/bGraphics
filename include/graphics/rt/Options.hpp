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

        bool Shadows = false;  ///< Trace visibility to directional and nearby lights.
        bool Indirect = false; ///< Gather light bounced off nearby surfaces.
        bool Shafts = false;   ///< Trace directional beams.
        bool Volume = false;   ///< Integrate scattering through lit air.

        /// @return Whether any lighting program contributes to the image.
        bool Lighting() const noexcept
        {
            return Enabled && View == Debug::Off && (Shadows || Indirect || Volume || Shafts);
        }

        /// @return Whether drawn models are needed for visibility queries.
        bool NeedsActors() const noexcept
        {
            if (!Enabled)
                return false;
            if (View == Debug::Alignment || View == Debug::Geometry)
                return Shadows || Indirect || Volume || Shafts || (Occlusion && Tracing != Mode::Static);
            return Lighting() || (Occlusion && Tracing != Mode::Static);
        }

        /// @return Whether any consumer needs the acceleration structure.
        bool Active() const noexcept
        {
            return Lighting() || (Enabled && (Occlusion || View == Debug::Geometry || View == Debug::Alignment));
        }
    };
}
