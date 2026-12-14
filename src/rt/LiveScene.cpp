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
        triangles(device),
        scene(device)
    {
    }

    void LiveScene::Build(VkCommandBuffer commands, const World& world, const scene::Actors& models)
    {
        Stream(owner, positions, std::as_bytes(std::span(models.Positions)));
        Stream(owner, indices, std::as_bytes(std::span(models.Indices)));
        triangles.BuildTriangles(commands, positions, indices, static_cast<std::uint32_t>(models.Indices.size() / 3), bottomScratch, true);
        std::array<VkAccelerationStructureInstanceKHR, 3> entries;
        const auto count = world.Instances(entries, triangles.Address);
        Stream(owner, instances, std::as_bytes(std::span(entries).first(count)));
        scene.BuildScene(commands, instances.Address, count, topScratch, true);
    }

    VkAccelerationStructureKHR LiveScene::GetScene() const noexcept
    {
        return scene.Handle;
    }
}
