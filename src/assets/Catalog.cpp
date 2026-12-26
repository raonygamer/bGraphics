#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <foundry/host/nv2a/TextureCache.hpp>
#include <graphics/assets/Catalog.hpp>
#include <graphics/assets/MaterialUsage.hpp>
#include <optional>

namespace graphics::assets
{
    namespace
    {
        /// Packed texture and dictionary metadata.
        /// @note USA Unit and Stage containers store Xbox D3D headers followed by redundant dimensions and a name.
        struct Header
        {
            std::uint32_t Common;      ///< Resource class and reference count.
            std::uint32_t Data;        ///< Texels relative to this record.
            std::uint32_t Lock;        ///< D3D lock state.
            std::uint32_t Format;      ///< Encoded dimensions and type.
            std::uint32_t Size;        ///< Linear texture size.
            std::uint32_t Palette;     ///< Palette header offset.
            std::byte Unknown18[0x1C]; ///< Container metadata.
            std::uint32_t Encoding;    ///< Unpacked D3D format.
            std::uint32_t Width;       ///< Base width.
            std::uint32_t Height;      ///< Base height.
            std::uint32_t Unknown40;   ///< Unmapped word.
            char Name[32];             ///< Dictionary identifier.
        };

        static_assert(sizeof(Header) == 0x64 && offsetof(Header, Encoding) == 0x34 && offsetof(Header, Name) == 0x44);

        /// Indexed texture colour table relative to its texture header.
        struct Palette
        {
            std::uint32_t Common; ///< High two bits encode the log reduction from 256 entries.
            std::uint32_t Data;   ///< Start of colours relative to the texture.
        };

        /// @param bytes Container contents.
        /// @param surface Checked palette location.
        /// @return Aligned words for the renderer decoder and fingerprint.
        std::vector<std::uint32_t> Colours(std::span<const std::byte> bytes, const Surface& surface)
        {
            std::vector<std::uint32_t> result(surface.Colours);
            if (!result.empty())
                std::memcpy(result.data(), bytes.data() + surface.Palette, result.size() * 4);
            return result;
        }

        /// Recognizes a complete mip chain by the redundant fields of the disc header.
        /// @param bytes File contents.
        /// @param offset Candidate header location.
        /// @param header Local copy of the header.
        /// @return A usable surface, or empty for a non-texture, truncated or unsupported record.
        std::optional<Surface> Describe(std::span<const std::byte> bytes, std::size_t offset, const Header& header)
        {
            const auto packed = header.Format;
            if ((packed & 4) || ((packed >> 4) & 15) != 2 || header.Encoding != ((packed >> 8) & 255) || header.Width != (1u << ((packed >> 20) & 15)) || header.Height != (1u << ((packed >> 24) & 15)) || header.Width > 4096 || header.Height > 4096 || header.Data < sizeof(Header) || !header.Name[0])
                return {};
            const auto info = foundry::host::nv2a::GetTextureFormatInfo(header.Encoding);
            if (!info || info->Layout == foundry::host::nv2a::TextureLayout::Linear)
                return {};
            const auto levels = std::clamp<std::uint32_t>((packed >> 16) & 15, 1u, std::bit_width(std::max(header.Width, header.Height)));
            std::size_t length = 0;
            for (std::uint32_t level = 0; level < levels; ++level)
                length += foundry::host::nv2a::LevelBytes(*info, std::max(1u, header.Width >> level), std::max(1u, header.Height >> level), 1);
            const auto data = offset + header.Data;
            if (!length || data + length > bytes.size())
                return {};
            Surface result = { 0, packed, header.Width, header.Height, levels, 0, data, foundry::host::nv2a::LevelBytes(*info, header.Width, header.Height, 1), 0, 0 };
            if (info->Encoding == foundry::host::nv2a::TexelEncoding::I8)
            {
                Palette table;
                if (header.Palette < sizeof(Header) || offset + header.Palette + sizeof(table) > bytes.size())
                    return {};
                std::memcpy(&table, bytes.data() + offset + header.Palette, sizeof(table));
                result.Palette = offset + table.Data;
                result.Colours = 256u >> (table.Common >> 30);
                if (table.Data < sizeof(Header) || result.Palette + result.Colours * 4 > bytes.size())
                    return {};
            }
            result.Hash = foundry::host::nv2a::TextureCache::Fingerprint(bytes.subspan(data, length), Colours(bytes, result));
            return result;
        }
    }

    bool Surface::Eligible() const noexcept
    {
        return (Roles & Colour) && !(Roles & (Reflection | Lightmap)) && Width <= 1024 && Height <= 1024;
    }

    bool Surface::Matches(std::uint32_t format) const noexcept
    {
        return ((Format ^ format) & 0x0FFFFF00u) == 0;
    }

    const Surface* Catalog::Find(std::uint64_t hash) const noexcept
    {
        const auto it = index.find(hash);
        return it == index.end() ? nullptr : &surfaces[it->second];
    }

    std::vector<const Surface*> Catalog::Named(const std::string& name) const
    {
        std::vector<const Surface*> result;
        std::string key = name;
        for (char& ch : key)
            if (ch >= 'A' && ch <= 'Z')
                ch += 32;
        if (const auto it = names.find(key); it != names.end())
            for (const auto entry : it->second)
                result.push_back(&surfaces[entry]);
        return result;
    }

    bool Catalog::Scan(const runner::Disc& disc, std::stop_token stop)
    {
        files = disc.ListFiles();
        std::ranges::sort(files);
        surfaces.clear();
        index.clear();
        names.clear();
        MaterialUsage usage;
        for (std::size_t file = 0; file < files.size(); ++file)
        {
            if (stop.stop_requested())
                return false;
            auto path = files[file];
            for (char& ch : path)
                if (ch >= 'A' && ch <= 'Z')
                    ch += 32;
            if (!path.ends_with(".bin") && !path.ends_with(".db"))
                continue;
            const auto bytes = disc.ReadFile(path);
            std::vector<MaterialUsage::Texture> references;
            for (std::size_t at = 0; at + sizeof(Header) <= bytes.size(); at += 4)
            {
                std::uint32_t common;
                std::memcpy(&common, bytes.data() + at, 4);
                if (common != 0x40001)
                    continue;
                Header header;
                std::memcpy(&header, bytes.data() + at, sizeof(header));
                auto surface = Describe(bytes, at, header);
                if (!surface)
                    continue;
                const auto end = std::ranges::find(header.Name, '\0');
                if (!std::all_of(header.Name, end, [](unsigned char ch)
                {
                    return ch >= 32 && ch < 127;
                }))
                    continue;
                references.push_back({ static_cast<std::uint32_t>(at), surface->Hash, std::string(header.Name, end) });
                const auto [found, inserted] = index.try_emplace(surface->Hash, surfaces.size());
                if (inserted)
                {
                    surface->File = file;
                    surface->Repeats = path.starts_with("levels/") && !path.contains("/fpguns/");
                    surfaces.push_back(*surface);
                }
                else if (!surfaces[found->second].Matches(header.Format))
                {
                    surfaces[found->second].Roles |= Reflection;
                }
                // Containers spell the same identifier in either case.
                auto key = references.back().Name;
                for (char& ch : key)
                    if (ch >= 'A' && ch <= 'Z')
                        ch += 32;
                auto& named = names[key];
                if (std::ranges::find(named, found->second) == named.end())
                    named.push_back(found->second);
            }
            usage.Add(path, { reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size() }, references);
        }
        auto roles = usage.Resolve();
        for (auto& entry : surfaces)
            if (auto it = roles.find(entry.Hash); it != roles.end())
                entry.Roles |= it->second;
        return !roles.empty();
    }

    std::uint32_t Catalog::AverageLighting(std::span<const std::uint32_t> pixels) noexcept
    {
        std::uint64_t sum[4] = {};
        std::uint64_t count = 0;
        for (const auto pixel : pixels)
        {
            if (!pixel)
                continue;
            for (unsigned channel = 0; channel < 4; ++channel)
                sum[channel] += (pixel >> (8 * channel)) & 255;
            ++count;
        }
        std::uint32_t result = 0;
        if (count)
            for (unsigned channel = 0; channel < 4; ++channel)
                result |= static_cast<std::uint32_t>((sum[channel] + count / 2) / count) << (8 * channel);
        return result;
    }

    std::vector<std::uint32_t> Catalog::Decode(std::span<const std::byte> bytes, const Surface& surface)
    {
        std::vector<std::uint32_t> pixels;
        const auto info = foundry::host::nv2a::GetTextureFormatInfo((surface.Format >> 8) & 255);
        if (!info || (!surface.Eligible() && surface.Roles != Lightmap) || surface.Offset > bytes.size() || surface.Length > bytes.size() - surface.Offset || surface.Palette > bytes.size() || surface.Colours > (bytes.size() - surface.Palette) / 4 || surface.Length != foundry::host::nv2a::LevelBytes(*info, surface.Width, surface.Height, 1))
            return pixels;
        foundry::host::nv2a::DecodeLevel(*info, bytes.subspan(surface.Offset, surface.Length), surface.Width, surface.Height, 1, 0, Colours(bytes, surface), pixels);
        return pixels;
    }
}
