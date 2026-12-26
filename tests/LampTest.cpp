#include <graphics/scene/LightProfile.hpp>
#include <graphics/scene/Mesh.hpp>
#include <graphics/scene/PropTable.hpp>
#include <runner/tests/Suite.hpp>

#include <bjit/guest/Machine.hpp>
#include <foundry/black/Streaming.hpp>

namespace
{
    /// A unit with two placements sharing one lamp resource in title memory.
    struct Room
    {
        black::UnitGeometry Geometry;
        black::CompactProp Compact;
        black::CompoundProp Compound;
        black::UnitModel Model;
        black::ModelState States[3];
        black::PropComponent Components[2];
        black::ModelPart Parts[3];
        black::ModelBatch Batches[3];
        black::ModelMaterial Material;
    };
}

/// @return Zero if area switching preserves both offscreen casters and lights while damage removes the right parts.
static int Run()
{
    using namespace graphics::scene;
    using foundry::GPointer;
    using namespace bjit::guest;
    if (!SetAddressing(Addressing::Based))
        return 1;
    Machine machine;
    const auto base = machine.ReserveMemory(0x100000, 0x80000000, sizeof(Room));
    if (!base || !machine.CommitMemory(*base, sizeof(Room)))
        return 2;
    black::UnitSlot slot = {};
    slot.State = black::UnitSlot::Ready;
    slot.Active = 1;
    slot.Geometry = GPointer<black::UnitGeometry>(*base + offsetof(Room, Geometry));
    slot.Geometry->PropCount = 2;
    slot.Compact = GPointer<black::CompactProp>(*base + offsetof(Room, Compact));
    slot.Compound = GPointer<black::CompoundProp>(*base + offsetof(Room, Compound));
    slot.CompactCount = slot.CompoundCount = 1;

    const GPointer<black::UnitModel> model(*base + offsetof(Room, Model));
    const GPointer<black::ModelState> states(*base + offsetof(Room, States));
    const GPointer<black::PropComponent> components(*base + offsetof(Room, Components));
    model->States = states;
    model->StateCount = 3;
    model->ComponentCount = 2;
    states[0].Parts = 7;
    states[1].Parts = 4;
    states[2].Parts = 3;
    model->Count = 3;
    model->Parts = GPointer<black::ModelPart>(*base + offsetof(Room, Parts));
    model->Batches = GPointer<black::ModelBatch>(*base + offsetof(Room, Batches));
    model->Materials = GPointer<std::byte>(*base + offsetof(Room, Material));
    model->MaterialBytes = sizeof(black::ModelMaterial);
    Mesh unit = {};
    for (unsigned i = 0; i < model->Count; ++i)
    {
        model->Parts[i].Frame = 255;
        unit.Parts.emplace((model->Batches + i).GetAddress(), std::make_shared<PropMesh>());
    }
    slot.Compact->Object.Active = slot.Compound->Object.Active = 1;
    slot.Compact->Object.Model = slot.Compound->Object.Model = model.As<void>();
    slot.Compact->Object.Key = { 1, 5 };
    slot.Compound->Object.Key = { 1, 6 };
    auto& single = *slot.Compact.As<black::CompactModel>();
    auto& group = *slot.Compound.As<black::CompoundModel>();
    for (unsigned i = 0; i < 4; ++i)
        single.Root[i][i] = group.Root[i][i] = 1;
    single.State = 0;
    group.Components = components;
    group.Count = 2;
    components[0].State = 1;
    components[1].State = 2;
    std::array<Lamp, 3> lamps = {};
    lamps[0].Source.Object = 0x500000001;
    lamps[1].Source.Object = 0x600000001;
    lamps[0].Source.Parts = lamps[1].Source.Parts = 2;

    LampBindings bindings;
    PropTable table;
    const auto capture = [&](const std::shared_ptr<const PropSet>& previous)
    {
        table.Capture(machine, slot, 0, &unit);
        return table.Publish(previous);
    };
    single.Visible = group.Visible = 1;
    const auto lit = capture({});
    if (!lit || lit->Parts.size() != 6 || !bindings.Update(slot, lamps, true) || bindings.Active != std::vector<std::uint8_t>{ 1, 1, 1 })
        return 3;
    single.Visible = group.Visible = 0;
    if (bindings.Update(slot, lamps, false) || capture(lit) != lit)
        return 4;
    // The shattered lens and its glow disappear, leaving the housing.
    components[1].State = -1;
    const auto broken = capture(lit);
    if (!broken || broken->Parts.size() != 4 || !bindings.Update(slot, lamps, false) || bindings.Active != std::vector<std::uint8_t>{ 1, 0, 1 })
        return 5;
    single.State = 1;
    single.Visible = group.Visible = 1;
    const auto housings = capture(broken);
    if (!housings || housings->Parts.size() != 2 || !bindings.Update(slot, lamps, false) || bindings.Active != std::vector<std::uint8_t>{ 0, 0, 1 })
        return 6;
    single.State = 0;
    components[1].State = 2;
    if (!bindings.Update(slot, lamps, false) || bindings.Active != std::vector<std::uint8_t>{ 1, 1, 1 })
        return 7;
    slot.Compact->Object.Active = 0;
    slot.Compound->Object.Active = 0;
    if (!bindings.Update(slot, lamps, false) || bindings.Active != std::vector<std::uint8_t>{ 0, 0, 1 } || capture(housings))
        return 8;
    slot.Active = 0;
    if (bindings.Update(slot, lamps, false))
        return 9;
    slot.Active = 1;
    slot.Compact->Object.Active = 1;
    slot.Compound->Object.Active = 1;
    if (!bindings.Update(slot, lamps, false) || bindings.Active != std::vector<std::uint8_t>{ 1, 1, 1 })
        return 10;
    return 0;
}

static const runner::tests::Suite Test(BRUNNER_TEST_NAME, Run);
