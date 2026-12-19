#include <recorder/FrameWriter.hpp>

#include <format>
#include <stdexcept>
#include <utility>

namespace recorder
{
    namespace
    {
        constexpr std::uint32_t Queued = 8; ///< Buffers beyond those the device holds, about 66 MB at 1080p.
    }

    FrameWriter::FrameWriter(const std::filesystem::path& path, const Format& frame) :
        format(frame),
        file(path, std::ios::binary | std::ios::trunc),
        sum(std::size_t(frame.Width) * frame.Height * 3),
        picture(sum.size())
    {
        if (!file)
            throw std::runtime_error(std::format("cannot write {}", path.string()));
        worker = std::jthread([this]
        {
            Run();
        });
    }

    FrameWriter::~FrameWriter()
    {
        {
            const std::scoped_lock guard(lock);
            stopping = true;
        }
        changed.notify_all();
    }

    std::unique_ptr<graphics::gpu::Buffer> FrameWriter::Take(const graphics::gpu::Pass& pass)
    {
        std::unique_lock guard(lock);
        if (idle.empty() && allocated < pass.SlotCount + Queued)
        {
            ++allocated;
            guard.unlock();
            auto buffer = std::make_unique<graphics::gpu::Buffer>();
            buffer->Create(graphics::gpu::Device(pass), format.GetSize(), VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, nullptr, {}, VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
            return buffer;
        }
        // The device holds at most SlotCount buffers, so the thread always has one to return.
        changed.wait(guard, [this]
        {
            return !idle.empty() || !error.empty();
        });
        if (!error.empty())
            return nullptr;
        auto buffer = std::move(idle.back());
        idle.pop_back();
        return buffer;
    }

    void FrameWriter::Submit(std::unique_ptr<graphics::gpu::Buffer> texels, bool last)
    {
        {
            const std::scoped_lock guard(lock);
            jobs.push_back({ std::move(texels), last });
        }
        changed.notify_all();
    }

    std::uint32_t FrameWriter::GetWritten() const
    {
        const std::scoped_lock guard(lock);
        return written;
    }

    std::string FrameWriter::GetError() const
    {
        const std::scoped_lock guard(lock);
        return error;
    }

    void FrameWriter::Run()
    {
        std::unique_lock guard(lock);
        while (true)
        {
            changed.wait(guard, [this]
            {
                return stopping || !jobs.empty();
            });
            if (jobs.empty())
                return;
            auto job = std::move(jobs.front());
            jobs.pop_front();
            guard.unlock();
            Add(static_cast<const std::uint8_t*>(job.Texels->Mapping));
            if (job.Last)
                Write();
            guard.lock();
            idle.push_back(std::move(job.Texels));
            if (job.Last && file)
                ++written;
            if (!file && error.empty())
                error = "cannot write frames, check the free space";
            changed.notify_all();
        }
    }

    void FrameWriter::Add(const std::uint8_t* texels)
    {
        const std::size_t red = format.BlueFirst ? 2 : 0;
        const auto count = std::size_t(format.Width) * format.Height;
        for (std::size_t i = 0; i < count; ++i)
        {
            sum[i * 3] += texels[i * 4 + red];
            sum[i * 3 + 1] += texels[i * 4 + 1];
            sum[i * 3 + 2] += texels[i * 4 + 2 - red];
        }
        ++summed;
    }

    void FrameWriter::Write()
    {
        for (std::size_t i = 0; i < sum.size(); ++i)
        {
            picture[i] = std::uint8_t((sum[i] + summed / 2) / summed);
            sum[i] = 0;
        }
        summed = 0;
        file.write(reinterpret_cast<const char*>(picture.data()), std::streamsize(picture.size()));
        file.flush();
    }
}
