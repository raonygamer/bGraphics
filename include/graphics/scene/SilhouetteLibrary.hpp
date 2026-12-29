#pragma once

#include <graphics/Export.hpp>

#include <runner/package/Path.hpp>

#include <graphics/scene/Silhouette.hpp>

namespace graphics::scene
{
    /// Finds the packaged mesh of a cutout's picture.
    class GRAPHICS_API SilhouetteLibrary
    {
    public:
        /// @param directory Folder of mesh files. Pictures without one keep their masks.
        explicit SilhouetteLibrary(const runner::package::Path& directory);

        /// @param opacity Decoded picture, one byte a texel.
        /// @param width Texels in a row.
        /// @param height Rows.
        /// @return Mesh traced from exactly this picture, or null.
        Silhouette* Find(std::span<const std::byte> opacity, std::uint32_t width, std::uint32_t height);

    private:
        std::vector<Silhouette> entries; ///< Every packaged mesh.
    };
}
