#pragma once

#include <foundry/interface/FrameCounter.hpp>

#include <chrono>
#include <cstdint>

namespace graphics::fsr
{
    /// Samples the active swapchain on its owning thread without waiting for the display.
    class OutputRate
    {
    public:
        /// Measures completed presentation requests over at least half a second.
        ///
        /// @tparam Reader Callable returning the swapchain's cumulative presentation count.
        /// @param read Called only at sample boundaries, with no native presentation job in flight.
        template <typename Reader>
        void Sample(Reader read) noexcept
        {
            using foundry::interface::FrameCounter;
            if (!FrameCounter::IsShown())
            {
                if (started != Clock::time_point{})
                    Reset();
                return;
            }
            const auto now = Clock::now();
            const auto elapsed = now - started;
            if (started != Clock::time_point{} && elapsed < std::chrono::milliseconds(500))
                return;
            const std::uint64_t count = read();
            if (started != Clock::time_point{} && count >= previous)
                FrameCounter::SetOutputRate(static_cast<float>(count - previous) / std::chrono::duration<float>(elapsed).count());
            else
                FrameCounter::SetOutputRate(0);
            previous = count;
            started = now;
        }

        /// Drops a previous swapchain's measurement on shutdown or reconfiguration.
        void Reset() noexcept
        {
            started = {};
            foundry::interface::FrameCounter::SetOutputRate(0);
        }

    private:
        using Clock = std::chrono::steady_clock; ///< Monotonic presentation clock.
        Clock::time_point started = {};          ///< Beginning of this sample, empty before the first presentation.
        std::uint64_t previous = 0;              ///< Successful presentation requests at the sample boundary.
    };
}
