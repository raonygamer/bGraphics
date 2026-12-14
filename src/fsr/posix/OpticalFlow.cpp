#include <graphics/fsr/posix/Interpolation.hpp>

#include <bit>

namespace graphics::fsr
{
    void Interpolation::Estimate(const gpu::Pass& pass, gpu::Dispatch& programs, VkImageView picture)
    {
        const auto& current = luma[age & 1];
        const auto& before = luma[1 - (age & 1)];
        const auto parameters = [&](std::uint32_t level)
        {
            const std::array data = { display.width, display.height, level, Levels, age, 0u, 0u, std::bit_cast<std::uint32_t>(1.f) };
            return programs.Write(std::as_bytes(std::span(data)));
        };
        const auto common = parameters(0);
        programs.Run(pass, "Luma", Groups(display, 32), { { 8, picture }, { 36, current[0].View } }, common);
        programs.Run(pass, "Reduce", Groups(display, 64), { { 36, current[0].View }, { 37, current[1].View }, { 38, current[2].View }, { 39, current[3].View }, { 40, current[4].View }, { 41, current[5].View }, { 42, current[6].View } }, {});
        programs.Run(pass, "Histogram", { Groups(display, 384).width, 16 }, { { 8, current[0].View }, { 36, histogram.View } }, common, {}, 9);
        programs.Run(pass, "Divergence", { 9, 3 }, { { 36, histogram.View }, { 37, prior.View }, { 38, divergence.View }, { 39, change.View } }, common);

        for (auto count = Levels; count > 0; --count)
        {
            const auto level = count - 1;
            const auto constants = level ? parameters(level) : common;
            const VkExtent2D size = { display.width >> level, display.height >> level };
            const auto blocks = Groups(display, 8u << level);
            programs.Run(pass, "Search", Groups(size, 16), { { 8, current[level].View }, { 9, before[level].View }, { 36, search[level].View }, { 37, change.View } }, constants);
            programs.Run(pass, "Filter", { (blocks.width + 15) / 16, (blocks.height + 3) / 4 }, { { 8, search[level].View }, { 36, filtered[level].View } }, {});
            if (level)
                programs.Run(pass, "Scale", Groups(display, 16u << level), { { 8, current[level].View }, { 9, before[level].View }, { 10, filtered[level].View }, { 36, search[level - 1].View }, { 37, change.View } }, constants);
        }
    }
}
