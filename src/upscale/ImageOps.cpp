#include <algorithm>
#include <cmath>
#include <cstring>
#include <graphics/upscale/ImageOps.hpp>

namespace graphics::upscale
{
    namespace
    {
        /// Copies a texel between BGRA and the colour order expected by Real-ESRGAN.
        /// @param destination Start of a four-channel output pixel.
        /// @param source Input channels in the opposite representation.
        void CopyPixel(std::uint8_t* destination, const std::uint8_t* source)
        {
            if constexpr (BGRAPHICS_NETWORK_BGRA)
                std::memcpy(destination, source, 4);
            else
            {
                destination[0] = source[2];
                destination[1] = source[1];
                destination[2] = source[0];
                destination[3] = source[3];
            }
        }
    }

    Pixels Pad(const Pixels& image, std::uint32_t margin, bool repeats)
    {
        Pixels result;
        result.Resize(image.Width + 2 * margin, image.Height + 2 * margin);
        const auto source = [&](std::uint32_t at, std::uint32_t side)
        {
            const auto offset = std::int64_t(at) - margin;
            if (!repeats)
                return std::uint32_t(std::clamp<std::int64_t>(offset, 0, side - 1));
            return std::uint32_t((offset % side + side) % side);
        };
        auto* out = result.Data.data();
        for (std::uint32_t y = 0; y < result.Height; ++y)
        {
            const auto* row = image.Data.data() + std::size_t(source(y, image.Height)) * image.Width * 4;
            for (std::uint32_t x = 0; x < result.Width; ++x, out += 4)
                CopyPixel(out, row + std::size_t(source(x, image.Width)) * 4);
        }
        return result;
    }

    Pixels Crop(const Pixels& image, std::uint32_t margin)
    {
        Pixels result;
        result.Resize(image.Width - 2 * margin, image.Height - 2 * margin);
        for (std::uint32_t y = 0; y < result.Height; ++y)
        {
            auto* row = result.Data.data() + std::size_t(y) * result.Width * 4;
            const auto* source = image.Data.data() + (std::size_t(y + margin) * image.Width + margin) * 4;
            if constexpr (BGRAPHICS_NETWORK_BGRA)
                std::memcpy(row, source, std::size_t(result.Width) * 4);
            else
                for (std::uint32_t x = 0; x < result.Width; ++x) CopyPixel(row + x * 4, source + x * 4);
        }
        return result;
    }

    Pixels Shrink(const Pixels& image, std::uint32_t width, std::uint32_t height)
    {
        if (width == image.Width && height == image.Height)
            return image;
        // one axis at a time, in units of 1/target of a source texel so every weight is a whole number
        const auto pass = [](const std::vector<std::uint8_t>& from, std::uint32_t lines, std::uint32_t length, std::uint32_t target, std::size_t step, std::size_t line,
                             std::vector<std::uint8_t>& to, std::size_t outStep, std::size_t outLine)
        {
            for (std::uint32_t l = 0; l < lines; ++l)
                for (std::uint32_t i = 0; i < target; ++i)
                {
                    const std::uint64_t begin = std::uint64_t(i) * length, end = begin + length;
                    std::uint64_t sum[4]{};
                    for (std::uint64_t at = begin / target; at * target < end; ++at)
                    {
                        const auto weight = std::min(end, (at + 1) * target) - std::max(begin, at * target);
                        const auto* pixel = from.data() + l * line + at * step;
                        for (int c = 0; c < 4; ++c) sum[c] += weight * pixel[c];
                    }
                    auto* out = to.data() + l * outLine + i * outStep;
                    for (int c = 0; c < 4; ++c) out[c] = std::uint8_t((sum[c] + length / 2) / length);
                }
        };
        std::vector<std::uint8_t> narrow(std::size_t(width) * image.Height * 4);
        pass(image.Data, image.Height, image.Width, width, 4, std::size_t(image.Width) * 4, narrow, 4, std::size_t(width) * 4);
        Pixels result;
        result.Resize(width, height);
        pass(narrow, width, image.Height, height, std::size_t(width) * 4, 4, result.Data, std::size_t(width) * 4, 4);
        return result;
    }

    void Restore(Pixels& result, const Pixels& original, bool repeats, Fidelity colour, Fidelity alpha)
    {
        if (result.Width < original.Width || result.Height < original.Height || original.Data.empty())
            return;

        /// The two texels of the original around a position of the result, and the share of the second
        struct Tap
        {
            std::uint32_t First;  ///< Lower sample.
            std::uint32_t Second; ///< Upper sample.
            float Share;          ///< Weight of the upper sample.
        };

        const auto taps = [repeats](std::uint32_t from, std::uint32_t to)
        {
            std::vector<Tap> table(to);
            for (std::uint32_t i = 0; i < to; ++i)
            {
                const float at = (i + 0.5f) * from / to - 0.5f;
                const auto low = static_cast<std::int64_t>(std::floor(at));
                const auto index = [&](std::int64_t value)
                {
                    return repeats ? std::uint32_t((value + from) % from) : std::uint32_t(std::clamp<std::int64_t>(value, 0, from - 1));
                };
                table[i] = { index(low), index(low + 1), at - low };
            }
            return table;
        };
        const auto across = taps(original.Width, result.Width), down = taps(original.Height, result.Height);
        std::vector<float> difference(original.Data.size());
        for (int pass = 0; pass < std::max(colour.Passes, alpha.Passes); ++pass)
        {
            const auto reduced = Shrink(result, original.Width, original.Height);
            for (std::size_t i = 0; i < difference.size(); ++i) difference[i] = float(original.Data[i]) - float(reduced.Data[i]);
            const float strength[4] = {
                pass < colour.Passes ? colour.Strength : 0.0f, pass < colour.Passes ? colour.Strength : 0.0f,
                pass < colour.Passes ? colour.Strength : 0.0f, pass < alpha.Passes ? alpha.Strength : 0.0f
            };
            auto* out = result.Data.data();
            for (std::uint32_t y = 0; y < result.Height; ++y)
            {
                const auto* above = difference.data() + std::size_t(down[y].First) * original.Width * 4;
                const auto* below = difference.data() + std::size_t(down[y].Second) * original.Width * 4;
                for (std::uint32_t x = 0; x < result.Width; ++x, out += 4)
                {
                    const auto& tap = across[x];
                    for (int c = 0; c < 4; ++c)
                    {
                        const float top = std::lerp(above[tap.First * 4 + c], above[tap.Second * 4 + c], tap.Share);
                        const float bottom = std::lerp(below[tap.First * 4 + c], below[tap.Second * 4 + c], tap.Share);
                        const float value = out[c] + strength[c] * std::lerp(top, bottom, down[y].Share);
                        out[c] = std::uint8_t(std::clamp(value + 0.5f, 0.0f, 255.0f));
                    }
                }
            }
        }
    }
}
