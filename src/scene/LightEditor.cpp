#include <graphics/scene/LightEditor.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <foundry/Logger.hpp>
#include <numbers>
#include <utility>

namespace graphics::scene
{
    namespace
    {
        using Point = Fixture::Point;                              ///< World position or RGB.
        using Key = foundry::ui::debug::DebugTab::Key;             ///< Per-page control ID.
        constexpr Key Sun = 1;                                     ///< Sky controls.
        constexpr Key Air = 2;                                     ///< Optical properties of the medium.
        constexpr Key Lights = 3;                                  ///< Local light list.
        constexpr Key Add = 4;                                     ///< New lamp at the camera.
        constexpr Key Save = 5;                                    ///< Write an override.
        constexpr Key Reload = 6;                                  ///< Load an override.
        constexpr Key Reset = 7;                                   ///< Restore inferred lights and packaged values.
        constexpr Key Bloom = 8;                                   ///< Lens controls.
        constexpr Key Step = 30;                                   ///< Editing precision.
        constexpr Key Enabled = 9;                                 ///< Source switch.
        constexpr Key Strength = 10;                               ///< Intensity multiplier.
        constexpr Key Range = 11;                                  ///< Light influence radius.
        constexpr Key Mode = 12;                                   ///< Direction mode.
        constexpr Key Azimuth = 13;                                ///< Horizontal angle.
        constexpr Key Elevation = 14;                              ///< Vertical angle.
        constexpr Key Cone = 15;                                   ///< Spot cone.
        constexpr Key Place = 16;                                  ///< Snap to camera.
        constexpr Key Radius = 17;                                 ///< Finite light source radius.
        constexpr Key Placement = 18;                              ///< Object key in the unit.
        constexpr Key Parts = 19;                                  ///< Emitting part mask.
        constexpr Key Tint = 31;                                   ///< Colour mode of the distant source.
        constexpr Key Present = 29;                                ///< Emission permitted by the game state.
        constexpr Key Colour = 20;                                 ///< First source RGB control.
        constexpr Key Ambient = 23;                                ///< First sky RGB control.
        constexpr Key Position = 26;                               ///< First XYZ control.
        constexpr float Radians = std::numbers::pi_v<float> / 180; ///< Degrees to radians.

        /// @param unit Current area.
        /// @return Stable subtab prefix. A transition invalidates old selections.
        Key Prefix(Area unit)
        {
            return (unit.Level << 20) | (static_cast<Key>(unit.Unit) << 8);
        }

        /// @param axis Normalized light axis.
        /// @return Horizontal and vertical angles in degrees.
        std::array<float, 2> Angles(const Point& axis)
        {
            return { std::atan2(axis[2], axis[0]) / Radians, std::asin(std::clamp(axis[1], -1.f, 1.f)) / Radians };
        }

        /// @param axis Light axis or offset.
        /// @param camera Camera origin.
        /// @return Distance in metres.
        float Distance(const Point& axis, const Point& camera)
        {
            return std::hypot(axis[0] - camera[0], axis[1] - camera[1], axis[2] - camera[2]);
        }
    }

    LightEditor::LightEditor(const std::filesystem::path& assets, const std::filesystem::path& data) :
        DebugTab("RAY TRACING"),
        directory(data)
    {
        // Parse once at startup. Only the editor asks for subsequent disk reads.
        for (const auto& root : { assets, directory })
        {
            std::error_code error;
            std::filesystem::directory_iterator it(root, error);
            for (; !error && it != std::filesystem::directory_iterator{}; it.increment(error))
            {
                const auto bytes = it->path().filename().generic_u8string();
                const std::string name(bytes.begin(), bytes.end());
                if (name.size() != 21 || !name.starts_with("level_") || !name.ends_with(".json"))
                    continue;
                try
                {
                    const Area key = { static_cast<unsigned>(std::stoul(name.substr(6, 2))), std::stoi(name.substr(14, 2)) };
                    if (key.Unit <= 0 || key.File() != name)
                        continue;
                    auto profile = LightProfile::Read(root, key);
                    auto [existing, created] = units.try_emplace(key);
                    auto& entry = existing->second;
                    if (root == assets)
                        entry.Defaults = profile;
                    else if (created)
                    {
                        entry.Defaults.Sky = { {}, Point{ 1, .85f, .6f }, .4f };
                        entry.Defaults.Infer = true;
                    }
                    entry.Current = std::move(profile);
                }
                catch (const std::exception& e)
                {
                    foundry::Logger::Info("lighting: ignored {} ({})", name, e.what());
                }
            }
        }
    }

    void LightEditor::Supply(Area area, std::span<const Fixture> fixtures)
    {
        auto [it, created] = units.try_emplace(area);
        auto& entry = it->second;
        if (created)
        {
            entry.Defaults.Sky = { {}, Point{ 1, .85f, .6f }, .4f };
            entry.Defaults.Infer = entry.Current.Infer = true;
            entry.Current.Sky = entry.Defaults.Sky;
        }
        if (!entry.Defaults.Infer)
            return;
        entry.Defaults.Lights.reserve(fixtures.size());
        for (const auto& source : fixtures)
            entry.Defaults.Lights.push_back({ source });
        entry.Defaults.Resolve();
        if (entry.Current.Infer)
        {
            entry.Current.Lights = entry.Defaults.Lights;
            entry.Current.Resolve();
        }
        Refresh();
    }

    void LightEditor::Observe(std::span<const std::uint8_t> present)
    {
        if (!std::ranges::equal(presence, present))
        {
            presence.assign(present.begin(), present.end());
            Refresh();
        }
    }

    void LightEditor::Poll()
    {
        if (!operation.valid() || operation.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        try
        {
            auto value = operation.get();
            if (value)
            {
                auto& entry = units.at(pending);
                if (value->Infer && !entry.Defaults.Infer)
                {
                    value->Lights = entry.Defaults.Lights;
                    value->Resolve();
                }
                entry.Current = std::move(*value);
                dirty = true;
            }
            status = value ? "RELOADED" : "SAVED";
        }
        catch (const std::exception& error)
        {
            status = "FILE ERROR";
            foundry::Logger::Info("lighting: {} ({})", pending.File().string(), error.what());
        }
        Refresh();
    }

    bool LightEditor::Select(Area area, Point position)
    {
        Poll();
        camera = position;
        if (active != area)
        {
            active = area;
            presence.clear();
            status.clear();
            Refresh();
        }
        return std::exchange(dirty, false);
    }

    const LightProfile* LightEditor::Find(Area area) const
    {
        const auto it = units.find(area);
        return it == units.end() ? nullptr : &it->second.Current;
    }

    bool LightEditor::Valid(Path path) const
    {
        if (path.empty())
            return true;
        const auto key = path.front() - Prefix(active);
        if (path.size() == 1)
            return key == Lights || key == Sun || key == Air || key == Bloom;
        const auto* profile = Find(active);
        return path.size() == 2 && key == Lights && profile && path[1] && path[1] <= profile->Lights.size();
    }

    LightEditor::Page LightEditor::Describe(Path path) const
    {
        const auto* profile = Find(active);
        if (!profile)
            return { "LOAD A UNIT TO EDIT LIGHTING", {} };
        if (!Valid(path))
            return { "UNIT CHANGED  /  BACK TO RETURN", {} };
        Page page;
        auto& rows = page.Rows;
        page.Notice = std::format("LEVEL {}  UNIT {}  {}", active.Level, active.Unit, status);
        const auto group = path.empty() ? 0 : path.front() - Prefix(active);
        if (!group)
        {
            rows.push_back({ Prefix(active) + Sun, Kind::Subtab, "SUN AND SKY", profile->Sky.Moon ? "MOON" : "SUN" });
            rows.push_back({ Prefix(active) + Air, Kind::Subtab, "ATMOSPHERE", "" });
            rows.push_back({ Prefix(active) + Lights, Kind::Subtab, "LIGHTS", profile->Infer ? "INACTIVE" : std::to_string(profile->Lights.size()) });
            rows.push_back({ Prefix(active) + Bloom, Kind::Subtab, "BLOOM", profile->Bloom.Strength > 0 ? "ON" : "OFF" });
            rows.push_back({ Save, Kind::Action, "SAVE UNIT", active.File().string() });
            rows.push_back({ Reload, Kind::Action, "RELOAD UNIT", "" });
            rows.push_back({ Reset, Kind::Action, "RESTORE DEFAULTS", "IN MEMORY" });
            return page;
        }
        if (group == Lights && path.size() == 1)
        {
            if (profile->Infer)
                return { "ENABLE LIGHTING TO READ FIXTURES", {} };
            if (profile->Lights.size() < 4096)
                rows.push_back({ Add, Kind::Action, "ADD AT CAMERA", "" });
            std::vector<std::pair<float, Key>> order;
            order.reserve(profile->Lights.size());
            for (Key i = 0; i < profile->Lights.size(); ++i)
                order.emplace_back(Distance(profile->Lights[i].Source.Position, camera), i);
            std::ranges::sort(order);
            for (const auto& [distance, index] : order)
            {
                const auto& lamp = profile->Lights[index];
                const auto& s = lamp.Source;
                const char* type = s.Spacing > 0 ? "TUBE" : s.Axis == Point{} ? "POINT"
                                                                              : "SPOT";
                const bool absent = index < presence.size() && !presence[index];
                rows.push_back({ index + 1, Kind::Subtab, std::format("#{}  {}", index + 1, type), !lamp.Enabled ? "OFF" : absent ? "ABSENT"
                                                                                                                                  : std::format("{:.1f} M", distance) });
            }
            return page;
        }
        rows.push_back({ Step, Kind::Adjust, "STEP", fine ? "FINE" : "NORMAL" });
        const auto number = [&](Key id, std::string label, float value)
        {
            rows.push_back({ id, Kind::Adjust, std::move(label), std::format("{:.4f}", value) });
        };
        const auto angles = [&](const std::array<float, 2>& values)
        {
            number(Azimuth, "AZIMUTH DEG", values[0]);
            number(Elevation, "ELEVATION DEG", values[1]);
        };
        const auto rgb = [&](Key first, const std::string& prefix, const Point& values)
        {
            number(first, prefix + " RED", values[0]);
            number(first + 1, prefix + " GREEN", values[1]);
            number(first + 2, prefix + " BLUE", values[2]);
        };
        if (group == Bloom)
        {
            number(Strength, "STRENGTH", profile->Bloom.Strength);
            number(1, "THRESHOLD", profile->Bloom.Threshold);
            number(2, "RADIUS", profile->Bloom.Radius);
        }
        else if (group == Air)
        {
            const auto& air = profile->Air;
            number(1, "PARTICLE DENSITY", air.Density);
            number(2, "SCATTERING / M", air.Scattering);
            number(3, "ABSORPTION / M", air.Absorption);
            number(4, "ANISOTROPY", air.Anisotropy);
        }
        else if (group == Sun)
        {
            const auto& sky = profile->Sky;
            rows.push_back({ Mode, Kind::Adjust, "DIRECTION", sky.Angles ? "MANUAL" : "SKY MESH" });
            if (sky.Angles)
                angles(*sky.Angles);
            number(Strength, "STRENGTH", sky.Strength);
            rows.push_back({ Tint, Kind::Adjust, "SOURCE COLOUR", sky.Colour ? "MANUAL" : "SUN HEIGHT" });
            if (sky.Colour)
                rgb(Colour, "SOURCE", *sky.Colour);
            rgb(Ambient, "AMBIENT", sky.Ambient);
        }
        else
        {
            page.Notice = std::format("UNIT {}  LIGHT #{}  {}", active.Unit, path[1], status);
            const auto& lamp = profile->Lights[path[1] - 1];
            const auto& s = lamp.Source;
            rows.push_back({ Enabled, Kind::Adjust, "ENABLED", lamp.Enabled ? "ON" : "OFF" });
            number(Strength, "STRENGTH", lamp.Strength);
            number(Range, "RANGE M", s.Range);
            rgb(Colour, "LIGHT", s.Colour);
            for (Key i = 0; i < 3; ++i)
                number(Position + i, std::format("POSITION {}", "XYZ"[i]), s.Position[i]);
            rows.push_back({ Place, Kind::Action, "MOVE TO CAMERA", "" });
            rows.push_back({ Mode, Kind::Adjust, "DIRECTION", s.Axis == Point{} ? "POINT" : "DIRECTED" });
            if (s.Axis != Point{})
            {
                angles(Angles(s.Axis));
                number(Cone, s.Aperture > 0 && !s.Spacing ? "HALF POWER ANGLE DEG" : "INNER HALF ANGLE DEG", std::acos(s.BeamCosine) / Radians);
            }
            number(Radius, s.Spacing > 0 ? "TUBE RADIUS M" : "SOURCE RADIUS M", s.Aperture);
            if (s.Object)
            {
                rows.push_back({ Placement, Kind::Info, "OBJECT ID", std::format("{:016X}", s.Object) });
                if (s.Parts)
                    rows.push_back({ Parts, Kind::Info, "EMITTING PARTS", std::format("{:016X}", s.Parts) });
                rows.push_back({ Present, Kind::Info, "SOURCE", path[1] > presence.size() ? "PENDING" : presence[path[1] - 1] ? "PRESENT"
                                                                                                                              : "ABSENT" });
            }
        }
        return page;
    }

    bool LightEditor::Change(Path path, Key row, int direction)
    {
        if (!Valid(path) || !Find(active) || operation.valid())
            return false;
        auto& entry = units.at(active);
        auto& profile = entry.Current;
        if (path.empty() && (row == Reload || row == Save))
        {
            pending = active;
            try
            {
                operation = std::async(std::launch::async, [root = directory, key = active, copy = row == Save ? std::optional(profile) : std::nullopt]() -> std::optional<LightProfile>
                {
                    if (!copy)
                        return LightProfile::Read(root, key);
                    copy->Save(root, key);
                    return std::nullopt;
                });
                status = "WORKING";
                return true;
            }
            catch (const std::exception&)
            {
                status = "WORKER UNAVAILABLE";
                return false;
            }
        }
        if (row == Step)
        {
            fine = !fine;
            return true;
        }
        const float step = (fine ? .1f : 1.f) * (direction < 0 ? -1 : 1);
        const auto adjust = [step](float& value, float increment, float low = 0, float high = 16)
        {
            value = std::clamp(value + step * increment, low, high);
        };
        const auto aim = [&](std::array<float, 2>& angles)
        {
            if (row == Azimuth)
                angles[0] = std::remainder(angles[0] + step * 5, 360.f);
            else
                adjust(angles[1], 5, -90, 90);
        };
        const auto group = path.empty() ? 0 : path.front() - Prefix(active);
        if (group == Bloom)
        {
            if (row == Strength)
                adjust(profile.Bloom.Strength, .1f, 0, 4);
            else if (row == 1)
                adjust(profile.Bloom.Threshold, .05f, 0, 1);
            else if (row == 2)
                adjust(profile.Bloom.Radius, .25f, .25f, 3);
            else
                return false;
            status = "UNSAVED";
            return true;
        }
        if (!group && row == Reset)
            profile = entry.Defaults;
        else if (group == Air)
        {
            auto& air = profile.Air;
            switch (row)
            {
            case 1:
                adjust(air.Density, .1f);
                break;
            case 2:
                adjust(air.Scattering, .001f, 0, 1);
                break;
            case 3:
                adjust(air.Absorption, .001f, 0, 1);
                break;
            case 4:
                adjust(air.Anisotropy, .05f, -.9f, .9f);
                break;
            default:
                return false;
            }
        }
        else if (group == Sun)
        {
            auto& sky = profile.Sky;
            if (row == Mode)
                sky.Angles = sky.Angles ? std::nullopt : std::optional(entry.Defaults.Sky.Angles.value_or(std::array{ 45.f, 45.f }));
            else if (row == Strength)
                adjust(sky.Strength, .05f);
            else if (row == Tint)
                sky.Colour = sky.Colour ? std::nullopt : std::optional(entry.Defaults.Sky.Colour.value_or(SkyLight::Sunlight(sky.Angles ? std::sin((*sky.Angles)[1] * Radians) : 1.f)));
            else if (sky.Colour && row >= Colour && row < Ambient)
                adjust((*sky.Colour)[row - Colour], .05f);
            else if (row >= Ambient && row < Position)
                adjust(sky.Ambient[row - Ambient], .01f);
            else if (sky.Angles && (row == Azimuth || row == Elevation))
                aim(*sky.Angles);
            else
                return false;
        }
        else if (group == Lights && path.size() == 1 && row == Add && !profile.Infer && profile.Lights.size() < 4096)
            profile.Lights.push_back({ Fixture{ camera, { 1, 1, 1 } } });
        else if (group == Lights && path.size() == 2)
        {
            auto& lamp = profile.Lights[path[1] - 1];
            auto& s = lamp.Source;
            if (row == Enabled)
                lamp.Enabled = !lamp.Enabled;
            else if (row == Strength)
                adjust(lamp.Strength, .1f);
            else if (row == Range)
                adjust(s.Range, .5f, .01f, 1000);
            else if (row == Radius)
                adjust(s.Aperture, .01f, 0, 100);
            else if (row >= Colour && row < Ambient)
                adjust(s.Colour[row - Colour], .05f);
            else if (row >= Position && row < Position + 3)
                adjust(s.Position[row - Position], .25f, -100000, 100000);
            else if (row == Place)
                s.Position = camera;
            else if (row == Mode)
                s.Axis = s.Axis == Point{} ? Point{ 0, -1, 0 } : Point{};
            else if (row == Azimuth || row == Elevation)
            {
                auto angles = Angles(s.Axis);
                aim(angles);
                const float a = angles[0] * Radians, e = angles[1] * Radians;
                s.Axis = { std::cos(a) * std::cos(e), std::sin(e), std::sin(a) * std::cos(e) };
            }
            else if (row == Cone)
                s.BeamCosine = std::cos(std::clamp(std::acos(s.BeamCosine) / Radians + step, 1.f, 89.f) * Radians);
            else
                return false;
        }
        else
            return false;
        dirty = true;
        status = "UNSAVED";
        return true;
    }
}
