#include <graphics/scene/Mesh.hpp>
#include <graphics/scene/PropTable.hpp>

#include <algorithm>
#include <bit>
#include <bjit/guest/Machine.hpp>
#include <foundry/black/Streaming.hpp>

namespace graphics::scene
{
    namespace
    {
        /// @param machine Owner of the mapped vertex and index streams.
        /// @param address Resident rigid batch.
        /// @param material Shader of this part.
        /// @return Validated local-space triangles, or null for an unsupported material.
        std::shared_ptr<const PropMesh> ReadPart(const bjit::guest::Machine& machine, foundry::GPointer<black::ModelBatch> address, const black::ModelMaterial& material)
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
            std::vector<std::byte> bytes((last - first + 1) * batch.Stride);
            const auto data = mesh->Stream | (address.GetAddress() & 0xf0000000u);
            if (!machine.ReadMemory(data + first * batch.Stride, bytes) || !mesh->Decode(bytes, batch.Stride))
                return {};
            return mesh;
        }

        /// @param model Resident model resource.
        /// @param state Current component state, negative when absent.
        /// @return Highest-detail part mask, independent of the raster LOD and visibility mask.
        std::uint64_t Select(const black::UnitModel& model, std::int32_t state)
        {
            if (!model.States || state < 0 || state >= model.StateCount)
                return 0;
            return model.States[state].Parts;
        }
    }

    void PropTable::Capture(const bjit::guest::Machine& machine, const black::UnitSlot& slot, unsigned index, const Mesh* unit)
    {
        if (slot.State != black::UnitSlot::Ready || !slot.Active || !slot.Geometry)
            return;
        auto& meshes = shapes[index];
        const auto append = [&](const black::UnitModel& model, std::uint64_t mask, std::uint32_t key, const Camera::Matrix& root, foundry::GPointer<const Camera::Matrix> transforms)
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
                        const auto masked = unit->MaskedParts.find(batch.GetAddress());
                        if (masked != unit->MaskedParts.end())
                            it->second = masked->second;
                    }
                    if (!it->second)
                        it->second = ReadPart(machine, batch, *(model.Materials + part.Material).As<const black::ModelMaterial>());
                }
                if (!it->second)
                    continue;
                auto& placement = parts.emplace_back(it->second, Camera::Matrix{}, key | bit);
                if (!placement.SetPose(part.Frame == 255 ? root : transforms[part.Frame]))
                    parts.pop_back();
            }
        };
        const auto prefix = index << 31;
        if (slot.Compact && slot.CompactCount <= slot.Geometry->PropCount)
            for (int i = 0; i < slot.CompactCount; ++i)
            {
                const auto& object = slot.Compact[i].Object;
                if (!object.Active || !object.Model)
                    continue;
                const auto& live = *(slot.Compact + i).As<const black::CompactModel>();
                if (!live.Enabled)
                    continue;
                const auto& model = *object.Model.As<const black::UnitModel>();
                append(model, Select(model, live.State), prefix | (unsigned(i) << 6), live.Root, {});
            }
        if (slot.Compound && slot.CompoundCount <= slot.Geometry->PropCount)
            for (int i = 0; i < slot.CompoundCount; ++i)
            {
                const auto& object = slot.Compound[i].Object;
                if (!object.Active || !object.Model)
                    continue;
                const auto& live = *(slot.Compound + i).As<const black::CompoundModel>();
                if (!live.Enabled || !live.Components)
                    continue;
                const auto& model = *object.Model.As<const black::UnitModel>();
                if (live.Count > model.ComponentCount)
                    continue;
                std::uint64_t mask = 0;
                for (unsigned component = 0; component < live.Count; ++component)
                    mask |= Select(model, live.Components[component].State);
                append(model, mask, prefix | (1u << 30) | (unsigned(i) << 6), live.UseBody ? live.Body : live.Root, live.Transforms);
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
        shapes[slot].clear();
    }
}
