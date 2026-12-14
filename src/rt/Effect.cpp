#include <cstring>
#include <foundry/Logger.hpp>
#include <foundry/Mod.hpp>
#include <foundry/black/Display.hpp>
#include <foundry/black/Game.hpp>
#include <graphics/rt/Effect.hpp>
#include <graphics/rt/Renderer.hpp>
#include <runner/d3d/Direct3D.hpp>
#include <runner/render/Backend.hpp>
#include <runner/render/vulkan/Pass.hpp>

namespace graphics::rt
{
    namespace
    {
        /// Snapshot copied by both queues. Guest pointers never reach the renderer.
        struct Marker
        {
            std::uint64_t Revision; ///< Mesh generation for this camera.
            scene::Camera Camera;   ///< World-space rays and depth mapping.
            Options Settings;       ///< User's selection when drawing this frame.
        };

        static_assert(std::is_trivially_copyable_v<Marker>);

        /// @note Display submits list 5 before or after the alpha world list, depending on game state.
        /// List 2 is the final blended world group in the USA sorted draw path at 0x176F60.
        constexpr std::size_t AlphaWorld = 2;
    }

    Effect::Effect(const foundry::ModContext& context) :
        host(context.Runner),
        level(*host.Machine),
        directory(context.Directory / "assets" / "shaders" / "rt")
    {
        const auto& caps = host.Renderer->GetCapabilities();
        if (!caps.RayQueries || !host.Direct3D || !black::DrawList::Draw || !black::Display::Current || !black::World::Current || !black::GameTimer::Frame)
            return;
        context.Hooks.HookFunction(black::DrawList::Draw, [this](auto& original, foundry::GPointer<black::DrawList> list)
        {
            const auto* display = requested.Enabled && !failed.load(std::memory_order_relaxed) ? black::Display::Get() : nullptr;
            const bool alpha = display && list.Get() == &display->SceneLists[AlphaWorld];
            if (display && list.Get() == &display->Viewmodel)
                Capture();
            original(list);
            if (alpha)
                Capture();
        });
        host.Renderer->AddObserver(*this);
        listening = true;
    }

    Effect::~Effect()
    {
        if (listening)
        {
            if (host.GPUThread)
                host.GPUThread->Finish();
            host.Renderer->RemoveObserver(*this);
        }
    }

    bool Effect::Available() const noexcept
    {
        return listening && !failed.load(std::memory_order_relaxed);
    }

    void Effect::Configure(Options options)
    {
        if (!options.Enabled && requested.Enabled)
            level.Clear();
        requested = options;
    }

    void Effect::Capture()
    {
        const auto frame = *black::GameTimer::Frame;
        if (frame == submitted)
            return;
        const auto* display = black::Display::Get();
        if (!display || !display->Camera.Render)
            return;
        const auto camera = scene::Camera::Capture(*display->Camera.Render);
        if (!camera)
            return;
        const auto revision = level.Capture();
        if (!revision)
            return;
        submitted = frame;
        const Marker marker = { revision, *camera, requested };
        host.Direct3D->MarkPass(*this, std::as_bytes(std::span(&marker, 1)));
    }

    void Effect::FrameBegin(runner::render::Backend& backend, const runner::render::FrameInfo& frame)
    {
        if (renderer)
            renderer->Retire(backend.GetFrameIndex(), drawn + 1 != frame.Index);
    }

    void Effect::MarkedPass(runner::render::Backend& backend, const runner::render::PassInfo& pass, std::span<const std::byte> data)
    {
        if (!Available() || drawn == pass.Frame || !pass.BackBuffer || !pass.Depth || data.size() != sizeof(Marker))
            return;
        Marker marker = {};
        std::memcpy(&marker, data.data(), sizeof(marker));
        const auto geometry = level.Get();
        if (!geometry || geometry->Revision != marker.Revision)
            return;
        const auto recording = runner::render::vulkan::Pass::Open(backend, pass);
        if (!recording)
            return;
        drawn = pass.Frame;
        try
        {
            if (!renderer)
                renderer = std::make_unique<Renderer>(*recording, directory);
            renderer->Record(*recording, pass, marker.Camera, marker.Settings, *geometry);
        }
        catch (const std::exception& e)
        {
            failed.store(true, std::memory_order_relaxed);
            foundry::Logger::Error("rt: ray queries unavailable, {}", e.what());
        }
    }
}
