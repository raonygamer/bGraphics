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
        void Stream(const RayDevice& device, gpu::Buffer& target, std::span<const std::byte> bytes)
        {
            if (target.Size < bytes.size())
            {
                gpu::Buffer fresh;
                fresh.Create(device, std::bit_ceil(bytes.size()), VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, true, device.Locate);
                target.Swap(fresh);
            }
            std::memcpy(target.Mapping, bytes.data(), bytes.size());
        }
    }

    LiveScene::LiveScene(const RayDevice& device) :
        owner(device),
        plants(device),
        triangles(device),
        scene(device)
    {
    }

    void LiveScene::Build(VkCommandBuffer commands, const std::shared_ptr<World>& world, const scene::Actors& models)
    {
        if (revision == models.Revision && plantRevision == models.PlantRevision && level.lock() == world)
            return;
        const bool opaque = !models.Indices.empty(), masked = !models.Plants.Indices.empty();
        if (opaque && revision != models.Revision)
        {
            Stream(owner, positions, std::as_bytes(std::span(models.Positions)));
            Stream(owner, indices, std::as_bytes(std::span(models.Indices)));
            triangles.BuildTriangles(commands, positions.Address, static_cast<std::uint32_t>(models.Positions.size()), indices.Address, static_cast<std::uint32_t>(models.Indices.size() / 3), bottomScratch, true);
        }
        if (masked && plantRevision != models.PlantRevision)
            plants.Build(owner, commands, models.Plants, plantScratch, models.PlantLayout);
        World::Entries entries;
        const auto count = world->Instances(entries, opaque ? triangles.Address : 0, masked ? plants.Triangles.Address : 0);
        Stream(owner, instances, std::as_bytes(std::span(entries).first(count)));
        scene.BuildScene(commands, instances.Address, count, topScratch, true);
        revision = models.Revision;
        plantRevision = models.PlantRevision;
        level = world;
    }

    VkBuffer LiveScene::GetCoverage() const noexcept
    {
        return plants.Data.Handle;
    }

    VkAccelerationStructureKHR LiveScene::GetScene() const noexcept
    {
        return scene.Handle;
    }
}
