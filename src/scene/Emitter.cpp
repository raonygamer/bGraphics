#include <graphics/scene/Emitter.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace graphics::scene
{
    void Emitter::Build(std::span<Fixture> fixtures, std::vector<Emitter>& tree)
    {
        if (fixtures.empty())
            return;
        if (fixtures.size() == 1)
        {
            const auto& light = fixtures.front();
            const float range = light.Range;
            auto& leaf = tree.emplace_back();
            std::ranges::copy(light.Position, leaf.Position.begin());
            std::ranges::copy(light.Colour, leaf.Colour.begin());
            leaf.Position[3] = range;
            if (light.HalfLength > 0)
            {
                std::ranges::copy(light.Axis, leaf.Cone.begin());
                leaf.Cone[3] = light.HalfLength;
                std::ranges::copy(light.Radii, leaf.Shape.begin());
                leaf.Shape[2] = light.Aperture;
                leaf.Shape[3] = light.Skylight ? 1.f : 0.f;
                return;
            }
            leaf.Shape = { 1, 0, 5 / (range * range), 1 };
            if (light.Axis == Fixture::Point{})
                leaf.Colour[3] = light.Aperture;
            else
            {
                std::ranges::copy(light.Axis, leaf.Cone.begin());
                // Surfaces receive the penumbra beyond the bright core visible in the air.
                leaf.Cone[3] = std::min(.36f, light.BeamCosine);
                leaf.Shape[3] = light.BeamCosine;
                leaf.Colour[3] = 1;
                if (light.Spacing > 0)
                {
                    std::ranges::copy(light.Tube, leaf.Shape.begin());
                    leaf.Colour[3] = -light.Spacing;
                    if (light.Aperture > 0)
                    {
                        // Two cylindrical emitters, each projecting length times
                        // diameter. Calibrate equal radiance against the compact
                        // 16 cm luminous shell. The raster path uses its own gain.
                        constexpr float ReferenceArea = std::numbers::pi_v<float> * .08f * .08f;
                        const auto& span = light.Tube;
                        const float area = 8 * std::hypot(span[0], span[1], span[2]) * light.Aperture;
                        if (area > 0)
                        {
                            leaf.Cone[3] = light.BeamCosine;
                            leaf.Shape[3] = -area / ReferenceArea;
                        }
                    }
                }
            }
            return;
        }

        auto low = fixtures.front().Position, high = low;
        auto minimum = low, maximum = high;
        for (const auto& fixture : fixtures)
            for (unsigned i = 0; i < 3; ++i)
            {
                const auto v = fixture.Position[i];
                float before = fixture.Range, after = fixture.Range;
                const float direction = fixture.Axis[i];
                if (fixture.HalfLength > 0)
                {
                    // The beam cannot extend beyond either end plus its widest radius.
                    const float radius = std::max({ .025f, fixture.Radii[0], fixture.Radii[1] });
                    before = after = std::min(fixture.Range, std::abs(direction) * fixture.HalfLength + radius + .001f);
                }
                else if (direction != 0 && fixture.BeamCosine >= 0)
                {
                    // A directed lamp only reaches the front hemisphere. Keep
                    // the one-metre luminous cap used by the volume integral.
                    const float a = fixture.Axis[(i + 1) % 3], b = fixture.Axis[(i + 2) % 3];
                    const float side = a * a + b * b;
                    const float extent = fixture.Range * std::sqrt(side / (side + direction * direction));
                    (direction > 0 ? before : after) = std::min(fixture.Range, std::max(1.f, extent + .001f));
                }
                low[i] = std::min(low[i], v - before);
                high[i] = std::max(high[i], v + after);
                minimum[i] = std::min(minimum[i], v);
                maximum[i] = std::max(maximum[i], v);
            }
        unsigned axis = 0;
        for (unsigned i = 1; i < 3; ++i)
            if (maximum[i] - minimum[i] > maximum[axis] - minimum[axis])
                axis = i;
        const auto middle = fixtures.size() / 2;
        std::ranges::nth_element(fixtures, fixtures.begin() + middle, {}, [axis](const Fixture& light)
        {
            return light.Position[axis];
        });
        const auto parent = tree.size();
        tree.emplace_back();
        Build(fixtures.first(middle), tree);
        Build(fixtures.subspan(middle), tree);
        auto& branch = tree[parent];
        std::ranges::copy(low, branch.Position.begin());
        std::ranges::copy(high, branch.Colour.begin());
        branch.Position[3] = -static_cast<float>(tree.size() - parent);
    }
}
