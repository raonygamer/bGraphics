#include <graphics/raster/ParticleTracker.hpp>

#include <algorithm>
#include <cmath>
#include <span>

namespace graphics::raster
{
    float ParticleTracker::Emitter::Distance(const Emitter& other) const noexcept
    {
        float d = 0;
        for (int i = 0; i < 3; ++i)
        {
            float offset = Position[i] - other.Position[i];
            d += offset * offset;
        }
        const float radius = std::clamp(.3f * std::min(Position[3], other.Position[3]), .35f, 2.5f);
        return d <= radius * radius ? d : INFINITY;
    }

    void ParticleTracker::Emitter::Blend(const Emitter& other, float factor) noexcept
    {
        for (int i = 0; i < 4; ++i)
        {
            Position[i] += factor * (other.Position[i] - Position[i]);
            Tint[i] += factor * (other.Tint[i] - Tint[i]);
        }
    }

    float ParticleTracker::Emitter::Output(float energy) const noexcept
    {
        return std::max({ Tint[0], Tint[1], Tint[2] }) * energy * Position[3] * Position[3];
    }

    void ParticleTracker::Observe(Vector position, Vector tint) noexcept
    {
        if (!(tint[3] >= .015f))
            return;
        const Emitter source = { position, tint, tint[3] };
        for (auto& cluster : std::span(clusters).first(count))
        {
            if (!std::isfinite(cluster.Distance(source)))
                continue;
            cluster.Weight += source.Weight;
            cluster.Blend(source, source.Weight / cluster.Weight);
            return;
        }
        if (count < clusters.size())
        {
            clusters[count++] = source;
            return;
        }
        // The title submits an explosion's embers before its fireball. The
        // order of the draws must not decide which of them light the scene.
        const auto output = [](const Emitter& cluster)
        {
            return cluster.Output(cluster.Weight);
        };
        auto& weakest = *std::ranges::min_element(clusters, {}, output);
        if (output(source) > output(weakest))
            weakest = source;
    }

    void ParticleTracker::Reset() noexcept
    {
        count = live = 0;
    }

    float ParticleTracker::Track::Output() const noexcept
    {
        return Light.Output(std::max(Peak, Light.Tint[3]));
    }

    bool ParticleTracker::Track::Advance(float seconds, LightSet& lights)
    {
        // Sprite radius is five times the square root of its world diagonal.
        // Keep pinpoints and small sparks on the regular short response.
        constexpr float Attack = .075f, Release = .22f;
        if (!Matched)
            Missing += seconds;
        const auto energy = Matched ? Light.Tint[3] : 0.f;
        if (Light.Position[3] >= 5.f && energy >= .8f)
            Peak = std::max(Peak, energy);

        auto tint = Light.Tint;
        auto position = Light.Position;
        if (Peak > 0)
        {
            const float elapsed = std::max(0.f, seconds - (Attack - Rise));
            Rise = std::min(Attack, Rise + seconds);
            const float fraction = Rise / Attack;
            const float growth = fraction * fraction * (3.f - 2.f * fraction);
            if (elapsed > 0)
                Peak = std::max(energy, Peak * std::exp(-elapsed / Release));
            tint[3] = Peak * (.20f + .80f * growth);
            position[3] *= .65f + .35f * growth;
            if (Peak < .015f)
                return false;
        }
        else if (!Matched)
        {
            if (Observations < 3 || Missing > .15f)
                return false;
            tint[3] *= std::exp(-Missing / .06f);
            if (tint[3] < .015f)
                return false;
        }
        lights.Add(position, tint, Identity);
        return true;
    }

    void ParticleTracker::Resolve(float seconds, LightSet& lights)
    {
        if (!live && !count)
            return;
        const float dt = std::clamp(seconds, 0.f, .25f);
        const float smoothing = 1 - std::exp(-dt / .12f);
        for (auto& track : std::span(tracks).first(live))
            track.Matched = false;
        for (auto cluster : std::span(clusters).first(count))
        {
            // Additive quads contribute together. Use the length of their intensity vector
            // to keep overlapping fire sprites from saturating the entire cluster.
            const float energy = std::min(4.f, std::sqrt(cluster.Weight * cluster.Tint[3]));
            cluster.Tint[3] = std::lerp(cluster.Tint[3], energy, std::clamp(cluster.Position[3] - 4.f, 0.f, 1.f));
            Track* nearest = nullptr;
            float best = 6.25f;
            for (auto& track : std::span(tracks).first(live))
            {
                if (track.Matched)
                    continue;
                const float d = track.Light.Distance(cluster);
                if (d < best)
                {
                    best = d;
                    nearest = &track;
                }
            }
            if (!nearest)
            {
                // Dozens of embers can hold every track while a fireball
                // grows. Only a clearly stronger light takes a place, so
                // that equal ones don't trade it back and forth.
                constexpr float Margin = 2;
                auto* place = live < tracks.size() ? &tracks[live] : &*std::ranges::min_element(tracks, {}, &Track::Output);
                if (live < tracks.size())
                    ++live;
                else if (cluster.Output(cluster.Tint[3]) <= Margin * place->Output())
                    continue;
                *place = { .Light = cluster, .Missing = 0, .Observations = 1, .Matched = true, .Identity = next++ };
                continue;
            }
            nearest->Matched = true;
            nearest->Missing = 0;
            ++nearest->Observations;
            nearest->Light.Blend(cluster, nearest->Observations < 3 ? 1.f : smoothing);
        }
        count = 0;
        unsigned kept = 0;
        for (auto& track : std::span(tracks).first(live))
        {
            if (track.Advance(dt, lights))
                tracks[kept++] = track;
        }
        live = kept;
    }
}
