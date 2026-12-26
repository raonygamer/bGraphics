#include <foundry/host/d3d/D3DLayout.hpp>
#include <graphics/raster/ParticleTracker.hpp>
#include <graphics/scene/Fixture.hpp>
#include <runner/tests/Suite.hpp>

#include <algorithm>
#include <cmath>

/// @return Zero if world lights, spot cones, clustering and temporal response match the active view.
static int Run()
{
    using namespace graphics::raster;
    foundry::host::d3d::layout::Light light = {};
    light.Type = 2;
    light.Diffuse = { 1, .5f, 0, 1 };
    light.Position = { 5, 0, 3 };
    light.Direction = { 0, 2, 0 };
    light.Range = 42;
    light.Theta = .4f;
    light.Phi = .8f;
    light.Attenuation = { 1, 0, 2 };
    LightSet lights;
    lights.AddMuzzle({ 1, 2, 3, 0 }, 1.f, 0);
    lights.AddMuzzle({ 1, 2, 3, 0 }, 0.f, 100);
    if (!lights.Sources.empty())
        return 90;
    lights.AddMuzzle({ 1, 2, 3, 0 }, 1.f, 150);
    if (lights.Sources.size() != 1 || lights.Sources[0].Position[3] != 2.5f || lights.Sources[0].Colour[0] < .5f)
        return 91;
    const auto muzzle = lights.Keys[0];
    lights.Clear();
    lights.AddMuzzle({ 2, 3, 4, 0 }, 1.5f, 25);
    if (lights.Sources.size() != 1 || lights.Keys[0] != muzzle || lights.Sources[0].Colour[0] >= .1f)
        return 92;
    lights.Clear();
    lights.Add(light);
    lights.Add(light);
    const auto first = [&]() -> const graphics::scene::Emitter&
    {
        return lights.Sources.front();
    };
    if (lights.Sources.size() != 1 || first().Position[0] != 5 || first().Position[3] != 30 || first().Cone[1] != 1 || std::abs(first().Cone[3] - std::cos(.4f)) > 1.e-5f || first().Shape[2] != 2)
        return 1;
    light.Position[2] = 4;
    light.Phi = .1f;
    lights.Add(light);
    light.Type = 3;
    lights.Add(light);
    if (lights.Sources.size() != 1)
        return 2;
    light.Type = 1;
    for (int i = 12; i > 0; --i)
    {
        light.Position[2] = float(i);
        lights.Add(light);
    }
    if (lights.Sources.size() != 13 || lights.Sources[1].Position[2] != 12 || lights.Sources[1].Cone[3] != -1 || lights.Sources.back().Position[2] != 1)
        return 3;
    lights.Add({ 5, 0, 1.5f, 1 }, { 1, 1, 0, 4 }, 0);
    if (lights.Sources.back().Colour[0] != 4 || lights.Sources.back().Shape[2] != 5)
        return 4;
    // A device light keeps its key while its colour changes and takes a new one where it moves.
    LightSet keyed;
    light.Position = { 1, 2, 3 };
    keyed.Add(light);
    light.Diffuse[0] = .5f;
    keyed.Add(light);
    light.Position[0] = 2;
    keyed.Add(light);
    if (keyed.Sources.size() != 3 || keyed.Keys.size() != 3 || keyed.Keys[0] != keyed.Keys[1] || keyed.Keys[2] == keyed.Keys[0])
        return 90;

    ParticleTracker tracker;
    lights.Clear();
    tracker.Observe({ 5, 0, 3, 2 }, { 1, 0, 0, 1 });
    tracker.Observe({ 5.25f, 0, 3, 2 }, { 0, 1, 0, 1 });
    tracker.Resolve(.016f, lights);
    if (lights.Sources.size() != 1 || first().Position[0] != 5.125f || first().Colour[0] != .5f || first().Colour[1] != .5f)
        return 5;
    lights.Clear();
    tracker.Resolve(.016f, lights);
    if (lights.Sources.size())
        return 6;
    for (int frame = 0; frame < 3; ++frame)
    {
        lights.Clear();
        tracker.Observe({ 5, 0, 3, 2 }, { 1, 0, 0, 1 });
        tracker.Resolve(.016f, lights);
    }
    lights.Clear();
    tracker.Resolve(.06f, lights);
    if (lights.Sources.size() != 1 || std::abs(first().Colour[0] - std::exp(-1.f)) > 1.e-5f)
        return 7;
    lights.Clear();
    tracker.Resolve(.1f, lights);
    if (lights.Sources.size())
        return 8;
    tracker.Observe({ 5, 0, 3, 2 }, { 1, 1, 1, 1 });
    tracker.Reset();
    tracker.Resolve(.016f, lights);
    if (lights.Sources.size())
        return 9;

    // A single bright observation grows even after the sprite disappears.
    const auto burst = [&](float seconds)
    {
        lights.Clear();
        tracker.Resolve(seconds, lights);
        return lights.Sources.size() ? first().Colour[0] : 0.f;
    };
    tracker.Observe({ 5, 0, 3, 8 }, { 1, .5f, .2f, 3 });
    const auto onset = burst(.015f);
    if (onset <= 0 || onset >= 1.5f || first().Position[3] >= 8.f)
        return 10;
    const auto peak = burst(.06f);
    if (std::abs(peak - 3.f) > 1.e-5f || first().Position[3] < 7.99f)
        return 11;
    const auto tail = burst(.22f);
    if (std::abs(tail - peak * std::exp(-1.f)) > 1.e-5f)
        return 12;
    for (int frame = 0; frame < 5; ++frame)
        burst(.2f);
    if (lights.Sources.size())
        return 13;
    tracker.Observe({ 5, 0, 3, 8 }, { 1, .5f, .2f, 3 });
    float split = 0;
    for (int frame = 0; frame < 59; ++frame)
        split = burst(.005f);
    if (std::abs(split - tail) > 1.e-4f)
        return 14;
    tracker.Reset();
    if (burst(.01f))
        return 15;

    // A burst of individually dim quads needs the same envelope as one bright sprite.
    for (int i = 0; i < 25; ++i)
        tracker.Observe({ 5, 0, 3, 8 }, { .3f, .15f, .06f, .5f });
    const float start = burst(.015f);
    if (!(start > 0 && start < .75f) || std::abs(burst(.06f) - .75f) > 1.e-5f || std::abs(burst(.22f) - .75f * std::exp(-1.f)) > 1.e-5f)
        return 21;
    tracker.Reset();

    // A tracked light keeps its key while it moves and fades. A new track takes a new one.
    lights.Clear();
    tracker.Observe({ 5, 0, 3, 2 }, { 1, 0, 0, 1 });
    tracker.Resolve(.016f, lights);
    const auto key = lights.Keys.size() == 1 ? lights.Keys.front() : 0;
    lights.Clear();
    tracker.Observe({ 5.1f, 0, 3, 2 }, { .5f, 0, 0, 1 });
    tracker.Resolve(.016f, lights);
    if (lights.Keys.size() != 1 || lights.Sources.size() != 1 || lights.Keys.front() != key)
        return 88;
    tracker.Reset();
    lights.Clear();
    tracker.Observe({ 5, 0, 3, 2 }, { 1, 0, 0, 1 });
    tracker.Resolve(.016f, lights);
    if (lights.Keys.size() != 1 || lights.Keys.front() == key)
        return 89;
    tracker.Reset();

    // A world event must survive a full sprite pool and never depend on
    // how many frames the camera saw. Ignore debris and inactive slots.
    lights.Clear();
    const LightSet::Vector pivot = { 0, 0, 0, 1 };
    // A culled fireball must follow the same clock as a continuously live
    // one. Simulate a missing pool entry, a pause, reappearance and reuse.
    LightSet tracked;
    for (float time : { 2.075f, 2.2f, 2.2f, 2.35f, 2.8f, 3.5f })
    {
        tracked.BeginEffects(3, time);
        if (time == 2.075f || time == 2.35f)
            tracked.AddEffect(pivot, "EX_G_BARREL", 2, time, 7);
        tracked.EndEffects();
        LightSet live;
        live.AddEffect(pivot, "EX_G_BARREL", 2, time);
        if (tracked.Sources != live.Sources)
            return 58;
    }
    tracked.BeginEffects(3, 4);
    tracked.AddEffect(pivot, "EX_G_MINE", 4, 4, 7);
    tracked.EndEffects();
    tracked.BeginEffects(3, 4.3f);
    tracked.AddEffect({ 10, 0, 0, 1 }, "EX_G_BARREL", 4.25f, 4.3f, 7);
    tracked.EndEffects();
    if (tracked.Sources.size() != 2)
        return 59;
    tracked.BeginEffects(3, 4.1f);
    tracked.EndEffects();
    if (!tracked.Sources.empty())
        return 60;
    tracked.AddEffect(pivot, "EX_G_MINE", 4, 4.1f, 7);
    tracked.BeginEffects(4, 4.2f);
    tracked.EndEffects();
    if (!tracked.Sources.empty())
        return 61;

    // The puffs of a fireball outlive its light. They must not return as
    // new lights, while embers and burning debris keep their own.
    const auto puff = [&](float age, LightSet::Vector point)
    {
        tracked.BeginEffects(5, 10);
        tracked.AddEffect(pivot, "EX_G_CAR", 10, 10, 7);
        tracked.EndEffects();
        tracked.BeginEffects(5, 10 + age);
        tracked.EndEffects();
        const auto before = tracked.Sources.size();
        tracked.Add(point, { 1, .7f, .4f, 2 }, 0);
        return tracked.Sources.size() - before;
    };
    if (puff(1.6f, { .2f, 6, 0, 13 }) || puff(1.6f, { .6f, 9, 0, 14 }) || puff(1.2f, { .6f, 9, 0, 14 }) || puff(2.4f, { 0, 2, 0, 8 }))
        return 91;
    if (puff(1.6f, { .2f, 6, 0, 1.5f }) != 1 || puff(1.6f, { 5, 2, 0, 6 }) != 1 || puff(1.6f, { 0, 12, 0, 13 }) != 1 || puff(2.6f, { .2f, 6, 0, 13 }) != 1)
        return 92;

    // A full table of embers must leave room for a fireball, in any order,
    // and equal embers must not take places from each other.
    for (const bool late : { false, true })
    {
        ParticleTracker crowd;
        for (int frame = 0; frame < 8; ++frame)
        {
            lights.Clear();
            const auto fireball = [&]
            {
                if (frame >= 4)
                    crowd.Observe({ 0, 40, 0, 13 }, { 1, .7f, .4f, 1 });
            };
            if (!late)
                fireball();
            for (int i = 0; i < 160; ++i)
                crowd.Observe({ float(i % 16) * 4, 0, float(i / 16) * 4, 1 }, { .3f, .2f, .1f, .3f });
            if (late)
                fireball();
            crowd.Resolve(.016f, lights);
            const auto fireballs = std::ranges::count_if(lights.Sources, [](const graphics::scene::Emitter& source)
            {
                return source.Position[1] == 40;
            });
            if (lights.Sources.size() != 128 || fireballs != (frame >= 4))
                return 93;
            if (frame < 4 && std::ranges::any_of(lights.Keys, [&](std::uint64_t key)
            {
                return (key & 0xffffffff) >= 128;
            }))
                return 94;
        }
    }
    lights.Clear();

    lights.AddEffect(pivot, "EX_G_GRD", 0, -.01f);
    lights.AddEffect(pivot, "EX_G_GRD", 0, 1.5f);
    lights.AddEffect(pivot, "EX_G_GRD", 0, NAN);
    lights.AddEffect(pivot, "EX_G_SHRAPN2", 0, .05f);
    lights.AddEffect(pivot, "EX_G_PAPER", 0, .05f);
    if (!lights.Sources.empty())
        return 43;
    const auto sample = [&](float age)
    {
        lights.Clear();
        lights.AddEffect(pivot, "EX_G_GRD", 0, age);
        return lights.Sources.empty() ? graphics::scene::Emitter{} : first();
    };
    const auto flash = sample(0), expanded = sample(.075f), fading = sample(.345f);
    if (flash.Colour[0] <= 0 || flash.Colour[0] >= expanded.Colour[0] || flash.Position[3] >= expanded.Position[3] || expanded.Position != fading.Position || expanded.Position[1] <= expanded.Colour[3])
        return 44;
    if (std::abs(fading.Colour[0] - expanded.Colour[0] * std::exp(-1.f)) > 1.e-5f || sample(.075f) != expanded)
        return 45;
    for (int i = 0; i < 144; ++i)
        tracker.Observe({ float(i % 12) * .4f - 2.2f, 1, float(i / 12) * .4f - 2.2f, 1 }, { 1, .6f, .15f, 1 });
    tracker.Resolve(.016f, lights);
    if (lights.Sources.size() != 1 || first() != expanded)
        return 46;
    tracker.Reset();
    lights.Clear();
    lights.AddEffect(pivot, "FL_W_FIR_M02", 0, 0);
    lights.AddEffect(pivot, "EX_G_CAR", 0, .075f);
    lights.Add(pivot, { 1, .5f, .2f, 4 }, 0);
    lights.AddEffect({ 10, 0, 0, 1 }, "EX_G_BARREL", 0, .075f);
    if (lights.Sources.size() != 3 || lights.Sources[1].Cone[3] != graphics::scene::Emitter::Explosion || lights.Sources[2].Position[0] != 10)
        return 47;
    lights.Clear();

    // Treneska queues the tank flash and fire at the same time, a second apart.
    const std::string_view tank("EX_G_GAS\0xyz", 12);
    if (!lights.AddEffect(pivot, tank, 18.7f, 18.75f) || lights.AddEffect(pivot, "FL_W_FIR_M10", 19.7f, 18.75f) || lights.AddEffect(pivot, "EX_G_TYRE", 18.7f, 18.75f))
        return 48;
    if (lights.Sources.size() != 1 || first().Cone[3] != graphics::scene::Emitter::Explosion || !lights.AddEffect(pivot, "FL_W_FIR_M10", 19.7f, 19.7f))
        return 49;
    for (const auto name : { "EX_G_VCLEVO5", "EX_G_CAR03", "EX_G_BMETAL" })
    {
        lights.Clear();
        if (!lights.AddEffect(pivot, name, 1, 1.075f) || lights.Sources.size() != 1 || first().Cone[3] != graphics::scene::Emitter::Explosion)
            return 50;
    }
    lights.Clear();

    using graphics::scene::Fixture;
    using Gradient = Fixture::Gradient;
    Fixture::Vertex pool[] = {
        { { 0, 0, 0 }, 1, 0x383838, {} },
        { { -2, 0, -2 }, 1, 0, {} },
        { { 2, 0, -2 }, 1, 0, {} },
        { { 2, 0, 2 }, 1, 0, {} },
        { { -2, 0, 2 }, 1, 0, {} },
        { { 0, 1, 0 }, 1, 0xffffff, {} },
        { { .1f, 1, 0 }, 1, 0, {} },
        { { 0, 1, .1f }, 1, 0, {} }
    };
    const std::uint32_t fan[] = { 0, 1, 2, 0, 2, 3, 0, 3, 4, 0, 4, 1, 5, 6, 7 };
    std::vector<Fixture> bulbs;
    const auto floor = std::span(fan).first<12>();
    if (Fixture::Extract(pool, floor, { 1, 1, 1 }, false, bulbs) != Gradient::Illumination || !bulbs.empty())
        return 51;
    if (Fixture::Extract(pool, floor, { 1, 1, 1 }, true, bulbs) != Gradient::Other || !bulbs.empty())
        return 52;
    if (Fixture::Extract(pool, fan, { 1, 1, 1 }, false, bulbs) != Gradient::Other || bulbs.size() != 1)
        return 53;
    pool[0].Colour = 0;
    if (Fixture::Extract(pool, floor, { 1, 1, 1 }, false, bulbs) != Gradient::Other)
        return 54;

    // A Foundry sky sheet exceeds the extent of a local emitter and has
    // no vertex colour gradient. The same geometry without the tag is sky.
    for (auto& vertex : std::span(pool).first<5>())
        vertex.Position[0] *= 40;
    std::vector<Fixture> wash;
    if (Fixture::Extract(pool, floor, { 1, 1, 1 }, false, wash, nullptr, .09f, true) != Gradient::Illumination || !wash.empty())
        return 58;
    if (Fixture::Extract(pool, floor, { 1, 1, 1 }, false, wash) != Gradient::Other ||
        Fixture::Extract(pool, floor, { 1, 1, 1 }, false, wash, nullptr, 0, true) != Gradient::Other ||
        Fixture::Extract(pool, fan, { 1, 1, 1 }, false, wash, nullptr, .09f, true) != Gradient::Other)
        return 59;

    const Fixture::Vertex strip[] = {
        { { -.1f, 4, 0 }, 1, 0xffffff, {} },
        { { .1f, 4, 0 }, 1, 0xffffff, {} },
        { { -1, 0, 0 }, 1, 0, {} },
        { { 1, 0, 0 }, 1, 0, {} }
    };
    std::vector<Fixture> fixtures;
    const std::uint32_t beam[] = { 0, 1, 2, 2, 1, 3 }, invalid[] = { 1, 2, 4 };
    {
        // Veblensk's windows have several overlapping broad, tapering
        // gradients. They must never inject an electric lamp into the room.
        const Fixture::Vertex window[] = {
            { { -.7f, 4, 0 }, 1, 0xffffff, {} },
            { { .7f, 4, 0 }, 1, 0xffffff, {} },
            { { -.3f, 0, 0 }, 1, 0, {} },
            { { .3f, 0, 0 }, 1, 0, {} }
        };
        std::vector<Fixture> openings;
        if (Fixture::Extract(window, beam, { 1, 1, 1 }, false, fixtures, &openings) != Gradient::Shaft || !fixtures.empty() || openings.size() != 1)
            return 74;
    }
    if (Fixture::Extract(strip, invalid, { 1, 1, 1 }, true, fixtures) != Gradient::Other || !fixtures.empty())
        return 16;
    if (Fixture::Extract(strip, beam, { 1, .5f, .2f }, false, fixtures) != Gradient::Shaft || fixtures.size() != 1)
        return 17;
    auto fixture = fixtures.front();
    if (std::abs(fixture.Position[1] - 3.88f) > .001f || fixture.Axis[1] != -1)
        return 18;
    if (std::abs(fixture.BeamCosine - 4.f / std::sqrt(17.f)) > .0001f)
        return 35;
    fixture.Add(fixtures);
    if (fixtures.size() != 1)
        return 19;
    fixture.Transform({ { { 0, 1, 0, 0 }, { -1, 0, 0, 0 }, { 0, 0, 1, 0 }, { 5, 0, 3, 1 } } });
    if (fixture.Axis[0] != 1 || std::abs(fixture.Position[0] - 1.12f) > .001f || fixture.Position[2] != 3)
        return 20;
    lights.Clear();
    lights.AddEffect({ 5, 0, -4, 1 }, "FL_W_FIR_M02", 0, 0);
    const auto flame = first();
    lights.Add({ 5, 1, -4, 2 }, { 1, .2f, 0, .4f }, 0);
    lights.Add({ 5.1f, .3f, -4, 8 }, { 1, .6f, .3f, 1.2f }, 0);
    if (lights.Sources.size() != 1 || first() != flame || first().Colour[3] <= 0)
        return 22;
    lights.Add({ 5, .4f, -4, 8 }, { 1, .8f, .6f, 3 }, 0);
    if (lights.Sources.size() != 2 || first() != flame)
        return 23;

    float dim = 2, bright = 0;
    for (int frame = 0; frame < 120; ++frame)
    {
        const float seconds = frame / 60.f;
        lights.Clear();
        lights.AddEffect({ 5, 0, -4, 1 }, "FL_W_FIR_M02", 0, seconds);
        lights.AddEffect({ 5, 0, -4, 1 }, "FL_W_FIR_M02", 0, seconds);
        lights.Add({ 5, .4f, -4, 2 }, { 1, .6f, .3f, 1.5f }, 0);
        if (lights.Sources.size() != 1 || first().Position != flame.Position || first().Colour[3] != flame.Colour[3])
            return 29;
        dim = std::min(dim, first().Colour[0]);
        bright = std::max(bright, first().Colour[0]);
        lights.AddEffect({ 5, 0, 3, 1 }, "FL_W_FIR_M02", 0, seconds);
        lights.AddEffect({ 5, 0, -4, 1 }, "FL_W_FIR_S01", 0, seconds);
        if (lights.Sources.size() != 3 || first().Colour == lights.Sources[1].Colour || lights.Sources[2].Colour[0] * 2 != first().Colour[0])
            return 30;
    }
    if (dim <= .75f || bright >= 1.55f || bright - dim < .4f)
        return 31;

    // A small fire exists before culling and must have identical radiance
    // with none, part or all of the additive layer submitted by the title.
    lights.BeginEffects(1, 10);
    lights.AddEffect({ 0, 0, 0, 1 }, "FL_W_FIR_S01", 0, 10);
    const auto barrel = first();
    if (std::abs(barrel.Position[1] - .46f) > .005f || barrel.Cone[0] < .5f || barrel.Cone[3] != graphics::scene::Emitter::Fire)
        return 84;
    for (float power : { .1f, .81f, .86f, .95f })
        lights.Add({ .1f, .48f, .06f, 4.82f }, { 1, .64f, .32f, power }, 0);
    if (lights.Sources.size() != 1 || first() != barrel)
        return 85;
    lights.AddEffect({ 0, 0, 0, 1 }, "EX_G_BARREL", 10, 10.08f);
    if (lights.Sources.size() != 2 || lights.Sources.back().Cone[3] != graphics::scene::Emitter::Explosion)
        return 86;
    lights.BeginEffects(1, 12);
    lights.EndEffects();
    if (!lights.Sources.empty())
        return 87;

    // The GPU skips disjoint subtrees with their negative size. Compare with a full scan.
    fixtures.clear();
    for (int i = -300; i <= 300; ++i)
    {
        fixture.Position = { float(i), 0, 0 };
        fixture.Range = float(2 + i * i % 29);
        fixture.Axis = { float((i + 300) % 3 - 1), 0, 0 };
        fixture.Add(fixtures);
    }
    std::vector<graphics::scene::Emitter> records;
    std::vector<Fixture> sheets;
    if (Fixture::Extract(strip, beam, { 1, .5f, .2f }, false, fixtures, &sheets, .25f, true) != Gradient::Shaft || fixtures.size() != 601 || sheets.size() != 1)
        return 26;
    // A double-ended streak can occur with either class 10 flag. It must
    // never create a local lamp, even when the bright section is narrow.
    Fixture::Vertex ribbon[] = {
        { { -1, 1, 0 }, 1, 0, {} }, { { 1, 1, 0 }, 1, 0, {} }, { { -.5f, 3, 8 }, 1, 0xffffff, {} }, { { .5f, 3, 8 }, 1, 0xffffff, {} }, { { -1, 5, 16 }, 1, 0, {} }, { { 1, 5, 16 }, 1, 0, {} }
    };
    const std::uint32_t ribbonFaces[] = { 0, 1, 2, 2, 1, 3, 2, 3, 4, 4, 3, 5 };
    std::vector<Fixture> sky;
    for (bool sheet : { false, true })
    {
        sky.clear();
        if (Fixture::Extract(ribbon, ribbonFaces, { 1, 1, 1 }, false, fixtures, &sky, .3f, sheet) != Gradient::Shaft || sky.size() != 1 || fixtures.size() != 601)
            return 55;
        if (!sky[0].Skylight || sky[0].Axis[1] >= 0 || sky[0].Position[2] != 8 || std::abs(sky[0].Radii[0] - 1) > .001f)
            return 56;
    }
    for (auto& vertex : ribbon)
        vertex.Position[1] = 0;
    sky.clear();
    if (Fixture::Extract(ribbon, ribbonFaces, { 1, 1, 1 }, false, fixtures, &sky) != Gradient::Illumination || !sky.empty())
        return 57;
    graphics::scene::Emitter::Build(sheets, records);
    const auto& shaft = records.front();
    if (shaft.Cone[1] != -1 || shaft.Cone[3] != 2 || shaft.Position[1] != 2 || shaft.Colour[0] != .25f)
        return 27;
    if (std::abs(shaft.Shape[0] - .1f) > .001f || shaft.Shape[1] != 1 || std::abs(shaft.Position[3] - std::sqrt(5.f)) > .001f)
        return 28;
    Fixture lamps[] = { { { 0, 4, 0 }, { 1, 1, 1 }, {}, 3 }, { { 0, 2, 0 }, { 1, 1, 1 }, {}, 3 } };
    Fixture::Aim(lamps, sheets);
    if (lamps[0].Axis[1] != -1 || lamps[0].Range <= 4 || lamps[1].Axis != Fixture::Point{} || lamps[1].Range != 3)
        return 32;
    auto window = sheets.front();
    window.Radii[0] = 2;
    window.Position[1] = 0;
    Fixture::Aim(lamps, std::span(&window, 1));
    if (lamps[1].Axis != Fixture::Point{})
        return 33;
    auto streak = sheets.front();
    streak.HalfLength = 15;
    streak.Position[1] = -13;
    Fixture::Aim(lamps, std::span(&streak, 1));
    if (lamps[1].Axis[1] != -1 || lamps[1].Range != lamps[0].Range)
        return 34;
    records.clear();
    graphics::scene::Emitter::Build(std::span(lamps, 1), records);
    if (records.size() != 1 || records.front().Shape[3] != lamps[0].BeamCosine || records.front().Cone[3] >= records.front().Shape[3])
        return 36;
    // A batched metal light can have a fan of short strips and no bulb.
    // Only strips sharing an origin at the fitting should create a light.
    Fixture lampStrips[] = {
        { { -.6f, .8f, 0 }, { .04f, .03f, .02f }, { -.6f, .8f, 0 }, 2, 1 },
        { { .6f, .8f, 0 }, { .04f, .03f, .02f }, { .6f, .8f, 0 }, 2, 1 },
        { { 0, 1, 0 }, { .04f, .03f, .02f }, { 0, 1, 0 }, 2, 1 },
    };
    std::vector<Fixture> recovered;
    Fixture::Point housing[] = { { .1f, 0, 0 }, { 8, 5, 1 } };
    Fixture::AddLamps(recovered, lampStrips, std::span(housing).subspan(1));
    Fixture::AddLamps(recovered, std::span(lampStrips).first(2), housing);
    lampStrips[2].Skylight = true;
    Fixture::AddLamps(recovered, lampStrips, housing);
    if (!recovered.empty())
        return 43;
    lampStrips[2].Skylight = false;
    Fixture::AddLamps(recovered, lampStrips, housing);
    Fixture::AddLamps(recovered, lampStrips, housing);
    if (recovered.size() != 1 || recovered.front().Position[1] <= 0 || recovered.front().Axis[1] != 1 || recovered.front().Colour[2] != .5f)
        return 44;
    std::vector<Fixture> authored = { { { 0, .5f, 0 }, { 1, 1, 1 } } };
    Fixture::AddLamps(authored, lampStrips, housing);
    if (authored.size() != 1 || authored.front().Position[1] != .5f)
        return 46;
    records.clear();
    graphics::scene::Emitter::Build(recovered, records);
    if (records.size() != 1 || records.front().Position[3] < 4 || records.front().Cone[1] != 1 || records.front().Shape[3] <= records.front().Cone[3])
        return 45;
    Fixture pair = lamps[0];
    {
        Fixture head = pair;
        head.Object = 12;
        head.Parts = 2;
        std::vector<Fixture> array = { head };
        head.Position[2] += .2f;
        head.Parts = 4;
        head.Add(array);
        head.Add(array);
        if (array.size() != 2 || array[0].Parts != 2 || array[1].Parts != 4)
            return 75;
    }
    Fixture bare;
    if (!bare.FitTubes({ -.03f, -.1f, -.85f }, { .03f, .1f, .85f }, false) || bare.Position != Fixture::Point{} || bare.BeamCosine != 0 || bare.Spacing <= 0)
        return 72;
    // Two of Veblensk's three exposed fittings have the opposite short
    // axis to the first one. They must reach both sides of their frame.
    Fixture ceiling[] = { bare, bare };
    ceiling[1].Position[2] += 1;
    records.clear();
    graphics::scene::Emitter::Build(ceiling, records);
    if (records.size() != 3 || records[0].Position[0] != -bare.Range || records[0].Colour[0] != bare.Range || records[1].Cone[3] != 0)
        return 73;
    Fixture suspended = {};
    if (!suspended.FitTubes({ -.77829f, .02303f, -.07188f }, { .79281f, .07627f, .11379f }) ||
        std::abs(suspended.Tube[0] - .78555f) > .0001f || suspended.Tube[2] != 0 ||
        std::abs(suspended.Spacing - .0621f) > .0001f || std::abs(suspended.Position[1] - .02103f) > .0001f ||
        suspended.Axis[1] != -1 || suspended.FitTubes({}, {}))
        return 51;
    pair.FitTubes({ -.0856f, .023f, -.765f }, { .1001f, .0763f, .807f });
    if (std::abs(pair.Spacing - .062f) > .001f || std::abs(pair.Position[1] - .021f) > .0001f)
        return 37;
    pair.Transform({ { { 0, 0, -1, 0 }, { 0, 1, 0, 0 }, { 1, 0, 0, 0 }, { 1, 2, 3, 1 } } });
    records.clear();
    graphics::scene::Emitter::Build(std::span(&pair, 1), records);
    if (records.size() != 1 || std::abs(records.front().Shape[0] - .786f) > .001f || records.front().Colour[3] != -pair.Spacing || std::abs(records.front().Position[1] - 2.021f) > .001f)
        return 38;
    if (std::abs(records.front().Shape[3] + 8.33f) > .04f || records.front().Cone[3] != pair.BeamCosine)
        return 52;
    pair.Aperture = 0;
    records.clear();
    graphics::scene::Emitter::Build(std::span(&pair, 1), records);
    if (records.front().Shape[3] != pair.BeamCosine)
        return 53;
    Fixture projectorBeam = { { 5, 1, -6 }, { .1f, .2f, .2f }, { 0, 0, -1 }, 9, 6, { .1f, 1.f } };
    const Fixture::Matrix frame = { { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 5, .8f, 0, 1 } } };
    projectorBeam.FitProjector({ -.21f, .075f, -.22f }, { .21f, .303f, -.17f }, frame);
    if (std::abs(projectorBeam.Position[2] + projectorBeam.HalfLength + .22f) > .0001f || std::abs(projectorBeam.Position[2] - projectorBeam.HalfLength + 12) > .0001f)
        return 39;
    records.clear();
    graphics::scene::Emitter::Build(std::span(&projectorBeam, 1), records);
    if (records.size() != 1 || std::abs(records.front().Shape[2] - .114f) > .0001f)
        return 40;
    // A cluster of parallel shafts retains its full length and radial
    // support without spanning a diameter of empty air on each axis.
    Fixture beams[] = { projectorBeam, projectorBeam };
    beams[1].Position[0] += 1;
    records.clear();
    graphics::scene::Emitter::Build(beams, records);
    if (records[0].Position[0] < 3.9f || records[0].Colour[0] > 7.1f || records[0].Position[2] > -12 || records[0].Colour[2] < -.22f)
        return 41;
    Fixture spots[] = { fixture, fixture };
    spots[0].Range = spots[1].Range = 10;
    spots[0].Axis = spots[1].Axis = { 0, -1, 0 };
    records.clear();
    graphics::scene::Emitter::Build(spots, records);
    if (records[0].Colour[1] != 1 || records[0].Position[1] != -10 || records[0].Colour[2] != 10)
        return 42;
    records.clear();
    graphics::scene::Emitter::Build(fixtures, records);
    if (fixtures.size() != 601 || records.size() != 1201)
        return 24;
    for (int x = -350; x <= 350; ++x)
    {
        // Count only contributing leaves. Axial spots cannot illuminate a
        // point behind the source, even if it lies inside the range sphere.
        const auto contributes = [x](float centre, float range, float direction)
        {
            return std::abs(centre - x) < range && (direction == 0 || (x - centre) * direction > 0);
        };
        int count = 0;
        for (auto& light : fixtures)
            count += contributes(light.Position[0], light.Range, light.Axis[0]);
        for (std::size_t i = 0; i < records.size();)
        {
            const auto& node = records[i];
            if (node.Position[3] > 0)
                count -= contributes(node.Position[0], node.Position[3], node.Cone[0]);
            else if (x < node.Position[0] || x > node.Colour[0])
            {
                i += static_cast<std::size_t>(-node.Position[3]);
                continue;
            }
            ++i;
        }
        if (count)
            return 25;
    }
    {
        const Fixture::Vertex shell[] = {
            { { -.08f, -.1f, 0 }, 1, 0xffffff, {} },
            { { .08f, -.1f, 0 }, 1, 0xffffff, {} },
            { { 0, .1f, -.08f }, 1, 0xffffff, {} },
            { { 0, .1f, .08f }, 1, 0xffffff, {} },
        };
        const std::uint32_t faces[] = { 0, 1, 2, 0, 1, 3, 0, 3, 2, 1, 2, 3 };
        Fixture halo = { { .05f, 0, .04f }, { 1, 1, 1 } };
        halo.Range = 10;
        std::vector<Fixture> fitted = { halo };
        Fixture::Extract(shell, faces, halo.Colour, true, fitted);
        halo.Add(fitted);
        if (fitted.size() != 1 || fitted.front().Position != Fixture::Point{} || fitted.front().Aperture != .08f)
            return 62;
        std::vector<graphics::scene::Emitter> bulbs;
        graphics::scene::Emitter::Build(fitted, bulbs);
        if (bulbs.size() != 1 || bulbs.front().Colour[3] != .08f || bulbs.front().Position[3] != 10)
            return 63;
    }
    {
        using Point = Fixture::Point;
        // A tilted two-triangle lens. Uneven tessellation must not bias
        // either its projected area or its position towards shared corners.
        const Point a = { -.2f, -.075f, -.1f }, b = { .2f, .075f, -.1f }, c = { .2f, .075f, .1f }, d = { -.2f, -.075f, .1f };
        const Point faces[] = { a, b, c, c, d, a };
        const Point closed[] = { a, b, c, c, d, a, c, b, a, a, d, c };
        Fixture lens = { {}, { 1, 1, 1 } };
        if (lens.FitLens({}) || lens.FitLens(std::span(faces).first(2)) || lens.FitLens(closed) || !lens.FitLens(faces))
            return 64;
        if (std::abs(lens.Axis[0] - .35112f) > .0001f || std::abs(lens.Axis[1] + .93633f) > .0001f || std::abs(lens.Position[1] + .001873f) > .00001f ||
            std::abs(lens.Aperture * lens.Aperture * 3.14159265f - std::hypot(.08f, .03f)) > .00001f)
            return 65;
        lens.Parts = 2;
        Fixture diffuse = { { 0, -.15f, 0 }, { .8f, .7f, .6f }, { 0, -1, 0 }, 14 };
        diffuse.BeamCosine = .9f;
        diffuse.Parts = 1;
        auto other = diffuse;
        other.Position[0] = 2;
        std::vector<Fixture> fittings = { other };
        if (lens.Attach(fittings, false) || fittings.size() != 1)
            return 66;
        fittings.push_back(diffuse);
        if (!lens.Attach(fittings, false) || fittings.size() != 2 || fittings[0].Position != other.Position || fittings[1].Position != lens.Position ||
            fittings[1].Parts != 2 || fittings[1].Axis != lens.Axis || fittings[1].Colour != diffuse.Colour || fittings[1].Range != 14)
            return 67;
        std::vector<graphics::scene::Emitter> tree;
        graphics::scene::Emitter::Build(std::span(fittings).last(1), tree);
        const auto& narrow = tree.front();
        if (tree.size() != 1 || narrow.Shape[1] != -lens.Aperture || std::abs(std::pow(diffuse.BeamCosine, narrow.Shape[0]) - .5f) > .00001f)
            return 68;
        const float flux = narrow.Shape[2] / (narrow.Shape[0] + 1);
        tree.clear();
        graphics::scene::Emitter::Build(std::span(&lens, 1), tree);
        if (std::abs(flux - tree.front().Shape[2] / 2) > .00001f)
            return 69;

        // The Veblensk pair is mounted on model X with its tubes along Z.
        Fixture stripLight = {};
        if (!stripLight.FitTubes({ -.028f, -.099f, -.85f }, { .028f, .099f, .85f }) || stripLight.Axis[0] != -1 || stripLight.Tube[2] != .85f)
            return 70;
        stripLight.Transform({ { { 0, 1, 0, 0 }, { 1, 0, 0, 0 }, { 0, 0, -1, 0 }, { 2, 4, 1, 1 } } });
        if (std::abs(stripLight.Position[1] - 3.97f) > .0001f || stripLight.Axis[1] != -1 || stripLight.Tube[2] != -.85f)
            return 71;
    }
    {
        // Two mirrored panels in one strip. The extra degenerate index in
        // the tunnel switches the shared edge of the final triangle pair.
        struct Panel
        {
            Fixture::Point Position;
            std::uint32_t Tint = 0xffffffff;
            std::array<float, 2> UV = {};
        };

        Panel wall[] = {
            { { 0, -.13f, .25f } }, { { 0, -.13f, -.25f } }, { { 0, .13f, .25f } }, { { 0, .13f, -.25f } }, { { 8, -.13f, .25f } }, { { 8, -.13f, -.25f } }, { { 8, .13f, .25f } }, { { 8, .13f, -.25f } }
        };
        const std::uint32_t pair[] = { 0, 1, 2, 2, 1, 3, 5, 4, 6, 5, 6, 7 };
        const Fixture halos[] = { { { -.02f, -.03f, 0 }, { .69f, .88f, .9f } }, { { 7.93f, -.03f, 0 }, { .69f, .88f, .9f } }, { { 4, 0, 0 }, { 1, 0, 0 } } };
        std::vector<Fixture> detected;
        std::vector<Fixture::Panel> panels;
        std::vector<Fixture::PanelKey> emitting;
        Fixture::FindPanels(std::as_bytes(std::span(wall)), pair, 1, panels);
        Fixture::AddPanels(detected, panels, {}, emitting);
        if (panels.size() != 2 || !detected.empty())
            return 75;
        Fixture::AddPanels(detected, panels, halos, emitting);
        if (emitting.size() != 2 || emitting[0].second != wall[0].Position || emitting[1].second != wall[4].Position)
            return 80;
        if (detected.size() != 2 || detected[0].Axis[0] < .999f || detected[1].Axis[0] > -.999f || detected[0].Position[0] <= 0 || detected[1].Position[0] >= 8 ||
            detected[0].Colour != halos[0].Colour || std::abs(detected[1].Aperture - .2034f) > .001f)
            return 76;
        panels.clear();
        wall[0].UV[1] = .5f;
        wall[5].Tint = 0xff505050u;
        Fixture::FindPanels(std::as_bytes(std::span(wall)), pair, 1, panels);
        Fixture::FindPanels(std::as_bytes(std::span(wall).first(2)), pair, 1, panels);
        if (!panels.empty())
            return 77;

        // The lantern cover is a bright, textured shell. Match the halo
        // against its bounds, independently of the projected aperture.
        Panel lamp[] = { { { 0, .1f, 0 } }, { { 0, -.1f, 0 } }, { { .06f, 0, 0 } }, { { 0, 0, .06f } }, { { -.06f, 0, 0 } }, { { 0, 0, -.06f } } };
        lamp[2].UV[0] = .2f;
        const std::uint32_t shell[] = { 0, 3, 2, 0, 4, 3, 0, 5, 4, 0, 2, 5, 1, 2, 3, 1, 3, 4, 1, 4, 5, 1, 5, 2 };
        Fixture::FindPanels(std::as_bytes(std::span(lamp)), shell, 2, panels);
        if (panels.size() != 1 || panels[0].Lens.Axis != Fixture::Point{} || std::abs(panels[0].Lens.Aperture - .05416f) > .0001f)
            return 81;
        lamp[0].Tint = 0xffa0a0a0u;
        Fixture::FindPanels(std::as_bytes(std::span(lamp)), shell, 3, panels);
        if (panels.size() != 1)
            return 82;
        panels[0].Lens.Position[0] += .02f;
        const Fixture offset[] = { { { -.05f, 0, 0 }, { .6f, .7f, .9f } } };
        detected.clear();
        Fixture::AddPanels(detected, panels, offset, emitting);
        if (detected.size() != 1 || detected.front().Colour != offset[0].Colour)
            return 83;
    }
    {
        // A few short streaks in Treneska's moonlight batch have caps as
        // small as a projector. Their neighbours establish a distant source.
        std::vector<Fixture::Vertex> vertices;
        std::vector<std::uint32_t> list;
        for (unsigned i = 0; i < 5; ++i)
        {
            const auto base = unsigned(vertices.size());
            const float x = 7.f * i, r = i == 0 || i == 4 ? .1f : 1.f;
            vertices.push_back({ { x - r, 5, 0 }, 1, 0xffffff, {} });
            vertices.push_back({ { x + r, 5, 0 }, 1, 0xffffff, {} });
            vertices.push_back({ { x - 1, 0, 0 }, 1, 0, {} });
            vertices.push_back({ { x + 1, 0, 0 }, 1, 0, {} });
            for (const auto index : beam)
                list.push_back(base + index);
        }
        std::vector<Fixture> lamps, daylight;
        if (Fixture::Extract(vertices, list, { .88f, 1, 1 }, false, lamps, &daylight, .3f) != Gradient::Shaft || !lamps.empty() || daylight.size() != 3)
            return 78;
        // The same narrow cone on a placed searchlight has a local origin.
        Fixture::Extract(vertices, std::span(list).first(6), { 1, 1, 1 }, true, lamps);
        if (lamps.size() != 1 || lamps[0].Axis[1] != -1)
            return 79;
    }
    return 0;
}

static const runner::tests::Suite Test(BRUNNER_TEST_NAME, Run);
