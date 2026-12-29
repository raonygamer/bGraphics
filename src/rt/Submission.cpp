#include <graphics/rt/Submission.hpp>

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace graphics::rt
{
    Submission::Submission(const RayDevice& device, Programs& programs) :
        rayDevice(device),
        owner(device.Handle),
        stride(std::max<VkDeviceSize>(256, device.Properties.limits.minUniformBufferOffsetAlignment))
    {
        constants.Create(device, stride * LightingBlock + LightingBytes, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true);
        for (std::uint32_t index = 0; index < WaveletSteps; ++index)
        {
            const auto spacing = 1u << index;
            Write(std::as_bytes(std::span(&spacing, 1)), index + 2);
        }
        constexpr VkDescriptorPoolSize Sizes[] = { { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 3 * MaxSets }, { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, MaxSets }, { VK_DESCRIPTOR_TYPE_SAMPLER, MaxSets }, { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 11 * MaxSets }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 3 * MaxSets }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 10 * MaxSets } };
        const VkDescriptorPoolCreateInfo info = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = MaxSets, .poolSizeCount = std::size(Sizes), .pPoolSizes = Sizes };
        gpu::Check(vkCreateDescriptorPool(owner, &info, nullptr, &pool), "vkCreateDescriptorPool");
        std::array<VkDescriptorSetLayout, MaxSets> layouts;
        layouts.fill(programs.Bindings);
        const VkDescriptorSetAllocateInfo allocation = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool, .descriptorSetCount = MaxSets, .pSetLayouts = layouts.data() };
        if (const auto status = vkAllocateDescriptorSets(owner, &allocation, sets.data()); status != VK_SUCCESS)
        {
            vkDestroyDescriptorPool(owner, pool, nullptr);
            gpu::Check(status, "vkAllocateDescriptorSets");
        }
    }

    Submission::~Submission()
    {
        vkDestroyDescriptorPool(owner, pool, nullptr);
    }

    void Submission::Reset()
    {
        Combined = VK_NULL_HANDLE;
        Visibility.reset();
        Scratch.clear();
        Geometry.reset();
        Targets.reset();
        Joint.reset();
        Reflections.reset();
        Radiance.reset();
        Surface.reset();
        CellGuide = CellLight = Receivers = nullptr;
        Air.reset();
    }

    void Submission::Write(std::span<const std::byte> data, std::uint32_t index)
    {
        if (index > LightingBlock || data.size() > (index == LightingBlock ? LightingBytes : stride))
            throw std::out_of_range("Ray query constants exceed the reserved range");
        std::memcpy(static_cast<std::byte*>(constants.Mapping) + stride * index, data.data(), data.size());
    }

    VkDescriptorSet Submission::Bind(const gpu::Pass& pass, Stage stage, const Inputs& inputs, std::uint32_t step, bool replay)
    {
        // A quality change can remove a wavelet or refinement pass. Keep each layout of active bindings
        // in its own set so an earlier output does not remain bound when another stage takes its place.
        auto index = static_cast<std::uint32_t>(stage);
        if (stage > Stage::Wavelet)
            index += WaveletSteps - 1;
        if (stage > Stage::SunWavelet)
            index += SunSteps - 1;
        if (stage == Stage::Wavelet || stage == Stage::SunWavelet)
            index += step;
        const auto set = replay ? sets.back() : sets.at(index);
        std::array<VkWriteDescriptorSet, 24> updates = {};
        std::uint32_t count = 0;
        const auto bind = [&](std::uint32_t binding, VkDescriptorType type) -> VkWriteDescriptorSet&
        {
            auto& write = updates[count++];
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = set;
            write.dstBinding = binding;
            write.descriptorType = type;
            write.descriptorCount = 1;
            return write;
        };
        const bool lighting = stage >= Stage::Irradiance;
        const bool sun = (stage >= Stage::SunTemporal && stage <= Stage::SunWavelet) || (stage >= Stage::JointTemporal && stage <= Stage::JointWavelet);
        const VkDescriptorBufferInfo uniforms[] = { { constants.Handle, 0, 256 }, { constants.Handle, stride * (sun ? SunBlock : 1), 256 }, { constants.Handle, stride * (lighting ? LightingBlock : 2 + step), lighting ? LightingBytes : 4u } };
        for (std::uint32_t i = 0; i < 3; ++i)
            bind(i, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER).pBufferInfo = &uniforms[i];
        const VkWriteDescriptorSetAccelerationStructureKHR acceleration = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
            .accelerationStructureCount = 1,
            .pAccelerationStructures = Combined ? &Combined : &Geometry->Scene.Handle,
        };
        bind(3, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR).pNext = &acceleration;
        const auto samples = pass.DepthSamples.View;
        const VkDescriptorImageInfo depth = { .imageView = samples ? samples : pass.Depth.View, .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        const VkDescriptorImageInfo resolved = { .imageView = pass.Depth.View, .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        bind(4, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE).pImageInfo = &resolved;
        bind(5, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE).pImageInfo = &depth;
        // Both the scene and its diagnostic replay resolve the lattice
        // against the same per-pixel receivers. There are no moments here.
        const bool relight = stage == Stage::Relight || stage == Stage::RelightMasked;
        const std::array views = { inputs.Guides, inputs.Previous, inputs.Signal, inputs.History, relight ? Receivers : inputs.Moments, inputs.Output, inputs.Second };
        std::array<VkDescriptorImageInfo, 7> images = {};
        for (std::uint32_t i = 0; i < views.size(); ++i)
        {
            if (!views[i])
                continue;
            images[i] = { .imageView = views[i]->View, .imageLayout = VK_IMAGE_LAYOUT_GENERAL };
            bind(6 + i, i < 5 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE).pImageInfo = &images[i];
        }
        // Raw lighting has no previous frame. The shader skips reprojection
        // but its two declared sample bindings still need valid views.
        if ((stage == Stage::Irradiance || stage == Stage::Scattering) && !inputs.Previous)
        {
            bind(7, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE).pImageInfo = &resolved;
            bind(9, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE).pImageInfo = &resolved;
        }
        // Without a sun traced at every pixel the composite reads neither image.
        if (relight && !inputs.History)
            bind(9, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE).pImageInfo = &resolved;
        if (relight && !Receivers)
            bind(10, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE).pImageInfo = &resolved;
        // Without a lighting lattice the late foreground never reads its cells.
        if (stage == Stage::Foreground && !inputs.Guides)
        {
            bind(6, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE).pImageInfo = &resolved;
            bind(8, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE).pImageInfo = &resolved;
        }
        const bool occlusion = stage == Stage::Occlusion || stage == Stage::OcclusionMasked || stage == Stage::Cached || stage == Stage::JointOcclusion;
        if (occlusion && !inputs.Signal)
            bind(8, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE).pImageInfo = &resolved;
        if (occlusion && !inputs.Guides && stage != Stage::JointOcclusion)
        {
            // With filtering off the guide is now an output. Satisfy the
            // unused history bindings without aliasing the storage image.
            for (unsigned binding : { 6u, 9u, 10u })
                bind(binding, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE).pImageInfo = &resolved;
        }
        VkDescriptorImageInfo third = {};
        // The diagnostic and regular variants reuse a set. Replace the metric
        // view even when unused so the set cannot retain a retired image.
        if (inputs.Third || occlusion || stage == Stage::Temporal || stage == Stage::TemporalMasked)
        {
            const auto* output = inputs.Third ? inputs.Third : inputs.Output;
            third = { .imageView = output->View, .imageLayout = VK_IMAGE_LAYOUT_GENERAL };
            bind(16, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE).pImageInfo = &third;
        }
        const VkDescriptorImageInfo mask = { .imageView = inputs.Mask, .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        // Lighting reads its previous surface at 7 and the temporal filter its
        // previous guides. The filter takes the mask in the material's place.
        if (inputs.Mask)
            bind(stage >= Stage::Irradiance && stage < Stage::Scattering ? 6 : (stage == Stage::TemporalMasked || stage == Stage::SunTemporal || stage == Stage::JointTemporal ? 22 : 7), VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE).pImageInfo = &mask;
        const VkDescriptorImageInfo scene = { .imageView = pass.Colour.View, .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        const bool specular = stage == Stage::ForegroundSpecular || stage == Stage::ForegroundRays || stage == Stage::Specular || stage == Stage::ReflectionResolve || stage == Stage::ReflectionRays || stage == Stage::RoughRays || stage == Stage::RoughCached;
        if (specular)
            bind(8, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE).pImageInfo = &scene;
        // Reflection hits on visible surfaces read the lighting cells. Without
        // them the depth view keeps both bindings valid and the flag is clear.
        const VkDescriptorImageInfo cellGuide = { .imageView = CellGuide ? CellGuide->View : pass.Depth.View, .imageLayout = CellGuide ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        const VkDescriptorImageInfo cellLight = { .imageView = CellLight ? CellLight->View : pass.Depth.View, .imageLayout = CellLight ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        // Normals and roughness of unlit sets. Only pixels marked in the
        // stencil read them, so the depth view stands in when the pass has none.
        const VkDescriptorImageInfo material = { .imageView = pass.Material.View ? pass.Material.View : pass.Depth.View, .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        if (specular)
        {
            bind(6, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE).pImageInfo = &cellGuide;
            bind(10, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE).pImageInfo = &cellLight;
            bind(22, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE).pImageInfo = &material;
        }
        // Diagnostics display the integral alone and have no colour input.
        if (stage == Stage::Haze || stage == Stage::HazeMasked)
            bind(9, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE).pImageInfo = pass.Colour.View ? &scene : &resolved;
        const VkDescriptorBufferInfo probes = { inputs.Probes, 0, VK_WHOLE_SIZE };
        if (inputs.Probes)
            bind(20, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER).pBufferInfo = &probes;
        const VkDescriptorBufferInfo reservoirs = { inputs.Reservoirs, 0, VK_WHOLE_SIZE };
        if (inputs.Reservoirs)
            bind(21, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER).pBufferInfo = &reservoirs;
        const bool surface = inputs.Reservoirs || inputs.Probes || stage == Stage::Irradiance || stage == Stage::Mixed || stage == Stage::SunSamples || stage == Stage::ForegroundCells || specular;
        std::array<VkDescriptorBufferInfo, 4> streams = {};
        if (stage == Stage::Cached)
        {
            streams[0] = { Visibility->Handle, 0, VK_WHOLE_SIZE };
            streams[1] = { Nearby->Handle, 0, VK_WHOLE_SIZE };
            auto& entry = bind(13, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
            entry.descriptorCount = 2;
            entry.pBufferInfo = streams.data();
        }
        if (stage == Stage::DebugView || surface || occlusion || stage == Stage::Refine || stage == Stage::RefineMasked)
        {
            // The AO cache already uses binding 13. A single stream per unit
            // keeps the same geometry accessible to every tracing mode.
            for (unsigned i = 0; i < 2; ++i)
            {
                const auto& unit = Geometry->Units[i] ? Geometry->Units[i] : Geometry->Units[i ^ 1];
                streams[i + 2] = { unit->Data.Handle, 0, VK_WHOLE_SIZE };
            }
            if (surface && stage != Stage::Cached)
            {
                // The two streams are only read on a hit of the corresponding
                // instance. Keep unused descriptors valid for static scenes.
                const auto actors = Combined && Models ? Models->GetActors() : VK_NULL_HANDLE;
                const auto glass = Combined && Models ? Models->GetPanes() : VK_NULL_HANDLE;
                streams[0] = { glass ? glass : streams[2].buffer, 0, VK_WHOLE_SIZE };
                streams[1] = { actors ? actors : streams[2].buffer, 0, VK_WHOLE_SIZE };
                auto& live = bind(13, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
                live.descriptorCount = 2;
                live.pBufferInfo = streams.data();
            }
            auto& entry = bind(14, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
            entry.descriptorCount = 2;
            entry.pBufferInfo = streams.data() + 2;
        }
        std::array<VkDescriptorImageInfo, 3> masks = {};
        VkDescriptorImageInfo sampler = {};
        std::array<VkDescriptorBufferInfo, 3> coverage = {};
        if (occlusion || stage == Stage::Refine || stage == Stage::RefineMasked || stage == Stage::DebugView || surface || stage == Stage::Scattering)
        {
            const auto& units = Geometry->Units;
            const auto fallback = (units[0] ? units[0] : units[1])->Data.Handle;
            VkImageView atlas = VK_NULL_HANDLE;
            for (unsigned i = 0; i < coverage.size(); ++i)
            {
                const Foliage* leaves = nullptr;
                if (i < units.size() && units[i])
                    leaves = &units[i]->Leaves;
                else if (i == units.size() && Combined && Models)
                    leaves = &Models->GetCoverage();
                coverage[i] = { leaves && leaves->Data.Handle ? leaves->Data.Handle : fallback, 0, VK_WHOLE_SIZE };
                if (leaves && leaves->Atlas.GetView())
                    atlas = masks[i].imageView = leaves->Atlas.GetView();
            }
            // Empty slots must be valid even on devices without partially bound descriptors.
            for (auto& info : masks)
            {
                if (!info.imageView)
                    info.imageView = atlas ? atlas : resolved.imageView;
                info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            }
            auto& imagesEntry = bind(18, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
            imagesEntry.descriptorCount = masks.size();
            imagesEntry.pImageInfo = masks.data();
            sampler.sampler = atlas ? rayDevice.Linear : rayDevice.Nearest;
            bind(19, VK_DESCRIPTOR_TYPE_SAMPLER).pImageInfo = &sampler;
            auto& entry = bind(15, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
            entry.descriptorCount = coverage.size();
            entry.pBufferInfo = coverage.data();
        }
        VkDescriptorBufferInfo lights = {};
        if (surface || stage == Stage::Scattering)
        {
            lights = { Lights->Get() ? Lights->Get() : (Geometry->Units[0] ? Geometry->Units[0] : Geometry->Units[1])->Data.Handle, 0, VK_WHOLE_SIZE };
            bind(17, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER).pBufferInfo = &lights;
        }
        vkUpdateDescriptorSets(owner, count, updates.data(), 0, nullptr);
        return set;
    }
}
