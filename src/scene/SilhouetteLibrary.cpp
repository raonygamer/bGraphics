#include <graphics/scene/SilhouetteLibrary.hpp>

#include <algorithm>
#include <foundry/Logger.hpp>

namespace graphics::scene
{
    SilhouetteLibrary::SilhouetteLibrary(const std::filesystem::path& directory)
    {
        std::error_code error;
        for (const auto& file : std::filesystem::directory_iterator(directory, error))
        {
            if (file.path().extension() != ".bin")
                continue;
            if (auto mesh = Silhouette::Load(file.path()))
                entries.push_back(std::move(*mesh));
            else
                foundry::Logger::Warn("scene: silhouette {}: load failed", file.path().filename().string());
        }
    }

    Silhouette* SilhouetteLibrary::Find(std::span<const std::byte> opacity, std::uint32_t width, std::uint32_t height)
    {
        const auto sized = [&](const Silhouette& mesh)
        {
            return mesh.GetIdentity().Width == width && mesh.GetIdentity().Height == height;
        };
        if (std::ranges::none_of(entries, sized))
            return nullptr;
        const auto found = std::ranges::find(entries, Silhouette::Identity::Get(opacity, width, height), &Silhouette::GetIdentity);
        return found == entries.end() ? nullptr : &*found;
    }
}
