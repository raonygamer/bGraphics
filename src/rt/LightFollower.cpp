#include <graphics/rt/LightFollower.hpp>

#include <algorithm>

namespace graphics::rt
{
    void LightFollower::Follow(const raster::LightSet& lights, bool stored)
    {
        using Event = scene::LightChange::Event;
        changes.clear();
        heirs.clear();
        if (stored)
        {
            heirs.resize(sources.size());
            known.assign(lights.Sources.size(), false);
            for (std::size_t i = 0; i < sources.size(); ++i)
            {
                const auto& before = sources[i];
                // Objects can see one device light at different strengths. Those share a key and keep their order.
                std::size_t place = 0;
                while (place < lights.Keys.size() && (known[place] || lights.Keys[place] != keys[i]))
                    ++place;
                if (place == lights.Keys.size())
                {
                    changes.push_back({ before.Position, Event::Faded });
                    continue;
                }
                known[place] = true;
                const auto& now = lights.Sources[place];
                for (unsigned channel = 0; channel < 3; ++channel)
                    heirs[i][channel] = before.Colour[channel] > 0 ? now.Colour[channel] / before.Colour[channel] : 1.f;
                heirs[i][3] = float(place + 1);
                if (now == before)
                    continue;
                // A fireball is over within the length of the settled diffuse history.
                const auto event = now.Cone[3] == scene::Emitter::Explosion ? Event::Faded : Event::Altered;
                changes.push_back({ now.Position, event });
                if (now.Position != before.Position)
                    changes.push_back({ before.Position, event });
            }
            for (std::size_t i = 0; i < lights.Sources.size(); ++i)
                if (!known[i])
                    changes.push_back({ lights.Sources[i].Position, Event::Appeared });
        }
        sources = lights.Sources;
        keys = lights.Keys;
    }

    void LightFollower::Reset() noexcept
    {
        sources.clear();
        keys.clear();
    }
}
