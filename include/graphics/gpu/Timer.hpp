#pragma once

#include <graphics/Export.hpp>

#include <graphics/gpu/Resources.hpp>

#include <cstdint>
#include <string_view>
#include <vector>

/// Device resources belonging to the mod's ordered passes.
namespace graphics::gpu
{
    /// Device timestamps between labelled points of each slot's recording.
    /// Results are collected when the slot returns, so no call waits on the device.
    class GRAPHICS_API Timer
    {
    public:
        static constexpr std::uint32_t Capacity = 96;       ///< Timestamps available to one slot.
        static constexpr std::int64_t Period = 500'000'000; ///< Nanoseconds between reports.

        /// @param device Logical device and timestamp period.
        /// @param pass Queue families and slot count of the recording renderer.
        Timer(const Device& device, const Pass& pass);
        /// Releases the query pool after the owner's last submission has completed.
        ~Timer();
        /// The pool has a single owner.
        Timer(const Timer&) = delete;
        /// The pool is bound to one device.
        Timer& operator=(const Timer&) = delete;

        /// @return Whether the drawing queue writes timestamps.
        bool IsAvailable() const noexcept;
        /// Collects the slot's preceding results and starts its range on the pass's recording.
        /// Call outside rendering, once the slot has returned.
        /// @param pass Recording scope of the slot.
        void Begin(const Pass& pass);
        /// Times the work recorded on this recording since the preceding mark.
        /// A mark on another recording only starts a new interval.
        /// @param commands Recording continuing the slot started by Begin.
        /// @param label Static name of the interval, empty to start an interval without reporting one.
        void Mark(VkCommandBuffer commands, std::string_view label);

        /// @param commands Independent queue recording the moving geometry.
        /// @param begin Start or finish the bottom-level builds.
        void AsyncBuild(VkCommandBuffer commands, bool begin);
        /// @param label CPU work completed since Begin or the preceding CPU mark.
        void MarkCPU(std::string_view label);

    private:
        /// Interval recorded in one slot.
        struct Point
        {
            std::string_view Label;                    ///< Work completed at this timestamp, empty for a boundary.
            VkCommandBuffer Commands = VK_NULL_HANDLE; ///< Recording, since intervals never span queues.
        };

        /// Device time spent by one label over the current period.
        struct Total
        {
            std::string_view Label; ///< Static name.
            double Nanoseconds = 0; ///< Sum over the period.
        };

        /// @param now CPU time at a recording boundary.
        /// @param label Work that ended at this marker.
        void TrackGap(std::int64_t now, std::string_view label) noexcept;
        /// @param slot Returned slot whose queries are written and complete.
        void Collect(std::uint32_t slot);
        /// Writes one report line and starts the next period.
        void Report();

        std::uint64_t asyncMask = 0;            ///< Valid bits for the independent queue.
        std::vector<bool> asyncSlots;           ///< Slots with independent build timestamps.
        std::vector<Total> cpu;                 ///< CPU preparation times in the current period.
        std::int64_t cpuStart = 0;              ///< Beginning of the current CPU interval.
        std::uint32_t cpuFrames = 0;            ///< Number of CPU samples since the last report.
        std::int64_t previousFrame = 0;         ///< Last start of RT recording, in nanoseconds.
        std::int64_t previousMark = 0;          ///< CPU time at the last command buffer marker.
        std::int64_t longestFrame = 0;          ///< Longest interval between consecutive RT recordings.
        std::int64_t longestGap = 0;            ///< Largest wall time between markers, including the gap outside RT.
        std::string_view slowest;               ///< Marker ending the largest interval.
        double buildTime = 0;                   ///< Parallel BLAS time, excluded from the drawing span.
        std::uint32_t buildFrames = 0;          ///< Slots that used the independent queue.
        VkDevice owner;                         ///< Pool owner.
        VkQueryPool pool = VK_NULL_HANDLE;      ///< Drawing and independent queries per slot.
        double period = 1;                      ///< Nanoseconds per timestamp tick.
        std::uint64_t mask = 0;                 ///< Valid timestamp bits.
        std::uint32_t current = UINT32_MAX;     ///< Slot being recorded.
        std::vector<std::vector<Point>> points; ///< Marks written per slot, awaiting collection.
        std::vector<std::uint64_t> results;     ///< Value and availability pairs read back.
        std::vector<Total> totals;              ///< Labels in recording order.
        std::vector<double> frames;             ///< Measured span of each submission in the period.
        std::int64_t start = 0;                 ///< Monotonic time when the period began, in nanoseconds.
    };
}
