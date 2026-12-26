#pragma once

#include <graphics/Export.hpp>

#include <runner/package/Path.hpp>

#include <graphics/scene/Fixture.hpp>

#include <filesystem>
#include <map>
#include <optional>

/// World-space lighting authored per mission unit.
namespace graphics::scene
{
    /// A stable disc or mod level and its one-based unit.
    struct GRAPHICS_API Area
    {
        unsigned Level; ///< Mission number.
        int Unit;       ///< Streaming unit.

        /// @param other Another unit.
        /// @return Ordering by level, then unit.
        auto operator<=>(const Area& other) const = default;
        /// @return Relative path in either lighting directory.
        std::filesystem::path File() const;
    };

    /// Ambient fill and the distant source. Missing angles follow the sky mesh.
    /// A missing colour follows the height of a sun with angles. Other sources keep their default tint.
    struct GRAPHICS_API SkyLight
    {
        Fixture::Point Ambient = {};                ///< Indirect RGB irradiance.
        std::optional<Fixture::Point> Colour;       ///< Sun or moon tint.
        float Strength = 0;                         ///< Distant source intensity.
        bool Moon = false;                          ///< Night sky.
        std::optional<std::array<float, 2>> Angles; ///< Azimuth from +X towards +Z and elevation in degrees.

        /// @param other Another unit's sky.
        /// @return Whether the ambient and directional sources match.
        bool operator==(const SkyLight& other) const = default;

        /// Sunlight after its path through clear air. Lower suns cross more air, which scatters blue light out first.
        /// @param height Sine of the elevation. Values below the horizon count as the horizon.
        /// @return Linear RGB with a red channel of one.
        static Fixture::Point Sunlight(float height) noexcept;
    };

    /// Homogeneous participating medium. Coefficients are in inverse metres at unit density.
    struct Medium
    {
        float Density = 1;        ///< Relative particle concentration.
        float Scattering = .003f; ///< Scattering coefficient.
        float Absorption = .009f; ///< Absorption coefficient.
        float Anisotropy = .25f;  ///< Mean cosine of the scattering angle.

        /// @param other Another unit's atmosphere.
        /// @return Whether the scattering and extinction inputs match.
        bool operator==(const Medium& other) const = default;
    };

    /// Camera response applied after light transport.
    struct Lens
    {
        float Strength = 0;     ///< Optical depth of scattering at the lens.
        float Threshold = .75f; ///< Lower bound for highlights.
        float Radius = 1;       ///< Filter footprint multiplier.
        /// @param other Another unit snapshot.
        /// @return Whether the post-processing inputs match.
        bool operator==(const Lens& other) const = default;
    };

    /// Editable source, preserving the original photometric values while muted.
    struct Lamp
    {
        Fixture Source = {}; ///< World position, colour, shape and reach.
        float Strength = 1;  ///< Linear intensity gain.
        bool Enabled = true; ///< Include in the next lighting tree.
    };

    /// Measured output of a fitting shared by several placed objects.
    struct Photometry
    {
        float Strength;                       ///< Intensity at the reference emitting area.
        std::optional<Fixture::Point> Colour; ///< Spectrum when the material only supplies white.
    };

    /// Data shared by the runtime, editor and offline tests.
    struct GRAPHICS_API LightProfile
    {
        SkyLight Sky;                               ///< Environment used when this unit is current.
        Lens Bloom;                                 ///< Optional optical bloom.
        Medium Air;                                 ///< Local optical properties.
        std::vector<Lamp> Lights;                   ///< Sources for direct and indirect lighting and scattering.
        std::map<std::uint64_t, Photometry> Models; ///< Inference overrides by model key, independent of placement.
        bool Infer = false;                         ///< Derive fixtures from the resident mesh until an explicit list is available.

        /// @param root Directory containing unit JSON files.
        /// @param area Expected file identity.
        /// @return Fully validated data, throwing before publication on failure.
        static LightProfile Read(const runner::package::Path& root, Area area);
        /// Replace one writable override after completing a sibling temporary file.
        /// @param root User lighting directory.
        /// @param area Target unit.
        void Save(const std::filesystem::path& root, Area area) const;

        /// Finish inference once the unit is resident. An explicit light list always wins.
        void Resolve();
        /// @param lights Merged surface lights of resident units.
        /// @param active Current physical state per source. Empty for a static profile.
        void Append(std::vector<Fixture>& lights, std::span<const std::uint8_t> active = {}) const;
    };
}
