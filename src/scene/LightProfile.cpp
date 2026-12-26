#include <graphics/scene/LightProfile.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <fstream>
#include <nlohmann/json.hpp>
#include <numbers>
#include <numeric>
#include <runner/package/Input.hpp>
#include <stdexcept>

namespace graphics::scene
{
    namespace
    {
        using JSON = nlohmann::json; ///< Schema for a single streamed unit.

        /// @param valid Required property of the active record.
        void Require(bool valid)
        {
            if (!valid)
                throw std::invalid_argument("Invalid lighting profile");
        }

        /// @param value Numeric JSON value.
        /// @param low Lower inclusive bound.
        /// @param high Upper inclusive bound.
        /// @return A finite value in range.
        float Number(const JSON& value, float low, float high)
        {
            Require(value.is_number());
            const float result = value.get<float>();
            Require(result >= low && result <= high);
            return result;
        }

        /// @tparam N Coordinate count.
        /// @param value JSON array.
        /// @param low Lower bound.
        /// @param high Upper bound.
        /// @return Exactly N finite components.
        template <std::size_t N = 3>
        std::array<float, N> Vector(const JSON& value, float low, float high)
        {
            Require(value.is_array() && value.size() == N);
            std::array<float, N> result = {};
            for (unsigned i = 0; i < N; ++i)
                result[i] = Number(value[i], low, high);
            return result;
        }

        /// @param value Exact, hexadecimal unit key or 64-bit part mask.
        /// @return The original bits, without a JSON number conversion.
        std::uint64_t Identifier(const JSON& value)
        {
            const auto& text = value.get_ref<const std::string&>();
            std::uint64_t result = 0;
            const auto end = text.data() + text.size();
            const auto parsed = std::from_chars(text.data(), end, result, 16);
            Require(text.size() == 16 && parsed.ec == std::errc{} && parsed.ptr == end && result);
            return result;
        }

        /// @param items Complete list of one source type.
        /// @return Sources in stable editor order.
        std::vector<Lamp> Decode(const JSON& items)
        {
            Require(items.is_array() && items.size() <= 4096);
            std::vector<Lamp> result;
            result.reserve(items.size());
            for (const auto& item : items)
            {
                auto& lamp = result.emplace_back();
                auto& source = lamp.Source;
                if (item.contains("object"))
                    source.Object = Identifier(item.at("object"));
                if (item.contains("parts"))
                {
                    Require(source.Object != 0);
                    source.Parts = Identifier(item.at("parts"));
                }
                lamp.Strength = Number(item.at("strength"), 0, 16);
                lamp.Enabled = item.value("enabled", true);
                source.Position = Vector(item.at("position"), -100000, 100000);
                source.Colour = Vector(item.at("colour"), 0, 16);
                source.Range = Number(item.at("range"), .01f, 1000);
                if (item.contains("source_radius"))
                    source.Aperture = Number(item.at("source_radius"), 0, 100);
                source.Axis = Vector(item.at("direction"), -1, 1);
                const float length = std::sqrt(std::inner_product(source.Axis.begin(), source.Axis.end(), source.Axis.begin(), 0.f));
                if (length > 0)
                {
                    Require(length > .001f);
                    for (auto& component : source.Axis)
                        component /= length;
                }
                if (item.contains("radii"))
                    source.Radii = Vector<2>(item.at("radii"), 0, 1000);
                source.BeamCosine = Number(item.at("cone_cosine"), 0, 1);
                if (item.contains("tube"))
                {
                    source.Tube = Vector(item.at("tube"), -100, 100);
                    source.Spacing = Number(item.at("spacing"), 0, 100);
                }
            }
            return result;
        }

        /// @param items Ordered lights.
        /// @return JSON records including disabled sources.
        JSON Encode(const std::vector<Lamp>& items)
        {
            auto result = JSON::array();
            for (const auto& lamp : items)
            {
                const auto& s = lamp.Source;
                JSON item = { { "enabled", lamp.Enabled }, { "position", s.Position }, { "colour", s.Colour }, { "direction", s.Axis }, { "range", s.Range }, { "strength", lamp.Strength }, { "radii", s.Radii } };
                item["source_radius"] = s.Aperture;
                if (s.Object)
                {
                    item["object"] = std::format("{:016x}", s.Object);
                    if (s.Parts)
                        item["parts"] = std::format("{:016x}", s.Parts);
                }
                item["cone_cosine"] = s.BeamCosine;
                item["tube"] = s.Tube;
                item["spacing"] = s.Spacing;
                result.push_back(std::move(item));
            }
            return result;
        }
    }

    std::filesystem::path Area::File() const
    {
        return std::format("level_{:02}_unit_{:02}.json", Level, Unit);
    }

    Fixture::Point SkyLight::Sunlight(float height) noexcept
    {
        // Optical depth of one vertical atmosphere in the red, green and blue
        // of sRGB: Rayleigh scattering and aerosols at an Angstrom turbidity
        // of 0.05, integrated over a 5778 K spectrum.
        constexpr Fixture::Point Depth = { .1418f, .2131f, .3912f };
        constexpr float Degrees = 180 / std::numbers::pi_v<float>;
        const float sine = std::clamp(height, 0.f, 1.f);
        // Kasten and Young's relative air mass stays finite at the horizon.
        const float mass = 1 / (sine + .50572f * std::pow(std::asin(sine) * Degrees + 6.07995f, -1.6364f));
        return { 1, std::exp(mass * (Depth[0] - Depth[1])), std::exp(mass * (Depth[0] - Depth[2])) };
    }

    LightProfile LightProfile::Read(const runner::package::Path& root, Area area)
    {
        const auto file = root / area.File();
        Require(file.GetSize() <= 4u * 1024u * 1024u);
        runner::package::Input stream(file);
        const auto document = JSON::parse(stream);
        Require(document.at("version") == 1 && document.at("level") == area.Level && document.at("unit") == area.Unit);
        LightProfile profile;
        const auto& sky = document.at("sky");
        profile.Sky.Ambient = Vector(sky.at("ambient"), 0, 16);
        if (!sky.at("colour").is_null())
            profile.Sky.Colour = Vector(sky.at("colour"), 0, 16);
        profile.Sky.Strength = Number(sky.at("strength"), 0, 16);
        profile.Sky.Moon = sky.at("moon").get<bool>();
        if (!sky.at("angles").is_null())
        {
            profile.Sky.Angles = Vector<2>(sky.at("angles"), -360, 360);
            Require(std::abs((*profile.Sky.Angles)[1]) <= 90);
        }
        const auto& medium = document.at("medium");
        profile.Air.Density = Number(medium.at("density"), 0, 16);
        profile.Air.Scattering = Number(medium.at("scattering"), 0, 1);
        profile.Air.Absorption = Number(medium.at("absorption"), 0, 1);
        profile.Air.Anisotropy = Number(medium.at("anisotropy"), -.9f, .9f);
        if (document.contains("bloom"))
        {
            const auto& bloom = document.at("bloom");
            profile.Bloom.Strength = Number(bloom.at("strength"), 0, 4);
            profile.Bloom.Threshold = Number(bloom.at("threshold"), 0, 1);
            profile.Bloom.Radius = Number(bloom.at("radius"), .25f, 3);
        }
        profile.Infer = document.at("lights").is_null();
        if (!profile.Infer)
            profile.Lights = Decode(document.at("lights"));
        else if (document.contains("models"))
        {
            const auto& models = document.at("models");
            Require(models.is_object() && models.size() <= 4096);
            for (const auto& [key, entry] : models.items())
            {
                Photometry output = { Number(entry.at("strength"), 0, 16), std::nullopt };
                if (entry.contains("colour"))
                    output.Colour = Vector(entry.at("colour"), 0, 16);
                Require(profile.Models.emplace(Identifier(key), output).second);
            }
        }
        return profile;
    }

    void LightProfile::Save(const std::filesystem::path& root, Area area) const
    {
        const JSON sky = { { "ambient", Sky.Ambient }, { "colour", Sky.Colour ? JSON(*Sky.Colour) : JSON(nullptr) }, { "strength", Sky.Strength }, { "moon", Sky.Moon }, { "angles", Sky.Angles ? JSON(*Sky.Angles) : JSON(nullptr) } };
        const JSON medium = { { "density", Air.Density }, { "scattering", Air.Scattering }, { "absorption", Air.Absorption }, { "anisotropy", Air.Anisotropy } };
        const JSON bloom = { { "strength", Bloom.Strength }, { "threshold", Bloom.Threshold }, { "radius", Bloom.Radius } };
        JSON document = { { "version", 1 }, { "level", area.Level }, { "unit", area.Unit }, { "sky", sky }, { "medium", medium }, { "bloom", bloom }, { "lights", Infer ? JSON(nullptr) : Encode(Lights) } };
        if (Infer)
            for (const auto& [key, output] : Models)
            {
                auto& model = document["models"][std::format("{:016x}", key)];
                model["strength"] = output.Strength;
                if (output.Colour)
                    model["colour"] = *output.Colour;
            }
        std::filesystem::create_directories(root);
        const auto target = root / area.File();
        auto temporary = target;
        temporary += ".tmp";
        try
        {
            std::ofstream stream;
            stream.exceptions(std::ios::badbit | std::ios::failbit);
            stream.open(temporary, std::ios::binary | std::ios::trunc);
            stream << document.dump() << '\n';
            stream.close();
            std::filesystem::rename(temporary, target);
        }
        catch (...)
        {
            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
            throw;
        }
    }

    void LightProfile::Resolve()
    {
        if (!Infer)
            return;
        for (auto& lamp : Lights)
            if (auto it = Models.find(lamp.Source.Model); it != Models.end())
            {
                lamp.Strength = it->second.Strength;
                if (it->second.Colour)
                    lamp.Source.Colour = *it->second.Colour;
            }
        Infer = false;
    }

    void LightProfile::Append(std::vector<Fixture>& lights, std::span<const std::uint8_t> active) const
    {
        const auto prior = lights.size();
        lights.reserve(prior + Lights.size());
        for (std::size_t i = 0; i < Lights.size(); ++i)
        {
            const auto& lamp = Lights[i];
            if (!lamp.Enabled || !lamp.Strength || (i < active.size() && !active[i]))
                continue;
            Fixture source = lamp.Source;
            for (auto& component : source.Colour)
                component *= lamp.Strength;
            // Geometry extraction has already merged concentric shells. Authored
            // lights may intentionally share a pivot or exceed the raw colour range.
            // Suppress only copies of the same fixture in the neighbouring unit.
            if (std::none_of(lights.begin(), lights.begin() + prior, [&](const Fixture& other)
            {
                return other.Position == source.Position && other.Axis == source.Axis && other.Colour == source.Colour && other.Range == source.Range;
            }))
                lights.push_back(source);
        }
    }
}
