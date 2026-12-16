#include <graphics/rt/LiveScene.hpp>

#include <bit>
#include <cstring>

namespace graphics::rt
{
    namespace
    {
        /// @param device Device for new allocations.
        /// @param target Retired slot buffer.
        /// @param bytes Current prefix of the acceleration input.
        /// @param usage Additional shader access for the same buffer.
        /// @param families Additional sharing needed by independently built geometry.
        /// @param extra Rigid placements following the fixed instances.
        void Stream(const RayDevice& device, gpu::Buffer& target, std::span<const std::byte> bytes, std::span<const std::uint32_t> families = {}, VkBufferUsageFlags usage = 0, std::span<const std::byte> extra = {})
        {
            if (target.Size < bytes.size() + extra.size())
            {
                gpu::Buffer fresh;
                fresh.Create(device, std::bit_ceil(bytes.size() + extra.size()), VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | usage, true, device.Locate, families);
                target.Swap(fresh);
            }
            std::memcpy(target.Mapping, bytes.data(), bytes.size());
            if (!extra.empty())
                std::memcpy(static_cast<std::byte*>(target.Mapping) + bytes.size(), extra.data(), extra.size());
        }
    }

    LiveScene::LiveScene(const RayDevice& device) :
        owner(device),
        plants(device),
        triangles(device),
        scene(device)
    {
    }

    void LiveScene::Build(gpu::Pass& pass, const std::shared_ptr<World>& world, const scene::Actors& models, scene::PaneVertices& panes)
    {
        const bool changed = glass ? glass->Previous != panes : !panes.empty();
        if (!changed && pose == world->Pose && revision == models.Revision && plantRevision == models.PlantRevision && level.lock() == world)
            return;
        const bool opaque = !models.Indices.empty(), masked = !models.Plants.Indices.empty();
        const bool updateOpaque = opaque && revision != models.Revision;
        const bool updateMasked = masked && plantRevision != models.PlantRevision;
        const bool updateGlass = changed && !panes.empty();
        // The triangle streams are written by the host into the retired slot.
        // Only the top-level build must wait for these and the static level.
        const auto independent = updateOpaque || updateMasked || updateGlass ? pass.BeginAsync(VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR) : VK_NULL_HANDLE;
        const auto builds = independent ? independent : pass.Commands;
        if (updateOpaque)
        {
            Stream(owner, positions, std::as_bytes(std::span(models.Positions)), owner.BuildFamilies());
            Stream(owner, indices, std::as_bytes(std::span(models.Indices)), owner.BuildFamilies());
            triangles.BuildTriangles(builds, positions.Address, static_cast<std::uint32_t>(models.Positions.size()), indices.Address, static_cast<std::uint32_t>(models.Indices.size() / 3), bottomScratch, true);
        }
        if (updateMasked)
            plants.Build(owner, pass.Commands, models.Plants, plantScratch, models.PlantLayout, builds);
        if (panes.empty())
            glass.reset();
        else if (updateGlass)
        {
            if (!glass)
                glass.emplace(owner);
            Stream(owner, glass->Vertices, std::as_bytes(std::span(panes)), owner.BuildFamilies(), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            glass->Triangles.BuildTriangles(builds, glass->Vertices.Address, std::uint32_t(panes.size()), 0, std::uint32_t(panes.size() / 3), glass->Scratch, true);
            glass->Previous.swap(panes);
        }
        World::Entries entries;
        const auto count = world->Instances(entries, opaque ? triangles.Address : 0, masked ? plants.Triangles.Address : 0, glass ? glass->Triangles.Address : 0);
        Stream(owner, instances, std::as_bytes(std::span(entries).first(count)), {}, 0, std::as_bytes(std::span(world->Placements)));
        scene.BuildScene(pass.Commands, instances.Address, count + static_cast<std::uint32_t>(world->Placements.size()), topScratch, true);
        pose = world->Pose;
        revision = models.Revision;
        plantRevision = models.PlantRevision;
        level = world;
    }

    VkBuffer LiveScene::GetPanes() const noexcept
    {
        return glass ? glass->Vertices.Handle : VK_NULL_HANDLE;
    }

    const Foliage& LiveScene::GetCoverage() const noexcept
    {
        return plants;
    }

    VkAccelerationStructureKHR LiveScene::GetScene() const noexcept
    {
        return scene.Handle;
    }
}
