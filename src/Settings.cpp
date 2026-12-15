#include <algorithm>
#include <format>
#include <foundry/Logger.hpp>
#include <foundry/Mod.hpp>
#include <foundry/Runtime.hpp>
#include <foundry/ui/options/OptionCatalog.hpp>
#include <foundry/ui/options/SharedPages.hpp>
#include <graphics/Setting.hpp>
#include <graphics/Settings.hpp>
#include <runner/nv2a/GPU.hpp>
#include <runner/render/Renderer.hpp>

namespace graphics
{
    namespace
    {
        /// Ratio read from the GPU thread independently of the menu lifetime.
        std::atomic<std::uint8_t> Filtering = 1;

        /// @param mask Counts available on both depth and colour attachments.
        /// @return Supported menu choices with single sampling first.
        std::vector<std::uint8_t> SampleCounts(std::uint32_t mask)
        {
            std::vector<std::uint8_t> counts = { 1 };
            for (unsigned count = 2; count <= 8; count *= 2)
                if (mask & count)
                    counts.push_back(static_cast<std::uint8_t>(count));
            return counts;
        }

        /// @param counts Supported sample counts.
        /// @param limit Hardware filtering limit.
        /// @param supported Whether BC7 is available.
        /// @return Root settings followed by each subpage and its controls.
        std::vector<foundry::ui::options::ModSetting> Definitions(std::span<const std::uint8_t> counts, float limit, bool supported)
        {
            using Row = foundry::ui::options::ModSetting;
            std::vector<std::string> levels = { "OFF" };
            for (const auto count : counts.subspan(1))
                levels.push_back(std::to_string(count) + "X");
            std::vector<std::string> filters = { "GAME DEFAULT" };
            for (unsigned ratio = 2; ratio <= 16 && ratio <= limit; ratio *= 2)
                filters.push_back(std::to_string(ratio) + "X");
            return {
                Row::Choice("msaa", "MSAA", std::move(levels)),
                Row::Toggle("smaa", "SMAA"),
                Row::Toggle("aa_ui", "AA UI"),
                Row::Choice("draw_distance", "DRAW DISTANCE", { "GAME DEFAULT", "2X", "4X", "8X", "12X", "16X" }),
                Row::Choice("anisotropy", "ANISOTROPIC FILTERING", std::move(filters)),
                Row::Toggle("reload_blur", "RELOAD BLUR", true),
                Row::Toggle("lightmaps", "LIGHTMAPS", true),
                Row::Toggle("lightshafts", "LIGHTSHAFTS", true),
                Row::Toggle("lightmaps_with_rt", ""),
                Row::Toggle("lightshafts_with_rt_shafts", ""),
                Row::Status("progress", "STATE"),
                Row::Action("generate", "GENERATE"),
                Row::Action("stop", "STOP"),
                Row::Action("clear", "DELETE CACHE"),
                Row::Toggle("use_hd", "USE UPSCALED TEXTURES", true),
                Row::Action("defaults", "RESTORE DEFAULTS"),
                Row::Tab("network", "NETWORK"),
                Row::Choice("scale", "SCALE", { "2X", "3X", "4X" }, 2),
                Row::Choice("model", "MODEL", { "GENERAL", "ANIME", "FAST" }),
                Row::Toggle("augment", "EXTRA PASSES"),
                Row::Tab("fidelity", "FIDELITY"),
                Row::Range("colour", "COLOUR MERGE", 75, 0, 100, 5, "%"),
                Row::Range("passes", "COLOUR PASSES", 2, 1, 5),
                Row::Range("mask", "REFLECTION MERGE", 100, 0, 100, 5, "%"),
                Row::Range("mask_passes", "REFLECTION PASSES", 3, 1, 5),
                Row::Range("alpha", "OTHER ALPHA MERGE", 0, 0, 100, 5, "%"),
                Row::Tab("cache", "CACHE"),
                Row::Choice("format", "FORMAT", { "BC7", "LOSSLESS" }, supported ? 0 : 1),
                Row::Choice("compression", "BC7 QUALITY", { "FAST", "NORMAL", "BEST" }, 1),
                Row::Toggle("full_mips", "MIPS"),
                Row::Tab("performance", "PERFORMANCE"),
                Row::Choice("device", "GPU", { "AUTO", "FIRST", "SECOND", "THIRD" }),
                Row::Choice("load", "GPU USE", { "BACKGROUND", "FULL" }),
                Row::Range("rest", "BACKGROUND REST", 100, 0, 400, 25, "%"),
                Row::Choice("tile", "TILE SIZE", { "AUTO", "32", "64", "100", "200" }),
                Row::Choice("threads", "COMPRESSION THREADS", { "AUTO", "1", "2", "4", "8" }),
                Row::Toggle("rt_enabled", "RAY TRACING"),
                Row::Choice("rt_quality", "QUALITY", { "LOW", "MEDIUM", "HIGH", "ULTRA" }, 1),
                Row::Toggle("rt_ambient_occlusion", "AMBIENT OCCLUSION", true),
                Row::Choice("rt_debug_view", "DEBUG VIEW", { "OFF", "GEOMETRY", "ALIGNMENT", "OCCLUSION" }),
                Row::Choice("rt_occlusion_strength", "STRENGTH", { "25%", "50%", "75%", "100%", "125%", "150%" }, 3),
                Row::Choice("rt_occlusion_radius", "RADIUS", { "0.5 M", "1 M", "1.5 M", "2 M", "3 M" }, 2),
                Row::Choice("rt_trace_mode", "TRACING", { "LEVEL", "FULL", "CACHED" }),
                Row::Toggle("rt_shadows", "SHADOWS"),
                Row::Toggle("rt_global_illumination", "GLOBAL ILLUMINATION"),
                Row::Toggle("rt_light_shafts", "LIGHT SHAFTS"),
                Row::Toggle("rt_volumetric_lighting", "VOLUMETRIC LIGHTING"),
                Row::Choice("upscalers_upscaler", "UPSCALER", { "OFF", "AUTO", "FSR 3", "FSR 2", "FSR 4" }),
                Row::Choice("upscalers_quality", "QUALITY", { "RENDER SCALE", "NATIVE AA", "QUALITY", "BALANCED", "PERFORMANCE", "ULTRA PERF." }, 2),
                Row::Choice("upscalers_sharpness", "SHARPNESS", { "OFF", "20%", "40%", "60%", "80%", "100%" }, 2),
                Row::Choice("ambient_occlusion", "AMBIENT OCCLUSION", { "OFF", "SSAO", "GTAO" }),
                Row::Range("ao_strength", "AO STRENGTH", 100, 0, 200, 10, "%"),
                Row::Range("ao_radius", "AO RADIUS", 100, 25, 300, 25, "%"),
                Row::Toggle("upscalers_frame_generation", "FRAME GEN."),
                Row::Toggle("shaders", "SHADERS", true),
                Row::Choice("shader_preset", "RENDERING PRESET", { "CUSTOM", "SHADERS", "HYBRID", "NATIVE" }),
                Row::Range("shader_saturation", "SHADER SATURATION", 100, 0, 200, 5, "%"),
                Row::Range("shader_shadows", "SHADOW STRENGTH", 100, 0, 200, 10, "%"),
                Row::Range("shader_reflections", "SCREEN-SPACE REFLECTIONS", 100, 0, 200, 10, "%"),
                Row::Range("shader_bounce", "SCREEN-SPACE COLOR BOUNCE", 100, 0, 200, 10, "%"),
                Row::Range("shader_lights", "LOCAL LIGHTING", 100, 0, 200, 10, "%"),
                Row::Range("shader_fog", "LOCAL LIGHT FOG", 100, 0, 200, 10, "%"),
                Row::Range("shader_shafts", "VOLUMETRIC BRIGHTNESS", 100, 0, 200, 10, "%"),
                Row::Range("shader_resolution", "SHADOW RESOLUTION", 2048, 512, 4096, 512, " PX"),
                Row::Range("shader_softness", "SHADOW SOFTNESS", 2, 0, 4, 1, " TEXELS"),
                Row::Range("shader_range", "SHADOW DISTANCE", 96, 24, 192, 12, " M"),
                Row::Range("shader_coverage", "FOLIAGE ALPHA CUTOFF", 35, 5, 90, 5, "%"),
                Row::Toggle("shader_smooth", "VOLUMETRIC SMOOTHING", true),
                Row::Range("shader_steps", "VOLUMETRIC STEPS", 32, 8, 96, 8, ""),
                Row::Range("shader_density", "VOLUMETRIC DENSITY", 100, 0, 200, 10, "%"),
                Row::Range("shader_extent", "VOLUMETRIC DISTANCE", 100, 20, 200, 10, " M"),
                Row::Range("shader_march", "REFLECTION STEPS", 24, 8, 96, 8, ""),
                Row::Range("shader_reach", "REFLECTION DISTANCE", 8, 2, 40, 2, " M"),
                Row::Range("shader_spread", "COLOR BOUNCE RADIUS", 3, 1, 10, 1, " M"),
                Row::Range("shader_samples", "COLOR BOUNCE SAMPLES", 8, 4, 32, 4, ""),
                Row::Range("water_waves", "WATER WAVE STRENGTH", 100, 0, 200, 10, "%"),
                Row::Range("water_speed", "WATER WAVE SPEED", 100, 0, 200, 10, "%"),
                Row::Range("water_scale", "WATER WAVE SCALE", 100, 25, 400, 25, "%"),
                Row::Range("water_reflections", "WATER REFLECTION STRENGTH", 100, 0, 200, 10, "%"),
                Row::Range("particle_fade", "SMOKE / FOG INTERSECTION FADE", 100, 0, 500, 25, " CM"),
                Row::Range("particle_opacity", "SMOKE / FOG OPACITY", 75, 0, 100, 5, "%"),
                Row::Toggle("shader_saturation_enabled", "", true),
                Row::Toggle("shader_shadows_enabled", "", true),
                Row::Toggle("shader_reflections_enabled", "", true),
                Row::Toggle("shader_bounce_enabled", "", true),
                Row::Toggle("shader_lights_enabled", "", true),
                Row::Toggle("shader_fog_enabled", "", true),
                Row::Toggle("shader_shafts_enabled", "", true),
                Row::Toggle("water_waves_enabled", "", true),
                Row::Toggle("water_reflections_enabled", "", true),
                Row::Toggle("particle_fade_enabled", "", true),
                Row::Toggle("ao_strength_enabled", "", true),
                Row::Toggle("shader_density_enabled", "", true),
                Row::Toggle("water_speed_enabled", "", true),
                Row::Toggle("particle_opacity_enabled", "", true),
            };
        }
    }

    Settings::Settings(const foundry::ModContext& context, TextureSource& source, bool supportsBlur) :
        gpu(*context.Runner.GPU),
        samples(SampleCounts(context.Runner.Renderer->GetCapabilities().SampleCounts)),
        filter(context),
        visibility(context),
        effects(context),
        textures(source),
        supportsBC7(context.Runner.Renderer->GetCapabilities().BlockCompression),
        maxFilter(context.Runner.Renderer->GetCapabilities().MaxAnisotropy),
        hasBlur(supportsBlur),
        messages(foundry::GetRuntime().GetTexts().Attach(context.ID, context.Directory)),
        page(context, Definitions(samples, maxFilter, supportsBC7), [this](std::size_t index)
    {
        if (index == Occlusion && !page.IsEnabled(Occlusion) && page.Value(DebugView) == static_cast<int>(rt::Debug::Occlusion))
            page.Set(DebugView, 0);
        if (index == Preset && (page.Value(Preset) == 1 || page.Value(Preset) == 2))
        {
            if (page.Value(Preset) == 2)
            {
                page.Set(Occlusion, 0);
                page.Set(DebugView, 0);
            }
            page.Set(Ambient, 2);
        }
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
    }, [this](std::size_t row)
    {
        return row == Generate ? textures.GetProgress() : -1.f;
    } })
    {
        if (!messages || !messages->Asset("assets/translations/menu.json"))
            foundry::Logger::Warn("menu: translations unavailable, using English");
        namespace pages = foundry::ui::options::pages;
        auto& catalog = foundry::GetRuntime().GetOptions();
        const auto monitor = catalog.Page(pages::Monitor.ID, std::string(pages::Monitor.Title), pages::Monitor.Order);
        auto upscaler = page.MakeRow(Upscaler, [this](std::int32_t value, int direction)
        {
            constexpr int Order[] = { 0, 1, 4, 2, 3 };
            constexpr int Count = std::size(Order);
            int index = static_cast<int>(std::ranges::find(Order, value) - Order);
            do
            {
                index = (index + Count + (direction > 0 ? 1 : -1)) % Count;
            }
            while (Order[index] == 4 && !effects.HasFSR4());
            return Order[index];
        });
        auto details = std::make_shared<foundry::ui::options::OptionPage>();
        details->Title = "UPSCALER";
        details->Add(page.MakeRow(UpscaleQuality), 0);
        details->Add(page.MakeRow(Sharpness), 1);
        upscaler.SetDetails(std::move(details));
        monitor->Add(std::move(upscaler), 5);
        monitor->Add(page.MakeRow(FrameGeneration), 6);
        const auto graphics = catalog.Page(pages::Graphics.ID, std::string(pages::Graphics.Title), pages::Graphics.Order);
        auto raster = std::make_shared<foundry::ui::options::OptionPage>();
        raster->Title = "SHADERS";
        AddShaders(*raster);
        auto ambient = page.MakeRow(Ambient);
        auto control = std::make_shared<foundry::ui::options::OptionPage>();
        control->Title = "AMBIENT OCCLUSION";
        control->Add(page.MakeSwitchableRow(AmbientStrength, AmbientStrengthEnabled), 0);
        control->Add(page.MakeRow(AmbientRadius), 1);
        ambient.SetDetails(std::move(control));
        raster->Add(std::move(ambient), 46);
        raster->Add(page.MakeRow(MSAA), 47);
        raster->Add(page.MakeRow(SMAA), 48);
        raster->Add(page.MakeRow(Foreground), 49);
        raster->Add(page.MakeRow(Anisotropy), 50);
        raster->Add(page.MakeRow(Distance), 51);
        raster->Add(page.MakeRow(Blur), 52);
        graphics->Add(page.MakeLink("TEXTURE UPSCALER", State, RayTracing), 60);
        for (const auto row : { Lightmaps, Lightshafts })
            graphics->Add(page.MakeRow(row, [this, row](int value, int)
            {
                const auto active = LightingSetting(row);
                if (active == row)
                    return !value;
                page.Set(active, !page.IsEnabled(active));
                return value != 0;
            }),
                          row == Lightmaps ? 70 : 80);
        auto shaders = page.MakeRow(Shaders);
        shaders.SetDetails(std::move(raster));
        graphics->Add(std::move(shaders), 90);
        auto tuning = std::make_shared<foundry::ui::options::OptionPage>();
        tuning->Title = "AMBIENT OCCLUSION";
        tuning->Add(page.MakeRow(Strength), 0);
        tuning->Add(page.MakeRow(Radius), 1);
        tuning->Add(page.MakeRow(TracingMode), 2);
        auto effect = page.MakeRow(Occlusion);
        effect.SetDetails(std::move(tuning));
        auto tracing = std::make_shared<foundry::ui::options::OptionPage>();
        tracing->Title = "RAY TRACING";
        tracing->Add(page.MakeRow(Quality), 2);
        tracing->Add(std::move(effect), 10);
        tracing->Add(page.MakeRow(RayShadows), 20);
        tracing->Add(page.MakeRow(Indirect), 30);
        tracing->Add(page.MakeRow(Volumetric), 40);
        tracing->Add(page.MakeRow(RayShafts), 50);
        tracing->Add(page.MakeRow(DebugView, [this](std::int32_t current, int direction)
        {
            const int count = page.IsEnabled(Occlusion) ? 4 : 3;
            return (current + count + direction) % count;
        }),
                     90);
        auto enabled = page.MakeRow(RayTracing);
        enabled.SetDetails(std::move(tracing));
        graphics->Add(std::move(enabled), 100);
        Apply();
    }

    bool Settings::IsBlurEnabled() const
    {
        return !page.IsEnabled(Shaders) || page.IsEnabled(Blur);
    }

    void Settings::Filter(runner::render::SamplerDescription& sampler, std::uint32_t levels) noexcept
    {
        if (levels > 1 && sampler.Minify == runner::render::Filter::Linear && sampler.Mipmap != runner::render::MipmapMode::None)
            sampler.Anisotropy = Filtering.load(std::memory_order_relaxed);
    }

    std::size_t Settings::LightingSetting(std::size_t row) const
    {
        if (!AllowsTracing() || !page.IsEnabled(RayTracing) || !effects.Available())
            return row;
        if (row == Lightmaps)
            return TracedLightmaps;
        return page.IsEnabled(RayShafts) && page.Value(DebugView) == 0 ? TracedLightshafts : row;
    }

    void Settings::Apply()
    {
        constexpr float Radii[] = { 0.5f, 1.f, 1.5f, 2.f, 3.f };
        constexpr int Versions[] = { 0, 1, 3, 2, 4 };
        effects.Configure(fsr::Options{ Versions[page.Value(Upscaler)], page.Value(UpscaleQuality), page.IsEnabled(FrameGeneration), page.Value(Sharpness) * 0.2f });
        const bool shaders = page.IsEnabled(Shaders);
        const rt::Options rays = { AllowsTracing() && page.IsEnabled(RayTracing), page.IsEnabled(Occlusion), static_cast<std::uint32_t>(page.Value(Quality)), static_cast<rt::Debug>(page.Value(DebugView)), 0.25f * (1 + page.Value(Strength)), Radii[page.Value(Radius)], static_cast<rt::Mode>(page.Value(TracingMode)), page.IsEnabled(RayShadows), page.IsEnabled(Indirect), page.IsEnabled(RayShafts), page.IsEnabled(Volumetric) };
        auto raster = GetShading();
        if (rays.Lighting() && effects.Available())
        {
            raster.TraceLights = true;
            if (rays.Shadows)
                raster.Shadows = raster.Lights = 0;
            if (rays.Indirect)
                raster.Bounce = 0;
            if (rays.Volume)
                raster.Fog = 0;
            if (rays.Shafts)
                raster.Shafts = 0;
        }
        effects.Configure(raster);
        effects.Configure(rays, page.IsEnabled(LightingSetting(Lightshafts)));
        const std::uint8_t count = shaders ? samples[page.Value(MSAA)] : 1;
        filter.Configure(shaders && page.IsEnabled(SMAA), shaders && page.IsEnabled(Foreground));
        gpu.SetSamples(count, page.IsEnabled(Foreground) ? count : 1);
        constexpr unsigned Distances[] = { 1, 2, 4, 8, 12, 16 };
        visibility.SetDistance(shaders ? Distances[page.Value(Distance)] : 1);
        constexpr int Sizes[] = { 0, 32, 64, 100, 200 };
        constexpr std::uint32_t Workers[] = { 0, 1, 2, 4, 8 };
        Filtering.store(static_cast<std::uint8_t>(1u << (shaders ? page.Value(Anisotropy) : 0)), std::memory_order_relaxed);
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
            .Background = page.Value(Load) == 0,
            .Rest = page.Value(Rest),
        };
        textures.Configure(page.IsEnabled(LightingSetting(Lightmaps)), page.IsEnabled(UseHD), recipe);
    }

    bool Settings::IsAvailable(std::size_t row) const
    {
        if ((row == Fog && !page.IsEnabled(LightsEnabled)) || (row == Opacity && !page.IsEnabled(FadeEnabled)) || (row >= WaveSpeed && row <= WaterReflections && !page.IsEnabled(WavesEnabled)))
            return false;
        if (row == Fade || row == Opacity)
            return page.IsEnabled(Shaders) && effects.CanShade() && page.Value(Preset) != 3;
        if (row > Preset && AllowsTracing() && effects.Available() && page.IsEnabled(RayTracing) && page.Value(DebugView) == 0)
        {
            if (page.IsEnabled(RayShadows) && (row == Shadows || row == Lights || row == Fog || (row >= Resolution && row <= Coverage && (page.IsEnabled(RayShafts) || !page.IsEnabled(ShaftsEnabled)))))
                return false;
            if (page.IsEnabled(Indirect) && (row == Bounce || row == Spread || row == Samples))
                return false;
            if ((page.IsEnabled(Volumetric) && row == Fog) || (page.IsEnabled(RayShafts) && (row == Shafts || (row >= Smooth && row <= Extent))))
                return false;
        }
        if (row >= Preset)
            return page.IsEnabled(Shaders) && effects.CanShade() && (row == Preset || page.Value(Preset) == 1 || page.Value(Preset) == 2);
        if (row == Shaders)
            return true;
        if ((row <= Blur || (row >= Ambient && row <= AmbientRadius)) && !page.IsEnabled(Shaders))
            return false;
        if (row >= Ambient && row <= AmbientRadius)
            return effects.CanShade() && page.Value(Preset) != 3 && !(AllowsTracing() && effects.Available() && page.IsEnabled(RayTracing) && page.IsEnabled(Occlusion)) && (row == Ambient || page.Value(Ambient) != 0);
        if (row == FrameGeneration)
            return effects.CanGenerate() && page.Value(Upscaler) != 0;
        if (row >= Upscaler)
            return effects.CanReconstruct() && (row == Upscaler || page.Value(Upscaler) != 0);
        if (row == Quality && !page.IsEnabled(Occlusion) && !page.IsEnabled(RayShadows) && !page.IsEnabled(Indirect) && !page.IsEnabled(Volumetric) && !page.IsEnabled(RayShafts))
            return false;
        if ((row == Strength || row == Radius || row == TracingMode) && !page.IsEnabled(Occlusion))
            return false;
        if (row >= RayTracing)
            return AllowsTracing() && effects.Available() && (row == RayTracing || page.IsEnabled(RayTracing));
        if (row == State)
            return true;
        if (row == SMAA)
            return filter.IsAvailable();
        if (row == Foreground)
            return filter.IsAvailable() || samples.size() > 1;
        if (row == MSAA)
            return samples.size() > 1;
        if (row == Distance)
            return visibility.IsSupported();
        if (row == Anisotropy)
            return maxFilter >= 2;
        if (row == Format && !supportsBC7)
            return false;
        if (row == Effort && (!supportsBC7 || page.Value(Format) != 0))
            return false;
        if (row == Blur)
            return hasBlur;
        if (row == Lightshafts)
            return effects.CanHideBeams();
        if (row == Lightmaps || row == UseHD)
            return true;
        if (row == Generate)
            return textures.CanGenerate();
        if (row == Stop)
            return textures.CanStop();
        if (row == Clear)
            return !textures.IsBusy() && textures.GetCacheBytes() > 0;
        if (row == Rest && page.Value(Load) != 0)
            return false;
        return !textures.IsBusy();
    }

    std::string Settings::Describe(std::size_t row) const
    {
        if ((row <= Blur && page.IsEnabled(Shaders) && !IsAvailable(row)) || (row >= RayTracing && row < Upscaler && !effects.Available()) || (row >= Upscaler && row < Ambient && !effects.CanReconstruct()) || (row >= Ambient && row <= AmbientRadius && !effects.CanShade()))
            return "UNSUPPORTED";
        if (row == Lightshafts && !effects.CanHideBeams())
            return "UNSUPPORTED";
        if (row == Lightmaps || row == Lightshafts)
            return page.IsEnabled(LightingSetting(row)) ? "foundry-i18n/on" : "foundry-i18n/off";
        if (row == FrameGeneration && !effects.CanGenerate())
            return "UNSUPPORTED";
        if (row == Upscaler && page.Value(row) == 4 && !effects.HasFSR4())
            return "FSR 3";
        if (row == State)
            return textures.Status();
        if (row == Generate)
            return textures.GetGenerationLabel();
        if (row == FullMips)
            return page.IsEnabled(FullMips) ? "FULL" : "AS ORIGINAL";
        if (row == Clear)
        {
            if (std::chrono::steady_clock::now() < confirmUntil)
                return "PRESS AGAIN";
            const auto bytes = textures.GetCacheBytes();
            if (bytes)
                return std::format("{} MB", (bytes + (1u << 20) - 1) >> 20);
        }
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
            page.Restore(State, RayTracing);
    }
}
