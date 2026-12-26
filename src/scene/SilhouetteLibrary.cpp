#include <graphics/scene/SilhouetteLibrary.hpp>

#include <algorithm>
#include <foundry/Logger.hpp>

namespace graphics::scene
{
    SilhouetteLibrary::SilhouetteLibrary(const runner::package::Path& directory)
    {
        for (const auto& file : directory.GetChildren())
        {
            if (file.GetName().extension() != ".bin")
                continue;
            if (auto mesh = Silhouette::Load(file))
                entries.push_back(std::move(*mesh));
            else
                foundry::Logger::Warn("scene: silhouette {}: load failed", file.GetName().string());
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
