#include <graphics/raster/LightSet.hpp>
#include <runner/d3d/D3DLayout.hpp>

#include <algorithm>
#include <cmath>

namespace graphics::raster
{
    namespace
    {
        constexpr float FireRange = 8.f; ///< Metres for a full-size fire.
        constexpr float FireRed = 1.16f; ///< Peak colour channel at mean intensity.
    }

    void LightSet::Insert(scene::Emitter source)
    {
        const auto& p = source.Position;
        const auto finite = [](float v)
        {
            return std::isfinite(v);
        };
        if (!(p[3] > 0) || !std::ranges::all_of(p, finite) || !std::ranges::all_of(source.Colour, finite) || !std::ranges::all_of(source.Cone, finite) || !std::ranges::all_of(source.Shape, finite))
            return;
        if (source.Shape[0] + source.Shape[1] + source.Shape[2] <= 0)
            source.Shape = { 1, 0, 5 / (p[3] * p[3]), 1 };
        if (!std::ranges::contains(Sources, source))
            Sources.push_back(source);
    }

    void LightSet::Add(const Vector& p, const Vector& tint)
    {
        // The fire already accounts for the plume. Preserve a brighter, short-lived blast at the same site.
        const auto brightness = std::max({ tint[0], tint[1], tint[2] }) * tint[3];
        for (const auto& flame : Sources)
        {
            if (flame.Cone[3] != scene::Emitter::Fire || brightness > (1.4f * FireRed / FireRange) * flame.Position[3])
                continue;
            const float x = p[0] - flame.Position[0], y = p[1] - flame.Position[1], z = p[2] - flame.Position[2];
            const float height = std::clamp(y, 0.f, flame.Position[3] * .55f);
            const float width = .2f * flame.Position[3];
            if (x * x + y * y + z * z + height * (height - 2 * y) < width * width)
                return;
        }
        const float radius = brightness >= .8f ? std::min(.6f, p[3] * p[3] * .01f) : 0;
        Insert({ p, { tint[0] * tint[3], tint[1] * tint[3], tint[2] * tint[3], radius } });
    }

    void LightSet::AddFire(Vector origin, bool small, float time)
    {
        const float scale = small ? .5f : 1.f;
        // The title stops submitting billboards outside the frustum. Drive the
        // slow swell and faster flutter from the world clock at each source.
        const float phase = origin[0] * 1.73f + origin[1] * 2.47f + origin[2] * .83f;
        const float pulse = .16f * std::sin(time * 12.7f + phase) + .10f * std::sin(time * 31.3f - phase) + .06f * std::sin(time * 57.9f + phase * 2.f);
        origin[1] += .2f * scale;
        scene::Emitter fire;
        fire.Cone[3] = scene::Emitter::Fire;
        fire.Position = origin;
        fire.Position[3] = FireRange * scale;
        fire.Colour = { FireRed * scale * (1.f + pulse), .70f * scale * (1.f + 1.2f * pulse), .40f * scale * (1.f + 1.4f * pulse), .52f * scale };
        Insert(fire);
    }

    void LightSet::Add(const runner::d3d::layout::Light& light)
    {
        constexpr unsigned Point = 1, Spot = 2;
        if ((light.Type != Point && light.Type != Spot) || !std::isfinite(light.Range))
            return;
        scene::Emitter source = {};
        std::copy_n(light.Position.begin(), 3, source.Position.begin());
        source.Position[3] = std::min(light.Range, 30.f);
        for (int i = 0; i < 3; ++i)
        {
            source.Colour[i] = std::max(light.Diffuse[i], 0.f);
            source.Shape[i] = std::max(light.Attenuation[i], 0.f);
        }
        source.Colour[3] = light.Type == Spot ? std::max(light.Falloff, .01f) : 0;
        source.Shape[3] = std::cos(light.Theta * .5f);
        if (light.Type == Spot)
        {
            auto& axis = source.Cone;
            std::copy_n(light.Direction.begin(), 3, axis.begin());
            const auto length = std::hypot(axis[0], axis[1], axis[2]);
            axis[3] = std::cos(light.Phi * .5f);
            if (!(length >= 1e-6f) || source.Shape[3] < axis[3])
                return;
            for (int i = 0; i < 3; ++i)
                axis[i] /= length;
        }
        Insert(source);
    }
}
