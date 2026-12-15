#pragma once

#include <atomic>
#include <foundry/debug/CollisionScene.hpp>
#include <graphics/scene/Emitter.hpp>
#include <graphics/scene/Mesh.hpp>
#include <graphics/scene/Poses.hpp>
#include <unordered_map>

namespace black
{
    struct UnitSlot;
}

namespace graphics::scene
{
    /// Both streaming slots as observed on the title thread at a pass boundary.
    struct Geometry
    {
        std::array<std::shared_ptr<const Mesh>, 2> Units; ///< Null for an absent or empty unit.
        std::vector<Emitter> Lights;                      ///< Static light tree shared by shader passes.
        std::vector<RigidPart> Casters;                   ///< Active parts of burning props, including those outside the camera.
        std::uint8_t LevelID = UINT8_MAX;                 ///< Mission owning the active unit, including registered levels.
        std::int32_t Unit = 0;                            ///< One-based gameplay unit, independent of the preloaded neighbour.
        std::uint64_t Revision = 0;                       ///< Changes only as units stream in or out.
    };

    /// Transfers immutable geometry to the renderer on streaming changes.
    class Level
    {
    public:
        /// @param source Guest memory owner.
        explicit Level(const bjit::guest::Machine& source) :
            machine(source)
        {
        }

        /// @param rays Include the opaque surfaces used for ray queries.
        /// @param lights Extract fixture and beam data.
        /// @param shadows Include the cutout batches used by directional lighting.
        /// @param indirect Include material colours for indirect light.
        /// @param beams Classify original beam streams even without enhanced lighting.
        /// @param reflections Retain diffuse texels for specular hits.
        /// @param fires Live attachment pivots in world space.
        /// @return Revision of the geometry available to this draw.
        std::uint64_t Capture(bool rays, bool shadows, bool indirect, bool lights, bool beams, bool reflections, std::span<const Camera::Vector> fires);

        /// @return Most recent complete snapshot or null before the first level.
        std::shared_ptr<const Geometry> Get() const noexcept
        {
            return published.load();
        }

        /// @param physical Vertex stream offset in the active unit.
        /// @param shafts Suppress the original directional beams.
        /// @param illumination Replace static additive lighting on surfaces.
        /// @return Whether the title should skip this gradient draw.
        bool IsGradientHidden(std::uint32_t physical, bool shafts, bool illumination) const;

        /// Drops guest identities and releases the title thread's mesh references.
        void Clear();

    private:
        /// @param slot Resident compound object pool.
        /// @param fires World origins of burning attachments.
        void CaptureCasters(const black::UnitSlot& slot, std::span<const Camera::Vector> fires);

        /// The game can reuse both the address and the unit number across missions.
        struct Identity
        {
            foundry::GPointer<black::UnitGeometry> Address; ///< Relocated unit header.
            std::int32_t Number = 0;                        ///< Resident unit number.
            std::uint8_t LevelID = 0;                       ///< Mission owning this unit, including registered levels.
            bool Opaque = false;                            ///< Include positions and triangle indices.
            bool Indirect = false;                          ///< Whether to extract diffuse reflectance.
            bool Lights = false;                            ///< Extract authored emitters.
            bool Beams = false;                             ///< Classify additive streams without building a light tree.
            bool Shadows = false;                           ///< Whether opacity planes were requested.
            bool Reflections = false;                       ///< Store UVs and diffuse maps with the unit.
            /// @param other Another observation of this slot.
            /// @return True until the game changes units.
            bool operator==(const Identity& other) const noexcept = default;
        };

        const bjit::guest::Machine& machine;                                   ///< Source of checked reads.
        std::array<Identity, 2> resident = {};                                 ///< Last guest state copied from both slots.
        std::unordered_map<std::uint32_t, std::shared_ptr<const Skin>> strips; ///< Immutable strips keyed by resident model batch.
        std::vector<RigidPart> casters;                                        ///< Working set of active world transforms.
        std::vector<foundry::debug::BoxState> boxes;                           ///< Solid fixtures read on the title thread.
        std::array<std::vector<foundry::debug::BoxState>, 2> shapes;           ///< Fixed and movable snapshots.
        Geometry current;                                                      ///< Cached snapshot on the title thread.
        std::atomic<std::shared_ptr<const Geometry>> published;                ///< Last fully captured geometry.
    };
}
