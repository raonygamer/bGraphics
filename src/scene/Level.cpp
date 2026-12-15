#include <graphics/scene/Level.hpp>

#include <algorithm>
#include <foundry/Logger.hpp>
#include <foundry/Runtime.hpp>
#include <foundry/black/Game.hpp>
#include <foundry/debug/MissionTools.hpp>
#include <ranges>

namespace graphics::scene
{
    namespace
    {
        using Box = foundry::debug::BoxState; ///< Owned copy of one debug body.
        using Point = Fixture::Point;         ///< World or local point.

        /// @param a First operand.
        /// @param b Second operand.
        /// @return Cross product.
        Point Cross(const Point& a, const Point& b)
        {
            return { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
        }

        /// @param mesh Destination for the geometry rendered by WorldView.
        /// @param box Body pose and half extents from CollisionScene.
        void Append(Mesh& mesh, const Box& box)
        {
            const auto& q = box.Orientation;
            const Point axis = { q[0], q[1], q[2] };
            const auto base = static_cast<unsigned>(mesh.Positions.size());
            for (unsigned n = 0; n < 8; ++n)
            {
                Point p = {};
                for (unsigned i = 0; i < 3; ++i)
                    p[i] = (n & (1u << i)) ? box.Half[i] : -box.Half[i];
                const auto first = Cross(axis, p), second = Cross(axis, first);
                for (unsigned i = 0; i < 3; ++i)
                    p[i] += box.Position[i] + 2 * (q[3] * first[i] + second[i]);
                mesh.Positions.push_back(p);
            }
            for (unsigned i = 0; i < 3; ++i)
            {
                const unsigned a = 1u << ((i + 1) % 3), b = 1u << ((i + 2) % 3);
                for (unsigned side : { 0u, 1u << i })
                {
                    if (box.Floor && side != 2)
                        continue;
                    for (unsigned v : { side, side | a, side | a | b, side, side | a | b, side | b })
                        mesh.Indices.push_back(base + v);
                }
            }
        }

        /// @param a Last submitted pose.
        /// @param b Current pose.
        /// @return Whether the same box occupies the same space.
        bool Same(const Box& a, const Box& b)
        {
            return a.Position == b.Position && a.Orientation == b.Orientation && a.Half == b.Half && a.Floor == b.Floor;
        }
    }

    std::uint64_t Level::Capture(bool rays, bool shadows, bool indirect, bool lights, bool beams)
    {
        const auto* world = black::World::Get();
        if (!world)
        {
            Clear();
            return 0;
        }
        bool changed = false;
        auto& tools = foundry::GetRuntime().GetMissionTools();
        const bool solid = !tools.GetScene().IsEmpty() && tools.GetLevels().Current() >= 9 && world->Slots[0].State == black::UnitSlot::Ready && world->Slots[0].Geometry && !world->Slots[0].Geometry->Count;
        if (solid)
            tools.GetScene().ReadBoxes(boxes);
        for (std::size_t i = 0; i < resident.size(); ++i)
        {
            const auto& slot = world->Slots[i];
            const Identity now = slot.State == black::UnitSlot::Ready && slot.Geometry ? Identity{ slot.Geometry, slot.Resident, rays || shadows, indirect, lights, beams && !lights, shadows } : Identity{};
            if (solid)
            {
                auto active = boxes | std::views::filter([i](const Box& box)
                {
                    return box.Fixed == (i == 0);
                });
                if (std::ranges::equal(active, shapes[i], Same) && !resident[i].Address)
                    continue;
                shapes[i].assign_range(active);
                resident[i] = {};
                current.Units[i].reset();
                if (!shapes[i].empty())
                {
                    auto surface = std::make_shared<Mesh>();
                    for (const auto& box : shapes[i])
                        Append(*surface, box);
                    current.Units[i] = std::move(surface);
                }
                changed = true;
                continue;
            }
            if (now == resident[i] && shapes[i].empty())
                continue;
            shapes[i].clear();
            auto mesh = now.Address ? Mesh::Read(machine, now.Address, now.Opaque, now.Shadows, now.Indirect, now.Lights || now.Beams) : nullptr;
            if (now.Address)
                foundry::Logger::Info("scene: unit {}, slot {}, {} static triangles, {} cutouts, {} fixtures, {} beam streams", now.Number, i, mesh ? mesh->Indices.size() / 3 : 0, mesh ? mesh->Cutouts.Draws.size() : 0, mesh ? mesh->Fixtures.size() : 0, mesh ? mesh->Shafts.size() : 0);
            current.Units[i] = std::move(mesh);
            resident[i] = now;
            changed = true;
        }
        if (changed)
        {
            ++current.Revision;
            auto snapshot = std::make_shared<Geometry>(current);
            if (lights)
            {
                std::vector<Fixture> fixtures;
                for (const auto& unit : current.Units)
                    if (unit)
                        for (const auto& fixture : unit->Fixtures)
                            fixture.Add(fixtures);
                snapshot->Lights.reserve(fixtures.size() * 2);
                Emitter::Build(fixtures, snapshot->Lights);
            }
            published.store(std::move(snapshot));
        }
        return current.Revision;
    }

    bool Level::IsBeam(std::uint32_t physical) const
    {
        for (const auto& unit : current.Units)
            if (unit && std::ranges::binary_search(unit->Shafts, physical & 0x0fffffffu))
                return true;
        return false;
    }

    void Level::Clear()
    {
        resident = {};
        shapes = {};
        current.Units = {};
        published.store(nullptr);
    }
}
