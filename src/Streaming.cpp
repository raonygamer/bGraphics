#include <graphics/TextureSource.hpp>
#include <graphics/upscale/Generation.hpp>

#include <foundry/Logger.hpp>
#include <foundry/mods/GenerationTime.hpp>

#include <algorithm>
#include <chrono>
#include <utility>

namespace graphics
{
    void TextureSource::Flatten(std::stop_token stop)
    {
        std::size_t file = catalog.Entries().size();
        std::vector<std::byte> bytes;
        for (const auto& surface : catalog.Entries())
        {
            if (stop.stop_requested())
                return;
            if (surface.Roles != assets::Lightmap)
                continue;
            if (bytes.empty() || file != surface.File)
            {
                file = surface.File;
                bytes = disc.ReadFile(catalog.Path(file));
            }
            const auto mean = assets::Catalog::AverageLighting(assets::Catalog::Decode(bytes, surface));
            if (!mean)
                continue;
            constexpr unsigned Side = 4;
            foundry::host::nv2a::TextureImage image = { { Side, Side }, 1, std::vector<std::uint32_t>(Side * Side, mean) };
            lighting.emplace(surface.Hash, std::make_shared<foundry::host::nv2a::TextureImage>(std::move(image)));
        }
        flatReady = true;
        gpu.Invalidate();
        foundry::Logger::Info("Averaged {} baked lighting atlases", lighting.size());
    }

    void TextureSource::Measure(std::stop_token stop)
    {
        std::error_code scanError;
        std::uintmax_t used = 0;
        for (std::filesystem::recursive_directory_iterator it(root, scanError), end; !scanError && it != end; it.increment(scanError))
        {
            if (stop.stop_requested())
                return;
            if (it->path().extension() == ".dds")
            {
                const auto bytes = it->file_size(scanError);
                if (!scanError)
                    used += bytes;
            }
        }
        diskBytes = used;
    }

    void TextureSource::Run(std::stop_token stop)
    {
        std::uint64_t version = 0;
        while (!stop.stop_requested())
        {
            std::unique_lock lock(mutex);
            wake.wait(lock, stop, [&]
            {
                return version != revision;
            });
            if (stop.stop_requested())
                return;
            version = revision;
            const bool recount = std::exchange(measure, false);
            const auto recipe = options;
            const bool clear = task == Task::Clear;
            const bool generate = task == Task::Generate;
            lock.unlock();
            try
            {
                if (clear)
                {
                    std::error_code error;
                    std::filesystem::remove_all(root, error);
                    lock.lock();
                    task = Task::Idle;
                    if (error)
                    {
                        ++revision;
                        foundry::Logger::Warn("Cache deletion failed: {}", error.message());
                    }
                    else
                        diskBytes = 0;
                    status = error ? "CLEAR FAILED" : "";
                    if (!lightmaps && !flatReady)
                        ++revision;
                    continue;
                }
                if (recount)
                    Measure(stop);
                if (!generate && lightmaps && !diskBytes && !unlit)
                    continue;
                if (!indexed)
                {
                    {
                        std::lock_guard guard(mutex);
                        if (version != revision)
                            continue;
                        status = "READING THE DISC";
                    }
                    if (!catalog.Scan(disc, stop))
                        throw std::runtime_error("DISC INDEX FAILED");
                    indexed = true;
                    gpu.Invalidate();
                    foundry::Logger::Info("Indexed {} distinct disc textures", catalog.Entries().size());
                }
                if (unlit && !materials.HasMaterials())
                {
                    materials.Load(sets, catalog, stop);
                    gpu.Invalidate();
                }
                Serve(stop, version, recipe);
            }
            catch (const std::exception& error)
            {
                foundry::Logger::Warn("Texture worker: {}", error.what());
                std::lock_guard guard(mutex);
                if (version == revision)
                {
                    task = Task::Idle;
                    status = "TEXTURE ERROR";
                }
            }
        }
    }

    void TextureSource::Read(const upscale::Cache& cache, std::uint64_t hash, std::uint64_t version)
    {
        const auto* surface = catalog.Find(hash);
        auto image = surface ? cache.Load(*surface) : nullptr;
        std::lock_guard lock(mutex);
        if (version != revision)
            return;
        requests.pop_front();
        if (image)
        {
            // Leave space for one largest image even if it alone exceeds the staging budget.
            constexpr std::size_t MaxPixels = 64 * 1024 * 1024 / sizeof(std::uint32_t);
            while (!uploads.empty() && (staged + image->Pixels.size() > MaxPixels || uploads.size() >= 32))
            {
                staged -= uploads.front().Image->Pixels.size();
                uploads.pop_front();
            }
            staged += image->Pixels.size();
            uploads.push_back({ hash, std::move(image) });
        }
        else
        {
            available.erase(hash);
        }
        gpu.Invalidate();
    }

    void TextureSource::Serve(std::stop_token stop, std::uint64_t version, const upscale::Options& settings)
    {
        using Clock = std::chrono::steady_clock;
        const upscale::Cache cache(root, settings);
        std::unordered_set<std::uint64_t> files;
        foundry::mods::GenerationTime estimate;
        double remaining = 0;
        std::size_t eligible = 0;
        const auto entries = catalog.Entries();
        for (const auto& entry : entries)
        {
            if (stop.stop_requested())
                return;
            if (!entry.Eligible())
                continue;
            ++eligible;
            if (cache.Contains(entry))
                files.insert(entry.Hash);
            else
                remaining += upscale::Engine::InputPixels(entry);
        }
        foundry::Logger::Info("{} / {} textures cached for {}", files.size(), eligible, settings.Profile());
        std::unique_ptr<upscale::Generation> job;
        std::size_t cursor = 0;
        auto next = Clock::now();
        std::size_t reads = 0;
        std::unique_lock lock(mutex);
        if (version != revision)
            return;
        available = std::move(files);
        total = eligible;
        status.clear();
        gpu.Invalidate();
        while (!stop.stop_requested() && version == revision)
        {
            const auto pending = [&]
            {
                return version != revision || !requests.empty() || cancel || (!lightmaps && !flatReady);
            };
            if (task == Task::Idle)
                wake.wait(lock, stop, pending);
            else
                wake.wait_until(lock, stop, next, pending);
            if (stop.stop_requested() || version != revision)
                break;
            if (!lightmaps && !flatReady)
            {
                lock.unlock();
                Flatten(stop);
                lock.lock();
                continue;
            }
            if (cancel || (available.size() == eligible && task == Task::Generate))
            {
                cancel = false;
                status.clear();
                task = Task::Idle;
                const auto count = available.size();
                lock.unlock();
                job.reset();
                foundry::Logger::Info("Generation stopped with {} / {} cached", count, eligible);
                lock.lock();
                continue;
            }
            // Even at zero rest, read visible textures between inferences. Bound the burst
            // so that a level transition cannot starve generation.
            if (!requests.empty() && (task == Task::Idle || reads < 8 || Clock::now() < next))
            {
                ++reads;
                const auto hash = requests.front();
                lock.unlock();
                Read(cache, hash, version);
                lock.lock();
                continue;
            }
            if (task != Task::Generate)
                continue;
            while (cursor < entries.size() && (!entries[cursor].Eligible() || available.contains(entries[cursor].Hash))) ++cursor;
            if (cursor == entries.size())
            {
                task = Task::Idle;
                lock.unlock();
                job.reset();
                lock.lock();
                continue;
            }
            reads = 0;
            const auto& entry = entries[cursor++];
            lock.unlock();
            std::string error;
            if (!job)
            {
                job = std::make_unique<upscale::Generation>(disc, catalog);
                error = job->Start(models, settings);
            }
            const auto previous = cache.Size(entry);
            const auto start = Clock::now();
            if (error.empty() && !stop.stop_requested())
                error = job->Generate(entry, cache);
            const auto end = Clock::now();
            next = end;
            if (settings.Background)
                next += std::min<Clock::duration>(end - start, std::chrono::seconds(2)) * settings.Rest / 100;
            if (error.empty())
            {
                const auto bytes = diskBytes.load();
                diskBytes = bytes - std::min(previous, bytes) + cache.Size(entry);
            }
            if (stop.stop_requested())
                return;
            if (!error.empty())
            {
                foundry::Logger::Warn("Generation stopped on {}: {}", catalog.Path(entry.File), error);
                job.reset();
            }
            std::string label;
            if (error.empty())
            {
                const auto pixels = upscale::Engine::InputPixels(entry);
                remaining -= pixels;
                estimate.Record(pixels, end);
                label = estimate.Estimate(remaining);
            }
            lock.lock();
            if (version != revision)
                break;
            if (!error.empty())
            {
                task = Task::Idle;
                status = error;
                cancel = false;
                continue;
            }
            eta = std::move(label);
            available.insert(entry.Hash);
            gpu.Invalidate();
        }
    }
}
