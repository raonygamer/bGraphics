#include <foundry/Logger.hpp>
#include <graphics/fsr/Generation.hpp>

namespace graphics::fsr
{
    void Generation::Discover(const gpu::Pass& pass, Presentation* alternative)
    {
        fallback = alternative;
        physical = pass.PhysicalDevice;
        device = pass.Device;
        VkPhysicalDeviceSubgroupProperties groups = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES };
        VkPhysicalDeviceProperties2 properties = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &groups };
        vkGetPhysicalDeviceProperties2(physical, &properties);
        VkPhysicalDeviceFeatures features = {};
        vkGetPhysicalDeviceFeatures(physical, &features);
        VkFormatProperties output = {};
        vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_B10G11R11_UFLOAT_PACK32, &output);
        constexpr auto Required = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        supported = (groups.supportedStages & VK_SHADER_STAGE_COMPUTE_BIT) && (groups.supportedOperations & VK_SUBGROUP_FEATURE_ARITHMETIC_BIT) && (groups.subgroupSize == 32 || groups.subgroupSize == 64) && features.shaderStorageImageExtendedFormats && features.shaderStorageImageReadWithoutFormat && features.shaderStorageImageWriteWithoutFormat && (output.optimalTilingFeatures & Required) == Required && properties.properties.limits.maxPerStageDescriptorStorageImages >= 12 && properties.properties.limits.maxComputeWorkGroupInvocations >= 256 && properties.properties.limits.maxComputeWorkGroupSize[0] >= 256;
        retained.resize(pass.SlotCount);
    }

    void Generation::Retire(std::uint64_t index, bool enabled)
    {
        if (!retained.empty())
            retained[index % retained.size()].reset();
        if (!enabled)
            history.reset();
        recorded = UINT64_MAX;
    }

    void Generation::Record(runner::render::Backend& backend, const runner::render::PresentInfo& frame)
    {
        if (!chain || failed || !frame.Shown || frame.HDR10 || !signals || signals->Last != frame.Frame)
            return;
        // The HUD and reconstructed scene share the fitted picture. Bars belong
        // to the swapchain and must not enter the motion or optical flow grids.
        if (frame.Size.Width < 128 || frame.Size.Height < 128 || signals->Output.width != frame.Size.Width || signals->Output.height != frame.Size.Height)
            return;
        try
        {
            const auto pass = gpu::Pass::Inspect(backend, frame);
            if (!pass || !pass->Colour.View)
                return;
            slot = pass->Slot;
            if (!programs)
                programs = std::make_unique<gpu::Dispatch>(gpu::Device(*pass), directory, pass->SlotCount, 0);
            programs->Begin(*pass);
            if (!history || !history->Fits(*signals))
                history = std::make_shared<Interpolation>(gpu::Device(*pass), *pass, *signals);
            retained.at(slot) = history;
            if (history->Record(*pass, *programs, *signals))
                recorded = frame.Frame;
        }
        catch (const std::exception& error)
        {
            failed = true;
            foundry::Logger::Warn("fsr: interpolation unavailable, {}", error.what());
        }
    }
}
