#pragma once

#include <graphics/Export.hpp>

#include <graphics/fsr/History.hpp>
#include <graphics/gpu/Dispatch.hpp>

namespace graphics::fsr
{
    /// One resolve after the foreground depth has been written.
    struct GRAPHICS_API Reconstruction
    {
        gpu::Dispatch& Programs;     ///< Active slot.
        const gpu::Pass& Pass;       ///< Destination scope.
        History& Images;             ///< Recycled input, output and feedback.
        VkImageView Source;          ///< Scene colour before the HUD.
        const scene::Camera& Camera; ///< Current projection.
        std::array<float, 2> Jitter; ///< Current sample offset in pixels.
        float Delta;                 ///< Time since the previous frame in seconds.
        float Sharpness;             ///< RCAS strength, zero to skip sharpening.

        /// @param stencil Final per-pixel surface classification, null on depth-only targets.
        /// @param depth Current resolved depth.
        void Motion(VkImageView stencil, VkImageView depth) const;
        /// Runs the selected SDK passes and composites once.
        void Run() const;
    };
}
