#include <graphics/raster/Shadows.hpp>
#include <stdexcept>

namespace graphics::raster
{
    Shadows::Shadows(const gpu::Device& owner, const gpu::Pass& pass, const std::filesystem::path& path) :
        device(owner),
        pending(pass.SlotCount)
    {
        begin = reinterpret_cast<PFN_vkCmdBeginRenderingKHR>(pass.GetDeviceProcAddr(pass.Device, "vkCmdBeginRenderingKHR"));
        end = reinterpret_cast<PFN_vkCmdEndRenderingKHR>(pass.GetDeviceProcAddr(pass.Device, "vkCmdEndRenderingKHR"));
        VkFormatProperties properties = {};
        vkGetPhysicalDeviceFormatProperties(pass.PhysicalDevice, VK_FORMAT_D32_SFLOAT, &properties);
        constexpr auto Required = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        if (!begin || !end || (properties.optimalTilingFeatures & Required) != Required)
            throw std::runtime_error("directional depth maps unsupported");
        try
        {
            constexpr VkDescriptorSetLayoutBinding Opacity = { 8, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
            const VkDescriptorSetLayoutCreateInfo descriptors = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &Opacity };
            gpu::Check(vkCreateDescriptorSetLayout(device.Handle, &descriptors, nullptr, &set), "coverage layout");
            constexpr VkPushConstantRange Projection = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 64 };
            const VkPipelineLayoutCreateInfo info = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &set, .pushConstantRangeCount = 1, .pPushConstantRanges = &Projection };
            gpu::Check(vkCreatePipelineLayout(device.Handle, &info, nullptr, &layout), "shadow layout");
            opaque = CreatePipeline(path, false);
            foliage = CreatePipeline(path, true);
        }
        catch (...)
        {
            Destroy();
            throw;
        }
    }

    Shadows::~Shadows()
    {
        Destroy();
    }

    void Shadows::Destroy() noexcept
    {
        vkDestroyPipeline(device.Handle, opaque, nullptr);
        vkDestroyPipeline(device.Handle, foliage, nullptr);
        vkDestroyPipelineLayout(device.Handle, layout, nullptr);
        vkDestroyDescriptorSetLayout(device.Handle, set, nullptr);
    }

    VkPipeline Shadows::CreatePipeline(const std::filesystem::path& path, bool cutouts)
    {
        using Vertex = scene::Canopy::Vertex;
        const VkVertexInputBindingDescription binding = { 0, cutouts ? std::uint32_t(sizeof(Vertex)) : 12u, VK_VERTEX_INPUT_RATE_VERTEX };
        constexpr VkVertexInputAttributeDescription Attributes[] = { { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 }, { 1, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(Vertex, Colour) }, { 2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, UV) } };
        const VkPipelineVertexInputStateCreateInfo vertex = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding, .vertexAttributeDescriptionCount = cutouts ? 3u : 1u, .pVertexAttributeDescriptions = Attributes };
        constexpr VkPipelineInputAssemblyStateCreateInfo assembly = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
        constexpr VkPipelineViewportStateCreateInfo viewport = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1 };
        constexpr VkPipelineRasterizationStateCreateInfo raster = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.f };
        constexpr VkPipelineMultisampleStateCreateInfo samples = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
        constexpr VkPipelineDepthStencilStateCreateInfo depth = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS };
        constexpr VkDynamicState Dynamic[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        const VkPipelineDynamicStateCreateInfo dynamic = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = Dynamic };
        constexpr VkPipelineRenderingCreateInfo rendering = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .depthAttachmentFormat = VK_FORMAT_D32_SFLOAT };
        auto project = gpu::LoadShader(device.Handle, path / (cutouts ? "Canopy.spv" : "Shadow.spv"));
        VkShaderModule discard = {};
        try
        {
            if (cutouts)
                discard = gpu::LoadShader(device.Handle, path / "Coverage.spv");
        }
        catch (...)
        {
            vkDestroyShaderModule(device.Handle, project, nullptr);
            throw;
        }
        const VkPipelineShaderStageCreateInfo stages[] = { { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = project, .pName = "main" }, { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = discard, .pName = "main" } };
        const VkGraphicsPipelineCreateInfo info = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &rendering, .stageCount = cutouts ? 2u : 1u, .pStages = stages, .pVertexInputState = &vertex, .pInputAssemblyState = &assembly, .pViewportState = &viewport, .pRasterizationState = &raster, .pMultisampleState = &samples, .pDepthStencilState = &depth, .pDynamicState = &dynamic, .layout = layout };
        VkPipeline result = {};
        const auto status = vkCreateGraphicsPipelines(device.Handle, VK_NULL_HANDLE, 1, &info, nullptr, &result);
        vkDestroyShaderModule(device.Handle, project, nullptr);
        vkDestroyShaderModule(device.Handle, discard, nullptr);
        gpu::Check(status, "shadow depth pipeline");
        return result;
    }
}
