#include <graphics/scene/GeometryQueue.hpp>

#include <utility>

namespace graphics::scene
{
    std::uint64_t GeometryQueue::Push(std::shared_ptr<const Geometry> snapshot)
    {
        if (!snapshot)
            return 0;
        const auto ticket = ++next;
        const std::lock_guard lock(mutex);
        auto& entry = entries[ticket % entries.size()];
        entry.Ticket = ticket;
        entry.Snapshot.swap(snapshot);
        return ticket;
    }

    std::shared_ptr<const Geometry> GeometryQueue::Take(std::uint64_t ticket)
    {
        if (!ticket)
            return {};
        const std::lock_guard lock(mutex);
        auto& entry = entries[ticket % entries.size()];
        if (entry.Ticket != ticket)
            return {};
        return std::move(entry.Snapshot);
    }
}
