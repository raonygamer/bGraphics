#pragma once

#include <graphics/Export.hpp>
#include <graphics/upscale/Engine.hpp>

namespace graphics::upscale
{
    /// Encodes one BGRA8 level as BC7, repeating edge texels on partial blocks.
    /// @param image Input mip.
    /// @param recipe Quality and worker limit.
    /// @return Row-major 16-byte blocks.
    GRAPHICS_API std::vector<std::uint8_t> Compress(const Pixels& image, const Options& recipe);
}
