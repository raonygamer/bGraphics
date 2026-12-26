#pragma once

#include <graphics/Export.hpp>

#include <graphics/gpu/Resources.hpp>
#include <graphics/scene/Mesh.hpp>

namespace graphics::rt
{
    /// Repeating R8 masks packed with a periodic border for linear sampling.
    class GRAPHICS_API OpacityAtlas
    {
    public:
        /// @param device Renderer owning the cutouts.
        /// @param commands Upload commands for a new or retired slot.
        /// @param source Mapped acceleration input including the packed masks.
        /// @param start Byte offset of the mask planes.
        /// @param leaves Ordered material ranges sharing those planes.
        /// @return One encoded origin per draw or an empty span for buffer sampling.
        std::span<const std::uint32_t> Upload(const gpu::Device& device, VkCommandBuffer commands, VkBuffer source, std::uint32_t start, const scene::Canopy& leaves);
        /// @return Linear sampling view, or null when sampling the original buffer.
        VkImageView GetView() const noexcept;

    private:
        gpu::Image image;                      ///< Owned by the unit or the live acceleration slot.
        VkExtent2D extent = {};                ///< Current allocation in texels.
        std::vector<std::uint32_t> origins;    ///< Encoded origins in triangle batch order.
        std::vector<VkBufferImageCopy> copies; ///< Scratch for the interiors and repeated edges.
        bool failed = false;                   ///< Keep the manual path after allocation failure.
    };
}
