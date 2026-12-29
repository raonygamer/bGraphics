#pragma once

#include <graphics/Export.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace graphics::scene
{
    struct Fixture;

    /// Opening of the housing around a fluorescent pair, and the louvre across it.
    ///
    /// The housing and its bars are static geometry beside the placed tubes. Measuring
    /// them once gives every receiver the exact visible part of a tube, which no
    /// small number of visibility rays can resolve.
    /// @note The bars are flat quads in one plane parallel to the tubes. A projection from any
    /// receiver scales width and pitch alike, so they hide a constant share of the tube.
    /// Measured on the strips of Tivliz Asylum and Spetriniv Gulag.
    struct GRAPHICS_API Cover
    {
        static constexpr float Units = 8192;           ///< Steps per metre in a packed record.
        static constexpr float Unbounded = 3.9f;       ///< Distance in metres of an edge that was not found, within the packed range.
        static constexpr std::uint32_t Shares = 32000; ///< Steps of a packed axis component. Its bits never form a NaN.
        static constexpr std::uint32_t Screens = 510;  ///< Steps of the packed screened share, up to one half.
        static constexpr std::uint32_t Cosines = 126;  ///< Steps of the packed beam cosine. One short of a NaN exponent.

        std::array<float, 2> Across = {}; ///< Distance in metres from the centre of the pair to either edge, against and along cross(Axis, Tube).
        std::array<float, 2> Along = {};  ///< Distance in metres to either end, against and along Tube.
        float Depth = 0;                  ///< Distance in metres from the tube axes to the rim. Zero without a measured housing.
        float Screened = 0;               ///< Share of each tube behind the bars.

        /// @param other Cover of another pair.
        /// @return Whether both describe the same opening.
        bool operator==(const Cover& other) const = default;

        /// Measure the housings of all enclosed pairs in one pass over their unit.
        /// @param fixtures Placed sources. Pairs without a recognizable rim or louvre keep an empty cover.
        /// @param positions World-space vertices.
        /// @param indices Opaque triangles.
        static void Fit(std::span<Fixture> fixtures, std::span<const std::array<float, 3>> positions, std::span<const std::uint32_t> indices);

        /// Carry measured covers over to edited copies of the same fittings.
        /// @param lights Sources from a saved profile.
        /// @param measured Sources reconstructed from the resident unit.
        static void Match(std::span<Fixture> lights, std::span<const Fixture> measured);

        /// @param axis Unit normal of the emitting side.
        /// @param beam Half-angle cosine of the pair's lobe, which the raster fallback keeps using.
        /// @return Cover, axis and lobe in the four words of Emitter::Cone. The sign of the last marks a covered pair.
        std::array<float, 4> Pack(const std::array<float, 3>& axis, float beam) const;
    };
}
