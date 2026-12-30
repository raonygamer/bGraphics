#include <algorithm>
#include <cstring>
#include <graphics/raster/Shadows.hpp>

namespace graphics::raster
{
    /// One layered depth allocation sampled by both surface and fog.
    struct Shadows::Map
    {
        gpu::Image Image;                       ///< Both cascades.
        std::array<VkImageView, 2> Layers = {}; ///< Per-cascade rendering attachments.
        std::uint32_t Size;                     ///< Side length.
        Lighting::Rows Last = {};               ///< Last caster projection.
        float Coverage = 0;                     ///< Cutout threshold used for the current depth.
        bool Ready = false;                     ///< Has left undefined layout.

        /// @param device Renderer allocation domain.
        /// @param size Side length in texels.
        Map(const gpu::Device& device, std::uint32_t size) :
            Size(size)
        {
            Image.Create(device, { size, size }, VK_FORMAT_D32_SFLOAT, 1, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, 2, VK_IMAGE_ASPECT_DEPTH_BIT);
            for (std::uint32_t i = 0; i < 2; ++i)
            {
                const VkImageViewCreateInfo info = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = Image.Handle, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_D32_SFLOAT, .subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, i, 1 } };
                const auto result = vkCreateImageView(device.Handle, &info, nullptr, &Layers[i]);
                if (result != VK_SUCCESS)
                {
                    if (i)
                        vkDestroyImageView(device.Handle, Layers[0], nullptr);
                    gpu::Check(result, "shadow layer");
                }
            }
        }

        /// Releases the rendering views before the image.
        ~Map()
        {
            for (auto view : Layers)
                vkDestroyImageView(Image.Owner, view, nullptr);
        }
    };

    /// Combined position, coverage and index buffers for one streaming unit.
    struct Shadows::Casters
    {
        std::shared_ptr<const scene::Mesh> Source; ///< Stable identity until the unit is replaced.
        gpu::Buffer Positions;                     ///< Opaque stream.
        gpu::Buffer Indices;                       ///< Triangle lists.
        gpu::Buffer Leaves;                        ///< Coverage-tested vertices.
        gpu::Buffer Faces;                         ///< Coverage-tested triangles.
        gpu::Buffer Opacity;                       ///< Packed alpha masks.
        VkDescriptorPool Pool = {};                ///< Single immutable descriptor.
        VkDescriptorSet Set = {};                  ///< Coverage shader input.

        /// Releases all references to the opacity buffer.
        ~Casters()
        {
            if (Pool)
                vkDestroyDescriptorPool(Opacity.Owner, Pool, nullptr);
        }

        /// @param allocator Renderer allocation domain.
        /// @param materialLayout Material descriptor.
        /// @param mesh Snapshot from the title.
        void Upload(const gpu::Device& allocator, VkDescriptorSetLayout materialLayout, const std::shared_ptr<const scene::Mesh>& mesh)
        {
            Source = mesh;
            const auto upload = [&](gpu::Buffer& buffer, const auto& values, VkBufferUsageFlags usage)
            {
                const auto bytes = std::as_bytes(std::span(values));
                buffer.Create(allocator, bytes.size(), usage, true);
                std::memcpy(buffer.Mapping, bytes.data(), bytes.size());
            };
            upload(Positions, mesh->Positions, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
            upload(Indices, mesh->Indices, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
            const auto& canopy = mesh->Cutouts;
            if (canopy.WorldDraws().empty())
                return;
            upload(Leaves, canopy.Vertices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
            upload(Faces, canopy.Indices, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
            upload(Opacity, canopy.Alpha, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            constexpr VkDescriptorPoolSize Capacity = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 };
            const VkDescriptorPoolCreateInfo pool = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &Capacity };
            gpu::Check(vkCreateDescriptorPool(allocator.Handle, &pool, nullptr, &Pool), "coverage pool");
            const VkDescriptorSetAllocateInfo allocate = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = Pool, .descriptorSetCount = 1, .pSetLayouts = &materialLayout };
            gpu::Check(vkAllocateDescriptorSets(allocator.Handle, &allocate, &Set), "coverage set");
            const VkDescriptorBufferInfo info = { Opacity.Handle, 0, VK_WHOLE_SIZE };
            const VkWriteDescriptorSet write = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = Set, .dstBinding = 8, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &info };
            vkUpdateDescriptorSets(allocator.Handle, 1, &write, 0, nullptr);
        }
    };

    bool Shadows::Retire(std::uint64_t slot, bool idle)
    {
        auto& finished = pending.at(slot % pending.size());
        finished.Depth.reset();
        finished.Units.clear();
        if (idle)
            current = {};
        return !current.Depth && std::ranges::none_of(pending, [](const Frame& frame)
        {
            return frame.Depth != nullptr;
        });
    }

    VkImageView Shadows::Record(const gpu::Pass& pass, const scene::Geometry& geometry, const Lighting::Rows& rows, const Options& options)
    {
        const auto size = options.Resolution;
        if (!current.Depth || current.Depth->Size != size)
            current.Depth = std::make_shared<Map>(device, size);
        auto& map = *current.Depth;
        bool changed = !map.Ready || rows != map.Last || options.Coverage != map.Coverage || current.Units.size() != geometry.Units.size();
        current.Units.resize(geometry.Units.size());
        for (std::size_t i = 0; i < current.Units.size(); ++i)
        {
            const auto& mesh = geometry.Units[i];
            auto& unit = current.Units[i];
            if ((unit && unit->Source == mesh) || (!unit && !mesh))
                continue;
            changed = true;
            unit.reset();
            if (mesh && !mesh->Indices.empty())
            {
                auto uploaded = std::make_shared<Casters>();
                uploaded->Upload(device, set, mesh);
                unit = std::move(uploaded);
            }
        }
        pending.at(pass.Slot) = current;
        if (!changed)
            return map.Image.View;
        const auto commands = pass.Commands;
        constexpr auto Tests = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        constexpr auto Read = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        VkImageMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = map.Ready ? VkAccessFlags(VK_ACCESS_SHADER_READ_BIT) : 0u, .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, .oldLayout = map.Ready ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = map.Image.Handle, .subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 2 } };
        vkCmdPipelineBarrier(commands, Read, Tests, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        constexpr VkDeviceSize Offset = 0;
        constexpr auto Stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        const VkRect2D rect = { {}, { size, size } };
        const VkViewport viewport = { 0, 0, float(size), float(size), 0, 1 };
        for (int i = 0; i < 2; ++i)
        {
            const VkRenderingAttachmentInfo attachment = { .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = map.Layers[i], .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue = { .depthStencil = { 1, 0 } } };
            const VkRenderingInfo info = { .sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = rect, .layerCount = 1, .pDepthAttachment = &attachment };
            begin(commands, &info);
            vkCmdSetViewport(commands, 0, 1, &viewport);
            vkCmdSetScissor(commands, 0, 1, &rect);
            vkCmdPushConstants(commands, layout, Stages, 0, 48, &rows[i * 3]);
            vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, opaque);
            for (const auto& unit : current.Units)
                if (unit)
                {
                    vkCmdBindVertexBuffers(commands, 0, 1, &unit->Positions.Handle, &Offset);
                    vkCmdBindIndexBuffer(commands, unit->Indices.Handle, 0, VK_INDEX_TYPE_UINT32);
                    vkCmdDrawIndexed(commands, std::uint32_t(unit->Source->Indices.size()), 1, 0, 0, 0);
                }
            vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, foliage);
            for (const auto& unit : current.Units)
                if (unit && unit->Set)
                {
                    vkCmdBindVertexBuffers(commands, 0, 1, &unit->Leaves.Handle, &Offset);
                    vkCmdBindIndexBuffer(commands, unit->Faces.Handle, 0, VK_INDEX_TYPE_UINT32);
                    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &unit->Set, 0, nullptr);
                    for (const auto& patch : unit->Source->Cutouts.WorldDraws())
                    {
                        const struct
                        {
                            std::uint32_t Offset, Width, Height;
                            float Cutoff;
                        } material = { patch.Offset, patch.Width, patch.Height, options.Coverage };

                        vkCmdPushConstants(commands, layout, Stages, 48, sizeof(material), &material);
                        vkCmdDrawIndexed(commands, patch.Count, 1, patch.First, 0, 0);
                    }
                }
            end(commands);
        }
        barrier.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(commands, Tests, Read, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        map.Ready = true;
        map.Last = rows;
        map.Coverage = options.Coverage;
        return map.Image.View;
    }
}
