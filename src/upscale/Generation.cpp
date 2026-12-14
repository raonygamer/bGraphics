#include <graphics/upscale/Generation.hpp>

#include <cstring>

namespace graphics::upscale
{
    Generation::Generation(const runner::Disc& mounted, const assets::Catalog& index) :
        disc(mounted),
        catalog(index)
    {
    }

    std::string Generation::Start(const std::filesystem::path& models, const Options& settings)
    {
        return engine.Open(models, settings);
    }

    std::string Generation::Generate(const assets::Surface& surface, const Cache& cache)
    {
        if (file != surface.File)
        {
            std::vector<std::byte>().swap(bytes);
            bytes = disc.ReadFile(catalog.Path(surface.File));
            file = surface.File;
        }
        const auto decoded = assets::Catalog::Decode(bytes, surface);
        if (decoded.empty())
            return "SOURCE READ FAILED";
        Pixels source;
        source.Resize(surface.Width, surface.Height);
        if (source.Data.size() != decoded.size() * sizeof(std::uint32_t))
            return "BAD SOURCE SIZE";
        std::memcpy(source.Data.data(), decoded.data(), source.Data.size());
        auto result = engine.Enlarge(source, surface);
        if (result.Data.empty())
            return "INFERENCE FAILED";
        if (!cache.Write(surface, std::move(result)))
            return "CHECK DISK SPACE";
        return {};
    }
}
