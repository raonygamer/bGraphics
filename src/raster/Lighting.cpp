#include <algorithm>
#include <cmath>
#include <graphics/raster/Lighting.hpp>
#include <numbers>
#include <numeric>

namespace graphics::raster
{
    namespace
    {
        using Vector = Lighting::Vector; ///< Position or direction.

        /// @param azimuth Degrees from world +X towards +Z.
        /// @param elevation Degrees above the horizon towards +Y.
        /// @return Unit vector towards the distant light.
        Vector Direction(float azimuth, float elevation)
        {
            constexpr float Radians = std::numbers::pi_v<float> / 180;
            const float a = azimuth * Radians, e = elevation * Radians;
            return { std::cos(e) * std::cos(a), std::sin(e), std::cos(e) * std::sin(a), 0 };
        }

        /// Indexed by disc level and zero-based unit. Zero leaves the existing sky resolver in charge.
        /// @note The estimates in docs/lighting/directions.json combine baked shadow boundaries, sky meshes and shafts.
        const Vector Fitted[9][7] = {
            { Direction(30, 35) },                                                                                          // Veblensk
            { Direction(132, 33), Direction(138, 32), Direction(145, 40), Direction(150, 45), Direction(173, 36) },         // Treneska
            {},                                                                                                             // Unused
            { Direction(172, 37), Direction(230, 23), Direction(252, 28), {}, Direction(252, 20) },                         // Naszran Foundry
            { Direction(262, 30) },                                                                                         // Tivliz
            { Direction(164, 20), Direction(158, 31), Direction(163, 18), {}, Direction(122, 45), {}, Direction(179, 50) }, // Naszran Town
            { Direction(120, 35), {}, Direction(120, 35), {}, Direction(120, 35), {}, Direction(120, 35) },                 // Vratska
            { Direction(301, 22), Direction(301, 22), Direction(301, 22) },                                                 // Graznei
            { Direction(72, 48), {}, Direction(152, 35) },                                                                  // Spetriniv
        };

        /// Daytime irradiance and intensity.
        constexpr Vector Day = { 1, .85f, .60f, .4f };
        /// Moonlight irradiance and intensity.
        constexpr Vector Night = { .55f, .70f, 1, .12f };

        /// @param a First vector.
        /// @param b Second vector.
        /// @return Spatial dot product.
        float Dot(const Vector& a, const Vector& b)
        {
            return std::inner_product(a.begin(), a.begin() + 3, b.begin(), 0.f);
        }

        /// @param a First vector.
        /// @param b Second vector.
        /// @return Unit normal to the pair.
        Vector Normal(const Vector& a, const Vector& b)
        {
            Vector n = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0], 0 };
            const auto length = std::sqrt(Dot(n, n));
            for (auto& component : n)
                component /= length;
            return n;
        }
    }

    Lighting::Lighting(const scene::Camera& camera, const Options& options, const Environment& atmosphere, unsigned width, unsigned height)
    {
        const auto& lens = camera.Projection;
        Lens = { 1.f / lens[0], 1.f / lens[1], lens[2], lens[3] };
        Depth = { camera.Depth[1], camera.Depth[0], 0, 0 };
        Viewport = { 0, 0, float(width), float(height) };
        Search = { options.Radius, .15f * float(height), 1, 0 };
        Fog = atmosphere.Fade;
        Fog[1] += Fog[0] * camera.Depth[1];
        Fog[0] *= camera.Depth[0];
        FogColour = atmosphere.Colour;
        Controls = { options.Saturation, options.Strength, 1, 0 };
        if (!options.Enhanced)
            return;
        Strength = { options.Shadows, options.TraceReflections ? 0.f : options.Reflections, options.Bounce, options.HasShafts() ? options.Shafts : 0.f };
        Tuning = { options.Softness, options.Steps, options.Extent, float(options.Smooth) };
        Quality = { options.March, options.Reach, options.Samples, options.Spread };
        Local = { 0, options.Lights, options.Fog, 1.f / 255.f };
        const float x = float((width + 1) / 2), y = float((height + 1) / 2);
        Volume = { x, y, float(width) / x, float(height) / y };
        if (options.Active() && options.Bounce > 0)
            for (unsigned i = 0; i < unsigned(options.Samples); ++i)
            {
                const float angle = float(i) * 2 * std::numbers::pi_v<float> / options.Samples;
                Directions[i / 2][2 * (i % 2)] = std::cos(angle);
                Directions[i / 2][2 * (i % 2) + 1] = std::sin(angle);
            }
    }

    bool Lighting::Sun::SameSource(const Sun& previous) const noexcept
    {
        // A step changes the direction to a finite billboard, even while
        // the same sun or moon lights both views.
        return Centre == previous.Centre && Tint == previous.Tint && (Centre || Direction == previous.Direction);
    }

    Lighting::Sun Lighting::Resolve(const scene::Camera& camera, const scene::Geometry* geometry)
    {
        if (geometry && geometry->LevelID < std::size(Fitted) && geometry->Unit > 0 && unsigned(geometry->Unit) <= std::size(Fitted[0]))
        {
            const auto& direction = Fitted[geometry->LevelID][geometry->Unit - 1];
            if (direction != Vector{})
            {
                // Treneska and Dockyard have moon meshes in their outdoor units.
                const bool moon = geometry->LevelID == 1 || geometry->LevelID == 6;
                return { direction, moon ? Night : Day, moon, std::nullopt };
            }
        }
        const auto& origin = camera.ViewToWorld[3];
        constexpr float Azimuth = -141.34f * std::numbers::pi_v<float> / 180;
        constexpr float Elevation = 51.325f * std::numbers::pi_v<float> / 180;
        Vector sun = { std::cos(Elevation) * std::sin(Azimuth), std::sin(Elevation), std::cos(Elevation) * std::cos(Azimuth), 0 };
        bool moon = false;
        std::optional<std::array<float, 3>> centre;
        float nearest = INFINITY;
        if (geometry)
            for (const auto& unit : geometry->Units)
            {
                if (!unit)
                    continue;
                if (unit->Celestial)
                {
                    Vector direction = {};
                    for (int i = 0; i < 3; ++i)
                        direction[i] = (*unit->Celestial)[i] - origin[i];
                    const float length = std::sqrt(Dot(direction, direction));
                    if (length > .001f && length < nearest)
                    {
                        nearest = length;
                        centre = unit->Celestial;
                        moon = unit->Moon;
                        for (int i = 0; i < 3; ++i)
                            sun[i] = direction[i] / length;
                    }
                }
            }
        return { sun, moon ? Night : Day, moon, centre };
    }

    Lighting::Rows Lighting::Illuminate(const scene::Camera& camera, const Options& options, const scene::Geometry* geometry)
    {
        const auto& origin = camera.ViewToWorld[3];
        const auto sky = Resolve(camera, geometry);
        const auto& sun = sky.Direction;
        World = camera.ViewToWorld;
        for (int i = 0; i < 3; ++i)
            Light[i] = Dot(sun, camera.ViewToWorld[i]);
        Light[3] = 1;
        Colour = sky.Tint;
        Map = { 0, float(options.Resolution), (sky.Moon ? .008f : .012f) * options.Density, sky.Moon ? .18f : .65f };

        if (!options.CastsShadows())
            return {};
        const Vector seed = std::abs(sun[1]) > .95f ? Vector{ 1, 0, 0, 0 } : Vector{ 0, 1, 0, 0 };
        const auto right = Normal(seed, sun);
        const Vector axes[] = { right, Normal(sun, right), { -sun[0], -sun[1], -sun[2], 0 } };
        Rows world = {};
        for (int layer = 0; layer < 2; ++layer)
        {
            const float extent = options.Range * (layer ? 1.f : .25f);
            const float texel = 2 * extent / Map[1];
            const float focus = layer ? 0.f : extent * (2.f / 3.f);
            for (int row = 0; row < 3; ++row)
            {
                const float scale = row == 2 ? 1.f / 400.f : 1.f / extent;
                const float centre = Dot(axes[row], origin) + Dot(axes[row], camera.ViewToWorld[2]) * focus;
                const auto index = layer * 3 + row;
                auto& matrix = world[index];
                for (int i = 0; i < 3; ++i)
                    matrix[i] = axes[row][i] * scale;
                matrix[3] = row == 2 ? .5f - centre * scale : -std::round(centre / texel) * texel * scale;
                for (int i = 0; i < 4; ++i)
                    Shadow[index][i] = Dot(matrix, camera.ViewToWorld[i]);
                Shadow[index][3] += matrix[3];
            }
        }
        return world;
    }
}
