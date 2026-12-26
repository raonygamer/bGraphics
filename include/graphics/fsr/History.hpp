#pragma once

#include <graphics/Export.hpp>

#include <graphics/gpu/Resources.hpp>
#include <graphics/scene/Camera.hpp>

#include <chrono>

/// Temporal reconstruction using FidelityFX.
namespace graphics::fsr
{
    class SuperResolution;

    /// One input resolution, output resolution and algorithm. Resources are recycled in GPU queue order.
    class GRAPHICS_API History
    {
    public:
        /// @param device Active graphics device.
        /// @param pass Device capabilities and recording scope for initialization.
        /// @param source Raster size.
        /// @param output Resolved size.
        /// @param version FidelityFX major version.
        History(const gpu::Device& device, const gpu::Pass& pass, VkExtent2D source, VkExtent2D output, int version);
        /// Releases the single-level views before their parent image.
        ~History();
        /// @param source Current raster dimensions.
        /// @param output New output size.
        /// @param version Requested major.
        /// @return True when all images can be reused.
        bool Fits(VkExtent2D source, VkExtent2D output, int version) const noexcept;
        /// @param commands Current command stream.
        /// @param reset True when previous values no longer project into this frame.
        void Prepare(VkCommandBuffer commands, bool reset);

        using Clock = std::chrono::steady_clock;  ///< Presentation clock.
        const VkExtent2D Input;                   ///< Raster dimensions.
        const VkExtent2D Output;                  ///< Reconstructed dimensions.
        const int Major;                          ///< Provider owning the history.
        const bool Compact;                       ///< FSR 3 uses formatless storage instructions with 16-bit images.
        const VkFormat PictureFormat;             ///< Shared by reconstruction and frame generation.
        std::uint64_t Last = UINT64_MAX;          ///< Previous renderer frame.
        std::uint32_t Age = 0;                    ///< Frames since a cut.
        float Delta = 0;                          ///< Time used by this resolve in seconds.
        bool Cut = true;                          ///< No usable predecessor for interpolation.
        Clock::time_point Time = {};              ///< Previous frame timestamp.
        scene::Camera Previous = {};              ///< Previous world transform.
        std::array<float, 2> Jitter = {};         ///< Previous sample position.
        gpu::Image Velocity;                      ///< Screen-space motion in UV units.
        gpu::Image Depth;                         ///< Final scene depth.
        gpu::Image Picture;                       ///< Output for composition.
        gpu::Image Counter;                       ///< Global downsampler workgroup counter.
        gpu::Image Pyramid;                       ///< Shading changes or log luminance.
        std::array<VkImageView, 6> Mips = {};     ///< Individual storage levels.
        gpu::Image Exposure;                      ///< Last exposure and luminance.
        gpu::Image Empty;                         ///< No external reactive or transparency mask.
        gpu::Image Nearest;                       ///< Reconstructed depth with unsigned atomic minimum.
        gpu::Image Dilated;                       ///< Expanded nearest depth.
        gpu::Image Masks;                         ///< Dilated reactive masks.
        gpu::Image Locks;                         ///< New locks at display resolution.
        std::array<gpu::Image, 2> Colour;         ///< Temporal colour feedback.
        std::array<gpu::Image, 2> Luma;           ///< Current and previous input luminance.
        std::array<gpu::Image, 2> LumaHistory;    ///< Temporal luminance.
        std::array<gpu::Image, 2> Accumulation;   ///< Accumulation or lock status.
        std::array<gpu::Image, 2> Flow;           ///< Dilated motion.
        gpu::Image Prepared;                      ///< Prepared FSR 2 colour.
        gpu::Image Farthest;                      ///< FSR 3 farthest depth.
        gpu::Image FarMip;                        ///< Half-resolution depth.
        gpu::Image Shading;                       ///< Half-resolution shading change.
        std::shared_ptr<SuperResolution> Context; ///< Device provider retained until the last referencing slot retires.
        gpu::Image Instability;                   ///< Unstable luminance mask.
    };
}
