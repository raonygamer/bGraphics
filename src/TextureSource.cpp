#include <graphics/TextureSource.hpp>

#include <foundry/Logger.hpp>

#include <algorithm>
#include <format>
#include <stdexcept>

namespace graphics
{
    TextureSource::TextureSource(const runner::Disc& source, runner::nv2a::TextureCache& destination, const std::filesystem::path& package, const std::filesystem::path& data) :
        disc(source),
        gpu(destination),
        models(package / "assets" / "models"),
        root(data / "textures"),
        // The lit material uses packed light coefficients, including alpha.
        // Zero chroma and quarter-scale intensity keep the diffuse texture visible.
        neutral(std::make_shared<runner::nv2a::TextureImage>(runner::nv2a::TextureImage{ { 1, 1 }, 1, { 0x40000000u } }))
    {
        if (data.empty() || !gpu.AddProvider(*this))
            throw std::runtime_error("Texture provider unavailable");
    }

    TextureSource::~TextureSource()
    {
        gpu.RemoveProvider(*this);
        if (worker.joinable())
        {
            worker.request_stop();
            worker.join();
        }
        foundry::Logger::Info("Submitted {} HD images and {} neutral lightmaps", replacements, overrides);
    }

    void TextureSource::Reset()
    {
        ++revision;
        ++epoch;
        available.clear();
        requests.clear();
        uploads.clear();
        staged = 0;
        status.clear();
        wake.notify_one();
        gpu.Invalidate();
    }

    void TextureSource::Configure(bool baked, bool enhanced, const upscale::Options& settings)
    {
        std::lock_guard lock(mutex);
        const bool changed = options != settings && options.Profile() != settings.Profile();
        options = settings;
        const bool previous = lightmaps.exchange(baked);
        const bool oldHD = hd.exchange(enhanced);
        if (changed)
            Reset();
        else if (previous != baked || oldHD != enhanced)
        {
            if (task == Task::Idle && !indexed && (!baked || enhanced))
            {
                ++revision;
                wake.notify_one();
            }
            gpu.Invalidate();
        }
        if (!worker.joinable())
            worker = std::jthread([this](std::stop_token stop)
            {
                Run(stop);
            });
    }

    void TextureSource::Generate()
    {
        std::lock_guard lock(mutex);
        if (task != Task::Idle)
            return;
        task = Task::Generate;
        cancel = false;
        ++revision;
        wake.notify_one();
        status = "PREPARING";
    }

    void TextureSource::Stop()
    {
        std::lock_guard lock(mutex);
        if (task != Task::Generate)
            return;
        cancel = true;
        status = "STOPPING";
        wake.notify_one();
    }

    void TextureSource::Clear()
    {
        std::lock_guard lock(mutex);
        if (task != Task::Idle)
            return;
        task = Task::Clear;
        Reset();
        status = "CLEARING";
    }

    std::string TextureSource::Status() const
    {
        std::lock_guard lock(mutex);
        if (!status.empty())
            return status;
        if (total == 0)
            return "NO CACHE";
        return std::format("{} / {} {}", available.size(), total, task == Task::Generate ? "GENERATING" : "CACHED");
    }

    bool TextureSource::IsBusy() const
    {
        std::lock_guard lock(mutex);
        return task != Task::Idle;
    }

    runner::nv2a::TextureChoice TextureSource::Resolve(std::uint32_t format, std::uint64_t hash, std::uint64_t current) noexcept
    {
        if (!indexed)
            return {};
        const auto* surface = catalog.Find(hash);
        if (!surface || !surface->Matches(format))
            return {};
        if (!lightmaps && surface->Roles == assets::Lightmap)
        {
            if (current != 1)
                ++overrides;
            return { 1, neutral };
        }
        if (!hd || !surface->Eligible())
            return {};
        std::unique_lock lock(mutex, std::try_to_lock);
        if (!lock)
        {
            gpu.Invalidate();
            return { current, {} };
        }
        if (current == epoch)
            return { current, {} };
        if (!available.contains(hash))
            return {};
        const auto it = std::ranges::find(uploads, hash, &Upload::Hash);
        if (it != uploads.end())
        {
            auto image = std::move(it->Image);
            staged -= image->Pixels.size();
            uploads.erase(it);
            ++replacements;
            return { epoch, std::move(image) };
        }
        constexpr std::size_t ReadLimit = 64;
        if (requests.size() < ReadLimit && std::ranges::find(requests, hash) == requests.end())
        {
            try
            {
                requests.push_back(hash);
                wake.notify_one();
            }
            catch (const std::bad_alloc&)
            {
                return {};
            }
        }
        return {};
    }
}
