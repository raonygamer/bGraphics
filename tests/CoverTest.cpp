#include <graphics/scene/Emitter.hpp>
#include <runner/tests/Suite.hpp>

#include <algorithm>
#include <bit>
#include <cmath>

namespace
{
    using graphics::scene::Cover;
    using graphics::scene::Fixture;

    /// Triangle soup of one fitting hung from a ceiling, as the zone stores it.
    struct Housing
    {
        std::vector<Fixture::Point> Positions; ///< World-space corners.
        std::vector<std::uint32_t> Indices;    ///< Triangle list.
        Fixture::Matrix Frame;                 ///< Placement shared with the tubes.

        /// Add a horizontal quad.
        /// @param low Corner in the fitting's frame.
        /// @param high Opposite corner at the same height.
        void Quad(const Fixture::Point& low, const Fixture::Point& high)
        {
            const auto first = static_cast<std::uint32_t>(Positions.size());
            for (const auto& p : { low, Fixture::Point{ high[0], low[1], low[2] }, high, Fixture::Point{ low[0], low[1], high[2] } })
            {
                Fixture::Point q;
                for (unsigned i = 0; i < 3; ++i)
                    q[i] = p[0] * Frame[0][i] + p[1] * Frame[1][i] + p[2] * Frame[2][i] + Frame[3][i];
                Positions.push_back(q);
            }
            for (const auto i : { 0u, 1u, 2u, 0u, 2u, 3u })
                Indices.push_back(first + i);
        }

        /// Add the rim of the opening, its ceiling and an unrelated beam above.
        void AddRim()
        {
            Quad({ -.194f, .0007f, -.834f }, { -.164f, .0007f, .853f });
            Quad({ .149f, .0007f, -.834f }, { .179f, .0007f, .853f });
            Quad({ -.194f, .0007f, -.871f }, { .179f, .0007f, -.834f });
            Quad({ -.194f, .0007f, .853f }, { .179f, .0007f, .89f });
            Quad({ -3, .0015f, -3 }, { 3, .0015f, -1 });
            Quad({ -3, -.3f, -3 }, { 3, -.3f, 3 });
        }
    };

    /// @param a Measured distance.
    /// @param b Expected distance.
    /// @return Whether they agree within half a millimetre.
    bool Near(float a, float b)
    {
        return std::abs(a - b) < .0005f;
    }
}

/// @return Zero if the opening and louvre of a strip light are measured in any placement and reach the packed record.
static int Run()
{
    // Dimensions of the louvred strips in Tivliz Asylum, in metres.
    for (const bool turned : { false, true })
    {
        Housing fitting = {};
        fitting.Frame = { { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { -330, 12.7f, -2, 1 } } };
        if (turned)
        {
            fitting.Frame[0] = { 0, 0, -1, 0 };
            fitting.Frame[2] = { 1, 0, 0, 0 };
        }
        Fixture light = { {}, { 1, 1, 1 } };
        if (!light.FitTubes({ -.0856f, .023f, -.7646f }, { .1001f, .0763f, .8065f }))
            return 1;
        light.Transform(fitting.Frame);

        // An open housing has a rim alone. A bare ceiling has neither.
        fitting.Quad({ -3, .0015f, -3 }, { 3, .0015f, 3 });
        std::array lights = { light };
        Cover::Fit(lights, fitting.Positions, fitting.Indices);
        if (lights[0].Housing != Cover{})
            return 2;
        fitting.Positions.clear();
        fitting.Indices.clear();
        fitting.AddRim();
        Cover::Fit(lights, fitting.Positions, fitting.Indices);
        if (lights[0].Housing.Screened != 0 || !Near(lights[0].Housing.Depth, .04895f))
            return 3;
        for (int i = 0; i < 11; ++i)
            fitting.Quad({ -.1772f, .0062f, -.7711f + .15f * i }, { .1513f, .0062f, -.7565f + .15f * i });
        Cover::Fit(lights, fitting.Positions, fitting.Indices);
        const auto& cover = lights[0].Housing;
        // Across runs along cross(Axis, Tube), towards -X of the fitting.
        if (!Near(cover.Depth, .04895f) || !Near(cover.Across[0], .149f - .00725f) || !Near(cover.Across[1], .164f + .00725f) ||
            !Near(cover.Along[0], .834f + .02095f) || !Near(cover.Along[1], .853f - .02095f) || std::abs(cover.Screened - .098f) > .003f)
            return 4;

        // A saved copy of the light carries no geometry of its own.
        std::array saved = { light, light };
        saved[1].Position[0] += .5f;
        Cover::Match(saved, lights);
        if (saved[0].Housing != cover || saved[1].Housing != Cover{})
            return 5;

        std::vector<graphics::scene::Emitter> tree;
        graphics::scene::Emitter::Build(saved, tree);
        const auto covered = std::ranges::find(tree, light.Position[0], [](const auto& leaf)
        {
            return leaf.Position[0];
        });
        if (tree.size() != 3 || covered == tree.end() || !std::ranges::all_of(covered->Cone, [](float v)
        {
            return std::isfinite(v);
        }))
            return 6;
        const auto half = [&](unsigned word, unsigned shift)
        {
            return (std::bit_cast<std::uint32_t>(covered->Cone[word]) >> shift) & 0xffff;
        };
        if (!(half(3, 16) & 0x8000) || ((half(3, 16) >> 8) & 0x7f) != static_cast<unsigned>(light.BeamCosine * Cover::Cosines + .5f) || std::abs((half(3, 16) & 0xff) / float(Cover::Screens) - cover.Screened) > .002f || !Near(half(1, 0) / Cover::Units, cover.Across[0]) || !Near(half(2, 16) / Cover::Units, cover.Along[1]) || !Near(half(3, 0) / Cover::Units, cover.Depth))
            return 7;
        // The downward axis unfolds from the edge of the octahedron.
        if (half(0, 0) != Cover::Shares / 2 || half(0, 16) != 0)
            return 8;

        // A tilted housing must still clip both ends, and the ray must
        // stop outside the entire grille. The tubes stay in their frame.
        for (auto& vertex : fitting.Positions)
        {
            const auto along = turned ? vertex[0] - fitting.Frame[3][0] : vertex[2] - fitting.Frame[3][2];
            vertex[1] += .0035f * along;
        }
        lights[0] = light;
        Cover::Fit(lights, fitting.Positions, fitting.Indices);
        if (!Near(cover.Depth, .04895f + .0035f * .871f) || !Near(cover.Across[0], .149f - .00725f) || !Near(cover.Across[1], .164f + .00725f) ||
            !Near(cover.Along[0], .834f + .02095f) || !Near(cover.Along[1], .853f - .02095f) || std::abs(cover.Screened - .098f) > .003f)
            return 9;
    }
    return 0;
}

static const runner::tests::Suite Test(BRUNNER_TEST_NAME, Run);
