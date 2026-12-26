#pragma once

#include <foundry/host/render/PassObserver.hpp>
#include <graphics/Export.hpp>

namespace graphics::fsr
{
    /// Choices copied with the camera into the render stream.
    struct Options
    {
        int Major = 0;           ///< Zero for ordinary scaling.
        int Quality = 2;         ///< Render scale, native AA, quality through ultra performance.
        bool Generation = false; ///< Interpolate between reconstructed frames.
        float Sharpness = 0.4f;  ///< RCAS strength.
    };

    /// @param options Selections for sample planning. Zero major releases the override.
    GRAPHICS_API void Configure(Options options) noexcept;
    /// @param horizontal Input width divided by output width.
    /// @param vertical Input height divided by output height.
    /// @return Samples in one jitter cycle for positive scale ratios.
    GRAPHICS_API std::uint32_t PhaseCount(float horizontal, float vertical) noexcept;
    /// @param frame Renderer frame number.
    /// @param native Back buffer dimensions.
    /// @param height Selected render height before quality mode.
    /// @param output Fitted window dimensions.
    /// @return Temporal offset, render size override and material mip bias.
    GRAPHICS_API foundry::host::render::SceneSample Sample(std::uint64_t frame, foundry::host::render::Extent native, std::uint32_t height, foundry::host::render::Extent output) noexcept;
}
