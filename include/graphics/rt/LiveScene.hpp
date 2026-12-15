#pragma once

#include <graphics/rt/Acceleration.hpp>
#include <graphics/scene/Actors.hpp>

namespace graphics::rt
{
    /// Reusable acceleration data for the models drawn in one completion slot.
    class LiveScene
    {
    public:
        /// @param device Renderer device owning all builds.
        explicit LiveScene(const RayDevice& device);
        /// @param pass Drawing commands and optional independent build commands for this slot.
        /// @param world Level acceleration shared with the static path.
        /// @param models Current world-space triangle list.
        void Build(gpu::Pass& pass, const std::shared_ptr<World>& world, const scene::Actors& models);
        /// @return Candidate data for the wind-displaced instance.
        const Foliage& GetCoverage() const noexcept;

        /// @return Current combined acceleration structure.
        VkAccelerationStructureKHR GetScene() const noexcept;

    private:
        const RayDevice& owner;          ///< Device owning every allocation.
        std::uint64_t revision = 0;      ///< Opaque batch built into this completion slot.
        std::uint64_t plantRevision = 0; ///< Cutout batch built into this completion slot.
        std::weak_ptr<World> level;      ///< Streamed structures referenced by the last combined build.
        gpu::Buffer positions;           ///< Mapped world positions.
        gpu::Buffer indices;             ///< Expanded strips.
        gpu::Buffer instances;           ///< Level and actor references.
        gpu::Buffer bottomScratch;       ///< Temporary storage for the animated geometry.
        gpu::Buffer topScratch;          ///< Temporary storage for the combined scene.
        gpu::Buffer plantScratch;        ///< Scratch space for masked geometry.
        Foliage plants;                  ///< Wind-displaced geometry and opacity.
        Acceleration triangles;          ///< Current actor geometry.
        Acceleration scene;              ///< Current combined scene.
    };
}
