#include <graphics/scene/DiffuseMip.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <bjit/guest/Machine.hpp>
#include <cmath>
#include <foundry/host/nv2a/TextureFormat.hpp>

namespace graphics::scene
{
    namespace
    {
        /// @param width Texels per row, a power of two.
        /// @param height Number of rows, a power of two.
        /// @return Dimensions in the high byte of a ray texture descriptor.
        std::uint32_t DimensionsOf(unsigned width, unsigned height)
        {
            return (std::bit_width(width / 2u) << 24) | (std::bit_width(height / 2u) << 28);
        }
    }

    bool DiffuseMip::Read(const bjit::guest::Machine& machine, std::uint32_t address, unsigned width, unsigned height, unsigned limit, std::span<const std::uint32_t> palette, std::vector<std::byte>& bytes)
    {
        using namespace foundry::host::nv2a;
        Pixels.clear();
        const auto format = GetTextureFormatInfo((Format >> 8) & 255);
        if (!address || !limit || !format || !std::has_single_bit(width) || !std::has_single_bit(height) || width > 2048 || height > 2048 || format->Layout == TextureLayout::Linear || (format->Encoding == TexelEncoding::I8 && palette.empty()))
            return false;
        const unsigned levels = (Format >> 16) & 15;
        for (unsigned mip = 1; mip < levels && width * height > limit; ++mip)
        {
            address += LevelBytes(*format, width, height, 1);
            width = std::max(1u, width >> 1);
            height = std::max(1u, height >> 1);
        }
        // Keep the fallback bounded even when an asset has a damaged mip chain.
        if (width * height > 512 * 512)
            return false;
        bytes.resize(LevelBytes(*format, width, height, 1));
        if (!machine.ReadMemory(address, bytes))
            return false;
        if (width * height <= limit)
        {
            Dimensions = DimensionsOf(width, height);
            DecodeLevel(*format, bytes, width, height, 1, 0, palette, Pixels);
            return Pixels.size() == width * height;
        }
        std::vector<std::uint32_t> decoded;
        DecodeLevel(*format, bytes, width, height, 1, 0, palette, decoded);
        if (decoded.size() != width * height)
            return false;
        Reduce(decoded, width, height, limit);
        return true;
    }

    void DiffuseMip::Reduce(std::span<const std::uint32_t> source, unsigned width, unsigned height, unsigned limit)
    {
        Pixels.clear();
        if (!limit || !std::has_single_bit(width) || !std::has_single_bit(height) || width > 512 || height > 512 || source.size() != width * height)
            return;
        const unsigned pitch = width, rows = height;
        while (width * height > limit)
        {
            width = std::max(1u, width >> 1);
            height = std::max(1u, height >> 1);
        }
        Dimensions = DimensionsOf(width, height);
        Pixels.resize(width * height);
        const unsigned dx = pitch / width, dy = rows / height;
        const float weight = 1.f / float(dx * dy);
        // Integrate the same linear reflectance the lighting shaders use.
        // Single-level character skins must retain their own material colour.
        for (unsigned y = 0; y < height; ++y)
            for (unsigned x = 0; x < width; ++x)
            {
                std::array<std::uint64_t, 3> energy = {};
                for (unsigned j = 0; j < dy; ++j)
                    for (unsigned i = 0; i < dx; ++i)
                    {
                        const auto pixel = source[(y * dy + j) * pitch + x * dx + i];
                        for (unsigned c = 0; c < 3; ++c)
                        {
                            const unsigned channel = (pixel >> (8 * c)) & 255;
                            energy[c] += channel * channel;
                        }
                    }
                auto& pixel = Pixels[y * width + x];
                pixel = 0xff000000u;
                for (unsigned c = 0; c < 3; ++c)
                    pixel |= std::uint32_t(std::sqrt(float(energy[c]) * weight) + .5f) << (8 * c);
            }
    }
}
