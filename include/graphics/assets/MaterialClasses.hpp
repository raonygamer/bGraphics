#pragma once

#include <cstddef>
#include <cstdint>
#include <graphics/Export.hpp>
#include <span>
#include <string_view>

/// BLACK disc resources and material bindings.
namespace graphics::assets
{
    /// A material is its class, three more bytes and the texture slots of that class, each four bytes from offset 4. A
    /// model's slot holds a 1-based index into its texture names; a zone's holds the texture relative to the material.
    struct MaterialSlot
    {
        std::uint32_t Offset; ///< Byte offset from the material.
        std::uint32_t Roles;  ///< Combined use flags.
    };

    /// Bindings and optional implicit environment input for one title material.
    struct MaterialClass
    {
        std::span<const MaterialSlot> Slots; ///< Texture bindings by material offset.
        std::string_view Reflection;         ///< a texture the class binds by name, empty without one
    };

    /// @param index Class byte stored in a material.
    /// @return Known bindings or an empty class for an unknown layout.
    GRAPHICS_API MaterialClass GetMaterialClass(std::uint8_t index);
}
