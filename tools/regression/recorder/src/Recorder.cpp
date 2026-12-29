#include <recorder/Recorder.hpp>

#include <foundry/black/Camera.hpp>
#include <foundry/black/Display.hpp>
#include <foundry/black/Game.hpp>
#include <foundry/black/Random.hpp>
#include <foundry/black/Weapon.hpp>
#include <foundry/fixes/FrameClock.hpp>
#include <foundry/game/CodeSearch.hpp>
#include <foundry/game/CodeSite.hpp>
#include <foundry/host/d3d/Direct3D.hpp>
#include <foundry/host/nv2a/GPUThread.hpp>
#include <foundry/host/render/Backend.hpp>
#include <foundry/host/render/Renderer.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <stdexcept>
#include <utility>

namespace recorder
{
    namespace
    {
        using foundry::debug::http::Command;
        using foundry::debug::http::JSON;
        using foundry::debug::http::ModCommand;

        constexpr float TickSeconds = 1.f / 60.f; ///< World time of a tick.

        /// Return of the clock's update, one instruction past the runtime's own site.
        ///
        /// @note At 0xBE48B ECX still holds the clock: it is the function's `this` and nothing after the last call writes it.
        constexpr foundry::game::CodeSite ClockUpdated[] = { { 0x000BE48B, "C3 CC CC CC CC 8A 41 28 84 C0 74" } };

        /// @param value JSON number.
        /// @return Finite float.
        float Scalar(const JSON& value)
        {
            const auto number = value.get<float>();
            if (!std::isfinite(number))
                throw std::invalid_argument("number");
            return number;
        }

        /// @param command Request.
        /// @return Its track, with defaults for omitted counts.
        Track ReadTrack(const Command& command)
        {
            const auto count = [&](const char* key, std::uint32_t fallback)
            {
                return command.Arguments.contains(key) ? command.Number(key) : fallback;
            };
            Track track;
            track.Lead = count("lead", track.Lead);
            track.Fire = count("fire", track.Fire);
            track.Settle = count("settle", track.Settle);
            track.Steps = count("steps", track.Steps);
            track.Hold = count("hold", track.Hold);
            track.Average = count("average", track.Average);
            for (const auto& key : command.Arguments.at("keys"))
                track.Keys.push_back({ { Scalar(key.at(0)), Scalar(key.at(1)), Scalar(key.at(2)) }, Scalar(key.at(3)), Scalar(key.at(4)) });
            if (!track.IsValid())
                throw std::invalid_argument("track");
            return track;
        }
    }

    Recorder::Recorder(const foundry::ModContext& context) :
        host(context.Host),
        directory(context.DataDirectory / "recordings")
    {
        const bool present = black::World::Current && black::GameTimer::Frame && black::Random::Particles && black::Random::Weapons && black::WeaponInstance::UpdateFire && black::Display::Current && black::GameCamera::Update && black::DrawList::Draw && foundry::game::Present(foundry::game::CodeSearch(*host.Runner.Machine), "recorder", ClockUpdated);
        if (!present || host.Renderer->GetCapabilities().Backend != foundry::host::render::BackendKind::Vulkan)
            throw std::runtime_error("needs Vulkan and the game's clock, camera and weapons");
        std::filesystem::create_directories(directory);
        context.Hooks.HookInstruction(ClockUpdated[0].Address, [this](bjit::hook::InstructionContext& cpu)
        {
            Tick(*bjit::guest::ToPointer<black::GameTimer>(cpu.GetRegister(bjit::guest::Register::ECX)));
        });
        context.Hooks.HookFunction(black::WeaponInstance::UpdateFire, [this](auto& original, foundry::GPointer<black::WeaponInstance> weapon, std::uint32_t trigger, auto... rest)
        {
            original(weapon, PullTrigger(*weapon, trigger), rest...);
        });
        context.Hooks.HookFunction(black::GameCamera::Update, [this](auto& original, foundry::GPointer<black::GameCamera> camera)
        {
            original(camera);
            PinCamera(*camera);
        });
        context.Hooks.HookFunction(black::DrawList::Draw, [this](auto& original, foundry::GPointer<black::DrawList> list)
        {
            if (playback && list.Get() == black::Display::Get()->SceneLists.data())
                MarkFrame();
            original(list);
        });
        play.emplace(context.ID, "play", ModCommand::Effect::Change, "Records `name` in the stage started next, whose world then takes a sixtieth of a second a frame with the same random numbers every time. Replaces any recording before it. `lead` ticks in, shows `steps` pictures along `keys`, each [x, y, z, heading, pitch], for `hold` frames each and averages the last `average`. Holds the trigger for the last `fire` ticks of the lead and the world still for `settle` frames after it.", [this](const Command& command)
        {
            return Play(command);
        });
        status.emplace(context.ID, "status", ModCommand::Effect::Read, "Returns the latest recording's file, its pictures so far and the frame since the stage began.", [this](const Command&)
        {
            return Describe();
        });
        host.Renderer->AddObserver(*this);
    }

    Recorder::~Recorder()
    {
        play.reset();
        status.reset();
        Stop();
        if (host.GPUThread)
            host.GPUThread->Finish();
        host.Renderer->RemoveObserver(*this);
    }

    void Recorder::Tick(const black::GameTimer& timer)
    {
        const auto* world = black::World::Get();
        if (!playback || !world || &timer != &world->Timer || playback->TitleFrame == *black::GameTimer::Frame)
            return;
        playback->TitleFrame = *black::GameTimer::Frame;
        if (playback->Index)
            ++*playback->Index;
        else
        {
            if (playback->Elapsed)
            {
                const float before = std::exchange(*playback->Elapsed, timer.Time > 0 ? timer.Time : std::numeric_limits<float>::infinity());
                if (!(timer.Time > 0 && timer.Time < before))
                    return;
                playback->Elapsed.reset();
            }
            // Streaming takes a different number of frames on a cold start
            // and a restart. Advancing either clock here shifts the particle
            // emissions across the otherwise identical per-tick seeds.
            if (world->LoadState != black::UnitSlot::Ready)
            {
                foundry::fixes::FrameClock::SetStep(0.f);
                return;
            }
            playback->Index = 0;
        }
        const auto count = playback->Path.GetFrameCount();
        if (*playback->Index == count)
        {
            Stop();
            return;
        }
        // The clock has measured this frame already. A choice made now counts from the next.
        const bool advance = *playback->Index + 1 == count || playback->Path.GetFrame(*playback->Index + 1).Advance;
        foundry::fixes::FrameClock::SetStep(advance ? TickSeconds : 0.f);
        // Every frame that shows a tick draws the same numbers, and no draw of one tick shifts those of the next.
        const std::uint32_t seed = (playback->GetFrame().Tick + 1) * 0x9E3779B9u;
        black::Random::Particles->Seed(seed);
        black::Random::Weapons->Seed(seed);
    }

    void Recorder::Stop()
    {
        playback.reset();
        foundry::fixes::FrameClock::SetStep({});
    }

    std::uint32_t Recorder::PullTrigger(const black::WeaponInstance& weapon, std::uint32_t trigger) const
    {
        const auto* world = black::World::Get();
        const bool held = playback && playback->Index && world && weapon.Owner.Get() == &world->Local;
        return held ? playback->GetFrame().Fire : trigger;
    }

    void Recorder::PinCamera(black::GameCamera& camera)
    {
        const auto shown = playback ? playback->GetFrame() : Track::Frame();
        auto* display = shown.Aim ? black::Display::Get() : nullptr;
        auto* frame = display && &camera == &display->Camera ? camera.GetFrame() : nullptr;
        if (!frame)
            return;
        const auto pose = playback->Path.GetPose(shown.Step);
        auto& local = frame->Local;
        const float sinYaw = std::sin(pose.Heading);
        const float cosYaw = std::cos(pose.Heading);
        const float sinPitch = std::sin(pose.Pitch);
        const float cosPitch = std::cos(pose.Pitch);
        // Keep the handedness the game gives its axes.
        const auto& right = local.Right.Direction;
        const auto& forward = local.Forward.Direction;
        const float hand = forward[2] * right[0] - forward[0] * right[2] < 0 ? -1.f : 1.f;
        const float up = local.Up.Direction[1] < 0 ? -1.f : 1.f;
        local.Right.Direction = { hand * cosYaw, 0, -hand * sinYaw };
        local.Up.Direction = { -up * sinPitch * sinYaw, up * cosPitch, -up * sinPitch * cosYaw };
        local.Forward.Direction = { cosPitch * sinYaw, sinPitch, cosPitch * cosYaw };
        local.Position.Direction = pose.Position;
        frame->World.Right.Direction = local.Right.Direction;
        frame->World.Up.Direction = local.Up.Direction;
        frame->World.Forward.Direction = local.Forward.Direction;
        frame->World.Position.Direction = local.Position.Direction;
    }

    void Recorder::MarkFrame()
    {
        const auto frame = playback->GetFrame();
        if (!frame.Record || playback->Marked == playback->Index)
            return;
        playback->Marked = playback->Index;
        const Mark mark = { recording, frame.Last };
        host.Direct3D->MarkPass(*this, std::as_bytes(std::span(&mark, 1)));
    }

    JSON Recorder::Play(const Command& command)
    {
        const auto name = command.Arguments.at("name").get<std::string>();
        if (name.empty() || !std::ranges::all_of(name, [](char c)
        {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        }))
            throw std::invalid_argument("name");
        auto track = ReadTrack(command);
        std::shared_ptr<FrameWriter> finished;
        {
            const std::scoped_lock guard(lock);
            finished = std::move(writer);
            path = directory / (name + ".rgb");
            expected = track.Steps;
            error.clear();
            ++recording;
        }
        playback.emplace().Path = std::move(track);
        if (const auto* world = black::World::Get())
            playback->Elapsed = world->Timer.Time;
        foundry::fixes::FrameClock::SetStep(TickSeconds);
        foundry::Logger::Info("recording: {}, lead {}, fire {}, settle {}, {} steps, hold {}, average {}", name, playback->Path.Lead, playback->Path.Fire, playback->Path.Settle, playback->Path.Steps, playback->Path.Hold, playback->Path.Average);
        return { { "ok", true } };
    }

    JSON Recorder::Describe() const
    {
        const std::scoped_lock guard(lock);
        if (!recording)
            return { { "state", "idle" } };
        JSON result = { { "state", "recording" }, { "file", path.string() }, { "expected", expected }, { "written", 0 } };
        if (playback && playback->Index)
            result["frame"] = *playback->Index;
        auto failure = error;
        if (writer)
        {
            const auto& format = writer->GetFormat();
            const auto written = writer->GetWritten();
            result["written"] = written;
            result["width"] = format.Width;
            result["height"] = format.Height;
            if (failure.empty())
                failure = writer->GetError();
            if (written == expected)
                result["state"] = "done";
        }
        if (!failure.empty())
        {
            result["state"] = "failed";
            result["reason"] = failure;
        }
        return result;
    }

    void Recorder::Fail(std::string reason)
    {
        foundry::Logger::Warn("recording: {}", reason);
        const std::scoped_lock guard(lock);
        if (error.empty())
            error = std::move(reason);
    }

    void Recorder::MarkedPass(foundry::host::render::Backend&, const foundry::host::render::PassInfo& pass, std::span<const std::byte> data)
    {
        Mark mark;
        if (data.size() != sizeof(mark))
            return;
        std::memcpy(&mark, data.data(), sizeof(mark));
        pending = { pass.Frame, mark };
    }

    void Recorder::Present(foundry::host::render::Backend& backend, const foundry::host::render::PresentInfo& frame)
    {
        const auto marked = std::exchange(pending, std::nullopt);
        if (!marked || marked->first != frame.Frame)
            return;
        try
        {
            const auto pass = graphics::gpu::Pass::Inspect(backend, frame);
            if (!pass)
                throw std::runtime_error("presented image unavailable");
            const bool blue = pass->Colour.Format == VK_FORMAT_B8G8R8A8_UNORM;
            if (!blue && pass->Colour.Format != VK_FORMAT_R8G8B8A8_UNORM)
                throw std::runtime_error(std::format("presented format {} unsupported", int(pass->Colour.Format)));
            std::shared_ptr<FrameWriter> target;
            {
                const std::scoped_lock guard(lock);
                if (marked->second.Recording != recording || !error.empty())
                    return;
                const FrameWriter::Format format = { frame.Size.Width, frame.Size.Height, blue };
                if (!writer)
                    writer = std::make_shared<FrameWriter>(path, format);
                if (writer->GetFormat() != format)
                    throw std::runtime_error("picture size changed");
                target = writer;
            }
            auto texels = target->Take(*pass);
            if (!texels)
                return;
            const VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            VkImageMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = pass->Colour.Image, .subresourceRange = range };
            vkCmdPipelineBarrier(pass->Commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
            const VkBufferImageCopy region = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { frame.Size.Width, frame.Size.Height, 1 } };
            vkCmdCopyImageToBuffer(pass->Commands, pass->Colour.Image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, texels->Handle, 1, &region);
            barrier.srcAccessMask = 0;
            barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            std::swap(barrier.oldLayout, barrier.newLayout);
            const VkBufferMemoryBarrier shared = { .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .buffer = texels->Handle, .size = VK_WHOLE_SIZE };
            vkCmdPipelineBarrier(pass->Commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &shared, 1, &barrier);
            copies.push_back({ marked->second.Recording, backend.GetFrameIndex(), pass->SlotCount, marked->second.Last != 0, std::move(texels) });
        }
        catch (const std::exception& failure)
        {
            Fail(failure.what());
        }
    }

    void Recorder::FrameBegin(foundry::host::render::Backend& backend, const foundry::host::render::FrameInfo&)
    {
        // A frame's slot has returned from the device once as many frames have begun after it.
        while (!copies.empty() && backend.GetFrameIndex() >= copies.front().Frame + copies.front().Slots)
        {
            auto copy = std::move(copies.front());
            copies.pop_front();
            const std::scoped_lock guard(lock);
            // A failed request may have been replaced while its last copies were in flight.
            if (copy.Recording == recording && writer)
                writer->Submit(std::move(copy.Texels), copy.Last);
        }
    }
}
