#pragma once

#include <graphics/Export.hpp>

#include <filesystem>
#include <graphics/assets/Catalog.hpp>
#include <graphics/upscale/ImageOps.hpp>
#include <memory>
#include <optional>
#include <runner/package/Path.hpp>
#include <string>
#include <string_view>

/// Upstream inference network, used only by the generation worker.
class RealESRGAN;

namespace graphics::upscale
{
    /// Networks packaged by the original BLACK texture upscaler.
    enum class Model
    {
        General, ///< Four-times photographic texture reconstruction.
        Anime,   ///< Four-times illustration model.
        Fast     ///< Small network with native 2x, 3x and 4x variants.
    };

    /// Immutable for one generation pass.
    struct GRAPHICS_API Options
    {
        Model Network = Model::General; ///< Selected weights.
        std::uint32_t Scale = 4;        ///< Requested linear enlargement.
        bool Augment = false;           ///< Average eight orientations.
        bool FullMips = false;          ///< Continue to one texel.
        bool Compressed = false;        ///< BC7 on supported devices.
        std::uint32_t Quality = 1;      ///< Fast, normal or best compression.
        std::uint32_t Threads = 0;      ///< Compressor workers. Zero chooses a share of hardware threads.
        int Colour = 75;                ///< Percentage of the colour residual to restore.
        int Passes = 2;                 ///< RGB and ordinary alpha corrections.
        int Mask = 100;                 ///< Reflection mask correction.
        int MaskPasses = 3;             ///< Reflection mask passes.
        int Alpha = 0;                  ///< Non-reflective alpha correction.
        int Tile = 0;                   ///< Network tile width, zero for automatic.
        int Device = -1;                ///< ncnn device index or automatic.
        bool Background = true;         ///< Limit automatic tiling and yield between textures.
        int Rest = 100;                 ///< Delay as a percentage of processing time.
        /// @return Stable cache directory per output recipe.
        std::string Profile() const;
        /// @param name Cache folder name.
        /// @return Output settings for a canonical, selectable recipe, empty otherwise.
        static std::optional<Options> ParseProfile(std::string_view name);
        /// @return Whether all generation and scheduling parameters match.
        bool operator==(const Options&) const = default;
    };

    /// Owns the compute device instance and a single loaded model.
    class GRAPHICS_API Engine
    {
    public:
        /// Leaves the GPU idle until Open.
        Engine();
        /// Releases the network before destroying the ncnn instance.
        ~Engine();
        /// Initializes once per generation pass.
        /// @param models Package model directory.
        /// @param settings Selected network and tile options.
        /// @return An actionable error, empty on success.
        std::string Open(const runner::package::Path& models, const Options& settings);
        /// @param surface Source texture.
        /// @return Pixel count including the border supplied to the network.
        static std::uint64_t InputPixels(const assets::Surface& surface);
        /// Runs the network and restores the source colours and alpha.
        /// @param source Base image decoded from the disc.
        /// @param surface Material type and tiling.
        /// @return The enlarged surface, empty on failure.
        Pixels Enlarge(const Pixels& source, const assets::Surface& surface);

    private:
        std::unique_ptr<RealESRGAN> network; ///< Weights and compute resources.
        Options options;                     ///< Active recipe.
        std::uint32_t factor = 4;            ///< Scale of the actual model.
        bool active = false;                 ///< Whether the instance needs release.
    };
}
