#pragma once

#include <graphics/black/UnitGeometry.hpp>

#include <array>
#include <memory>
#include <vector>

/// Guest CPU environment.
namespace bjit::guest
{
    class Machine;
}

/// Immutable geometry shared between title and playback.
namespace graphics::scene
{
    /// Packed world-space vertices and opaque triangles for one resident unit.
    struct Mesh
    {
        std::vector<std::array<float, 3>> Positions; ///< XYZ triples without material attributes.
        std::vector<std::uint32_t> Indices;          ///< Counterpart triangles in list order.

        /// @param machine Source of checked guest memory reads.
        /// @param root Relocated unit.
        /// @return An independently owned snapshot, empty for missing or unrecognized geometry.
        static std::shared_ptr<const Mesh> Read(const bjit::guest::Machine& machine, foundry::GPointer<black::UnitGeometry> root);
    };
}
