#include <graphics/assets/MaterialClasses.hpp>
#include <graphics/assets/Role.hpp>

/// BLACK disc resources and material bindings.
namespace graphics::assets
{
    namespace
    {

        /// Colour-only materials.
        /// @note The renderer builds the material dispatch table at 0x157DB0.
        constexpr MaterialSlot Plain[] = { { 4, Role::Colour } };
        /// Lit surfaces.
        /// @note The binder at 0x1714F0 places light on stage one and colour on stage zero.
        constexpr MaterialSlot Lit[] = { { 4, Role::Lightmap }, { 8, Role::Colour } };
        /// Reflective surfaces.
        /// @note The binder at 0x171350 uses diffuse alpha for the third stage.
        constexpr MaterialSlot LitReflective[] = { { 4, Role::Lightmap }, { 8, Role::Colour | Role::ReflectionMask }, { 12, Role::Reflection } };
        /// Foreground materials.
        /// @note The binders at 0x171550 and 0x1716F0 select the shared reflection map.
        constexpr MaterialSlot Shiny[] = { { 4, Role::Colour | Role::ReflectionMask } };
        /// Shared environment map named by reflective foreground materials.
        constexpr std::string_view GunReflection = "GunReflectMap";
    }

    MaterialClass GetMaterialClass(std::uint8_t index)
    {
        switch (index)
        {
        case 0:
        case 2:
        case 5:
        case 12:
        case 15:
            return { Plain, {} };
        case 1:
            return { Lit, {} };
        case 4:
        case 7:
            return { Shiny, GunReflection };
        case 8:
            return { LitReflective, {} };
        default:
            return {};
        }
    }
}
