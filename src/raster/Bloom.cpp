#include <graphics/raster/Bloom.hpp>

#include <cmath>

namespace graphics::raster
{
    /// Quarter-resolution separable filter scratch images.
    struct Bloom::Targets
    {
        VkExtent2D Extent;     ///< Reduced extent.
        gpu::Image Highlights; ///< Extracted light, then blurred result.
        gpu::Image Temporary;  ///< Horizontal blur.

        /// @param owner Allocation device.
        /// @param commands First use in this slot.
        /// @param size Reduced image dimensions.
        Targets(const gpu::Device& owner, VkCommandBuffer commands, VkExtent2D size) :
            Extent(size)
        {
            for (auto* image : { &Highlights, &Temporary })
                image->Create(owner, size, VK_FORMAT_R16G16B16A16_SFLOAT);
            std::array<VkImageMemoryBarrier, 2> barriers = {};
            for (unsigned i = 0; i < 2; ++i)
                barriers[i] = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = i ? Temporary.Handle : Highlights.Handle, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 2, barriers.data());
        }
    };

    Bloom::Bloom(const gpu::Pass& pass, const runner::package::Path& folder) :
        device(pass),
        programs(device, folder, pass.SlotCount),
        frames(pass.SlotCount)
    {
    }

    Bloom::~Bloom()
    {
        if (last != UINT32_MAX)
            vkDeviceWaitIdle(device.Handle);
    }

    bool Bloom::Retire(std::uint64_t slot, bool idle)
    {
        const auto index = slot % frames.size();
        if (idle)
            frames[index].reset();
        if (last == index)
            last = UINT32_MAX;
        return idle && last == UINT32_MAX;
    }

    void Bloom::Record(const gpu::Pass& pass, const foundry::host::render::PassInfo& info, const scene::Lens& options)
    {
        last = pass.Slot;
        auto& slot = frames.at(pass.Slot);
        const VkExtent2D size = { (info.Size.Width + 3) / 4, (info.Size.Height + 3) / 4 };
        if (!slot || slot->Extent.width != size.width || slot->Extent.height != size.height)
            slot = std::make_unique<Targets>(device, pass.Commands, size);
        programs.Begin(pass);
        const float fraction = -std::expm1(-options.Strength);
        const std::array<float, 8> parameters = { 1.f / info.Size.Width, 1.f / info.Size.Height, 1.f / size.width, 1.f / size.height, fraction, options.Threshold, options.Radius, 0 };
        const auto constants = programs.Write(std::as_bytes(std::span(parameters)));
        const VkExtent2D groups = { (size.width + 7) / 8, (size.height + 7) / 8 };
        const auto light = slot->Highlights.View;
        const auto temporary = slot->Temporary.View;
        programs.Run(pass, "Highlights", groups, { { 8, pass.Colour.View, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }, { 36, light } }, constants);
        programs.Run(pass, "BloomX", groups, { { 8, light }, { 36, temporary } }, constants);
        programs.Run(pass, "BloomY", groups, { { 8, temporary }, { 36, light } }, constants);
        programs.Draw(pass, "Bloom", { { 8, light }, { 9, pass.Colour.View, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } }, constants, gpu::Output::Modulate);
    }
}
