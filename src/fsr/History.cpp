#include <graphics/fsr/History.hpp>
#include <graphics/gpu/Dispatch.hpp>

#include <algorithm>
#include <bit>

namespace graphics::fsr
{
    namespace
    {
        constexpr VkImageSubresourceRange All = { VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1 }; ///< Entire signal.
        constexpr VkFormat Scalar = VK_FORMAT_R32_SFLOAT;                                                        ///< Float storage in the SDK's HLSL.
        constexpr VkFormat Pair = VK_FORMAT_R32G32_SFLOAT;                                                       ///< Two-channel storage.
        constexpr VkFormat Vector = VK_FORMAT_R32G32B32A32_SFLOAT;                                               ///< Four-channel storage.

        /// @param physical Adapter whose storage features bRunner enables.
        /// @return Whether the FSR 3 shaders can write compact history and read new locks.
        bool SupportsCompactHistory(VkPhysicalDevice physical)
        {
            VkPhysicalDeviceFeatures features = {};
            vkGetPhysicalDeviceFeatures(physical, &features);
            if (!features.shaderStorageImageExtendedFormats || !features.shaderStorageImageReadWithoutFormat || !features.shaderStorageImageWriteWithoutFormat)
                return false;
            constexpr auto Required = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
            for (const auto format : { VK_FORMAT_R16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT })
            {
                VkFormatProperties properties = {};
                vkGetPhysicalDeviceFormatProperties(physical, format, &properties);
                if ((properties.optimalTilingFeatures & Required) != Required)
                    return false;
            }
            return true;
        }

        /// @param commands Open frame.
        /// @param image Allocated signal.
        /// @param value Initialization value in the format of the image.
        void Clear(VkCommandBuffer commands, const gpu::Image& image, VkClearColorValue value = {})
        {
            if (image.Handle)
                vkCmdClearColorImage(commands, image.Handle, VK_IMAGE_LAYOUT_GENERAL, &value, 1, &All);
        }
    }

    History::History(const gpu::Device& device, const gpu::Pass& pass, VkExtent2D source, VkExtent2D output, int version) :
        Input(source),
        Output(output),
        Major(version),
        Compact(Major == 3 && SupportsCompactHistory(pass.PhysicalDevice)),
        PictureFormat(Major == 4 || Compact ? VK_FORMAT_R16G16B16A16_SFLOAT : Vector)
    {
        const auto commands = pass.Commands;
        const bool third = Major == 3;
        const auto signal = Compact ? VK_FORMAT_R16_SFLOAT : Scalar;
        constexpr VkExtent2D Single = { 1, 1 };
        const VkExtent2D half = { source.width / 2, source.height / 2 };
        std::array<VkImageMemoryBarrier, 32> barriers = {};
        std::uint32_t count = 0;
        const auto make = [&](gpu::Image& image, VkExtent2D size, VkFormat format, std::uint32_t levels = 1)
        {
            VkImageUsageFlags transfer = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            if (&image == &Velocity)
                transfer |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
#ifdef _WIN32
            if (&image == &Picture)
                transfer |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
#endif
            image.Create(device, size, format, levels, transfer);
            barriers.at(count++) = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image.Handle, .subresourceRange = All };
        };
        make(Velocity, Input, Pair);
        make(Depth, Input, Scalar);
        make(Picture, Output, PictureFormat);
        if (Major == 4)
        {
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, count, barriers.data());
            return;
        }
        make(Counter, Single, VK_FORMAT_R32_UINT);
        make(Pyramid, half, third ? Pair : Scalar, 6);
        make(Exposure, Single, third ? Vector : Pair);
        make(Empty, Single, Scalar);
        make(Nearest, Input, VK_FORMAT_R32_UINT);
        make(Dilated, Input, Scalar);
        make(Masks, Input, third ? PictureFormat : Pair);
        make(Locks, Output, signal);
        for (int index = 0; index < 2; ++index)
        {
            make(Colour[index], Output, PictureFormat);
            make(Accumulation[index], third ? Input : Output, third ? signal : Pair);
            make(LumaHistory[index], third ? Input : Output, PictureFormat);
            if (third || index == 0)
                make(Luma[index], Input, Scalar);
            if (!third || index == 0)
                make(Flow[index], Input, Pair);
        }
        if (third)
        {
            make(Farthest, Input, Scalar);
            make(FarMip, half, Scalar);
            make(Shading, half, Scalar);
            make(Instability, Input, signal);
        }
        else
            make(Prepared, Input, Vector);
        for (std::uint32_t mip = 0; mip < Mips.size(); ++mip)
        {
            const VkImageViewCreateInfo view = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = Pyramid.Handle, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = third ? Pair : Scalar, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, mip, 1, 0, 1 } };
            const auto result = vkCreateImageView(device.Handle, &view, nullptr, &Mips[mip]);
            if (result != VK_SUCCESS)
            {
                for (auto created : Mips)
                    vkDestroyImageView(device.Handle, created, nullptr);
                gpu::Check(result, "FidelityFX mip");
            }
        }
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, count, barriers.data());
        Clear(commands, Empty);
        Clear(commands, Counter);
        gpu::Synchronize(commands);
    }

    History::~History()
    {
        for (auto view : Mips)
            if (view)
                vkDestroyImageView(Pyramid.Owner, view, nullptr);
    }

    bool History::Fits(VkExtent2D source, VkExtent2D output, int version) const noexcept
    {
        return Input.width == source.width && Input.height == source.height && Output.width == output.width && Output.height == output.height && Major == version;
    }

    void History::Prepare(VkCommandBuffer commands, bool reset)
    {
        if (Major == 4)
            return;
        if (reset)
        {
            Age = 0;
            Clear(commands, Exposure, { .float32 = { -1.f, Major == 3 ? 1.f : 1.e8f } });
            Clear(commands, Locks);
            Clear(commands, Pyramid);
            for (int index = 0; index < 2; ++index)
            {
                Clear(commands, Colour[index]);
                Clear(commands, Luma[index]);
                Clear(commands, LumaHistory[index]);
                Clear(commands, Accumulation[index]);
                Clear(commands, Flow[index]);
            }
            gpu::Synchronize(commands);
        }
        if (Major == 3 || reset)
        {
            Clear(commands, Nearest, { .uint32 = { std::bit_cast<std::uint32_t>(1.f) } });
            gpu::Synchronize(commands);
        }
    }
}
