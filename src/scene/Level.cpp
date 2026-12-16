#include <graphics/scene/Level.hpp>

#include <algorithm>
#include <bit>
#include <bjit/guest/Machine.hpp>
#include <cmath>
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

        /// @param machine Owner of the mapped vertex and index streams.
        /// @param address Resident rigid batch.
        /// @return Owned strip for the same rigid vertex layout accepted by Poses.
        std::shared_ptr<const Skin> ReadStrip(const bjit::guest::Machine& machine, foundry::GPointer<black::ModelBatch> address)
        {
            const auto& batch = *address;
            if (batch.Count != 1 || !batch.Draws || !batch.Physical || batch.Stride != sizeof(Skin::Item))
                return {};
            const auto& draw = *batch.Draws;
            const unsigned count = draw.Count & 0xffff;
            if (count < 3 || draw.Primitive != black::UnitDraw::Strip || !draw.Indices)
                return {};
            auto mesh = std::make_shared<Skin>();
            mesh->Kind = Animation::Rigid;
            mesh->Indices.resize(count);
            if (!machine.ReadMemory(draw.Indices.GetAddress(), std::as_writable_bytes(std::span(mesh->Indices))))
                return {};
            // GPUDraw submits the referenced vertex span and rebases each index to its start.
            const auto [first, last] = std::ranges::minmax(mesh->Indices);
            mesh->Vertices.resize((1u + last - first) * sizeof(Skin::Item));
            const auto data = (batch.Physical & 0x0fffffffu) | (address.GetAddress() & 0xf0000000u);
            if (!machine.ReadMemory(data + first * batch.Stride, mesh->Vertices))
                return {};
            for (auto& index : mesh->Indices)
                index -= first;
            return mesh;
        }
    }

    void Level::CaptureCasters(const black::UnitSlot& slot, std::span<const Camera::Vector> fires)
    {
        if (fires.empty() || slot.State != black::UnitSlot::Ready || !slot.Compound || !slot.Active)
            return;
        for (int i = 0; i < slot.CompoundCount; ++i)
        {
            const auto& object = slot.Compound[i].Object;
            if (!object.Active || !object.Model)
                continue;
            const auto& live = *(slot.Compound + i).As<const black::CompoundModel>();
            const auto& pivot = live.Root[3];
            // The attachment and the rigid model share the object's world pivot.
            if (!live.Components || !std::ranges::any_of(fires, [&](const auto& origin)
            {
                return std::abs(origin[0] - pivot[0]) < .01f && std::abs(origin[1] - pivot[1]) < .01f && std::abs(origin[2] - pivot[2]) < .01f;
            }))
                continue;
            const auto& model = *object.Model.As<const black::UnitModel>();
            if (!model.Parts || !model.Batches || !model.Materials || !model.States)
                continue;
            std::uint64_t parts = 0;
            for (unsigned component = 0; component < live.Count; ++component)
            {
                const auto state = live.Components[component].State;
                if (state >= 0)
                    parts |= model.States[state].Parts;
            }
            const auto& root = live.UseBody ? live.Body : live.Root;
            for (auto mask = parts; mask; mask &= mask - 1)
            {
                const auto index = static_cast<unsigned>(std::countr_zero(mask));
                if (index >= model.Count)
                    break;
                const auto& part = model.Parts[index];
                if (part.Material < 0 || unsigned(part.Material) >= model.MaterialBytes || model.Materials[part.Material] != std::byte{ 2 })
                    continue;
                if (part.Frame != 255 && (!live.Transforms || part.Frame >= model.FrameCount))
                    continue;
                const auto batch = model.Batches + index;
                const auto [it, inserted] = strips.try_emplace(batch.GetAddress());
                if (inserted)
                    it->second = ReadStrip(machine, batch);
                if (!it->second)
                    continue;
                const auto& transform = part.Frame == 255 ? root : live.Transforms[part.Frame];
                auto& caster = casters.emplace_back(it->second, Camera::Matrix{});
                for (int axis = 0; axis < 3; ++axis)
                    for (int j = 0; j < 4; ++j)
                        caster.Rows[axis][j] = transform[j][axis];
            }
        }
    }

    void Level::Capture(bool rays, bool shadows, bool indirect, bool lights, bool beams, bool reflections, std::span<const Camera::Vector> fires, const Camera::Vector& camera)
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
            const Identity now = slot.State == black::UnitSlot::Ready && slot.Geometry ? Identity{ slot.Geometry, slot.Resident, mission, rays || shadows, indirect, lights, beams && !lights, shadows, reflections } : Identity{};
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
            auto mesh = now.Address ? Mesh::Read(machine, now.Address, now.Opaque, now.Shadows, now.Indirect, now.Lights || now.Beams, now.Reflections) : nullptr;
            if (now.Address)
                foundry::Logger::Info("scene: level {}, unit {}, slot {}, {} static triangles, {} cutouts, {} fixtures, {} beam streams", mission, now.Number, i, mesh ? mesh->Indices.size() / 3 : 0, mesh ? mesh->Cutouts.Draws.size() : 0, mesh ? mesh->Fixtures.size() : 0, mesh ? mesh->Shafts.size() : 0);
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
        const bool relit = changed || edited || mission != current.LevelID || world->Unit != current.Unit;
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
                        profile->Append(fixtures);
                    else
                        for (const auto& fixture : unit->Fixtures)
                            fixture.Add(fixtures);
                }
                current.Lights.reserve(fixtures.size() * 2);
                Emitter::Build(fixtures, current.Lights);
            }
        }
        if (!strips.empty() && (changed || fires.empty()))
            strips.clear();
        casters.clear();
        for (const auto& slot : world->Slots)
            CaptureCasters(slot, fires);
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
        casters.clear();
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
        shapes = {};
        current.LevelID = UINT8_MAX;
        current.Unit = 0;
        current.Units = {};
        current.Casters.clear();
        current.Lights.clear();
        strips.clear();
        snapshot.reset();
    }
}
