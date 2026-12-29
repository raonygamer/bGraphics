#pragma once

#include <graphics/Export.hpp>

#include <graphics/gpu/Resources.hpp>
#include <graphics/rt/Options.hpp>
#include <graphics/scene/Camera.hpp>

#include <array>
#include <cstdint>

namespace graphics::rt
{
    /// Register b1 of the ambient occlusion and denoising shaders.
    struct Effect
    {
        using UInt4 = std::array<std::uint32_t, 4>; ///< Four HLSL unsigned integers.
        scene::Camera::Matrix PreviousWorldToView;  ///< Last frame's eye space.
        scene::Camera::Vector PreviousProjectionXY; ///< Last projection.
        UInt4 Size;                                 ///< Signal size, pixel spacing and depth samples.
        scene::Camera::Vector Settings;             ///< Radius, strength, rays and history validity.
        UInt4 Sequence;                             ///< Frame index and filter radius.
    };

    static_assert(sizeof(Effect) == 128);

    /// Flag beside the kernel radius in Effect::Sequence: wide wavelet passes take half their taps.
    constexpr std::uint32_t SparseKernel = 0x100;
    /// Flag beside the kernel radius in Effect::Sequence: a visibility signal with hard edges. The temporal filter
    /// resamples its history with a sharp kernel, and a texel without support keeps its own estimate.
    constexpr std::uint32_t SharpSignal = 0x200;

    /// Device-local storage of one spatiotemporal variance guided filter, shared by successive frames in queue order.
    struct GRAPHICS_API Signals
    {
        VkExtent2D Full;                    ///< Original image size.
        std::uint32_t Divisor;              ///< Integer downsampling factor.
        VkExtent2D Size;                    ///< Signal grid rounded up at the edges.
        std::array<gpu::Image, 2> Guides;   ///< Ping-pong surface normals and depth.
        std::array<gpu::Image, 2> Moments;  ///< Ping-pong statistics.
        std::array<gpu::Image, 2> Work;     ///< Temporary filter results.
        std::array<gpu::Image, 2> Refined;  ///< Discontinuity history at full resolution for half-rate tracing.
        gpu::Image Noisy;                   ///< Current raw signal.
        gpu::Image Metrics;                 ///< Only allocated for the diagnostic views.
        gpu::Image History;                 ///< First wavelet output for reprojection, or for a SharpSignal the temporal result, alternating with Work[0].
        std::uint64_t Last = UINT64_MAX;    ///< Last filtered frame.
        std::uint64_t Revision = 0;         ///< Unit generation for the last result.
        VkSampleCountFlagBits Samples = {}; ///< Depth coverage used for the previous guides.
        Options Parameters = {};            ///< Parameters of the last result.
        unsigned Index = 0;                 ///< Next destination.

        /// @param device Device owning the signal allocation.
        /// @param commands Command buffer for initial transitions.
        /// @param full Dimensions of the destination.
        /// @param divisor Sampling interval.
        /// @param filter Allocate history, moments and wavelet storage.
        /// @param measure Capture query counters or temporal decisions.
        Signals(const gpu::Device& device, VkCommandBuffer commands, VkExtent2D full, std::uint32_t divisor, bool filter, bool measure);
    };

    /// Device-local storage of the filter that occlusion and a sun sampled over its disk share, both traced at every
    /// pixel from the same receivers.
    struct GRAPHICS_API JointSignals
    {
        VkExtent2D Size;                       ///< Render size.
        std::array<gpu::Image, 2> Guides;      ///< Ping-pong surface normals and depth.
        std::array<gpu::Image, 2> Moments;     ///< Ping-pong first and second moments, of occlusion and then of the sun.
        std::array<gpu::Image, 2> Work;        ///< Both values and their variance before the first wavelet step.
        std::array<gpu::Image, 2> Open;        ///< Occlusion alone in the wavelet steps.
        std::array<gpu::Image, 2> Lit;         ///< The sun alone in the wavelet steps. The first starts as its samples and their history codes.
        gpu::Image Samples;                    ///< This frame's samples of both.
        gpu::Image Ages;                       ///< Frames of the sun, its accumulated value and frames of occlusion.
        gpu::Image History;                    ///< Occlusion after the first wavelet step, the accumulated sun, and the frames of each.
        std::uint64_t Last = UINT64_MAX;       ///< Last filtered frame.
        std::uint64_t Revision = 0;            ///< Unit generation of the occlusion.
        std::uint64_t LightRevision = 0;       ///< Light generation of the sun.
        Options Parameters = {};               ///< Parameters of the last result.
        unsigned Index = 0;                    ///< Next destination.
        const gpu::Image* Occlusion = nullptr; ///< This frame's filtered occlusion, one of Open.

        /// @param device Device owning the images.
        /// @param commands Command buffer for initial transitions.
        /// @param size Render size.
        JointSignals(const gpu::Device& device, VkCommandBuffer commands, VkExtent2D size);
    };
}
