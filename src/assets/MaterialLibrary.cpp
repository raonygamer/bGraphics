#include <graphics/assets/MaterialLibrary.hpp>

#include <foundry/Logger.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <optional>
#include <runner/package/Input.hpp>

namespace graphics::assets
{
    namespace
    {
        /// One decoded base level.
        struct Image
        {
            std::uint32_t Width = 0;           ///< Texels per row.
            std::uint32_t Height = 0;          ///< Rows.
            std::vector<std::uint32_t> Pixels; ///< BGRA8 words, row by row.
        };

        /// Reads the base level of an uncompressed BGRA8 DDS.
        /// @param path File to read.
        /// @return The image, or empty for a missing, malformed or differently encoded file.
        std::optional<Image> ReadDDS(const runner::package::Path& path)
        {
            runner::package::Input file(path, std::ios::binary);
            std::array<std::uint32_t, 32> header = {};
            if (!file || !file.read(reinterpret_cast<char*>(header.data()), sizeof(header)))
                return {};
            // Magic, header size, RGB pixel format of 32 bits with red, green and blue in BGRA order.
            const bool bgra = header[0] == 0x20534444 && header[1] == 124 && (header[20] & 0x40) && !(header[20] & 4) && header[22] == 32 &&
                              header[23] == 0xFF0000 && header[24] == 0x00FF00 && header[25] == 0x0000FF;
            const auto height = header[3], width = header[4];
            if (!bgra || !std::has_single_bit(width) || !std::has_single_bit(height) || width > 4096 || height > 4096)
                return {};
            Image image = { width, height, std::vector<std::uint32_t>(std::size_t(width) * height) };
            if (!file.read(reinterpret_cast<char*>(image.Pixels.data()), static_cast<std::streamsize>(image.Pixels.size() * 4)))
                return {};
            // Without an alpha mask the alpha bytes are undefined. Treat them as opaque.
            if (!(header[20] & 1) || header[26] != 0xFF000000)
                for (auto& pixel : image.Pixels)
                    pixel |= 0xFF000000;
            return image;
        }

        /// @param base Level zero.
        /// @param surface Disc texture the image replaces.
        /// @return The image with as many levels as the disc texture keeps, down to the same smallest size.
        std::shared_ptr<foundry::host::nv2a::TextureImage> Chain(Image base, const Surface& surface)
        {
            const auto last = std::max(1u, std::max(surface.Width, surface.Height) >> (std::max(surface.Levels, 1u) - 1));
            auto result = std::make_shared<foundry::host::nv2a::TextureImage>();
            result->Size = { base.Width, base.Height };
            result->Pixels = base.Pixels;
            auto level = std::move(base);
            while (std::max(level.Width, level.Height) >> 1 >= last)
            {
                Image next = { std::max(level.Width >> 1, 1u), std::max(level.Height >> 1, 1u), {} };
                next.Pixels.resize(std::size_t(next.Width) * next.Height);
                for (std::uint32_t y = 0; y < next.Height; ++y)
                    for (std::uint32_t x = 0; x < next.Width; ++x)
                    {
                        std::array<std::uint32_t, 4> sum = {};
                        for (std::uint32_t dy = 0; dy < 2; ++dy)
                            for (std::uint32_t dx = 0; dx < 2; ++dx)
                            {
                                const auto sx = std::min(2 * x + dx, level.Width - 1), sy = std::min(2 * y + dy, level.Height - 1);
                                const auto pixel = level.Pixels[std::size_t(sy) * level.Width + sx];
                                for (unsigned channel = 0; channel < 4; ++channel)
                                    sum[channel] += (pixel >> (8 * channel)) & 255;
                            }
                        std::uint32_t pixel = 0;
                        for (unsigned channel = 0; channel < 4; ++channel)
                            pixel |= ((sum[channel] + 2) / 4) << (8 * channel);
                        next.Pixels[std::size_t(y) * next.Width + x] = pixel;
                    }
                result->Pixels.insert(result->Pixels.end(), next.Pixels.begin(), next.Pixels.end());
                ++result->Levels;
                level = std::move(next);
            }
            return result;
        }

        /// @param image Any channel map.
        /// @param width Width of the colour.
        /// @param height Height of the colour.
        /// @return Whether the map covers the colour texel for texel.
        bool Fits(const std::optional<Image>& image, std::uint32_t width, std::uint32_t height)
        {
            return image && image->Width == width && image->Height == height;
        }
    }

    void MaterialLibrary::Load(const runner::package::Path& directory, const Catalog& catalog, std::stop_token stop)
    {
        if (ready.load(std::memory_order_acquire))
            return;
        auto entries = directory.GetChildren();
        while (!entries.empty() && !stop.stop_requested())
        {
            auto path = std::move(entries.back());
            entries.pop_back();
            if (path.IsDirectory())
            {
                if (!path.IsArchived() && std::filesystem::is_symlink(path.GetPath()))
                    continue;
                for (auto& child : path.GetChildren())
                    entries.push_back(std::move(child));
                continue;
            }
            const auto name = path.GetName();
            if (name.extension() != ".dds")
                continue;
            const auto stem = name.stem().string();
            // A channel file is read with its colour, unless it names a disc texture itself.
            const bool channel = stem.size() > 2 && stem[stem.size() - 2] == '_' && std::string_view("srn").contains(stem.back());
            const auto found = catalog.Named(stem);
            if (channel && found.empty())
                continue;
            if (found.empty())
            {
                foundry::Logger::Warn("Unlit set {}: no disc texture of that name", stem);
                continue;
            }
            auto colour = ReadDDS(path);
            if (!colour)
            {
                foundry::Logger::Warn("Unlit set {}: not an uncompressed BGRA8 DDS", stem);
                continue;
            }
            const auto sibling = [&](const char* suffix)
            {
                return ReadDDS(path.GetParent() / (stem + suffix + ".dds"));
            };
            const auto specular = sibling("_s"), roughness = sibling("_r"), normal = sibling("_n");
            const auto w = colour->Width, h = colour->Height;
            if (Fits(specular, w, h))
                for (std::size_t i = 0; i < colour->Pixels.size(); ++i)
                    colour->Pixels[i] = (colour->Pixels[i] & 0xFFFFFF) | ((specular->Pixels[i] >> 16 & 255) << 24);
            std::optional<Image> channels;
            if (Fits(roughness, w, h) || Fits(normal, w, h))
            {
                channels = Image{ w, h, std::vector<std::uint32_t>(colour->Pixels.size()) };
                for (std::size_t i = 0; i < channels->Pixels.size(); ++i)
                {
                    // BGRA words: blue in the low byte, then green, red and alpha.
                    const auto xy = Fits(normal, w, h) ? normal->Pixels[i] & 0xFFFF00 : 0x808000u;
                    const auto rough = Fits(roughness, w, h) ? (roughness->Pixels[i] >> 16 & 255) | 0xFF000000u : 0u;
                    channels->Pixels[i] = xy | rough;
                }
            }
            for (const auto* surface : found)
            {
                // A set may be larger than the disc texture but must keep its shape.
                if (std::uint64_t(w) * surface->Height != std::uint64_t(h) * surface->Width || w < surface->Width)
                {
                    foundry::Logger::Warn("Unlit set {}: {}x{} does not fit {}x{}", stem, w, h, surface->Width, surface->Height);
                    continue;
                }
                materials[surface->Hash] = { Chain(*colour, *surface), channels ? Chain(*channels, *surface) : nullptr };
            }
            foundry::Logger::Info("Unlit set {}: {}x{}{}{}{}", stem, w, h, Fits(specular, w, h) ? " s" : "", Fits(roughness, w, h) ? " r" : "", Fits(normal, w, h) ? " n" : "");
        }
        ready.store(true, std::memory_order_release);
    }

    const MaterialLibrary::Material* MaterialLibrary::Find(std::uint64_t hash) const noexcept
    {
        if (!ready.load(std::memory_order_acquire))
            return nullptr;
        const auto it = materials.find(hash);
        return it == materials.end() ? nullptr : &it->second;
    }

    bool MaterialLibrary::HasMaterials() const noexcept
    {
        return ready.load(std::memory_order_acquire) && !materials.empty();
    }
}
