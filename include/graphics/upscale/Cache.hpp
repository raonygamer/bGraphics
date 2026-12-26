#pragma once

#include <foundry/host/nv2a/TextureCache.hpp>
#include <graphics/Export.hpp>
#include <graphics/upscale/Engine.hpp>

/// Player-generated files and GPU inference.
namespace graphics::upscale
{
    /// A BC7 or lossless BGRA8 DDS cache. All file operations run on workers.
    class GRAPHICS_API Cache
    {
    public:
        /// @param root Per-mod cache root.
        /// @param settings Generation recipe.
        Cache(const std::filesystem::path& root, const Options& settings);
        /// @param path Staged or generated file.
        /// @param profile Cache folder name.
        /// @return Whether the DDS matches a possible output of this recipe.
        static bool Validate(const std::filesystem::path& path, std::string_view profile);
        /// @param surface Source texture.
        /// @return True for a complete, compatible DDS mip chain.
        bool Contains(const assets::Surface& surface) const;
        /// @param surface Source texture.
        /// @return Validated replacement pixels, empty on a missing or malformed cache entry.
        std::shared_ptr<const foundry::host::nv2a::TextureImage> Load(const assets::Surface& surface) const;
        /// Builds and publishes the mip chain atomically.
        /// @param surface Disc dimensions and native mip count.
        /// @param pixels Enlarged BGRA base level.
        /// @return True after the complete file was renamed into place.
        bool Write(const assets::Surface& surface, Pixels pixels) const;

        /// @param surface Indexed content.
        /// @return Current on-disk length, or zero when unavailable.
        std::uintmax_t Size(const assets::Surface& surface) const;

    private:
        /// @param surface Indexed content.
        /// @return Its DDS path for this recipe.
        std::filesystem::path File(const assets::Surface& surface) const;
        std::filesystem::path directory; ///< Per-recipe subdirectory.
        Options options;                 ///< Determines output shape.
    };
}
