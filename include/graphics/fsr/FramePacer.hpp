#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>

namespace graphics::fsr
{
    /// Spaces each generated frame and its source using completed GPU work.
    class FramePacer
    {
    public:
        using Clock = std::chrono::steady_clock; ///< Same time base as the presentation worker.

        /// @param source Sequential source number, including frames presented without interpolation.
        /// @param ready Time the pair's submission fence signaled.
        /// @param initial Estimated half interval when there is no consecutive pair to measure.
        /// @return Deadline for the source frame following the generated image.
        Clock::time_point Deadline(std::uint64_t source, Clock::time_point ready, Clock::duration initial) noexcept
        {
            using namespace std::chrono_literals;
            const auto elapsed = ready - previous;
            const bool consecutive = last && source == last + 1 && elapsed > 0ms && elapsed < 100ms;
            previous = ready;
            last = source;
            // CPU recording can alternate between two queued frames and a long wait.
            // Smooth fence jitter without carrying an old rate through a menu or cut.
            if (!consecutive)
                interval = {};
            else if (interval == Clock::duration{})
                interval = elapsed;
            else
                interval += (elapsed - interval) / 4;
            return ready + std::clamp(consecutive ? interval / 2 : initial, Clock::duration{}, Clock::duration(25ms));
        }

    private:
        std::uint64_t last = 0;          ///< Last interpolated source number.
        Clock::time_point previous = {}; ///< Last pair completion time.
        Clock::duration interval = {};   ///< Smoothed source period.
    };
}
