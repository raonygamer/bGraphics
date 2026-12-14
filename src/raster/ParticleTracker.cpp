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

    void ParticleTracker::Resolve(float seconds, const scene::Camera& camera, LightSet& lights) noexcept
    {
        if (!live && !count)
            return;
        const float dt = std::clamp(seconds, .001f, .1f);
        const float decay = std::exp(-dt / .06f);
        const float smoothing = 1 - std::exp(-dt / .12f);
        for (auto& track : std::span(tracks).first(live))
            track.Matched = false;
        for (const auto& cluster : std::span(clusters).first(count))
        {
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
            if (!track.Matched)
            {
                track.Missing += dt;
                track.Light.Tint[3] *= decay;
                if (track.Observations < 3 || track.Missing > .15f || track.Light.Tint[3] < .015f)
                    continue;
            }
            lights.Add(camera, track.Light.Position, track.Light.Tint);
            tracks[kept++] = track;
        }
        live = kept;
    }
}
