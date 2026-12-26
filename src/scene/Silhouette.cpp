#include <graphics/scene/Silhouette.hpp>

#include <algorithm>
#include <cmath>
#include <runner/package/Input.hpp>

namespace graphics::scene
{
    namespace
    {
        using Point = Silhouette::Point; ///< Vertex of the cutout mesh.

        /// Start of a mesh file.
        struct Header
        {
            std::uint32_t Width;   ///< Texels in a row of the picture.
            std::uint32_t Height;  ///< Rows of the picture.
            std::uint64_t Hash;    ///< FNV-1a of its opacity.
            std::uint32_t Points;  ///< Mesh points.
            std::uint32_t Indices; ///< Three for each triangle.
        };

        constexpr std::uint32_t MaxCount = 1u << 20; ///< Largest accepted point or index count.

        /// @param a First vector.
        /// @param b Second vector.
        /// @return Signed area of the parallelogram between them.
        float Cross(const Point& a, const Point& b)
        {
            return a[0] * b[1] - a[1] * b[0];
        }

        /// @param a Point.
        /// @param b Point subtracted from it.
        /// @return Difference.
        Point Subtract(const Point& a, const Point& b)
        {
            return { a[0] - b[0], a[1] - b[1] };
        }

        /// @param point Weights of a point.
        /// @param corner Corner of the card.
        /// @return Share of that corner, negative beyond the edge across from it.
        float GetShare(const Point& point, unsigned corner)
        {
            return corner ? point[corner - 1] : 1 - point[0] - point[1];
        }

        /// Cuts off what lies beyond one edge of the card.
        /// @param polygon Convex polygon in weights.
        /// @param corner Corner across from the edge.
        /// @return What remains, empty if nothing does.
        std::vector<Point> Clip(const std::vector<Point>& polygon, unsigned corner)
        {
            std::vector<Point> kept;
            for (std::size_t i = 0; i < polygon.size(); ++i)
            {
                const auto& a = polygon[i];
                const auto& b = polygon[(i + 1) % polygon.size()];
                const float from = GetShare(a, corner), to = GetShare(b, corner);
                if (from >= 0)
                    kept.push_back(a);
                if ((from > 0 && to < 0) || (from < 0 && to > 0))
                {
                    const float part = from / (from - to);
                    kept.push_back({ a[0] + part * (b[0] - a[0]), a[1] + part * (b[1] - a[1]) });
                }
            }
            return kept;
        }
    }

    Silhouette::Identity Silhouette::Identity::Get(std::span<const std::byte> opacity, std::uint32_t width, std::uint32_t height) noexcept
    {
        std::uint64_t hash = 0xcbf29ce484222325;
        for (const auto value : opacity)
            hash = (hash ^ std::uint64_t(value)) * 0x100000001b3;
        return { width, height, hash };
    }

    std::optional<Silhouette> Silhouette::Load(const runner::package::Path& file)
    {
        runner::package::Input stream(file, std::ios::binary);
        Header header = {};
        if (!stream.read(reinterpret_cast<char*>(&header), sizeof(header)) || header.Points > MaxCount || header.Indices > MaxCount || header.Indices % 3)
            return std::nullopt;
        Silhouette mesh;
        mesh.identity = { header.Width, header.Height, header.Hash };
        mesh.points.resize(header.Points);
        mesh.triangles.resize(header.Indices);
        stream.read(reinterpret_cast<char*>(mesh.points.data()), std::streamsize(mesh.points.size() * sizeof(Point)));
        stream.read(reinterpret_cast<char*>(mesh.triangles.data()), std::streamsize(mesh.triangles.size() * sizeof(std::uint32_t)));
        const auto outside = [&](std::uint32_t index)
        {
            return index >= header.Points;
        };
        if (!stream || mesh.triangles.empty() || std::ranges::any_of(mesh.triangles, outside))
            return std::nullopt;
        return mesh;
    }

    const Silhouette::Patch* Silhouette::Cut(const std::array<Point, 3>& corners)
    {
        std::array<int, 2> first = {}, last = {};
        for (unsigned axis = 0; axis < 2; ++axis)
        {
            const auto [low, high] = std::minmax({ corners[0][axis], corners[1][axis], corners[2][axis] });
            if (!std::isfinite(low) || !std::isfinite(high) || std::abs(low) > 1e6f || high - low > Repeats)
                return nullptr;
            first[axis] = int(std::floor(low + Tolerance));
            last[axis] = int(std::ceil(high - Tolerance)) - 1;
        }
        std::array<Point, 3> local = corners;
        Shape shape = {};
        for (unsigned i = 0; i < 3; ++i)
            for (unsigned axis = 0; axis < 2; ++axis)
            {
                local[i][axis] -= float(first[axis]);
                shape[i][axis] = int(std::lround(local[i][axis] / Step));
            }
        if (const auto known = patches.find(shape); known != patches.end())
            return &known->second;
        const auto u = Subtract(local[1], local[0]), v = Subtract(local[2], local[0]);
        const float area = Cross(u, v);
        if (std::abs(area) < 1e-4f)
            return nullptr;

        Patch patch;
        std::map<std::array<long, 2>, std::uint32_t> known;
        const auto add = [&](const Point& weights)
        {
            constexpr float Scale = 65536;
            const auto [entry, fresh] = known.try_emplace({ std::lround(weights[0] * Scale), std::lround(weights[1] * Scale) }, std::uint32_t(patch.Weights.size()));
            if (fresh)
                patch.Weights.push_back(weights);
            return entry->second;
        };
        for (int x = 0; x <= last[0] - first[0]; ++x)
            for (int y = 0; y <= last[1] - first[1]; ++y)
                for (std::size_t i = 0; i < triangles.size(); i += 3)
                {
                    std::vector<Point> polygon;
                    for (unsigned j = 0; j < 3; ++j)
                    {
                        const auto& point = points[triangles[i + j]];
                        const auto offset = Subtract({ point[0] + float(x), point[1] + float(y) }, local[0]);
                        polygon.push_back({ Cross(offset, v) / area, Cross(u, offset) / area });
                    }
                    for (unsigned corner = 0; corner < 3; ++corner)
                        polygon = Clip(polygon, corner);
                    for (std::size_t j = 2; j < polygon.size(); ++j)
                    {
                        const std::array face = { add(polygon[0]), add(polygon[j - 1]), add(polygon[j]) };
                        if (face[0] != face[1] && face[1] != face[2] && face[0] != face[2])
                            patch.Indices.insert(patch.Indices.end(), face.begin(), face.end());
                    }
                }
        return &patches.emplace(shape, std::move(patch)).first->second;
    }
}
