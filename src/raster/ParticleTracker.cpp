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
            clusters[count++] = source;
    }

    void ParticleTracker::Reset() noexcept
    {
        count = live = 0;
    }

    bool ParticleTracker::Track::Advance(float seconds, const scene::Camera& camera, LightSet& lights) noexcept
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
        lights.Add(camera, position, tint);
        return true;
    }

    void ParticleTracker::Resolve(float seconds, const scene::Camera& camera, LightSet& lights) noexcept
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
                if (live < tracks.size())
                    tracks[live++] = { cluster, 0, 1, true };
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
            if (track.Advance(dt, camera, lights))
                tracks[kept++] = track;
        }
        live = kept;
    }
}
