#include <cstring>
#include <foundry/Logger.hpp>
#include <foundry/Mod.hpp>
#include <foundry/black/Display.hpp>
#include <foundry/black/Game.hpp>
#include <foundry/game/CodeSearch.hpp>
#include <foundry/game/CodeSite.hpp>
#include <graphics/fsr/Upscaler.hpp>
#include <runner/d3d/D3DLayout.hpp>
#ifdef _WIN32
#include <graphics/fsr/windows/Generation.hpp>
#endif
#include <graphics/fsr/Generation.hpp>
#include <graphics/raster/Renderer.hpp>
#include <graphics/raster/Surfaces.hpp>
#include <graphics/rt/Renderer.hpp>
#include <graphics/scene/Effects.hpp>
#include <runner/d3d/Direct3D.hpp>
#include <runner/nv2a/GPU.hpp>
#include <runner/render/Backend.hpp>
#include <runner/render/vulkan/Pass.hpp>

namespace graphics::scene
{
    /// Snapshot copied by both queues. Guest pointers never reach the renderer.
    struct Effects::Marker
    {
        std::uint64_t Revision;         ///< Mesh generation for this camera.
        scene::Camera Camera;           ///< World-space rays and depth mapping.
        fsr::Options Upscaling;         ///< Reconstruction and sampling choices.
        raster::Options Shading;        ///< Raster effects at the world boundary.
        raster::Environment Atmosphere; ///< Recording-side data.
        bool ActorsReady;               ///< Includes the last depth-writing character draws.
        rt::Options Settings;           ///< User's selection when drawing this frame.
    };

    namespace
    {
        /// @note Display submits list 5 before or after the alpha world list, depending on game state.
        /// List 2 is the final blended world group in the USA sorted draw path at 0x176F60.
        constexpr std::size_t AlphaWorld = 2;

        /// Ordered boundaries of the first-person list on the recording thread.
        enum class Layer : std::uint8_t
        {
            World,     ///< Project through the level camera.
            Foreground ///< Screen-relative geometry.
        };
    }

    Effects::Effects(const foundry::ModContext& context) :
        host(context.Runner),
        level(*host.Machine),
        directory(context.Directory / "assets" / "shaders")
    {
        const auto& caps = host.Renderer->GetCapabilities();
        if (caps.Backend != runner::render::BackendKind::Vulkan || !caps.Compute || !host.Direct3D || !black::DrawList::Draw || !black::Display::Current || !black::World::Current || !black::GameTimer::Frame)
            return;
        // RenderWare has enabled this object's slots and has yet to clear them for the next draw.
        constexpr foundry::game::CodeSite Lights[] = { { 0x00046E87, "83 3D ? ? ? ? 01 5E 74 72 A1 ? ? ? ? 0D 00 12 00 00" } };
        if (foundry::game::Present(foundry::game::CodeSearch(*host.Machine), "local lights", Lights))
            context.Hooks.HookInstruction(Lights[0].Address, [this](bjit::hook::InstructionContext&)
            {
                if (!lightCamera)
                    return;
                using namespace runner::d3d::layout;
                const foundry::GPointer<const Device> device(Device::Instance);
                for (auto address : device->Lights)
                    if (const foundry::GPointer<const Light> light(address); light)
                        enabled.Add(*lightCamera, *light);
            });
        // Skip the material batch before it binds the additive shader. Other
        // additive streams, including independent halos, still submit normally.
        static constexpr foundry::game::CodeSite Beams[] = {
            { 0x00173209, "0F BE 55 00 A1 ? ? ? ? 8B BC 90 C0 CE 00 00" },
            { 0x00173290, "5F 5E 5D 5B C2 14 00" }
        };
        if (foundry::game::Present(foundry::game::CodeSearch(*host.Machine), "light shafts", Beams))
            context.Hooks.HookInstruction(Beams[0].Address, [this](bjit::hook::InstructionContext& cpu)
            {
                if (!requested.Shafts || !requested.Lighting() || !Available())
                    return;
                using bjit::guest::Register;
                const foundry::GPointer<const black::UnitMaterial> material(cpu.GetRegister(Register::EBP));
                if (material->Class != 10)
                    return;
                const foundry::GPointer<const black::BatchDispatch> draw(cpu.GetRegister(Register::ESP));
                if (level.IsBeam(draw->Batch->Physical))
                    cpu.ContinueAt(Beams[1].Address);
            });
        context.Hooks.HookFunction(black::DrawList::Draw, [this](auto& original, foundry::GPointer<black::DrawList> list)
        {
            const auto* display = ((shading.Active() || shading.ChangesMaterials()) && CanShade()) || (requested.Active() && Available()) || (reconstruction.Major && CanReconstruct()) ? black::Display::Get() : nullptr;
            if (display && list.Get() == display->SceneLists.data() && shading.ChangesMaterials() && CanShade() && observing && display->Camera.Render)
            {
                const auto* world = black::World::Get();
                if (const auto view = scene::Camera::Capture(*display->Camera.Render); view && world)
                {
                    if (shading.CollectLights())
                    {
                        enabled.Count = 0;
                        lightCamera = view;
                    }
                    const raster::View data = { *view, shading, world->Timer.Time };
                    host.Direct3D->MarkPass(*this, std::as_bytes(std::span(&data, 1)));
                }
            }
            const bool alpha = display && list.Get() == &display->SceneLists[AlphaWorld];
            const bool viewmodel = display && list.Get() == &display->Viewmodel;
            const bool mark = viewmodel && observing;
            const auto select = [&](Layer layer)
            {
                host.Direct3D->MarkPass(*this, std::as_bytes(std::span(&layer, 1)));
            };
            if (viewmodel)
                Capture(false);
            if (mark)
                select(Layer::Foreground);
            original(list);
            if (lightCamera)
                lightCamera.reset();
            if (mark)
                select(Layer::World);
            if (alpha)
                Capture(true);
        });
#ifdef _WIN32
        provider = std::make_unique<fsr::Provider>(directory.parent_path() / "fidelityfx");
#endif
        generation = std::make_unique<fsr::Generation>(directory / "interpolation");
        surfaces = std::make_unique<raster::Surfaces>(*host.Renderer, *host.Machine, host.GPU->GetTextureCache(), directory / "raster");
        packet = std::make_unique<Marker>();
        host.Renderer->AddObserver(*this);
        listening = true;
        host.GPU->SetSceneSampling(fsr::Sample);
    }

    Effects::~Effects()
    {
        if (listening)
        {
            host.GPU->DetachScene(*this);
            host.GPU->SetSceneSampling(nullptr);
            if (host.GPUThread)
                host.GPUThread->Finish();
            host.Renderer->RemoveObserver(*this);
            fsr::Configure({});
        }
    }

    bool Effects::Available() const noexcept
    {
        return listening && host.Renderer->GetCapabilities().RayQueries && !failed.load(std::memory_order_relaxed);
    }

    bool Effects::CanReconstruct() const noexcept
    {
        return listening && !unavailable.load(std::memory_order_relaxed);
    }

    void Effects::Configure(fsr::Options options)
    {
        reconstruction = options;
        UpdateCapture();
        generationRequested.store(options.Major && options.Generation, std::memory_order_relaxed);
    }

    void Effects::Configure(rt::Options options)
    {
        if (!options.Active() && requested.Active() && !shading.NeedsLevel())
            level.Clear();
        requested = options;
        UpdateCapture();
        tracing.store(requested.Active() && Available(), std::memory_order_relaxed);
    }

    void Effects::Configure(raster::Options options)
    {
        if (shading.NeedsLevel() && !options.NeedsLevel() && !requested.Active())
            level.Clear();
        if (surfaces)
            surfaces->Configure(options, host.GPUThread);
        shading = options;
        UpdateCapture();
    }

    void Effects::UpdateCapture()
    {
        const bool motion = reconstruction.Major && CanReconstruct();
        const bool masks = shading.Active() && CanShade();
        const bool actors = requested.NeedsActors() && Available();
        const bool wasCapturing = actorsRequested.load(std::memory_order_relaxed) || motionRequested.load(std::memory_order_relaxed);
        actorsRequested.store(actors, std::memory_order_relaxed);
        motionRequested.store(motion, std::memory_order_relaxed);
        classify.store(masks, std::memory_order_relaxed);
        if (motion || actors || masks || (shading.ChangesMaterials() && CanShade()))
        {
            if (!observing)
                observing = host.GPU->AttachScene(*this);
        }
        else if (observing)
        {
            host.GPU->DetachScene(*this);
            observing = false;
        }
        if (wasCapturing && !motion && !actors)
        {
            if (host.GPUThread)
                host.GPUThread->Finish();
            poses.Release();
        }
    }

    std::span<const std::byte> Effects::RecordMarker(std::span<const std::byte> bytes) noexcept
    {
        static_assert(std::is_trivially_copyable_v<Marker>);
        if (bytes.size() == sizeof(raster::View))
        {
            static_assert(std::is_trivially_copyable_v<raster::View>);
            raster::View view;
            std::memcpy(&view, bytes.data(), sizeof(view));
            surfaces->Begin(view);
            return {};
        }
        if (bytes.size() == sizeof(Layer))
        {
            foreground = bytes.front() == std::byte(Layer::Foreground);
            return {};
        }
        if (bytes.size() != sizeof(Marker))
            return bytes;
        std::memcpy(packet.get(), bytes.data(), bytes.size());
        if (packet->Shading.CollectLights())
        {
            const auto frame = host.Renderer->GetFrameIndex();
            if (resolvedFrame != frame)
            {
                resolvedLights = packet->Atmosphere.Lights;
                surfaces->Illuminate(resolvedLights);
                resolvedFrame = frame;
            }
            atmosphere.Lights = resolvedLights;
        }
        packet->Atmosphere = atmosphere;
        atmosphere = {};
        return std::as_bytes(std::span(packet.get(), 1));
    }

    void Effects::Capture(bool actorsReady)
    {
        const auto frame = *black::GameTimer::Frame;
        const bool models = requested.NeedsActors() && Available();
        const bool live = models && actorsReady;
        if ((frame == submitted && !live) || frame == submittedActors)
            return;
        if (models && !actorsReady && !shading.Active() && !reconstruction.Major)
            return;
        const auto* display = black::Display::Get();
        if (!display || !display->Camera.Render)
            return;
        const auto camera = scene::Camera::Capture(*display->Camera.Render);
        if (!camera)
            return;
        const bool geometry = (requested.Active() && Available()) || (shading.NeedsLevel() && CanShade());
        const auto revision = geometry ? level.Capture(requested.Active() && Available(), shading.CastsShadows() || (requested.Active() && Available()), requested.Lighting() && requested.Indirect && Available(), shading.CollectLights()) : 0;
        if (!revision && !reconstruction.Major && !shading.Active())
            return;
        submitted = frame;
        if (live)
            submittedActors = frame;
        Marker marker = { revision, *camera, reconstruction, shading, {}, actorsReady, requested };
        if (shading.CollectLights())
        {
            marker.Atmosphere.Lights = enabled;
            enabled.Count = 0;
        }
        host.Direct3D->MarkPass(*this, std::as_bytes(std::span(&marker, 1)));
    }

    void Effects::PassEnd(runner::render::Backend& backend, const runner::render::PassInfo& pass)
    {
        if (generation->IsReady() || !pass.Color)
            return;
        auto colour = pass;
        colour.Depth = {};
        if (const auto recording = runner::render::vulkan::Pass::Open(backend, colour))
        {
            runner::render::vulkan::Presentation* fallback = nullptr;
#ifdef _WIN32
            if (!provider->IsReady())
                provider->Discover(*recording);
            fourth.store(provider->HasUpscaler(), std::memory_order_relaxed);
            if (provider->CanGenerate())
            {
                alternate = std::make_unique<fsr::windows::Generation>(*provider);
                fallback = alternate.get();
            }
#endif
            generation->Discover(*recording, fallback);
        }
    }

    void Effects::Present(runner::render::Backend& backend, const runner::render::PresentInfo& frame)
    {
        generation->Record(backend, frame);
    }

    void Effects::FrameBegin(runner::render::Backend& backend, const runner::render::FrameInfo& frame)
    {
        generation->SetSignals(nullptr);
        bool available = generation->CanGenerate() && !generation->HasFailed() && generation->IsAvailable(backend);
#ifdef _WIN32
        if (alternate)
        {
            alternate->SetSignals(nullptr);
            available = available && !alternate->HasFailed();
        }
#endif
        const bool wanted = available && generationRequested.load(std::memory_order_relaxed) && CanReconstruct();
        const auto accepted = generation->Select(backend, *this, wanted ? generation.get() : nullptr);
        generationAvailable.store(available && accepted, std::memory_order_relaxed);
        generation->Retire(backend.GetFrameIndex(), accepted && wanted);
        if (upscaler)
        {
            const bool idle = reconstructed + 1 != frame.Index;
            upscaler->Retire(backend.GetFrameIndex(), idle);
            if (idle)
                fsr::Configure({});
        }
        if (rasterizer && rasterizer->Retire(backend.GetFrameIndex(), shaded + 1 != frame.Index) && !classify.load(std::memory_order_relaxed))
            rasterizer.reset();
        if (renderer && renderer->Retire(backend.GetFrameIndex(), traced + 1 != frame.Index) && !tracing.load(std::memory_order_relaxed))
            renderer.reset();
    }

    void Effects::MarkedPass(runner::render::Backend& backend, const runner::render::PassInfo& pass, std::span<const std::byte> data)
    {
        if (!pass.BackBuffer || !pass.Depth || data.size() != sizeof(Marker))
            return;
        Marker marker = {};
        std::memcpy(&marker, data.data(), sizeof(marker));
        const bool first = drawn != pass.Frame;
        const bool trace = marker.Settings.Active() && (!marker.Settings.NeedsActors() || marker.ActorsReady) && traced != pass.Frame;
        if (!first && !trace)
            return;
        const auto recording = runner::render::vulkan::Pass::Open(backend, pass);
        if (!recording)
            return;
        drawn = pass.Frame;
        if (first && CanReconstruct())
        {
            if (marker.Upscaling.Major == 1 || marker.Upscaling.Major == 4)
                marker.Upscaling.Major = HasFSR4() ? 4 : 3;
            fsr::Configure(marker.Upscaling);
            if (marker.Upscaling.Major)
            {
                try
                {
                    if (!upscaler)
                        upscaler = std::make_unique<fsr::Upscaler>(*recording, directory / "fsr");
                    upscaler->Capture(*recording, pass, marker.Camera, marker.Upscaling);
                    reconstructed = pass.Frame;
                }
                catch (const std::exception& error)
                {
                    DisableReconstruction(error);
                }
            }
        }
        const auto lens = marker.Camera.Projection;
        marker.Camera.Projection[2] += 2.f * pass.Sample.X / float(pass.Size.Width);
        marker.Camera.Projection[3] -= 2.f * pass.Sample.Y / float(pass.Size.Height);
        auto geometry = marker.Revision ? level.Get() : nullptr;
        if (geometry && geometry->Revision != marker.Revision)
            geometry.reset();
        if (first && marker.Shading.Active() && CanShade())
        {
            try
            {
                if (!rasterizer)
                    rasterizer = std::make_unique<raster::Renderer>(*recording, directory / "raster");
                rasterizer->Record(backend, *recording, pass, marker.Camera, marker.Shading, marker.Atmosphere, geometry.get());
                shaded = pass.Frame;
            }
            catch (const std::exception& error)
            {
                rasterFailed.store(true, std::memory_order_relaxed);
                classify.store(false, std::memory_order_relaxed);
                foundry::Logger::Warn("raster: {}", error.what());
            }
        }
        if (!trace || !geometry || !Available())
            return;
        try
        {
            if (!renderer)
                renderer = std::make_unique<rt::Renderer>(*recording, directory / "rt");
            renderer->Record(*recording, pass, marker.Camera, marker.Settings, *geometry, poses, lens, marker.Atmosphere.Lights);
            traced = pass.Frame;
        }
        catch (const std::exception& e)
        {
            failed.store(true, std::memory_order_relaxed);
            tracing.store(false, std::memory_order_relaxed);
            foundry::Logger::Error("rt: ray queries unavailable, {}", e.what());
        }
    }

    void Effects::DisableReconstruction(const std::exception& error)
    {
        unavailable.store(true, std::memory_order_relaxed);
        fsr::Configure({});
        foundry::Logger::Error("fsr: reconstruction unavailable, {}", error.what());
    }

    bool Effects::ResolveScene(runner::render::Backend& backend, const runner::render::SceneInfo& source, const runner::render::PassInfo& target)
    {
        if (!upscaler || !source.Sample.Resolve || !CanReconstruct())
            return false;
        try
        {
#ifdef _WIN32
            const auto resolved = upscaler->Resolve(backend, source, target, provider.get(), poses);
            fourth.store(provider->HasUpscaler(), std::memory_order_relaxed);
#else
            const auto resolved = upscaler->Resolve(backend, source, target, nullptr, poses);
#endif
            if (resolved)
            {
                generation->SetSignals(upscaler->GetHistory());
#ifdef _WIN32
                if (alternate)
                    alternate->SetSignals(upscaler->GetHistory());
#endif
            }
            return resolved;
        }
        catch (const std::exception& error)
        {
            DisableReconstruction(error);
            return false;
        }
    }
}
