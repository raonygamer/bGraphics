#include <graphics/rt/OpacityAtlas.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <foundry/Logger.hpp>

namespace graphics::rt
{
    VkImageView OpacityAtlas::GetView() const noexcept
    {
        return origins.empty() ? VK_NULL_HANDLE : image.View;
    }

    std::span<const std::uint32_t> OpacityAtlas::Upload(const gpu::Device& device, VkCommandBuffer commands, VkBuffer source, std::uint32_t start, const scene::Canopy& leaves)
    {
        origins.clear();
        copies.clear();
        if (failed || leaves.Draws.empty())
            return {};
        const auto limit = std::min(8192u, device.Properties.limits.maxImageDimension2D);
        const auto side = static_cast<unsigned>(std::sqrt(leaves.Alpha.size())) + 1;
        const auto width = std::min(limit, std::bit_ceil(std::max(side, std::ranges::max(leaves.Draws, {}, &scene::Canopy::Range::Width).Width + 1)));
        unsigned x = 0, y = 0, height = 0;
        for (const auto& patch : leaves.Draws)
        {
            // Live strips often share a plane. Reuse its border and origin.
            const auto offset = start + patch.Offset;
            auto first = copies.begin();
            while (first != copies.end() && first->bufferOffset != offset)
                first += 4;
            if (first != copies.end())
            {
                const auto& point = first->imageOffset;
                origins.push_back(0x80000000u | unsigned(point.x) | (unsigned(point.y) << 16));
                continue;
            }
            if (x + patch.Width + 1 > width)
            {
                x = 0;
                y += height;
                height = 0;
            }
            if (patch.Width >= width || y + patch.Height >= limit)
            {
                origins.clear();
                return {};
            }
            origins.push_back(0x80000000u | x | (y << 16));
            // The last column, row and corner duplicate the first. Sampling
            // just below texel zero wraps to the corresponding positive edge.
            for (unsigned edge = 0; edge < 4; ++edge)
            {
                const bool right = edge & 1, bottom = edge & 2;
                copies.push_back({
                    .bufferOffset = offset,
                    .bufferRowLength = patch.Width,
                    .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
                    .imageOffset = { int(x + (right ? patch.Width : 0)), int(y + (bottom ? patch.Height : 0)), 0 },
                    .imageExtent = { right ? 1u : patch.Width, bottom ? 1u : patch.Height, 1 },
                });
            }
            x += patch.Width + 1;
            height = std::max(height, patch.Height + 1);
        }
        if (width > extent.width || y + height > extent.height)
        {
            gpu::Image fresh;
            const VkExtent2D size = { std::max(extent.width, width), std::max(extent.height, std::min(limit, std::bit_ceil(y + height))) };
            try
            {
                fresh.Create(device, size, VK_FORMAT_R8_UNORM, 1, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
            }
            catch (const std::exception& error)
            {
                foundry::Logger::Warn("rt: opacity atlas unavailable, using buffer sampling, {}", error.what());
                failed = true;
                origins.clear();
                return {};
            }
            fresh.Swap(image);
            extent = size;
        }
        VkImageMemoryBarrier barrier = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = image.Handle,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        };
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        vkCmdCopyBufferToImage(commands, source, image.Handle, barrier.newLayout, static_cast<std::uint32_t>(copies.size()), copies.data());
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout = barrier.newLayout;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        return origins;
    }
}
