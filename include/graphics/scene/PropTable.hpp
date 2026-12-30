#pragma once

#include <graphics/Export.hpp>

#include <graphics/black/UnitGeometry.hpp>
#include <graphics/scene/PropSet.hpp>
#include <unordered_map>

namespace bjit::guest
{
    class Machine;
}

namespace black
{
    struct UnitSlot;
}

namespace graphics::scene
{
    struct Mesh;
    struct Lamp;

    /// Unit-local links from editable sources to BLACK's live placement pools.
    class GRAPHICS_API LampBindings
    {
    public:
        std::vector<std::uint8_t> Active; ///< Physical availability, independent of the editor's enable flag.

        /// @param slot Resident unit that owns these placements.
        /// @param lamps Authored or inferred lights of the unit.
        /// @param rebind Whether the unit or editor data changed.
        /// @return Whether a change in emission requires publishing new lights.
        bool Update(const black::UnitSlot& slot, std::span<const Lamp> lamps, bool rebind);

    private:
        /// Stable indices for one source and the pool entry that owns it.
        struct Link
        {
            std::size_t Source; ///< Index into the unit's light list.
            int Index;          ///< Instance in its pool, never a placement file index.
            bool Compound;      ///< Whether the model has independent components.
        };

        std::array<std::uint32_t, 4> pools = {}; ///< Addresses and counts at binding time.
        std::vector<Link> links;                 ///< Only sources bound to live objects.
    };

    /// Title-thread dictionary of immutable model parts and their live placements.
    class GRAPHICS_API PropTable
    {
    public:
        /// @param machine Owner of the mapped vertex and index streams.
        /// @param address Resident rigid batch.
        /// @param material Shader of this part.
        /// @param vertices Scratch buffer holding the rebased vertex data on success.
        /// @return Validated local-space triangles, or null for an unsupported material.
        static std::shared_ptr<PropMesh> Read(const bjit::guest::Machine& machine, foundry::GPointer<black::ModelBatch> address, const black::ModelMaterial& material, std::vector<std::byte>& vertices);

        /// @param slot Snapshot index of a released unit.
        void Release(unsigned slot);

        /// @param machine Owner of the guest vertex and index streams.
        /// @param slot Resident unit with active placement pools.
        /// @param index Stable snapshot index across transfers to earlier scenery.
        /// @param unit Coverage records of that unit, if loaded.
        void Capture(const bjit::guest::Machine& machine, const black::UnitSlot& slot, unsigned index, const Mesh* unit);

        /// @param previous Most recently published pose.
        /// @return Immutable placement set shared until an object changes.
        std::shared_ptr<const PropSet> Publish(const std::shared_ptr<const PropSet>& previous);

    private:
        using Dictionary = std::unordered_map<std::uint32_t, std::shared_ptr<const PropMesh>>; ///< One mesh per batch address.
        std::vector<Dictionary> shapes;                                                        ///< Released independently when a unit streams out.
        std::vector<RigidPart> parts;                                                          ///< Work space reused across observations.
    };
}
