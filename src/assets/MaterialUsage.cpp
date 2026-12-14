#include <algorithm>
#include <cstring>
#include <graphics/assets/DiscLayouts.hpp>
#include <graphics/assets/MaterialClasses.hpp>
#include <graphics/assets/MaterialUsage.hpp>
#include <graphics/assets/Role.hpp>
#include <optional>

/// BLACK disc resources and material bindings.
namespace graphics::assets
{
    namespace
    {
        /// Maximum model or dictionary count accepted from the disc.
        constexpr std::uint32_t MaximumEntries = 4096;
        /// Fixed character field in a disc texture header.
        constexpr std::size_t NameSize = 0x20;

        /// @param text Disc name.
        /// @return The name folded under Xbox ASCII rules.
        std::string Lower(std::string_view text)
        {
            std::string result(text);
            std::ranges::transform(result, result.begin(), [](char c)
            {
                return c >= 'A' && c <= 'Z' ? char(c + 32) : c;
            });
            return result;
        }
    }

    /// One container while its materials are read. Offsets come from the disc, so every access is checked.
    class MaterialUsage::Container
    {
    public:
        /// Indexes the local resource table.
        /// @param owner Destination of resolved uses.
        /// @param contents Container bytes.
        /// @param textures Located texture headers.
        Container(MaterialUsage& owner, std::span<const std::uint8_t> contents, std::span<const Texture> textures) :
            usage(owner),
            bytes(contents)
        {
            for (const auto& texture : textures)
            {
                offsets.emplace(texture.Offset, texture.Key);
                names[Lower(texture.Name)].push_back(texture.Key);
            }
        }

        /// Copies a fixed-size record after validating its extent.
        /// @tparam T Disc layout.
        /// @param at Byte offset from the start of the container.
        /// @return A copied record or no value for a truncated reference.
        template <class T>
        std::optional<T> Read(std::uint64_t at) const
        {
            if (at > bytes.size() || bytes.size() - at < sizeof(T))
                return std::nullopt;
            T value;
            std::memcpy(&value, bytes.data() + at, sizeof(T));
            return value;
        }

        /// Collects zone, model and scatter references in a level unit.
        void Unit()
        {
            const auto header = Read<layouts::UnitHeader>(0);
            if (!header || header->ZoneCount > MaximumEntries)
                return;
            if (header->Models)
                Models(header->Models);
            if (header->Zones)
                for (std::uint32_t i = 0; i < header->ZoneCount; ++i) Zone(header->Zones + std::uint64_t(i) * sizeof(layouts::Zone));
            if (const auto scatter = Read<layouts::Scatter>(header->Scatter); header->Scatter && scatter && scatter->Name)
                Named(Text(std::uint64_t(header->Scatter) + scatter->Name), Role::Colour);
        }

        /// Visits a stage block dictionary.
        /// @param at Block offset.
        void StageBlock(std::uint64_t at)
        {
            if (const auto block = Read<layouts::StageBlock>(at); block && block->Models)
                Models(at + block->Models);
        }

        /// Collects all model uses in a dictionary.
        /// @param at Dictionary offset.
        void Models(std::uint64_t at)
        {
            const auto dictionary = Read<layouts::Dictionary>(at);
            if (!dictionary || dictionary->Count > MaximumEntries)
                return;
            for (std::uint32_t i = 0; i < dictionary->Count; ++i)
                if (const auto entry = Read<layouts::DictionaryEntry>(at + dictionary->Entries + std::uint64_t(i) * sizeof(layouts::DictionaryEntry)))
                    Model(at + entry->Value);
        }

    private:
        /// Copies a bounded texture name.
        /// @param at Offset of the first character.
        /// @return The name, empty for an invalid offset.
        std::string Text(std::uint64_t at) const
        {
            if (at >= bytes.size())
                return {};
            const auto* start = reinterpret_cast<const char*>(bytes.data() + at);
            return { start, strnlen(start, std::min<std::size_t>(bytes.size() - at, NameSize)) };
        }

        /// Uses local names before resolving references across files.
        /// @param name Referenced texture name.
        /// @param flags Combined material uses.
        void Named(std::string_view name, std::uint32_t flags)
        {
            if (name.empty())
                return;
            const auto key = Lower(name);
            if (const auto found = names.find(key); found != names.end())
                for (const auto texture : found->second) usage.roles[texture] |= flags;
            else
                usage.elsewhere[key] |= flags;
        }

        /// Reads per-part material references.
        /// @param at Model offset.
        void Model(std::uint64_t at)
        {
            const auto model = Read<layouts::Model>(at);
            if (!model || model->PartCount > MaximumEntries || model->NameCount > MaximumEntries)
                return;
            for (std::uint32_t i = 0; i < model->PartCount; ++i)
            {
                const auto part = Read<layouts::ModelPart>(at + model->Parts + std::uint64_t(i) * sizeof(layouts::ModelPart));
                if (!part)
                    return;
                const auto material = at + model->Materials + part->Material;
                const auto index = Read<std::uint8_t>(material);
                if (!index)
                    continue;
                const auto kind = GetMaterialClass(*index);
                for (const auto& slot : kind.Slots)
                {
                    const auto number = Read<std::uint32_t>(material + slot.Offset);
                    if (!number || !*number || *number > model->NameCount)
                        continue;
                    if (const auto name = Read<std::uint32_t>(at + model->Names + std::uint64_t(*number - 1) * 4); name && *name)
                        Named(Text(at + *name), slot.Roles);
                }
                Named(kind.Reflection, Role::Reflection);
            }
        }

        /// Collects light and colour references in zone geometry.
        /// @param at Zone offset.
        /// @note Batch displacements are signed and may refer to data before the zone.
        void Zone(std::uint64_t at)
        {
            const auto zone = Read<layouts::Zone>(at);
            if (!zone || !zone->Batches || zone->BatchCount > MaximumEntries * 16)
                return;

            const auto batches = at + static_cast<std::int32_t>(zone->Batches);
            for (std::uint32_t i = 0; i < zone->BatchCount; ++i)
            {
                const auto batch = Read<layouts::ZoneBatch>(batches + std::uint64_t(i) * sizeof(layouts::ZoneBatch));
                if (!batch)
                    return;
                const auto material = at + batch->Material;
                const auto index = Read<std::uint8_t>(material);
                if (!index)
                    continue;
                const auto kind = GetMaterialClass(*index);
                for (const auto& slot : kind.Slots)
                {
                    const auto offset = Read<std::int32_t>(material + slot.Offset);
                    if (!offset || !*offset)
                        continue;
                    if (const auto found = offsets.find(material + *offset); found != offsets.end())
                        usage.roles[found->second] |= slot.Roles;
                }
                Named(kind.Reflection, Role::Reflection);
            }
        }

        /// Receives classifications across containers.
        MaterialUsage& usage;
        /// Borrowed bytes of this file.
        std::span<const std::uint8_t> bytes;
        /// Fingerprint per texture offset.
        std::unordered_map<std::uint64_t, std::uint64_t> offsets;
        /// Local matches for a folded texture name.
        std::unordered_map<std::string, std::vector<std::uint64_t>> names;
    };

    void MaterialUsage::Add(std::string_view path, std::span<const std::uint8_t> bytes, std::span<const Texture> textures)
    {
        for (const auto& texture : textures) names[Lower(texture.Name)].push_back(texture.Key);
        const auto file = Lower(path.substr(path.rfind('/') + 1));
        Container container(*this, bytes, textures);
        if (file.ends_with(".db"))
            container.StageBlock(0);
        else if (file.starts_with("unit_"))
            container.Unit();
        else if (file.starts_with("stunit"))
        {
            if (const auto header = container.Read<layouts::StageUnitHeader>(0))
                container.StageBlock(header->Block);
        }
        else if (file == "stlevel.bin")
        {
            if (const auto header = container.Read<layouts::StageLevelHeader>(0))
            {
                if (header->Models)
                    container.Models(header->Models);
                if (header->Block)
                    container.StageBlock(header->Block);
            }
        }
        else if (file.starts_with("guns"))
        {
            if (const auto header = container.Read<layouts::GunsHeader>(0); header && header->Models)
                container.Models(header->Models);
        }
        else if (file == "leveldat.bin")
        {
            if (const auto header = container.Read<layouts::LevelDataHeader>(0); header && header->Models)
                container.Models(header->Models);
        }
    }

    std::unordered_map<std::uint64_t, std::uint32_t> MaterialUsage::Resolve() const
    {
        auto result = roles;
        for (const auto& [name, used] : elsewhere)
            if (const auto found = names.find(name); found != names.end())
                for (const auto texture : found->second) result[texture] |= used;
        return result;
    }
}
