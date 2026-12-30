#pragma once

#include <graphics/Export.hpp>

#include <array>
#include <deque>
#include <graphics/gpu/Resources.hpp>
#include <graphics/rt/ModelLibrary.hpp>
#include <graphics/rt/OpacityAtlas.hpp>
#include <graphics/scene/Level.hpp>
#include <span>

namespace graphics::rt
{
    /// Ray query functions belonging to the active bRunner device.
    struct GRAPHICS_API RayDevice final : gpu::Device
    {
        PFN_vkCreateAccelerationStructureKHR Create;            ///< Creates a view over the structure's backing allocation.
        PFN_vkDestroyAccelerationStructureKHR Destroy;          ///< Destroys the view before freeing its storage.
        PFN_vkGetAccelerationStructureBuildSizesKHR Measure;    ///< Sizes of result and scratch.
        PFN_vkCmdBuildAccelerationStructuresKHR Build;          ///< Records a build on a compute-capable queue.
        PFN_vkGetAccelerationStructureDeviceAddressKHR Address; ///< Reference used in a top-level instance.
        PFN_vkGetBufferDeviceAddressKHR Locate;                 ///< Address of a vertex, index, scratch or instance buffer.
        VkDeviceSize Alignment;                                 ///< Required scratch alignment.
        std::uint64_t MaxPrimitives;                            ///< Total triangles allowed in the level structure.
        VkSampler Linear = VK_NULL_HANDLE;                      ///< Linear opacity sampling when supported.
        VkSampler Nearest = VK_NULL_HANDLE;                     ///< Inactive bindings with a depth view.
        std::array<std::uint32_t, 2> Families;                  ///< Drawing and independent build queue families.
        /// @return Families to share for live geometry, empty when both queues belong to one family.
        std::span<const std::uint32_t> BuildFamilies() const noexcept;
        /// @param pass Observer access with inline ray queries enabled.
        explicit RayDevice(const gpu::Pass& pass);
        /// Samplers belong to one renderer.
        RayDevice(const RayDevice&) = delete;
        /// The renderer device cannot change.
        RayDevice& operator=(const RayDevice&) = delete;
        /// Releases samplers after all referring submissions.
        ~RayDevice();
    };

    /// Triangles of one geometry in a bottom-level structure.
    struct GRAPHICS_API TriangleStream
    {
        VkDeviceAddress Positions = 0; ///< First position. Cutouts have the canopy's interleaved vertices, the others bare triples.
        std::uint32_t Vertices = 0;    ///< Vertex count.
        VkDeviceAddress Indices = 0;   ///< Triangle list of 32-bit indices, or zero for unindexed triples.
        std::uint32_t Count = 0;       ///< Number of triangles.
        bool Masked = false;           ///< Rays test the opacity of every triangle they cross.

        /// @return Build input of the stream.
        VkAccelerationStructureGeometryKHR Describe() const noexcept;
    };

    /// A build result retained until the last frame referring to it retires.
    class GRAPHICS_API Acceleration
    {
    public:
        /// @param device Device outliving all builds.
        explicit Acceleration(const RayDevice& device) :
            owner(device)
        {
        }

        /// @param commands Current queue recording.
        /// @param streams Up to Geometries batches, which rays tell apart by their index.
        /// @param temporary Scratch storage for this build.
        /// @param changing Prefer fast builds over traversal performance.
        void BuildTriangles(VkCommandBuffer commands, std::span<const TriangleStream> streams, gpu::Buffer& temporary, bool changing);
        /// @param commands Queue recording with all referenced builds.
        /// @param list Device address of the instance array.
        /// @param count Number of valid instances.
        /// @param temporary Scratch storage for this build.
        /// @param changing Prefer fast builds over traversal performance.
        void BuildScene(VkCommandBuffer commands, VkDeviceAddress list, std::uint32_t count, gpu::Buffer& temporary, bool changing);
        /// Releases the structure before its buffer.
        ~Acceleration();
        /// @param commands Playback command buffer.
        /// @param geometries Batches of triangles or one array of instances.
        /// @param counts Primitive or instance count of each, up to Geometries.
        /// @param temporary Scratch buffer retained until submission retires.
        /// @param changing Prefer fast construction for geometry rebuilt in each frame slot.
        void Build(VkCommandBuffer commands, std::span<const VkAccelerationStructureGeometryKHR> geometries, std::span<const std::uint32_t> counts, gpu::Buffer& temporary, bool changing = false);
        static constexpr std::size_t Geometries = 4;        ///< Most batches in one structure.
        VkAccelerationStructureKHR Handle = VK_NULL_HANDLE; ///< Ray query descriptor.
        VkDeviceAddress Address = 0;                        ///< Instance reference for a bottom-level structure.
    private:
        const RayDevice& owner; ///< Function pointers for this device.
        gpu::Buffer storage;    ///< Persistent device-local acceleration data.
    };

    /// Interleaved cutout triangles and their shader-readable opacity data.
    struct GRAPHICS_API Foliage
    {
        /// @param device Renderer device.
        explicit Foliage(const RayDevice& device) :
            Triangles(device)
        {
        }

        /// @param device Renderer device.
        /// @param commands Scene build recording.
        /// @param leaves Masked triangle batches.
        /// @param layout Cutout layout generation for live batches, zero for an immutable unit.
        /// @return The world-space triangles, for a structure of their own or the level's.
        TriangleStream Upload(const RayDevice& device, VkCommandBuffer commands, const scene::Canopy& leaves, std::uint64_t layout = 0);

        /// Builds the live cutouts, which move every frame.
        /// @param device Renderer device.
        /// @param commands Scene build recording.
        /// @param leaves Masked triangle batches.
        /// @param temporary Scratch storage for this submission.
        /// @param layout Cutout layout generation.
        /// @param builds Independent recording for host-fed triangles. Atlas transfers stay on the drawing queue.
        void Build(const RayDevice& device, VkCommandBuffer commands, const scene::Canopy& leaves, gpu::Buffer& temporary, std::uint64_t layout, VkCommandBuffer builds);
        OpacityAtlas Atlas;     ///< Hardware-filtered cutouts when available.
        gpu::Buffer Data;       ///< Per-face coverage, vertices, indices and opacity planes.
        Acceleration Triangles; ///< Live cutouts. A unit's own are part of the level's structure.
    private:
        std::uint64_t uploaded = 0; ///< Coverage layout resident in this slot.
    };

    /// Immutable ray data of the units sharing one descriptor bank.
    struct Unit
    {
        /// @param device Renderer device.
        explicit Unit(const RayDevice& device) :
            Leaves(device)
        {
        }

        std::vector<std::weak_ptr<const scene::Mesh>> Sources; ///< Ordered identities for sharing unchanged banks.
        gpu::Buffer Data;                                      ///< XYZ positions, triangle indices and per-face reflectance.
        std::uint32_t IndexOffset = 0;                         ///< First index in bytes from the start of Data.
        std::uint32_t ColourOffset = 0;                        ///< Word offset to average surface colours, zero if omitted.
        std::uint32_t MaterialOffset = 0;                      ///< Tagged word offset of the material table, zero if omitted.
        std::array<TriangleStream, 2> Streams;                 ///< Solid triangles, then cutouts.
        Foliage Leaves;                                        ///< Material cutouts.
    };

    /// World-space instances retained independently of the guest's streaming buffers.
    struct GRAPHICS_API World
    {
        /// @param device Renderer device.
        explicit World(const RayDevice& device) :
            Level(device),
            Scene(device)
        {
        }

        /// @param device Renderer device.
        /// @param commands Playback command buffer.
        /// @param data Immutable snapshot of all resident geometry.
        /// @param previous Last scene to share unchanged units with.
        /// @param scratch Temporary allocations for this submission.
        void Build(const RayDevice& device, VkCommandBuffer commands, const scene::Geometry& data, const World* previous, std::deque<gpu::Buffer>& scratch);
        using Entries = std::array<VkAccelerationStructureInstanceKHR, 5>; ///< The level, actors, live cutouts, transparent panes and the first-person model.

        /// @param commands Current drawing queue recording.
        /// @param parts Ordered placement snapshot of all units.
        /// @param scratch Temporary build inputs for newly seen parts.
        void Place(VkCommandBuffer commands, const std::shared_ptr<const scene::PropSet>& parts, std::deque<gpu::Buffer>& scratch);

        /// @param instances Instance table for the combined scene.
        /// @param grass Address of wind-displaced cutouts or zero.
        /// @param actors Address of this frame's opaque models or zero.
        /// @param glass Address of the live pane triangles or zero.
        /// @param held Address of the first-person model or zero.
        /// @return Number of instances written.
        std::uint32_t Instances(Entries& instances, VkDeviceAddress actors, VkDeviceAddress grass = 0, VkDeviceAddress glass = 0, VkDeviceAddress held = 0) const;
        std::uint64_t Revision = 0;                                 ///< Unit membership used for this build.
        std::uint64_t Pose = 0;                                     ///< Placement generation used by the combined structures.
        std::shared_ptr<const scene::PropSet> Parts;                ///< Last published poses.
        std::vector<VkAccelerationStructureInstanceKHR> Placements; ///< Rigid transforms shared by the completion slots.
        std::array<std::shared_ptr<Unit>, 2> Units;                 ///< Descriptor banks in geometry ID order.
        Acceleration Level;                                         ///< Opaque and masked triangles of both banks.
        Acceleration Scene;                                         ///< Top-level structure referencing the level and its props.

    private:
        /// Model BLASes live with the source mesh independently of repacking.
        struct Dictionary
        {
            std::weak_ptr<const scene::Mesh> Source; ///< Source of model attributes.
            std::shared_ptr<ModelLibrary> Models;    ///< Shared local geometry.
            ModelOffsets Offsets;                    ///< Physical bank and rebased metadata.
        };

        std::vector<Dictionary> dictionaries; ///< Ordered by the snapshot's logical unit index.
    };
}
