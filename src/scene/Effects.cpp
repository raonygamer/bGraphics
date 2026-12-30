#include <algorithm>
#include <cstring>
#include <foundry/Logger.hpp>
#include <foundry/Mod.hpp>
#include <foundry/black/Display.hpp>
#include <foundry/black/Game.hpp>
#include <foundry/black/Muzzle.hpp>
#include <foundry/black/ResourceKey.hpp>
#include <foundry/fixes/UnitResidency.hpp>
#include <foundry/game/CodeSearch.hpp>
#include <foundry/game/CodeSite.hpp>
#include <foundry/host/d3d/D3DLayout.hpp>
#include <graphics/black/ParticleSystem.hpp>
#include <graphics/fsr/Upscaler.hpp>
#ifdef _WIN32
#include <graphics/fsr/windows/Generation.hpp>
#endif
#include <foundry/host/d3d/Direct3D.hpp>
#include <foundry/host/nv2a/GPU.hpp>
#include <foundry/host/render/Backend.hpp>
#include <foundry/host/render/vulkan/Pass.hpp>
#include <graphics/fsr/Generation.hpp>
#include <graphics/raster/Bloom.hpp>
#include <graphics/raster/Renderer.hpp>
#include <graphics/raster/Surfaces.hpp>
#include <graphics/rt/Renderer.hpp>
#include <graphics/scene/Effects.hpp>

namespace graphics::scene
{
    /// Snapshot copied by both queues. Guest pointers never reach the renderer.
    struct Effects::Marker
    {
        std::uint64_t Snapshot;         ///< Single-use scene ticket for this camera.
        scene::Camera Camera;           ///< World-space rays and depth mapping.
        fsr::Options Upscaling;         ///< Reconstruction and sampling choices.
        raster::Options Shading;        ///< Raster effects at the world boundary.
        raster::Environment Atmosphere; ///< Recording-side data.
        bool ActorsReady;               ///< Includes the last depth-writing character draws.
        rt::Options Settings;           ///< User's selection when drawing this frame.

        /// Elements behind the marker, in the order they are stored.
        struct Extent
        {
            std::uint32_t Lights; ///< Sources, then as many keys.
            std::uint32_t Plumes; ///< Fireballs whose sprites still burn.

            /// @return Bytes of a whole packet.
            std::size_t Bytes() const noexcept
            {
                return sizeof(Marker) + sizeof(Extent) + std::size_t(Lights) * (sizeof(Emitter) + sizeof(std::uint64_t)) + std::size_t(Plumes) * sizeof(raster::LightSet::Vector);
            }
        };

        /// @param storage Queue-specific scratch space recycled after submission.
        /// @param lights Only the time-varying lights, with their keys, or null. The level owns all fixtures.
        /// @return Contiguous packet for the next queue: the marker, the extent, the sources, their keys, then the plumes.
        std::span<const std::byte> Pack(std::vector<std::byte>& storage, const raster::LightSet* lights = nullptr) const
        {
            const Extent extent = lights ? Extent{ std::uint32_t(lights->Sources.size()), std::uint32_t(lights->Plumes.size()) } : Extent{};
            storage.resize(extent.Bytes());
            std::memcpy(storage.data(), this, sizeof(Marker));
            std::memcpy(storage.data() + sizeof(Marker), &extent, sizeof(extent));
            if (!lights)
                return storage;
            auto* tail = storage.data() + sizeof(Marker) + sizeof(Extent);
            for (const auto part : { std::as_bytes(std::span(lights->Sources)), std::as_bytes(std::span(lights->Keys)), std::as_bytes(std::span(lights->Plumes)) })
                tail = std::ranges::copy(part, tail).out;
            return storage;
        }

        /// @param bytes Packet received by a queue.
        /// @return Whether it holds a marker and as many whole elements as it announces.
        static bool Holds(std::span<const std::byte> bytes) noexcept
        {
            if (bytes.size() < sizeof(Marker) + sizeof(Extent))
                return false;
            Extent extent;
            std::memcpy(&extent, bytes.data() + sizeof(Marker), sizeof(extent));
            return bytes.size() == extent.Bytes();
        }

        /// @param bytes Immutable packet copied by the queue.
        /// @param lights Reusable destination for the variable-length tail.
        static void Unpack(std::span<const std::byte> bytes, raster::LightSet& lights)
        {
            Extent extent;
            std::memcpy(&extent, bytes.data() + sizeof(Marker), sizeof(extent));
            lights.Sources.resize(extent.Lights);
            lights.Keys.resize(extent.Lights);
            lights.Plumes.resize(extent.Plumes);
            bytes = bytes.subspan(sizeof(Marker) + sizeof(Extent));
            for (const auto part : { std::as_writable_bytes(std::span(lights.Sources)), std::as_writable_bytes(std::span(lights.Keys)), std::as_writable_bytes(std::span(lights.Plumes)) })
            {
                std::ranges::copy(bytes.first(part.size()), part.begin());
                bytes = bytes.subspan(part.size());
            }
        }
    };

    namespace
    {
        /// Ordered boundaries of the first-person list on the recording thread.
        enum class Layer : std::uint8_t
        {
            World,      ///< Project through the level camera.
            Foreground, ///< Screen-relative geometry.
            Deferred    ///< First-person list drawn after the world blur.
        };

        /// The reload blur draws the viewmodel after the world lighting pass.
        struct LateView
        {
            bool Relight; ///< Restore incident light on diffuse receivers.
            bool Reflect; ///< Use the late coverage mask for reflections.
        };

        /// @param effect Effect in any of the three live lists.
        /// @param lights Destination shared by raster and ray lighting.
        /// @param time Simulation clock shared by all emitters.
        void CaptureEffect(const black::ParticleEffect& effect, raster::LightSet& lights, float time)
        {
            if (effect.Definition)
                lights.AddEffect(effect.Position, { effect.Definition.Get(), 12 }, effect.Start, time, foundry::GPointer<const black::ParticleEffect>::Of(&effect).GetAddress());
        }

        /// @param player Local owner of the animated weapon frame.
        /// @param flash Active billboard, which can use a different profile from the held weapon.
        /// @param lights Scene emitters for this simulation step.
        void CaptureMuzzle(const black::Character& player, const black::MuzzleFlash& flash, raster::LightSet& lights)
        {
            if (flash.Stage >= 3 || !flash.Definition || !flash.Definition->Flash)
                return;
            const auto rig = player.Rig;
            const auto weapon = player.Carried.Weapon;
            if (!weapon || !rig || !rig->Bones || rig->Bones->Muzzle < 0 || !rig->Muzzle)
                return;
            const auto& profile = *flash.Definition->Flash;
            const auto& muzzle = rig->Muzzle->World;
            auto origin = muzzle.Position;
            if (weapon->Suppressed)
                for (unsigned i = 0; i < 3; ++i)
                    origin[i] += profile.SuppressorOffset * muzzle.Forward[i];
            // The SPAS uses particles alone. Its billboard alphas are all zero.
            constexpr std::array<unsigned, 3> Shotgun = { 190, 130, 48 };
            const bool particle = !profile.Textures.front() && flash.Definition->Name == *black::ResourceKey::Encode("BG1_SHG");
            lights.AddMuzzle(origin, profile.Size[flash.Stage], particle ? Shotgun[flash.Stage] : profile.Alpha[flash.Stage]);
        }

        /// Collect world emitters before the title clips or rotates their individual sprites.
        /// @param system Current title effect pools.
        /// @param lights Destination for the frame, with no borrowed effect data.
        /// @param world Simulation clock and earlier placements for the current mission.
        void CaptureEffects(const black::ParticleSystem& system, raster::LightSet& lights, const black::World& world)
        {
            const auto time = world.Timer.Time;
            if (system.Playing && system.PlayingCount <= system.Capacity && system.Capacity <= system.Transient.size())
                for (unsigned i = 0; i < system.PlayingCount; ++i)
                {
                    const auto slot = system.Playing[i];
                    if (slot >= system.Capacity)
                        continue;
                    CaptureEffect(system.Transient[slot], lights, time);
                }
            // Vehicles and tanks keep their fireball on the object. Their
            // transient entries can contain only debris and tyre effects.
            if (system.Active && system.Count <= system.Attached.size())
                for (unsigned i = 0; i < system.Count; ++i)
                {
                    const auto slot = system.Active[i];
                    if (slot < system.Attached.size())
                        CaptureEffect(system.Attached[slot], lights, time);
                }
            const auto capturePlaced = [&](std::span<const black::UnitEffects> units)
            {
                for (const auto& unit : units)
                    if (unit.Instances)
                        for (unsigned i = 0; i < unit.Count; ++i)
                            CaptureEffect(unit.Instances[i].Effect, lights, time);
            };
            capturePlaced(system.Units);
            capturePlaced(foundry::fixes::UnitResidency::GetRetainedEffects(world));
        }
    }

    Effects::Effects(const foundry::ModContext& context, const assets::MaterialLibrary& sets) :
        host(context.Host),
        library(sets),
        level(*host.Runner.Machine, context.Directory / "assets" / "lighting", context.Directory / "assets" / "meshes", context.DataDirectory / "lighting"),
        directory(context.Directory / "assets" / "shaders"),
        captures(context.DataDirectory / "captures")
    {
        // Skip the material batch before it binds the additive shader. Other
        // additive streams, including independent halos, still submit normally.
        static constexpr foundry::game::CodeSite Beams[] = {
            { 0x00173209, "0F BE 55 00 A1 ? ? ? ? 8B BC 90 C0 CE 00 00" },
            { 0x00173290, "5F 5E 5D 5B C2 14 00" }
        };
        beamHook = black::World::Current && black::GameTimer::Frame && foundry::game::Present(foundry::game::CodeSearch(*host.Runner.Machine), "light shafts", Beams);
        if (beamHook)
            context.Hooks.HookInstruction(Beams[0].Address, [this](bjit::hook::InstructionContext& cpu)
            {
                // Keep the game's additive lighting sheets out of quantitative
                // channels even if the normal composite retains baked lighting.
                const bool inspect = requested.Active() && requested.View != rt::Debug::Off && Available();
                if (!hideBeams && !shading.Relight && !inspect)
                    return;
                using bjit::guest::Register;
                const foundry::GPointer<const black::UnitMaterial> material(cpu.GetRegister(Register::EBP));
                if (material->Class != 10)
                    return;
                const bool illumination = observing && (inspect || (shading.Relight && Available() && CanShade()));
                if (!hideBeams && !illumination)
                    return;
                if (levelFrame != *black::GameTimer::Frame)
                    CaptureLevel();
                const foundry::GPointer<const black::BatchDispatch> draw(cpu.GetRegister(Register::ESP));
                if (level.IsGradientHidden(draw->Batch->Physical, hideBeams, illumination))
                    cpu.ContinueAt(Beams[1].Address);
            });
        const auto& caps = host.Renderer->GetCapabilities();
        if (caps.Backend != foundry::host::render::BackendKind::Vulkan || !caps.Compute || !host.Direct3D || !black::DrawList::Draw || !black::Display::Current || !black::World::Current || !black::GameTimer::Frame)
            return;
        constexpr foundry::game::CodeSite Pools[] = {
            { 0x001EDC5B, "A1 ? ? ? ? E8 ? ? ? ? 8B 0D ? ? ? ?" },
            { 0x00178124, "8D B7 90 56 06 00 E8 ? ? ? ? 8D B7 F0 8A 06 00" },
            { 0x0017810D, "8D 8F 10 2B 08 00 E8 ? ? ? ? 8D 87 68 31 08 00" }
        };
        if (foundry::game::Present(foundry::game::CodeSearch(*host.Runner.Machine), "particle lights", Pools))
            particles = decltype(particles)(bjit::guest::Load<bjit::guest::Address>(Pools[0].Address + 1));
        // RenderWare has enabled this object's slots and has yet to clear them for the next draw.
        constexpr foundry::game::CodeSite Lights[] = { { 0x00046E87, "83 3D ? ? ? ? 01 5E 74 72 A1 ? ? ? ? 0D 00 12 00 00" } };
        if (foundry::game::Present(foundry::game::CodeSearch(*host.Runner.Machine), "local lights", Lights))
            context.Hooks.HookInstruction(Lights[0].Address, [this](bjit::hook::InstructionContext&)
            {
                if (!collecting)
                    return;
                using namespace foundry::host::d3d::layout;
                const foundry::GPointer<const Device> device(Device::Instance);
                for (auto address : device->Lights)
                    if (const foundry::GPointer<const Light> light(address); light)
                        enabled.Add(*light);
            });
        // The call to 16FD60 submits breakable panes after LateWorld. Mark
        // its return while the world colour and stencil are still attached.
        constexpr foundry::game::CodeSite AfterGlass[] = { { 0x00178C93, "8D BB 20 D0 02 00 E8 ? ? ? ? 8D B3 C0 E2 04 00" } };
        glassHook = caps.RayQueries && foundry::game::Present(foundry::game::CodeSearch(*host.Runner.Machine), "window reflections", AfterGlass);
        if (glassHook)
            context.Hooks.HookInstruction(AfterGlass[0].Address, [this](bjit::hook::InstructionContext&)
            {
                if (shading.TracePanes)
                    Capture(true);
            });
        context.Hooks.HookFunction(black::DrawList::Draw, [this](auto& original, foundry::GPointer<black::DrawList> list)
        {
            const auto* display = ((shading.Active() || shading.ChangesMaterials()) && CanShade()) || (requested.Active() && Available()) || (reconstruction.Major && CanReconstruct()) ? black::Display::Get() : nullptr;
            if (display && list.Get() == display->SceneLists.data())
            {
                // The game updates the camera again before LateWorld. Its
                // opaque depth still belongs to the first scene list.
                worldFrame = *black::GameTimer::Frame;
                worldCamera = display->Camera.Render ? Camera::Capture(*display->Camera.Render) : std::nullopt;
                const bool materials = (shading.ChangesMaterials() && CanShade()) || (requested.NeedsActors() && Available());
                const auto* world = materials && observing ? black::World::Get() : nullptr;
                if (worldCamera && world)
                {
                    if (shading.CollectLights())
                    {
                        enabled.BeginEffects(world->Level, world->Timer.Time);
                        collecting = true;
                        if (particles && *particles)
                        {
                            CaptureEffects(**particles, enabled, *world);
                            CaptureMuzzle(world->Local, (*particles)->Flash, enabled);
                        }
                        enabled.EndEffects();
                    }
                    const bool geometry = (requested.Active() && Available()) || (shading.NeedsLevel() && CanShade());
                    const raster::View data = { *worldCamera, shading, world->Timer.Time, geometry ? geometryQueue.Push(CaptureLevel()) : 0 };
                    host.Direct3D->MarkPass(*this, std::as_bytes(std::span(&data, 1)));
                }
            }
            const bool lateWorld = display && list.Get() == &display->LateWorld;
            const bool viewmodel = display && list.Get() == &display->Viewmodel;
            const bool mark = viewmodel && observing;
            const auto select = [&](Layer layer)
            {
                host.Direct3D->MarkPass(*this, std::as_bytes(std::span(&layer, 1)));
            };
            if (viewmodel)
            {
                viewFrame = *black::GameTimer::Frame;
                Capture(false);
            }
            const bool late = mark && submittedActors == viewFrame && requested.View == rt::Debug::Off && (shading.Relight || shading.TraceReflections);
            if (mark)
                select(late ? Layer::Deferred : Layer::Foreground);
            original(list);
            collecting = false;
            if (mark)
            {
                select(Layer::World);
                // In an ordinary frame LateWorld still follows this list. During
                // the reload blur the game already composited the world before it.
                if (late)
                {
                    const LateView view = { shading.Relight, shading.TraceReflections };
                    host.Direct3D->MarkPass(*this, std::as_bytes(std::span(&view, 1)));
                }
            }
            if (lateWorld && !shading.TracePanes)
                Capture(true);
        });
#ifdef _WIN32
        provider = std::make_unique<fsr::Provider>(context.Directory / "lib/windows/amd64/fidelityfx");
#endif
        generation = std::make_unique<fsr::Generation>(directory / "interpolation");
        surfaces = std::make_unique<raster::Surfaces>(*host.Renderer, *host.Runner.Machine, host.GPU->GetTextureCache(), directory / "raster", library);
        host.Renderer->AddObserver(*this);
        listening = true;
        host.GPU->SetSceneSampling(fsr::Sample);
        using foundry::debug::http::ModCommand;
        captureCommand.emplace(context.ID, "capture", ModCommand::Effect::Change, "Copies the next frame to NumPy files under `name`. Set `motion` for temporal passes instead of lighting. Omit `name` for status.", [this](const auto& command)
        {
            return AnswerCapture(command);
        });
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

    void Effects::Configure(rt::Options options, bool beams)
    {
        const bool wasHidden = hideBeams;
        hideBeams = beamHook && (!beams || (options.Active() && options.View != rt::Debug::Off && Available()));
        if (!hideBeams && !options.Active() && (requested.Active() || wasHidden) && !shading.NeedsLevel())
            level.Clear();
        {
            std::lock_guard lock(settingsMutex);
            requested = options;
        }
        UpdateCapture();
        tracing.store(requested.Active() && Available(), std::memory_order_relaxed);
    }

    void Effects::Configure(raster::Options options)
    {
        if (shading.NeedsLevel() && !options.NeedsLevel() && !requested.Active() && !hideBeams)
            level.Clear();
        options.TracePanes = glassHook && options.TraceReflections && Available();
        if (shading.CollectLights() && !options.CollectLights())
            enabled = {};
        if (surfaces)
            surfaces->Configure(options, host.GPUThread);
        shading = options;
        UpdateCapture();
    }

    void Effects::UpdateCapture()
    {
        levelFrame = UINT32_MAX;
        const bool motion = reconstruction.Major && CanReconstruct();
        const bool masks = shading.Active() && CanShade();
        const bool actors = requested.NeedsActors() && Available();
        const bool wasCapturing = actorsRequested.load(std::memory_order_relaxed) || motionRequested.load(std::memory_order_relaxed);
        actorsRequested.store(actors, std::memory_order_relaxed);
        const bool indirect = requested.Indirect && (requested.View == rt::Debug::Off || requested.View == rt::Debug::Indirect);
        colourRequested.store(actors && (indirect || requested.Reflects()), std::memory_order_relaxed);
        motionRequested.store(motion, std::memory_order_relaxed);
        viewmodelRequested.store(actors, std::memory_order_relaxed);
        classify.store(masks || (actors && requested.Reflects()), std::memory_order_relaxed);
        if (motion || actors || masks || (shading.ChangesMaterials() && CanShade()))
        {
            if (!observing)
                observing = host.GPU->AttachScene(*this, foundry::host::nv2a::GPU::SceneStage::Capture);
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
            if (!observing)
                recordedLevel.reset();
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
            atmosphere = {};
            recordedLevel = geometryQueue.Take(view.Snapshot);
            surfaces->Begin(view, recordedLevel.get());
            return {};
        }
        if (bytes.size() == sizeof(Layer))
        {
            deferred = bytes.front() == std::byte(Layer::Deferred);
            foreground = deferred || bytes.front() == std::byte(Layer::Foreground);
            return {};
        }
        if (bytes.size() == sizeof(LateView))
        {
            if (!atmosphere.Classified || deferredFailed.load(std::memory_order_relaxed))
                return {};
            LateView view;
            std::memcpy(&view, bytes.data(), sizeof(view));
            view.Reflect &= atmosphere.Reflective;
            if (!view.Relight && !view.Reflect)
                return {};
            packet.resize(sizeof(view));
            std::memcpy(packet.data(), &view, sizeof(view));
            return packet;
        }
        if (!Marker::Holds(bytes))
            return bytes;
        Marker marker;
        std::memcpy(&marker, bytes.data(), sizeof(marker));
        // The NV2A observer receives only back-buffer scene draws. The title
        // submits smoke and window glow after the ray pass. Keep their colour
        // out of the signal without touching depth, UI or the next frame.
        if (marker.Snapshot && marker.Settings.View != rt::Debug::Off && marker.Settings.Active() &&
            (marker.ActorsReady || !marker.Settings.NeedsActors()) && Available())
            diagnosticFrame = host.Renderer->GetFrameIndex();
        if (marker.ActorsReady || !marker.Snapshot)
            recordedLevel.reset();
        marker.Atmosphere = atmosphere;
        if (atmosphere.Reflective)
            marker.Settings.DeferredReflections = false;
        else if (!marker.Settings.DeferredReflections && marker.Settings.View == rt::Debug::Off)
            marker.Settings.Reflections = false;
        atmosphere = {};
        // The early marker can run raster effects and FSR before the first-person
        // list. The late marker still needs reflections on the earlier world draws.
        if (!marker.ActorsReady && marker.Settings.Reflects())
            atmosphere.Reflective = marker.Atmosphere.Reflective;
        try
        {
            if (!marker.Shading.CollectLights())
                return marker.Pack(packet);
            const auto frame = host.Renderer->GetFrameIndex();
            if (resolvedFrame != frame)
            {
                Marker::Unpack(bytes, resolvedLights);
                surfaces->Illuminate(resolvedLights);
                resolvedFrame = frame;
            }
            return marker.Pack(packet, &resolvedLights);
        }
        catch (const std::bad_alloc&)
        {
            return bytes;
        }
    }

    std::shared_ptr<const Geometry> Effects::CaptureLevel()
    {
        const auto frame = *black::GameTimer::Frame;
        if (levelFrame == frame)
            return level.Get();
        const bool rays = requested.Active() && Available();
        level.Capture(rays, rays || shading.CastsShadows(), rays && requested.Lighting() && (requested.Indirect || requested.Reflects()), shading.CollectLights(), hideBeams, rays && requested.Reflects(), worldCamera ? worldCamera->ViewToWorld[3] : Camera::Vector{});
        levelFrame = frame;
        return level.Get();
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
        if (worldFrame != frame || !worldCamera)
        {
            const auto* display = black::Display::Get();
            if (!display || !display->Camera.Render)
                return;
            worldCamera = Camera::Capture(*display->Camera.Render);
            if (!worldCamera)
                return;
            worldFrame = frame;
        }
        const bool geometry = (requested.Active() && Available()) || (shading.NeedsLevel() && CanShade());
        const auto snapshot = geometry ? geometryQueue.Push(CaptureLevel()) : 0;
        if (!snapshot && !reconstruction.Major && !shading.Active())
            return;
        submitted = frame;
        if (live)
            submittedActors = frame;
        Marker marker = { snapshot, *worldCamera, reconstruction, shading, {}, actorsReady, requested };
        // A pending list may be the only glossy geometry in the frame.
        // Keep the light data but skip the empty world reflection pass.
        if (live && viewFrame != frame && shading.TraceReflections && requested.View == rt::Debug::Off && !deferredFailed.load(std::memory_order_relaxed))
            if (const auto* display = black::Display::Get())
                marker.Settings.DeferredReflections = display->Viewmodel.Count != 0;
        // The ray pass rebuilds the raster water's waves at each receiver.
        if (shading.TraceWater)
            if (const auto* world = black::World::Get())
                marker.Settings.Water = { world->Timer.Time * shading.Speed, shading.Waves, shading.Scale, 1 };
        host.Direct3D->MarkPass(*this, marker.Pack(outgoing, &enabled));
        enabled.Clear();
    }

    void Effects::PassEnd(foundry::host::render::Backend& backend, const foundry::host::render::PassInfo& pass)
    {
        if (generation->IsReady() || !pass.Color)
            return;
        auto colour = pass;
        colour.Depth = {};
        if (const auto recording = foundry::host::render::vulkan::Pass::Open(backend, colour))
        {
            foundry::host::render::vulkan::Presentation* fallback = nullptr;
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
            // Reuse device discovery during the front end. Only the first actual
            // world pass borrows depth, chooses attachments and submits commands.
            if (renderer || !tracing.load(std::memory_order_relaxed))
                return;
            rt::Options options;
            {
                std::lock_guard lock(settingsMutex);
                options = requested;
            }
            if (!options.Lighting() || options.View != rt::Debug::Off)
                return;
            try
            {
                renderer = std::make_unique<rt::Renderer>(*recording, directory / "rt");
                renderer->Prepare(options);
            }
            catch (const std::exception& error)
            {
                foundry::Logger::Warn("rt: deferred pipeline setup, {}", error.what());
            }
        }
    }

    foundry::debug::http::JSON Effects::AnswerCapture(const foundry::debug::http::Command& command)
    {
        using foundry::debug::http::JSON;
        if (command.Arguments.contains("name"))
        {
            const auto name = command.Arguments.at("name").get<std::string>();
            if (name.empty() || !std::ranges::all_of(name, [](char c)
            {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
            }))
                throw std::invalid_argument("name");
            if (!capture.Request(captures / name, command.Arguments.value("motion", false)))
                return { { "error", "a capture is in progress" } };
            return { { "pending", true } };
        }
        using Stage = gpu::Capture::Stage;
        const auto report = capture.GetReport();
        switch (report.Progress)
        {
        case Stage::Idle:
            return { { "error", "nothing captured" } };
        case Stage::Failed:
            return { { "error", report.Error } };
        case Stage::Done:
            break;
        default:
            return { { "pending", true } };
        }
        JSON result = { { "frame", report.Frame }, { "directory", report.Directory.string() }, { "surfaces", JSON::array() } };
        for (const auto& entry : report.Entries)
            result["surfaces"].push_back({ { "name", entry.Name }, { "width", entry.Size.width }, { "height", entry.Size.height }, { "format", entry.Format } });
        return result;
    }

    void Effects::Present(foundry::host::render::Backend& backend, const foundry::host::render::PresentInfo& frame)
    {
        gpu::Capture* motion = nullptr;
        if (capture.IsRecording(frame.Frame))
        {
            if (const auto shown = gpu::Pass::Inspect(backend, frame))
            {
                capture.Add(*shown, "final", shown->Colour, { frame.Size.Width, frame.Size.Height });
                if (capture.CapturesMotion() && upscaler)
                {
                    if (const auto* source = upscaler->GetHistory(); source && source->Last == frame.Frame)
                    {
                        capture.Add(*shown, "fsr-motion", source->Velocity);
                        capture.Add(*shown, "fsr-depth", source->Depth);
                        motion = &capture;
                    }
                }
            }
        }
        generation->Record(backend, frame, motion);
    }

    void Effects::FrameBegin(foundry::host::render::Backend& backend, const foundry::host::render::FrameInfo& frame)
    {
        capture.Retire(backend.GetFrameIndex());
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
        const auto accepted = generation->Request(backend, *this, wanted);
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
        if (bloom && bloom->Retire(backend.GetFrameIndex(), bloomed + 1 != frame.Index))
            bloom.reset();
        if (renderer && renderer->Retire(backend.GetFrameIndex(), traced + 1 != frame.Index) && !tracing.load(std::memory_order_relaxed))
            renderer.reset();
    }

    void Effects::BeforeInterface(foundry::host::render::Backend& backend, const foundry::host::render::SceneInfo& scene)
    {
        if (capture.IsRecording(scene.Frame))
        {
            if (const auto lit = gpu::Pass::Open(backend, { .Frame = scene.Frame, .Color = scene.Source, .Size = scene.Size }, true))
                capture.Add(*lit, "scene", lit->Colour, { scene.Size.Width, scene.Size.Height });
        }
        if (!renderer || traced != scene.Frame || replayFailed || !Available())
            return;
        try
        {
            renderer->BeforeInterface(backend, scene);
        }
        catch (const std::exception& error)
        {
            replayFailed = true;
            foundry::Logger::Warn("rt: using the initial diagnostic resolve, {}", error.what());
        }
    }

    void Effects::MarkedPass(foundry::host::render::Backend& backend, const foundry::host::render::PassInfo& pass, std::span<const std::byte> data)
    {
        if (data.size() == sizeof(LateView))
        {
            if (!renderer || !pass.BackBuffer || !pass.Depth || traced != pass.Frame || deferredFailed.load(std::memory_order_relaxed) || !Available())
                return;
            LateView late;
            std::memcpy(&late, data.data(), sizeof(late));
            const auto view = foundry::host::render::vulkan::Pass::Open(backend, pass, late.Reflect);
            if (!view)
                return;
            try
            {
                renderer->Foreground(*view, pass, late.Relight, late.Reflect);
            }
            catch (const std::exception& error)
            {
                deferredFailed.store(true, std::memory_order_relaxed);
                foundry::Logger::Warn("rt: using original late foreground materials, {}", error.what());
            }
            return;
        }
        if (!Marker::Holds(data))
            return;
        Marker marker = {};
        std::memcpy(&marker, data.data(), sizeof(marker));
        // The title may have already replaced a streaming slot. Use only
        // the snapshot that produced this marker's material and depth draws.
        const auto geometry = geometryQueue.Take(marker.Snapshot);
        if (!pass.BackBuffer || !pass.Depth)
            return;
        const bool first = drawn != pass.Frame;
        const bool trace = marker.Settings.Active() && (!marker.Settings.NeedsActors() || marker.ActorsReady) && traced != pass.Frame;
        if (!first && !trace)
            return;
        const bool armed = capture.IsArmed();
        auto recording = foundry::host::render::vulkan::Pass::Open(backend, pass, armed || (trace && marker.Settings.Reflects() && !marker.Settings.DeferredReflections));
        if (!recording)
            return;
        const bool captured = capture.Begin(*recording, pass.Frame) && !capture.CapturesMotion();
        if (armed && captured)
            capture.Add(*recording, "scene-original", recording->Colour, { pass.Size.Width, pass.Size.Height });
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
                        upscaler = std::make_unique<fsr::Upscaler>(*recording, directory / "fsr", backend.GetCapabilities().DepthClamp);
                    upscaler->Capture(*recording, pass, marker.Camera, marker.Upscaling, static_cast<std::uint32_t>(marker.Settings.View));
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
        Marker::Unpack(data, playback);
        if (first && marker.Shading.Active() && CanShade())
        {
            try
            {
                if (!rasterizer)
                    rasterizer = std::make_unique<raster::Renderer>(*recording, directory / "raster");
                rasterizer->Record(backend, *recording, pass, marker.Camera, marker.Shading, marker.Atmosphere, geometry.get(), playback);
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
            renderer->SetCapture(captured ? &capture : nullptr);
            renderer->Record(backend, *recording, pass, marker.Camera, marker.Settings, *geometry, poses, lens, playback);
            traced = pass.Frame;
        }
        catch (const std::exception& e)
        {
            failed.store(true, std::memory_order_relaxed);
            tracing.store(false, std::memory_order_relaxed);
            foundry::Logger::Error("rt: ray queries unavailable, {}", e.what());
        }
        if (!bloomFailed && traced == pass.Frame && marker.Settings.View == rt::Debug::Off && geometry->Bloom.Strength > 0)
        {
            try
            {
                const auto snapshot = gpu::Pass::Open(backend, pass, true);
                if (snapshot && snapshot->Colour.View)
                {
                    if (!bloom)
                        bloom = std::make_unique<raster::Bloom>(*snapshot, directory / "raster");
                    bloom->Record(*snapshot, pass, geometry->Bloom);
                    bloomed = pass.Frame;
                }
            }
            catch (const std::exception& error)
            {
                bloomFailed = true;
                foundry::Logger::Warn("bloom: {}", error.what());
            }
        }
    }

    void Effects::DisableReconstruction(const std::exception& error)
    {
        unavailable.store(true, std::memory_order_relaxed);
        fsr::Configure({});
        foundry::Logger::Error("fsr: reconstruction unavailable, {}", error.what());
    }

    bool Effects::ResolveScene(foundry::host::render::Backend& backend, const foundry::host::render::SceneInfo& source, const foundry::host::render::PassInfo& target)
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
