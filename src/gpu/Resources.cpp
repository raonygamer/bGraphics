#include <graphics/gpu/Resources.hpp>

#include <format>
#include <stdexcept>

namespace graphics::gpu
{
    void Check(VkResult result, std::string_view name)
    {
        if (result != VK_SUCCESS)
            throw std::runtime_error(std::format("{} failed ({})", name, static_cast<int>(result)));
    }

    Device::Device(const Pass& pass) :
        Handle(pass.Device)
    {
        vkGetPhysicalDeviceMemoryProperties(pass.PhysicalDevice, &Memory);
        vkGetPhysicalDeviceProperties(pass.PhysicalDevice, &Properties);
    }

    std::uint32_t Device::Find(std::uint32_t bits, VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred) const
    {
        std::uint32_t fallback = UINT32_MAX;
        for (std::uint32_t i = 0; i < Memory.memoryTypeCount; ++i)
        {
            const auto flags = Memory.memoryTypes[i].propertyFlags;
            if (!(bits & (1u << i)) || (flags & required) != required)
                continue;
            if ((flags & preferred) == preferred)
                return i;
            fallback = i;
        }
        if (fallback == UINT32_MAX)
            throw std::runtime_error("No suitable graphics memory type");
        return fallback;
    }

    Buffer::~Buffer()
    {
        if (Mapping)
            vkUnmapMemory(Owner, Memory);
        if (Handle)
            vkDestroyBuffer(Owner, Handle, nullptr);
        if (Memory)
            vkFreeMemory(Owner, Memory, nullptr);
    }

    void Buffer::Swap(Buffer& other) noexcept
    {
        std::swap(Owner, other.Owner);
        std::swap(Handle, other.Handle);
        std::swap(Memory, other.Memory);
        std::swap(Mapping, other.Mapping);
        std::swap(Address, other.Address);
        std::swap(Size, other.Size);
    }

    void Buffer::Create(const Device& device, VkDeviceSize size, VkBufferUsageFlags usage, bool mapped, PFN_vkGetBufferDeviceAddressKHR address, std::span<const std::uint32_t> families, VkMemoryPropertyFlags preferred)
    {
        Owner = device.Handle;
        if (address)
            usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        Size = size;
        const VkBufferCreateInfo info = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = size,
            .usage = usage,
            .sharingMode = families.size() > 1 ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE,
            .queueFamilyIndexCount = static_cast<std::uint32_t>(families.size()),
            .pQueueFamilyIndices = families.data(),
        };
        Check(vkCreateBuffer(Owner, &info, nullptr, &Handle), "vkCreateBuffer");
        VkMemoryRequirements requirements = {};
        vkGetBufferMemoryRequirements(Owner, Handle, &requirements);
        const VkMemoryAllocateFlagsInfo flags = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT };
        const auto properties = mapped ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        const VkMemoryAllocateInfo allocation{
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .pNext = address ? &flags : nullptr,
            .allocationSize = requirements.size,
            .memoryTypeIndex = device.Find(requirements.memoryTypeBits, properties, preferred)
        };
        Check(vkAllocateMemory(Owner, &allocation, nullptr, &Memory), "vkAllocateMemory(buffer)");
        Check(vkBindBufferMemory(Owner, Handle, Memory, 0), "vkBindBufferMemory");
        if (mapped)
            Check(vkMapMemory(Owner, Memory, 0, size, 0, &Mapping), "vkMapMemory");
        if (address)
        {
            const VkBufferDeviceAddressInfo query = { .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = Handle };
            Address = address(Owner, &query);
            if (!Address)
                throw std::runtime_error("Buffer has no device address");
        }
    }

    void Image::Swap(Image& other) noexcept
    {
        std::swap(Owner, other.Owner);
        std::swap(Handle, other.Handle);
        std::swap(Memory, other.Memory);
        std::swap(View, other.View);
        std::swap(Size, other.Size);
        std::swap(Format, other.Format);
    }

    Image::~Image()
    {
        if (View)
            vkDestroyImageView(Owner, View, nullptr);
        if (Handle)
            vkDestroyImage(Owner, Handle, nullptr);
        if (Memory)
            vkFreeMemory(Owner, Memory, nullptr);
    }

    void Image::Create(const Device& device, VkExtent2D size, VkFormat format, std::uint32_t levels, VkImageUsageFlags additional, std::uint32_t layers, VkImageAspectFlags aspect)
    {
        Owner = device.Handle;
        Size = size;
        Format = format;
        const VkImageCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format, .extent = { size.width, size.height, 1 }, .mipLevels = levels, .arrayLayers = layers, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = (aspect == VK_IMAGE_ASPECT_COLOR_BIT ? VK_IMAGE_USAGE_STORAGE_BIT : 0) | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | additional, .sharingMode = VK_SHARING_MODE_EXCLUSIVE
        };
        Check(vkCreateImage(Owner, &info, nullptr, &Handle), "vkCreateImage");
        VkMemoryRequirements requirements = {};
        vkGetImageMemoryRequirements(Owner, Handle, &requirements);
        const VkMemoryAllocateInfo allocation = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = requirements.size, .memoryTypeIndex = device.Find(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
        Check(vkAllocateMemory(Owner, &allocation, nullptr, &Memory), "vkAllocateMemory(image)");
        Check(vkBindImageMemory(Owner, Handle, Memory, 0), "vkBindImageMemory");
        const VkImageViewCreateInfo view = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = Handle, .viewType = layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D, .format = format, .subresourceRange = { aspect, 0, levels, 0, layers } };
        Check(vkCreateImageView(Owner, &view, nullptr, &View), "vkCreateImageView");
    }
}
