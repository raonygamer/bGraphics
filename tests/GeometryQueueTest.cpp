#include <graphics/scene/GeometryQueue.hpp>
#include <graphics/scene/Level.hpp>
#include <runner/tests/Suite.hpp>

#include <utility>

/// @return Whether overlapped material recording and pass playback retain their own scene.
static int Run()
{
    using namespace graphics::scene;
    GeometryQueue queue;
    if (queue.Push({}) || queue.Take(0))
        return 1;

    // Preload, hand over without changing meshes, then unload the previous unit.
    const std::array<unsigned, 4> revisions = { 1, 2, 2, 3 };
    const std::array<int, 4> units = { 1, 1, 2, 2 };
    std::array<std::array<std::uint64_t, 3>, 4> tickets = {};
    std::array<std::weak_ptr<const Geometry>, 4> pending;
    for (unsigned i = 0; i < tickets.size(); ++i)
    {
        auto scene = std::make_shared<Geometry>();
        scene->Revision = revisions[i];
        scene->Unit = units[i];
        pending[i] = scene;
        for (auto& ticket : tickets[i])
            ticket = queue.Push(scene);
    }
    // The recording thread can reach the next view ahead of both playback markers.
    for (unsigned stage = 0; stage < 3; ++stage)
        for (unsigned i = 0; i < tickets.size(); ++i)
        {
            const auto ticket = tickets[i][stage];
            const auto scene = queue.Take(ticket);
            if (!scene || scene != pending[i].lock() || scene->Revision != revisions[i] || scene->Unit != units[i] || queue.Take(ticket))
                return 2;
        }
    for (const auto& reference : pending)
        if (!reference.expired())
            return 3;

    // A dropped pass must neither retain its units indefinitely nor consume a later marker.
    auto discarded = std::make_shared<Geometry>();
    const std::weak_ptr<const Geometry> previous = discarded;
    const auto stale = queue.Push(std::move(discarded));
    const auto current = std::make_shared<Geometry>();
    std::uint64_t last = 0;
    for (unsigned i = 0; i < 12; ++i)
        last = queue.Push(current);
    if (!previous.expired() || queue.Take(stale) || queue.Take(last) != current)
        return 4;
    return 0;
}

static const runner::tests::Suite Test(BRUNNER_TEST_NAME, Run);
