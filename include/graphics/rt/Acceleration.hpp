#pragma once

#include <deque>
#include <graphics/gpu/Resources.hpp>
#include <graphics/scene/Level.hpp>

namespace graphics::rt
{
    /// Ray query functions belonging to the active bRunner device.
    struct RayDevice final : gpu::Device
    {
        PFN_vkCreateAccelerationStructureKHR Create;            ///< Creates a view over the structure's backing allocation.
        PFN_vkDestroyAccelerationStructureKHR Destroy;          ///< Destroys the view before freeing its storage.
        PFN_vkGetAccelerationStructureBuildSizesKHR Measure;    ///< Sizes of result and scratch.
        PFN_vkCmdBuildAccelerationStructuresKHR Build;          ///< Records a build on the render queue.
        PFN_vkGetAccelerationStructureDeviceAddressKHR Address; ///< Reference used in a top-level instance.
        PFN_vkGetBufferDeviceAddressKHR Locate;                 ///< Address of a vertex, index, scratch or instance buffer.
        VkDeviceSize Alignment;                                 ///< Required scratch alignment.
        /// @param pass Observer access with inline ray queries enabled.
        explicit RayDevice(const gpu::Pass& pass);
    };

    /// One immutable build result, retained by every frame slot that can still refer to it.
    class Acceleration
    {
    public:
        /// @param device Device outliving all builds.
        explicit Acceleration(const RayDevice& device) :
            owner(device)
        {
        }

        /// Releases the structure before its buffer.
        ~Acceleration();
        /// @param commands Playback command buffer.
        /// @param geometry One batch of triangles or one array of instances.
        /// @param count Primitive or instance count.
        /// @param scratch Temporary buffers retired with the submission.
        void Build(VkCommandBuffer commands, const VkAccelerationStructureGeometryKHR& geometry, std::uint32_t count, std::deque<gpu::Buffer>& scratch);
        VkAccelerationStructureKHR Handle = VK_NULL_HANDLE; ///< Ray query descriptor.
        VkDeviceAddress Address = 0;                        ///< Instance reference for a bottom-level structure.
    private:
        const RayDevice& owner; ///< Function pointers for this device.
        gpu::Buffer storage;    ///< Persistent device-local acceleration data.
    };

    /// One bottom-level structure per streamed unit.
    struct Unit
    {
        /// @param device Renderer device.
        explicit Unit(const RayDevice& device) :
            Triangles(device)
        {
        }

        std::weak_ptr<const scene::Mesh> Source; ///< Identity used for sharing unchanged units.
        gpu::Buffer Positions;                   ///< Packed static vertex positions.
        gpu::Buffer Indices;                     ///< Expanded triangle list.
        Acceleration Triangles;                  ///< Opaque triangle acceleration.
    };

    /// World-space instances retained independently of the guest's streaming buffers.
    struct World
    {
        /// @param device Renderer device.
        explicit World(const RayDevice& device) :
            Scene(device)
        {
        }

        /// @param device Renderer device.
        /// @param commands Playback command buffer.
        /// @param data Two guest mesh snapshots.
        /// @param previous Last scene to share unchanged units with.
        /// @param scratch Temporary allocations for this submission.
        void Build(const RayDevice& device, VkCommandBuffer commands, const scene::Geometry& data, const World* previous, std::deque<gpu::Buffer>& scratch);
        std::uint64_t Revision = 0;                 ///< Unit membership used for this build.
        std::array<std::shared_ptr<Unit>, 2> Units; ///< Geometry in instance ID order.
        Acceleration Scene;                         ///< Top-level structure referencing the live units.
    };
}
