#include <graphics/TextureSource.hpp>

#include <foundry/Logger.hpp>

#include <algorithm>
#include <format>
#include <stdexcept>
#include <utility>

namespace graphics
{
    TextureSource::TextureSource(const runner::Disc& source, foundry::host::nv2a::TextureCache& destination, const runner::package::Path& package, const std::filesystem::path& data) :
        disc(source),
        gpu(destination),
        models(package / "assets" / "models"),
        root(data / "textures"),
        sets(package / "assets" / "textures")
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
        foundry::Logger::Info("Submitted {} HD images and {} averaged lightmaps", replacements, overrides);
    }

    void TextureSource::Reset()
    {
        ++revision;
        ++epoch;
        available.clear();
        total = 0;
        requests.clear();
        uploads.clear();
        staged = 0;
        status.clear();
        wake.notify_one();
        gpu.Invalidate();
    }

    void TextureSource::Configure(bool baked, bool enhanced, const upscale::Options& settings, bool refresh)
    {
        std::lock_guard lock(mutex);
        const bool changed = options != settings && options.Profile() != settings.Profile();
        options = settings;
        const bool previous = lightmaps.exchange(baked);
        const bool oldHD = hd.exchange(enhanced);
        if (refresh)
            measure = true;
        if (changed || refresh)
            Reset();
        else if (previous != baked || oldHD != enhanced)
        {
            if (task == Task::Idle && ((!indexed && enhanced) || (!baked && !flatReady)))
            {
                ++revision;
                wake.notify_one();
            }
            wake.notify_one();
            gpu.Invalidate();
        }
        if (!worker.joinable())
            worker = std::jthread([this](std::stop_token stop)
            {
                Run(stop);
            });
    }

    void TextureSource::SetUnlit(bool enabled)
    {
        if (unlit.exchange(enabled) == enabled)
            return;
        std::lock_guard lock(mutex);
        if (enabled && !materials.HasMaterials())
        {
            ++revision;
            wake.notify_one();
        }
        gpu.Invalidate();
    }

    void TextureSource::Generate()
    {
        std::lock_guard lock(mutex);
        if (task != Task::Idle)
            return;
        eta.clear();
        task = Task::Generate;
        cancel = false;
        ++revision;
        wake.notify_one();
        status = "STARTING";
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
        status = "DELETING";
    }

    std::string TextureSource::Status() const
    {
        std::lock_guard lock(mutex);
        if (!status.empty())
            return status;
        if (task == Task::Generate)
            return std::format("GENERATING {} OF {}", available.size(), total);
        if (available.empty())
            return "NOT GENERATED";
        if (available.size() < total)
            return std::format("{} OF {} READY", available.size(), total);
        return std::format("GENERATED, {} TEXTURES", total);
    }

    std::string TextureSource::GetGenerationLabel() const
    {
        std::lock_guard lock(mutex);
        if (task != Task::Idle || available.empty())
            return {};
        return available.size() == total ? "DONE" : "CONTINUE";
    }

    bool TextureSource::CanGenerate() const
    {
        std::lock_guard lock(mutex);
        return task == Task::Idle && (!total || available.size() < total);
    }

    bool TextureSource::CanStop() const
    {
        std::lock_guard lock(mutex);
        return task == Task::Generate && !cancel;
    }

    std::string TextureSource::GetETA() const
    {
        std::lock_guard lock(mutex);
        if (task != Task::Generate || cancel)
            return "-";
        return eta.empty() ? "ESTIMATING" : eta;
    }

    float TextureSource::GetProgress() const
    {
        std::lock_guard lock(mutex);
        if (task != Task::Generate)
            return -1.f;
        return total ? static_cast<float>(available.size()) / static_cast<float>(total) : 0.f;
    }

    std::uintmax_t TextureSource::GetCacheBytes() const noexcept
    {
        return diskBytes.load(std::memory_order_relaxed);
    }

    bool TextureSource::IsBusy() const
    {
        std::lock_guard lock(mutex);
        return task != Task::Idle;
    }

    foundry::host::nv2a::TextureChoice TextureSource::Resolve(std::uint32_t format, std::uint64_t hash, std::uint64_t current) noexcept
    {
        if (!indexed)
            return {};
        const auto* surface = catalog.Find(hash);
        if (!surface || !surface->Matches(format))
            return {};
        if (!lightmaps && surface->Roles == assets::Lightmap)
        {
            if (!flatReady)
                return {};
            if (current == 1)
                return { current, {} };
            const auto flat = std::as_const(lighting).find(hash);
            if (flat == lighting.end())
                return {};
            ++overrides;
            return { 1, flat->second };
        }
        // Never an epoch, which counts up from two.
        constexpr std::uint64_t UnlitID = ~std::uint64_t{ 0 };
        if (unlit)
            if (const auto* set = materials.Find(hash))
                return current == UnlitID ? foundry::host::nv2a::TextureChoice{ current, {} } : foundry::host::nv2a::TextureChoice{ UnlitID, set->Colour };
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
