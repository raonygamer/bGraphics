#include <foundry/Logger.hpp>
#include <graphics/fsr/SkinMotion.hpp>

#include <algorithm>
#include <bit>
#include <cstring>

namespace graphics::fsr
{
    namespace
    {
        /// Corresponds to the vertex program's animation constants.
        struct Animation
        {
            scene::Pose Current;             ///< Projection and bones now.
            scene::Pose Previous;            ///< Projection and bones one frame ago.
            std::array<float, 2> Jitter;     ///< Current sample location.
            std::array<float, 2> Reciprocal; ///< Inverse input dimensions.
        };

        static_assert(sizeof(Animation) == 277 * 16);

        /// @param commands Active recording.
        /// @param image Motion texture.
        /// @param entering Transition to attachment writes or back to compute reads.
        void Transition(VkCommandBuffer commands, VkImage image, bool entering)
        {
            constexpr VkAccessFlags Compute = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
            constexpr VkAccessFlags Colour = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            const VkImageMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = entering ? Compute : Colour, .dstAccessMask = entering ? Colour : Compute, .oldLayout = VK_IMAGE_LAYOUT_GENERAL, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
            vkCmdPipelineBarrier(commands, entering ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, entering ? VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        }
    }

    /// One packed upload per distinct mesh.
    struct SkinMotion::Streams
    {
        std::shared_ptr<const scene::Skin> Source; ///< Identity and index count.
        gpu::Buffer Storage;                       ///< Vertex stream followed by the index strip.
        VkDeviceSize Offset;                       ///< First index in bytes.
    };

    /// Only the strip prefix shared by the two frames has history.
    struct SkinMotion::Strip
    {
        std::shared_ptr<SkinMotion::Streams> Geometry; ///< Immutable GPU upload.
        std::uint32_t Count;                           ///< Number of indices present in both poses.
    };

    /// Draw data retained until a submission has completed.
    struct SkinMotion::Slot
    {
        VkDescriptorPool Pool = {};             ///< One descriptor set.
        VkDescriptorSet Set = {};               ///< Palette buffer and visibility depth.
        std::unique_ptr<gpu::Buffer> Constants; ///< Aligned animation records.
        std::size_t Capacity = 0;               ///< Allocated bytes.
        std::vector<Strip> Draws;               ///< Retained streams in submission order.
    };

    SkinMotion::SkinMotion(const gpu::Device& owner, std::uint32_t slots, const runner::package::Path& directory, bool clampDepth) :
        device(owner),
        path(directory),
        depthClamp(clampDepth),
        frames(slots)
    {
    }

    SkinMotion::~SkinMotion()
    {
        for (auto& slot : frames)
            if (slot.Pool)
                vkDestroyDescriptorPool(device.Handle, slot.Pool, nullptr);
        for (auto pipeline : pipelines)
            if (pipeline)
                vkDestroyPipeline(device.Handle, pipeline, nullptr);
        if (layout)
            vkDestroyPipelineLayout(device.Handle, layout, nullptr);
        if (set)
            vkDestroyDescriptorSetLayout(device.Handle, set, nullptr);
    }

    void SkinMotion::Retire(std::uint64_t slot, bool idle)
    {
        frames[slot % frames.size()].Draws.clear();
        if (idle)
        {
            previous.clear();
            current.clear();
        }
    }

    std::shared_ptr<SkinMotion::Streams> SkinMotion::Upload(const std::shared_ptr<const scene::Skin>& mesh)
    {
        for (auto& weak : cache)
            if (auto streams = weak.lock(); streams && streams->Source == mesh)
                return streams;
        auto streams = std::make_shared<Streams>();
        streams->Source = mesh;
        const auto vertices = std::span(mesh->Vertices);
        const auto indices = std::as_bytes(std::span(mesh->Indices));
        streams->Offset = vertices.size();
        streams->Storage.Create(device, vertices.size() + indices.size(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT, true);
        auto* data = static_cast<std::byte*>(streams->Storage.Mapping);
        std::memcpy(data, vertices.data(), vertices.size());
        std::memcpy(data + vertices.size(), indices.data(), indices.size());
        std::erase_if(cache, [](const auto& ptr)
        {
            return ptr.expired();
        });
        cache.emplace_back(streams);
        return streams;
    }

    void SkinMotion::Record(const Reconstruction& frame, std::uint64_t scene, VkImageView depth, scene::Poses& poses, bool reset)
    {
        if (failed)
            return;
        previous.swap(current);
        poses.Take(scene, current);
        for (auto& actor : current)
            actor.Position = actor.Transform.Origin(frame.Camera);
        if (reset || previous.empty() || current.empty())
            return;
        const auto& pass = frame.Pass;
        auto& slot = frames[pass.Slot];
        const auto alignment = device.Properties.limits.minUniformBufferOffsetAlignment;
        const auto stride = (sizeof(Animation) + alignment - 1) & ~(alignment - 1);
        const auto extent = frame.Images.Input;
        try
        {
            if (!layout)
                Initialize(pass);
            if (!slot.Pool)
            {
                constexpr VkDescriptorPoolSize Counts[] = { { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1 }, { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1 } };
                const VkDescriptorPoolCreateInfo description = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = Counts };
                gpu::Check(vkCreateDescriptorPool(device.Handle, &description, nullptr, &slot.Pool), "skin pool");
                const VkDescriptorSetAllocateInfo allocate = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = slot.Pool, .descriptorSetCount = 1, .pSetLayouts = &set };
                gpu::Check(vkAllocateDescriptorSets(device.Handle, &allocate, &slot.Set), "skin set");
            }
            if (slot.Capacity < stride * current.size())
            {
                slot.Capacity = std::bit_ceil(std::size_t(stride * current.size()));
                slot.Constants = std::make_unique<gpu::Buffer>();
                slot.Constants->Create(device, slot.Capacity, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true);
            }
            for (const auto& actor : current)
            {
                const auto* prior = scene::Poses::Nearest(actor, previous);
                if (!prior || scene::Poses::Nearest(*prior, current) != &actor)
                    continue;
                const Animation animation = { actor.Transform, prior->Transform, frame.Jitter, { 1.f / extent.width, 1.f / extent.height } };
                std::memcpy(static_cast<std::byte*>(slot.Constants->Mapping) + stride * slot.Draws.size(), &animation, sizeof(animation));
                auto& pipeline = pipelines[static_cast<std::size_t>(actor.Geometry->Kind)];
                if (!pipeline)
                    pipeline = CreatePipeline(actor.Geometry->Kind);
                slot.Draws.push_back({ Upload(actor.Geometry), std::min(actor.Count, prior->Count) });
            }
            if (slot.Draws.empty())
                return;
        }
        catch (const std::exception& error)
        {
            failed = true;
            foundry::Logger::Warn("fsr: animated motion unavailable: {}", error.what());
            return;
        }
        const VkDescriptorBufferInfo buffer = { slot.Constants->Handle, 0, sizeof(Animation) };
        const VkDescriptorImageInfo visibility = { .imageView = depth, .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        const VkWriteDescriptorSet writes[] = {
            { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = slot.Set, .dstBinding = 8, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .pImageInfo = &visibility },
            { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = slot.Set, .dstBinding = 64, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, .pBufferInfo = &buffer }
        };
        vkUpdateDescriptorSets(device.Handle, 2, writes, 0, nullptr);
        const auto& motion = frame.Images.Velocity;
        const auto commands = pass.Commands;
        const VkViewport viewport = { 0, 0, float(extent.width), float(extent.height), 0, 1 };
        const VkRect2D bounds = { {}, extent };
        const VkRenderingAttachmentInfo target = { .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = motion.View, .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE };
        const VkRenderingInfo rendering = { .sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = bounds, .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &target };
        Transition(commands, motion.Handle, true);
        begin(commands, &rendering);
        vkCmdSetViewport(commands, 0, 1, &viewport);
        vkCmdSetScissor(commands, 0, 1, &bounds);
        VkPipeline bound = {};
        constexpr VkDeviceSize Zero = 0;
        std::uint32_t offset = 0;
        for (const auto& [draw, count] : slot.Draws)
        {
            const auto active = pipelines[static_cast<std::size_t>(draw->Source->Kind)];
            if (bound != active)
            {
                vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, active);
                bound = active;
            }
            vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &slot.Set, 1, &offset);
            vkCmdBindVertexBuffers(commands, 0, 1, &draw->Storage.Handle, &Zero);
            vkCmdBindIndexBuffer(commands, draw->Storage.Handle, draw->Offset, VK_INDEX_TYPE_UINT16);
            vkCmdDrawIndexed(commands, count, 1, 0, 0, 0);
            offset += static_cast<std::uint32_t>(stride);
        }
        end(commands);
        Transition(commands, motion.Handle, false);
    }
}
