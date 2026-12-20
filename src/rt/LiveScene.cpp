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
        /// @param extra Secondary stream following the first.
        /// @param tail Extra storage written by the caller before the build.
        void Stream(const RayDevice& device, gpu::Buffer& target, std::span<const std::byte> bytes, std::span<const std::uint32_t> families = {}, VkBufferUsageFlags usage = 0, std::span<const std::byte> extra = {}, std::size_t tail = 0)
        {
            if (target.Size < bytes.size() + extra.size() + tail)
            {
                gpu::Buffer fresh;
                fresh.Create(device, std::bit_ceil(bytes.size() + extra.size() + tail), VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | usage, true, device.Locate, families);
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
        held(device),
        scene(device)
    {
    }

    void LiveScene::Build(gpu::Pass& pass, const std::shared_ptr<World>& world, const scene::Actors& models, scene::PaneVertices& panes, gpu::Timer* timer)
    {
        const bool changed = glass ? glass->Previous != panes : !panes.empty();
        if (!changed && pose == world->Pose && revision == models.Revision && plantRevision == models.PlantRevision && level.lock() == world)
            return;
        const auto worldTriangles = std::min<std::uint32_t>(models.ForegroundStart, static_cast<std::uint32_t>(models.Indices.size() / 3));
        const auto heldTriangles = static_cast<std::uint32_t>(models.Indices.size() / 3) - worldTriangles;
        const bool opaque = worldTriangles != 0, masked = !models.Plants.Indices.empty();
        const bool updateOpaque = (opaque || heldTriangles) && revision != models.Revision;
        const bool updateMasked = masked && plantRevision != models.PlantRevision;
        const bool updateGlass = changed && !panes.empty();
        // The triangle streams are written by the host into the retired slot.
        // Only the top-level build must wait for these and the static level.
        const auto independent = updateOpaque || updateMasked || updateGlass ? pass.BeginAsync(VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR) : VK_NULL_HANDLE;
        const auto builds = independent ? independent : pass.Commands;
        if (timer && independent)
            timer->AsyncBuild(independent, true);
        if (updateOpaque)
        {
            const auto positions = std::as_bytes(std::span(models.Positions));
            const auto indices = std::as_bytes(std::span(models.Indices));
            const auto attributes = std::as_bytes(std::span(models.Attributes));
            // Skinning changes positions every frame. Keep the following
            // topology, UVs and mips untouched until the draw set changes.
            const bool changedLayout = layout != models.Layout;
            Stream(owner, actors, positions, owner.BuildFamilies(), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, changedLayout ? indices : std::span<const std::byte>(), changedLayout ? attributes.size() + models.Texels * sizeof(std::uint32_t) : 0);
            if (changedLayout && !attributes.empty())
            {
                auto* dst = static_cast<std::byte*>(actors.Mapping) + positions.size() + indices.size();
                std::memcpy(dst, attributes.data(), attributes.size());
                dst += attributes.size();
                for (const auto& map : models.Maps)
                {
                    const auto bytes = std::as_bytes(std::span(map->Pixels));
                    std::memcpy(dst, bytes.data(), bytes.size());
                    dst += bytes.size();
                }
            }
            layout = models.Layout;
            // Both structures read one stream. The first-person range starts after every world model.
            if (opaque)
                triangles.BuildTriangles(builds, std::array{ TriangleStream{ actors.Address, static_cast<std::uint32_t>(models.Positions.size()), actors.Address + positions.size(), worldTriangles } }, bottomScratch, true);
            if (heldTriangles)
                held.BuildTriangles(builds, std::array{ TriangleStream{ actors.Address, static_cast<std::uint32_t>(models.Positions.size()), actors.Address + positions.size() + worldTriangles * 3 * sizeof(std::uint32_t), heldTriangles } }, heldScratch, true);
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
            glass->Triangles.BuildTriangles(builds, std::array{ TriangleStream{ glass->Vertices.Address, std::uint32_t(panes.size()), 0, std::uint32_t(panes.size() / 3) } }, glass->Scratch, true);
            glass->Previous.swap(panes);
        }
        if (timer)
        {
            if (independent)
                timer->AsyncBuild(independent, false);
            timer->Mark(pass.Commands, independent ? "" : "BLAS");
        }
        World::Entries entries;
        const auto count = world->Instances(entries, opaque ? triangles.Address : 0, masked ? plants.Triangles.Address : 0, glass ? glass->Triangles.Address : 0, heldTriangles ? held.Address : 0);
        Stream(owner, instances, std::as_bytes(std::span(entries).first(count)), {}, 0, std::as_bytes(std::span(world->Placements)));
        scene.BuildScene(pass.Commands, instances.Address, count + static_cast<std::uint32_t>(world->Placements.size()), topScratch, true);
        if (timer)
            timer->Mark(pass.Commands, "TLAS");
        pose = world->Pose;
        revision = models.Revision;
        plantRevision = models.PlantRevision;
        level = world;
    }

    VkBuffer LiveScene::GetActors() const noexcept
    {
        return actors.Handle;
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
