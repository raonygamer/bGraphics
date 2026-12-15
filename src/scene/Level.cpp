#include <graphics/scene/Level.hpp>

#include <foundry/Logger.hpp>
#include <foundry/black/Game.hpp>

namespace graphics::scene
{
    std::uint64_t Level::Capture(bool rays, bool shadows, bool indirect)
    {
        const auto* world = black::World::Get();
        if (!world)
        {
            Clear();
            return 0;
        }
        bool changed = false;
        for (std::size_t i = 0; i < resident.size(); ++i)
        {
            const auto& slot = world->Slots[i];
            const Identity now = slot.State == black::UnitSlot::Ready && slot.Geometry ? Identity{ slot.Geometry, slot.Resident, rays || shadows, indirect, shadows } : Identity{};
            if (now == resident[i])
                continue;
            auto mesh = now.Address ? Mesh::Read(machine, now.Address, now.Opaque, now.Shadows, now.Indirect) : nullptr;
            if (now.Address)
                foundry::Logger::Info("scene: unit {}, slot {}, {} static triangles, {} cutouts", now.Number, i, mesh ? mesh->Indices.size() / 3 : 0, mesh ? mesh->Cutouts.Draws.size() : 0);
            current.Units[i] = std::move(mesh);
            resident[i] = now;
            changed = true;
        }
        if (changed)
        {
            ++current.Revision;
            published.store(std::make_shared<const Geometry>(current));
        }
        return current.Revision;
    }

    void Level::Clear()
    {
        resident = {};
        current.Units = {};
        published.store(nullptr);
    }
}
