#include <foundry/host/d3d/D3DLayout.hpp>
#include <graphics/raster/LightSet.hpp>

#include <algorithm>
#include <bit>
#include <cmath>

namespace graphics::raster
{
    namespace
    {
        constexpr float BlastDuration = 1.5f; ///< Same envelope for visible and retired sprites.
        constexpr float PlumeDuration = 2.5f; ///< Seconds until the last additive puff of a fireball has burnt out.
        constexpr float FireRange = 8.f;      ///< Metres for a full-size fire.
        constexpr float FireRed = 1.16f;      ///< Peak colour channel at mean intensity.

        /// Radiance-weighted height distribution of a world fire, in metres.
        struct Plume
        {
            float Rise;   ///< Mean height above the title's effect pivot.
            float Spread; ///< Linear term of the vertical quantile function.
            float Skew;   ///< Second Legendre coefficient of the same function.
            float Radius; ///< Horizontal extent of the luminous core.
        };

        /// @param name Fixed-width name of a title effect.
        /// @return Moments fitted to the additive FX layers, weighted by area and emitted power.
        Plume Distribution(std::string_view name)
        {
            if (name == "FL_W_FIR_S01")
                return { .46f, .61f, .09f, .24f };
            if (name == "FL_W_FIR_M02")
                return { 1.19f, 1.35f, .15f, .60f };
            if (name == "FL_W_FIR_M04")
                return { .39f, .46f, .05f, .23f };
            if (name == "FL_W_FIR_M01")
                return { .85f, 2.18f, .44f, 1.34f };
            if (name == "FL_W_FIR_M05")
                return { .75f, 2.15f, .48f, 1.38f };
            // Keep the compact core for other attached effects.
            return { .2f, 0, 0, .52f };
        }
    }

    std::uint64_t LightSet::Key(Origin origin, std::uint64_t value) noexcept
    {
        return std::uint64_t(origin) << 56 | (value & ((std::uint64_t(1) << 56) - 1));
    }

    std::uint64_t LightSet::EffectKey(Origin origin, const Vector& pivot, std::uint32_t slot, float start) noexcept
    {
        std::uint64_t value = std::uint64_t(slot) << 32 | std::bit_cast<std::uint32_t>(start);
        // An instantaneous observation has no slot. Its pivot stays put.
        if (!slot)
            for (int i = 0; i < 3; ++i)
                value = (value ^ std::bit_cast<std::uint32_t>(pivot[i])) * 0x9e3779b97f4a7c15u;
        return Key(origin, value ^ value >> 56);
    }

    void LightSet::Clear() noexcept
    {
        Sources.clear();
        Keys.clear();
        Plumes.clear();
    }

    void LightSet::Insert(scene::Emitter source, std::uint64_t key)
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
        if (std::ranges::contains(Sources, source))
            return;
        Sources.push_back(source);
        Keys.push_back(key);
    }

    bool LightSet::IsPuff(const Vector& point) const noexcept
    {
        // The truck's fireball in Treneska, template size 1.25, rises to 9 m
        // within 1.5 m of its axis. Its puffs light 8 to 15 m. Embers and the
        // flames on flying debris reach less or burn farther out.
        constexpr float Radius = 1.6f, Height = 7.5f, Range = 3.25f;
        return point[3] >= Range && std::ranges::any_of(Plumes, [&point](const Vector& plume)
        {
            const float scale = plume[3], radius = Radius * scale;
            const float x = point[0] - plume[0], y = point[1] - plume[1], z = point[2] - plume[2];
            return x * x + z * z < radius * radius && y > -radius && y < Height * scale;
        });
    }

    void LightSet::Add(const Vector& p, const Vector& tint, std::uint32_t track)
    {
        // The blast's light goes out before its puffs do. They would come
        // back as new lights, and only where the camera sees them.
        if (IsPuff(p))
            return;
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
            // An additive sprite's alpha is independent of the fire's world
            // range. Scaling this test by range let the small plume appear
            // twice whenever the camera admitted enough of its billboards.
            if (flame.Cone[3] != scene::Emitter::Fire || brightness > 1.4f * FireRed)
                continue;
            const float x = p[0] - flame.Position[0], y = p[1] - flame.Position[1] + flame.Cone[2], z = p[2] - flame.Position[2];
            const float height = std::clamp(y, 0.f, flame.Position[3] * .55f);
            const float width = .2f * flame.Position[3];
            if (x * x + y * y + z * z + height * (height - 2 * y) < width * width)
                return;
        }
        const float radius = brightness >= .8f ? std::min(.6f, p[3] * p[3] * .01f) : 0;
        Insert({ p, { tint[0] * tint[3], tint[1] * tint[3], tint[2] * tint[3], radius } }, Key(Origin::Particle, track));
    }

    void LightSet::AddMuzzle(Vector origin, float size, unsigned alpha)
    {
        if (!alpha || alpha > 255 || !(size > 0.f))
            return;
        // Match the range and warm tint of the third-person AK's additive sprites.
        // A first-person flash uses a separate immediate draw outside the sprite list.
        origin[3] = std::clamp(2.5f * std::sqrt(size), 1.f, 4.f);
        const float power = static_cast<float>(alpha) / 255.f;
        Insert({ origin, { power, .71f * power, .43f * power, 0.f } }, Key(Origin::Muzzle, 0));
    }

    void LightSet::BeginEffects(unsigned level, float time)
    {
        Clear();
        if (mission != level || !(time >= clock) || !std::isfinite(time))
            blasts.clear();
        mission = level;
        clock = time;
        std::erase_if(blasts, [time](const Blast& blast)
        {
            return time - blast.Start >= PlumeDuration;
        });
        for (auto& blast : blasts)
            blast.Visible = false;
    }

    void LightSet::EndEffects()
    {
        for (const auto& blast : blasts)
        {
            const float age = clock - blast.Start;
            if (!blast.Visible && age < BlastDuration)
                AddBlast(blast.Origin, blast.Scale, age, EffectKey(Origin::Blast, blast.Origin, blast.Slot, blast.Start));
            Plumes.push_back({ blast.Origin[0], blast.Origin[1], blast.Origin[2], blast.Scale });
        }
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
            AddFire(origin, name, time, EffectKey(Origin::Fire, origin, slot, start));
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
        AddBlast(origin, scale, age, EffectKey(Origin::Blast, origin, slot, start));
        return true;
    }

    void LightSet::AddBlast(Vector origin, float scale, float age, std::uint64_t key)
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
        Insert(burst, key);
    }

    void LightSet::AddFire(Vector origin, std::string_view name, float time, std::uint64_t key)
    {
        const auto plume = Distribution(name);
        const float scale = name.starts_with("FL_W_FIR_S") ? .5f : 1.f;
        // The title stops submitting billboards outside the frustum. Drive the
        // slow swell and faster flutter from the world clock at each source.
        const float phase = origin[0] * 1.73f + origin[1] * 2.47f + origin[2] * .83f;
        const float pulse = .16f * std::sin(time * 12.7f + phase) + .10f * std::sin(time * 31.3f - phase) + .06f * std::sin(time * 57.9f + phase * 2.f);
        origin[1] += plume.Rise;
        scene::Emitter fire;
        fire.Cone = { plume.Spread, plume.Skew, plume.Rise, scene::Emitter::Fire };
        fire.Position = origin;
        fire.Position[3] = FireRange * scale;
        fire.Colour = { FireRed * scale * (1.f + pulse), .70f * scale * (1.f + 1.2f * pulse), .40f * scale * (1.f + 1.4f * pulse), plume.Radius };
        Insert(fire, key);
    }

    void LightSet::Add(const foundry::host::d3d::layout::Light& light)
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
        std::uint64_t place = 0;
        for (int i = 0; i < 3; ++i)
            place = (place ^ std::bit_cast<std::uint32_t>(light.Position[i])) * 0x9e3779b97f4a7c15u;
        Insert(source, Key(Origin::Device, place ^ place >> 56));
    }
}
