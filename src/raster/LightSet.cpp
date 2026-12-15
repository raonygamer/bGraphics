#include <graphics/raster/LightSet.hpp>
#include <runner/d3d/D3DLayout.hpp>

#include <algorithm>
#include <cmath>

namespace graphics::raster
{
    namespace
    {
        /// @param camera Current eye transform.
        /// @param value World coordinates.
        /// @param translate Whether to apply camera translation.
        /// @return Eye coordinates without a fourth component.
        LightSet::Vector Transform(const scene::Camera& camera, const float* value, bool translate)
        {
            const auto& m = camera.WorldToView;
            LightSet::Vector result = {};
            for (int i = 0; i < 3; ++i)
                result[i] = value[0] * m[0][i] + value[1] * m[1][i] + value[2] * m[2][i] + (translate ? m[3][i] : 0);
            return result;
        }
    }

    void LightSet::Insert(Source source, float weight) noexcept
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
        source.Score = (p[0] * p[0] + p[1] * p[1] + p[2] * p[2]) / std::max(1.f, weight);
        if (!finite(source.Score))
            return;
        unsigned next = 0;
        while (next < Count && Sources[next].Score <= source.Score)
        {
            const auto& old = Sources[next];
            if (old.Position == p && old.Colour == source.Colour && old.Cone == source.Cone && old.Shape == source.Shape)
                return;
            ++next;
        }
        if (next == Sources.size())
            return;
        if (Count < Sources.size())
            ++Count;
        for (auto i = Count - 1; i > next; --i)
            Sources[i] = Sources[i - 1];
        Sources[next] = source;
    }

    void LightSet::Add(const scene::Camera& camera, const Vector& point, const Vector& tint) noexcept
    {
        auto p = Transform(camera, point.data(), true);
        p[3] = point[3];
        if (p[2] + p[3] <= 0)
            return;
        Insert({ p, { tint[0] * tint[3], tint[1] * tint[3], tint[2] * tint[3], 1 } }, tint[3]);
    }

    void LightSet::Add(const scene::Camera& camera, const scene::Fixture& fixture) noexcept
    {
        Source source = {};
        auto& p = source.Position;
        p = Transform(camera, fixture.Position.data(), true);
        p[3] = fixture.Range;
        if (p[2] + p[3] <= 0 || p[2] > 100)
            return;
        for (unsigned i = 0; i < 3; ++i)
            source.Colour[i] = fixture.Colour[i];
        source.Colour[3] = 1;
        if (fixture.Axis != scene::Fixture::Point{})
        {
            source.Cone = Transform(camera, fixture.Axis.data(), false);
            source.Cone[3] = .36f;
            source.Shape = { 1, 0, 5 / (p[3] * p[3]), .83f };
        }
        Insert(source, 1);
    }

    void LightSet::Add(const scene::Camera& camera, const runner::d3d::layout::Light& light) noexcept
    {
        constexpr unsigned Point = 1, Spot = 2;
        if ((light.Type != Point && light.Type != Spot) || !std::isfinite(light.Range))
            return;
        Source source = {};
        source.Position = Transform(camera, light.Position.data(), true);
        source.Position[3] = std::min(light.Range, 30.f);
        if (source.Position[2] + light.Range <= 0)
            return;
        for (int i = 0; i < 3; ++i)
        {
            source.Colour[i] = std::max(light.Diffuse[i], 0.f);
            source.Shape[i] = std::max(light.Attenuation[i], 0.f);
        }
        source.Colour[3] = std::max(light.Falloff, .01f);
        source.Shape[3] = std::cos(light.Theta * .5f);
        if (light.Type == Spot)
        {
            auto& axis = source.Cone;
            axis = Transform(camera, light.Direction.data(), false);
            const auto length = std::hypot(axis[0], axis[1], axis[2]);
            axis[3] = std::cos(light.Phi * .5f);
            if (!(length >= 1e-6f) || source.Shape[3] < axis[3])
                return;
            for (int i = 0; i < 3; ++i)
                axis[i] /= length;
        }
        Insert(source, 1);
    }
}
