#pragma once

#include <graphics/Export.hpp>

#include <deque>
#include <graphics/gpu/Resources.hpp>
#include <graphics/rt/GeometryBatch.hpp>
#include <graphics/scene/PropSet.hpp>
#include <unordered_map>

namespace graphics::rt
{
    struct RayDevice;

    /// Bottom-level structures shared by every placement and in-flight frame of a unit.
    class GRAPHICS_API ModelLibrary
    {
    public:
        /// @param device Vulkan device owning the level.
        explicit ModelLibrary(const RayDevice& device);
        /// The unit retains sole ownership of its acceleration structures.
        ModelLibrary(const ModelLibrary&) = delete;
        /// A library stays bound to the device that allocated its pages.
        ModelLibrary& operator=(const ModelLibrary&) = delete;
        /// Transfers the pages without relocating individual structures.
        ModelLibrary(ModelLibrary&&) = default;
        /// @param commands Graphics queue recording the dependent top-level structure.
        /// @param parts Current model instances in this unit.
        /// @param offsets Unit addresses in the packed geometry streams.
        /// @param scratch Build inputs retained by the recording submission.
        /// @param instances Destination for the model references.
        void Append(VkCommandBuffer commands, std::span<const scene::RigidPart> parts, ModelOffsets offsets, std::deque<gpu::Buffer>& scratch, std::vector<VkAccelerationStructureInstanceKHR>& instances);

    private:
        /// One allocation for all the new parts encountered together.
        struct Page
        {
            /// @param device Device whose functions destroy the views.
            explicit Page(const RayDevice& device);
            /// Releases every view before the shared storage.
            ~Page();
            const RayDevice& Owner;                          ///< Device outliving the unit.
            gpu::Buffer Storage;                             ///< Non-overlapping aligned acceleration structures.
            std::vector<VkAccelerationStructureKHR> Handles; ///< Views in build order.
        };

        using Shape = std::shared_ptr<const scene::PropMesh>; ///< Immutable dictionary entry.

        /// @param commands Current drawing queue recording.
        /// @param shapes New, unique model meshes.
        /// @param scratch Temporary inputs and scratch owned by the current submission.
        void Build(VkCommandBuffer commands, std::span<const Shape> shapes, std::deque<gpu::Buffer>& scratch);
        const RayDevice& owner;                             ///< Renderer device.
        std::deque<Page> pages;                             ///< Stable storage through damage state changes.
        std::unordered_map<Shape, VkDeviceAddress> address; ///< Device references keyed by local mesh identity.
    };
}
