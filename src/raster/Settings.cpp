#include <foundry/ui/options/OptionCatalog.hpp>
#include <graphics/Setting.hpp>
#include <graphics/Settings.hpp>

namespace graphics
{
    void Settings::AddShaders(foundry::ui::options::OptionPage& raster)
    {
        const auto effect = [&](Setting row, std::initializer_list<Setting> settings)
        {
            auto entry = page.MakeRow(row);
            if (settings.size())
            {
                auto details = std::make_shared<foundry::ui::options::OptionPage>();
                details->Title = entry.GetLabel();
                int order = 0;
                for (auto item : settings)
                    details->Add(page.MakeRow(item), ++order);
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
        options.Strength = page.Value(AmbientStrength) * .01f;
        options.Radius = page.Value(AmbientRadius) * .008f;
        options.Enhanced = page.Value(Preset) != 0;
        options.Saturation = page.Value(Saturation) * .01f;
        options.Shadows = page.Value(Shadows) * .01f;
        options.Reflections = page.Value(Reflections) * .01f;
        options.Bounce = page.Value(Bounce) * .01f;
        options.Lights = page.Value(Lights) * .01f;
        options.Fog = page.Value(Fog) * .01f;
        options.Shafts = page.Value(Shafts) * .01f;
        options.Resolution = page.Value(Resolution);
        options.Softness = page.Value(Softness);
        options.Range = page.Value(Range);
        options.Coverage = page.Value(Coverage) * .01f;
        options.Smooth = page.IsEnabled(Smooth);
        options.Steps = page.Value(Steps);
        options.Density = page.Value(Density) * .01f;
        options.Extent = page.Value(Extent);
        options.March = page.Value(March);
        options.Reach = page.Value(Reach);
        options.Spread = page.Value(Spread);
        options.Samples = page.Value(Samples);
        return options;
    }
}
