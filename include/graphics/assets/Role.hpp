#pragma once

#include <cstdint>

/// Material uses observed across disc containers.
namespace graphics::assets
{
    /// Independent binding flags. Shared content accumulates all of its uses.
    enum Role : std::uint32_t
    {
        Colour = 1,         ///< Diffuse surface eligible for generation.
        ReflectionMask = 2, ///< Alpha controls reflection strength.
        Reflection = 4,     ///< Reflection image kept original.
        Lightmap = 8        ///< Baked lighting input.
    };
}
