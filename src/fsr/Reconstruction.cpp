#include <algorithm>
#include <bit>
#include <cmath>
#include <graphics/fsr/Options.hpp>
#include <graphics/fsr/Reconstruction.hpp>

namespace graphics::fsr
{
    namespace
    {
        using Vector = std::array<float, 2>;                                ///< Two HLSL floats.
        using Lens = scene::Camera::Vector;                                 ///< Depth and projection scale.
        constexpr auto ReadOnly = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; ///< Borrowed title attachments.

        /// @param size Extent in pixels.
        /// @param side Width and height covered by one workgroup.
        /// @return Dispatch dimensions including partial edge groups.
        VkExtent2D Groups(VkExtent2D size, std::uint32_t side = 8)
        {
            return { (size.width + side - 1) / side, (size.height + side - 1) / side };
        }

        /// @param block Uniform record with DirectX field offsets.
        /// @return Bytes for a descriptor slice.
        template <typename T>
        std::span<const std::byte> Bytes(const T& block)
        {
            return std::as_bytes(std::span(&block, 1));
        }

        /// Shader register b0 in FidelityFX-SDK, upscalers/fsr3.
        struct Second
        {
            VkExtent2D Render;   ///< Current raster size.
            VkExtent2D Maximum;  ///< Maximum raster size.
            VkExtent2D Display;  ///< Display size.
            VkExtent2D Colour;   ///< Input colour extent.
            VkExtent2D Luma;     ///< Luminance texture at the shading mip.
            std::uint32_t Level; ///< Luminance mip index.
            std::uint32_t Index; ///< Frames since reset.
            Lens Depth;          ///< Conversion from stored to view depth.
            Vector Offset;       ///< Jitter in raster pixels.
            Vector Motion;       ///< UV units per velocity unit.
            Vector Ratio;        ///< Raster-to-output scale.
            Vector Cancellation; ///< Remove sample jitter from motion, zero for unjittered flow.
            float Exposure;      ///< Pre-exposure multiplier.
            float Previous;      ///< Prior pre-exposure.
            float Tangent;       ///< Tangent of the horizontal half angle.
            float Phases;        ///< Samples per sequence.
            float Time;          ///< Frame duration in seconds.
            float Dynamic;       ///< Dynamic resolution change factor.
            float Metres;        ///< Metres per world unit.
            float Padding;       ///< Last register padding.
        };

        /// Shader register b0 for the FSR 3 pass family.
        struct Third
        {
            VkExtent2D Render;      ///< Current raster size.
            VkExtent2D LastRender;  ///< Previous raster size.
            VkExtent2D Output;      ///< Reconstruction target size.
            VkExtent2D LastOutput;  ///< Previous output dimensions.
            VkExtent2D Limit;       ///< Maximum input extent.
            VkExtent2D OutputLimit; ///< Maximum output extent.
            Lens Depth;             ///< Device-to-view conversion.
            Vector Offset;          ///< Jitter in raster pixels.
            Vector LastOffset;      ///< Previous sample in pixels.
            Vector Motion;          ///< UV units per velocity unit.
            Vector Ratio;           ///< Raster-to-output scale.
            Vector Cancellation;    ///< Remove sample jitter from motion, zero for unjittered flow.
            float Tangent;          ///< Tangent of the horizontal half angle.
            float Phases;           ///< Samples per sequence.
            float Time;             ///< Frame duration in seconds.
            float Exposure;         ///< Pre-exposure multiplier.
            float Metres;           ///< Metres per world unit.
            float Index;            ///< Frames since reset.
            float Velocity;         ///< Influence of motion.
            float Reactive;         ///< Reactive mask multiplier.
            float Shading;          ///< Shading change multiplier.
            float Increase;         ///< History added per frame.
            float Minimum;          ///< Minimum disocclusion accumulation.
        };

        static_assert(sizeof(Second) == 128 && sizeof(Third) == 148);
    }

    void Reconstruction::Motion(VkImageView stencil, VkImageView depth) const
    {
        const auto& previous = Images.Age ? Images.Previous : Camera;

        const struct
        {
            scene::Camera::Matrix Inverse, View;
            Lens Projection, Previous, Depth;
            Vector Offset;
            VkExtent2D Size;
        } motion = { Camera.ViewToWorld, previous.WorldToView, Camera.Projection, previous.Projection, Camera.Depth, Jitter, Images.Input };

        if (stencil)
            Programs.Run(Pass, "Motion", Groups(Images.Input), { { 8, depth, ReadOnly }, { 9, stencil, ReadOnly }, { 36, Images.Velocity.View }, { 37, Images.Depth.View } }, Programs.Write(Bytes(motion)));
        else
            Programs.Run(Pass, "MotionDepth", Groups(Images.Input), { { 8, depth, ReadOnly }, { 36, Images.Velocity.View }, { 37, Images.Depth.View } }, Programs.Write(Bytes(motion)));
    }

    void Reconstruction::Run() const
    {
        auto& h = Images;
        const auto input = h.Input;
        const auto output = h.Output;
        const auto sourceGroups = Groups(input);
        const auto outputGroups = Groups(output);
        const auto pyramidGroups = Groups(input, 64);
        const auto i = h.Age % 2;
        const auto previous = i ^ 1;
        constexpr std::uint32_t Mip = 4;
        const std::uint32_t downsample[] = { std::min(12u, std::bit_width(std::max(input.width, input.height)) - 1u), pyramidGroups.width * pyramidGroups.height, 0, 0, input.width, input.height, 0, 0 };
        const auto pyramid = Programs.Write(Bytes(downsample));
        const Lens lens = { Camera.Depth[0], Camera.Depth[1], 1.f / Camera.Projection[0], 1.f / Camera.Projection[1] };
        const Vector ratio = { float(input.width) / output.width, float(input.height) / output.height };
        const float phases = float(PhaseCount(ratio[0], ratio[1]));
        const bool sharpen = Sharpness > 0.f;
        VkDescriptorBufferInfo uniform = {};
        if (h.Major == 2)
        {
            const Second constants = { input, input, output, input, { input.width >> (Mip + 1), input.height >> (Mip + 1) }, Mip, h.Age, lens, Jitter, { 1, 1 }, ratio, {}, 1, 1, lens[2], phases, Delta, 0, 1, 0 };
            uniform = Programs.Write(Bytes(constants));
            Programs.Run(Pass, "fsr2_compute_luminance_pyramid", pyramidGroups, { { 8, Source, ReadOnly }, { 36, h.Counter.View }, { 37, h.Mips[Mip] }, { 38, h.Mips[5] }, { 39, h.Exposure.View } }, uniform, pyramid);
            Programs.Run(Pass, "fsr2_reconstruct_previous_depth", sourceGroups, { { 8, h.Velocity.View }, { 9, h.Depth.View }, { 10, Source, ReadOnly }, { 11, h.Exposure.View }, { 36, h.Nearest.View }, { 37, h.Flow[i].View }, { 38, h.Dilated.View }, { 39, h.Luma[0].View } }, uniform);
            Programs.Run(Pass, "fsr2_depth_clip", sourceGroups, { { 8, h.Nearest.View }, { 9, h.Flow[i].View }, { 10, h.Dilated.View }, { 11, h.Empty.View }, { 12, h.Empty.View }, { 13, h.Flow[previous].View }, { 14, h.Velocity.View }, { 15, Source, ReadOnly }, { 17, h.Exposure.View }, { 36, h.Masks.View }, { 37, h.Prepared.View } }, uniform);
            Programs.Run(Pass, "fsr2_lock", sourceGroups, { { 8, h.Luma[0].View }, { 36, h.Locks.View }, { 37, h.Nearest.View } }, uniform);
            Programs.Run(Pass, sharpen ? "fsr2_accumulate" : "fsr2_accumulate_direct", outputGroups, { { 8, h.Exposure.View }, { 9, h.Masks.View }, { 10, h.Flow[i].View }, { 11, h.Colour[previous].View }, { 12, h.Accumulation[previous].View }, { 13, h.Prepared.View }, { 16, h.Pyramid.View }, { 18, h.LumaHistory[previous].View }, { 36, h.Colour[i].View }, { 37, h.Accumulation[i].View }, { 38, h.Picture.View }, { 39, h.Locks.View }, { 40, h.LumaHistory[i].View } }, uniform);
        }
        else
        {
            const Third constants = { input, input, output, output, input, output, lens, Jitter, h.Jitter, { 1, 1 }, ratio, {}, lens[2], phases, Delta, 1, 1, float(h.Age), 1, 1, 1, 1.f / 3.f, -1.f / 3.f };
            uniform = Programs.Write(Bytes(constants));
            // The instability pass overwrites this scratch image after reactivity consumes the motion and shading mask.
            const auto boundary = h.Instability.View;
            Programs.Run(Pass, h.Compact ? "fsr3upscaler_prepare_inputs_compact" : "fsr3upscaler_prepare_inputs", sourceGroups, { { 8, h.Velocity.View }, { 9, h.Depth.View }, { 10, Source, ReadOnly }, { 11, h.Luma[previous].View }, { 36, h.Flow[0].View }, { 37, h.Dilated.View }, { 38, h.Nearest.View }, { 39, h.Farthest.View }, { 40, h.Luma[i].View }, { 41, boundary } }, uniform);
            Programs.Run(Pass, "fsr3upscaler_luma_pyramid", pyramidGroups, { { 8, h.Luma[i].View }, { 9, h.Farthest.View }, { 36, h.Counter.View }, { 37, h.Exposure.View }, { 43, h.Mips[5] }, { 44, h.FarMip.View } }, uniform, pyramid);
            Programs.Run(Pass, "fsr3upscaler_shading_change_pyramid", pyramidGroups, { { 8, h.Luma[i].View }, { 9, h.Luma[previous].View }, { 10, h.Flow[0].View }, { 11, h.Exposure.View }, { 36, h.Counter.View }, { 37, h.Mips[0] }, { 38, h.Mips[1] }, { 39, h.Mips[2] }, { 40, h.Mips[3] }, { 41, h.Mips[4] }, { 42, h.Mips[5] } }, uniform, pyramid);
            Programs.Run(Pass, "fsr3upscaler_shading_change", Groups({ input.width / 2, input.height / 2 }), { { 8, h.Pyramid.View }, { 36, h.Shading.View } }, uniform);
            Programs.Run(Pass, h.Compact ? "fsr3upscaler_prepare_reactivity_compact" : "fsr3upscaler_prepare_reactivity", sourceGroups, { { 8, h.Nearest.View }, { 9, h.Flow[0].View }, { 10, h.Dilated.View }, { 11, boundary }, { 12, boundary }, { 13, h.Accumulation[previous].View }, { 14, h.Shading.View }, { 15, h.Luma[i].View }, { 16, h.Exposure.View }, { 36, h.Masks.View }, { 37, h.Locks.View }, { 38, h.Accumulation[i].View } }, uniform);
            Programs.Run(Pass, h.Compact ? "fsr3upscaler_luma_instability_compact" : "fsr3upscaler_luma_instability", sourceGroups, { { 8, h.Exposure.View }, { 9, h.Masks.View }, { 10, h.Flow[0].View }, { 12, h.LumaHistory[previous].View }, { 14, h.Luma[i].View }, { 36, h.LumaHistory[i].View }, { 37, h.Instability.View } }, uniform);
            const auto accumulate = h.Compact ? "fsr3upscaler_accumulate_compact" : "fsr3upscaler_accumulate";
            const auto direct = h.Compact ? "fsr3upscaler_accumulate_compact_direct" : "fsr3upscaler_accumulate_direct";
            Programs.Run(Pass, sharpen ? accumulate : direct, outputGroups, { { 8, h.Exposure.View }, { 9, h.Masks.View }, { 10, h.Flow[0].View }, { 11, h.Colour[previous].View }, { 13, h.FarMip.View }, { 15, h.Instability.View }, { 16, Source, ReadOnly }, { 36, h.Colour[i].View }, { 37, h.Picture.View }, { 38, h.Locks.View } }, uniform);
        }
        if (sharpen)
        {
            const float strength = std::exp2(-2.f * (1.f - Sharpness));
            const std::uint32_t rcas[] = { std::bit_cast<std::uint32_t>(strength), 0, 0, 0 };
            const auto third = h.Compact ? "fsr3upscaler_rcas_compact" : "fsr3upscaler_rcas";
            Programs.Run(Pass, h.Major == 2 ? "fsr2_rcas" : third, Groups(output, 16), { { 8, h.Exposure.View }, { 9, h.Colour[i].View }, { 36, h.Picture.View } }, uniform, Programs.Write(Bytes(rcas)));
        }
        Programs.Present(Pass, "Picture", h.Picture.View);
    }
}
