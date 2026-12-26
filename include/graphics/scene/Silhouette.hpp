#pragma once

#include <graphics/Export.hpp>

#include <runner/package/Path.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <vector>

namespace graphics::scene
{
    /// The solid part of a cutout's picture as triangles, which rays hit without reading its mask.
    class GRAPHICS_API Silhouette
    {
    public:
        using Point = std::array<float, 2>; ///< Picture coordinates, or the weights of a point in a patch.

        /// Tells the traced picture from any other.
        struct GRAPHICS_API Identity
        {
            std::uint32_t Width = 0;  ///< Texels in a row.
            std::uint32_t Height = 0; ///< Rows.
            std::uint64_t Hash = 0;   ///< FNV-1a of the opacity bytes.

            /// @param opacity One byte a texel, row by row.
            /// @param width Texels in a row.
            /// @param height Rows.
            /// @return Identity of a decoded picture.
            static Identity Get(std::span<const std::byte> opacity, std::uint32_t width, std::uint32_t height) noexcept;

            /// @param other Identity of another picture.
            /// @return Whether both are the same picture.
            bool operator==(const Identity& other) const = default;
        };

        /// What one triangle of a card shows of the picture.
        struct Patch
        {
            std::vector<Point> Weights;         ///< Shares of the card's second and third corner. The first has the rest.
            std::vector<std::uint32_t> Indices; ///< Triangle list into Weights.
        };

        /// @param file Little-endian: width, height, 64-bit hash, point count and index count, then the points and the triangle list.
        /// @return The mesh, or none if the file is missing or damaged.
        static std::optional<Silhouette> Load(const runner::package::Path& file);

        /// @return Picture the mesh was traced from.
        const Identity& GetIdentity() const noexcept
        {
            return identity;
        }

        /// Cuts the mesh to a card's triangle, once for each shape the cards have.
        ///
        /// @param corners Picture coordinates of the triangle, repeating outside the picture.
        /// @return The part it shows, valid as long as this object, or null where the triangle maps no area or too many repeats.
        const Patch* Cut(const std::array<Point, 3>& corners);

    private:
        using Shape = std::array<std::array<int, 2>, 3>; ///< Corners rounded to Step, whatever repeat they are in.

        static constexpr float Step = .05f;      ///< Cards whose corners differ by less share a patch.
        static constexpr float Tolerance = .02f; ///< A corner this far into the next repeat still belongs to its own.
        static constexpr float Repeats = 4;      ///< Widest triangle to cut, in pictures.

        Identity identity;                    ///< Traced picture.
        std::vector<Point> points;            ///< Mesh in picture coordinates.
        std::vector<std::uint32_t> triangles; ///< Triangle list into points.
        std::map<Shape, Patch> patches;       ///< Finished cuts.
    };
}
