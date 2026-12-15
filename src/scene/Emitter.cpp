#include <graphics/scene/Emitter.hpp>

#include <algorithm>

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
                return;
            }
            leaf.Shape = { 1, 0, 5 / (range * range), 1 };
            if (light.Axis != Fixture::Point{})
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
                low[i] = std::min(low[i], v - fixture.Range);
                high[i] = std::max(high[i], v + fixture.Range);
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
