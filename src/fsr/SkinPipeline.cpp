#include <graphics/fsr/SkinMotion.hpp>
#include <graphics/gpu/Programs.hpp>

#include <stdexcept>

namespace graphics::fsr
{
    void SkinMotion::Initialize(const gpu::Pass& pass)
    {
        begin = reinterpret_cast<PFN_vkCmdBeginRenderingKHR>(pass.GetDeviceProcAddr(pass.Device, "vkCmdBeginRenderingKHR"));
        end = reinterpret_cast<PFN_vkCmdEndRenderingKHR>(pass.GetDeviceProcAddr(pass.Device, "vkCmdEndRenderingKHR"));
        if (!begin || !end)
            throw std::runtime_error("dynamic rendering unavailable");

        constexpr VkDescriptorSetLayoutBinding Bindings[] = {
            { 8, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
            { 64, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr }
        };
        const VkDescriptorSetLayoutCreateInfo descriptors = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = Bindings };
        gpu::Check(vkCreateDescriptorSetLayout(device.Handle, &descriptors, nullptr, &set), "skin descriptors");
        const VkPipelineLayoutCreateInfo description = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &set };
        gpu::Check(vkCreatePipelineLayout(device.Handle, &description, nullptr, &layout), "skin layout");

        using Vertex = scene::Skin::Vertex;
        constexpr VkVertexInputBindingDescription Binding = { 0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX };
        constexpr VkVertexInputAttributeDescription Attributes[] = {
            { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, Position) },
            { 1, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(Vertex, Weights) },
            { 2, 0, VK_FORMAT_R16G16B16A16_SINT, offsetof(Vertex, Rows) }
        };
        const VkPipelineVertexInputStateCreateInfo vertex = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &Binding, .vertexAttributeDescriptionCount = 3, .pVertexAttributeDescriptions = Attributes };
        const VkPipelineInputAssemblyStateCreateInfo assembly = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP };
        const VkPipelineViewportStateCreateInfo viewport = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1 };
        const VkPipelineRasterizationStateCreateInfo raster = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.f };
        const VkPipelineMultisampleStateCreateInfo samples = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
        constexpr VkPipelineColorBlendAttachmentState Channels = { .colorWriteMask = 3 };
        const VkPipelineColorBlendStateCreateInfo blend = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &Channels };
        constexpr VkDynamicState Dynamic[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        const VkPipelineDynamicStateCreateInfo dynamic = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = Dynamic };
        constexpr VkFormat Format = VK_FORMAT_R32G32_SFLOAT;
        const VkPipelineRenderingCreateInfo rendering = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1, .pColorAttachmentFormats = &Format };
        auto skin = gpu::LoadShader(device.Handle, path / "Skin.spv");
        VkShaderModule pixel = {};
        try
        {
            pixel = gpu::LoadShader(device.Handle, path / "SkinMotion.spv");
        }
        catch (...)
        {
            vkDestroyShaderModule(device.Handle, skin, nullptr);
            throw;
        }
        const VkPipelineShaderStageCreateInfo shaders[] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = skin, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = pixel, .pName = "main" }
        };
        const VkGraphicsPipelineCreateInfo info = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &rendering, .stageCount = 2, .pStages = shaders, .pVertexInputState = &vertex, .pInputAssemblyState = &assembly, .pViewportState = &viewport, .pRasterizationState = &raster, .pMultisampleState = &samples, .pColorBlendState = &blend, .pDynamicState = &dynamic, .layout = layout };
        auto result = vkCreateGraphicsPipelines(device.Handle, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
        vkDestroyShaderModule(device.Handle, skin, nullptr);
        vkDestroyShaderModule(device.Handle, pixel, nullptr);
        gpu::Check(result, "skin motion pipeline");
    }
}
