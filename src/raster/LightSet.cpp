#include <graphics/raster/LightSet.hpp>
#include <runner/d3d/D3DLayout.hpp>

#include <algorithm>
#include <cmath>

namespace graphics::raster
{
    namespace
    {
        constexpr float BlastDuration = 1.5f; ///< Same envelope for visible and retired sprites.
        constexpr float FireRange = 8.f;      ///< Metres for a full-size fire.
        constexpr float FireRed = 1.16f;      ///< Peak colour channel at mean intensity.
    }

    void LightSet::Insert(scene::Emitter source)
    {
        const auto& p = source.Position;
        const auto finite = [](float v)
        {
            return std::isfinite(v);
        };
        if (!(p[3] > 0) || !std::ranges::all_of(p, finite) || !std::ranges::all_of(source.Colour, finite) || !std::ranges::all_of(source.Cone, finite) || !std::ranges::all_of(source.Shape, finite))
            return;
        if (source.Shape[0] + source.Shape[1] + source.Shape[2] <= 0)
            source.Shape = { 1, 0, 5 / (p[3] * p[3]), 1 };
        if (!std::ranges::contains(Sources, source))
            Sources.push_back(source);
    }

    void LightSet::Add(const Vector& p, const Vector& tint)
    {
        // The fire already accounts for the plume. Preserve a brighter, short-lived blast at the same site.
        const auto brightness = std::max({ tint[0], tint[1], tint[2] }) * tint[3];
        for (const auto& flame : Sources)
        {
            if (flame.Cone[3] == scene::Emitter::Explosion)
            {
                // The fireball and its sparks can split into dozens of separate
                // sprite clusters as the camera turns. Count the plume once.
                const auto& centre = flame.Position;
                const float x = p[0] - centre[0], y = p[1] - centre[1], z = p[2] - centre[2];
                const float width = .32f * centre[3];
                if (x * x + y * y + z * z < width * width)
                    return;
                continue;
            }
            if (flame.Cone[3] != scene::Emitter::Fire || brightness > (1.4f * FireRed / FireRange) * flame.Position[3])
                continue;
            const float x = p[0] - flame.Position[0], y = p[1] - flame.Position[1], z = p[2] - flame.Position[2];
            const float height = std::clamp(y, 0.f, flame.Position[3] * .55f);
            const float width = .2f * flame.Position[3];
            if (x * x + y * y + z * z + height * (height - 2 * y) < width * width)
                return;
        }
        const float radius = brightness >= .8f ? std::min(.6f, p[3] * p[3] * .01f) : 0;
        Insert({ p, { tint[0] * tint[3], tint[1] * tint[3], tint[2] * tint[3], radius } });
    }

    void LightSet::BeginEffects(unsigned level, float time)
    {
        Sources.clear();
        if (mission != level || !(time >= clock) || !std::isfinite(time))
            blasts.clear();
        mission = level;
        clock = time;
        std::erase_if(blasts, [time](const Blast& blast)
        {
            return time - blast.Start >= BlastDuration;
        });
        for (auto& blast : blasts)
            blast.Visible = false;
    }

    void LightSet::EndEffects()
    {
        for (const auto& blast : blasts)
            if (!blast.Visible)
                AddBlast(blast.Origin, blast.Scale, clock - blast.Start);
    }

    bool LightSet::AddEffect(Vector origin, std::string_view name, float start, float time, std::uint32_t slot)
    {
        // The title registers the fireball, debris and follow-up fire
        // together, each with its own scheduled start.
        const float age = time - start;
        if (!(age >= 0))
            return false;
        if (name.starts_with("FL_W_"))
        {
            AddFire(origin, name.starts_with("FL_W_FIR_S"), time);
            return true;
        }
        if (age >= BlastDuration || !name.starts_with("EX_"))
            return false;

        // EX_ also covers non-emissive debris such as glass and tyres.
        name = name.substr(0, name.find('\0'));
        float scale = 1;
        if (name == "EX_G_HUGE" || name == "EX_G_HUGE3" || name == "EX_G_GASLRG" || name == "EX_G_BUILD03" || name == "EX_G_SMELT")
            scale = 1.5f;
        else if (name == "EX_G_CAR" || name == "EX_G_CAR03" || name == "EX_G_VCLEVO5" || name == "EX_G_GAS" || name == "EX_AMO_STACK" || name == "EX_G_AMMO")
            scale = 1.25f;
        else if (name == "EX_G_SMALL" || name == "EX_AMO_SMALL")
            scale = .7f;
        else if (name != "EX_G_GRD" && name != "EX_G_GRF" && name != "EX_G_RPG" && name != "EX_G_MINE" && name != "EX_G_BARREL" && name != "EX_G_BMETAL" && name != "EX_G_OXY")
            return false;

        // Particle slots can disappear before their light has faded. A
        // reappearing slot updates the same burst without restarting it.
        if (slot)
        {
            const auto existing = std::ranges::find_if(blasts, [slot, start](const Blast& blast)
            {
                return blast.Slot == slot && blast.Start == start;
            });
            const Blast current = { origin, slot, start, scale, true };
            if (existing != blasts.end())
                *existing = current;
            else if (blasts.size() < 128)
                blasts.push_back(current);
        }
        AddBlast(origin, scale, age);
        return true;
    }

    void LightSet::AddBlast(Vector origin, float scale, float age)
    {
        // Use the same clock that advances the effect. The range stays fixed
        // during decay so the shadow of a stationary object stays put.
        constexpr float Attack = .075f, Release = .27f;
        const float rise = std::min(age / Attack, 1.f);
        const float growth = rise * rise * (3 - 2 * rise);
        const float fade = std::exp(-std::max(age - Attack, 0.f) / Release);
        const float power = 5.f * scale * (.28f + .72f * growth) * fade;
        // The effect pivot can be on the floor. Put the emitting disc inside
        // the plume, with the lower edge above the point of contact.
        origin[1] += .85f * scale;
        origin[3] = 12.f * scale * (.72f + .28f * growth);
        scene::Emitter burst;
        burst.Position = origin;
        burst.Colour = { power, power * (.4f + .24f * fade), power * (.1f + .2f * fade), .52f * scale };
        burst.Cone[3] = scene::Emitter::Explosion;
        Insert(burst);
    }

    void LightSet::AddFire(Vector origin, bool small, float time)
    {
        const float scale = small ? .5f : 1.f;
        // The title stops submitting billboards outside the frustum. Drive the
        // slow swell and faster flutter from the world clock at each source.
        const float phase = origin[0] * 1.73f + origin[1] * 2.47f + origin[2] * .83f;
        const float pulse = .16f * std::sin(time * 12.7f + phase) + .10f * std::sin(time * 31.3f - phase) + .06f * std::sin(time * 57.9f + phase * 2.f);
        origin[1] += .2f * scale;
        scene::Emitter fire;
        fire.Cone[3] = scene::Emitter::Fire;
        fire.Position = origin;
        fire.Position[3] = FireRange * scale;
        fire.Colour = { FireRed * scale * (1.f + pulse), .70f * scale * (1.f + 1.2f * pulse), .40f * scale * (1.f + 1.4f * pulse), .52f * scale };
        Insert(fire);
    }

    void LightSet::Add(const runner::d3d::layout::Light& light)
    {
        constexpr unsigned Point = 1, Spot = 2;
        if ((light.Type != Point && light.Type != Spot) || !std::isfinite(light.Range))
            return;
        scene::Emitter source = {};
        std::copy_n(light.Position.begin(), 3, source.Position.begin());
        source.Position[3] = std::min(light.Range, 30.f);
        for (int i = 0; i < 3; ++i)
        {
            source.Colour[i] = std::max(light.Diffuse[i], 0.f);
            source.Shape[i] = std::max(light.Attenuation[i], 0.f);
        }
        source.Colour[3] = light.Type == Spot ? std::max(light.Falloff, .01f) : 0;
        source.Shape[3] = std::cos(light.Theta * .5f);
        if (light.Type == Spot)
        {
            auto& axis = source.Cone;
            std::copy_n(light.Direction.begin(), 3, axis.begin());
            const auto length = std::hypot(axis[0], axis[1], axis[2]);
            axis[3] = std::cos(light.Phi * .5f);
            if (!(length >= 1e-6f) || source.Shape[3] < axis[3])
                return;
            for (int i = 0; i < 3; ++i)
                axis[i] /= length;
        }
        Insert(source);
    }
}
