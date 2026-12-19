#include <recorder/Track.hpp>

#include <algorithm>
#include <cmath>

namespace recorder
{
    namespace
    {
        constexpr std::uint32_t MaxFrames = 1u << 20; ///< Bounds a request to hours rather than to overflow.
    }

    bool Track::IsValid() const noexcept
    {
        const bool counted = Steps && Hold && Average && Average <= std::min(Hold, MaxAverage) && Lead <= MaxFrames && Settle <= MaxFrames && std::uint64_t(Steps) * Hold <= MaxFrames;
        return counted && Lead >= AimTicks && Fire <= Lead && !Keys.empty() && std::ranges::all_of(Keys, [](const Pose& pose)
        {
            return std::isfinite(pose.Position[0]) && std::isfinite(pose.Position[1]) && std::isfinite(pose.Position[2]) && std::isfinite(pose.Heading) && std::abs(pose.Pitch) <= 1.5f;
        });
    }

    std::uint32_t Track::GetFrameCount() const noexcept
    {
        return Lead + Settle + Steps * Hold;
    }

    Track::Frame Track::GetFrame(std::uint32_t index) const noexcept
    {
        if (index < Lead)
            return { .Tick = index, .Advance = true, .Aim = index + AimTicks >= Lead, .Fire = index + Fire >= Lead };
        if (index < Lead + Settle)
            return { .Tick = Lead - 1, .Aim = true };
        const auto step = (index - Lead - Settle) / Hold;
        const auto shown = (index - Lead - Settle) % Hold;
        return { .Tick = Lead + step, .Step = step, .Advance = !shown, .Aim = true, .Record = shown + Average >= Hold, .Last = shown + 1 == Hold };
    }

    Pose Track::GetPose(std::uint32_t step) const noexcept
    {
        const float place = Steps > 1 ? float(step) / float(Steps - 1) * float(Keys.size() - 1) : 0.f;
        const auto from = std::min(std::size_t(place), Keys.size() - 1);
        const auto& a = Keys[from];
        const auto& b = Keys[std::min(from + 1, Keys.size() - 1)];
        const float share = place - float(from);
        Pose pose = { {}, std::lerp(a.Heading, b.Heading, share), std::lerp(a.Pitch, b.Pitch, share) };
        for (std::size_t i = 0; i < pose.Position.size(); ++i)
            pose.Position[i] = std::lerp(a.Position[i], b.Position[i], share);
        return pose;
    }
}
