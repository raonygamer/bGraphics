#include <graphics/fsr/FramePacer.hpp>
#include <graphics/fsr/Options.hpp>
#include <graphics/fsr/OutputRate.hpp>

#include <cmath>

/// @return Zero when sampling follows monitor settings and recovers the unmodified renderer.
int main()
{
    using namespace graphics::fsr;
    using namespace std::chrono_literals;
    FramePacer pacer;
    constexpr FramePacer::Clock::time_point Start = {};
    if (pacer.Deadline(1, Start, 8ms) != Start + 8ms || pacer.Deadline(2, Start + 16ms, 1ms) != Start + 24ms || pacer.Deadline(3, Start + 32ms, 15ms) != Start + 40ms)
        return 8;
    if (pacer.Deadline(5, Start + 70ms, 5ms) != Start + 75ms || pacer.Deadline(6, Start + 80ms, 2ms) != Start + 85ms || pacer.Deadline(7, Start + 200ms, 80ms) != Start + 225ms)
        return 9;
    constexpr FrameCounts Previous = { 100, 180 };
    static_assert(FrameCounts{ 190, 270 }.OutputSince(Previous) == 0);
    static_assert(FrameCounts{ 145, 270 }.OutputSince(Previous) == 90);
    static_assert(FrameCounts{ 145, 245 }.OutputSince(Previous) == 65);
    static_assert(FrameCounts{ 50, 240 }.OutputSince(Previous) == 0);
    static_assert(FrameCounts{ 145, 20 }.OutputSince(Previous) == 0);
    constexpr runner::render::Extent Input = { 640, 480 };
    constexpr runner::render::Extent Output = { 1280, 720 };
    if (Sample(0, Input, 432, Output).Resolve)
        return 1;
    constexpr unsigned Heights[] = { 432, 720, 480, 424, 360, 240 };
    for (int major : { 2, 3 })
    {
        for (int i = 0; i < 6; ++i)
        {
            Configure({ major, i });
            const auto a = Sample(15, Input, 432, Output);
            const auto b = Sample(16, Input, 432, Output);
            if (!a.Resolve || a.Height != Heights[i] || a.LevelBias >= 0 || !std::isfinite(a.LevelBias))
                return 2;
            if (std::abs(a.X) > 0.5f || std::abs(a.Y) > 0.5f || a.X == b.X || a.Y == b.Y)
                return 3;
        }
    }
    Configure({ 3, 1 });
    if (Sample(0, Input, 0, Output).LevelBias != -1.f)
        return 7;
    Configure({ 3, 2 });
    const auto period = PhaseCount(2.f / 3.f, 2.f / 3.f);
    const auto first = Sample(0, Input, 0, Output);
    const auto repeated = Sample(period, Input, 0, Output);
    if (period != 18 || first.X != repeated.X || first.Y != repeated.Y)
        return 5;
    Configure({ 3, 0 });
    if (Sample(0, Input, 0, Output).Height != 480 || Sample(0, Input, 1080, Output).Resolve || Sample(0, Input, 0, {}).Resolve)
        return 4;
    Configure({});
    const auto off = Sample(0, Input, 0, Output);
    return off.Resolve || off.Height || off.X || off.Y || off.LevelBias ? 6 : 0;
}
