#include <graphics/fsr/Options.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>

namespace graphics::fsr
{
    namespace
    {
        std::atomic<int> Quality = -1;                                                    ///< GPU-thread request, negative outside world rendering.
        constexpr float Ratios[] = { 0.f, 1.f, 1.f / 1.5f, 1.f / 1.7f, 0.5f, 1.f / 3.f }; ///< Monitor page quality ratios.

        /// @param index One-based sample.
        /// @param base Halton radix.
        /// @return Position relative to pixel centre.
        float Halton(std::uint32_t index, std::uint32_t base) noexcept
        {
            float result = -0.5f;
            float scale = 1;
            while (index)
            {
                scale /= float(base);
                result += scale * float(index % base);
                index /= base;
            }
            return result;
        }
    }

    void Configure(Options options) noexcept
    {
        Quality.store(options.Major ? options.Quality : -1, std::memory_order_relaxed);
    }

    std::uint32_t PhaseCount(float horizontal, float vertical) noexcept
    {
        return static_cast<std::uint32_t>(std::max(8.f, std::round(8.f / (horizontal * vertical))));
    }

    foundry::host::render::SceneSample Sample(std::uint64_t frame, foundry::host::render::Extent native, std::uint32_t height, foundry::host::render::Extent output) noexcept
    {
        const auto quality = Quality.load(std::memory_order_relaxed);
        if (quality < 0 || quality >= int(std::size(Ratios)) || !native.Height || !native.Width || !output.Width || !output.Height)
            return {};
        if (!height)
            height = native.Height;
        if (quality)
            height = std::uint32_t(std::lround(float(output.Height) * Ratios[quality]));
        const auto width = foundry::host::render::SceneSample::RasterSize(native, height, output).Width;
        if (!width || !height || std::max(width, height) < 64 || width > output.Width || height > output.Height)
            return {};
        const float horizontal = float(width) / output.Width, vertical = float(height) / output.Height;
        const float area = horizontal * vertical;
        const auto phases = PhaseCount(horizontal, vertical);
        const auto index = std::uint32_t(frame % phases) + 1;
        return { height, Halton(index, 2), Halton(index, 3), 0.5f * std::log2(area) - 1.f, true };
    }
}
