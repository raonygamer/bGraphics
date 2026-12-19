#include <graphics/scene/Fixture.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <map>
#include <numbers>
#include <numeric>

namespace graphics::scene
{
    namespace
    {
        constexpr float LampRange = 10.f;           ///< Throw of a compact lamp in metres.
        constexpr float MaxRange = 24.f;            ///< Widest influence of any fixture in metres.
        constexpr float Throw = 1.5f;               ///< Range of a hanging lamp per metre of its drop.
        constexpr float Shade = 1.f;                ///< Depth of a lamp's own fitting, skipped by its drop probe.
        constexpr float Ceiling = 3.5f;             ///< Mounting height of a room lamp above the floor in metres.
        constexpr float Deepest = MaxRange / Throw; ///< Longest drop that still sets a lamp's range.
        constexpr unsigned Spokes = 7;              ///< Rays across a lamp's throw: its axis and a ring around it.
        constexpr float Spread = .61f;              ///< Angle of the ring from the axis in radians, about 35 degrees.
        using Point = Fixture::Point;               ///< Three world components.

        /// @param p First point.
        /// @param q Second point.
        /// @return Difference in the common frame.
        Point Difference(Point p, const Point& q)
        {
            for (unsigned i = 0; i < 3; ++i)
                p[i] -= q[i];
            return p;
        }

        /// @param p Vector to measure.
        /// @return Magnitude in metres.
        float Length(const Point& p)
        {
            return std::sqrt(std::inner_product(p.begin(), p.end(), p.begin(), 0.f));
        }

        /// Weld texture seams by position, preserving the strip winding when a surface is needed.
        /// @tparam Vertex Zone vertex with an XYZ position.
        /// @param vertices One physical stream.
        /// @param triangles Expanded, indexed faces.
        /// @param faces Retain complete triangles instead of unique positions.
        /// @return One index list for each disconnected shape.
        template <typename Vertex>
        std::map<unsigned, std::vector<unsigned>> Connected(std::span<const Vertex> vertices, std::span<const std::uint32_t> triangles, bool faces)
        {
            if (triangles.empty() || triangles.size() % 3 || vertices.size() > 65536)
                return {};
            std::map<Point, unsigned> points;
            std::vector<unsigned> parent(vertices.size());
            std::iota(parent.begin(), parent.end(), 0u);
            const auto root = [&](unsigned i)
            {
                while (i != parent[i])
                {
                    parent[i] = parent[parent[i]];
                    i = parent[i];
                }
                return i;
            };
            std::vector<unsigned> used;
            for (size_t i = 0; i < triangles.size(); i += 3)
            {
                for (auto v : triangles.subspan(i, 3))
                    if (v >= vertices.size() || !(Length(vertices[v].Position) < 100000))
                        return {};
                const auto a = triangles[i], b = triangles[i + 1], c = triangles[i + 2];
                if (vertices[a].Position == vertices[b].Position || vertices[a].Position == vertices[c].Position || vertices[b].Position == vertices[c].Position)
                    continue;
                for (auto v : triangles.subspan(i, 3))
                {
                    const auto [it, added] = points.emplace(vertices[v].Position, v);
                    if (faces || added)
                        used.push_back(v);
                    parent[root(v)] = root(it->second);
                    parent[root(a)] = root(v);
                }
            }

            std::map<unsigned, std::vector<unsigned>> groups;
            for (auto v : used)
                groups[root(v)].push_back(v);
            return groups;
        }

        /// @param value Packed material vertex colour.
        /// @return Sum of the three gradient channels.
        int Brightness(std::uint32_t value)
        {
            return int((value & 255) + ((value >> 8) & 255) + ((value >> 16) & 255));
        }
    }

    bool Fixture::FitTubes(const Point& minimum, const Point& maximum, bool enclosed)
    {
        const auto extent = Difference(maximum, minimum);
        // The long dimension follows the tubes. The thinnest dimension
        // points into the backing, including on the side-mounted local frame.
        std::array<unsigned, 3> order = { 0, 1, 2 };
        std::ranges::sort(order, {}, [&](unsigned i)
        {
            return extent[i];
        });
        const auto [depth, across, along] = order;
        if (!(extent[along] > extent[across] && extent[across] > 2 * extent[depth] && extent[depth] > 0 && extent[along] < 8))
            return false;
        for (unsigned i = 0; i < 3; ++i)
            Position[i] = std::midpoint(minimum[i], maximum[i]);
        // Bare tube meshes occur with both handednesses in a single
        // room. A short local axis provides a separation plane, not a
        // reflector. Use the cylinder centres and let actual roofs block light.
        if (enclosed)
            Position[depth] = minimum[depth] - .002f;
        else
            BeamCosine = 0;
        Axis = {};
        Axis[depth] = -1;
        Tube = {};
        Tube[along] = extent[along] * .5f;
        Aperture = extent[depth] * .5f;
        Spacing = .5f * (extent[across] - extent[depth] * 2 / std::sqrt(3.f));
        Range = LampRange;
        return true;
    }

    bool Fixture::FitLens(std::span<const Point> faces, bool shell)
    {
        if (faces.empty() || faces.size() % 3)
            return false;
        Point area = {}, centre = {};
        float surface = 0;
        for (std::size_t i = 0; i < faces.size(); i += 3)
        {
            const auto a = Difference(faces[i + 1], faces[i]);
            const auto b = Difference(faces[i + 2], faces[i]);
            const Point normal = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
            const float weight = Length(normal);
            for (unsigned j = 0; j < 3; ++j)
            {
                area[j] += normal[j];
                centre[j] += weight * (faces[i][j] + faces[i + 1][j] + faces[i + 2][j]);
            }
            surface += weight;
        }
        // Side faces cancel. A closed decoration or two-sided card has
        // negligible vector area even if it uses the same bulb texture.
        const float projected = Length(area);
        if (shell && surface > .0001f && projected < .2f * surface)
        {
            // An enclosed lantern emits around its axis. A sphere with
            // the same area has the same mean projected area. Each cross
            // product above measures twice its triangle's area.
            for (unsigned j = 0; j < 3; ++j)
                Position[j] = centre[j] / (3 * surface);
            Aperture = std::sqrt(surface / (8 * std::numbers::pi_v<float>));
            Axis = {};
            Range = LampRange;
            return true;
        }
        if (!(projected > .2f * surface && projected > .0001f && projected < 2.f))
            return false;
        Point axis;
        for (unsigned j = 0; j < 3; ++j)
        {
            axis[j] = area[j] / projected;
            centre[j] /= 3 * surface;
        }
        // Shift the disk to the leading plane so a curved cover cannot
        // shadow its own centre. Preserve the aperture's projected area.
        float front = 0;
        for (const auto& vertex : faces)
        {
            const auto offset = Difference(vertex, centre);
            front = std::max(front, std::inner_product(offset.begin(), offset.end(), axis.begin(), 0.f));
        }
        for (unsigned i = 0; i < 3; ++i)
            Position[i] = centre[i] + (front + .002f) * axis[i];
        Axis = axis;
        Aperture = std::sqrt(.5f * projected / std::numbers::pi_v<float>);
        BeamCosine = .5f;
        Range = LampRange;
        return true;
    }

    void Fixture::FindPanels(std::span<const std::byte> vertices, std::span<const std::uint32_t> triangles, std::uint32_t stream, std::vector<Panel>& panels)
    {
        struct PanelVertex
        {
            Fixture::Point Position;
            std::uint32_t Colour;
            std::array<float, 2> UV;
        };

        static_assert(sizeof(PanelVertex) == 24);
        if (vertices.empty() || vertices.size() % sizeof(PanelVertex) || vertices.size() / sizeof(PanelVertex) > 65536)
            return;
        std::vector<PanelVertex> streamData(vertices.size() / sizeof(PanelVertex));
        std::memcpy(streamData.data(), vertices.data(), vertices.size());
        std::vector<Point> faces;
        for (const auto& [key, indices] : Connected<PanelVertex>(streamData, triangles, true))
        {
            if (indices.size() < 6)
                continue;
            const auto& first = streamData[*std::ranges::min_element(indices)];
            int darkest = 765, peak = 0;
            Point low = first.Position, high = first.Position;
            float width = 0;
            faces.clear();
            for (auto index : indices)
            {
                const auto& vertex = streamData[index];
                const int level = Brightness(vertex.Colour);
                darkest = std::min(darkest, level);
                peak = std::max(peak, level);
                for (unsigned i = 0; i < 3; ++i)
                {
                    low[i] = std::min(low[i], vertex.Position[i]);
                    high[i] = std::max(high[i], vertex.Position[i]);
                }
                for (unsigned i = 0; i < 2; ++i)
                    width = std::max(width, std::abs(vertex.UV[i] - first.UV[i]));
                faces.push_back(vertex.Position);
            }
            // Some covers use a constant texel of a door texture, with a
            // darker surround. Reject ordinary panels and large white decals.
            const auto extent = Difference(high, low);
            if (darkest < 3 * 96 || peak < 3 * 232 || std::ranges::max(extent) > 1)
                continue;
            Fixture panel = {};
            const float size = std::ranges::max(extent);
            const bool shell = size <= .3f && std::ranges::min(extent) >= .35f * size && darkest >= 3 * 232 && indices.size() >= 24;
            if ((shell || width <= .02f) && panel.FitLens(faces, shell) && (panel.Axis == Point{} || width <= .02f))
            {
                Point centre;
                for (unsigned i = 0; i < 3; ++i)
                    centre[i] = std::midpoint(low[i], high[i]);
                panels.push_back({ panel, { stream, first.Position }, centre });
            }
        }
    }

    void Fixture::AddPanels(std::vector<Fixture>& lights, std::span<const Panel> panels, std::span<const Fixture> halos, std::vector<PanelKey>& emitting)
    {
        for (const auto& halo : halos)
        {
            const Panel* best = nullptr;
            float nearest = .25f;
            for (const auto& panel : panels)
            {
                const auto delta = Difference(halo.Position, panel.Centre);
                const float distance = Length(delta);
                if (distance >= nearest || distance > panel.Lens.Aperture)
                    continue;
                nearest = distance;
                best = &panel;
            }
            if (best)
            {
                auto light = best->Lens;
                emitting.push_back(best->Key);
                light.Colour = halo.Colour;
                light.Add(lights);
            }
        }
    }

    bool Fixture::Attach(std::vector<Fixture>& lights, bool allowNew) const
    {
        Fixture fitted = *this;
        // One housing can carry several individually destructible heads.
        // A highlight or a second shell of the same head is not a second lamp.
        bool matched = false;
        for (auto it = lights.begin(); it != lights.end();)
        {
            if ((it->Aperture > 0 && it->Axis != Point{}) || Length(Difference(Position, it->Position)) > Aperture + .45f ||
                (it->Axis != Point{} && std::inner_product(Axis.begin(), Axis.end(), it->Axis.begin(), 0.f) < .5f))
            {
                ++it;
                continue;
            }
            if (!matched || it->Range > fitted.Range)
            {
                fitted.Colour = it->Colour;
                fitted.Range = it->Range;
                fitted.Radii = it->Radii;
                if (it->Axis != Point{})
                    fitted.BeamCosine = it->BeamCosine;
            }
            matched = true;
            it = lights.erase(it);
        }
        if (!matched && !allowNew)
            return false;
        lights.push_back(fitted);
        return true;
    }

    void Fixture::FitProjector(const Point& minimum, const Point& maximum, const Matrix& frame)
    {
        if (Skylight || Aperture > 0 || HalfLength <= 0)
            return;
        // The bank light faces model -Z. Its zone strips start behind the
        // glass. The housing itself comes and goes with the game's draw list.
        const float radius = (maximum[1] - minimum[1]) * .5f;
        const float width = maximum[0] - minimum[0];
        if (!(radius > 0 && width > radius && minimum[2] < 0))
            return;
        const Point forward = { -frame[2][0], -frame[2][1], -frame[2][2] };
        const float cosine = std::inner_product(Axis.begin(), Axis.end(), forward.begin(), 0.f);
        if (cosine < .7f)
            return;
        Point offset;
        for (int i = 0; i < 3; ++i)
            offset[i] = Position[i] - HalfLength * Axis[i] - frame[3][i];
        if (Length(offset) > width)
            return;
        const float trim = (-minimum[2] - std::inner_product(offset.begin(), offset.end(), forward.begin(), 0.f)) / cosine;
        if (!(trim > 0 && trim < HalfLength))
            return;
        for (int i = 0; i < 3; ++i)
            Position[i] += trim * .5f * Axis[i];
        Radii[0] = std::lerp(Radii[0], Radii[1], trim / (2 * HalfLength));
        HalfLength -= trim * .5f;
        Range = std::hypot(HalfLength, std::max(Radii[0], Radii[1]));
        Aperture = radius;
    }

    void Fixture::Transform(const Matrix& frame)
    {
        const auto point = Position, axis = Axis, tube = Tube;
        for (unsigned i = 0; i < 3; ++i)
        {
            Position[i] = frame[3][i];
            Axis[i] = 0;
            Tube[i] = 0;
            for (unsigned j = 0; j < 3; ++j)
            {
                Position[i] += point[j] * frame[j][i];
                Axis[i] += axis[j] * frame[j][i];
                Tube[i] += tube[j] * frame[j][i];
            }
        }
        const auto magnitude = Length(Axis);
        if (magnitude > .001f)
            for (auto& v : Axis)
                v /= magnitude;
    }

    void Fixture::Add(std::vector<Fixture>& lights) const
    {
        if (!(Length(Position) < 100000 && Length(Axis) < 1.01f && Length(Colour) > 0 && Length(Colour) < 16))
            return;
        for (auto& other : lights)
        {
            // Adjacent heads on a single pole can break independently.
            if (Object && other.Object && (Object != other.Object || (Parts && other.Parts && !(Parts & other.Parts))))
                continue;
            if (Length(Difference(Position, other.Position)) < .45f)
            {
                // Several fixtures contain both an additive halo and a smaller
                // luminous volume. At equal range the latter locates the bulb.
                const bool bulb = Range == other.Range && Aperture > 0 && Axis == Point{} && other.Axis == Point{} && (!other.Aperture || Aperture < other.Aperture);
                if ((Aperture > 0 && !other.Aperture) || (Range > other.Range && (!other.Aperture || Aperture > 0)) || bulb)
                    other = *this;
                return;
            }
        }
        lights.push_back(*this);
    }

    void Fixture::AddLamps(std::vector<Fixture>& lights, std::span<const Fixture> beams, std::span<const Point> housings)
    {
        if (housings.empty())
            return;

        // Some work lights are part of the zone mesh. Their additive strips
        // fan out from the lens, without a separate bulb or placed model.
        struct Fan
        {
            Point Centre;       ///< Running mean of bright ends.
            Point Axis = {};    ///< Sum of outward directions.
            Point Colour = {};  ///< Integrated strip tint.
            unsigned Count = 0; ///< Number of matching strips.
        };

        std::vector<Fan> fans;
        for (const auto& beam : beams)
        {
            if (beam.Skylight || beam.HalfLength <= 0 || beam.HalfLength > 3 || beam.Radii[0] > .45f)
                continue;
            auto start = beam.Position;
            for (unsigned i = 0; i < 3; ++i)
                start[i] -= beam.Axis[i] * beam.HalfLength;
            auto fan = std::ranges::find_if(fans, [&](const Fan& other)
            {
                return Length(Difference(start, other.Centre)) < .35f;
            });
            if (fan == fans.end())
            {
                if (std::ranges::none_of(housings, [&](const Point& p)
                {
                    return Length(Difference(start, p)) < .2f;
                }))
                    continue;
                fans.push_back({ start });
                fan = std::prev(fans.end());
            }
            ++fan->Count;
            for (unsigned i = 0; i < 3; ++i)
            {
                fan->Centre[i] += (start[i] - fan->Centre[i]) / fan->Count;
                fan->Axis[i] += beam.Axis[i];
                fan->Colour[i] += beam.Colour[i];
            }
        }
        for (const auto& fan : fans)
        {
            const float magnitude = Length(fan.Axis);
            const float peak = std::ranges::max(fan.Colour);
            if (fan.Count < 3 || magnitude < .5f * fan.Count || !(peak > 0))
                continue;
            // Strip opacity controls scattering in air. Recover the tint
            // independently of strip count and clear the lens for shadow rays.
            Fixture lamp = {};
            lamp.Range = LampRange;
            lamp.BeamCosine = magnitude / fan.Count;
            for (unsigned i = 0; i < 3; ++i)
            {
                lamp.Axis[i] = fan.Axis[i] / magnitude;
                lamp.Position[i] = fan.Centre[i] + .12f * lamp.Axis[i];
                lamp.Colour[i] = fan.Colour[i] / peak;
            }
            // Prefer an authored source at the lens or just outside the housing.
            if (std::ranges::none_of(lights, [&](const Fixture& other)
            {
                return Length(Difference(other.Position, fan.Centre)) < .45f || Length(Difference(other.Position, lamp.Position)) < .45f;
            }))
                lamp.Add(lights);
        }
    }

    void Fixture::Aim(std::span<Fixture> lights, std::span<const Fixture> beams)
    {
        // Several strips can fan out from a single bulb. Their axes give the direction of its light.
        for (auto& light : lights)
        {
            if (light.Axis != Point{})
                continue;
            Point direction = {};
            float cosine = 1;
            for (const auto& beam : beams)
            {
                if (beam.Skylight || beam.Radii[0] > .45f || beam.HalfLength <= 0)
                    continue;
                auto offset = Difference(beam.Position, light.Position);
                for (unsigned i = 0; i < 3; ++i)
                    offset[i] -= beam.Axis[i] * beam.HalfLength;
                if (Length(offset) > .45f)
                    continue;
                const float length = 2 * beam.HalfLength;
                cosine = std::min(cosine, length / std::hypot(length, beam.Radii[1]));
                for (unsigned i = 0; i < 3; ++i)
                    direction[i] += beam.Axis[i];
            }
            const float magnitude = Length(direction);
            if (magnitude < .001f)
                continue;
            for (unsigned i = 0; i < 3; ++i)
                light.Axis[i] = direction[i] / magnitude;
            // A streak can span the whole room. The bulb has the same range as a placed lamp.
            light.Range = std::max(light.Range, LampRange);
            light.BeamCosine = cosine;
        }
    }

    void Fixture::Reach(std::span<Fixture> lights, std::span<const Point> positions, std::span<const std::uint32_t> indices)
    {
        /// One ray of a lamp's throw, cut short by the first static surface past its own fitting.
        struct Ray
        {
            std::size_t Lamp;    ///< Index of the lamp among the probed ones.
            Point Origin;        ///< Lamp centre.
            Point Direction;     ///< Unit direction.
            float Cosine;        ///< Alignment with the lamp's axis.
            Point Low;           ///< Smallest corner of the probed segment.
            Point High;          ///< Largest corner of the probed segment.
            float Hit = Deepest; ///< Nearest hit along the ray.
        };

        std::vector<Fixture*> lamps;
        std::vector<Ray> rays;
        for (auto& light : lights)
        {
            if (light.HalfLength > 0 || light.Spacing > 0 || light.Skylight)
                continue;
            const Point axis = light.Axis != Point{} ? light.Axis : Point{ 0, -1, 0 };
            // A frame around the axis for the ring of the cone.
            const Point helper = std::abs(axis[1]) < .9f ? Point{ 0, 1, 0 } : Point{ 1, 0, 0 };
            Point u = { axis[1] * helper[2] - axis[2] * helper[1], axis[2] * helper[0] - axis[0] * helper[2], axis[0] * helper[1] - axis[1] * helper[0] };
            const float norm = Length(u);
            for (auto& c : u)
                c /= norm;
            const Point v = { axis[1] * u[2] - axis[2] * u[1], axis[2] * u[0] - axis[0] * u[2], axis[0] * u[1] - axis[1] * u[0] };
            for (unsigned k = 0; k < Spokes; ++k)
            {
                Ray ray{ lamps.size(), light.Position, axis, 1, {}, {} };
                if (k)
                {
                    const float angle = 2 * std::numbers::pi_v<float> * float(k - 1) / float(Spokes - 1);
                    const float side = std::sin(Spread), across = std::cos(angle) * side, along = std::sin(angle) * side;
                    for (unsigned i = 0; i < 3; ++i)
                        ray.Direction[i] = axis[i] * std::cos(Spread) + u[i] * across + v[i] * along;
                    ray.Cosine = std::cos(Spread);
                }
                for (unsigned i = 0; i < 3; ++i)
                {
                    const float end = ray.Origin[i] + ray.Direction[i] * Deepest;
                    ray.Low[i] = std::min(ray.Origin[i], end);
                    ray.High[i] = std::max(ray.Origin[i], end);
                }
                rays.push_back(ray);
            }
            lamps.push_back(&light);
        }
        if (rays.empty())
            return;
        std::ranges::sort(rays, {}, [](const Ray& ray)
        {
            return ray.Low[0];
        });
        float widest = 0;
        for (const auto& ray : rays)
            widest = std::max(widest, ray.High[0] - ray.Low[0]);

        for (std::size_t i = 0; i + 2 < indices.size(); i += 3)
        {
            const std::array<Point, 3> corner = { positions[indices[i]], positions[indices[i + 1]], positions[indices[i + 2]] };
            Point low = corner[0], high = corner[0];
            for (unsigned axis = 0; axis < 3; ++axis)
                for (const auto& p : corner)
                {
                    low[axis] = std::min(low[axis], p[axis]);
                    high[axis] = std::max(high[axis], p[axis]);
                }
            const auto first = std::ranges::lower_bound(rays, low[0] - widest, {}, [](const Ray& ray)
            {
                return ray.Low[0];
            });
            const auto e1 = Difference(corner[1], corner[0]);
            const auto e2 = Difference(corner[2], corner[0]);
            for (auto ray = first; ray != rays.end() && ray->Low[0] <= high[0]; ++ray)
            {
                if (ray->High[0] < low[0] || ray->High[1] < low[1] || ray->Low[1] > high[1] || ray->High[2] < low[2] || ray->Low[2] > high[2])
                    continue;
                // Moeller-Trumbore, two-sided: the winding of BLACK's strips is not consistent.
                const auto& d = ray->Direction;
                const Point p = { d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0] };
                const float determinant = std::inner_product(e1.begin(), e1.end(), p.begin(), 0.f);
                if (std::abs(determinant) < 1e-9f)
                    continue;
                const auto s = Difference(ray->Origin, corner[0]);
                const float u = std::inner_product(s.begin(), s.end(), p.begin(), 0.f) / determinant;
                if (u < 0 || u > 1)
                    continue;
                const Point q = { s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0] };
                const float v = std::inner_product(d.begin(), d.end(), q.begin(), 0.f) / determinant;
                if (v < 0 || u + v > 1)
                    continue;
                const float t = std::inner_product(e2.begin(), e2.end(), q.begin(), 0.f) / determinant;
                if (t > Shade && t < ray->Hit)
                    ray->Hit = t;
            }
        }

        // The depth of a hit along the axis is the lamp's height above a
        // flat floor at any angle. The median of the cone ignores a gap
        // under a single ray.
        std::vector<std::vector<float>> depths(lamps.size());
        for (const auto& ray : rays)
            if (ray.Hit < Deepest)
                depths[ray.Lamp].push_back(ray.Hit * ray.Cosine);
        const auto median = [](std::vector<float>& values)
        {
            const auto middle = values.begin() + values.size() / 2;
            std::ranges::nth_element(values, middle);
            return *middle;
        };
        std::map<std::uint64_t, std::vector<float>> mounting;
        for (std::size_t i = 0; i < lamps.size(); ++i)
        {
            if (2 * depths[i].size() <= Spokes)
                continue;
            const float height = median(depths[i]);
            auto& light = *lamps[i];
            // The window of the emitter falloff ends at its range. A lamp
            // hung high in a hall must still reach the floor below it.
            light.Range = std::clamp(Throw * height, light.Range, MaxRange);
            if (light.Model)
                mounting[light.Model].push_back(height);
        }

        // Fittings are sized for their mounting: one hung higher than a
        // room's ceiling carries the flux to give the floor below it what a
        // room lamp gives. Every placement of a model in a unit is the same
        // product, so their typical height sets its power, and one placement
        // over a stairwell does not.
        for (auto& [model, heights] : mounting)
        {
            const float height = median(heights);
            if (height <= Ceiling)
                continue;
            const float power = height * height / (Ceiling * Ceiling);
            for (auto* light : lamps)
                if (light->Model == model)
                    for (auto& channel : light->Colour)
                        channel *= power;
        }
    }

    Fixture::Gradient Fixture::Extract(std::span<const Vertex> vertices, std::span<const std::uint32_t> triangles, const Point& colour, bool model, std::vector<Fixture>& output, std::vector<Fixture>* sheets, float opacity, bool sheet, std::vector<Fixture>* halos)
    {
        const auto groups = Connected(vertices, triangles, false);
        bool beam = false;
        const auto firstStrip = sheets ? sheets->size() : 0;
        std::vector<Fixture> candidates;
        // Suppress only whole streams of broad gradients. A mixed batch can
        // contain the small halos of visible bulbs as well as surface lighting.
        bool illumination = !groups.empty() && !model && opacity > 0;
        constexpr float GlowExtent = 1.25f;
        for (const auto& [key, indices] : groups)
        {
            Point minimum = vertices[key].Position, maximum = minimum;
            int dim = 765, bright = 0;
            for (auto v : indices)
            {
                const auto& vertex = vertices[v];
                for (unsigned i = 0; i < 3; ++i)
                {
                    minimum[i] = std::min(minimum[i], vertex.Position[i]);
                    maximum[i] = std::max(maximum[i], vertex.Position[i]);
                }
                const int level = Brightness(vertex.Colour);
                dim = std::min(dim, level);
                bright = std::max(bright, level);
            }
            const auto extent = Difference(maximum, minimum);
            const auto size = std::ranges::max(extent);
            // Foundry layers broad, uniformly coloured light sheets across the
            // sky. These still add light beyond the local emitter fitting range.
            // Keep untagged sky geometry and streams containing small halos.
            illumination &= size > GlowExtent && (sheet || (size <= 80 && dim < bright));
            if (size < .06f || size > 80)
                continue;
            Point top = {}, bottom = {}, capLow = maximum, capHigh = minimum;
            unsigned high = 0, low = 0;
            for (auto v : indices)
            {
                const auto& vertex = vertices[v];
                const int level = Brightness(vertex.Colour);
                const bool light = level >= bright - (bright - dim) / 8;
                const bool dark = level <= dim + (bright - dim) / 8;
                high += light;
                low += dark;
                for (unsigned i = 0; i < 3; ++i)
                {
                    if (light)
                    {
                        capLow[i] = std::min(capLow[i], vertex.Position[i]);
                        capHigh[i] = std::max(capHigh[i], vertex.Position[i]);
                    }
                    top[i] += light ? vertex.Position[i] : 0;
                    bottom[i] += dark ? vertex.Position[i] : 0;
                }
            }
            Fixture result = { {}, colour };
            for (unsigned i = 0; i < 3; ++i)
            {
                top[i] /= high;
                bottom[i] /= low;
                result.Position[i] = (minimum[i] + maximum[i]) * .5f;
            }
            // Some outdoor streams fade at both ends. Their bright and dark
            // centroids coincide. Fit the two caps along the longest dimension
            // and reject flat light pools, broad shells and local halos.
            if (!model && sheets && size >= 8 && extent[1] > .75f && dim * 8 < bright && opacity > 0)
            {
                const auto longest = std::ranges::max_element(extent) - extent.begin();
                Point ends[2] = {};
                unsigned count[2] = {};
                for (auto v : indices)
                {
                    const auto& vertex = vertices[v];
                    if (Brightness(vertex.Colour) > dim + (bright - dim) / 8)
                        continue;
                    const float t = (vertex.Position[longest] - minimum[longest]) / size;
                    if (t > .06f && t < .94f)
                        continue;
                    const unsigned side = t > .5f;
                    ++count[side];
                    for (unsigned i = 0; i < 3; ++i)
                        ends[side][i] += vertex.Position[i];
                }
                if (count[0] && count[1])
                {
                    for (unsigned i = 0; i < 2; ++i)
                        for (auto& component : ends[i])
                            component /= count[i];
                    if (ends[0][1] < ends[1][1])
                        std::swap(ends[0], ends[1]);
                    const auto span = Difference(ends[0], ends[1]);
                    if (span[1] > .75f && Length(span) > .91f * Length(extent))
                    {
                        result.Skylight = true;
                        top = ends[0];
                        bottom = ends[1];
                    }
                }
            }
            const auto axis = Difference(bottom, top);
            const float distance = Length(axis);
            // Treneska's tunnel uses a pair of concentric glare volumes at
            // each wall fitting. Do not turn isolated glare into point lights.
            if (halos && !model && opacity > 0 && size <= GlowExtent && std::ranges::min(extent) >= .5f * size)
                result.Add(*halos);
            const bool directed = distance > size * .35f && size > GlowExtent;
            illumination &= !directed;
            beam |= directed && (sheet || model || size > 2.3f);
            if (directed)
            {
                for (unsigned i = 0; i < 3; ++i)
                    result.Axis[i] = axis[i] / distance;
                for (auto v : indices)
                {
                    const auto offset = Difference(vertices[v].Position, top);
                    const auto along = std::inner_product(offset.begin(), offset.end(), result.Axis.begin(), 0.f);
                    const auto squared = std::inner_product(offset.begin(), offset.end(), offset.begin(), 0.f);
                    auto& radius = result.Radii[along > distance * .5f];
                    radius = std::max(radius, std::sqrt(std::max(0.f, squared - along * along)));
                }
            }
            // A broad beam tapering from an opening is daylight, not a
            // compact projector. The ray scene already contains the frame.
            const bool opening = !model && result.Radii[0] > .5f && result.Radii[0] > result.Radii[1];
            const bool projector = !opening && !result.Skylight && directed && size <= 18.f && distance < 20.f && Length(Difference(capHigh, capLow)) <= 1.5f;
            if (sheet || (sheets && !model && !projector && directed && size > 2.3f))
            {
                if (!sheets || !directed || !(opacity > 0))
                    continue;
                for (unsigned i = 0; i < 3; ++i)
                {
                    result.Position[i] = (top[i] + bottom[i]) * .5f;
                    result.Colour[i] *= std::min(opacity, 1.f) * (float(bright) / (3 * 255));
                }
                const float width = std::ranges::max(result.Radii);
                if (width > .01f)
                {
                    result.HalfLength = distance * .5f;
                    result.Range = std::hypot(result.HalfLength, width);
                    sheets->push_back(result);
                }
                continue;
            }
            // Broad apertures and long sky streaks carry no local light. A compact
            // bright end also identifies portable floodlights in the static mesh.
            if (size > GlowExtent && !projector && !(model && directed))
                continue;
            if (directed)
            {
                for (unsigned i = 0; i < 3; ++i)
                    result.Position[i] = top[i] + .12f * result.Axis[i];
                const float width = std::ranges::max(result.Radii);
                if (width > .01f)
                    result.BeamCosine = distance / std::hypot(distance, width);
            }
            // Tivliz's ceiling fittings, for example, pair a broad glare mesh
            // with a closed 16 cm luminous shell inside an 18 cm housing. Use
            // the inscribed radius of compact volumes. Glare cards are flat.
            if (model && !directed && size <= .3f && std::ranges::min(extent) >= .6f * size)
                result.Aperture = .5f * std::ranges::min(extent);
            result.Range = std::clamp(size * 2.2f, model ? LampRange : 5.f, MaxRange);
            if (projector && !model && sheets)
                candidates.push_back(result);
            else
                result.Add(output);
        }
        if (!candidates.empty())
        {
            // A shaft crossing the boundary of a forest or a skylight can
            // end in a sharp tip. Compare it to the long strips in the same
            // material batch before treating that tip as a powered fitting.
            // A localized fan has a common origin, even with parallel axes.
            const auto strips = std::span(*sheets).subspan(firstStrip);
            Point direction = {};
            Point minimum = {}, maximum = {};
            for (const auto& strip : strips)
            {
                Point start = {};
                for (unsigned i = 0; i < 3; ++i)
                {
                    start[i] = strip.Position[i] - strip.HalfLength * strip.Axis[i];
                    direction[i] += strip.Axis[i];
                }
                if (&strip == strips.data())
                    minimum = maximum = start;
                for (unsigned i = 0; i < 3; ++i)
                {
                    minimum[i] = std::min(minimum[i], start[i]);
                    maximum[i] = std::max(maximum[i], start[i]);
                }
            }
            const float aligned = Length(direction);
            const bool distant = strips.size() >= 3 && Length(Difference(maximum, minimum)) > LampRange && aligned > .9f * strips.size();
            for (const auto& candidate : candidates)
            {
                if (distant && std::inner_product(direction.begin(), direction.end(), candidate.Axis.begin(), 0.f) > .85f * aligned)
                    continue;
                candidate.Add(output);
            }
        }
        if (beam)
            return Gradient::Shaft;
        return illumination ? Gradient::Illumination : Gradient::Other;
    }
}
