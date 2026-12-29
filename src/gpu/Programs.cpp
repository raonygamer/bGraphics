#include <graphics/gpu/Programs.hpp>
#include <runner/package/Input.hpp>
#include <stdexcept>
#include <vector>

namespace graphics::gpu
{
    std::vector<std::uint32_t> ReadShader(const runner::package::Path& path)
    {
        const auto name = path.GetName().string();
        runner::package::Input file(path, std::ios::ate | std::ios::binary);
        const std::streamoff bytes = file.tellg();
        if (bytes < 20 || bytes > 4 * 1024 * 1024 || bytes % 4)
            throw std::runtime_error("Missing or malformed " + name);
        std::vector<std::uint32_t> words(static_cast<std::size_t>(bytes) / 4);
        if (!file.seekg(0).read(reinterpret_cast<char*>(words.data()), bytes) || words[0] != 0x07230203)
            throw std::runtime_error("Invalid shader " + name);
        return words;
    }

    VkShaderModule LoadShader(VkDevice owner, const runner::package::Path& path)
    {
        VkShaderModule handle = {};
        const auto words = ReadShader(path);
        const auto name = path.GetName().string();
        const auto bytes = words.size() * sizeof(words.front());
        const VkShaderModuleCreateInfo info = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = static_cast<std::size_t>(bytes), .pCode = words.data() };
        gpu::Check(vkCreateShaderModule(owner, &info, nullptr, &handle), name);
        return handle;
    }

    VkPipeline Fullscreen(const Pass& pass, VkPipelineLayout layout, VkShaderModule fullscreen, VkShaderModule pixel, const VkPipelineColorBlendAttachmentState& colour)
    {
        const VkPipelineShaderStageCreateInfo shaders[] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = fullscreen, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = pixel, .pName = "main" }
        };
        const VkPipelineVertexInputStateCreateInfo vertex = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        const VkPipelineInputAssemblyStateCreateInfo assembly = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
        const VkPipelineViewportStateCreateInfo viewport = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1 };
        const VkPipelineRasterizationStateCreateInfo raster = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.f };
        const VkPipelineMultisampleStateCreateInfo samples = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = pass.Samples };
        const VkPipelineColorBlendStateCreateInfo blend = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &colour };
        constexpr VkDynamicState Dynamic[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        const VkPipelineDynamicStateCreateInfo dynamic = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = Dynamic };
        const VkPipelineRenderingCreateInfo rendering = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1, .pColorAttachmentFormats = &pass.ColourFormat };
        const VkGraphicsPipelineCreateInfo info = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &rendering, .stageCount = 2, .pStages = shaders, .pVertexInputState = &vertex, .pInputAssemblyState = &assembly, .pViewportState = &viewport, .pRasterizationState = &raster, .pMultisampleState = &samples, .pColorBlendState = &blend, .pDynamicState = &dynamic, .layout = layout };
        VkPipeline result = {};
        gpu::Check(vkCreateGraphicsPipelines(pass.Device, VK_NULL_HANDLE, 1, &info, nullptr, &result), "vkCreateGraphicsPipelines");
        return result;
    }
}
