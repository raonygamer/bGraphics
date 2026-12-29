#pragma once

#include <graphics/Export.hpp>

#include <graphics/fsr/History.hpp>
#include <graphics/gpu/Capture.hpp>
#include <graphics/gpu/Dispatch.hpp>

namespace graphics::fsr
{
    /// Motion fields, scene change history and inpainting for a fixed resolution pair.
    class GRAPHICS_API Interpolation
    {
    public:
        /// @param device Renderer allocation domain.
        /// @param pass First recording scope using these dimensions.
        /// @param source Temporal reconstruction outputs.
        Interpolation(const gpu::Device& device, const gpu::Pass& pass, const History& source);
        /// Releases storage views before their image.
        ~Interpolation();
        /// @param source Reconstruction history for this frame.
        /// @return Whether both grids still match.
        bool Fits(const History& source) const noexcept;
        /// @param pass Renderer scope with the composed colour snapshot.
        /// @param programs Pipelines and completed descriptor slot.
        /// @param source Motion, depth and HUD-free scene. Trades colour and depth buffers after consumption.
        /// @param capture Optional recording of this frame's endpoints, vector fields and generated output.
        /// @return Whether the resulting frame has a continuous predecessor.
        bool Record(const gpu::Pass& pass, gpu::Dispatch& programs, History& source, gpu::Capture* capture);
        gpu::Image Output; ///< Interpolated colour including the current HUD.

    private:
        /// @param pass Borrowed recording scope.
        /// @param programs Shared shader interface.
        /// @param picture Current scene without UI.
        void Estimate(const gpu::Pass& pass, gpu::Dispatch& programs, VkImageView picture);
        /// @param pass Borrowed recording scope.
        /// @param programs Shared shader interface.
        /// @param constants Interpolation parameters.
        /// @param motion Build the game vector pyramid, otherwise colour.
        void Inpaint(const gpu::Pass& pass, gpu::Dispatch& programs, VkDescriptorBufferInfo constants, bool motion);
        static constexpr std::uint32_t Levels = 7;    ///< Optical flow pyramid levels.
        using Chain = std::array<gpu::Image, Levels>; ///< Individual storage surfaces.
        const VkExtent2D input;                       ///< Scene resolution.
        const int major;                              ///< Provider defining the exchanged picture format.
        const VkExtent2D display;                     ///< Presentation resolution.
        std::uint64_t last = UINT64_MAX;              ///< Last input sequence number.
        std::uint32_t age = 0;                        ///< Optical flow index since reset.
        std::array<Chain, 2> luma;                    ///< Current and previous luminance.
        Chain search;                                 ///< Hierarchical motion candidates.
        Chain filtered;                               ///< Median filtered block motion.
        gpu::Image histogram;                         ///< Nine region histograms.
        gpu::Image prior;                             ///< Previous distributions.
        gpu::Image divergence;                        ///< Partial scene change reductions.
        gpu::Image change;                            ///< Scene change detection.
        gpu::Buffer counters;                         ///< Pyramid rendezvous and frame count.
        gpu::Image previous;                          ///< Last scene without UI.
        gpu::Image distortion;                        ///< Identity lens displacement.
        gpu::Image previousDepth;                     ///< Actual depth paired with the last scene.
        gpu::Image privateDepth;                      ///< Dilation scratch when the upscaler provides none.
        gpu::Image velocity;                          ///< Motion associated with that surface.
        gpu::Image reprojected;                       ///< Reconstructed depth at the previous frame.
        gpu::Image intermediate;                      ///< Depth halfway between frames.
        std::array<gpu::Image, 2> game;               ///< Packed game motion.
        std::array<gpu::Image, 2> optical;            ///< Packed optical motion.
        gpu::Image mask;                              ///< Disocclusion weights.
        gpu::Image holes;                             ///< Colour inpainting mask.
        gpu::Image pyramid;                           ///< Downsample chain shared by both passes.
        std::array<VkImageView, 12> views = {};       ///< Storage views from largest to smallest.
    };

    /// @param size Input extent.
    /// @param width Pixels per group.
    /// @return Rounded up workgroup grid.
    constexpr VkExtent2D Groups(VkExtent2D size, std::uint32_t width)
    {
        return { (size.width + width - 1) / width, (size.height + width - 1) / width };
    }
}
