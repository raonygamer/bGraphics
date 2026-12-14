#pragma once
#include <graphics/fsr/windows/Provider.hpp>

namespace graphics::fsr
{
    /// @param image Resolved single-sample resource.
    /// @param format Vulkan storage format.
    /// @param size Signal extent.
    /// @param writable General layout for internal signals, read-only layout for title colour.
    /// @return Borrowed image descriptor with the original resource state.
    inline FfxApiResource Resource(VkImage image, VkFormat format, VkExtent2D size, bool writable)
    {
        VkImageCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = format;
        info.extent = { size.width, size.height, 1 };
        info.mipLevels = 1;
        info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
        if (writable)
            info.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
        return ffxApiGetResourceVK(image, ffxApiGetImageResourceDescriptionVK(image, info, 0), writable ? FFX_API_RESOURCE_STATE_UNORDERED_ACCESS : FFX_API_RESOURCE_STATE_COMPUTE_READ);
    }
}
