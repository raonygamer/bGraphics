#pragma once

#include <graphics/Export.hpp>

#include <runner/package/Path.hpp>

#include <graphics/upscale/Cache.hpp>

namespace graphics::upscale
{
    /// One generation pass. Keeps just the current source container in memory.
    class GRAPHICS_API Generation
    {
    public:
        /// @param mounted Mounted disc, borrowed until shutdown.
        /// @param index Immutable disc catalog.
        Generation(const runner::Disc& mounted, const assets::Catalog& index);
        /// @param models Directory of packaged weights.
        /// @param settings Player's recipe for this pass.
        /// @return Empty when inference is available.
        std::string Start(const runner::package::Path& models, const Options& settings);
        /// Processes exactly one missing entry.
        /// @param surface Eligible image with source location.
        /// @param cache Destination recipe.
        /// @return An error for the menu or empty after publishing the DDS.
        std::string Generate(const assets::Surface& surface, const Cache& cache);

    private:
        const runner::Disc& disc;       ///< Mounted files.
        const assets::Catalog& catalog; ///< Maps file indices to paths.
        Engine engine;                  ///< Owns model and compute resources.
        std::size_t file = SIZE_MAX;    ///< Last source file read.
        std::vector<std::byte> bytes;   ///< Source container, reused while advancing in disc order.
    };
}
