#include <graphics/scene/LightProfile.hpp>
#include <graphics/scene/Mesh.hpp>
#include <graphics/scene/PropTable.hpp>

#include <algorithm>
#include <bit>
#include <bjit/guest/Machine.hpp>
#include <foundry/black/Streaming.hpp>

namespace graphics::scene
{
    std::shared_ptr<PropMesh> PropTable::Read(const bjit::guest::Machine& machine, foundry::GPointer<black::ModelBatch> address, const black::ModelMaterial& material, std::vector<std::byte>& bytes)
    {
        const auto& batch = *address;
        if (material.Class > 2 || (material.Flags & (black::UnitMaterial::Blended | black::UnitMaterial::Cutout)))
            return {};
        if (!batch.Count || batch.Count > 256 || !batch.Draws || !batch.Physical || (batch.Stride != 24 && batch.Stride != 28))
            return {};
        auto mesh = std::make_shared<PropMesh>();
        mesh->Stream = batch.Physical & 0x0fffffffu;
        std::vector<std::uint16_t> indices;
        for (unsigned i = 0; i < batch.Count; ++i)
        {
            const auto& draw = batch.Draws[i];
            const unsigned count = draw.Count & 0xffff;
            if (count < 3)
                continue;
            if (!draw.Indices || (draw.Primitive != black::UnitDraw::Strip && draw.Primitive != black::UnitDraw::List))
                return {};
            indices.resize(count);
            if (!machine.ReadMemory(draw.Indices.GetAddress(), std::as_writable_bytes(std::span(indices))))
                return {};
            mesh->Append(indices, draw.Primitive == black::UnitDraw::Strip);
        }
        if (mesh->Indices.empty())
            return {};
        const auto [first, last] = std::ranges::minmax(mesh->Indices);
        bytes.resize((last - first + 1) * batch.Stride);
        const auto data = mesh->Stream | (address.GetAddress() & 0xf0000000u);
        if (!machine.ReadMemory(data + first * batch.Stride, bytes) || !mesh->Decode(bytes, batch.Stride))
            return {};
        return mesh;
    }

    namespace
    {
        /// @param model Resident model resource.
        /// @param state Current component state, negative when absent.
        /// @return Highest-detail part mask, independent of the raster LOD and visibility mask.
        std::uint64_t Select(const black::UnitModel& model, std::int32_t state)
        {
            if (!model.States || state < 0 || state >= model.StateCount)
                return 0;
            return model.States[state].Parts;
        }

        /// @param model Shared damage state dictionary.
        /// @param live Compact placement before visibility testing.
        /// @return Parts remaining on this instance.
        std::uint64_t Select(const black::UnitModel& model, const black::CompactModel& live)
        {
            // The current area toggles Visible on intact models. Only damage
            // states can remove parts from a registered world placement.
            return Select(model, live.State);
        }

        /// @param model Shared damage state dictionary.
        /// @param live Compound placement before visibility testing.
        /// @return All parts still present across the surviving components.
        std::uint64_t Select(const black::UnitModel& model, const black::CompoundModel& live)
        {
            if (!live.Components || live.Count > model.ComponentCount)
                return 0;
            std::uint64_t mask = 0;
            for (unsigned component = 0; component < live.Count; ++component)
                mask |= Select(model, live.Components[component].State);
            return mask;
        }

        /// @param object Game instance in either pool.
        /// @return Both words of the placement key at +8, distinct from the model key.
        std::uint64_t Identity(const black::UnitProp& object)
        {
            return object.Key[0] | (std::uint64_t{ object.Key[1] } << 32);
        }
    }

    bool LampBindings::Update(const black::UnitSlot& slot, std::span<const Lamp> lamps, bool rebind)
    {
        // A prepared neighbour may have geometry but no initialized objects yet.
        // Keep the last known emission until its pool is live again.
        if (slot.State != black::UnitSlot::Ready || !slot.Active || !slot.Geometry)
        {
            pools = {};
            return false;
        }
        const auto count = slot.Geometry->PropCount;
        if (slot.CompactCount < 0 || slot.CompactCount > count || slot.CompoundCount < 0 || slot.CompoundCount > count)
            return false;
        const std::array now = { slot.Compact.GetAddress(), slot.Compound.GetAddress(), std::uint32_t(slot.CompactCount), std::uint32_t(slot.CompoundCount) };
        bool changed = rebind || pools != now || Active.size() != lamps.size();
        if (changed)
        {
            pools = now;
            links.clear();
            Active.assign(lamps.size(), 1);
            std::unordered_multimap<std::uint64_t, std::size_t> owners;
            for (std::size_t i = 0; i < lamps.size(); ++i)
                if (const auto key = lamps[i].Source.Object)
                {
                    Active[i] = 0;
                    owners.emplace(key, i);
                }
            const auto bind = [&](const auto& pool, int size, bool compound)
            {
                if (!pool || owners.empty())
                    return;
                for (int i = 0; i < size; ++i)
                {
                    auto [it, end] = owners.equal_range(Identity(pool[i].Object));
                    for (; it != end; ++it)
                        links.push_back({ it->second, i, compound });
                }
            };
            bind(slot.Compact, slot.CompactCount, false);
            bind(slot.Compound, slot.CompoundCount, true);
        }
        for (const auto& link : links)
        {
            const auto& source = lamps[link.Source].Source;
            const auto& object = link.Compound ? slot.Compound[link.Index].Object : slot.Compact[link.Index].Object;
            std::uint64_t parts = 0;
            if (object.Active && object.Model && Identity(object) == source.Object)
            {
                const auto& model = *object.Model.As<const black::UnitModel>();
                parts = link.Compound ? Select(model, *(slot.Compound + link.Index).As<const black::CompoundModel>()) : Select(model, *(slot.Compact + link.Index).As<const black::CompactModel>());
            }
            const bool emitting = source.Present(parts);
            changed |= Active[link.Source] != emitting;
            Active[link.Source] = emitting;
        }
        return changed;
    }

    void PropTable::Capture(const bjit::guest::Machine& machine, const black::UnitSlot& slot, unsigned index, const Mesh* unit)
    {
        if (slot.State != black::UnitSlot::Ready || !slot.Active || !slot.Geometry)
            return;
        if (index >= shapes.size())
            shapes.resize(std::size_t(index) + 1);
        auto& meshes = shapes[index];
        const auto append = [&](const black::UnitModel& model, std::uint64_t mask, std::uint64_t key, const Camera::Matrix& root, foundry::GPointer<const Camera::Matrix> transforms)
        {
            if (!model.Parts || !model.Batches || !model.Materials)
                return;
            for (; mask; mask &= mask - 1)
            {
                const auto bit = static_cast<unsigned>(std::countr_zero(mask));
                if (bit >= model.Count)
                    break;
                const auto& part = model.Parts[bit];
                if (part.Material < 0 || unsigned(part.Material) + sizeof(black::ModelMaterial) > model.MaterialBytes)
                    continue;
                if (part.Frame != 255 && (!transforms || part.Frame >= model.FrameCount))
                    continue;
                const auto batch = model.Batches + bit;
                const auto [it, inserted] = meshes.try_emplace(batch.GetAddress());
                if (inserted)
                {
                    if (unit)
                    {
                        const auto prepared = unit->Parts.find(batch.GetAddress());
                        if (prepared != unit->Parts.end())
                            it->second = prepared->second;
                    }
                    if (!it->second)
                    {
                        std::vector<std::byte> bytes;
                        it->second = Read(machine, batch, *(model.Materials + part.Material).As<const black::ModelMaterial>(), bytes);
                    }
                }
                if (!it->second)
                    continue;
                auto& placement = parts.emplace_back(it->second, Camera::Matrix{}, key | bit);
                if (!placement.SetPose(part.Frame == 255 ? root : transforms[part.Frame]))
                    parts.pop_back();
            }
        };
        const auto prefix = std::uint64_t(index) << 31;
        if (slot.Compact && slot.CompactCount <= slot.Geometry->PropCount)
            for (int i = 0; i < slot.CompactCount; ++i)
            {
                const auto& object = slot.Compact[i].Object;
                if (!object.Active || !object.Model)
                    continue;
                const auto& live = *(slot.Compact + i).As<const black::CompactModel>();
                const auto& model = *object.Model.As<const black::UnitModel>();
                append(model, Select(model, live), prefix | (unsigned(i) << 6), live.Root, {});
            }
        if (slot.Compound && slot.CompoundCount <= slot.Geometry->PropCount)
            for (int i = 0; i < slot.CompoundCount; ++i)
            {
                const auto& object = slot.Compound[i].Object;
                if (!object.Active || !object.Model)
                    continue;
                const auto& live = *(slot.Compound + i).As<const black::CompoundModel>();
                const auto& model = *object.Model.As<const black::UnitModel>();
                append(model, Select(model, live), prefix | (1u << 30) | (unsigned(i) << 6), live.UseBody ? live.Body : live.Root, live.Transforms);
            }
    }

    std::shared_ptr<const PropSet> PropTable::Publish(const std::shared_ptr<const PropSet>& previous)
    {
        if (parts.empty())
            return {};
        auto result = previous;
        if (!previous || previous->Parts != parts)
            result = std::make_shared<PropSet>(parts);
        parts.clear();
        return result;
    }

    void PropTable::Release(unsigned slot)
    {
        if (slot < shapes.size())
            shapes[slot].clear();
    }
}
