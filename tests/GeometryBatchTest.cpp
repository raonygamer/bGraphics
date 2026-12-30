#include <graphics/rt/GeometryBatch.hpp>
#include <runner/tests/Suite.hpp>

#include <bit>

/// @return Whether multiple unit-local address spaces survive packing into either descriptor bank.
static int Run()
{
    using namespace graphics;
    std::array<scene::Mesh, 7> meshes;
    rt::GeometryBatch batch;
    for (unsigned i = 0; i < meshes.size(); ++i)
    {
        auto& mesh = meshes[i];
        mesh.Positions = { { float(i), 0, 0 }, { float(i), 1, 0 }, { float(i), 0, 1 } };
        mesh.Indices = { 0, 1, 2 };
        mesh.Reflectance = { 0x01000000u | i };
        mesh.Coordinates = { { float(i), 0 }, { 0, 1 }, { 1, 0 } };
        // The same texture number and surface offset name different data in every unit.
        mesh.Diffuse.resize(259 + i);
        mesh.Diffuse[1] = 256;
        mesh.Diffuse[256] = 0xff00u | i;
        mesh.Diffuse[257] = mesh.Reflectance.front();
        auto& canopy = mesh.Cutouts;
        canopy.Vertices.resize(3);
        canopy.Indices = { 0, 1, 2, 2, 0, 1 };
        canopy.Draws = { { 0, 3, 0, 2, 2 }, { 3, 3, 0, 2, 2 } };
        canopy.Placed = 1;
        canopy.Alpha.resize(4, std::byte(i + 1));
        if (!batch.Append(mesh, i, UINT32_MAX))
            return 1;
    }

    scene::Canopy storage;
    const auto& cards = batch.GetCutouts(storage);
    if (cards.WorldTriangles() != meshes.size() || cards.Placed != meshes.size() || cards.Draws.size() != 2 * meshes.size())
        return 2;
    const auto words = batch.GetSize() / 4;
    std::vector<std::uint32_t> buffer(words + 1, UINT32_MAX);
    batch.Write(std::span(buffer).first(words));
    if (buffer.back() != UINT32_MAX || batch.GetVertexCount() != 21 || batch.GetTriangleCount() != 7)
        return 3;
    const auto indices = batch.GetIndexOffset() / 4;
    const auto colours = indices + batch.GetColourOffset();
    const auto tables = indices + (batch.GetMaterialOffset() & 0x7fffffffu);
    if (!(batch.GetMaterialOffset() >> 31) || buffer[tables] != meshes.size())
        return 4;

    auto shape = std::make_shared<scene::PropMesh>();
    shape->Mask = 1;
    for (const auto& member : batch.GetMembers())
    {
        const auto i = member.Index;
        if (buffer[indices + 3 * i] != 3 * i || buffer[9 * i] != std::bit_cast<unsigned>(float(i)))
            return 5;
        if (buffer[colours + i] != (0x01000000u | i) || buffer[colours + 7 + 6 * i] != std::bit_cast<unsigned>(float(i)))
            return 6;
        const auto offsets = batch.GetOffsets(member, i % 2);
        const scene::RigidPart part = { shape, {}, std::uint64_t(i) << 31 };
        const auto tag = part.Tag(offsets.Bank, offsets.Coverage);
        if (part.Slot() != i || tag > 0xffffff || (tag & 15) != (7 | (i % 2) << 3))
            return 7;
        const auto model = (tag >> 4) - 1;
        if (model != cards.WorldTriangles() + i || cards.Indices[model * 3] != 3 * i + 2 || cards.Indices[i * 3] != 3 * i)
            return 8;
        for (auto face : { i, model })
        {
            const auto& draw = cards.Draws[face];
            if (draw.First != face * 3 || cards.Alpha[draw.Offset] != std::byte(i + 1))
                return 9;
        }
        const auto record = offsets.GetRecord(257);
        const auto address = buffer[tables + 2 + i * 2];
        if (buffer[tables + 1 + i * 2] != i || (record >> 1) != address + 257 || (record & 1) != i % 2)
            return 10;
        const auto table = tables + address;
        const auto colour = buffer[tables + (record >> 1)];
        if (buffer[table + buffer[table + (colour >> 24)]] != (0xff00u | i))
            return 11;
    }

    // Rejected appends leave the existing bank usable. When only the
    // optional maps exceed the descriptor range, average colours survive.
    rt::GeometryBatch small;
    if (!small.Append(meshes[1], 1, 256) || small.Append(meshes[2], 2, 256) || small.GetMembers().size() != 1)
        return 12;
    if (small.GetMaterialOffset() || small.GetSize() != 52 || &small.GetCutouts(storage) != &meshes[1].Cutouts)
        return 13;
    small.Write(buffer);
    if (buffer[12] != 1)
        return 14;
    const rt::ModelOffsets edge = { 1, 0, 0x7ffffe };
    if (edge.GetRecord(0) || edge.GetRecord(1) != 0xffffff || edge.GetRecord(2) || edge.GetRecord(UINT32_MAX))
        return 15;

    std::vector<std::shared_ptr<const scene::Mesh>> sources;
    for (const auto& mesh : meshes)
        sources.push_back(std::make_shared<scene::Mesh>(mesh));
    const rt::GeometryPlan all(sources, { 5, 6 }, UINT32_MAX, 14);
    if (!all.Omitted.empty() || all.Banks[0].GetTriangleCount() != 4 || all.Banks[1].GetTriangleCount() != 3)
        return 16;
    const rt::GeometryPlan narrow(sources, { 6, 5 }, 256, 14);
    if (narrow.Omitted.size() != 5 || narrow.Banks[0].GetMembers().front().Index != 6 || narrow.Banks[1].GetMembers().front().Index != 5)
        return 17;
    const rt::GeometryPlan limited(sources, { 5, 6 }, UINT32_MAX, 2);
    if (limited.Omitted.size() != 6 || limited.Banks[0].GetMembers().front().Index != 5 || !limited.Banks[1].GetMembers().empty())
        return 18;

    // Prepending one more world card would push an existing model tag past
    // the 20-bit limit even if the incoming unit has no models of its own.
    auto& large = meshes.front();
    constexpr unsigned Prefix = 3 * 0xffffeu;
    large.Cutouts.Indices.resize(Prefix + 3);
    large.Cutouts.Draws[0].Count = Prefix;
    large.Cutouts.Draws[1].First = Prefix;
    auto& additional = meshes.back();
    additional.Cutouts.Indices.resize(3);
    additional.Cutouts.Draws.resize(1);
    additional.Cutouts.Placed = UINT32_MAX;
    rt::GeometryBatch full;
    if (!full.Append(large, 0, UINT32_MAX) || full.Append(additional, 1, UINT32_MAX))
        return 19;
    return 0;
}

/// Register the packed geometry checks.
static const runner::tests::Suite Test(BRUNNER_TEST_NAME, Run);
