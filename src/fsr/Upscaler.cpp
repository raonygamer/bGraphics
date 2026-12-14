#include <algorithm>
#include <foundry/Logger.hpp>
#include <graphics/fsr/Reconstruction.hpp>
#include <graphics/fsr/Upscaler.hpp>
#ifdef _WIN32
#include <graphics/fsr/windows/SuperResolution.hpp>
#endif

namespace graphics::fsr
{
    Upscaler::Upscaler(const gpu::Pass& pass, const std::filesystem::path& directory) :
        device(pass),
        programs(device, directory, pass.SlotCount),
        motion(device, pass.SlotCount, directory),
        frames(pass.SlotCount)
    {
    }

    Upscaler::~Upscaler()
    {
        vkDeviceWaitIdle(device.Handle);
    }

    void Upscaler::Retire(std::uint64_t slot, bool idle)
    {
        frames.at(slot % frames.size()) = {};
        captured = {};
        motion.Retire(slot, idle);
        if (idle)
        {
            world.reset();
            history.reset();
        }
    }

    void Upscaler::Capture(const gpu::Pass& pass, const runner::render::PassInfo& info, const scene::Camera& view, Options options)
    {
        const auto size = info.Size;
        if (!world || world->Size != size)
        {
            auto next = std::make_shared<Snapshot>();
            next->Size = size;
            next->World.Create(device, { size.Width, size.Height }, VK_FORMAT_R32_SFLOAT);
            const VkImageMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = next->World.Handle, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
            vkCmdPipelineBarrier(pass.Commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
            world = std::move(next);
        }
        else
            gpu::Synchronize(pass.Commands);
        frames.at(pass.Slot).Depth = world;
        programs.Begin(pass);
        programs.Run(pass, "Keep", { (size.Width + 7) / 8, (size.Height + 7) / 8 }, { { 8, pass.Depth.View, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }, { 37, world->World.View } }, {});
        camera = view;
        selected = options;
        captured = info;
    }

    bool Upscaler::Resolve(runner::render::Backend& backend, const runner::render::SceneInfo& scene, const runner::render::PassInfo& target, [[maybe_unused]] Provider* provider, scene::Poses& poses)
    {
        if (!captured.Depth || captured.Frame != scene.Frame || captured.Size != scene.Size || captured.Color != scene.Source || !scene.Sample.Resolve)
            return false;
        const auto raster = gpu::Pass::Open(backend, captured);
        const auto output = gpu::Pass::Open(backend, target);
        if (!raster || !output)
            return false;
        const auto source = output->Read(scene.Source);
        if (!source.View)
            return false;
        const VkExtent2D input = { scene.Size.Width, scene.Size.Height };
        const VkExtent2D size = { target.Size.Width, target.Size.Height };
        if (input.width > size.width || input.height > size.height || std::max(input.width, input.height) < 64)
            return false;
        if (!history || !history->Fits(input, size, selected.Major))
        {
            history = std::make_shared<History>(device, output->Commands, input, size, selected.Major);
            foundry::Logger::Info("fsr: FSR {} {}x{} to {}x{}", selected.Major, input.width, input.height, size.width, size.height);
        }
        frames.at(output->Slot).Signals = history;
        auto& h = *history;
        const auto now = History::Clock::now();
        const auto dt = std::chrono::duration<float>(now - h.Time).count();
        const bool reset = h.Last == UINT64_MAX || h.Last + 1 != scene.Frame || dt > 0.25f || h.Previous.Depth != camera.Depth;
        h.Prepare(output->Commands, reset);
        const Reconstruction frame = { programs, *output, h, source.View, camera, { scene.Sample.X, scene.Sample.Y }, reset ? 1.f / 60.f : dt, selected.Sharpness };
        frame.Motion(world->World.View, raster->Depth.View);
        motion.Record(frame, scene.Frame, raster->Depth.View, poses, reset);
#ifdef _WIN32
        if (h.Major == 4)
        {
            if (!provider || !provider->HasUpscaler())
                return false;
            try
            {
                if (!h.Context)
                    h.Context = std::make_shared<SuperResolution>(*provider, input, size);
                h.Context->Run(frame, source, reset);
            }
            catch (const std::exception& error)
            {
                provider->Disable(error.what());
                return false;
            }
            programs.Present(*output, "Picture", h.Picture.View);
        }
        else
#endif
            frame.Run();
        h.Time = now;
        h.Delta = frame.Delta;
        h.Cut = reset;
        h.Last = scene.Frame;
        h.Previous = camera;
        h.Jitter = frame.Jitter;
        ++h.Age;
        return true;
    }
}
