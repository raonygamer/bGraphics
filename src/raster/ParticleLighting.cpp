#include <graphics/raster/ParticleLighting.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace graphics::raster
{
    namespace
    {
        /// @note BLACK's additive quad program scales v0 by c98 and adds c97.
        struct SpriteVertex
        {
            float X;                 ///< Horizontal viewport fraction.
            float Y;                 ///< Vertical viewport fraction.
            float Reciprocal;        ///< Inverse distance along the view axis.
            float W;                 ///< Homogeneous component.
            std::uint32_t Tint;      ///< Packed ARGB.
            std::array<float, 2> UV; ///< Texture coordinates.
        };

        static_assert(sizeof(SpriteVertex) == 28);
    }

    ParticleLighting::ParticleLighting(const bjit::guest::Machine& source, const foundry::host::nv2a::TextureCache& textures) :
        machine(source),
        cache(textures)
    {
    }

    void ParticleLighting::Begin(std::uint64_t frame, float seconds) noexcept
    {
        if (seconds < time || (previous != frame && previous + 1 != frame))
        {
            tracker.Reset();
            resolved = seconds;
        }
        time = seconds;
        previous = frame;
    }

    ParticleLighting::Vector ParticleLighting::Sample(const foundry::host::nv2a::TextureStageState& stage) noexcept
    {
        using namespace foundry::host::nv2a;
        const auto encoding = (stage.Format >> 8) & 255;
        const unsigned w = 1u << ((stage.Format >> 20) & 15);
        const unsigned h = 1u << ((stage.Format >> 24) & 15);
        if (w > 256 || h > 256 || stage.GetType() != foundry::host::render::TextureType::Texture2D || (encoding != 0xC && encoding != 0xE && encoding != 0xF))
            return {};
        const auto signature = cache.FindFingerprint(stage);
        // The additive "fairy" motes are visible specks in the air. Their
        // original mip chain is shared by Treneska and Tivliz. Keep the draw
        // and skip the light observation before it reaches either renderer.
        constexpr std::uint64_t Fairy = 0xE4A85F84830E14AFULL; ///< LevelDat dictionary entry, 8x8 DXT3.
        if (!signature || *signature == Fairy)
            return {};
        for (const auto& image : std::span(images).first(used))
            if (image.Hash == *signature && image.Format == stage.Format)
                return image.Radiance;
        const auto format = GetTextureFormatInfo(encoding);
        if (!format)
            return {};
        try
        {
            compressed.resize(LevelBytes(*format, w, h, 1));
            if (!machine.ReadMemory(stage.Address, compressed))
                return {};
            DecodeLevel(*format, compressed, w, h, 1, 0, {}, decoded);
        }
        catch (const std::bad_alloc&)
        {
            return {};
        }
        if (decoded.size() != w * h)
            return {};
        std::array<double, 4> sum = {};
        for (auto pixel : decoded)
        {
            const auto r = (pixel >> 16) & 255;
            const auto g = (pixel >> 8) & 255;
            const auto b = pixel & 255;
            const auto a = pixel >> 24;
            sum[0] += r * a;
            sum[1] += g * a;
            sum[2] += b * a;
            sum[3] += std::max({ r, g, b }) * a;
        }
        const auto peak = std::max({ sum[0], sum[1], sum[2], 1. });
        const float energy = float(sum[3] / (255. * 255. * decoded.size()));
        Vector tint = {};
        if (energy >= .015f)
            tint = { float(sum[0] / peak), float(sum[1] / peak), float(sum[2] / peak), energy };
        images[cursor] = { *signature, stage.Format, tint };
        cursor = (cursor + 1) % images.size();
        used = std::min(used + 1, images.size());
        return tint;
    }

    void ParticleLighting::Capture(const scene::Camera& camera, const foundry::host::nv2a::Kelvin& registers, const foundry::host::render::DrawCall& draw) noexcept
    {
        // RewritePrimitive expands every quad to indices 0,1,2,0,2,3.
        if (draw.Pipeline.PrimitiveTopology != foundry::host::render::Topology::Triangles || !draw.WideIndices || draw.Count % 6 || draw.Indices.size() != std::size_t(draw.Count) * 4 || draw.Vertices[0].empty() || !draw.Textures[0].Texture)
            return;
        const auto sample = Sample(foundry::host::nv2a::TextureStageState::Capture(registers, 0));
        if (!sample[3])
            return;
        const auto& lens = camera.Projection;
        const auto& m = camera.ViewToWorld;
        const auto vertices = draw.Vertices[0];
        for (unsigned start = 0; start < draw.Count; start += 6)
        {
            Vector centre = {}, colour = {};
            Vector corner = {};
            float diagonal = 0;
            bool valid = true;
            for (unsigned i : { 0u, 1u, 2u, 5u })
            {
                std::uint32_t index;
                std::memcpy(&index, draw.Indices.data() + (start + i) * sizeof(index), sizeof(index));
                if (index >= vertices.size() / sizeof(SpriteVertex))
                {
                    valid = false;
                    break;
                }
                SpriteVertex v;
                std::memcpy(&v, vertices.data() + index * sizeof(v), sizeof(v));
                const float z = 1.f / v.Reciprocal;
                if (!(z > .02f && z <= 150.f) || !std::isfinite(v.X) || !std::isfinite(v.Y))
                {
                    valid = false;
                    break;
                }
                const float x = (2 * v.X - 1 - lens[2]) * z / lens[0];
                const float y = (1 - 2 * v.Y - lens[3]) * z / lens[1];
                for (int j = 0; j < 3; ++j)
                {
                    const float value = m[0][j] * x + m[1][j] * y + m[2][j] * z + m[3][j];
                    centre[j] += value * .25f;
                    if (i == 0)
                        corner[j] = value;
                    else if (i == 2)
                        diagonal += (corner[j] - value) * (corner[j] - value);
                }
                colour[0] += float((v.Tint >> 16) & 255);
                colour[1] += float((v.Tint >> 8) & 255);
                colour[2] += float(v.Tint & 255);
                colour[3] += float(v.Tint >> 24);
            }
            if (!valid)
                continue;
            if (!(diagonal >= .015f * .015f && diagonal <= 400))
                continue;
            const float size = std::sqrt(std::sqrt(diagonal));
            centre[3] = std::clamp(size * 5, 1.f, 18.f);
            for (int i = 0; i < 4; ++i)
                colour[i] *= sample[i] / (4 * 255);
            colour[3] = std::clamp(colour[3] * size * 12, 0.f, 4.f);
            tracker.Observe(centre, colour);
        }
    }

    void ParticleLighting::Resolve(LightSet& lights)
    {
        // The sprites move and fade with the world, so their light does too.
        tracker.Resolve(time - std::exchange(resolved, time), lights);
    }
}
