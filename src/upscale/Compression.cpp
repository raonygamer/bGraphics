#include <graphics/upscale/Compression.hpp>

#include <algorithm>
#include <bc7enc.h>
#include <cstring>
#include <thread>

namespace graphics::upscale
{
    std::vector<std::uint8_t> Compress(const Pixels& image, const Options& recipe)
    {
        static const bool Ready = []
        {
            bc7enc_compress_block_init();
            return true;
        }();
        static_cast<void>(Ready);
        constexpr std::uint32_t Partitions[] = { 0, 16, BC7ENC_MAX_PARTITIONS1 };
        bc7enc_compress_block_params settings;
        bc7enc_compress_block_params_init(&settings);
        settings.m_max_partitions_mode = std::min<std::uint32_t>(Partitions[recipe.Quality], BC7ENC_MAX_PARTITIONS1);
        settings.m_uber_level = std::min<std::uint32_t>(recipe.Quality == 2 ? 4u : 0u, BC7ENC_MAX_UBER_LEVEL);
        const std::uint32_t across = (image.Width + 3) / 4, down = (image.Height + 3) / 4;
        std::vector<std::uint8_t> blocks(std::size_t(across) * down * 16);
        const auto rows = [&](std::uint32_t first, std::uint32_t step)
        {
            for (std::uint32_t by = first; by < down; by += step)
                for (std::uint32_t bx = 0; bx < across; ++bx)
                {
                    std::uint8_t texels[16 * 4];
                    for (std::uint32_t i = 0; i < 16; ++i)
                    {
                        const auto x = std::min(bx * 4 + i % 4, image.Width - 1), y = std::min(by * 4 + i / 4, image.Height - 1);
                        const auto* from = image.Data.data() + (std::size_t(y) * image.Width + x) * 4;
                        const std::uint8_t rgba[] = { from[2], from[1], from[0], from[3] };
                        std::memcpy(texels + i * 4, rgba, 4);
                    }
                    bc7enc_compress_block(blocks.data() + (std::size_t(by) * across + bx) * 16, texels, &settings);
                }
        };

        const auto share = recipe.Threads ? recipe.Threads : std::clamp(std::thread::hardware_concurrency() / 4, 1u, 4u);
        const auto workers = down < 16 ? 1u : std::min(share, down);
        {
            std::vector<std::jthread> threads;
            for (std::uint32_t i = 1; i < workers; ++i) threads.emplace_back(rows, i, workers);
            rows(0, workers);
        }
        return blocks;
    }
}
