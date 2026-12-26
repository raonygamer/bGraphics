#include <foundry/Logger.hpp>
#include <graphics/raster/Renderer.hpp>

namespace graphics::raster
{
    /// Both filter axes preserve view depth, so neither bleeds across silhouettes.
    struct Renderer::Targets
    {
        VkExtent2D Size;       ///< World extent.
        gpu::Image Visibility; ///< Raw visibility and depth.
        gpu::Image Filtered;   ///< Horizontal result.

        gpu::Image Radiance;  ///< Half-resolution scattering and view depth.
        gpu::Image Temporary; ///< Horizontal filter result.

        /// @param ambient Allocate visibility intermediates.
        /// @param smooth Allocate the intermediate bilateral pass.
        /// @param volume Allocate scattering intermediates.
        /// @param device Device owning both signals.
        /// @param commands First submission to use these images.
        /// @param size World resolution.
        Targets(const gpu::Device& device, VkCommandBuffer commands, VkExtent2D size, bool ambient, bool volume, bool smooth) :
            Size(size)
        {
            for (auto* image : { &Visibility, &Filtered, &Radiance, &Temporary })
            {
                const bool reduced = image == &Radiance || image == &Temporary;
                if (!(reduced ? volume : ambient) || (image == &Temporary && !smooth))
                    continue;
                const VkExtent2D half = { (size.width + 1) / 2, (size.height + 1) / 2 };
                image->Create(device, reduced ? half : size, reduced ? VK_FORMAT_R32G32B32A32_SFLOAT : VK_FORMAT_R32G32_SFLOAT);
                const VkImageMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .pNext = nullptr, .srcAccessMask = 0, .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image->Handle, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
                vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
            }
        }
    };

    Renderer::Renderer(const gpu::Pass& pass, const runner::package::Path& directory) :
        path(directory),
        device(pass),
        emitters(pass.SlotCount),
        programs(device, directory, pass.SlotCount),
        pending(pass.SlotCount)
    {
    }

    Renderer::~Renderer()
    {
        if (lastSlot != UINT32_MAX)
            vkDeviceWaitIdle(device.Handle);
    }

    bool Renderer::Retire(std::uint64_t slot, bool idle)
    {
        pending.at(slot % pending.size()).reset();
        if (shadows && shadows->Retire(slot, idle))
            shadows.reset();
        if (idle)
            active.reset();
        if (lastSlot == slot % pending.size())
            lastSlot = UINT32_MAX;
        return idle && lastSlot == UINT32_MAX;
    }

    void Renderer::Record(foundry::host::render::Backend& backend, const gpu::Pass& pass, const foundry::host::render::PassInfo& info, const scene::Camera& camera, Options options, const Environment& atmosphere, const scene::Geometry* geometry, const LightSet& lights)
    {
        lastSlot = pass.Slot;
        const VkExtent2D size = { info.Size.Width, info.Size.Height };
        const auto mask = atmosphere.Classified ? pass.ReadStencil(info.Depth) : VK_NULL_HANDLE;
        Lighting constants(camera, options, atmosphere, size.width, size.height);
        VkImageView shadow = {};
        if (options.Enhanced && (options.CastsShadows() || options.Lights > 0))
        {
            const auto rows = constants.Illuminate(camera, options, geometry);
            if (!fallback && geometry && options.CastsShadows())
            {
                try
                {
                    if (!shadows)
                        shadows = std::make_unique<Shadows>(device, pass, path);
                    shadow = shadows->Record(pass, *geometry, rows, options);
                    constants.Map[0] = 1;
                }
                catch (const std::exception& error)
                {
                    fallback = true;
                    foundry::Logger::Warn("raster: using screen-space visibility, {}", error.what());
                }
            }
        }
        if (!shadow && shadows)
            shadows->Retire(pass.Slot, true);
        auto& buffer = emitters.at(pass.Slot);
        if (options.HasLights())
        {
            if (!buffer)
                buffer = std::make_unique<gpu::LightBuffer>();
            constants.Local[0] = float(buffer->Update(device, geometry, lights.Sources));
        }
        else
            buffer.reset();
        const bool ambient = options.HasOcclusion();
        const bool volume = options.HasShafts() || (constants.Local[0] > 0 && options.Fog > 0 && options.Density > 0);
        if (!active || active->Size.width != size.width || active->Size.height != size.height || bool(active->Visibility.View) != ambient || bool(active->Radiance.View) != volume || bool(active->Temporary.View) != (volume && options.Smooth))
            active = std::make_shared<Targets>(device, pass.Commands, size, ambient, volume, options.Smooth);
        else if (ambient || volume)
            gpu::Synchronize(pass.Commands);
        pending.at(pass.Slot) = active;
        programs.Begin(pass);
        const auto write = [&]()
        {
            return programs.Write(std::as_bytes(std::span(&constants, 1)));
        };
        const VkExtent2D groups = { (size.width + 7) / 8, (size.height + 7) / 8 };
        const auto first = write();
        const gpu::Binding local = { .Index = 12, .Storage = buffer && buffer->Get() ? VkDescriptorBufferInfo{ buffer->Get(), 0, VK_WHOLE_SIZE } : first };
        constexpr auto Read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        const gpu::Binding depth = { 8, pass.Depth.View, Read };
        const gpu::Binding stencil = { 10, mask, Read };
        const gpu::Binding directional = { 9, shadow, Read };
        if (ambient)
        {
            const auto raw = active->Visibility.View;
            const auto blurred = active->Filtered.View;
            if (mask)
                programs.Run(pass, options.Mode == Occlusion::GTAO ? "GTAOMasked" : "SSAOMasked", groups, { depth, stencil, { 36, raw } }, first);
            else
                programs.Run(pass, options.Mode == Occlusion::GTAO ? "GTAO" : "SSAO", groups, { depth, { 36, raw } }, first);
            programs.Run(pass, "Blur", groups, { { 9, raw }, { 36, blurred } }, first);
        }
        constants.Search[2] = 0;
        constants.Search[3] = 1;
        const auto vertical = ambient || (volume && options.Smooth) ? write() : first;
        if (ambient)
            programs.Draw(pass, "Apply", { { 9, active->Filtered.View } }, vertical, gpu::Output::Modulate);
        if (!options.Enhanced)
            return;
        if (options.Shadows > 0 || options.Bounce > 0 || options.Reflections > 0 || options.Saturation != 1 || (options.Lights > 0 && constants.Local[0] > 0))
        {
            const auto snapshot = gpu::Pass::Open(backend, info, true);
            if (snapshot && snapshot->Colour.View)
            {
                const gpu::Binding scene = { 11, snapshot->Colour.View, Read };
                if (shadow && mask)
                    programs.Draw(pass, "SurfaceMaskedShadow", { depth, directional, stencil, scene, local }, first, gpu::Output::Replace);
                else if (shadow)
                    programs.Draw(pass, "SurfaceShadow", { depth, directional, scene, local }, first, gpu::Output::Replace);
                else if (mask)
                    programs.Draw(pass, "SurfaceMasked", { depth, stencil, scene, local }, first, gpu::Output::Replace);
                else
                    programs.Draw(pass, "Surface", { depth, scene, local }, first, gpu::Output::Replace);
            }
        }
        if (!volume)
            return;
        const VkExtent2D reduced = { (size.width + 15) / 16, (size.height + 15) / 16 };
        const auto scattering = active->Radiance.View;
        if (shadow)
            programs.Run(pass, "VolumeShadow", reduced, { depth, directional, { 36, scattering }, local }, first);
        else
            programs.Run(pass, "Volume", reduced, { depth, { 36, scattering }, local }, first);
        if (options.Smooth)
        {
            programs.Run(pass, "Filter", reduced, { { 11, scattering }, { 36, active->Temporary.View } }, first);
            programs.Run(pass, "Filter", reduced, { { 11, active->Temporary.View }, { 36, scattering } }, vertical);
        }
        if (mask)
            programs.Draw(pass, "CompositeMasked", { depth, stencil, { 11, scattering } }, first, gpu::Output::Modulate);
        else
            programs.Draw(pass, "Composite", { depth, { 11, scattering } }, first, gpu::Output::Modulate);
    }
}
