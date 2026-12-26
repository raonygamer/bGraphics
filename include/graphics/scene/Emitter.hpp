#pragma once

#include <graphics/Export.hpp>

#include <graphics/scene/Camera.hpp>
#include <graphics/scene/Fixture.hpp>

#include <span>

namespace graphics::scene
{
    /// One world-space light, or a branch spanning several fixed lights in the GPU traversal.
    /// In the atmospheric tree, leaves store centre and bounding radius in Position,
    /// axis and half length in Cone and the end radii, lens radius and skylight flag in Shape.
    /// A negative Colour.w encodes half the tube spacing. Shape.xyz then
    /// holds the tube half span in place of the standard fixture attenuation.
    /// A pair behind a measured cover packs its axis and the opening into Cone, marked by its sign bit.
    /// For directed disks Shape.y stores the negative radius. Shape.xz
    /// store the cosine exponent and normalized peak intensity.
    /// A fire stores its vertical quantile coefficients in Cone.xy and
    /// the height of its radiance centroid above the effect pivot in Cone.z.
    struct GRAPHICS_API Emitter
    {
        static constexpr float Explosion = -3; ///< Isotropic transient with an authored world origin.
        static constexpr float Fire = -2;      ///< Isotropic flame with its own additive sprites, only ever a live source.
        Camera::Vector Position;               ///< Centre and range, or lower corner and negative subtree size.
        Camera::Vector Colour;                 ///< RGB and spot exponent or point radius, or upper corner.
        Camera::Vector Cone = { 0, 0, 0, -1 }; ///< World axis and outer half-angle cosine.
        Camera::Vector Shape = { 0, 0, 0, 1 }; ///< Attenuation and inner half-angle cosine.

        /// @param other Another source in the same coordinate system.
        /// @return Whether the radiance and volume are identical.
        bool operator==(const Emitter& other) const = default;

        /// Groups overlapping influence volumes for stackless traversal.
        /// @param fixtures Temporary list of resident lights, reordered by the split planes.
        /// @param tree Destination in depth-first order.
        static void Build(std::span<Fixture> fixtures, std::vector<Emitter>& tree);
    };

    static_assert(sizeof(Emitter) == 64);
}
