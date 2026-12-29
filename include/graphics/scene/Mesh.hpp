#pragma once

#include <graphics/Export.hpp>

#include <graphics/black/UnitGeometry.hpp>
#include <graphics/scene/Fixture.hpp>
#include <graphics/scene/PropSet.hpp>

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

/// Guest CPU environment.
namespace bjit::guest
{
    class Machine;
}

/// Immutable geometry shared between title and playback.
namespace graphics::scene
{
    /// Textured cutouts shared by directional shadows and visibility queries.
    struct Canopy
    {
        /// @note USA unit batches with stride 24 store diffuse alpha in the fourth colour byte.
        struct Vertex
        {
            std::array<float, 3> Position; ///< World-space point for zones or local position for model instances.
            std::uint32_t Colour;          ///< Packed diffuse and opacity.
            std::array<float, 2> UV;       ///< Repeating primary coordinates.
        };

        /// One patch sharing a coverage texture.
        struct Range
        {
            std::uint32_t First;       ///< Index within the combined buffer.
            std::uint32_t Count;       ///< Triangle list length.
            std::uint32_t Offset;      ///< Byte offset in Alpha.
            std::uint32_t Width;       ///< Mask width.
            std::uint32_t Height;      ///< Mask height.
            std::uint8_t Cutoff = 129; ///< First surviving opacity in the material alpha test.
        };

        std::vector<Vertex> Vertices;       ///< Interleaved stream.
        std::vector<std::uint32_t> Indices; ///< Triangle lists.
        std::vector<Range> Draws;           ///< Material ranges.
        std::vector<std::byte> Alpha;       ///< Word-aligned opacity planes.
        std::uint32_t Placed = UINT32_MAX;  ///< First local-space draw. Live grass and terrain alone have no such suffix.

        /// @return Patches that need no placement transform.
        std::span<const Range> WorldDraws() const noexcept
        {
            return std::span(Draws).first(std::min<std::size_t>(Placed, Draws.size()));
        }

        /// @return Number of triangles for the world-space structure.
        std::uint32_t WorldTriangles() const noexcept
        {
            return (Placed < Draws.size() ? Draws[Placed].First : std::uint32_t(Indices.size())) / 3;
        }
    };

    class SilhouetteLibrary;

    /// Packed world-space vertices and opaque triangles for one resident unit.
    struct GRAPHICS_API Mesh
    {
        std::vector<std::array<float, 3>> Positions; ///< XYZ triples without material attributes.
        std::vector<std::uint32_t> Indices;          ///< Counterpart triangles in list order.

        std::vector<std::uint32_t> Reflectance;                                   ///< Low 24 bits are diffuse RGB. The high byte selects a reflection map, or zero.
        std::vector<std::array<float, 2>> Coordinates;                            ///< Repeating diffuse UVs indexed by the same vertices as Positions.
        std::vector<std::uint32_t> Diffuse;                                       ///< Mip descriptors, BGRA texels and local model attributes.
        std::vector<std::uint32_t> LayeredStreams;                                ///< Solid baked surfaces drawn with source alpha blending.
        std::vector<std::uint32_t> MaskedStreams;                                 ///< Already captured cutouts in physical memory.
        Canopy Cutouts;                                                           ///< Only populated when a shadow pass requests coverage.
        std::unordered_map<std::uint32_t, std::shared_ptr<const PropMesh>> Parts; ///< Prepared material or cutout geometry by model batch address.
        std::optional<std::array<float, 3>> Celestial;                            ///< Position of the sun or moon billboard.
        bool Moon = false;                                                        ///< Select the cooler light.
        std::vector<Fixture> Fixtures;                                            ///< Light sources reconstructed from resident materials.
        std::vector<std::uint32_t> Shafts;                                        ///< Physical streams of authored light beams.
        std::vector<std::uint32_t> Illumination;                                  ///< Physical streams simulating local light on surfaces.
        std::vector<Fixture::PanelKey> Panels;                                    ///< Individual lenses using an otherwise non-emitting material.
        std::vector<std::uint32_t> Emissive;                                      ///< Physical streams of the fluorescent tubes, excluding the surrounding cages.

        /// @param triangles Include opaque geometry in addition to lighting metadata.
        /// @param reflections Include the material maps used by specular hits.
        /// @param indirect Cache surface albedo for bounce rays.
        /// @param lights Extract fixture and beam data.
        /// @param shadows Include material opacity.
        /// @param models Retain local-space coverage for rigid instances.
        /// @param silhouettes Packaged meshes standing in for cutouts where rays trace the unit.
        /// @param machine Source of checked guest memory reads.
        /// @param root Relocated unit.
        /// @return An independently owned snapshot, empty for missing or unrecognized geometry.
        static std::shared_ptr<const Mesh> Read(const bjit::guest::Machine& machine, foundry::GPointer<black::UnitGeometry> root, bool triangles, bool shadows, bool indirect, bool lights, bool reflections, bool models, SilhouetteLibrary& silhouettes);
    };
}
