#pragma once

#include <foundry/interface/FrameCounter.hpp>

#include <chrono>
#include <cstdint>

namespace graphics::fsr
{
    /// Source and output counters taken at the same presentation boundary.
    struct FrameCounts
    {
        std::uint64_t Sources;  ///< Real frames submitted.
        std::uint64_t Presents; ///< Successful presentations, including interpolated frames.

        /// @param previous Start of the measurement interval.
        /// @return Total output frames if generation added frames, zero after a reset or during ordinary presentation.
        constexpr std::uint64_t OutputSince(FrameCounts previous) const noexcept
        {
            if (Sources <= previous.Sources || Presents <= previous.Presents)
                return 0;
            const auto output = Presents - previous.Presents;
            return output > Sources - previous.Sources ? output : 0;
        }
    };

    /// Samples the active swapchain on its owning thread without waiting for the display.
    class OutputRate
    {
    public:
        /// Measures completed presentation requests over at least half a second.
        ///
        /// @tparam Reader Callable returning the swapchain's cumulative presentation count.
        /// @param sources Real frames submitted before this presentation.
        /// @param read Called only at sample boundaries, with no native presentation job in flight.
        template <typename Reader>
        void Sample(std::uint64_t sources, Reader read) noexcept
        {
            using foundry::interface::FrameCounter;
            // Both the compact counter and the independent statistics panel
            // consume this rate. Sample once per interval even when F2 is off.
            const auto now = Clock::now();
            const auto elapsed = now - started;
            if (started != Clock::time_point{} && elapsed < std::chrono::milliseconds(500))
                return;
            const FrameCounts current = { sources, read() };
            if (started != Clock::time_point{})
                FrameCounter::SetOutputRate(static_cast<float>(current.OutputSince(previous)) / std::chrono::duration<float>(elapsed).count());
            previous = current;
            started = now;
        }

        /// Clears the suffix immediately when interpolation stops or the swapchain changes.
        void Reset() noexcept
        {
            if (started == Clock::time_point{})
                return;
            started = {};
            foundry::interface::FrameCounter::SetOutputRate(0);
        }

    private:
        using Clock = std::chrono::steady_clock; ///< Monotonic presentation clock.
        Clock::time_point started = {};          ///< Beginning of this sample, empty before the first presentation.
        FrameCounts previous = {};               ///< Counters at the sample boundary.
    };
}
