#include <algorithm>
#include <cmath>
#include <foundry/black/Camera.hpp>
#include <graphics/raster/Lighting.hpp>
#include <graphics/rt/Options.hpp>
#include <graphics/scene/Poses.hpp>
#include <runner/tests/Suite.hpp>

/// @return Whether the captured view preserves the guest camera, including its principal point and depth.
static int Run()
{
    using graphics::scene::Camera;
    black::RenderCamera source = {};
    if (Camera::Capture(source))
        return 1;
    source.NearPlane = 0.125f;
    source.FarPlane = 1024.f;
    if (Camera::Capture(source))
        return 2;

    // The camera at (3, 2, 4) looks down world X. Project onto a shifted window with Y down.
    source.Projection[0].Direction = { 0.625f, 0.25f, 1.f };
    source.Projection[1].Direction = { 0.f, -1.5f, 0.f };
    source.Projection[2].Direction = { 1.f, 0.f, 0.f };
    source.Projection[3].Direction = { -5.875f, 2.25f, -3.f };
    const auto camera = Camera::Capture(source);
    constexpr Camera::Vector Position = { 3.f, 2.f, 4.f, 1.f };
    constexpr Camera::Vector Lens = { 2.f, 3.f, 0.25f, 0.5f };
    if (!camera || camera->ViewToWorld[3] != Position || camera->Projection != Lens)
        return 3;
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned j = 0; j < 4; ++j)
        {
            float value = 0;
            for (unsigned k = 0; k < 4; ++k)
                value += camera->WorldToView[i][k] * camera->ViewToWorld[k][j];
            if (std::abs(value - float(i == j)) > 0.00001f)
                return 4;
        }
    const auto& depth = camera->Depth;
    if (std::abs(depth[0] + depth[1] / source.NearPlane) > 0.00001f || std::abs(depth[0] + depth[1] / source.FarPlane - 1.f) > 0.00001f)
        return 5;
    using namespace graphics::scene;
    Pose pose = {};
    for (int i = 0; i < 2; ++i)
        pose.Clip[i][3] = camera->WorldToView[3][i] * camera->Projection[i] + camera->Projection[2 + i] * camera->WorldToView[3][2];
    pose.Clip[3][3] = camera->WorldToView[3][2];
    for (float component : pose.Origin(*camera))
        if (std::abs(component) > .0001f)
            return 6;

    Instance actor = {};
    actor.Geometry = std::make_shared<Skin>();
    Instance candidates[3] = {};
    candidates[0].Geometry = std::make_shared<Skin>();
    candidates[1].Geometry = candidates[2].Geometry = actor.Geometry;
    candidates[1].Position[0] = 0.75f;
    candidates[2].Position[0] = -0.5f;
    if (Poses::Nearest(actor, candidates) != &candidates[2])
        return 7;
    candidates[2].Position[0] = -0.75f;
    if (Poses::Nearest(actor, candidates))
        return 8;
    actor.Position[1] = 8.f;
    if (Poses::Nearest(actor, candidates))
        return 9;
    using namespace graphics::raster;
    Options options = {};
    options.Enhanced = true;
    auto unit = std::make_shared<Mesh>();
    unit->Celestial = { 3, 20, 4 };
    unit->Moon = true;
    unit->Fixtures.push_back({ { 6, 2, 4 }, { 1, .82f, .58f } });
    Geometry geometry = {};
    geometry.Units.push_back(unit);
    graphics::scene::Emitter::Build(unit->Fixtures, geometry.Lights);
    Lighting lighting(*camera, options, {}, 641, 481);
    const auto matrices = lighting.Illuminate(*camera, options, &geometry);
    if (lighting.Volume[0] != 321 || lighting.Volume[1] != 241 || lighting.World != camera->ViewToWorld || geometry.Lights.size() != 1 || geometry.Lights.front().Position[2] != 4 || lighting.Colour[2] <= lighting.Colour[0])
        return 10;
    // Project the same point through the shadow caster and receiver paths.
    for (unsigned i = 0; i < matrices.size(); ++i)
    {
        const auto& matrix = matrices[i];
        const auto& image = lighting.Shadow[i];
        const auto projected = matrix[0] * 6 + matrix[1] * 2 + matrix[2] * 4 + matrix[3];
        if (!std::isfinite(projected) || std::abs(projected - image[2] * 3 - image[3]) > 1e-5f)
            return 11;
    }
    options.Shadows = 0;
    options.Shafts = 0;
    options.Water = 0;
    options.Waves = 0;
    options.Lights = 0;
    if (options.NeedsLevel() || options.CastsShadows() || !options.Active())
        return 12;
    options.Reflections = 0;
    options.Bounce = 0;
    if (options.Active() || options.ChangesMaterials())
        return 13;
    options.Shafts = 1;
    options.Density = 0;
    if (options.HasShafts() || options.Active())
        return 14;
    options.Waves = 1;
    if (!options.NeedsLevel() || !options.ChangesMaterials() || options.Active())
        return 15;
    options.Mode = Occlusion::GTAO;
    if (!options.Active())
        return 16;
    options.Strength = 0;
    if (options.Active())
        return 17;
    graphics::rt::Options tracing = {};
    tracing.Enabled = true;
    tracing.Occlusion = false;
    if (tracing.Active())
        return 18;
    tracing.View = graphics::rt::Debug::Geometry;
    if (!tracing.Active())
        return 19;
    tracing.Enabled = false;
    if (tracing.Active())
        return 20;
    tracing.Enabled = true;
    tracing.Volume = true;
    if (tracing.Lighting())
        return 21;
    tracing.View = graphics::rt::Debug::Off;
    if (!tracing.Lighting() || !tracing.Active() || !tracing.NeedsActors())
        return 22;
    // Walking changes the direction to the same disc. Crossing into the
    // neighbouring moon's region changes the source even with identical tint.
    const auto sky = Lighting::Resolve(*camera, &geometry);
    auto moved = *camera;
    moved.ViewToWorld[3][0] += .02f;
    const auto shifted = Lighting::Resolve(moved, &geometry);
    if (sky.Centre != unit->Celestial || !shifted.SameSource(sky) || shifted.Direction == sky.Direction || Lighting::Resolve(moved, nullptr).SameSource(sky))
        return 23;
    auto adjacent = std::make_shared<Mesh>();
    adjacent->Moon = true;
    adjacent->Celestial = { 40, 20, 4 };
    geometry.Units.push_back(adjacent);
    moved.ViewToWorld[3][0] = 40;
    const auto next = Lighting::Resolve(moved, &geometry);
    if (next.SameSource(sky) || next.Tint != sky.Tint || next.Direction != sky.Direction)
        return 24;
    adjacent->Moon = false;
    if (Lighting::Resolve(moved, &geometry).SameSource(next))
        return 25;
    // A sample step on the rotated camera changes world Z and Y. The sign
    // must reconstruct the prior ray from the current ray, including Y down.
    auto sample = *camera;
    sample.Projection[2] += 1.f / 1024;
    sample.Projection[3] -= 3.f / 2048;
    constexpr Camera::Vector Shift = { 0.f, -1.f / 2048, 1.f / 2048, 1.f };
    if (sample.SampleShift(*camera, Lens, Lens) != Shift)
        return 26;
    // Even if the sampled projection still matches, an actual lens change,
    // a tiny translation, a pan or a clip change must reject in-place reuse.
    auto lens = Lens;
    lens[2] = std::nextafter(lens[2], 1.f);
    if (sample.SampleShift(*camera, lens, Lens) != Camera::Vector{} || sample.SampleShift(*camera, Lens, {}) != Camera::Vector{})
        return 27;
    moved = *camera;
    moved.WorldToView[3][0] = std::nextafter(moved.WorldToView[3][0], 0.f);
    if (sample.SampleShift(moved, Lens, Lens) != Camera::Vector{})
        return 28;
    moved = *camera;
    moved.WorldToView[0][0] += 1.e-6f;
    if (sample.SampleShift(moved, Lens, Lens) != Camera::Vector{})
        return 29;
    moved = *camera;
    moved.Depth[1] *= 2;
    if (sample.SampleShift(moved, Lens, Lens) != Camera::Vector{})
        return 30;
    // A preloaded moon cannot steer the mission's fitted source.
    geometry.LevelID = 1;
    geometry.Unit = 1;
    geometry.Sky = graphics::scene::LightProfile::Read(LIGHTING_DIRECTORY, { geometry.LevelID, geometry.Unit }).Sky;
    const auto first = Lighting::Resolve(*camera, &geometry);
    const auto secondView = Lighting::Resolve(moved, &geometry);
    if (!first.Moon || first.Centre || first.Direction != secondView.Direction || !first.SameSource(secondView) || first.Tint == sky.Tint || first.Ambient[0] >= first.Ambient[2] || first.Tint[0] >= first.Tint[2])
        return 31;
    geometry.Unit = 2;
    geometry.Sky = graphics::scene::LightProfile::Read(LIGHTING_DIRECTORY, { geometry.LevelID, geometry.Unit }).Sky;
    if (!first.SameSource(Lighting::Resolve(*camera, &geometry)))
        return 32;
    // A unit override still takes effect without a resident mesh change.
    (*geometry.Sky->Angles)[0] += 10;
    if (first.SameSource(Lighting::Resolve(*camera, &geometry)))
        return 32;
    geometry.LevelID = 8;
    geometry.Unit = 1;
    geometry.Sky = graphics::scene::LightProfile::Read(LIGHTING_DIRECTORY, { geometry.LevelID, geometry.Unit }).Sky;
    const auto gulag = Lighting::Resolve(*camera, &geometry);
    if (gulag.Moon || gulag.Centre || std::abs(gulag.Direction[0] - .206773f) > .00001f || std::abs(gulag.Direction[1] - .743145f) > .00001f || std::abs(gulag.Direction[2] - .636381f) > .00001f)
        return 33;
    geometry.Unit = 2;
    geometry.Sky = graphics::scene::LightProfile::Read(LIGHTING_DIRECTORY, { geometry.LevelID, geometry.Unit }).Sky;
    if (!Lighting::Resolve(*camera, &geometry).SameSource(gulag))
        return 37;
    // Without angles the resident sky mesh steers the source, which keeps the mesh's tint.
    geometry.Sky->Angles.reset();
    const auto indoor = Lighting::Resolve(*camera, &geometry);
    if (indoor.Centre != sky.Centre || indoor.Direction != sky.Direction || indoor.Ambient != gulag.Ambient || !std::equal(sky.Tint.begin(), sky.Tint.begin() + 3, indoor.Tint.begin()) || indoor.Tint[3] != gulag.Tint[3] || indoor.SameSource(sky))
        return 34;
    geometry.Unit = 1;
    geometry.LevelID = 9;
    geometry.Sky.reset();
    geometry.Units = {};
    if (!Lighting::Resolve(*camera, &geometry).SameSource(Lighting::Resolve(*camera, nullptr)))
        return 35;
    for (unsigned id : { 0u, 1u, 3u, 4u, 5u, 6u, 7u, 8u })
    {
        geometry.LevelID = static_cast<std::uint8_t>(id);
        geometry.Sky = graphics::scene::LightProfile::Read(LIGHTING_DIRECTORY, { id, 1 }).Sky;
        const auto light = Lighting::Resolve(*camera, &geometry);
        if (!(light.Ambient[3] > 0 && light.Ambient[3] < .3f && light.Tint[3] > 0 && light.Tint[3] < 1) || light.Ambient == sky.Ambient)
            return 36;
    }
    return 0;
}

static const runner::tests::Suite Test(BRUNNER_TEST_NAME, Run);
