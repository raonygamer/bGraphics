#include <graphics/rt/LightFollower.hpp>
#include <runner/tests/Suite.hpp>

#include <cmath>

/// @return Zero if stored light can follow the live lights from frame to frame.
static int Run()
{
    using namespace graphics;
    using Event = scene::LightChange::Event;
    const raster::LightSet::Vector pivot = { 0, 0, 0, 1 }, far = { 10, 0, 0, 1 };
    const auto near = [](float a, float b)
    {
        return std::abs(a - b) < 1.e-4f;
    };
    raster::LightSet lights;
    const auto show = [&](float time)
    {
        lights.Clear();
        lights.AddEffect(far, "FL_W_FIR_M02", 0, time, 3);
        lights.AddEffect(pivot, "EX_G_CAR", 1, time, 7);
    };
    rt::LightFollower follower;
    show(1.1f);
    follower.Follow(lights, false);
    if (!follower.GetChanges().empty() || !follower.GetHeirs().empty())
        return 1;

    // Paused, every light follows itself unchanged.
    follower.Follow(lights, true);
    if (!follower.GetChanges().empty() || follower.GetHeirs().size() != 2 || follower.GetHeirs()[1] != raster::LightSet::Vector{ 1, 1, 1, 2 })
        return 2;

    // A fading fireball is told apart from a flame that flickers, and its ratio is that of its light.
    const auto before = lights.Sources[1].Colour;
    show(1.2f);
    follower.Follow(lights, true);
    const auto changes = follower.GetChanges();
    if (changes.size() != 2 || changes[0].Kind != Event::Altered || changes[1].Kind != Event::Faded)
        return 3;
    for (int channel = 0; channel < 3; ++channel)
        if (!near(follower.GetHeirs()[1][channel], lights.Sources[1].Colour[channel] / before[channel]) || follower.GetHeirs()[1][channel] >= 1)
            return 4;

    // A new light leaves the others alone and takes a place before them.
    lights.Clear();
    lights.Add({ 30, 0, 0, 2 }, { 1, 1, 1, 1 }, 5);
    lights.AddEffect(far, "FL_W_FIR_M02", 0, 1.2f, 3);
    lights.AddEffect(pivot, "EX_G_CAR", 1, 1.2f, 7);
    follower.Follow(lights, true);
    if (follower.GetChanges().size() != 1 || follower.GetChanges()[0].Kind != Event::Appeared || follower.GetChanges()[0].Sphere[0] != 30 || follower.GetHeirs()[1][3] != 3)
        return 5;

    // One that goes out takes its light with it.
    show(1.2f);
    follower.Follow(lights, true);
    if (follower.GetChanges().size() != 1 || follower.GetChanges()[0].Kind != Event::Faded || follower.GetHeirs().size() != 3 || follower.GetHeirs()[0] != raster::LightSet::Vector{} || follower.GetHeirs()[2][3] != 2)
        return 6;

    // Two lights under one key keep their order.
    lights.Clear();
    lights.Add({ 0, 5, 0, 2 }, { 1, 1, 1, 1 }, 9);
    lights.Add({ 0, 5, 0, 2 }, { 1, 1, 1, 4 }, 9);
    follower.Follow(lights, true);
    follower.Follow(lights, true);
    if (!follower.GetChanges().empty() || follower.GetHeirs()[0][3] != 1 || follower.GetHeirs()[1][3] != 2 || follower.GetHeirs()[1][0] != 1)
        return 7;

    follower.Reset();
    follower.Follow(lights, true);
    return follower.GetHeirs().empty() && follower.GetChanges().size() == 2 ? 0 : 8;
}

static const runner::tests::Suite Test(BRUNNER_TEST_NAME, Run);
