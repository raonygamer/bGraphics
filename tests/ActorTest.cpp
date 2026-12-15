#include <graphics/rt/Options.hpp>
#include <graphics/scene/Actors.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

/// @return Zero when the model stream agrees with camera projection, blended vertices and receiver cells.
int main()
{
    using namespace graphics::scene;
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
    vertices[2].Position[1] = 1;
    vertices[3].Position[2] = 1;
    mesh->Vertices.resize(sizeof(vertices));
    std::memcpy(mesh->Vertices.data(), vertices.data(), sizeof(vertices));
    item.Geometry = mesh;
    item.Count = mesh->Indices.size();

    Instance model = item;
    auto skin = std::make_shared<Skin>();
    skin->Indices = { 0, 1, 2 };
    std::array<Skin::Vertex, 3> weighted = {};
    for (unsigned i = 0; i < weighted.size(); ++i)
    {
        weighted[i].Position = vertices[i].Position;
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
    const std::array draws = { item, foreground, model };
    Actors actors;
    actors.Assemble(draws, camera, 1.5f);
    if (actors.Positions.size() != 7 || actors.Indices != std::vector<std::uint32_t>({ 0, 1, 2, 3, 0, 1, 4, 5, 6 }))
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
    for (const auto feature : { &graphics::rt::Options::Shadows, &graphics::rt::Options::Indirect, &graphics::rt::Options::Volume })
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
        if (options.NeedsActors() || !options.Active() || options.Lighting())
            return 11;
    }
    return 0;
}
