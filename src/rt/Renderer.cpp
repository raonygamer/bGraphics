#include <bit>
#include <cmath>
#include <cstring>
#include <foundry/Logger.hpp>
#include <graphics/rt/Renderer.hpp>
#include <graphics/rt/Signals.hpp>
#include <utility>

namespace graphics::rt
{
    namespace
    {
        /// Work distribution and denoising footprint of each quality setting.
        struct Preset
        {
            std::uint32_t Divisor; ///< Pixel spacing of the guide grid.
            std::uint32_t Rays;    ///< Hemisphere samples per texel.
            std::uint32_t Steps;   ///< Wavelet iterations.
            std::uint32_t Reach;   ///< Kernel radius in taps.
        };

        constexpr Preset Presets[] = { { 2, 1, 3, 1 }, { 2, 2, 4, 1 }, { 1, 1, 4, 2 }, { 1, 1, 5, 2 } }; ///< Low to ultra.
        using UInt4 = std::array<std::uint32_t, 4>;                                                      ///< Four HLSL unsigned integers.

        /// Register b0 of the full-screen and compute shaders.
        struct View
        {
            scene::Camera::Matrix ViewToWorld;         ///< Inverse camera transform.
            scene::Camera::Vector ProjectionXY;        ///< Projection scale and shift.
            scene::Camera::Vector DepthTerms;          ///< Perspective depth conversion.
            scene::Camera::Vector Viewport;            ///< Pixel origin and extent.
            UInt4 Options;                             ///< Diagnostic view.
            scene::Camera::Vector SampleShift;         ///< Change from this ray to the previous one per metre of view depth, w for a fixed camera.
            std::array<std::uint32_t, 2> IndexOffsets; ///< Triangle list byte offset per descriptor bank.
            std::array<float, 2> Jitter;               ///< Projection shift in render pixels for cached surface lighting.
            scene::Camera::Vector VolumeProjection;    ///< Sample offset in pixels and previous lens centre before jitter.
        };

        static_assert(sizeof(View) == 176);
        constexpr VkPipelineStageFlags Readers = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT; ///< Signal consumers.
        constexpr VkAccessFlags Access = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;                               ///< Signal access in general layout.

        /// @param commands Orders earlier shader accesses before the following pass reuses its inputs or outputs.
        /// @param source Earlier shader stages accessing the shared targets.
        /// @param destination Next stages consuming the writes.
        void Synchronize(VkCommandBuffer commands, VkPipelineStageFlags source, VkPipelineStageFlags destination)
        {
            const VkMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = Access };
            vkCmdPipelineBarrier(commands, source, destination, 0, 1, &barrier, 0, nullptr, 0, nullptr);
        }
    }

    Renderer::Renderer(const gpu::Pass& pass, const runner::package::Path& path) :
        device(pass),
        programs(device, path)
    {
        for (std::uint32_t i = 0; i < pass.SlotCount; ++i)
            frames.emplace_back(device, programs);
    }

    void Renderer::Prepare(Options options)
    {
        compiler = std::jthread([this, options](std::stop_token stop)
        {
            try
            {
                programs.Prepare(options, stop);
            }
            catch (const std::exception& error)
            {
                foundry::Logger::Warn("rt: preparing pipelines, retrying on demand, {}", error.what());
            }
        });
    }

    Renderer::~Renderer()
    {
        if (lastSlot != UINT32_MAX)
            vkDeviceWaitIdle(device.Handle);
    }

    bool Renderer::Retire(std::uint64_t slot, bool idle)
    {
        frames[slot % frames.size()].Reset();
        if (idle)
        {
            frames[slot % frames.size()].Models.reset();
            frames[slot % frames.size()].Nearby.reset();
            visibility.reset();
            world.reset();
            reflections.reset();
            radiance.reset();
            surface.reset();
            air.reset();
            targets.reset();
            joint.reset();
        }
        if (lastSlot == slot % frames.size())
            lastSlot = UINT32_MAX;
        return idle && lastSlot == UINT32_MAX;
    }

    void Renderer::PrepareVisibility(const gpu::Pass& pass, Submission& frame, const Options& options)
    {
        constexpr VkDeviceSize Bytes = (1u << 22) * sizeof(std::uint32_t);
        if (!frame.Nearby)
        {
            frame.Nearby = std::make_unique<gpu::Buffer>();
            frame.Nearby->Create(device, 3 * sizeof(scene::Actors::Grid), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
        }
        if (!visibility || reach != options.Radius || revision != world->Revision)
        {
            visibility = std::make_shared<gpu::Buffer>();
            visibility->Create(device, Bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
            vkCmdFillBuffer(pass.Commands, visibility->Handle, 0, Bytes, 0);
            const VkMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = Access };
            vkCmdPipelineBarrier(pass.Commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
            reach = options.Radius;
            revision = world->Revision;
        }
        frame.Visibility = visibility;
        auto* target = static_cast<std::byte*>(frame.Nearby->Mapping);
        // The three visibility grids are contiguous in the shader storage buffer.
        for (const auto* grid : { &actors.Nearby, &actors.Moving, &actors.Sway })
        {
            std::memcpy(target, grid->data(), sizeof(*grid));
            target += sizeof(*grid);
        }
    }

    void Renderer::Mark(VkCommandBuffer commands, std::string_view label)
    {
        if (timing)
            timer->Mark(commands, label);
    }

    void Renderer::Keep(const gpu::Pass& pass, std::string_view name, const gpu::Image& image)
    {
        if (capture && image.Handle)
            capture->Add(pass, name, image);
    }

    void Renderer::BeforeInterface(foundry::host::render::Backend& backend, const foundry::host::render::SceneInfo& scene)
    {
        const auto& info = diagnostic.Source;
        if (!diagnostic.Signal || info.Frame != scene.Frame || info.Color != scene.Source || info.Size != scene.Size)
            return;
        const auto active = std::exchange(diagnostic, {});
        const auto pass = gpu::Pass::Open(backend, active.Source);
        if (!pass || pass->Slot != lastSlot)
            return;
        auto& frame = frames.at(pass->Slot);
        const auto mask = pass->ReadStencil(active.Source.Depth);
        const auto stage = active.Air ? (mask ? Stage::HazeMasked : Stage::Haze) : (mask ? Stage::RelightMasked : Stage::Relight);
        // The first resolve also covers frames without an interface. Borrow fresh
        // attachments here and reuse the lighting field without tracing again.
        const auto set = frame.Bind(*pass, stage, { .Guides = active.Guides, .Signal = active.Signal, .History = active.Air ? nullptr : active.Sun, .Moments = active.BeamSpan, .Mask = mask }, 0, true);
        pass->Draw(programs.Get(stage, *pass, true), programs.Layout, set);
    }

    void Renderer::Record(foundry::host::render::Backend& backend, gpu::Pass& pass, const foundry::host::render::PassInfo& info, const scene::Camera& camera, const Options& options, const scene::Geometry& data, scene::Poses& poses, const scene::Camera::Vector& lens, const raster::LightSet& lights)
    {
        diagnostic = {};
        if (options.View >= Debug::RawShadows)
            diagnostic.Source = info;
        lastSlot = pass.Slot;
        auto& frame = frames.at(pass.Slot);
        frame.Reset();
        if (options.Timing && !timer)
            timer = std::make_unique<gpu::Timer>(device, pass);
        timing = options.Timing && timer->IsAvailable();
        if (timing)
            timer->Begin(pass);
        // On a quick load, finish only the pipeline in progress. No other thread
        // accesses the cache once the first live pass begins.
        if (compiler.joinable())
        {
            compiler.request_stop();
            compiler.join();
            if (timing)
                timer->MarkCPU("Compiler");
        }
        if (!world || world->Revision != data.Revision)
        {
            frame.Geometry = std::make_shared<World>(device);
            frame.Geometry->Build(device, pass.Commands, data, world.get(), frame.Scratch);
            world = frame.Geometry;
        }
        else
            frame.Geometry = world;
        Mark(pass.Commands, "World");
        if (timing)
            timer->MarkCPU("World");
        if (!world->Scene.Handle)
            return;
        const auto mask = options.NeedsActors() ? pass.ReadStencil(info.Depth) : VK_NULL_HANDLE;
        if (options.Tracing != Mode::Cached)
            cacheFailed = false;
        const bool inspect = options.View >= Debug::RawShadows;
        bool cached = mask && options.DenoiseAO() && options.Tracing == Mode::Cached && !cacheFailed;
        if (options.NeedsActors())
        {
            auto original = camera;
            original.Projection = lens;
            Mark(pass.Commands, "Stencil");
            poses.CopyActors(info.Frame, instances, panes);
            if (timing)
                timer->MarkCPU("Collect");
            if (!mask || !options.Reflects())
                panes.clear();
            actors.Assemble(instances, original, cached ? options.Radius : 0, data.Casters);
            instances.clear();
            if (timing)
                timer->MarkCPU("Assemble");
            world->Place(pass.Commands, data.Casters, frame.Scratch);
            Mark(pass.Commands, "Props");
            if (!actors.Indices.empty() || !actors.Plants.Indices.empty() || !panes.empty() || !world->Placements.empty())
            {
                if (!frame.Models)
                    frame.Models = std::make_unique<LiveScene>(device);
                frame.Models->Build(pass, world, actors, panes, timing ? timer.get() : nullptr);
                frame.Combined = frame.Models->GetScene();
            }
            if (timing)
                timer->MarkCPU("RecordBVH");
        }
        else
        {
            frame.Models.reset();
            scene::PaneVertices().swap(panes);
            if (actors.Positions.capacity() || instances.capacity())
            {
                const auto modelRevision = actors.Revision;
                const auto layout = actors.Layout;
                const auto plantRevision = actors.PlantRevision;
                actors = {};
                actors.Revision = modelRevision;
                actors.Layout = layout;
                actors.PlantRevision = plantRevision;
                std::vector<scene::Instance>().swap(instances);
            }
        }
        if (cached)
        {
            try
            {
                PrepareVisibility(pass, frame, options);
                Mark(pass.Commands, "Visibility");
            }
            catch (const std::exception& error)
            {
                cacheFailed = true;
                cached = false;
                foundry::Logger::Warn("rt: visibility cache unavailable, using full tracing, {}", error.what());
            }
        }
        if (!cached)
        {
            frame.Nearby.reset();
            visibility.reset();
        }
        const VkExtent2D full = { info.Size.Width, info.Size.Height };
        const bool share = options.ShareRays && cached && options.DenoiseGI() && options.Reach >= options.Radius && Presets[options.Quality].Divisor == 1;
        const gpu::Image* bounce = nullptr;
        // Each signal checks its own last submission, extent and scene
        // revision before it can use the preceding frame's camera.
        const auto prior = std::exchange(lastCamera, camera);
        const bool jitter = options.JitterCache && info.Sample.Resolve && options.Tracing != Mode::Full;
        const auto shift = jitter ? camera.SampleShift(prior, lens, lastLens) : scene::Camera::Vector{};
        const auto previousLens = std::exchange(lastLens, lens);
        const auto& units = frame.Geometry->Units;
        const View view = { camera.ViewToWorld, camera.Projection, camera.Depth, { 0, 0, float(full.width), float(full.height) }, { static_cast<uint32_t>(options.View), unsigned(cached && !options.Rays), std::bit_cast<unsigned>(options.Radius), static_cast<unsigned>(data.Lights.size()) }, shift, { units[0] ? units[0]->IndexOffset : 0, units[1] ? units[1]->IndexOffset : 0 }, { jitter ? info.Sample.X : 0.f, jitter ? info.Sample.Y : 0.f }, { info.Sample.X, info.Sample.Y, previousLens[2], previousLens[3] } };
        frame.Write(std::as_bytes(std::span(&view, 1)), 0);
        // Ultra traces both at every pixel outside Cached. One filter then
        // serves the two. The diagnostic views and a multisampled depth keep
        // the separate ones.
        const bool shareFilter = options.JointFilter() && mask && !pass.DepthSamples.View;
        if (!shareFilter)
            joint.reset();
        else if (!joint || joint->Size.width != full.width || joint->Size.height != full.height)
            joint = std::make_shared<JointSignals>(device, pass.Commands, full);
        frame.Joint = joint;
        if (!options.Lighting())
        {
            frame.Lights.reset();
            lightFollower.Reset();
            reflections.reset();
            radiance.reset();
            surface.reset();
            air.reset();
        }
        if (options.View == Debug::Geometry || options.View == Debug::Alignment)
        {
            targets.reset();
            pass.Draw(programs.Get(Stage::DebugView, pass), programs.Layout, frame.Bind(pass, Stage::DebugView, {}));
            return;
        }
        if (options.Lighting())
        {
            auto lighting = options;
            lighting.ShareRays = share;
            // Reflections read the lighting cells of the visible surfaces.
            if (options.View == Debug::Reflections)
                lighting.Volume = false;
            if (inspect)
            {
                lighting.Shadows = DirectView(options.View);
                lighting.Indirect = options.View == Debug::Indirect;
            }
            const bool fixedView = info.Sample.Resolve && lens == previousLens && camera.WorldToView == prior.WorldToView;
            bounce = Illuminate(pass, info, frame, camera, prior, fixedView, lighting, data, lights, mask);
            if (options.View == Debug::Reflections || inspect)
            {
                if (options.View == Debug::Scattering)
                    DrawAir(backend, info, frame, mask);
                targets.reset();
                return;
            }
        }
        if (!options.Occlusion)
        {
            targets.reset();
            DrawAir(backend, info, frame, mask);
            return;
        }
        if (joint)
        {
            targets.reset();
            const auto& t = *joint;
            const auto* guides = &t.Guides[t.Index ^ 1];
            pass.Draw(programs.Get(Stage::Masked, pass), programs.Layout, frame.Bind(pass, Stage::Masked, { .Guides = guides, .Signal = t.Occlusion, .History = guides, .Mask = mask }));
            Mark(pass.Commands, Name(Stage::Masked));
            DrawAir(backend, info, frame, mask);
            return;
        }
        const auto illuminatedScene = frame.Combined;
        if (options.Tracing == Mode::Static)
            frame.Combined = VK_NULL_HANDLE;
        const bool filter = options.DenoiseAO();
        auto preset = Presets[options.Quality];
        if (options.Passes)
            preset.Steps = options.Passes;
        if (options.Rays)
            preset.Rays = options.Rays;
        const bool half = preset.Divisor > 1;
        if (!targets || targets->Full.width != full.width || targets->Full.height != full.height || targets->Divisor != preset.Divisor || bool(targets->History.Handle) != filter || bool(targets->Metrics.Handle) != options.Heatmap())
            targets = std::make_shared<Signals>(device, pass.Commands, full, preset.Divisor, filter, options.Heatmap());
        else if (!options.Lighting())
            // Illuminate already ordered the preceding frame's reads before compute.
            Synchronize(pass.Commands, Readers, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        frame.Targets = targets;
        auto& t = *targets;
        const bool valid = filter && t.Parameters.JitterCache == options.JitterCache && t.Parameters.ShareRays == options.ShareRays && t.Parameters.Rays == options.Rays && t.Parameters.Passes == options.Passes && t.Parameters.AOHistory == options.AOHistory &&
                           t.Last != UINT64_MAX && t.Last + 1 == info.Frame && t.Revision == data.Revision &&
                           t.Samples == pass.Samples && t.Parameters.NeedsActors() == options.NeedsActors() && t.Parameters.Tracing == options.Tracing && t.Parameters.Radius == options.Radius && t.Parameters.Quality == options.Quality && prior.Depth == camera.Depth;
        const auto& previous = valid ? prior : camera;
        const Effect constants = { previous.WorldToView, previous.Projection, { t.Size.width, t.Size.height, preset.Divisor, pass.DepthSamples.View ? static_cast<std::uint32_t>(pass.Samples) : 1u }, { options.Radius, options.Strength, float(preset.Rays), valid ? 1.f : 0.f }, { static_cast<std::uint32_t>(info.Frame), preset.Reach | (options.SparseAO ? SparseKernel : 0u), options.Tracing == Mode::Static || cached, options.AOHistory } };
        frame.Write(std::as_bytes(std::span(&constants, 1)), 1);
        const auto trace = cached ? Stage::Cached : (mask ? Stage::OcclusionMasked : Stage::Occlusion);
        // The cache takes over hemisphere rays of the bounce. Tracing at every
        // pixel takes over the receivers of the sun's own trace.
        const auto* shared = cached ? (share ? bounce : nullptr) : (half ? nullptr : frame.Receivers);
        const auto dispatch = [&](Stage stage, Inputs inputs, std::uint32_t step = 0)
        {
            const auto size = (stage == Stage::Refine || stage == Stage::RefineMasked) ? full : t.Size;
            const auto set = frame.Bind(pass, stage, inputs, step);
            const auto program = stage == Stage::Wavelet && !step ? Stage::LocalWavelet : stage;
            vkCmdBindPipeline(pass.Commands, VK_PIPELINE_BIND_POINT_COMPUTE, programs.Get(program, pass, inputs.Third != nullptr, stage == trace && shared));
            vkCmdBindDescriptorSets(pass.Commands, VK_PIPELINE_BIND_POINT_COMPUTE, programs.Layout, 0, 1, &set, 0, nullptr);
            vkCmdDispatch(pass.Commands, (size.width + 7) / 8, (size.height + 7) / 8, 1);
            const bool refined = stage == Stage::Refine || stage == Stage::RefineMasked;
            const bool last = refined || (!half && (!filter || (stage == Stage::Wavelet && step + 1 == preset.Steps)));
            Synchronize(pass.Commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, last ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
            Mark(pass.Commands, Name(program));
        };
        const auto index = t.Index;
        auto* guides = &t.Guides[index];
        auto* moments = &t.Moments[index];
        const auto* priorGuides = filter ? &t.Guides[index ^ 1] : nullptr;
        const auto* statistics = filter ? &t.Moments[index ^ 1] : nullptr;
        const auto* last = preset.Steps == 1 ? &t.History : &t.Work[preset.Steps % 2];
        const auto* metrics = options.Heatmap() ? &t.Metrics : nullptr;
        const bool temporal = options.View == Debug::Rejection;
        dispatch(trace, { .Guides = priorGuides, .Signal = shared, .History = filter ? last : nullptr, .Moments = statistics, .Output = &t.Noisy, .Mask = mask, .Second = guides, .Third = temporal ? nullptr : metrics });
        Keep(pass, "occlusion-guide", *guides);
        Keep(pass, "occlusion-raw", t.Noisy);
        auto* input = &t.Noisy;
        if (filter)
        {
            dispatch(mask ? Stage::TemporalMasked : Stage::Temporal, { .Guides = guides, .Previous = &t.Guides[index ^ 1], .Signal = &t.Noisy, .History = &t.History, .Moments = &t.Moments[index ^ 1], .Output = &t.Work[0], .Mask = mask, .Second = moments, .Third = temporal ? metrics : nullptr });
            dispatch(Stage::Variance, { .Guides = guides, .Signal = &t.Work[0], .Moments = moments, .Output = &t.Work[1] });
            input = &t.Work[1];
            Keep(pass, "occlusion-moments", *moments);
            Keep(pass, "occlusion-accumulated", *input);
            for (std::uint32_t step = 0; step < preset.Steps; ++step)
            {
                auto* output = &t.History;
                if (step)
                    output = input == &t.Work[0] ? &t.Work[1] : &t.Work[0];
                dispatch(Stage::Wavelet, { .Guides = guides, .Signal = input, .Moments = moments, .Output = output }, step);
                input = output;
            }
        }
        if (filter)
            Keep(pass, "occlusion-filtered", *input);
        if (half)
            dispatch(mask ? Stage::RefineMasked : Stage::Refine, { .Guides = guides, .Signal = input, .History = filter ? &t.Refined[index ^ 1] : guides, .Output = &t.Refined[index], .Mask = mask });
        Keep(pass, "occlusion-refined", t.Refined[index]);
        if (metrics)
            pass.Draw(programs.Get(Stage::Heatmap, pass, true), programs.Layout, frame.Bind(pass, Stage::Heatmap, { .Signal = metrics }));
        else
        {
            const auto composite = mask ? Stage::Masked : Stage::Composite;
            pass.Draw(programs.Get(composite, pass, options.View == Debug::Occlusion), programs.Layout, frame.Bind(pass, composite, { .Guides = guides, .Signal = input, .History = half ? &t.Refined[index] : guides, .Mask = mask }));
        }
        Mark(pass.Commands, metrics ? Name(Stage::Heatmap) : Name(mask ? Stage::Masked : Stage::Composite));
        DrawAir(backend, info, frame, mask);
        if (filter)
            t.Index ^= 1;
        t.Last = info.Frame;
        t.Revision = data.Revision;
        frame.Combined = illuminatedScene;
        t.Parameters = options;
        t.Samples = pass.Samples;
    }

    const gpu::Image* Renderer::FilterJointly(const gpu::Pass& pass, const foundry::host::render::PassInfo& info, Submission& frame, const scene::Camera& camera, const scene::Camera& prior, const Options& options, const scene::Geometry& data, bool steady, VkImageView mask)
    {
        auto& t = *joint;
        const auto& preset = Presets[options.Quality];
        const bool follows = t.Last != UINT64_MAX && t.Last + 1 == info.Frame && prior.Depth == camera.Depth;
        const bool open = follows && t.Revision == data.Revision && t.Parameters.Rays == options.Rays && t.Parameters.AOHistory == options.AOHistory && t.Parameters.Radius == options.Radius && t.Parameters.NeedsActors() == options.NeedsActors();
        const bool lit = follows && t.LightRevision == data.LightRevision && steady;
        const auto& previous = follows ? prior : camera;
        const UInt4 size = { t.Size.width, t.Size.height, 1, 1 };
        const auto number = static_cast<std::uint32_t>(info.Frame);
        const float rays = float(options.Rays ? options.Rays : preset.Rays);
        // The shared passes and the sun's steps read one block, where the
        // occlusion's radius gives way to the validity of its history.
        const Effect occlusion = { previous.WorldToView, previous.Projection, size, { options.Radius, options.Strength, rays, open ? 1.f : 0.f }, { number, preset.Reach | SparseKernel, 0, options.AOHistory } };
        const Effect both = { previous.WorldToView, previous.Projection, size, { open ? 1.f : 0.f, 0, 0, lit ? 1.f : 0.f }, { number, preset.Reach | SparseKernel, 1, options.AOHistory } };
        frame.Write(std::as_bytes(std::span(&occlusion, 1)), 1);
        frame.Write(std::as_bytes(std::span(&both, 1)), Submission::SunBlock);
        const auto dispatch = [&](Stage stage, const Inputs& inputs, std::uint32_t step = 0)
        {
            const bool sun = stage == Stage::SunWavelet;
            const auto set = frame.Bind(pass, stage, inputs, step);
            vkCmdBindPipeline(pass.Commands, VK_PIPELINE_BIND_POINT_COMPUTE, programs.Get(sun ? Stage::Wavelet : stage, pass, stage == Stage::SunSamples, sun));
            vkCmdBindDescriptorSets(pass.Commands, VK_PIPELINE_BIND_POINT_COMPUTE, programs.Layout, 0, 1, &set, 0, nullptr);
            vkCmdDispatch(pass.Commands, (t.Size.width + 7) / 8, (t.Size.height + 7) / 8, 1);
        };
        const auto finish = [&](Stage stage, VkPipelineStageFlags readers = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT)
        {
            Synchronize(pass.Commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, readers);
            Mark(pass.Commands, Name(stage));
        };
        const auto index = t.Index;
        const auto* guides = &t.Guides[index];
        const auto* moments = &t.Moments[index];
        dispatch(Stage::SunSamples, { .Output = &t.Lit[0], .Mask = mask, .Second = guides });
        finish(Stage::SunSamples);
        Keep(pass, "sun-samples", t.Lit[0]);
        dispatch(Stage::JointOcclusion, { .Guides = &t.Guides[index ^ 1], .History = &t.Lit[0], .Moments = &t.History, .Output = &t.Samples, .Mask = mask, .Second = guides });
        finish(Stage::JointOcclusion);
        frame.Receivers = guides;
        Keep(pass, "occlusion-guide", *guides);
        Keep(pass, "joint-samples", t.Samples);
        dispatch(Stage::JointTemporal, { .Guides = guides, .Previous = &t.Guides[index ^ 1], .Signal = &t.Samples, .History = &t.History, .Moments = &t.Moments[index ^ 1], .Output = &t.Work[0], .Mask = mask, .Second = moments, .Third = &t.Ages });
        finish(Stage::JointTemporal);
        Keep(pass, "joint-accumulated", t.Work[0]);
        Keep(pass, "joint-ages", t.Ages);
        dispatch(Stage::JointVariance, { .Guides = guides, .Signal = &t.Work[0], .History = &t.Ages, .Moments = moments, .Output = &t.Work[1] });
        finish(Stage::JointVariance);
        dispatch(Stage::JointWavelet, { .Guides = guides, .Signal = &t.Work[1], .Moments = &t.Ages, .Output = &t.Open[0], .Second = &t.History, .Third = &t.Lit[0] });
        finish(Stage::JointWavelet);
        // The wider steps touch separate images, so both signals run between
        // the same two barriers. Occlusion leaves out the preset's widest step:
        // under full tracing its history already removes the noise that reaches.
        const auto steps = preset.Steps - 1;
        for (std::uint32_t step = 1; step < steps; ++step)
        {
            const auto source = (step - 1) % 2, target = step % 2;
            dispatch(Stage::Wavelet, { .Guides = guides, .Signal = &t.Open[source], .Moments = &t.Ages, .Output = &t.Open[target] }, step);
            if (step < Submission::SunSteps)
                dispatch(Stage::SunWavelet, { .Guides = guides, .Signal = &t.Lit[source], .Moments = &t.Ages, .Output = &t.Lit[target] }, step);
            finish(Stage::Wavelet, Readers);
        }
        t.Occlusion = &t.Open[(steps - 1) % 2];
        Keep(pass, "occlusion-filtered", *t.Occlusion);
        Keep(pass, "sun-filtered", t.Lit[(Submission::SunSteps - 1) % 2]);
        t.Index ^= 1;
        t.Last = info.Frame;
        t.Revision = data.Revision;
        t.LightRevision = data.LightRevision;
        t.Parameters = options;
        return &t.Lit[(Submission::SunSteps - 1) % 2];
    }
}
