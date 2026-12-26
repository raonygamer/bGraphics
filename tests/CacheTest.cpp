#include <graphics/upscale/Cache.hpp>
#include <runner/tests/Suite.hpp>

#include <array>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace
{
    /// @param condition Expected invariant.
    /// @param message Failure description.
    void Check(bool condition, const char* message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    /// Per-run directory. Avoids writing to any player profile.
    struct Directory
    {
        std::filesystem::path Path = std::filesystem::temp_directory_path() / std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()); ///< Isolated cache.

        /// Reject a collision before taking ownership.
        Directory()
        {
            Check(std::filesystem::create_directory(Path), "test directory");
        }

        /// Remove all files from this run.
        ~Directory()
        {
            std::error_code error;
            std::filesystem::remove_all(Path, error);
        }
    };

    /// @param compressed Exercise BC7 or lossless DDS.
    void RoundTrip(bool compressed)
    {
        using namespace graphics;
        Directory scratch;
        upscale::Options recipe;
        recipe.Scale = 3;
        recipe.Compressed = compressed;
        recipe.FullMips = true;
        upscale::Cache cache(scratch.Path, recipe);
        assets::Surface source = { .Hash = 23, .Format = 0x01220620, .Width = 4, .Height = 2, .Levels = 2, .Roles = assets::Colour };
        upscale::Pixels pixels;
        pixels.Resize(12, 6);
        for (std::size_t i = 0; i < pixels.Data.size(); ++i) pixels.Data[i] = static_cast<std::uint8_t>(i);
        Check(!cache.Contains(source), "new cache");
        Check(cache.Write(source, pixels), "write");
        auto image = cache.Load(source);
        Check(cache.Contains(source) && image && image->Levels == 4, "mip count");
        Check(image->Size.Width == 12 && image->Size.Height == 6, "base extent");
        if (compressed)
        {
            Check(image->PixelFormat == foundry::host::render::Format::BC7 && image->Pixels.size() == 40, "BC7 blocks");
        }
        else
        {
            Check(image->Pixels.size() == 94 && image->Pixels[0] == 0x03020100, "BGRA chain");
        }
        auto other = recipe;
        other.Rest = 0;
        other.Threads = 1;
        Check(recipe.Profile() == other.Profile(), "scheduling should share results");
        other.Network = upscale::Model::Fast;
        Check(!upscale::Cache(scratch.Path, other).Contains(source), "model isolation");
        const auto file = std::filesystem::directory_iterator(scratch.Path / recipe.Profile())->path();
        const auto parsed = upscale::Options::ParseProfile(recipe.Profile());
        Check(parsed && *parsed == recipe, "recipe round trip");
        Check(upscale::Cache::Validate(file, recipe.Profile()), "import complete DDS");
        other.Compressed = !compressed;
        Check(!upscale::Cache::Validate(file, other.Profile()), "wrong encoding");
        std::filesystem::resize_file(file, 128);
        Check(!upscale::Cache::Validate(file, recipe.Profile()), "reject truncated import");
        Check(!cache.Contains(source) && !cache.Load(source), "truncated entry");
        Check(cache.Write(source, pixels) && cache.Contains(source), "repair");
        source.Roles |= assets::Lightmap;
        Check(!source.Eligible() && !cache.Write(source, pixels), "shared lightmap must stay original");
        source.Roles = assets::Colour | assets::ReflectionMask;
        Check(source.Eligible(), "reflection mask is alpha");
        source.Roles |= assets::Reflection;
        Check(!source.Eligible(), "reflection input");
    }
}

/// @return Nonzero when a material rule, boundary or DDS invariant fails.
static int Run()
{
    try
    {
        using namespace graphics::upscale;
        Pixels original;
        original.Resize(2, 1);
        original.Data = { 1, 2, 3, 4, 5, 6, 7, 8 };
        for (const bool wrap : { false, true })
        {
            const auto padded = Pad(original, 10, wrap);
            Check(Crop(padded, 10).Data == original.Data, "border removal");
            Check(padded.Data[9 * 4 + 1] == (wrap ? 6 : 2), "edge policy");
        }
        constexpr std::array<std::uint32_t, 4> Atlas = { 0, 0x31456094u, 0x60446692u, 0 };
        Check(graphics::assets::Catalog::AverageLighting(Atlas) == 0x49456393u, "atlas average includes alpha and omits padding");
        Check(!graphics::assets::Catalog::AverageLighting({}), "empty lightmap");
        Options background;
        auto full = background;
        full.Background = false;
        Check(background.Profile() == full.Profile(), "scheduling keeps cache");
        constexpr auto profile = "v1-0-4x-false-false-40-2-100-3-0-bc7-2";
        const auto parsed = Options::ParseProfile(profile);
        Check(parsed && parsed->Profile() == profile && parsed->Quality == 2 && parsed->Colour == 40, "existing cache name");
        for (const auto name : { "", "v1-0-4x", "v1-1-4x-yes-true-40-2-100-3-0", "v1-2-5x-true-true-40-1-0-1-0", "v1-0-2x-false-false-39-2-0-1-0",
                                 "v1-0-4x-false-false-40-2-100-3-0-bc7-3", "v1-0-4x-false-false-40-2-100-3-0-bc7-2-extra" })
            Check(!Options::ParseProfile(name), "reject invalid recipe");
        RoundTrip(false);
        RoundTrip(true);
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

static const runner::tests::Suite Test(BRUNNER_TEST_NAME, Run);
