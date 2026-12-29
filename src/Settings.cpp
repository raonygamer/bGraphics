#include <algorithm>
#include <format>
#include <foundry/Logger.hpp>
#include <foundry/Mod.hpp>
#include <foundry/Runtime.hpp>
#include <foundry/host/nv2a/GPU.hpp>
#include <foundry/host/render/Renderer.hpp>
#include <foundry/ui/options/OptionCatalog.hpp>
#include <foundry/ui/options/SharedPages.hpp>
#include <graphics/Setting.hpp>
#include <graphics/Settings.hpp>

namespace graphics
{
    namespace
    {
        /// Finds the runtime's scale control again after insertions have reordered the shared rows.
        ///
        /// @return The manual scale row, or null if the runtime has no display service.
        foundry::ui::options::OptionRow* RenderScale()
        {
            namespace options = foundry::ui::options;
            auto* monitor = foundry::GetRuntime().GetOptions().Find(options::pages::Monitor.ID);
            if (!monitor)
                return nullptr;
            const auto row = std::ranges::find(monitor->Rows, "foundry-display/render_resolution", &options::OptionRow::GetLabel);
            return row == monitor->Rows.end() ? nullptr : &*row;
        }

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

        /// @param messages Translation source retained by the settings owner.
        /// @param counts Supported sample counts.
        /// @param limit Hardware filtering limit.
        /// @param supported Whether BC7 is available.
        /// @return Root settings followed by each subpage and its controls.
        std::vector<foundry::ui::options::ModSetting> Definitions(foundry::I18n::Source* messages, std::span<const std::uint8_t> counts, float limit, bool supported)
        {
            using Row = foundry::ui::options::ModSetting;
            const bool translated = messages && messages->Asset("assets/translations/menu.json");
            if (!translated)
                foundry::Logger::Warn("menu: translations unavailable, using English");
            const auto label = [translated](const char* key, const char* fallback)
            {
                return translated ? key : fallback;
            };
            std::vector<std::string> levels = { "OFF" };
            for (const auto count : counts.subspan(1))
                levels.push_back(std::to_string(count) + "X");
            std::vector<std::string> filters = { "GAME DEFAULT" };
            for (unsigned ratio = 2; ratio <= 16 && ratio <= limit; ratio *= 2)
                filters.push_back(std::to_string(ratio) + "X");
            return {
                Row::Choice("msaa", label("bgraphics/msaa", "MSAA"), std::move(levels)),
                Row::Toggle("smaa", label("bgraphics/smaa", "SMAA")),
                Row::Toggle("aa_ui", label("bgraphics/aa_ui", "AA UI")),
                Row::Choice("draw_distance", label("bgraphics/draw_distance", "DRAW DISTANCE"), { "GAME DEFAULT", "2X", "4X", "8X", "12X", "16X" }),
                Row::Choice("anisotropy", label("bgraphics/anisotropic_filtering", "ANISOTROPIC FILTERING"), std::move(filters)),
                Row::Toggle("reload_blur", label("bgraphics/reload_blur", "RELOAD BLUR"), true),
                Row::Toggle("lightmaps", label("bgraphics/lightmaps", "LIGHTMAPS"), true),
                Row::Toggle("lightshafts", label("bgraphics/lightshafts", "LIGHTSHAFTS"), true),
                Row::Toggle("lightmaps_with_rt", ""),
                Row::Toggle("lightshafts_with_rt_shafts", ""),
                Row::Toggle("use_hd", label("bgraphics/use_hd", "USE UPSCALED TEXTURES"), true),
                Row::Status("progress", label("bgraphics/progress", "STATE")),
                Row::Status("eta", "ETA"),
                Row::Action("generate", label("bgraphics/generate", "GENERATE")),
                Row::Action("stop", label("bgraphics/stop", "STOP")),
                Row::Action("clear", label("bgraphics/clear", "DELETE CACHE")),
                Row::Action("defaults", label("bgraphics/defaults", "RESTORE DEFAULTS")),
                Row::Tab("network", label("bgraphics/network", "NETWORK")),
                Row::Choice("scale", label("bgraphics/scale", "SCALE"), { "2X", "3X", "4X" }, 2),
                Row::Choice("model", label("bgraphics/model", "MODEL"), { "GENERAL", "ANIME", "FAST" }),
                Row::Toggle("augment", label("bgraphics/augment", "EXTRA PASSES")),
                Row::Tab("fidelity", label("bgraphics/fidelity", "FIDELITY")),
                Row::Range("colour", label("bgraphics/colour", "COLOUR MERGE"), 75, 0, 100, 5, "%"),
                Row::Range("passes", label("bgraphics/passes", "COLOUR PASSES"), 2, 1, 5),
                Row::Range("mask", label("bgraphics/mask", "REFLECTION MERGE"), 100, 0, 100, 5, "%"),
                Row::Range("mask_passes", label("bgraphics/mask_passes", "REFLECTION PASSES"), 3, 1, 5),
                Row::Range("alpha", label("bgraphics/alpha", "OTHER ALPHA MERGE"), 0, 0, 100, 5, "%"),
                Row::Tab("cache", label("bgraphics/cache", "CACHE")),
                Row::Choice("format", label("bgraphics/format", "FORMAT"), { "BC7", "LOSSLESS" }, supported ? 0 : 1),
                Row::Choice("compression", label("bgraphics/compression", "BC7 QUALITY"), { "FAST", "NORMAL", "BEST" }, 1),
                Row::Toggle("full_mips", label("bgraphics/full_mips", "MIPS")),
                Row::Tab("performance", label("bgraphics/performance", "PERFORMANCE")),
                Row::Choice("device", label("bgraphics/device", "GPU"), { "AUTO", "FIRST", "SECOND", "THIRD" }),
                Row::Choice("load", label("bgraphics/load", "GPU USE"), { "BACKGROUND", "FULL" }),
                Row::Range("rest", label("bgraphics/rest", "BACKGROUND REST"), 100, 0, 400, 25, "%"),
                Row::Choice("tile", label("bgraphics/tile", "TILE SIZE"), { "AUTO", "32", "64", "100", "200" }),
                Row::Choice("threads", label("bgraphics/threads", "COMPRESSION THREADS"), { "AUTO", "1", "2", "4", "8" }),
                Row::Toggle("rt_enabled", label("bgraphics/ray_tracing", "RAY TRACING")),
                Row::Choice("rt_quality", label("bgraphics/quality", "QUALITY"), { "LOW", "MEDIUM", "HIGH", "ULTRA" }, 3),
                Row::Toggle("rt_ambient_occlusion", label("bgraphics/rt_ambient_occlusion", "AMBIENT OCCLUSION"), true),
                Row::Choice("rt_debug_view", label("bgraphics/debug_view", "DEBUG VIEW"), { "OFF", "GEOMETRY", "ALIGNMENT", "OCCLUSION", "REFLECTIONS", "AO TRAVERSAL", "AO ALPHA TESTS", "AO CACHE HIT", "AO REJECTION", "AO RAYS", "RAW SHADOWS", "SHADOWS", "LOCAL LIGHTS", "INDIRECT LIGHT", "SCATTERING", "SUNLIGHT" }),
                Row::Choice("rt_occlusion_strength", label("bgraphics/occlusion_strength", "STRENGTH"), { "25%", "50%", "75%", "100%", "125%", "150%" }, 3),
                Row::Choice("rt_occlusion_radius", label("bgraphics/occlusion_radius", "RADIUS"), { "0.5 M", "1 M", "1.5 M", "2 M", "3 M" }, 2),
                Row::Choice("rt_trace_mode", label("bgraphics/trace_mode", "TRACING"), { "LEVEL", "FULL", "CACHED" }, 1),
                Row::Toggle("rt_model_lods", label("bgraphics/rt_model_lods", "MODEL LODS")),
                Row::Toggle("rt_original_lighting", label("bgraphics/rt_original_lighting", "ORIGINAL LIGHTING")),
                Row::Range("rt_baked_shading", label("bgraphics/rt_baked_shading", "BAKED LIGHT REDUCTION"), 100, 0, 100, 10, "%"),
                Row::Toggle("rt_original_reflections", label("bgraphics/rt_original_reflections", "ORIGINAL REFLECTIONS")),
                Row::Toggle("rt_original_water", label("bgraphics/rt_original_water", "ORIGINAL WATER")),
                Row::Toggle("rt_jitter_cache", label("bgraphics/rt_jitter_cache", "JITTER-AWARE CACHE"), true),
                Row::Toggle("rt_shadows", label("bgraphics/rt_shadows", "SHADOWS"), true),
                Row::Toggle("rt_resample_lights", label("bgraphics/rt_resample_lights", "RESTIR DI"), true),
                Row::Toggle("rt_reflections", label("bgraphics/rt_reflections", "REFLECTIONS"), true),
                Row::Range("rt_reflection_strength", label("bgraphics/rt_reflection_strength", "STRENGTH"), 100, 10, 150, 10, "%"),
                Row::Range("rt_reflection_roughness", label("bgraphics/rt_reflection_roughness", "ROUGHNESS"), 50, 0, 100, 10, "%"),
                Row::Range("rt_reflection_distance", label("bgraphics/rt_reflection_distance", "DISTANCE"), 60, 10, 120, 10, " M"),
                Row::Toggle("rt_global_illumination", label("bgraphics/rt_global_illumination", "GLOBAL ILLUMINATION"), true),
                Row::Toggle("rt_volumetric_lighting", label("bgraphics/rt_volumetric_lighting", "VOLUMETRIC LIGHTING"), true),
                Row::Choice("rt_ao_rays", label("bgraphics/rt_ao_rays", "RAYS PER SAMPLE"), { "AUTO", "1", "2", "3", "4", "5", "6", "7", "8" }),
                Row::Toggle("rt_share_rays", label("bgraphics/rt_share_rays", "SHARE GI RAYS")),
                Row::Range("rt_bounce_distance", label("bgraphics/rt_bounce_distance", "BOUNCE DISTANCE"), 8, 2, 20, 2, " M"),
                Row::Toggle("rt_svgf", label("bgraphics/rt_svgf", "SVGF"), true),
                Row::Toggle("rt_filter_ao", label("bgraphics/rt_filter_ao", "AO FILTER"), true),
                Row::Choice("rt_ao_passes", label("bgraphics/rt_ao_passes", "AO PASSES"), { "AUTO", "1", "2", "3", "4", "5" }),
                Row::Range("rt_ao_history", label("bgraphics/rt_ao_history", "AO HISTORY"), 32, 4, 32, 4, " FRAMES"),
                Row::Toggle("rt_ao_sparse", label("bgraphics/rt_ao_sparse", "SPARSE AO FILTER"), true),
                Row::Toggle("rt_filter_gi", label("bgraphics/rt_filter_gi", "GI FILTER"), true),
                Row::Range("rt_gi_history", label("bgraphics/rt_gi_history", "GI HISTORY"), 32, 4, 64, 4, " FRAMES"),
                Row::Range("rt_moving_history", label("bgraphics/rt_moving_history", "GI IN MOTION"), 12, 2, 24, 2, " FRAMES"),
                Row::Choice("upscalers_upscaler", label("bgraphics/upscaler", "UPSCALER"), { "OFF", "AUTO", "FSR 3", "FSR 2", "FSR 4" }),
                Row::Choice("upscalers_quality", label("bgraphics/upscalers_quality", "QUALITY"), { "RENDER SCALE", "NATIVE AA", "QUALITY", "BALANCED", "PERFORMANCE", "ULTRA PERF." }, 2),
                Row::Choice("upscalers_sharpness", label("bgraphics/sharpness", "SHARPNESS"), { "OFF", "20%", "40%", "60%", "80%", "100%" }, 2),
                Row::Choice("ambient_occlusion", label("bgraphics/ambient_occlusion", "AMBIENT OCCLUSION"), { "OFF", "SSAO", "GTAO" }),
                Row::Range("ao_strength", label("bgraphics/ao_strength", "AO STRENGTH"), 100, 0, 200, 10, "%"),
                Row::Range("ao_radius", label("bgraphics/ao_radius", "AO RADIUS"), 100, 25, 300, 25, "%"),
                Row::Toggle("upscalers_frame_generation", label("bgraphics/frame_generation", "FRAME GEN.")),
                Row::Toggle("shaders", label("bgraphics/shaders", "SHADERS"), true),
                Row::Choice("shader_preset", label("bgraphics/rendering_preset", "RENDERING PRESET"), { "CUSTOM", "SHADERS", "HYBRID", "NATIVE" }),
                Row::Range("shader_saturation", label("bgraphics/shader_saturation", "SHADER SATURATION"), 100, 0, 200, 5, "%"),
                Row::Range("shader_shadows", label("bgraphics/shadow_strength", "SHADOW STRENGTH"), 100, 0, 200, 10, "%"),
                Row::Range("shader_reflections", label("bgraphics/screen_space_reflections", "SCREEN-SPACE REFLECTIONS"), 100, 0, 200, 10, "%"),
                Row::Range("shader_bounce", label("bgraphics/screen_space_color_bounce", "SCREEN-SPACE COLOR BOUNCE"), 100, 0, 200, 10, "%"),
                Row::Range("shader_lights", label("bgraphics/local_lighting", "LOCAL LIGHTING"), 100, 0, 200, 10, "%"),
                Row::Range("shader_fog", label("bgraphics/local_light_fog", "LOCAL LIGHT FOG"), 100, 0, 200, 10, "%"),
                Row::Range("shader_shafts", label("bgraphics/volumetric_brightness", "VOLUMETRIC BRIGHTNESS"), 100, 0, 200, 10, "%"),
                Row::Range("shader_resolution", label("bgraphics/shadow_resolution", "SHADOW RESOLUTION"), 2048, 512, 4096, 512, " PX"),
                Row::Range("shader_range", label("bgraphics/shadow_distance", "SHADOW DISTANCE"), 96, 24, 192, 12, " M"),
                Row::Range("shader_coverage", label("bgraphics/foliage_alpha_cutoff", "FOLIAGE ALPHA CUTOFF"), 35, 5, 90, 5, "%"),
                Row::Toggle("shader_smooth", label("bgraphics/volumetric_smoothing", "VOLUMETRIC SMOOTHING"), true),
                Row::Range("shader_steps", label("bgraphics/volumetric_steps", "VOLUMETRIC STEPS"), 32, 8, 96, 8, ""),
                Row::Range("shader_density", label("bgraphics/volumetric_density", "VOLUMETRIC DENSITY"), 100, 0, 200, 10, "%"),
                Row::Range("shader_extent", label("bgraphics/volumetric_distance", "VOLUMETRIC DISTANCE"), 100, 20, 200, 10, " M"),
                Row::Range("shader_march", label("bgraphics/reflection_steps", "REFLECTION STEPS"), 24, 8, 96, 8, ""),
                Row::Range("shader_reach", label("bgraphics/reflection_distance", "REFLECTION DISTANCE"), 8, 2, 40, 2, " M"),
                Row::Range("shader_spread", label("bgraphics/color_bounce_radius", "COLOR BOUNCE RADIUS"), 3, 1, 10, 1, " M"),
                Row::Range("shader_samples", label("bgraphics/color_bounce_samples", "COLOR BOUNCE SAMPLES"), 8, 4, 32, 4, ""),
                Row::Range("water_waves", label("bgraphics/water_wave_strength", "WATER WAVE STRENGTH"), 100, 0, 200, 10, "%"),
                Row::Range("water_speed", label("bgraphics/water_wave_speed", "WATER WAVE SPEED"), 100, 0, 200, 10, "%"),
                Row::Range("water_scale", label("bgraphics/water_wave_scale", "WATER WAVE SCALE"), 100, 25, 400, 25, "%"),
                Row::Range("water_reflections", label("bgraphics/water_reflection_strength", "WATER REFLECTION STRENGTH"), 100, 0, 200, 10, "%"),
                Row::Range("particle_fade", label("bgraphics/smoke_fog_intersection_fade", "SMOKE / FOG INTERSECTION FADE"), 100, 0, 500, 25, " CM"),
                Row::Range("particle_opacity", label("bgraphics/smoke_fog_opacity", "SMOKE / FOG OPACITY"), 75, 0, 100, 5, "%"),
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
                Row::Toggle("rt_gpu_timing", label("bgraphics/rt_gpu_timing", "GPU TIMING")),
                Row::Toggle("rt_restir_gi", label("bgraphics/rt_restir_gi", "RESTIR GI"), true),
            };
        }
    }

    Settings::Settings(const foundry::ModContext& context, TextureSource& source, bool supportsBlur) :
        gpu(*context.Host.GPU),
        samples(SampleCounts(context.Host.Renderer->GetCapabilities().SampleCounts)),
        filter(context),
        visibility(context),
        effects(context, source.GetMaterials()),
        textures(source),
        supportsBC7(context.Host.Renderer->GetCapabilities().BlockCompression),
        maxFilter(context.Host.Renderer->GetCapabilities().MaxAnisotropy),
        hasBlur(supportsBlur),
        messages(foundry::GetRuntime().GetTexts().Attach(context.ID, context.Directory)),
        presets({
                    .Root = context.DataDirectory / "textures",
                    .Exports = context.DataDirectory / "exports",
                    .Extension = ".dds",
                    .MaxBytes = 96ull << 20,
                    .Accepts = [bc7 = supportsBC7](std::string_view name)
    {
        const auto recipe = upscale::Options::ParseProfile(name);
        return recipe && (!recipe->Compressed || bc7);
    },
                    .Validate = upscale::Cache::Validate,
                    .Busy = [this]
    {
        return textures.IsBusy();
    },
                    .Current = [this]
    {
        return GetTextureOptions().Profile();
    },
                    .Apply = [this](std::string_view name)
    {
        SelectPreset(name);
    },
                },
                context.Host.Window),
        page(context, Definitions(messages.get(), samples, maxFilter, supportsBC7), [this](std::size_t index)
    {
        if (selecting)
            return;
        const auto view = static_cast<rt::Debug>(page.Value(DebugView));
        if (index == Occlusion && !page.IsEnabled(Occlusion) && (view == rt::Debug::Occlusion || (view >= rt::Debug::Traversal && view <= rt::Debug::Rays)))
            page.Set(DebugView, 0);
        if ((index == FilterAO || index == SVGF) && !page.IsEnabled(index) && (view == rt::Debug::Rejection || view == rt::Debug::Reuse))
            page.Set(DebugView, 0);
        if ((index == RayShadows && !page.IsEnabled(index) && rt::DirectView(view)) ||
            (index == Indirect && !page.IsEnabled(index) && view == rt::Debug::Indirect) ||
            (index == Volumetric && !page.IsEnabled(index) && view == rt::Debug::Scattering))
            page.Set(DebugView, 0);
        if (index == RayReflections && !page.IsEnabled(RayReflections) && page.Value(DebugView) == static_cast<int>(rt::Debug::Reflections))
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
        auto textureMenu = page.MakeLink(foundry::GetRuntime().GetTexts().HasKey("bgraphics/texture_upscaler") ? "bgraphics/texture_upscaler" : "TEXTURE UPSCALER", UseHD, State);
        auto advanced = page.MakeLink("ADVANCED", State, RayTracing);
        warning = page.WarnOnce(*advanced.GetLinked(), "generation_warning_seen", "Real-ESRGAN saves upscaled textures in a local cache.\n\n"
                                                                                  "Generation can take hours and slow the game. Use IMPORT PRESET to load an existing cache.");
        presets.Attach(*textureMenu.GetLinked(), RayTracing, std::move(advanced));
        graphics->Add(std::move(textureMenu), 60);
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
        tuning->Add(page.MakeRow(HemisphereRays), 2);
        tuning->Add(page.MakeRow(ShareRays), 3);
        auto effect = page.MakeRow(Occlusion);
        effect.SetDetails(std::move(tuning));
        auto tracing = std::make_shared<foundry::ui::options::OptionPage>();
        tracing->Title = "RAY TRACING";
        tracing->Add(page.MakeRow(Quality), 2);
        tracing->Add(page.MakeRow(TracingMode), 3);
        tracing->Add(page.MakeRow(JitterCache), 4);
        tracing->Add(page.MakeRow(ModelLODs), 5);
        tracing->Add(page.MakeRow(OriginalLighting), 6);
        tracing->Add(page.MakeRow(BakedShading), 7);
        tracing->Add(page.MakeRow(OriginalReflections), 8);
        tracing->Add(page.MakeRow(OriginalWater), 9);
        tracing->Add(std::move(effect), 10);
        auto shadows = page.MakeRow(RayShadows);
        auto local = std::make_shared<foundry::ui::options::OptionPage>();
        local->Title = shadows.GetLabel();
        local->Add(page.MakeRow(ResampleLights), 0);
        shadows.SetDetails(std::move(local));
        tracing->Add(std::move(shadows), 20);
        auto indirect = page.MakeRow(Indirect);
        auto bounce = std::make_shared<foundry::ui::options::OptionPage>();
        bounce->Title = indirect.GetLabel();
        bounce->Add(page.MakeRow(BounceDistance), 0);
        bounce->Add(page.MakeRow(BounceReservoirs), 1);
        indirect.SetDetails(std::move(bounce));
        tracing->Add(std::move(indirect), 30);
        auto reflections = page.MakeRow(RayReflections);
        auto specular = std::make_shared<foundry::ui::options::OptionPage>();
        specular->Title = reflections.GetLabel();
        specular->Add(page.MakeRow(ReflectionStrength), 0);
        specular->Add(page.MakeRow(ReflectionRoughness), 1);
        specular->Add(page.MakeRow(ReflectionDistance), 2);
        reflections.SetDetails(std::move(specular));
        tracing->Add(std::move(reflections), 35);
        tracing->Add(page.MakeRow(Volumetric), 40);
        auto svgf = page.MakeRow(SVGF);
        auto denoiser = std::make_shared<foundry::ui::options::OptionPage>();
        denoiser->Title = svgf.GetLabel();
        for (const auto row : { FilterAO, AOPasses, AOHistory, AOSparse, FilterGI, GIHistory, MovingHistory })
            denoiser->Add(page.MakeRow(row), int(row - FilterAO));
        svgf.SetDetails(std::move(denoiser));
        tracing->Add(std::move(svgf), 60);
        tracing->Add(page.MakeRow(DebugView, [this](std::int32_t current, int direction)
        {
            constexpr int Count = static_cast<int>(rt::Debug::Sunlight) + 1;
            const auto available = [&](rt::Debug view)
            {
                if (rt::DirectView(view))
                    return page.IsEnabled(RayShadows);
                if (view == rt::Debug::Indirect)
                    return page.IsEnabled(Indirect);
                if (view == rt::Debug::Scattering)
                    return page.IsEnabled(Volumetric);
                if (view == rt::Debug::Reflections)
                    return page.IsEnabled(RayReflections);
                if (view == rt::Debug::Rejection || view == rt::Debug::Reuse)
                    return page.IsEnabled(Occlusion) && page.IsEnabled(SVGF) && page.IsEnabled(FilterAO);
                return view < rt::Debug::Occlusion || page.IsEnabled(Occlusion);
            };
            do
                current = (current + Count + direction) % Count;
            while (!available(static_cast<rt::Debug>(current)));
            return current;
        }),
                     90);
        tracing->Add(page.MakeRow(GPUTiming), 91);
        auto enabled = page.MakeRow(RayTracing);
        enabled.SetDetails(std::move(tracing));
        graphics->Add(std::move(enabled), 100);
        Apply();
        if (auto* scale = RenderScale())
            scale->SetAvailable([this]
            {
                return !effects.CanReconstruct() || !page.Value(Upscaler) || !page.Value(UpscaleQuality);
            });
    }

    Settings::~Settings()
    {
        if (auto* scale = RenderScale())
            scale->SetAvailable({});
    }

    bool Settings::IsBlurEnabled() const
    {
        return !page.IsEnabled(Shaders) || page.IsEnabled(Blur);
    }

    void Settings::Filter(foundry::host::render::SamplerDescription& sampler, std::uint32_t levels) noexcept
    {
        if (levels > 1 && sampler.Minify == foundry::host::render::Filter::Linear && sampler.Mipmap != foundry::host::render::MipmapMode::None)
            sampler.Anisotropy = Filtering.load(std::memory_order_relaxed);
    }

    std::size_t Settings::LightingSetting(std::size_t row) const
    {
        if (!AllowsTracing() || !page.IsEnabled(RayTracing) || !effects.Available())
            return row;
        if (row == Lightmaps)
            return TracedLightmaps;
        return page.IsEnabled(Volumetric) ? TracedLightshafts : row;
    }

    void Settings::Apply()
    {
        constexpr float Radii[] = { 0.5f, 1.f, 1.5f, 2.f, 3.f };
        constexpr int Versions[] = { 0, 1, 3, 2, 4 };
        effects.Configure(fsr::Options{ Versions[page.Value(Upscaler)], page.Value(UpscaleQuality), page.IsEnabled(FrameGeneration), page.Value(Sharpness) * 0.2f });
        const bool shaders = page.IsEnabled(Shaders);
        const rt::Options rays = {
            .Enabled = AllowsTracing() && page.IsEnabled(RayTracing),
            .Occlusion = page.IsEnabled(Occlusion),
            .Quality = static_cast<std::uint32_t>(page.Value(Quality)),
            .View = static_cast<rt::Debug>(page.Value(DebugView)),
            .Strength = 0.25f * (1 + page.Value(Strength)),
            .Radius = Radii[page.Value(Radius)],
            .Tracing = static_cast<rt::Mode>(page.Value(TracingMode)),
            .JitterCache = page.IsEnabled(JitterCache) && page.Value(Upscaler) != 0 && page.Value(TracingMode) != int(rt::Mode::Full),
            .Shadows = page.IsEnabled(RayShadows),
            .Resample = page.IsEnabled(ResampleLights),
            .Reflections = page.IsEnabled(RayReflections),
            .ReflectionStrength = .01f * page.Value(ReflectionStrength),
            .ReflectionRoughness = .01f * page.Value(ReflectionRoughness),
            .ReflectionDistance = static_cast<float>(page.Value(ReflectionDistance)),
            .Indirect = page.IsEnabled(Indirect),
            .BounceReservoirs = page.IsEnabled(BounceReservoirs),
            .Volume = page.IsEnabled(Volumetric),
            .Rays = static_cast<std::uint32_t>(page.Value(HemisphereRays)),
            .ShareRays = page.IsEnabled(ShareRays),
            .Reach = static_cast<float>(page.Value(BounceDistance)),
            .SVGF = page.IsEnabled(SVGF),
            .FilterAO = page.IsEnabled(FilterAO),
            .FilterGI = page.IsEnabled(FilterGI),
            .Passes = static_cast<std::uint32_t>(page.Value(AOPasses)),
            .AOHistory = static_cast<std::uint32_t>(page.Value(AOHistory)),
            .SparseAO = page.IsEnabled(AOSparse),
            .GIHistory = static_cast<std::uint32_t>(page.Value(GIHistory)),
            .MovingHistory = static_cast<std::uint32_t>(page.Value(MovingHistory)),
            .Timing = page.IsEnabled(GPUTiming),
        };
        auto raster = GetShading();
        if (rays.Lighting() && effects.Available())
        {
            raster.TraceLights = true;
            raster.TraceReflections = rays.Reflects();
            raster.Relight = rays.View == rt::Debug::Off && (rays.Shadows || rays.Indirect) && !page.IsEnabled(OriginalLighting);
            raster.BakedReduction = raster.Relight ? .01f * page.Value(BakedShading) : 0;
            raster.Unbaked = raster.Relight && !page.IsEnabled(LightingSetting(Lightmaps));
            raster.TraceMedium = raster.Relight && rays.Volume;
            raster.ReplaceMaps = raster.TraceReflections && !page.IsEnabled(OriginalReflections);
            // Traced water replaces the water draw and keeps its waves whatever the shading preset.
            raster.TraceWater = raster.TraceReflections && !page.IsEnabled(OriginalWater);
            if (raster.TraceWater)
                raster.Waves = raster.Swell;
            if (rays.Shadows)
                raster.Shadows = raster.Lights = 0;
            if (rays.Indirect)
                raster.Bounce = 0;
            if (rays.Volume)
                raster.Fog = raster.Shafts = 0;
        }
        effects.Configure(raster);
        effects.Configure(rays, page.IsEnabled(LightingSetting(Lightshafts)));
        const std::uint8_t count = shaders ? samples[page.Value(MSAA)] : 1;
        filter.Configure(shaders && page.IsEnabled(SMAA), shaders && page.IsEnabled(Foreground));
        gpu.SetSamples(count, page.IsEnabled(Foreground) ? count : 1);
        constexpr unsigned Distances[] = { 1, 2, 4, 8, 12, 16 };
        visibility.SetDistance(shaders ? Distances[page.Value(Distance)] : 1, rays.Active() && effects.Available() && !page.IsEnabled(ModelLODs));
        visibility.SetReflectionReach(raster.TraceReflections ? rays.ReflectionDistance : 0.f);
        Filtering.store(static_cast<std::uint8_t>(1u << (shaders ? page.Value(Anisotropy) : 0)), std::memory_order_relaxed);
        confirmUntil = {};
        textures.Configure(page.IsEnabled(LightingSetting(Lightmaps)), page.IsEnabled(UseHD), GetTextureOptions());
        textures.SetUnlit(raster.Relight);
    }

    upscale::Options Settings::GetTextureOptions() const
    {
        constexpr int Sizes[] = { 0, 32, 64, 100, 200 };
        constexpr std::uint32_t Workers[] = { 0, 1, 2, 4, 8 };
        return {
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
    }

    void Settings::SelectPreset(std::string_view name)
    {
        const auto recipe = upscale::Options::ParseProfile(name);
        if (!recipe || (recipe->Compressed && !supportsBC7))
            return;
        selecting = true;
        page.Set(Model, static_cast<int>(recipe->Network));
        page.Set(Scale, recipe->Scale - 2);
        page.Set(Augment, recipe->Augment);
        page.Set(FullMips, recipe->FullMips);
        page.Set(Colour, recipe->Colour);
        page.Set(Passes, recipe->Passes);
        page.Set(Mask, recipe->Mask);
        page.Set(MaskPasses, recipe->MaskPasses);
        page.Set(Alpha, recipe->Alpha);
        page.Set(Format, recipe->Compressed ? 0 : 1);
        if (recipe->Compressed)
            page.Set(Effort, recipe->Quality);
        page.Set(UseHD, 1);
        selecting = false;
        confirmUntil = {};
        textures.Configure(page.IsEnabled(LightingSetting(Lightmaps)), true, GetTextureOptions(), true);
    }

    bool Settings::IsAvailable(std::size_t row) const
    {
        if ((row == Fog && !page.IsEnabled(LightsEnabled)) || (row == Opacity && !page.IsEnabled(FadeEnabled)) || (row >= WaveSpeed && row <= WaterReflections && !page.IsEnabled(WavesEnabled)))
            return false;
        if (row == Fade || row == Opacity)
            return page.IsEnabled(Shaders) && effects.CanShade() && page.Value(Preset) != 3;
        if (row > Preset && AllowsTracing() && effects.Available() && page.IsEnabled(RayTracing) && page.Value(DebugView) == 0)
        {
            if (page.IsEnabled(RayShadows) && (row == Shadows || row == Lights || row == Fog || (row >= Resolution && row <= Coverage && (page.IsEnabled(Volumetric) || !page.IsEnabled(ShaftsEnabled)))))
                return false;
            if (page.IsEnabled(Indirect) && (row == Bounce || row == Spread || row == Samples))
                return false;
            if (page.IsEnabled(Volumetric) && (row == Fog || row == Shafts || (row >= Smooth && row <= Extent)))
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
        if ((row == Quality || row == JitterCache) && !page.IsEnabled(Occlusion) && !page.IsEnabled(RayShadows) && !page.IsEnabled(Indirect) && !page.IsEnabled(Volumetric))
            return false;
        if ((row == Strength || row == Radius || row == HemisphereRays) && !page.IsEnabled(Occlusion))
            return false;
        if ((row == ReflectionStrength || row == ReflectionRoughness || row == ReflectionDistance) && !page.IsEnabled(RayReflections))
            return false;
        if ((row == OriginalLighting || row == BakedShading) && (page.Value(DebugView) || (!page.IsEnabled(RayShadows) && !page.IsEnabled(Indirect))))
            return false;
        if (row == BakedShading && page.IsEnabled(OriginalLighting))
            return false;
        if ((row == OriginalReflections || row == OriginalWater) && !page.IsEnabled(RayReflections))
            return false;
        if (row == ModelLODs && !visibility.IsSupported())
            return false;
        if (row == JitterCache && (!effects.CanReconstruct() || !page.Value(Upscaler) || page.Value(TracingMode) == int(rt::Mode::Full)))
            return false;
        // Outside Cached, resampled local light is filtered with the diffuse history.
        if (row == ResampleLights && (!page.IsEnabled(RayShadows) || (page.Value(TracingMode) != int(rt::Mode::Cached) && !page.IsEnabled(Indirect)) ||
                                      (page.IsEnabled(Indirect) && (!page.IsEnabled(SVGF) || !page.IsEnabled(FilterGI)))))
            return false;
        if (row == ShareRays && (!page.IsEnabled(Occlusion) || !page.IsEnabled(Indirect) || page.Value(Quality) < 2 ||
                                 page.Value(TracingMode) != int(rt::Mode::Cached) || !page.IsEnabled(SVGF) || !page.IsEnabled(FilterAO) || !page.IsEnabled(FilterGI) ||
                                 (page.Value(Radius) == 4 && page.Value(BounceDistance) < 3)))
            return false;
        if ((row == BounceDistance || row == BounceReservoirs) && !page.IsEnabled(Indirect))
            return false;
        if (row == SVGF && !page.IsEnabled(Occlusion) && !page.IsEnabled(Indirect))
            return false;
        if (row >= FilterAO && row <= AOSparse && (!page.IsEnabled(SVGF) || !page.IsEnabled(Occlusion) || (row != FilterAO && !page.IsEnabled(FilterAO))))
            return false;
        if (row >= FilterGI && row <= MovingHistory && (!page.IsEnabled(SVGF) || !page.IsEnabled(Indirect) || (row != FilterGI && !page.IsEnabled(FilterGI))))
            return false;
        if (row >= RayTracing)
            return AllowsTracing() && effects.Available() && (row == RayTracing || page.IsEnabled(RayTracing));
        if (row == State || row == ETA)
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
        if (row >= UseHD && row < RayTracing && presets.IsBusy())
            return row == Stop;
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
        if (row == ETA)
            return textures.GetETA();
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
        {
            if (presets.IsBusy())
                presets.Stop();
            else
                textures.Stop();
        }
        if (row == Defaults)
            page.Restore(State, RayTracing);
    }
}
