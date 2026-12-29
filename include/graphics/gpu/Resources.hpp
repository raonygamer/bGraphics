#pragma once

#include <graphics/Export.hpp>

#include <foundry/host/render/vulkan/Pass.hpp>

#include <memory>
#include <span>
#include <string_view>

/// Device resources belonging to the mod's ordered passes.
namespace graphics::gpu
{
    using foundry::host::render::vulkan::Pass;
    /// @param result Result of a required operation.
    /// @param name Operation reported on failure.
    GRAPHICS_API void Check(VkResult result, std::string_view name);

    /// Non-owning device information captured on the renderer's playback thread.
    struct GRAPHICS_API Device
    {
        VkDevice Handle;                              ///< Renderer device.
        VkPhysicalDeviceMemoryProperties Memory = {}; ///< Available memory types on that device.
        VkPhysicalDeviceProperties Properties = {};   ///< Buffer limits and alignments.

        /// @param pass First invocation on this device.
        explicit Device(const Pass& pass);
        /// @param bits Types allowed by the resource.
        /// @param required Mandatory flags.
        /// @param preferred Additional desirable flags.
        /// @return Index of a matching memory type.
        std::uint32_t Find(std::uint32_t bits, VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred = 0) const;
    };

    /// One buffer and its allocation. Host writes are permitted only on coherent mapped allocations.
    struct GRAPHICS_API Buffer
    {
        VkDevice Owner = VK_NULL_HANDLE;        ///< Device used for destruction.
        VkDeviceSize Size = 0;                  ///< Bound storage available for reuse.
        VkBuffer Handle = VK_NULL_HANDLE;       ///< Bound storage.
        VkDeviceMemory Memory = VK_NULL_HANDLE; ///< Exclusive allocation.
        void* Mapping = nullptr;                ///< Persistent mapping when requested.
        VkDeviceAddress Address = 0;            ///< Device virtual address for acceleration structure builds.
        /// Empty until allocated.
        Buffer() = default;
        /// Storage has a single owner.
        Buffer(const Buffer&) = delete;
        /// Buffers cannot be overwritten.
        Buffer& operator=(const Buffer&) = delete;
        /// @param other Exchange storage after the last reader has completed.
        void Swap(Buffer& other) noexcept;
        /// Releases buffer and backing storage.
        ~Buffer();
        /// @param device Owner and memory type information.
        /// @param size Accessible bytes.
        /// @param usage Operations permitted on this buffer.
        /// @param mapped Whether to map it for initial uploads or streaming writes.
        /// @param address Optional device address query loaded by the runner.
        /// @param families Distinct queue families sharing the buffer, empty for exclusive access.
        /// @param preferred Memory wanted where available. Cached memory suits buffers the host reads.
        void Create(const Device& device, VkDeviceSize size, VkBufferUsageFlags usage, bool mapped, PFN_vkGetBufferDeviceAddressKHR address = nullptr, std::span<const std::uint32_t> families = {}, VkMemoryPropertyFlags preferred = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    };

    /// Image shared between compute dispatches as a storage or sampled image.
    struct GRAPHICS_API Image
    {
        VkDevice Owner = VK_NULL_HANDLE;        ///< Device used for destruction.
        VkImage Handle = VK_NULL_HANDLE;        ///< Signal or guide image.
        VkDeviceMemory Memory = VK_NULL_HANDLE; ///< Device-local storage.
        VkImageView View = VK_NULL_HANDLE;      ///< Single colour aspect.
        VkExtent2D Size = {};                   ///< Extent of the first mip level.
        VkFormat Format = VK_FORMAT_UNDEFINED;  ///< Storage format.
        /// Empty until allocated.
        Image() = default;
        /// The allocation has one owner.
        Image(const Image&) = delete;
        /// Images cannot be overwritten.
        Image& operator=(const Image&) = delete;
        /// Releases the view, image and allocation in dependency order.
        ~Image();
        /// @param other Allocation to exchange without copying pixels.
        void Swap(Image& other) noexcept;
        /// @param device Physical and logical device properties.
        /// @param size Output extent.
        /// @param layers Number of array slices.
        /// @param aspect Colour or depth view.
        /// @param format Shader storage format.
        /// @param levels Number of mip levels accessible through the primary view.
        /// @param additional Additional usage flags for initialization, rendering or presentation.
        void Create(const Device& device, VkExtent2D size, VkFormat format, std::uint32_t levels = 1, VkImageUsageFlags additional = 0, std::uint32_t layers = 1, VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT);
    };
}
