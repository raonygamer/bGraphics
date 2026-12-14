#include <graphics/raster/Renderer.hpp>

namespace graphics::raster
{
    namespace
    {
        using Vector = scene::Camera::Vector; ///< HLSL float4.

        /// Packed prefix of Scene at b0.
        struct Constants
        {
            Vector Lens;      ///< Inverse scales and centre offset.
            Vector Depth;     ///< Perspective depth numerator and bias.
            Vector Viewport;  ///< Upper left and dimensions.
            Vector Search;    ///< World radius, projected limit and filter axis.
            Vector Fog;       ///< Linear atmospheric falloff.
            Vector FogColour; ///< Contribution retained through occlusion.
            Vector Light;     ///< View-space direction.
            Vector Colour;    ///< Direct irradiance.
            Vector Controls;  ///< Saturation, occlusion strength and far depth.
        };
    }

    /// Both filter axes preserve view depth, so neither bleeds across silhouettes.
    struct Renderer::Targets
    {
        VkExtent2D Size;       ///< World extent.
        gpu::Image Visibility; ///< Raw visibility and depth.
        gpu::Image Filtered;   ///< Horizontal result.

        /// @param device Device owning both signals.
        /// @param commands First submission to use these images.
        /// @param size World resolution.
        Targets(const gpu::Device& device, VkCommandBuffer commands, VkExtent2D size) :
            Size(size)
        {
            for (auto* image : { &Visibility, &Filtered })
            {
                image->Create(device, size, VK_FORMAT_R32G32_SFLOAT);
                const VkImageMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .pNext = nullptr, .srcAccessMask = 0, .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image->Handle, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
                vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
            }
        }
    };

    Renderer::Renderer(const gpu::Pass& pass, const std::filesystem::path& directory) :
        device(pass),
        programs(device, directory, pass.SlotCount),
        pending(pass.SlotCount)
    {
    }

    Renderer::~Renderer()
    {
        vkDeviceWaitIdle(device.Handle);
    }

    void Renderer::Retire(std::uint64_t slot, bool idle)
    {
        pending.at(slot % pending.size()).reset();
        if (idle)
            active.reset();
    }

    void Renderer::Record(const gpu::Pass& pass, const runner::render::PassInfo& info, const scene::Camera& camera, Options options, const Environment& atmosphere)
    {
        const VkExtent2D size = { info.Size.Width, info.Size.Height };
        const auto mask = atmosphere.Classified ? pass.ReadStencil(info.Depth) : VK_NULL_HANDLE;
        if (!active || active->Size.width != size.width || active->Size.height != size.height)
            active = std::make_shared<Targets>(device, pass.Commands, size);
        else
            gpu::Synchronize(pass.Commands);
        pending.at(pass.Slot) = active;
        programs.Begin(pass);
        const auto& lens = camera.Projection;
        Constants constants = {};
        constants.Lens = { 1.f / lens[0], 1.f / lens[1], lens[2], lens[3] };
        constants.Depth = { camera.Depth[1], camera.Depth[0], 0, 0 };
        constants.Viewport = { 0, 0, float(size.width), float(size.height) };
        constants.Search = { options.Radius, .15f * size.height, 1, 0 };
        constants.Fog = atmosphere.Fade;
        constants.Fog[1] += constants.Fog[0] * camera.Depth[1];
        constants.Fog[0] *= camera.Depth[0];
        constants.FogColour = atmosphere.Colour;
        constants.Controls = { 1, options.Strength, 1, 0 };
        const auto write = [&]()
        {
            return programs.Write(std::as_bytes(std::span(&constants, 1)));
        };
        const VkExtent2D groups = { (size.width + 7) / 8, (size.height + 7) / 8 };
        const auto first = write();
        const auto raw = active->Visibility.View;
        const auto blurred = active->Filtered.View;
        constexpr auto Read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        if (mask)
            programs.Run(pass, options.Mode == Occlusion::GTAO ? "GTAOMasked" : "SSAOMasked", groups, { { 8, pass.Depth.View, Read }, { 10, mask, Read }, { 36, raw } }, first);
        else
            programs.Run(pass, options.Mode == Occlusion::GTAO ? "GTAO" : "SSAO", groups, { { 8, pass.Depth.View, Read }, { 36, raw } }, first);
        programs.Run(pass, "Blur", groups, { { 9, raw }, { 36, blurred } }, first);
        constants.Search[2] = 0;
        constants.Search[3] = 1;
        programs.Draw(pass, "Apply", { { 9, blurred } }, write(), gpu::Output::Modulate);
    }
}
