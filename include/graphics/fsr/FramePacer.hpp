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

        /// Presentation times for one completed frame pair.
        struct Deadlines
        {
            Clock::time_point Generated; ///< Interpolated midpoint.
            Clock::time_point Source;    ///< Latest real image.
        };

        /// @param source Sequential source number, including frames presented without interpolation.
        /// @param ready Time the GPU completed the pair on the frame timeline.
        /// @param initial Estimated half interval when there is no consecutive pair to measure.
        /// @return Presentation times in display order.
        Deadlines Schedule(std::uint64_t source, Clock::time_point ready, Clock::duration initial) noexcept
        {
            using namespace std::chrono_literals;
            const auto elapsed = ready - previous;
            const bool consecutive = last && source == last + 1 && elapsed > 0ms && elapsed < 100ms;
            previous = ready;
            last = source;
            // CPU recording can alternate between two queued frames and a long wait.
            // Smooth completion jitter without carrying an old rate through a menu or cut.
            // Follow faster rates immediately, but require two long periods
            // before treating a stall as a sustained reduction in frame rate.
            if (!consecutive)
                interval = {};
            else if (interval == Clock::duration{} || elapsed < interval * 3 / 4 || std::min(elapsed, prior) > interval * 5 / 4)
                interval = elapsed;
            else
                interval += (elapsed - interval) / 4;
            prior = consecutive ? elapsed : Clock::duration{};
            const auto deadline = ready + std::clamp(consecutive ? interval / 2 : initial, Clock::duration{}, Clock::duration(25ms));
            // A pair may already be ready when the previous source goes out.
            // Split the remaining time without pushing back the new source.
            const auto midpoint = consecutive ? delivered + (deadline - delivered) / 2 : ready;
            delivered = deadline;
            return { std::max(ready, midpoint), deadline };
        }

    private:
        std::uint64_t last = 0;           ///< Last interpolated source number.
        Clock::time_point previous = {};  ///< Last pair completion time.
        Clock::time_point delivered = {}; ///< Previous source deadline.
        Clock::duration prior = {};       ///< Last observed period.
        Clock::duration interval = {};    ///< Smoothed source period.
    };
}
