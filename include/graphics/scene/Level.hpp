#pragma once

#include <graphics/Export.hpp>

#include <runner/package/Path.hpp>

#include <foundry/debug/CollisionScene.hpp>
#include <graphics/scene/Emitter.hpp>
#include <graphics/scene/LightEditor.hpp>
#include <graphics/scene/Mesh.hpp>
#include <graphics/scene/PropTable.hpp>
#include <graphics/scene/SilhouetteLibrary.hpp>

namespace graphics::scene
{
    /// All resident scenery as observed on the title thread at a pass boundary.
    struct Geometry
    {
        std::optional<SkyLight> Sky;                    ///< Environment of the active unit.
        Lens Bloom;                                     ///< Optical response independent of the lighting cache.
        Medium Air;                                     ///< Optical properties along view rays.
        std::uint64_t LightRevision = 0;                ///< Includes edits without changing the mesh generation.
        std::vector<std::shared_ptr<const Mesh>> Units; ///< Stable during bank handovers. Null for an empty unit.
        std::array<unsigned, 2> Priority = { 0, 1 };    ///< Gameplay and neighbouring bank indices in Units, for limited devices.
        std::vector<Emitter> Lights;                    ///< Static light tree shared by shader passes.
        std::shared_ptr<const PropSet> Casters;         ///< Live placements from all resident pools.
        std::uint8_t LevelID = UINT8_MAX;               ///< Mission owning the active unit, including registered levels.
        std::int32_t Unit = 0;                          ///< One-based gameplay unit, independent of the preloaded neighbour.
        std::uint64_t Revision = 0;                     ///< Changes only as units stream in or out.
    };

    /// Transfers immutable geometry to the renderer on streaming changes.
    class GRAPHICS_API Level
    {
    public:
        /// @param source Guest memory owner.
        /// @param assets Packaged lighting profiles.
        /// @param meshes Packaged meshes of cutout pictures.
        /// @param data Local overrides.
        Level(const bjit::guest::Machine& source, const runner::package::Path& assets, const runner::package::Path& meshes, const std::filesystem::path& data) :
            machine(source),
            library(meshes),
            editor(assets, data)
        {
        }

        /// @param rays Include the opaque surfaces used for ray queries.
        /// @param lights Extract fixture and beam data.
        /// @param shadows Include the cutout batches used by directional lighting.
        /// @param indirect Include material colours for indirect light.
        /// @param beams Classify original beam streams even without enhanced lighting.
        /// @param reflections Retain diffuse texels for specular hits.
        /// @param camera World origin for the light editor.
        void Capture(bool rays, bool shadows, bool indirect, bool lights, bool beams, bool reflections, const Camera::Vector& camera);

        /// @return The complete title-thread snapshot, or null before the first level.
        std::shared_ptr<const Geometry> Get() const noexcept
        {
            return snapshot;
        }

        /// @param physical Vertex stream offset in the active unit.
        /// @param shafts Suppress the original directional beams.
        /// @param illumination Replace static additive lighting on surfaces.
        /// @return Whether the title should skip this gradient draw.
        bool IsGradientHidden(std::uint32_t physical, bool shafts, bool illumination) const;

        /// Drops guest identities and releases the title thread's mesh references.
        void Clear();

    private:
        /// The game can reuse both the address and the unit number across missions.
        struct Identity
        {
            foundry::GPointer<black::UnitGeometry> Address; ///< Relocated unit header.
            std::uint64_t Generation = 0;                   ///< Same load across moves to earlier scenery.
            std::int32_t Number = 0;                        ///< Resident unit number.
            std::uint8_t LevelID = 0;                       ///< Mission owning this unit, including registered levels.
            bool Opaque = false;                            ///< Include positions and triangle indices.
            bool Indirect = false;                          ///< Whether to extract diffuse reflectance.
            bool Lights = false;                            ///< Extract authored emitters.
            bool Beams = false;                             ///< Classify additive streams without building a light tree.
            bool Shadows = false;                           ///< Whether opacity planes were requested.
            bool Reflections = false;                       ///< Store UVs and diffuse maps with the unit.
            bool Models = false;                            ///< Include alpha-tested rigid placements in ray queries.
            /// @param other Another observation of this slot.
            /// @return True until the game changes units.
            bool operator==(const Identity& other) const noexcept = default;
        };

        const bjit::guest::Machine& machine;                         ///< Source of checked reads.
        SilhouetteLibrary library;                                   ///< Meshes standing in for cutouts.
        LightEditor editor;                                          ///< Title-thread profiles and debug controls.
        std::vector<Identity> resident;                              ///< Last guest state in stable snapshot order.
        std::vector<std::size_t> sources;                            ///< Current borrowed slot for each snapshot index.
        std::vector<LampBindings> bindings;                          ///< Live light sources in each resident unit.
        PropTable props;                                             ///< Part dictionaries in snapshot order.
        std::vector<foundry::debug::BoxState> boxes;                 ///< Solid fixtures read on the title thread.
        std::array<std::vector<foundry::debug::BoxState>, 2> shapes; ///< Fixed and movable snapshots.
        Geometry current;                                            ///< Cached snapshot on the title thread.
        std::shared_ptr<const Geometry> snapshot;                    ///< Last fully captured geometry.
    };
}
