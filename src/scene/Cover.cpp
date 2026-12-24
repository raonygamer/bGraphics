#include <graphics/scene/Cover.hpp>
#include <graphics/scene/Fixture.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <numeric>
#include <optional>

namespace graphics::scene
{
    namespace
    {
        using Point = Fixture::Point; ///< Three components in metres.

        /// Bounds of one triangle in the frame of a pair: across, outwards and along.
        struct Bounds
        {
            Point Low;  ///< Smallest coordinates.
            Point High; ///< Largest coordinates.
        };

        /// One enclosed pair and the flat faces parallel to its tubes.
        struct Probe
        {
            Fixture* Light;             ///< Source to complete.
            Point Centre;               ///< Middle of the two tube axes.
            std::array<Point, 3> Frame; ///< Rows across, outwards and along.
            float Half;                 ///< Half of the tube length.
            std::vector<Bounds> Faces;  ///< Candidate bars and rim.

            /// @param light Enclosed pair with a measured radius.
            explicit Probe(Fixture& light) :
                Light(&light)
            {
                const auto& t = light.Tube;
                const auto& n = light.Axis;
                Half = std::hypot(t[0], t[1], t[2]);
                const Point along = { t[0] / Half, t[1] / Half, t[2] / Half };
                Frame = { Point{ n[1] * along[2] - n[2] * along[1], n[2] * along[0] - n[0] * along[2], n[0] * along[1] - n[1] * along[0] }, n, along };
                // FitTubes places an enclosed pair two millimetres in front of the glass.
                for (unsigned i = 0; i < 3; ++i)
                    Centre[i] = light.Position[i] - n[i] * (light.Aperture + .002f);
            }

            /// Keep a triangle if it is flat, parallel to the tubes and in front of them.
            /// @param triangle World-space corners.
            void Add(const std::array<Point, 3>& triangle)
            {
                Bounds face;
                for (unsigned axis = 0; axis < 3; ++axis)
                {
                    std::array<float, 3> v = {};
                    for (unsigned i = 0; i < 3; ++i)
                        for (unsigned j = 0; j < 3; ++j)
                            v[i] += (triangle[i][j] - Centre[j]) * Frame[axis][j];
                    const auto [low, high] = std::ranges::minmax(v);
                    face.Low[axis] = low;
                    face.High[axis] = high;
                }
                // The placed pair and the baked housing can be slightly
                // skewed. Tivliz has a 6 mm rise along a 1.69 m rim.
                // Allow that slope on the rails, keeping the flatness
                // test for bars, sockets and the short end faces.
                const float span = face.High[2] - face.Low[2];
                const bool rail = span > Half && face.High[0] - face.Low[0] < .1f;
                const float tolerance = rail ? std::max(.004f, .01f * span) : .004f;
                if (face.High[1] - face.Low[1] < tolerance && face.Low[1] > .3f * Light->Aperture && face.High[1] < .2f)
                    Faces.push_back(face);
            }

            /// @return The housing, if its rim or louvre can be told apart from the surroundings.
            std::optional<Cover> Measure()
            {
                const float spacing = Light->Spacing;
                const auto depth = [](const Bounds& face)
                {
                    return std::midpoint(face.Low[1], face.High[1]);
                };

                // Bars are narrow and cross both tubes. The rim is as narrow past either end.
                const auto rest = std::ranges::partition(Faces, [&](const Bounds& face)
                {
                    const float width = face.High[2] - face.Low[2];
                    return width > .003f && width < .06f && face.Low[0] < -spacing && face.High[0] > spacing && std::abs(std::midpoint(face.Low[2], face.High[2])) < Half;
                });
                const std::span bars(Faces.begin(), rest.begin());
                const bool louvred = bars.size() >= 3;
                Cover cover;
                float plane = 0;
                if (louvred)
                {
                    std::ranges::nth_element(bars, bars.begin() + bars.size() / 2, {}, depth);
                    plane = depth(bars[bars.size() / 2]);
                    std::ranges::sort(bars, {}, [](const Bounds& face)
                    {
                        return face.Low[2];
                    });
                    // Two triangles share each bar, and a few bars are doubled.
                    float end = -Half, hidden = 0;
                    cover.Across = { Cover::Unbounded, Cover::Unbounded };
                    for (const auto& bar : bars)
                    {
                        hidden += std::max(0.f, std::min(bar.High[2], Half) - std::max(bar.Low[2], end));
                        end = std::clamp(bar.High[2], end, Half);
                        cover.Across[0] = std::min(cover.Across[0], -bar.Low[0]);
                        cover.Across[1] = std::min(cover.Across[1], bar.High[0]);
                        if (std::abs(depth(bar) - plane) <= .02f)
                            cover.Depth = std::max(cover.Depth, bar.High[1]);
                    }
                    cover.Screened = std::min(.5f, hidden / (2 * Half));
                }

                // The rim has one long narrow face on each side of the tubes, in one plane.
                float width = .6f;
                bool rimmed = false;
                float back = plane, front = cover.Depth;
                for (const auto& left : rest)
                    for (const auto& right : rest)
                    {
                        const auto side = [&](const Bounds& face)
                        {
                            return face.High[0] - face.Low[0] < .1f && std::min(face.High[2], Half) - std::max(face.Low[2], -Half) > Half;
                        };
                        const float gap = right.Low[0] - left.High[0];
                        if (left.High[0] > -spacing || right.Low[0] < spacing || gap >= width || std::abs(depth(left) - depth(right)) > .003f || (louvred && std::abs(depth(left) - plane) > .02f) || !side(left) || !side(right))
                            continue;
                        width = gap;
                        rimmed = true;
                        cover.Across = { -left.High[0], right.Low[0] };
                        back = std::min(left.Low[1], right.Low[1]);
                        front = std::max(left.High[1], right.High[1]);
                    }
                if (!rimmed && !louvred)
                    return {};

                // The opening already accounts for the grille. Stop the
                // visibility ray at its outer face so it cannot hit it again.
                cover.Depth = std::max(cover.Depth, front);
                cover.Along = { Cover::Unbounded, Cover::Unbounded };
                for (const auto& face : rest)
                {
                    if (depth(face) < back - .003f || depth(face) > front + .003f || face.Low[0] > spacing || face.High[0] < -spacing)
                        continue;
                    if (face.High[2] < -.8f * Half)
                    {
                        cover.Along[0] = std::min(cover.Along[0], -face.High[2]);
                        cover.Depth = std::max(cover.Depth, face.High[1]);
                    }
                    else if (face.Low[2] > .8f * Half)
                    {
                        cover.Along[1] = std::min(cover.Along[1], face.Low[2]);
                        cover.Depth = std::max(cover.Depth, face.High[1]);
                    }
                }
                return cover;
            }
        };
    }

    void Cover::Fit(std::span<Fixture> fixtures, std::span<const std::array<float, 3>> positions, std::span<const std::uint32_t> indices)
    {
        std::vector<Probe> probes;
        float reach = 0;
        for (auto& light : fixtures)
            if (light.Spacing > 0 && light.Aperture > 0 && light.BeamCosine > 0 && light.Tube != Point{})
            {
                // Rim faces are at most as long as the fitting.
                reach = std::max(reach, probes.emplace_back(light).Half + .5f);
            }
        if (probes.empty())
            return;
        const auto coordinate = [](const Probe& probe)
        {
            return probe.Centre[0];
        };
        std::ranges::sort(probes, {}, coordinate);
        for (std::size_t i = 0; i + 2 < indices.size(); i += 3)
        {
            const auto& first = positions[indices[i]];
            for (auto probe = std::ranges::lower_bound(probes, first[0] - reach, {}, coordinate); probe != probes.end() && probe->Centre[0] < first[0] + reach; ++probe)
                if (std::abs(first[1] - probe->Centre[1]) < reach && std::abs(first[2] - probe->Centre[2]) < reach)
                    probe->Add({ first, positions[indices[i + 1]], positions[indices[i + 2]] });
        }
        for (auto& probe : probes)
            if (const auto cover = probe.Measure())
                probe.Light->Housing = *cover;
    }

    void Cover::Match(std::span<Fixture> lights, std::span<const Fixture> measured)
    {
        constexpr float Tolerance = .02f;
        const auto close = [](const Point& p, const Point& q)
        {
            return std::hypot(p[0] - q[0], p[1] - q[1], p[2] - q[2]) < Tolerance;
        };
        for (auto& light : lights)
        {
            if (light.Spacing <= 0 || light.Aperture <= 0 || light.BeamCosine <= 0)
                continue;
            for (const auto& source : measured)
                if (source.Housing.Depth > 0 && close(light.Position, source.Position) && close(light.Tube, source.Tube) && close(light.Axis, source.Axis))
                {
                    light.Housing = source.Housing;
                    break;
                }
        }
    }

    std::array<float, 4> Cover::Pack(const std::array<float, 3>& axis, float beam) const
    {
        const auto pair = [](std::uint32_t low, std::uint32_t high)
        {
            return std::bit_cast<float>(low | (high << 16));
        };
        const auto length = [](float metres)
        {
            return static_cast<std::uint32_t>(std::clamp(metres, 0.f, Unbounded) * Units + .5f);
        };
        // Fold the lower half of an octahedron over the upper.
        const float sum = std::abs(axis[0]) + std::abs(axis[1]) + std::abs(axis[2]);
        std::array<float, 2> map = { axis[0] / sum, axis[1] / sum };
        if (axis[2] < 0)
            map = { std::copysign(1 - std::abs(map[1]), map[0]), std::copysign(1 - std::abs(map[0]), map[1]) };
        const auto share = [](float v)
        {
            return static_cast<std::uint32_t>(std::clamp(v, 0.f, 1.f) * Shares + .5f);
        };
        return {
            pair(share(map[0] * .5f + .5f), share(map[1] * .5f + .5f)),
            pair(length(Across[0]), length(Across[1])),
            pair(length(Along[0]), length(Along[1])),
            pair(length(Depth), 0x8000u | (static_cast<std::uint32_t>(std::clamp(beam, 0.f, 1.f) * Cosines + .5f) << 8) | static_cast<std::uint32_t>(std::clamp(Screened, 0.f, .5f) * Screens + .5f))
        };
    }
}
