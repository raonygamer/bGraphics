#include <graphics/scene/Level.hpp>

#include <algorithm>
#include <bjit/guest/Machine.hpp>
#include <chrono>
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

    void Level::Capture(bool rays, bool shadows, bool indirect, bool lights, bool beams, bool reflections, const Camera::Vector& camera)
    {
        const auto* world = black::World::Get();
        if (!world)
        {
            Clear();
            return;
        }
        bool changed = false;
        auto& tools = foundry::GetRuntime().GetMissionTools();
        const auto mission = tools.GetLevels().Current();
        const bool solid = !tools.GetScene().IsEmpty() && mission >= 9 && world->Slots[0].State == black::UnitSlot::Ready && world->Slots[0].Geometry && !world->Slots[0].Geometry->Count;
        if (solid)
            tools.GetScene().ReadBoxes(boxes);
        for (std::size_t i = 0; i < resident.size(); ++i)
        {
            const auto& slot = world->Slots[i];
            const Identity now = slot.State == black::UnitSlot::Ready && slot.Geometry ? Identity{ slot.Geometry, slot.Resident, mission, rays || shadows, indirect, lights, beams && !lights, shadows, reflections, rays } : Identity{};
            if (solid)
            {
                auto active = boxes | std::views::filter([i](const Box& box)
                {
                    return box.Fixed == (i == 0);
                });
                if (std::ranges::equal(active, shapes[i], Same) && !resident[i].Address)
                    continue;
                props.Release(i);
                shapes[i].assign(active.begin(), active.end());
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
            const bool replaced = resident[i].Address != now.Address || resident[i].Number != now.Number || resident[i].LevelID != now.LevelID;
            if (replaced)
                bindings[i] = {};
            if (replaced || !rays)
                props.Release(i);
            shapes[i].clear();
            const auto started = std::chrono::steady_clock::now();
            auto mesh = now.Address ? Mesh::Read(machine, now.Address, now.Opaque, now.Shadows, now.Indirect, now.Lights || now.Beams, now.Reflections, now.Models, library) : nullptr;
            const std::chrono::duration<float, std::milli> spent = std::chrono::steady_clock::now() - started;
            const auto covered = [](const Fixture& light)
            {
                return light.Housing.Depth > 0;
            };
            const auto covers = mesh ? std::ranges::count_if(mesh->Fixtures, covered) : 0;
            if (now.Address)
                foundry::Logger::Info("scene: level {}, unit {}, slot {}, {} static triangles, {} cutouts, {} prepared parts, {} fixtures, {} covers, {} beam streams, read in {:.1f} ms", mission, now.Number, i, mesh ? mesh->Indices.size() / 3 : 0, mesh ? mesh->Cutouts.WorldDraws().size() : 0, mesh ? mesh->Parts.size() : 0, mesh ? mesh->Fixtures.size() : 0, covers, mesh ? mesh->Shafts.size() : 0, spent.count());
            current.Units[i] = std::move(mesh);
            if (lights && current.Units[i])
                editor.Supply({ mission, now.Number }, current.Units[i]->Fixtures);
            resident[i] = now;
            changed = true;
        }
        if (changed)
            ++current.Revision;
        const Area area = { mission, world->Unit };
        const bool edited = editor.Select(area, { camera[0], camera[1], camera[2] });
        bool relit = changed || edited || mission != current.LevelID || world->Unit != current.Unit;
        if (lights)
            for (std::size_t i = 0; i < resident.size(); ++i)
            {
                const auto* profile = current.Units[i] ? editor.Find({ mission, resident[i].Number }) : nullptr;
                if (profile && !profile->Infer)
                    relit |= bindings[i].Update(world->Slots[i], profile->Lights, edited);
                else if (changed)
                    bindings[i] = {};
            }
        const auto* environment = editor.Find(area);
        const auto bloom = environment ? environment->Bloom : Lens{};
        if (relit)
        {
            ++current.LightRevision;
            current.Sky = environment ? std::optional(environment->Sky) : std::nullopt;
            current.Air = environment ? environment->Air : Medium{};
            current.Lights.clear();
            if (lights)
            {
                std::vector<Fixture> fixtures;
                for (std::size_t i = 0; i < resident.size(); ++i)
                {
                    const auto& unit = current.Units[i];
                    if (!unit)
                        continue;
                    const auto* profile = editor.Find({ mission, resident[i].Number });
                    if (profile && !profile->Infer)
                    {
                        if (resident[i].Number == area.Unit)
                            editor.Observe(bindings[i].Active);
                        const auto first = fixtures.size();
                        profile->Append(fixtures, bindings[i].Active);
                        Cover::Match(std::span(fixtures).subspan(first), unit->Fixtures);
                    }
                    else
                        for (const auto& fixture : unit->Fixtures)
                            fixture.Add(fixtures);
                }
                current.Lights.reserve(fixtures.size() * 2);
                Emitter::Build(fixtures, current.Lights);
            }
        }
        if (rays && !solid)
            for (unsigned i = 0; i < resident.size(); ++i)
                props.Capture(machine, world->Slots[i], i, current.Units[i].get());
        auto casters = props.Publish(current.Casters);
        // Both buffers can stay resident across a handover. Publish the new
        // lighting selection without rebuilding the acceleration structures.
        if (relit || bloom != current.Bloom || casters != current.Casters)
        {
            current.Bloom = bloom;
            current.LevelID = mission;
            current.Unit = world->Unit;
            current.Casters.swap(casters);
            snapshot = std::make_shared<Geometry>(current);
        }
    }

    bool Level::IsGradientHidden(std::uint32_t physical, bool shafts, bool illumination) const
    {
        physical &= 0x0fffffffu;
        for (const auto& unit : current.Units)
            if (unit && ((shafts && std::ranges::binary_search(unit->Shafts, physical)) || (illumination && std::ranges::binary_search(unit->Illumination, physical))))
                return true;
        return false;
    }

    void Level::Clear()
    {
        editor.Select({}, {});
        resident = {};
        bindings = {};
        shapes = {};
        current.LevelID = UINT8_MAX;
        current.Unit = 0;
        current.Units = {};
        current.Casters.reset();
        current.Lights.clear();
        for (unsigned i = 0; i < resident.size(); ++i)
            props.Release(i);
        snapshot.reset();
    }
}
