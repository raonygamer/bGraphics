#pragma once

#include <graphics/Export.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>

namespace graphics::scene
{
    struct Geometry;

    /// Transfers ownership across byte-only pass markers without copying the meshes.
    /// @note The recorder can consume the next view before playback reaches either
    ///       boundary of the previous one. Each marker owns an independent ticket.
    class GRAPHICS_API GeometryQueue
    {
    public:
        /// @param snapshot Immutable unit pair, lights and casters at submission.
        /// @return Single-use ticket for this marker, or zero for an empty scene.
        std::uint64_t Push(std::shared_ptr<const Geometry> snapshot);

        /// @param ticket Ticket copied with the marker.
        /// @return Its snapshot, or null for a skipped, expired or already consumed marker.
        std::shared_ptr<const Geometry> Take(std::uint64_t ticket);

    private:
        /// A discarded render pass can leave its ticket unclaimed until the slot wraps.
        struct Entry
        {
            std::uint64_t Ticket = 0;                 ///< Never reuse the contents of a newer marker.
            std::shared_ptr<const Geometry> Snapshot; ///< Released on consumption or replacement.
        };

        // One material view and two pass boundaries per title frame. Both queues
        // allow one present ahead. Include the producer and playback frames.
        std::array<Entry, 4 * 3> entries = {}; ///< Bounded even when a marker is discarded.
        std::uint64_t next = 0;                ///< Monotonic title-thread serial, independent of timer resets.
        std::mutex mutex;                      ///< Guards the handoff only, never mesh construction or destruction.
    };
}
