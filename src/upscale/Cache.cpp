#include <algorithm>
#include <array>
#include <bit>
#include <format>
#include <fstream>
#include <graphics/upscale/Cache.hpp>
#include <graphics/upscale/Compression.hpp>

namespace graphics::upscale
{
    namespace
    {
        /// Standard DDS header with a 32-bit ARGB pixel format.
        using Header = std::array<std::uint32_t, 32>;

        /// DDS extension naming BC7_UNORM, a single two-dimensional image.
        constexpr std::array<std::uint32_t, 5> DX10 = { 98, 3, 0, 1, 0 };

        /// Expected layout calculated only from trusted catalog dimensions.
        struct Layout
        {
            Header Words = {};     ///< File header including DDS magic.
            std::size_t Count = 0; ///< Total words in all mips.

            /// @param surface Original disc record.
            /// @param options Scale and mip policy.
            Layout(const assets::Surface& surface, const Options& options)
            {
                if (!surface.Eligible() || !surface.Width || !surface.Height || !surface.Levels || surface.Levels > 16 || options.Scale < 2 || options.Scale > 4 || options.Quality > 2)
                    return;
                const auto w = surface.Width * options.Scale, h = surface.Height * options.Scale;
                const auto last = options.FullMips ? 1u : std::max(1u, std::max(surface.Width, surface.Height) >> (surface.Levels - 1));
                std::uint32_t levels = 0;
                while ((std::max(w, h) >> levels) >= last)
                {
                    const auto width = std::max(w >> levels, 1u), height = std::max(h >> levels, 1u);
                    Count += options.Compressed ? ((width + 3) / 4) * ((height + 3) / 4) * 4 : width * height;
                    ++levels;
                }
                Words[0] = 0x20534444;
                Words[1] = 124;
                Words[2] = 0x2100F;
                Words[3] = h;
                Words[4] = w;
                Words[5] = w * 4;
                Words[7] = levels;
                Words[19] = 32;
                Words[27] = levels > 1 ? 0x401008 : 0x1000;
                if (options.Compressed)
                {
                    Words[2] = 0xA1007;
                    Words[5] = ((w + 3) / 4) * ((h + 3) / 4) * 16;
                    Words[20] = 4;
                    Words[21] = 0x30315844;
                    return;
                }
                Words[20] = 0x41;
                Words[22] = 32;
                Words[23] = 0xFF0000;
                Words[24] = 0x00FF00;
                Words[25] = 0x0000FF;
                Words[26] = 0xFF000000;
            }

            /// @return Total file size including the optional DX10 extension.
            std::size_t Bytes() const
            {
                return sizeof(Header) + (Words[21] ? sizeof(DX10) : 0) + Count * 4;
            }

            /// @param stream Stream opened at end of file.
            /// @return Whether size and metadata match. Leaves the stream at the first pixel.
            bool Check(std::ifstream& stream) const
            {
                if (!Count || stream.tellg() != static_cast<std::streamoff>(Bytes()))
                    return false;
                Header header;
                stream.seekg(0);
                if (!stream.read(reinterpret_cast<char*>(header.data()), sizeof(header)) || header != Words)
                    return false;
                if (!Words[21])
                    return true;
                auto extension = DX10;
                return stream.read(reinterpret_cast<char*>(extension.data()), sizeof(extension)) && extension == DX10;
            }
        };
    }

    Cache::Cache(const std::filesystem::path& root, const Options& settings) :
        directory(root / settings.Profile()),
        options(settings)
    {
    }

    std::filesystem::path Cache::File(const assets::Surface& surface) const
    {
        return directory / std::format("{:016x}.dds", surface.Hash);
    }

    std::uintmax_t Cache::Size(const assets::Surface& surface) const
    {
        std::error_code error;
        const auto size = std::filesystem::file_size(File(surface), error);
        return error ? 0 : size;
    }

    bool Cache::Validate(const std::filesystem::path& path, std::string_view profile)
    {
        const auto recipe = Options::ParseProfile(profile);
        std::ifstream file(path, std::ios::binary);
        Header header;
        if (!recipe || !file.read(reinterpret_cast<char*>(header.data()), sizeof(header)))
            return false;

        // The original mip tail is not stored in the DDS. Reuse the exact writer
        // layout for each possible tail. The disc catalog still governs playback.
        assets::Surface source = {};
        source.Width = header[4] / recipe->Scale;
        source.Height = header[3] / recipe->Scale;
        source.Roles = assets::Colour;
        if (!source.Eligible() || !source.Width || !source.Height)
            return false;
        for (source.Levels = 1; source.Levels <= 16; ++source.Levels)
        {
            const Layout layout(source, *recipe);
            if (layout.Words == header)
            {
                file.seekg(0, std::ios::end);
                return layout.Check(file);
            }
            if (recipe->FullMips || layout.Words[7] <= source.Levels)
                break;
        }
        return false;
    }

    bool Cache::Contains(const assets::Surface& surface) const
    {
        std::ifstream file(File(surface), std::ios::binary | std::ios::ate);
        return file && Layout(surface, options).Check(file);
    }

    std::shared_ptr<const foundry::host::nv2a::TextureImage> Cache::Load(const assets::Surface& surface) const
    {
        std::ifstream file(File(surface), std::ios::binary | std::ios::ate);
        const Layout layout(surface, options);
        if (!file || !layout.Check(file))
            return {};
        auto image = std::make_shared<foundry::host::nv2a::TextureImage>();
        image->Size = { layout.Words[4], layout.Words[3] };
        image->Levels = layout.Words[7];
        if (options.Compressed)
            image->PixelFormat = foundry::host::render::Format::BC7;
        image->Pixels.resize(layout.Count);
        if (!file.read(reinterpret_cast<char*>(image->Pixels.data()), static_cast<std::streamsize>(layout.Count * 4)))
            return {};
        return image;
    }

    bool Cache::Write(const assets::Surface& surface, Pixels pixels) const
    {
        const Layout layout(surface, options);
        if (!layout.Count || pixels.Width != layout.Words[4] || pixels.Height != layout.Words[3] || pixels.Data.size() != std::size_t(pixels.Width) * pixels.Height * 4)
            return false;
        std::error_code error;
        std::filesystem::create_directories(directory, error);
        if (error || std::filesystem::space(directory, error).available < layout.Bytes() || error)
            return false;
        const auto path = File(surface);
        auto part = path;
        part += ".part";
        std::ofstream file(part, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char*>(layout.Words.data()), sizeof(Header));
        if (options.Compressed)
            file.write(reinterpret_cast<const char*>(DX10.data()), sizeof(DX10));
        for (std::uint32_t level = 0; file && level < layout.Words[7]; ++level)
        {
            if (level)
                pixels = Shrink(pixels, std::max(pixels.Width / 2, 1u), std::max(pixels.Height / 2, 1u));
            if (options.Compressed)
            {
                const auto blocks = Compress(pixels, options);
                file.write(reinterpret_cast<const char*>(blocks.data()), static_cast<std::streamsize>(blocks.size()));
            }
            else
                file.write(reinterpret_cast<const char*>(pixels.Data.data()), static_cast<std::streamsize>(pixels.Data.size()));
        }
        file.close();
        if (file)
        {
            std::filesystem::rename(part, path, error);
            if (!error)
                return true;
        }
        std::filesystem::remove(part, error);
        return false;
    }
}
