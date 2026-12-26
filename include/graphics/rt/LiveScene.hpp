#pragma once

#include <graphics/Export.hpp>

#include <graphics/gpu/Timer.hpp>
#include <graphics/rt/Acceleration.hpp>
#include <graphics/scene/Actors.hpp>

#include <optional>

namespace graphics::rt
{
    /// Reusable acceleration data for the models drawn in one completion slot.
    class GRAPHICS_API LiveScene
    {
    public:
        /// @param device Renderer device owning all builds.
        explicit LiveScene(const RayDevice& device);
        /// @param pass Drawing commands and optional independent build commands for this slot.
        /// @param world Level acceleration shared with the static path.
        /// @param models Current world-space triangle list.
        /// @param panes Submitted glass geometry, exchanged when a slot needs rebuilding.
        /// @param timer Optional timestamps for the graphics and independent build queues.
        void Build(gpu::Pass& pass, const std::shared_ptr<World>& world, const scene::Actors& models, scene::PaneVertices& panes, gpu::Timer* timer);
        /// @return Vertex triples for resolving the hit normal, or null without glass.
        VkBuffer GetPanes() const noexcept;
        /// @return The same position and index data used by the actor acceleration build.
        VkBuffer GetActors() const noexcept;
        /// @return Candidate data for the wind-displaced instance.
        const Foliage& GetCoverage() const noexcept;

        /// @return Current combined acceleration structure.
        VkAccelerationStructureKHR GetScene() const noexcept;

    private:
        /// Glass is excluded from opaque visibility and has no depth attachment of its own.
        struct Glass
        {
            /// @param device Owner of the transparent acceleration structure.
            explicit Glass(const RayDevice& device) :
                Triangles(device)
            {
            }

            scene::PaneVertices Previous; ///< Last build input for this slot.
            gpu::Buffer Vertices;         ///< Positions shared by the builder and reflection shader.
            gpu::Buffer Scratch;          ///< Private build scratch.
            Acceleration Triangles;       ///< Current surviving panes.
        };

        std::optional<Glass> glass;      ///< Allocated only when panes are present.
        const RayDevice& owner;          ///< Device owning every allocation.
        std::uint64_t pose = 0;          ///< Rigid placement generation included in this slot.
        std::uint64_t layout = 0;        ///< Immutable part of the last actor upload to this slot.
        std::uint64_t revision = 0;      ///< Opaque batch built into this completion slot.
        std::uint64_t plantRevision = 0; ///< Cutout batch built into this completion slot.
        std::weak_ptr<World> level;      ///< Streamed structures referenced by the last combined build.
        gpu::Buffer actors;              ///< World positions, expanded strips and optional material data.
        gpu::Buffer instances;           ///< Level and actor references.
        gpu::Buffer bottomScratch;       ///< Temporary storage for the animated geometry.
        gpu::Buffer topScratch;          ///< Temporary storage for the combined scene.
        gpu::Buffer plantScratch;        ///< Scratch space for masked geometry.
        Foliage plants;                  ///< Wind-displaced geometry and opacity.
        Acceleration triangles;          ///< Current actor geometry.
        Acceleration held;               ///< First-person model, which only reflection rays intersect.
        gpu::Buffer heldScratch;         ///< Temporary storage for the first-person build.
        Acceleration scene;              ///< Current combined scene.
    };
}
