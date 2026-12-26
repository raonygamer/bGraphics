#pragma once

#include <graphics/Export.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace bjit::guest
{
    class Machine;
}

namespace graphics::scene
{
    /// Compact diffuse mip shared by secondary rays independently of the primary view.
    struct GRAPHICS_API DiffuseMip
    {
        std::uint64_t Hash = 0;            ///< Unmodified game texture identity.
        std::uint32_t Format = 0;          ///< Texture interpretation including dimensions.
        std::uint32_t Dimensions = 0;      ///< Log2 width and height in bits 24 through 31.
        std::vector<std::uint32_t> Pixels; ///< Row-major ARGB pixels.

        /// @param machine Owner of the bound texture.
        /// @param address Start of the mip chain in title memory.
        /// @param width Original width in texels.
        /// @param height Original height in texels.
        /// @param limit Maximum pixel count for the secondary rays.
        /// @param palette Colours of an indexed texture, unused by other formats.
        /// @param bytes Reusable encoded level storage.
        /// @return Whether an image could be read or reduced to the desired size.
        bool Read(const bjit::guest::Machine& machine, std::uint32_t address, unsigned width, unsigned height, unsigned limit, std::span<const std::uint32_t> palette, std::vector<std::byte>& bytes);

        /// @param source Complete power-of-two level without a small enough authored mip.
        /// @param width Width of the decoded level.
        /// @param height Height of the decoded level.
        /// @param limit Requested maximum area in texels.
        void Reduce(std::span<const std::uint32_t> source, unsigned width, unsigned height, unsigned limit);
    };
}
