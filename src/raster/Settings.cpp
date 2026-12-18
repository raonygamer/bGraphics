#include <foundry/ui/options/OptionCatalog.hpp>
#include <graphics/Setting.hpp>
#include <graphics/Settings.hpp>

namespace graphics
{
    void Settings::AddShaders(foundry::ui::options::OptionPage& raster)
    {
        const auto control = [this](Setting index)
        {
            switch (index)
            {
            case Saturation:
                return page.MakeSwitchableRow(index, SaturationEnabled);
            case Shadows:
                return page.MakeSwitchableRow(index, ShadowsEnabled);
            case Reflections:
                return page.MakeSwitchableRow(index, ReflectionsEnabled);
            case Bounce:
                return page.MakeSwitchableRow(index, BounceEnabled);
            case Lights:
                return page.MakeSwitchableRow(index, LightsEnabled);
            case Fog:
                return page.MakeSwitchableRow(index, FogEnabled);
            case Shafts:
                return page.MakeSwitchableRow(index, ShaftsEnabled);
            case Waves:
                return page.MakeSwitchableRow(index, WavesEnabled);
            case WaterReflections:
                return page.MakeSwitchableRow(index, WaterReflectionsEnabled);
            case Fade:
                return page.MakeSwitchableRow(index, FadeEnabled);
            case Density:
                return page.MakeSwitchableRow(index, DensityEnabled);
            case WaveSpeed:
                return page.MakeSwitchableRow(index, WaveSpeedEnabled);
            case Opacity:
                return page.MakeSwitchableRow(index, OpacityEnabled);
            default:
                return page.MakeRow(index);
            }
        };
        const auto effect = [&](Setting row, std::initializer_list<Setting> settings)
        {
            auto entry = control(row);
            if (settings.size())
            {
                auto details = std::make_shared<foundry::ui::options::OptionPage>();
                details->Title = entry.GetLabel();
                int order = 0;
                for (auto item : settings)
                    details->Add(control(item), ++order);
                entry.SetDetails(std::move(details));
            }
            raster.Add(std::move(entry), int(row - Preset));
        };
        effect(Preset, {});
        effect(Saturation, {});
        effect(Shadows, { Resolution, Softness, Range, Coverage });
        effect(Reflections, { March, Reach });
        effect(Bounce, { Spread, Samples });
        effect(Lights, { Fog });
        effect(Shafts, { Smooth, Steps, Density, Extent });
        effect(Waves, { WaveSpeed, WaveScale, WaterReflections });
        effect(Fade, { Opacity });
    }

    bool Settings::AllowsTracing() const
    {
        return !page.IsEnabled(Shaders) || page.Value(Preset) == 0 || page.Value(Preset) == 2;
    }

    raster::Options Settings::GetShading() const
    {
        if (!page.IsEnabled(Shaders) || page.Value(Preset) == 3)
            return {};
        const bool rayAO = AllowsTracing() && effects.Available() && page.IsEnabled(RayTracing) && page.IsEnabled(Occlusion);
        raster::Options options = {};
        options.Mode = rayAO ? raster::Occlusion::Off : static_cast<raster::Occlusion>(page.Value(Ambient));
        const auto amount = [this](Setting setting, Setting enabled, float neutral = 0.f)
        {
            return page.IsEnabled(enabled) ? page.Value(setting) * .01f : neutral;
        };
        options.Strength = amount(AmbientStrength, AmbientStrengthEnabled);
        options.Radius = page.Value(AmbientRadius) * .008f;
        options.Enhanced = page.Value(Preset) != 0;
        options.Saturation = amount(Saturation, SaturationEnabled, 1.f);
        options.Shadows = amount(Shadows, ShadowsEnabled);
        options.Reflections = amount(Reflections, ReflectionsEnabled);
        options.Bounce = amount(Bounce, BounceEnabled);
        options.Lights = amount(Lights, LightsEnabled);
        options.Fog = amount(Fog, FogEnabled);
        options.Shafts = amount(Shafts, ShaftsEnabled);
        options.Resolution = page.Value(Resolution);
        options.Softness = page.Value(Softness);
        options.Range = page.Value(Range);
        options.Coverage = page.Value(Coverage) * .01f;
        options.Smooth = page.IsEnabled(Smooth);
        options.Steps = page.Value(Steps);
        options.Density = amount(Density, DensityEnabled);
        options.Extent = page.Value(Extent);
        options.March = page.Value(March);
        options.Reach = page.Value(Reach);
        options.Spread = page.Value(Spread);
        options.Samples = page.Value(Samples);
        options.Waves = amount(Waves, WavesEnabled);
        options.Swell = page.Value(Waves) * .01f;
        options.Speed = amount(WaveSpeed, WaveSpeedEnabled);
        options.Scale = page.Value(WaveScale) * .01f;
        options.Water = page.IsEnabled(WavesEnabled) ? amount(WaterReflections, WaterReflectionsEnabled) : 0;
        options.Fade = amount(Fade, FadeEnabled);
        options.Opacity = page.IsEnabled(FadeEnabled) ? amount(Opacity, OpacityEnabled, 1.f) : 1.f;
        return options;
    }
}
