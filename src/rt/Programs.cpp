#include <graphics/rt/Programs.hpp>

#include <graphics/gpu/Programs.hpp>

namespace graphics::rt
{
    std::string_view Name(Stage stage) noexcept
    {
        constexpr std::array<std::string_view, std::size_t(Stage::Fullscreen) + 1> Names = { "Occlusion", "OcclusionMasked", "Temporal", "TemporalMasked", "Variance", "Wavelet", "Refine", "RefineMasked", "Composite", "DebugView", "Cached", "Masked", "LocalWavelet", "Heatmap", "SunTemporal", "SunVariance", "SunWavelet", "JointOcclusion", "JointTemporal", "JointVariance", "JointWavelet", "Irradiance", "Mixed", "Probes", "MixedProbes", "Resampled", "ResampledProbes", "BounceIrradiance", "BounceMixed", "EmitterIrradiance", "EmitterMixed", "ReservoirIrradiance", "ReservoirMixed", "SunSamples", "Scattering", "FilterAir", "Denoise", "DenoiseWide", "Penumbra", "RoughRays", "RoughCached", "ReflectionRays", "ForegroundRays", "ForegroundCells", "Relight", "RelightMasked", "Haze", "HazeMasked", "Specular", "RoughResolve", "ReflectionResolve", "Foreground", "ForegroundSpecular", "ForegroundResolve", "Fullscreen" };
        return Names[static_cast<std::size_t>(stage)];
    }

    Programs::Programs(const gpu::Device& device, std::filesystem::path path) :
        owner(device.Handle),
        directory(std::move(path))
    {
        const auto& limits = device.Properties.limits;
        SupportsProbes = limits.maxPerStageDescriptorStorageBuffers >= 9 && limits.maxDescriptorSetStorageBuffers >= 9;
        SupportsReservoirs = limits.maxPerStageDescriptorStorageBuffers >= 10 && limits.maxDescriptorSetStorageBuffers >= 10;
        // Probes and reservoirs need more storage buffers than some devices
        // allow. Leave their bindings out there; the rest keep their numbers.
        std::array<VkDescriptorSetLayoutBinding, 23> entries = {};
        std::uint32_t active = 0;
        for (std::uint32_t i = 0; i < entries.size(); ++i)
        {
            if ((i == 20 && !SupportsProbes) || (i == 21 && !SupportsReservoirs))
                continue;
            auto& entry = entries[active++];
            entry.binding = i;
            entry.descriptorCount = (i == 15 || i == 18) ? 3 : (i == 13 || i == 14 ? 2 : 1);
            entry.stageFlags = i == 20 || i == 21 ? VK_SHADER_STAGE_COMPUTE_BIT : VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
            if (i < 3)
                entry.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            else if (i == 3)
                entry.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
            else if (i == 19)
                entry.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
            else if (i < 11 || i == 18 || i == 22)
                entry.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            else if (i < 13 || i == 16)
                entry.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            else
                entry.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        }
        const VkDescriptorSetLayoutCreateInfo bindings = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = active,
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

    VkShaderModule Programs::Load(Stage stage, bool multi, bool variant)
    {
        auto& handle = modules[{ stage, multi, variant }];
        if (handle)
            return handle;
        const auto suffix = stage >= Stage::Irradiance && stage < Stage::Scattering ? "Masked" : "Metrics";
        const auto name = std::string(Name(stage == Stage::ForegroundResolve ? Stage::RoughResolve : stage)) + (variant ? suffix : "") + (multi ? "MS.spv" : ".spv");
        handle = gpu::LoadShader(owner, (stage == Stage::Fullscreen ? directory.parent_path() : directory) / name);
        return handle;
    }

    Stage Programs::Surface(bool direct, bool probes, bool reservoirs, unsigned records) noexcept
    {
        if (!reservoirs)
        {
            if (probes)
                return direct ? Stage::MixedProbes : Stage::Probes;
            return direct ? Stage::Mixed : Stage::Irradiance;
        }
        if (records == 3)
            return direct ? Stage::ReservoirMixed : Stage::ReservoirIrradiance;
        if (records == 2)
            return direct ? Stage::BounceMixed : Stage::BounceIrradiance;
        if (records == 1)
            return direct ? Stage::EmitterMixed : Stage::EmitterIrradiance;
        return probes ? Stage::ResampledProbes : Stage::Resampled;
    }

    void Programs::Prepare(const Options& options, std::stop_token stop)
    {
        // No colour format or borrowed attachments are needed for compute. The actual
        // draw still selects the variant if stencil, MSAA or allocation results differ.
        const auto prepare = [&](Stage stage, bool masked = false, bool share = false)
        {
            if (!stop.stop_requested())
                Compute(stage, false, masked, share);
        };
        const bool cached = options.Tracing == Mode::Cached;
        const bool diffuse = options.DenoiseGI();
        if (options.Shadows || options.Indirect)
        {
            const auto records = SupportsReservoirs ? options.ReservoirRecords() : 0;
            const bool probes = SupportsProbes && diffuse && cached && !records;
            const bool sampled = cached && SupportsReservoirs && options.Resample && options.Shadows && (!options.Indirect || probes);
            prepare(Surface(options.Shadows && diffuse, probes, records || sampled, records), true, options.ShareRays);
        }
        if (options.Reflects() && options.ReflectionRoughness > 0)
            prepare(cached && options.ReflectionDistance <= 120.f ? Stage::RoughCached : Stage::RoughRays);
        // The weapon can enter its own pass several seconds into the mission.
        if (options.Shadows || options.Indirect)
            prepare(Stage::ForegroundCells);
        if (options.Reflects() && options.ReflectionRoughness > 0)
            prepare(Stage::ForegroundRays);
        if (options.Volume)
        {
            prepare(Stage::Scattering);
            prepare(Stage::FilterAir);
        }
        if (diffuse)
        {
            prepare(Stage::Denoise, false, options.ShareRays);
            prepare(Stage::DenoiseWide, false, options.ShareRays);
        }
        if (options.Shadows && options.Quality == 3 && !cached)
        {
            const bool joint = options.JointFilter();
            prepare(Stage::SunSamples, true, !joint && options.ShareRays);
            if (joint)
            {
                prepare(Stage::JointOcclusion);
                prepare(Stage::JointTemporal);
                prepare(Stage::JointVariance);
                prepare(Stage::JointWavelet);
                prepare(Stage::Wavelet, false, true);
                prepare(Stage::Wavelet);
            }
        }
    }

    VkPipeline Programs::Get(Stage stage, const gpu::Pass& pass, bool variant, bool share)
    {
        const bool graphics = stage == Stage::Heatmap || stage == Stage::Composite || stage == Stage::Masked || stage == Stage::DebugView || stage >= Stage::Relight;
        const bool multi = pass.DepthSamples.View != VK_NULL_HANDLE;
        if (!graphics)
            return Compute(stage, multi, variant, share);
        auto& pipeline = pipelines[{ stage, pass.ColourFormat, pass.Samples, variant, share }];
        if (!pipeline)
            pipeline = Composite(stage, pass, variant);
        return pipeline;
    }

    VkPipeline Programs::Compute(Stage stage, bool multi, bool variant, bool share)
    {
        const auto sampleType = multi ? VK_SAMPLE_COUNT_2_BIT : VK_SAMPLE_COUNT_1_BIT;
        auto& pipeline = pipelines[{ stage, VK_FORMAT_UNDEFINED, sampleType, variant, share }];
        if (!pipeline)
        {
            constexpr VkSpecializationMapEntry entry = { 0, 0, sizeof(VkBool32) };
            const VkBool32 shared = share;
            const VkSpecializationInfo specialization = { 1, &entry, sizeof(shared), &shared };
            const VkComputePipelineCreateInfo info = {
                .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = Load(stage, multi, variant), .pName = "main", .pSpecializationInfo = share ? &specialization : nullptr },
                .layout = Layout,
            };
            gpu::Check(vkCreateComputePipelines(owner, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline), "vkCreateComputePipelines");
        }
        return pipeline;
    }

    VkPipeline Programs::Composite(Stage stage, const gpu::Pass& pass, bool show)
    {
        const bool debug = stage == Stage::DebugView || stage == Stage::Specular || stage == Stage::ForegroundSpecular || stage == Stage::RoughResolve || stage == Stage::ReflectionResolve;
        const bool haze = stage == Stage::Haze || stage == Stage::HazeMasked;
        const bool diffuse = stage == Stage::Relight || stage == Stage::RelightMasked || stage == Stage::Foreground;
        // Both terms of the blend multiply the scene by half the diffuse gain.
        // This leaves headroom above unity on the title's UNORM colour target
        // without reading it back or copying the albedo into another image.
        const auto source = diffuse ? VK_BLEND_FACTOR_DST_COLOR : (haze ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ZERO);
        const VkPipelineColorBlendAttachmentState colour = {
            .blendEnable = show ? VK_FALSE : VK_TRUE,
            .srcColorBlendFactor = debug ? VK_BLEND_FACTOR_SRC_ALPHA : source,
            .dstColorBlendFactor = debug ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : (haze ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_SRC_COLOR),
            .colorBlendOp = VK_BLEND_OP_ADD,
            .srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO,
            .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
            .alphaBlendOp = VK_BLEND_OP_ADD,
            .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT,
        };
        return gpu::Fullscreen(pass, Layout, Load(Stage::Fullscreen, false), Load(stage, pass.DepthSamples.View != VK_NULL_HANDLE), colour);
    }
}
