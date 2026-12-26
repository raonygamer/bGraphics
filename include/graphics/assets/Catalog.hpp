#pragma once

#include <cstdint>
#include <graphics/Export.hpp>
#include <graphics/assets/Role.hpp>
#include <runner/Disc.hpp>
#include <span>
#include <stop_token>
#include <string>
#include <unordered_map>
#include <vector>

/// Disc material and image index.
namespace graphics::assets
{
    /// The first occurrence of a texture and every known use of its content.
    struct GRAPHICS_API Surface
    {
        std::uint64_t Hash;      ///< Fingerprint of the encoded mip chain including palette.
        std::uint32_t Format;    ///< Packed D3D format descriptor.
        std::uint32_t Width;     ///< Base width.
        std::uint32_t Height;    ///< Base height.
        std::uint32_t Levels;    ///< Original mip count.
        std::size_t File;        ///< Container index.
        std::size_t Offset;      ///< Start of the texels.
        std::size_t Length;      ///< Base image bytes.
        std::size_t Palette;     ///< First palette entry or zero.
        std::size_t Colours;     ///< Palette length.
        std::uint32_t Roles = 0; ///< Combined material role flags.
        bool Repeats = false;    ///< Extend from the opposite edge when enlarging.
        /// @return Whether this is an unambiguous, supported diffuse surface.
        bool Eligible() const noexcept;
        /// @param format Format word of the texture being sampled.
        /// @return Whether dimensions, level count and encoding match the disc record.
        bool Matches(std::uint32_t format) const noexcept;
    };

    /// Read-only after scanning. Keeps locations rather than retaining container data.
    class GRAPHICS_API Catalog
    {
    public:
        /// Scans each resource container and merges the uses of identical content.
        /// @param disc Mounted game files.
        /// @param stop Cancellation between containers.
        /// @return False on cancellation or when no usable material tables exist.
        bool Scan(const runner::Disc& disc, std::stop_token stop);
        /// @param hash Texture fingerprint.
        /// @return Matching image or null.
        const Surface* Find(std::uint64_t hash) const noexcept;
        /// @param name Dictionary identifier, as any container stores it, in either case.
        /// @return Distinct images stored under that name.
        std::vector<const Surface*> Named(const std::string& name) const;

        /// @return Distinct images in deterministic disc order.
        std::span<const Surface> Entries() const noexcept
        {
            return surfaces;
        }

        /// @param file Index from a Surface.
        /// @return Relative disc path.
        const std::string& Path(std::size_t file) const
        {
            return files.at(file);
        }

        /// Computes the mean BGRA coefficients of a single baked lighting atlas.
        /// @param pixels Original base level, with unused space cleared to zero.
        /// @return Rounded coefficients or zero when the atlas is empty.
        static std::uint32_t AverageLighting(std::span<const std::uint32_t> pixels) noexcept;

        /// Decodes only the original base level on the generation worker.
        /// @param bytes File containing the image.
        /// @param surface Validated image location.
        /// @return Packed BGRA8, empty on invalid input.
        static std::vector<std::uint32_t> Decode(std::span<const std::byte> bytes, const Surface& surface);

    private:
        std::vector<std::string> files;                                  ///< Paths of containers on the mounted disc.
        std::vector<Surface> surfaces;                                   ///< One record per fingerprint.
        std::unordered_map<std::uint64_t, std::size_t> index;            ///< Fingerprint to record index.
        std::unordered_map<std::string, std::vector<std::size_t>> names; ///< Lowercase dictionary identifier to record indices.
    };
}
