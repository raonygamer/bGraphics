#include <algorithm>
#include <format>
#include <gpu.h>
#include <graphics/upscale/Engine.hpp>
#include <realesrgan.h>
#include <utility>

namespace graphics::upscale
{
    namespace
    {
        /// Context used by the upstream Real-ESRGAN tiler.
        constexpr std::uint32_t Margin = 10;

    }

    std::string Options::Profile() const
    {
        const auto id = std::format("v1-{}-{}x-{}-{}-{}-{}-{}-{}-{}", static_cast<int>(Network), Scale, Augment, FullMips, Colour, Passes, Mask, MaskPasses, Alpha);
        return Compressed ? std::format("{}-bc7-{}", id, Quality) : id;
    }

    Engine::Engine() = default;

    Engine::~Engine()
    {
        network.reset();
        if (active)
            ncnn::destroy_gpu_instance();
    }

    std::string Engine::Open(const std::filesystem::path& models, const Options& settings)
    {
        options = settings;
        factor = options.Network == Model::Fast ? options.Scale : 4;
        std::string name = "realesrgan-x4plus";
        if (options.Network == Model::Anime)
            name += "-anime";
        if (options.Network == Model::Fast)
            name = std::format("realesr-animevideov3-x{}", factor);
        const auto params = models / (name + ".param");
        const auto weights = models / (name + ".bin");
        std::error_code error;
        if (!std::filesystem::is_regular_file(params, error) || !std::filesystem::is_regular_file(weights, error))
            return "MODEL FILES MISSING";
        if (ncnn::create_gpu_instance() != 0)
            return "GPU INITIALIZATION FAILED";
        active = true;
        if (ncnn::get_gpu_count() < 1)
            return "NO COMPUTE DEVICE";
        const int device = options.Device < 0 ? ncnn::get_default_gpu_index() : options.Device;
        if (device < 0 || device >= ncnn::get_gpu_count() || !ncnn::get_gpu_device(device))
            return "DEVICE UNAVAILABLE";
        const auto budget = ncnn::get_gpu_device(device)->get_heap_budget();
        int tile = 32;
        if (budget > 190)
            tile = 64;
        if (budget > 550)
            tile = 100;
        if (budget > 1900 && !options.Background)
            tile = 200;
        network = std::make_unique<RealESRGAN>(device, options.Augment);
        network->report_progress = false;
        if (network->load(params.native(), weights.native()) != 0)
            return "MODEL LOAD FAILED";
        network->scale = static_cast<int>(factor);
        network->prepadding = Margin;
        network->tilesize = options.Tile ? options.Tile : tile;
        return {};
    }

    Pixels Engine::Enlarge(const Pixels& source, const assets::Surface& surface)
    {
        if (!network || source.Data.empty())
            return {};
        auto input = Pad(source, Margin, surface.Repeats);
        Pixels output;
        output.Resize(input.Width * factor, input.Height * factor);
        const ncnn::Mat in(static_cast<int>(input.Width), static_cast<int>(input.Height), input.Data.data(), std::size_t(4), 4);
        ncnn::Mat out(static_cast<int>(output.Width), static_cast<int>(output.Height), output.Data.data(), std::size_t(4), 4);
        if (network->process(in, out) != 0)
            return {};
        auto result = Crop(output, Margin * factor);
        if (std::ranges::any_of(source.Data, [](auto x)
        {
            return x != 0;
        }) &&
            std::ranges::none_of(result.Data, [](auto x)
        {
            return x != 0;
        }))
            return {};
        if (factor != options.Scale)
            result = Shrink(result, source.Width * options.Scale, source.Height * options.Scale);
        const bool mask = surface.Roles & assets::ReflectionMask;
        Restore(result, source, surface.Repeats, { options.Colour * 0.01f, options.Passes }, { (mask ? options.Mask : options.Alpha) * 0.01f, mask ? options.MaskPasses : options.Passes });
        return result;
    }
}
