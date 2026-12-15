#include <graphics/gpu/Dispatch.hpp>
#include <graphics/gpu/Programs.hpp>

#include <cstring>
#include <stdexcept>

namespace graphics::gpu
{
    void Synchronize(VkCommandBuffer commands)
    {
        constexpr auto stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        constexpr VkMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT };
        vkCmdPipelineBarrier(commands, stages, stages, 0, 1, &barrier, 0, nullptr, 0, nullptr);
    }

    Dispatch::Dispatch(const Device& device, std::filesystem::path folder, std::uint32_t slots, std::uint32_t linear) :
        owner(device.Handle),
        directory(std::move(folder)),
        frames(slots),
        alignment(device.Properties.limits.minUniformBufferOffsetAlignment),
        samplerIndex(linear)
    {
        for (auto& frame : frames)
            frame.Constants.Create(device, Capacity, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
        const VkSamplerCreateInfo info = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = VK_LOD_CLAMP_NONE };
        Check(vkCreateSampler(owner, &info, nullptr, &sampler), "vkCreateSampler");
    }

    Dispatch::~Dispatch()
    {
        for (auto& frame : frames)
            vkDestroyDescriptorPool(owner, frame.Pool, nullptr);
        for (auto& entry : programs)
        {
            const auto& program = entry.second;
            vkDestroyPipeline(owner, program.Pipeline, nullptr);
            vkDestroyPipelineLayout(owner, program.Layout, nullptr);
            vkDestroyDescriptorSetLayout(owner, program.Set, nullptr);
        }
        vkDestroySampler(owner, sampler, nullptr);
    }

    void Dispatch::Begin(const Pass& pass)
    {
        current = &frames.at(pass.Slot);
        current->Used = 0;
        if (current->Pool)
        {
            Check(vkResetDescriptorPool(owner, current->Pool, 0), "vkResetDescriptorPool");
            return;
        }
        constexpr VkDescriptorPoolSize Sizes[] = { { VK_DESCRIPTOR_TYPE_SAMPLER, 40 }, { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 48 }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 96 }, { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 160 }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 8 } };
        const VkDescriptorPoolCreateInfo info = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 40, .poolSizeCount = 5, .pPoolSizes = Sizes };
        Check(vkCreateDescriptorPool(owner, &info, nullptr, &current->Pool), "vkCreateDescriptorPool");
    }

    VkDescriptorBufferInfo Dispatch::Write(std::span<const std::byte> data)
    {
        const auto offset = (current->Used + alignment - 1) & ~(alignment - 1);
        if (offset + data.size() > Capacity)
            throw std::length_error("Uniform block overflow");
        std::memcpy(static_cast<std::byte*>(current->Constants.Mapping) + offset, data.data(), data.size());
        current->Used = offset + data.size();
        return { current->Constants.Handle, offset, data.size() };
    }

    Dispatch::Program& Dispatch::Compile(const Pass& pass, std::string_view name, Output output, std::span<const VkDescriptorSetLayoutBinding> bindings)
    {
        const bool pixel = output != Output::Compute;
        auto& program = programs[{ name, output, pixel ? pass.ColourFormat : VK_FORMAT_UNDEFINED, pixel ? pass.Samples : VK_SAMPLE_COUNT_1_BIT }];
        if (program.Pipeline)
            return program;
        const VkDescriptorSetLayoutCreateInfo description = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = static_cast<std::uint32_t>(bindings.size()), .pBindings = bindings.data() };
        Check(vkCreateDescriptorSetLayout(owner, &description, nullptr, &program.Set), "vkCreateDescriptorSetLayout");
        const VkPipelineLayoutCreateInfo layout = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &program.Set };
        Check(vkCreatePipelineLayout(owner, &layout, nullptr, &program.Layout), "vkCreatePipelineLayout");
        const auto module = LoadShader(owner, directory / (std::string(name) + ".spv"));
        if (!pixel)
        {
            const VkComputePipelineCreateInfo info = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module, .pName = "main" }, .layout = program.Layout };
            const auto status = vkCreateComputePipelines(owner, VK_NULL_HANDLE, 1, &info, nullptr, &program.Pipeline);
            vkDestroyShaderModule(owner, module, nullptr);
            Check(status, name);
            return program;
        }
        VkShaderModule triangle = {};
        try
        {
            triangle = LoadShader(owner, directory.parent_path() / "Fullscreen.spv");
            VkPipelineColorBlendAttachmentState blend = { .colorWriteMask = 15 };
            if (output == Output::Modulate)
                blend = { .blendEnable = VK_TRUE, .srcColorBlendFactor = VK_BLEND_FACTOR_ONE, .dstColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA, .colorWriteMask = 7 };
            program.Pipeline = Fullscreen(pass, program.Layout, triangle, module, blend);
        }
        catch (...)
        {
            vkDestroyShaderModule(owner, module, nullptr);
            vkDestroyShaderModule(owner, triangle, nullptr);
            throw;
        }
        vkDestroyShaderModule(owner, module, nullptr);
        vkDestroyShaderModule(owner, triangle, nullptr);
        return program;
    }

    std::pair<const Dispatch::Program&, VkDescriptorSet> Dispatch::Bind(const Pass& pass, std::string_view shader, std::initializer_list<Binding> images, std::span<const VkDescriptorBufferInfo> uniforms, Output output)
    {
        const bool pixel = output != Output::Compute;
        const VkShaderStageFlags stage = pixel ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_COMPUTE_BIT;
        std::array<VkDescriptorSetLayoutBinding, 24> bindings = {};
        std::array<VkWriteDescriptorSet, 24> writes = {};
        std::array<VkDescriptorImageInfo, 24> inputs = {};
        if (images.size() + uniforms.size() + 1 > bindings.size())
            throw std::length_error("Too many shader bindings");
        std::uint32_t count = 0;
        for (const auto& image : images)
        {
            if (image.Storage.buffer)
            {
                bindings[count] = { image.Index, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stage, nullptr };
                writes[count] = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = image.Index, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &image.Storage };
                ++count;
                continue;
            }
            const auto type = image.Index < 36 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            bindings[count] = { image.Index, type, 1, stage, nullptr };
            inputs[count] = { .imageView = image.View, .imageLayout = image.Layout };
            writes[count] = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = image.Index, .descriptorCount = 1, .descriptorType = type, .pImageInfo = &inputs[count] };
            ++count;
        }
        std::uint32_t binding = 64;
        for (const auto& uniform : uniforms)
        {
            if (!uniform.buffer)
                continue;
            bindings[count] = { binding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, stage, nullptr };
            writes[count] = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = binding, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &uniform };
            ++binding;
            ++count;
        }
        bindings[count] = { samplerIndex, VK_DESCRIPTOR_TYPE_SAMPLER, 1, stage, &sampler };
        const auto& program = Compile(pass, shader, output, std::span(bindings).first(count + 1));
        VkDescriptorSet set = {};
        const VkDescriptorSetAllocateInfo info = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = current->Pool, .descriptorSetCount = 1, .pSetLayouts = &program.Set };
        Check(vkAllocateDescriptorSets(owner, &info, &set), "vkAllocateDescriptorSets");
        for (std::uint32_t i = 0; i < count; ++i)
            writes[i].dstSet = set;
        vkUpdateDescriptorSets(owner, count, writes.data(), 0, nullptr);
        return { program, set };
    }

    void Dispatch::Run(const Pass& pass, std::string_view shader, VkExtent2D groups, std::initializer_list<Binding> images, VkDescriptorBufferInfo first, VkDescriptorBufferInfo second, std::uint32_t layers)
    {
        const VkDescriptorBufferInfo constants[] = { first, second };
        const auto [program, set] = Bind(pass, shader, images, std::span(constants, second.buffer ? 2 : 1), Output::Compute);
        vkCmdBindPipeline(pass.Commands, VK_PIPELINE_BIND_POINT_COMPUTE, program.Pipeline);
        vkCmdBindDescriptorSets(pass.Commands, VK_PIPELINE_BIND_POINT_COMPUTE, program.Layout, 0, 1, &set, 0, nullptr);
        vkCmdDispatch(pass.Commands, groups.width, groups.height, layers);
        Synchronize(pass.Commands);
    }

    void Dispatch::Present(const Pass& pass, std::string_view shader, VkImageView source)
    {
        Draw(pass, shader, { { 8, source } }, {}, Output::Replace);
    }

    void Dispatch::Draw(const Pass& pass, std::string_view shader, std::initializer_list<Binding> images, VkDescriptorBufferInfo constants, Output output)
    {
        const auto [program, set] = Bind(pass, shader, images, std::span(&constants, 1), output);
        pass.Draw(program.Pipeline, program.Layout, set);
    }
}
