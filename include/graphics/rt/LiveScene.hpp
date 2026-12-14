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
        /// @param commands Queue recording after the streamed units.
        /// @param world Level acceleration shared with the static path.
        /// @param models Current world-space triangle list.
        void Build(VkCommandBuffer commands, const World& world, const scene::Actors& models);
        /// @return Current combined acceleration structure.
        VkAccelerationStructureKHR GetScene() const noexcept;

    private:
        const RayDevice& owner;    ///< Device owning every allocation.
        gpu::Buffer positions;     ///< Mapped world positions.
        gpu::Buffer indices;       ///< Expanded strips.
        gpu::Buffer instances;     ///< Level and actor references.
        gpu::Buffer bottomScratch; ///< Temporary storage for the animated geometry.
        gpu::Buffer topScratch;    ///< Temporary storage for the combined scene.
        Acceleration triangles;    ///< Current actor geometry.
        Acceleration scene;        ///< Current combined scene.
    };
}
