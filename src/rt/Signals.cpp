#include <graphics/rt/Signals.hpp>

namespace graphics::rt
{
    Signals::Signals(const gpu::Device& device, VkCommandBuffer commands, VkExtent2D full, std::uint32_t divisor, bool filter, bool measure) :
        Full(full),
        Divisor(divisor),
        Size{ (full.width + divisor - 1) / divisor, (full.height + divisor - 1) / divisor }
    {
        constexpr VkAccessFlags Access = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        std::array<VkImageMemoryBarrier, 11> barriers = {};
        std::uint32_t count = 0;
        const auto make = [&](gpu::Image& image, VkExtent2D size, VkFormat format)
        {
            image.Create(device, size, format);
            barriers[count++] = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = Access, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image.Handle, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        };
        for (unsigned i = 0; i < (filter ? 2u : 1u); ++i)
        {
            make(Guides[i], Size, VK_FORMAT_R16G16B16A16_SFLOAT);
            if (filter)
            {
                make(Moments[i], Size, VK_FORMAT_R16G16B16A16_SFLOAT);
                make(Work[i], Size, VK_FORMAT_R16G16_SFLOAT);
            }
            if (divisor > 1)
                make(Refined[i], full, VK_FORMAT_R16G16B16A16_SFLOAT);
        }
        if (measure)
            make(Metrics, Size, VK_FORMAT_R16G16_SFLOAT);
        make(Noisy, Size, VK_FORMAT_R16G16_SFLOAT);
        if (filter)
            make(History, Size, VK_FORMAT_R16G16_SFLOAT);
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, count, barriers.data());
    }

    JointSignals::JointSignals(const gpu::Device& device, VkCommandBuffer commands, VkExtent2D size) :
        Size(size)
    {
        constexpr VkAccessFlags Access = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        std::array<VkImageMemoryBarrier, 13> barriers = {};
        std::uint32_t count = 0;
        const auto make = [&](gpu::Image& image, VkFormat format)
        {
            image.Create(device, size, format);
            barriers[count++] = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = Access, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image.Handle, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        };
        for (unsigned i = 0; i < 2; ++i)
        {
            make(Guides[i], VK_FORMAT_R16G16B16A16_SFLOAT);
            make(Moments[i], VK_FORMAT_R16G16B16A16_SFLOAT);
            make(Work[i], VK_FORMAT_R16G16B16A16_SFLOAT);
            make(Open[i], VK_FORMAT_R16G16_SFLOAT);
            make(Lit[i], VK_FORMAT_R16G16_SFLOAT);
        }
        make(Samples, VK_FORMAT_R16G16_SFLOAT);
        make(Ages, VK_FORMAT_R16G16B16A16_SFLOAT);
        make(History, VK_FORMAT_R16G16B16A16_SFLOAT);
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, count, barriers.data());
    }
}
