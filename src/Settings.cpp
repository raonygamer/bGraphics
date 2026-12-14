#include <foundry/Mod.hpp>
#include <graphics/Settings.hpp>
#include <runner/render/Renderer.hpp>

namespace graphics
{
    namespace
    {
        /// Ratio read from the GPU thread independently of the menu lifetime.
        std::atomic<std::uint8_t> Filtering = 1;

        /// Stable order of the definitions furnished to the shared options page.
        enum Setting : std::size_t
        {
            Lightmaps,   ///< Baked lighting.
            Blur,        ///< Transient post-effect.
            UseHD,       ///< Generated texture streaming.
            Progress,    ///< Current job state.
            Generate,    ///< Resume the selected recipe.
            Stop,        ///< Stop after one image.
            Clear,       ///< Delete generated files.
            Defaults,    ///< Restore saved options.
            Anisotropy,  ///< Filter ratio.
            Network,     ///< Network subpage.
            Model,       ///< Weight selection.
            Scale,       ///< Target enlargement.
            Augment,     ///< Self-ensemble.
            Cache,       ///< Cache subpage.
            Format,      ///< DDS encoding.
            Effort,      ///< BC7 search depth.
            FullMips,    ///< Mip tail selection.
            Fidelity,    ///< Correction subpage.
            Colour,      ///< RGB residual weight.
            Passes,      ///< Correction iterations.
            Alpha,       ///< Ordinary alpha weight.
            Mask,        ///< Reflection alpha weight.
            MaskPasses,  ///< Reflection correction iterations.
            Performance, ///< Performance subpage.
            Tile,        ///< Tile size.
            Device,      ///< Compute device.
            Rest,        ///< Background scheduling.
            Threads      ///< Compressor worker limit.
        };

        /// @param limit Hardware filtering limit.
        /// @param supported Whether BC7 is available.
        /// @return Root settings followed by each subpage and its controls.
        std::vector<foundry::ui::options::ModSetting> Definitions(float limit, bool supported)
        {
            using Row = foundry::ui::options::ModSetting;
            std::vector<std::string> filters = { "ORIGINAL" };
            for (unsigned ratio = 2; ratio <= 16 && ratio <= limit; ratio *= 2) filters.push_back(std::to_string(ratio) + "X");
            return {
                Row::Toggle("lightmaps", "LIGHTMAPS", true),
                Row::Toggle("reload_blur", "RELOAD BLUR", true),
                Row::Toggle("use_hd", "HD TEXTURES", true),
                Row::Status("progress", "TEXTURES"),
                Row::Action("generate", "GENERATE HD TEXTURES"),
                Row::Action("stop", "STOP GENERATING"),
                Row::Action("clear", "CLEAR HD CACHE"),
                Row::Action("defaults", "RESTORE DEFAULTS"),
                Row::Choice("anisotropy", "ANISOTROPY", std::move(filters)),
                Row::Tab("network", "REAL-ESRGAN"),
                Row::Choice("model", "MODEL", { "X4 PLUS", "X4 PLUS ANIME", "ANIME VIDEO V3" }),
                Row::Choice("scale", "OUTPUT SCALE", { "2X", "3X", "4X" }, 2),
                Row::Toggle("augment", "SELF ENSEMBLE"),
                Row::Tab("cache", "CACHE"),
                Row::Choice("format", "FORMAT", { "BC7", "LOSSLESS" }, supported ? 0 : 1),
                Row::Choice("compression", "BC7 QUALITY", { "FAST", "NORMAL", "BEST" }, 1),
                Row::Toggle("full_mips", "FULL MIP CHAIN"),
                Row::Tab("fidelity", "RESTORATION"),
                Row::Range("colour", "COLOUR", 75, 0, 100, 5, "%"),
                Row::Range("passes", "PASSES", 2, 1, 5),
                Row::Range("alpha", "ALPHA", 0, 0, 100, 5, "%"),
                Row::Range("mask", "REFLECTION MASK", 100, 0, 100, 5, "%"),
                Row::Range("mask_passes", "MASK PASSES", 3, 1, 5),
                Row::Tab("performance", "GENERATION"),
                Row::Choice("tile", "TILE SIZE", { "AUTO", "32", "64", "100", "200" }),
                Row::Choice("device", "COMPUTE GPU", { "AUTO", "0", "1", "2", "3", "4", "5", "6", "7" }),
                Row::Range("rest", "REST TIME", 100, 0, 400, 25, "%"),
                Row::Choice("threads", "COMPRESSION THREADS", { "AUTO", "1", "2", "4", "8" })
            };
        }
    }

    Settings::Settings(const foundry::ModContext& context, TextureSource& source, bool supportsBlur) :
        textures(source),
        supportsBC7(context.Runner.Renderer->GetCapabilities().BlockCompression),
        maxFilter(context.Runner.Renderer->GetCapabilities().MaxAnisotropy),
        hasBlur(supportsBlur),
        page(context, "BGRAPHICS", Definitions(maxFilter, supportsBC7), [this](std::size_t)
    {
        Apply();
    }, { [this](std::size_t row)
    {
        return Describe(row);
    }, [this](std::size_t row)
    {
        return IsAvailable(row);
    }, [this](std::size_t row)
    {
        Activate(row);
    } })
    {
        Apply();
    }

    bool Settings::IsBlurEnabled() const
    {
        return page.IsEnabled(Blur);
    }

    void Settings::Filter(runner::render::SamplerDescription& sampler, std::uint32_t levels) noexcept
    {
        if (levels > 1 && sampler.Minify == runner::render::Filter::Linear && sampler.Mipmap != runner::render::MipmapMode::None)
            sampler.Anisotropy = Filtering.load(std::memory_order_relaxed);
    }

    void Settings::Apply()
    {
        constexpr int Sizes[] = { 0, 32, 64, 100, 200 };
        constexpr std::uint32_t Workers[] = { 0, 1, 2, 4, 8 };
        Filtering.store(static_cast<std::uint8_t>(1u << page.Value(Anisotropy)), std::memory_order_relaxed);
        confirmUntil = {};
        const upscale::Options recipe = {
            .Network = static_cast<upscale::Model>(page.Value(Model)),
            .Scale = static_cast<std::uint32_t>(page.Value(Scale) + 2),
            .Augment = page.IsEnabled(Augment),
            .FullMips = page.IsEnabled(FullMips),
            .Compressed = supportsBC7 && page.Value(Format) == 0,
            .Quality = static_cast<std::uint32_t>(page.Value(Effort)),
            .Threads = Workers[page.Value(Threads)],
            .Colour = page.Value(Colour),
            .Passes = page.Value(Passes),
            .Mask = page.Value(Mask),
            .MaskPasses = page.Value(MaskPasses),
            .Alpha = page.Value(Alpha),
            .Tile = Sizes[page.Value(Tile)],
            .Device = page.Value(Device) - 1,
            .Rest = page.Value(Rest),
        };
        textures.Configure(page.IsEnabled(Lightmaps), page.IsEnabled(UseHD), recipe);
    }

    bool Settings::IsAvailable(std::size_t row) const
    {
        if (row == Progress)
            return true;
        if (row == Anisotropy)
            return maxFilter >= 2;
        if (row == Format && !supportsBC7)
            return false;
        if ((row == Effort || row == Threads) && (!supportsBC7 || page.Value(Format) != 0))
            return false;
        if (row == Blur)
            return hasBlur;
        if (row == Lightmaps || row == UseHD)
            return true;
        if (row == Stop)
            return textures.IsBusy();
        return !textures.IsBusy();
    }

    std::string Settings::Describe(std::size_t row) const
    {
        if (row == Progress)
            return textures.Status();
        if (row == Clear && std::chrono::steady_clock::now() < confirmUntil)
            return "CONFIRM ALL";
        return {};
    }

    void Settings::Activate(std::size_t row)
    {
        if (!IsAvailable(row))
            return;
        const auto now = std::chrono::steady_clock::now();
        if (row == Clear && now >= confirmUntil)
        {
            confirmUntil = now + std::chrono::seconds(4);
            return;
        }
        confirmUntil = {};
        if (row == Clear)
            textures.Clear();
        if (row == Generate)
            textures.Generate();
        if (row == Stop)
            textures.Stop();
        if (row == Defaults)
            page.Restore();
    }
}
