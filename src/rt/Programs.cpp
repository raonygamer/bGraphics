#include <graphics/rt/Programs.hpp>

#include <fstream>
#include <stdexcept>
#include <vector>

namespace graphics::rt
{
    Programs::Programs(VkDevice device, std::filesystem::path path) :
        owner(device),
        directory(std::move(path))
    {
        std::array<VkDescriptorSetLayoutBinding, 15> entries = {};
        for (std::uint32_t i = 0; i < entries.size(); ++i)
        {
            auto& entry = entries[i];
            entry.binding = i;
            entry.descriptorCount = i >= 13 ? 2 : 1;
            entry.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
            if (i < 3)
                entry.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            else if (i == 3)
                entry.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
            else if (i < 11)
                entry.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            else if (i < 13)
                entry.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            else
                entry.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        }
        const VkDescriptorSetLayoutCreateInfo bindings = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = static_cast<std::uint32_t>(entries.size()),
            .pBindings = entries.data(),
        };
        gpu::Check(vkCreateDescriptorSetLayout(owner, &bindings, nullptr, &Bindings), "vkCreateDescriptorSetLayout");
        const VkPipelineLayoutCreateInfo layout = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &Bindings };
        if (const auto status = vkCreatePipelineLayout(owner, &layout, nullptr, &Layout); status != VK_SUCCESS)
        {
            vkDestroyDescriptorSetLayout(owner, Bindings, nullptr);
            gpu::Check(status, "vkCreatePipelineLayout");
        }
    }

    Programs::~Programs()
    {
        for (const auto& [key, pipeline] : pipelines)
            vkDestroyPipeline(owner, pipeline, nullptr);
        for (const auto& [key, module] : modules)
            vkDestroyShaderModule(owner, module, nullptr);
        vkDestroyPipelineLayout(owner, Layout, nullptr);
        vkDestroyDescriptorSetLayout(owner, Bindings, nullptr);
    }

    VkShaderModule Programs::Load(Stage stage, bool multi)
    {
        constexpr std::array Names = { "Guides", "Occlusion", "Temporal", "Variance", "Wavelet", "Refine", "Composite", "DebugView", "Fullscreen" };
        auto& handle = modules[{ stage, multi }];
        if (handle)
            return handle;
        const auto name = std::string(Names[static_cast<std::size_t>(stage)]) + (multi ? "MS.spv" : ".spv");
        std::ifstream file(directory / name, std::ios::ate | std::ios::binary);
        const std::streamoff bytes = file.tellg();
        if (bytes < 20 || bytes > 1024 * 1024 || bytes % 4)
            throw std::runtime_error("Missing or malformed " + name);
        std::vector<std::uint32_t> words(static_cast<std::size_t>(bytes) / 4);
        if (!file.seekg(0).read(reinterpret_cast<char*>(words.data()), bytes) || words[0] != 0x07230203)
            throw std::runtime_error("Invalid shader " + name);
        const VkShaderModuleCreateInfo info = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = static_cast<std::size_t>(bytes), .pCode = words.data() };
        gpu::Check(vkCreateShaderModule(owner, &info, nullptr, &handle), name);
        return handle;
    }

    VkPipeline Programs::Get(Stage stage, const gpu::Pass& pass, bool show)
    {
        const bool graphics = stage == Stage::Composite || stage == Stage::DebugView;
        const bool multi = pass.DepthSamples.View != VK_NULL_HANDLE;
        const auto sampleType = multi ? VK_SAMPLE_COUNT_2_BIT : VK_SAMPLE_COUNT_1_BIT;
        auto& pipeline = pipelines[{ stage, graphics ? pass.ColourFormat : VK_FORMAT_UNDEFINED, graphics ? pass.Samples : sampleType, show }];
        if (pipeline)
            return pipeline;
        if (graphics)
            pipeline = Composite(stage, pass, show);
        else
        {
            const VkComputePipelineCreateInfo info = {
                .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = Load(stage, multi), .pName = "main" },
                .layout = Layout,
            };
            gpu::Check(vkCreateComputePipelines(owner, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline), "vkCreateComputePipelines");
        }
        return pipeline;
    }

    VkPipeline Programs::Composite(Stage stage, const gpu::Pass& pass, bool show)
    {
        const VkPipelineShaderStageCreateInfo shaders[] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = Load(Stage::Fullscreen, false), .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = Load(stage, pass.DepthSamples.View != VK_NULL_HANDLE), .pName = "main" }
        };
        const VkPipelineVertexInputStateCreateInfo vertex = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        const VkPipelineInputAssemblyStateCreateInfo assembly = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
        const VkPipelineViewportStateCreateInfo viewport = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1 };
        const VkPipelineRasterizationStateCreateInfo raster = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.f };
        const VkPipelineMultisampleStateCreateInfo samples = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = pass.Samples };
        const bool debug = stage == Stage::DebugView;
        const VkPipelineColorBlendAttachmentState colour = {
            .blendEnable = show ? VK_FALSE : VK_TRUE,
            .srcColorBlendFactor = debug ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_ZERO,
            .dstColorBlendFactor = debug ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : VK_BLEND_FACTOR_SRC_COLOR,
            .colorBlendOp = VK_BLEND_OP_ADD,
            .srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO,
            .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
            .alphaBlendOp = VK_BLEND_OP_ADD,
            .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT,
        };
        const VkPipelineColorBlendStateCreateInfo blend = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &colour };
        constexpr VkDynamicState Dynamic[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        const VkPipelineDynamicStateCreateInfo dynamic = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = Dynamic };
        const VkPipelineRenderingCreateInfo rendering = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1, .pColorAttachmentFormats = &pass.ColourFormat };
        const VkGraphicsPipelineCreateInfo info = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &rendering, .stageCount = 2, .pStages = shaders, .pVertexInputState = &vertex, .pInputAssemblyState = &assembly, .pViewportState = &viewport, .pRasterizationState = &raster, .pMultisampleState = &samples, .pColorBlendState = &blend, .pDynamicState = &dynamic, .layout = Layout };
        VkPipeline result = {};
        gpu::Check(vkCreateGraphicsPipelines(owner, VK_NULL_HANDLE, 1, &info, nullptr, &result), "vkCreateGraphicsPipelines");
        return result;
    }
}
