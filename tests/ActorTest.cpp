#include <graphics/raster/Surfaces.hpp>
#include <graphics/rt/Options.hpp>
#include <graphics/scene/Actors.hpp>
#include <runner/tests/Suite.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

/// @return Zero when the model stream agrees with camera projection, blended vertices and receiver cells.
static int Run()
{
    using namespace graphics::scene;
    {
        using graphics::raster::Surfaces;
        using namespace foundry::host::shader::nv2a;
        FragmentShaderKey key = {};
        foundry::host::render::DrawCall draw = {};
        draw.Pipeline.Bindings[0].Stride = 24;
        if (Surfaces::HasModelMap(key, draw))
            return 82;
        draw.Textures[2].Texture = { 1 };
        if (!Surfaces::HasModelMap(key, draw))
            return 83;
        key.Textures[2] = TextureKind::Normalized2D;
        if (Surfaces::HasModelMap(key, draw))
            return 84;
        key.Textures[2] = TextureKind::None;
        draw.Pipeline.Bindings[0].Stride = 28;
        if (Surfaces::HasModelMap(key, draw))
            return 85;
        draw.Pipeline.Bindings[0].Stride = 36;
        if (!Surfaces::HasModelMap(key, draw))
            return 86;
    }
    {
        DiffuseMip mip = {};
        const std::array colours = { 0xff0000u, 0x00ff00u, 0xffu, 0xffu };
        mip.Reduce(colours, 4, 1, 2);
        if (mip.Dimensions != (1u << 24) || mip.Pixels != std::vector<std::uint32_t>{ 0xffb4b400, 0xff0000ff })
            return 73;
        mip.Reduce(colours, 2, 4, 1);
        if (!mip.Pixels.empty())
            return 74;
    }
    {
        // A failed draw must leave the preceding glass intact. A subsequently
        // shattered pane must disappear even when the same frame slot is reused.
        Poses poses;
        foundry::host::render::DrawCall draw = {};
        draw.WideIndices = true;
        draw.Pipeline.Bindings[0].Stride = 24;
        draw.Pipeline.PrimitiveTopology = foundry::host::render::Topology::Triangles;
        std::array<Canopy::Vertex, 3> data = {};
        data[2].Position = { 2, 3, 4 };
        std::array<std::uint32_t, 3> indices = { 2, 1, 0 };
        draw.Vertices[0] = std::as_bytes(std::span(data));
        draw.Indices = std::as_bytes(std::span(indices));
        draw.Count = 3;
        if (!poses.CapturePanes(1, draw))
            return 51;
        indices[2] = 3;
        if (poses.CapturePanes(1, draw))
            return 52;
        std::vector<Instance> models;
        PaneVertices panes;
        poses.Take(1, models);
        poses.CopyActors(1, models, panes);
        if (panes.size() != 3 || panes.front() != data[2].Position)
            return 53;
        poses.CopyActors(2, models, panes);
        if (!panes.empty())
            return 54;
        indices[2] = 0;
        if (!poses.CapturePanes(4, draw) || !poses.CapturePanes(7, draw))
            return 55;
        poses.CopyActors(7, models, panes);
        if (panes.size() != 3)
            return 56;
    }
    Camera camera = {};
    camera.Projection = { 2, 3, .25f, .5f };
    camera.ViewToWorld[0][2] = 1;
    camera.ViewToWorld[1][1] = -1;
    camera.ViewToWorld[2][0] = 1;
    camera.ViewToWorld[3] = { -8, 2, 1, 1 };
    Instance item = {};
    item.Transform.Clip[0] = { 2, 0, .25f, 1 };
    item.Transform.Clip[1] = { 0, 3, .5f, 2 };
    item.Transform.Clip[3] = { 0, 0, 1, 4 };
    auto mesh = std::make_shared<Skin>();
    mesh->Kind = Animation::Rigid;
    mesh->Indices = { 0, 1, 2, 2, 3, 3, 0, 1 };
    std::array<Skin::Item, 4> vertices = {};
    vertices[1].Position[0] = 1;
    vertices[1].UV = { -.125f, .25f };
    vertices[2].Position[1] = 1;
    vertices[3].Position[2] = 1;
    mesh->Vertices.resize(sizeof(vertices));
    std::memcpy(mesh->Vertices.data(), vertices.data(), sizeof(vertices));
    item.Geometry = mesh;
    item.Stream = 0x4070;
    item.Count = mesh->Indices.size();

    Instance model = item;
    auto skin = std::make_shared<Skin>();
    skin->Indices = { 0, 1, 2 };
    std::array<Skin::Vertex, 3> weighted = {};
    for (unsigned i = 0; i < weighted.size(); ++i)
    {
        weighted[i].Position = vertices[i].Position;
        weighted[i].UV = { float(i), -float(i) };
        weighted[i].Weights = { 170, 85, 0, 0 };
        weighted[i].Rows = { 0, 3, 0, 0 };
        model.Transform.Palette[i][i] = 1;
        model.Transform.Palette[i + 3][i] = 1;
    }
    model.Transform.Palette[5][3] = 12;
    skin->Vertices.resize(sizeof(weighted));
    std::memcpy(skin->Vertices.data(), weighted.data(), sizeof(weighted));
    model.Geometry = skin;
    model.Count = 3;
    auto foreground = model;
    foreground.Foreground = true;
    {
        // The last hand matrix starts at c189. A second strip can live
        // inside unreferenced slots between parts of an indexed weapon.
        auto sparse = std::make_shared<Skin>();
        std::array<Skin::Vertex, 4> data = { weighted[0], {}, weighted[1], weighted[2] };
        data[0].Rows[0] = 129;
        data[1].Rows[0] = 3760;
        data[1].Weights[0] = 255;
        const auto bytes = std::as_bytes(std::span(data));
        sparse->Indices = { 0, 2, 3 };
        if (!sparse->ValidateSkin(bytes) || sparse->Runs.size() != 2)
            return 76;
        sparse->Vertices.assign(bytes.begin(), bytes.end());
        auto gun = foreground;
        gun.Geometry = sparse;
        std::copy_n(gun.Transform.Palette.begin(), 3, gun.Transform.Palette.begin() + 129);
        Actors reference, test;
        reference.Assemble(std::array{ foreground }, camera, 0);
        test.Assemble(std::array{ gun }, camera, 0);
        if (test.Indices != std::vector<std::uint32_t>{ 0, 2, 3 } || test.Positions.size() != 4 ||
            reference.Positions.size() != 3 || reference.Minimum != test.Minimum || reference.Maximum != test.Maximum)
            return 77;
        for (unsigned i = 0; i < 3; ++i)
            if (test.Positions[test.Indices[i]] != reference.Positions[i])
                return 78;
        Skin invalid;
        invalid.Indices = { 0, 1, 3 };
        if (invalid.ValidateSkin(bytes))
            return 79;
        invalid.Indices = { 0, 2, 4 };
        if (invalid.ValidateSkin(bytes))
            return 80;
        invalid.Indices = { 0, 2, 3 };
        for (const auto row : { -3, 1, 130, 132 })
        {
            data[0].Rows[3] = static_cast<std::int16_t>(row);
            if (invalid.ValidateSkin(bytes))
                return 81;
        }
    }
    const std::array draws = { item, foreground, model };
    Actors actors;
    actors.Assemble(draws, camera, 1.5f);
    // The first-person model follows every world model, whatever its draw order.
    if (actors.Positions.size() != 10 || actors.Indices != std::vector<std::uint32_t>({ 0, 1, 2, 3, 0, 1, 4, 5, 6, 7, 8, 9 }) || actors.ForegroundStart != 3)
        return 1;
    if (actors.Positions[0] != Actors::Point({ -4, 2, 1 }) || actors.Positions[1][2] != 2 || actors.Positions[2][1] != 1 || std::abs(actors.Positions[4][0]) > 1e-5f)
        return 2;
    if ((actors.Nearby[0] & 0xe0000001u) != 0xe0000001u || actors.Nearby[32 * 10] != 0)
        return 3;
    for (const auto& position : actors.Positions)
        for (unsigned i = 0; i < 3; ++i)
            if (position[i] < actors.Minimum[i] || position[i] > actors.Maximum[i])
                return 8;
    actors.Assemble({}, camera, 1.5f);
    if (!actors.Positions.empty() || !actors.Indices.empty() || std::ranges::any_of(actors.Nearby, [](auto word)
    {
        return word != 0;
    }))
        return 4;
    // Texture data is optional and shared between posed and rigid parts.
    // A draw with no material must not inherit the preceding pose's texels.
    {
        auto first = std::make_shared<DiffuseMip>();
        first->Dimensions = 1u << 24;
        first->Pixels = { 0xff0000, 0xff00 };
        auto second = std::make_shared<DiffuseMip>();
        second->Pixels = { 0xff };
        auto a = item, b = model, c = item;
        b.Diffuse = c.Diffuse = first;
        actors.Assemble(std::array{ a, b, c }, camera, 0);
        if (actors.Attributes.size() != 11 || actors.Attributes[3].Map || actors.Maps.size() != 1 || actors.Texels != 2 ||
            actors.Attributes[6].UV != weighted[2].UV || actors.Attributes[6].Map != 0x1000001 || actors.Attributes[8].UV != vertices[1].UV ||
            actors.Attributes[8].Map != actors.Attributes[6].Map)
            return 67;
        const auto layout = actors.Layout;
        b.Transform.Palette[5][3] += 1;
        actors.Assemble(std::array{ a, b, c }, camera, 0);
        if (!actors.Changed || actors.Layout != layout)
            return 75;
        a.Diffuse = second;
        actors.Assemble(std::array{ c, a }, camera, 0);
        if (actors.Maps.size() != 2 || actors.Attributes[4].Map != 3 || actors.Texels != 3)
            return 68;
        c.Diffuse.reset();
        actors.Assemble(std::array{ c, a }, camera, 0);
        if (!actors.Changed || actors.Maps.size() != 1 || actors.Attributes[0].Map || actors.Attributes[4].Map != 1)
            return 69;
        actors.Assemble(std::span(&c, 1), camera, 0);
        if (!actors.Attributes.empty() || actors.Texels || !actors.Maps.empty())
            return 70;
    }
    const std::array props = { item };
    actors.Assemble(props, camera, 0);
    const auto generation = actors.Revision;
    actors.Assemble(props, camera, 1.5f);
    if (actors.Changed || actors.Revision != generation || actors.Nearby[0] == 0)
        return 12;
    auto moved = item;
    moved.Transform.Clip[0][3] += 4;
    actors.Assemble(std::span(&moved, 1), camera, 0);
    if (!actors.Changed || actors.Revision == generation || actors.Minimum[2] > 1 || actors.Maximum[2] < 4)
        return 13;
    actors.Assemble({}, camera, 0);
    if (!actors.Changed || !actors.Indices.empty())
        return 14;
    // A character that holds its pose keeps the shadows it casts, like a
    // rigid model that stays put, until one of its vertices moves.
    actors.Assemble(std::span(&model, 1), camera, 0);
    actors.Assemble(std::span(&model, 1), camera, 0);
    if (actors.Changed)
        return 15;
    auto stirred = model;
    stirred.Transform.Palette[5][3] += .01f;
    actors.Assemble(std::span(&stirred, 1), camera, 0);
    if (!actors.Changed)
        return 16;
    actors.Assemble({}, camera, 0);

    // Two independent strips must not form bridge triangles. The first
    // referenced vertex need not be zero, even on a tightly packed stream.
    auto shape = std::make_shared<PropMesh>();
    shape->Stream = item.Stream;
    shape->Append(std::array<std::uint16_t, 5>{ 5, 5, 6, 7, 8 }, true);
    shape->Append(std::array<std::uint16_t, 3>{ 8, 7, 5 }, false);
    if (!shape->Decode(std::as_bytes(std::span(vertices)), sizeof(Skin::Item)) || shape->Indices != std::vector<std::uint32_t>{ 1, 0, 2, 1, 2, 3, 3, 2, 0 })
        return 60;
    // A negative face normal and wrapping UVs survive local index rebasing.
    std::vector<std::uint32_t> table;
    shape->Describe(table, 0x03010203, std::as_bytes(std::span(vertices)), sizeof(Skin::Item));
    if (table.size() != 278 || shape->Surface != 256 || table[256] != 0x03010203 || table[257] != (513u << 20) ||
        std::bit_cast<float>(table[258]) != -.125f || std::bit_cast<float>(table[259]) != .25f)
        return 71;
    PropMesh fallback;
    fallback.Positions.resize(3);
    fallback.Indices = { 0, 1, 2 };
    fallback.Describe(table, 0x07050607, {}, 0);
    if (table.size() != 280 || fallback.Surface != 278 || table[278] != 0x050607 || table[279])
        return 72;
    const Camera::Matrix transform = { { { 0, 0, 1, 0 }, { 0, -1, 0, 0 }, { 1, 0, 0, 0 }, { -4, 2, 1, 1 } } };
    RigidPart part = { shape, {}, 3 };
    if (part.SetPose({}) || !part.SetPose(transform))
        return 65;
    const auto parts = std::make_shared<PropSet>(std::span(&part, 1));
    actors.Assemble(props, camera, 1.5f, parts);
    if (!actors.Changed || !actors.Indices.empty() || !actors.Moving[0] || actors.Minimum != Actors::Point{ -4, 1, 1 } || actors.Maximum != Actors::Point{ -3, 2, 2 })
        return 61;
    const auto offscreen = actors.Revision;
    actors.Assemble({}, camera, 1.5f, parts);
    if (actors.Changed || actors.Revision != offscreen || actors.Moving[0] || actors.Props != parts)
        return 62;
    actors.Assemble(props, camera, 1.5f, parts);
    if (actors.Changed || actors.Revision != offscreen)
        return 63;
    part.Rows[0][3] += 16;
    actors.Assemble(props, camera, 1.5f, std::make_shared<PropSet>(std::span(&part, 1)));
    if (!actors.Changed || actors.Minimum[0] != -4 || actors.Maximum[0] != 13 || actors.Revision != offscreen || actors.Props->Parts[0].Shape != shape)
        return 66;
    actors.Assemble({}, camera, 1.5f);
    if (!actors.Changed || actors.Minimum[0] != 12 || actors.Revision != offscreen || actors.Props)
        return 64;

    auto grass = std::make_shared<Skin>();
    grass->Kind = Animation::Grass;
    grass->Indices = { 0, 1, 2, 3 };
    std::array<Skin::Blade, 4> blades = {};
    for (unsigned i = 0; i < blades.size(); ++i)
    {
        blades[i].Position = vertices[i].Position;
        blades[i].Colour = i ? 0xff000000 : 0;
        blades[i].Clump[0] = 9;
        blades[i].UV = { float(i == 1), float(i == 2) };
    }
    grass->Vertices.resize(sizeof(blades) - sizeof(blades[0].Padding));
    std::memcpy(grass->Vertices.data(), blades.data(), grass->Vertices.size());
    auto mask = std::make_shared<Opacity>();
    mask->Width = mask->Height = 2;
    mask->Pixels.resize(4, std::byte{ 255 });
    auto plant = item;
    plant.Geometry = grass;
    plant.Mask = mask;
    plant.Cutoff = 32;
    plant.Transform.Palette[9][0] = 2;
    plant.Transform.Wind[0] = 1;
    plant.Transform.Bend = { 1, 0, 0, 1 };
    plant.Count = 3;
    std::array plants = { plant, plant };
    actors.Assemble(plants, camera, 1.5f);
    if (!actors.Wind || actors.Plants.Vertices.size() != 6 || actors.Plants.Indices.size() != 6 || actors.Plants.Draws.size() != 2 || actors.Plants.Alpha.size() != 4)
        return 15;
    if (actors.Plants.Vertices[0].Position[2] != 5 || actors.Plants.Vertices[1].Position[2] != 4 || actors.Plants.Draws.back().Offset != 0 || actors.Plants.Draws.back().Cutoff != 32)
        return 16;
    const auto blowing = actors.PlantRevision;
    actors.Assemble(plants, camera, 1.5f);
    if (actors.PlantRevision == blowing || actors.Sway == Actors::Grid{} || actors.Moving != Actors::Grid{} || actors.Changed)
        return 22;
    plants[1].Transform.Bend[0] = .75f;
    actors.Assemble(plants, camera, 1.5f);
    if (actors.PlantLayout != blowing || actors.Plants.Vertices[0].Position == actors.Plants.Vertices[3].Position)
        return 39;
    plants[1].Fade = { 10.f, .5f };
    actors.Assemble(plants, camera, 1.5f);
    if (actors.PlantLayout != actors.PlantRevision || actors.Plants.Vertices[0].Colour >> 24 != 255 || actors.Plants.Vertices[3].Colour >> 24 != 128)
        return 58;
    const auto faded = actors.PlantLayout;
    plants[1].Transform.Wind[0] = .5f;
    actors.Assemble(plants, camera, 1.5f);
    if (actors.PlantLayout != faded || actors.Plants.Vertices[4].Colour >> 24 != 128)
        return 59;
    plants[0].Count = 4;
    actors.Assemble(plants, camera, 1.5f);
    if (actors.PlantLayout != actors.PlantRevision)
        return 40;
    plants[1].Mask = std::make_shared<Opacity>(*mask);
    actors.Assemble(plants, camera, 1.5f);
    if (actors.PlantLayout != actors.PlantRevision || actors.Plants.Draws.back().Offset != 4)
        return 41;
    ++plants[1].Cutoff;
    actors.Assemble(plants, camera, 1.5f);
    if (actors.PlantLayout != actors.PlantRevision)
        return 42;
    actors.Assemble(std::span(plants).first(1), camera, 1.5f);
    if (actors.PlantLayout != actors.PlantRevision || actors.Plants.Alpha.size() != 4)
        return 43;
    actors.Assemble({}, camera, 1.5f);
    if (!actors.Changed || actors.Moving == Actors::Grid{} || actors.Sway != Actors::Grid{})
        return 23;
    if (actors.Wind || !actors.Plants.Indices.empty() || !actors.Plants.Draws.empty())
        return 17;
    auto overlay = std::make_shared<Skin>(*grass);
    overlay->GroundDetail = true;
    auto stones = plant;
    stones.Geometry = overlay;
    actors.Assemble(std::span(&stones, 1), camera, 1.5f);
    if (actors.Wind || !actors.Plants.Indices.empty() || actors.Nearby != Actors::Grid{})
        return 57;
    auto canopy = item;
    canopy.Mask = mask;
    canopy.Cutoff = 129;
    const auto tree = std::span(&canopy, 1);
    {
        // Unit-space triangles start the buffer. Each instanced part
        // addresses a suffix even if the terrain has no alpha test.
        Canopy coverage;
        coverage.Indices = { 1, 0, 2, 1, 2, 3, 4, 5, 6 };
        coverage.Draws = { { 0, 6, 0, 2, 2 }, { 6, 3, 0, 2, 2 } };
        if (coverage.WorldTriangles() != 3 || coverage.WorldDraws().size() != 2)
            return 69;
        coverage.Placed = 1;
        if (coverage.WorldTriangles() != 2 || coverage.WorldDraws().size() != 1)
            return 70;
        coverage.Placed = 0;
        if (coverage.WorldTriangles() || !coverage.WorldDraws().empty() || part.Tag(0, 0) != 7)
            return 71;
        auto card = std::make_shared<PropMesh>(*shape);
        card->Mask = 2;
        RigidPart placed = { card, part.Rows, 1u << 31 };
        if (placed.Tag(1, 0) != 63)
            return 72;
        card->Mask = 0;
        placed.ID = 0;
        if (placed.Tag(0, 0) != 23)
            return 73;
        const auto resident = std::make_shared<PropSet>(std::span(&placed, 1));
        Actors objects;
        objects.Assemble(tree, camera, 1.5f, resident);
        if (!objects.Plants.Indices.empty() || !objects.Indices.empty())
            return 74;
        objects.Assemble({}, camera, 1.5f, resident);
        if (objects.Changed || objects.Wind)
            return 75;
    }
    actors.Assemble(tree, camera, 1.5f);
    const auto still = actors.PlantRevision;
    if (!actors.Changed || actors.Moving == Actors::Grid{} || actors.Plants.Indices.empty())
        return 24;
    actors.Assemble(tree, camera, 1.5f);
    if (actors.PlantRevision != still || actors.Changed || actors.Moving != Actors::Grid{} || actors.Nearby == Actors::Grid{})
        return 25;
    canopy.Cutoff = 127;
    actors.Assemble(tree, camera, 1.5f);
    if (actors.PlantRevision == still || !actors.Changed || actors.Plants.Draws.front().Cutoff != 127)
        return 26;
    actors.Assemble({}, camera, 1.5f);
    if (!actors.Changed || actors.Moving == Actors::Grid{} || !actors.Plants.Draws.empty())
        return 27;

    black::UnitMaterial material = {};
    material.Flags = 2;
    for (unsigned family : { 0u, 1u, 2u, 8u, 10u })
    {
        material.Class = std::uint8_t(family);
        if (material.Layered() != (family == 1 || family == 8))
            return 18;
    }
    material.Flags = 0;
    material.Class = 15;
    if (material.Occludes())
        return 31;
    material.Class = 1;
    if (!material.Occludes())
        return 32;
    material.Flags = 2;
    if (!material.Occludes())
        return 33;
    material.Class = 0;
    if (material.Occludes())
        return 34;
    material.Flags |= black::UnitMaterial::Cutout;
    if (!material.Occludes())
        return 35;
    // The early compiler and the live light field must agree on record counts.
    graphics::rt::Options lighting = {};
    lighting.Tracing = graphics::rt::Mode::Full;
    lighting.Shadows = lighting.Resample = lighting.BounceReservoirs = true;
    if (lighting.ReservoirRecords())
        return 76;
    lighting.Indirect = true;
    if (lighting.ReservoirRecords() != 3)
        return 77;
    lighting.Tracing = graphics::rt::Mode::Cached;
    if (lighting.ReservoirRecords() != 2)
        return 78;
    lighting.Tracing = graphics::rt::Mode::Full;
    lighting.BounceReservoirs = false;
    if (lighting.ReservoirRecords() != 1)
        return 79;
    lighting.Enabled = true;
    lighting.Quality = 3;
    if (!lighting.JointFilter())
        return 80;
    lighting.Passes = 2;
    if (lighting.JointFilter())
        return 81;
    graphics::rt::Options options = {};
    options.Enabled = true;
    if (options.NeedsActors())
        return 5;
    for (auto mode : { graphics::rt::Mode::Full, graphics::rt::Mode::Cached })
    {
        options.Tracing = mode;
        options.Occlusion = true;
        if (!options.NeedsActors())
            return 6;
        options.Occlusion = false;
        if (options.NeedsActors() || options.Active())
            return 7;
    }
    for (const auto feature : { &graphics::rt::Options::Shadows, &graphics::rt::Options::Indirect, &graphics::rt::Options::Reflections, &graphics::rt::Options::Volume })
    {
        options = {};
        options.Occlusion = false;
        options.*feature = true;
        if (options.NeedsActors() || options.Active() || options.Lighting())
            return 9;
        options.Enabled = true;
        if (!options.NeedsActors() || !options.Active() || !options.Lighting())
            return 10;
        options.View = graphics::rt::Debug::Alignment;
        if (!options.NeedsActors() || !options.Active() || options.Lighting())
            return 11;
    }
    options = { .Enabled = true, .Occlusion = false, .Reflections = true };
    if (!options.Reflects() || !options.Active() || !options.NeedsActors())
        return 36;
    options.View = graphics::rt::Debug::Reflections;
    if (!options.Reflects() || !options.Lighting())
        return 37;
    options.View = graphics::rt::Debug::Geometry;
    if (options.Reflects() || options.Lighting())
        return 38;
    // Two cards in a single draw are separated by 20 metres on world Z.
    auto cards = std::make_shared<Skin>(*grass);
    cards->Indices = { 0, 1, 2, 2, 3, 3, 4, 5 };
    std::array<Skin::Blade, 6> separated = {};
    for (unsigned i = 0; i < separated.size(); ++i)
    {
        separated[i] = blades[i % 3];
        if (i >= 3)
            separated[i].Position[0] += 20;
    }
    cards->Vertices.resize(sizeof(separated));
    std::memcpy(cards->Vertices.data(), separated.data(), sizeof(separated));
    Instance pair = plant;
    pair.Geometry = cards;
    pair.Transform.Bend = {};
    pair.Count = cards->Indices.size();
    Actors patches;
    patches.Assemble(std::span(&pair, 1), camera, 1.5f);
    if (!patches.Sway[2 * 32] || !patches.Sway[12 * 32] || patches.Nearby[7 * 32] || patches.Sway != patches.Nearby)
        return 44;
    patches.Assemble({}, camera, 1.5f);
    if (!patches.Moving[2 * 32] || !patches.Moving[12 * 32] || patches.Moving[7 * 32])
        return 45;
    for (const auto view : { graphics::rt::Debug::Traversal, graphics::rt::Debug::Candidates, graphics::rt::Debug::Reuse, graphics::rt::Debug::Rejection, graphics::rt::Debug::Rays })
    {
        options = { .Enabled = true, .View = view, .Tracing = graphics::rt::Mode::Cached, .Shadows = true, .Reflections = true };
        if (!options.Heatmap() || !options.NeedsActors() || !options.Active() || options.Lighting())
            return 39;
        options.Occlusion = false;
        if (options.Heatmap() || options.Active())
            return 40;
    }
    using graphics::rt::Debug;
    for (const auto view : { Debug::RawShadows, Debug::Shadows, Debug::Direct, Debug::Indirect, Debug::Scattering, Debug::Sunlight })
    {
        options = { .Enabled = true, .View = view, .Tracing = graphics::rt::Mode::Cached, .Shadows = true, .Reflections = true, .Indirect = true, .Volume = true };
        if (!options.Active() || !options.NeedsActors() || !options.Lighting() || options.Reflects() || options.Heatmap() || options.DenoiseAO() || options.DenoiseGI() != (view == Debug::Indirect))
            return 67;
        options.Shadows = view == Debug::Indirect || view == Debug::Scattering;
        options.Indirect = view != Debug::Indirect;
        options.Volume = view != Debug::Scattering;
        if (options.Active() || options.NeedsActors() || options.Lighting())
            return 68;
    }
    options = { .Enabled = true, .Tracing = graphics::rt::Mode::Cached, .Indirect = true };
    if (!options.DenoiseAO() || !options.DenoiseGI())
        return 26;
    options.Occlusion = false;
    if (!options.NeedsActors() || options.DenoiseAO() || !options.DenoiseGI())
        return 27;
    options.SVGF = false;
    if (options.DenoiseAO() || options.DenoiseGI() || !options.Lighting())
        return 28;
    options.SVGF = options.Occlusion = true;
    options.FilterGI = false;
    if (!options.DenoiseAO() || options.DenoiseGI())
        return 29;
    options.FilterAO = false;
    options.FilterGI = true;
    if (options.DenoiseAO() || !options.DenoiseGI())
        return 30;
    return 0;
}

static const runner::tests::Suite Test(BRUNNER_TEST_NAME, Run);
