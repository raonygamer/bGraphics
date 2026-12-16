#pragma once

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

    /// Title-thread dictionary of immutable model parts and their live placements.
    class PropTable
    {
    public:
        /// @param machine Owner of the mapped vertex and index streams.
        /// @param address Resident rigid batch.
        /// @param material Shader of this part.
        /// @param vertices Scratch buffer holding the rebased vertex data on success.
        /// @return Validated local-space triangles, or null for an unsupported material.
        static std::shared_ptr<PropMesh> Read(const bjit::guest::Machine& machine, foundry::GPointer<black::ModelBatch> address, const black::ModelMaterial& material, std::vector<std::byte>& vertices);

        /// @param slot Index of a released streaming slot.
        void Release(unsigned slot);

        /// @param machine Owner of the guest vertex and index streams.
        /// @param slot Resident unit with active placement pools.
        /// @param index Streaming slot in the world.
        /// @param unit Coverage records of that unit, if loaded.
        void Capture(const bjit::guest::Machine& machine, const black::UnitSlot& slot, unsigned index, const Mesh* unit);

        /// @param previous Most recently published pose.
        /// @return Immutable placement set shared until an object changes.
        std::shared_ptr<const PropSet> Publish(const std::shared_ptr<const PropSet>& previous);

    private:
        using Dictionary = std::unordered_map<std::uint32_t, std::shared_ptr<const PropMesh>>; ///< One mesh per batch address.
        std::array<Dictionary, 2> shapes;                                                      ///< Released independently when a unit streams out.
        std::vector<RigidPart> parts;                                                          ///< Work space reused across observations.
    };
}
