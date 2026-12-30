#include <algorithm>
#include <cstring>
#include <foundry/Logger.hpp>
#include <foundry/host/nv2a/GPUThread.hpp>
#include <graphics/gpu/Programs.hpp>
#include <graphics/raster/Lighting.hpp>
#include <graphics/raster/Surfaces.hpp>
#include <graphics/scene/Poses.hpp>
#include <span>

namespace graphics::raster
{
    using namespace foundry::host::render;

    namespace
    {
        using Key = foundry::host::shader::nv2a::FragmentShaderKey; ///< Effective register combiner.
        using foundry::host::shader::nv2a::TextureKind;

        /// @param key Bound fragment program.
        /// @param stride Vertex stream stride.
        /// @return Whether the draw modulates a particle quad by its per-vertex tint.
        /// @note Treneska's smoke sprites have a four-component position, colour and UV in 28 bytes. Additive emitters use a different blend.
        bool Sprite(const Key& key, std::uint32_t stride)
        {
            return stride == 28 && key.FinalInputs0 == 0xC && key.FinalInputs1 == 0x1C80 && key.ColorInputs[0] == 0xC8C40000 && key.AlphaInputs[0] == 0xD8D41010 && key.AlphaTest && key.AlphaFunction == 4;
        }

        /// @param key Bound fragment program.
        /// @param stride Vertex stream stride.
        /// @return Whether the pane uses the sphere-map combiner and vertex opacity.
        /// @note Treneska and Spetriniv use texture + diffuse times inverse texture, with no per-texel alpha.
        bool Pane(const Key& key, std::uint32_t stride)
        {
            return stride == 24 && key.FinalInputs0 == 0x200C0300 && key.FinalInputs1 == 0x1C80 && key.ColorInputs[0] == 0x0820C428 && key.AlphaInputs[0] == 0xD4301010 && (!key.AlphaTest || key.AlphaFunction == 6);
        }

        /// @param image Attachment for a read-only sample.
        /// @param group Reuse the same resolved image until the material group changes.
        /// @return Feedback binding for unfiltered colour or depth reads.
        TextureBinding Snapshot(TargetHandle image, std::uint8_t group)
        {
            return { .Target = image, .Sampler = { .Minify = Filter::Nearest, .Magnify = Filter::Nearest }, .Snapshot = group };
        }
    }

    Surfaces::Surfaces(foundry::host::render::Renderer& recorder, const bjit::guest::Machine& source, const foundry::host::nv2a::TextureCache& textures, const runner::package::Path& path, const assets::MaterialLibrary& sets) :
        machine(source),
        cache(textures),
        directory(path),
        renderer(recorder),
        library(sets)
    {
    }

    bool Surfaces::AttachMaterial(std::uint8_t samples) noexcept
    {
        const auto* pass = renderer.GetCurrentPass();
        if (!pass || !pass->Color || !pass->Depth)
            return false;
        const auto release = [this](MaterialTarget& entry)
        {
            if (!entry.Target)
                return;
            renderer.SetMaterialTarget(entry.Depth, {});
            renderer.DestroyTarget(entry.Target);
            entry = {};
        };
        auto* slot = &materials[replaced];
        for (auto& entry : materials)
        {
            if (entry.Depth == pass->Depth)
            {
                if (entry.Size == pass->Size && entry.Samples == samples)
                    return pass->Material == entry.Target;
                slot = &entry;
                break;
            }
            if (!entry.Target)
                slot = &entry;
        }
        if (slot == &materials[replaced])
            replaced = (replaced + 1) % materials.size();
        release(*slot);
        try
        {
            // Takes effect when the next pass with this depth target begins.
            *slot = { pass->Depth, renderer.CreateTarget({ .Size = pass->Size, .PixelFormat = Format::RGBA16, .Samples = samples }), pass->Size, samples };
            renderer.SetMaterialTarget(slot->Depth, slot->Target);
        }
        catch (const std::exception& error)
        {
            foundry::Logger::Warn("raster: no material target, {}", error.what());
        }
        return false;
    }

    TextureHandle Surfaces::Upload(std::uint64_t hash, const foundry::host::nv2a::TextureImage& image)
    {
        if (const auto found = maps.find(hash); found != maps.end())
            return found->second;
        const auto handle = renderer.CreateTexture({ .Size = image.Size, .Levels = image.Levels });
        std::size_t offset = 0;
        for (std::uint32_t level = 0; level < image.Levels; ++level)
        {
            const auto width = std::max(image.Size.Width >> level, 1u), height = std::max(image.Size.Height >> level, 1u);
            const auto count = std::size_t(width) * height;
            if (offset + count > image.Pixels.size())
                break;
            renderer.UpdateTexture(handle, level, 0, std::as_bytes(std::span(image.Pixels).subspan(offset, count)), width * 4);
            offset += count;
        }
        maps.emplace(hash, handle);
        return handle;
    }

    void Surfaces::Configure(const Options& options, foundry::host::nv2a::GPUThread* worker)
    {
        const bool reflective = options.Enhanced && options.Reflections > 0;
        const bool models = options.Relight || options.TraceReflections;
        const bool world = options.Unbaked || options.TraceReflections;
        if (options.Relight == bool(foliage) && models == bool(model) && world == bool(scenery) && options.CollectLights() == bool(emitters) && options.ReplacesWater() == bool(water) && options.TracePanes == bool(tint) && reflective == bool(glass) && options.SoftParticles() == bool(particle))
            return;
        // Handles and draw commands share the NV2A recorder. Join its outstanding batch before
        // switching programs. The backend retires the old objects after their completion fences.
        if (worker)
            worker->Finish();
        if (options.CollectLights() && !emitters)
            emitters = std::make_unique<ParticleLighting>(machine, cache);
        else if (!options.CollectLights())
            emitters.reset();
        const auto select = [&](bool wanted, ShaderHandle& program, const char* name)
        {
            if (wanted == bool(program))
                return;
            if (!wanted)
            {
                renderer.DestroyShader(program);
                program = {};
                return;
            }
            try
            {
                program = renderer.CreateShader(ShaderStage::Fragment, gpu::ReadShader(directory / name));
            }
            catch (const std::exception& error)
            {
                foundry::Logger::Warn("raster: {} unavailable, {}", name, error.what());
            }
        };
        select(options.Relight, foliage, "Cutout.spv");
        select(models, model, "Model.spv");
        select(world, scenery, "Scenery.spv");
        select(options.ReplacesWater(), water, "Water.spv");
        select(options.TracePanes, tint, "Tint.spv");
        select(reflective, glass, "Pane.spv");
        select(options.SoftParticles(), particle, "Particle.spv");
    }

    Surfaces::~Surfaces()
    {
        renderer.DestroyShader(foliage);
        renderer.DestroyShader(model);
        renderer.DestroyShader(scenery);
        renderer.DestroyShader(particle);
        renderer.DestroyShader(tint);
        renderer.DestroyShader(glass);
        renderer.DestroyShader(water);
        for (auto& entry : materials)
            if (entry.Target)
            {
                renderer.SetMaterialTarget(entry.Depth, {});
                renderer.DestroyTarget(entry.Target);
            }
        for (const auto& [hash, map] : maps)
            renderer.DestroyTexture(map);
    }

    void Surfaces::Begin(View view, const scene::Geometry* level) noexcept
    {
        frame = renderer.GetFrameIndex();
        active = view;
        opaque = (view.Shading.Relight || view.Shading.TraceReflections) && level;
        if (emitters)
            emitters->Begin(frame, view.Time);
        streams.clear();
        const auto& settings = view.Shading;
        uniforms.Reflection = { settings.Reflections, settings.March, settings.Reach, 0 };
        uniforms.Waves = { view.Time * settings.Speed, settings.Waves, settings.Scale, settings.Water };
        uniforms.Smoke = { settings.Fade, settings.Opacity, 0, float(settings.TraceMedium) };
        for (int row = 0; row < 3; ++row)
            for (int i = 0; i < 4; ++i)
                uniforms.World[row][i] = view.Camera.ViewToWorld[i][row];
    }

    bool Surfaces::HasModelMap(const Key& key, const DrawCall& draw) noexcept
    {
        const auto stride = draw.Pipeline.Bindings[0].Stride;
        return (stride == 24 || stride == 36) && key.Textures[2] == TextureKind::None && draw.Textures[2].Texture;
    }

    Surfaces::Receiver Surfaces::ApplyReceiver(const Key& key, DrawCall& draw, bool sphere, bool glossy, bool cutout, std::uint64_t base) noexcept
    {
        if (foundry::host::shader::nv2a::UsesMaterials(key) || key.Textures[0] != TextureKind::Normalized2D)
            return {};
        using Constants = foundry::host::shader::nv2a::FragmentConstants;
        if (draw.FragmentUniforms.Bytes.size() != sizeof(Constants))
            return {};
        const auto* bytes = draw.FragmentUniforms.Bytes.data();
        const auto stride = draw.Pipeline.Bindings[0].Stride;
        const auto& blend = draw.Pipeline.Blend;
        const bool plain = key.StageProgram == 1 && key.CombinerControl == 0x11101 && key.FinalInputs0 == 0x130C0300 && key.FinalInputs1 == 0x1C80 && key.ColorInputs[0] == 0xC8C40000 && key.AlphaInputs[0] == 0xD8301010;
        // Source-over grime colours an existing receiver. Its transparent
        // border can cover several metres of sloping terrain. Keep the
        // underlying depth and material even where the decal is visible.
        const bool decal = plain && stride == 24 && !key.AlphaKill && !key.AlphaTest && blend.Enable && blend.ColorOperation == BlendOperation::Add &&
                           blend.SourceColor == BlendFactor::SourceAlpha && blend.DestinationColor == BlendFactor::InverseSourceAlpha;
        if (decal)
            draw.State.DepthWrite = false;
        if (!opaque || frame != renderer.GetFrameIndex())
            return {};
        const auto& settings = active.Shading;
        if (cutout)
        {
            // These depth-writing cards blend their edges over the unlit world.
            // Keep both sides of that blend in the same colour space.
            if (!settings.Relight || !foliage || !blend.Enable || blend.SourceColor != BlendFactor::SourceAlpha || blend.DestinationColor != BlendFactor::InverseSourceAlpha ||
                key.StageProgram != 1 || key.CombinerControl != 0x11101 || key.ColorInputs[0] != 0xC8C40000 || key.FinalInputs0 != 0x130C0300 || key.FinalInputs1 != 0x1C80)
                return {};
            const bool modulated = key.AlphaInputs[0] == 0xD8D41010;
            if ((!modulated && key.AlphaInputs[0] != 0xD8301010) || (key.AlphaFunction != 4 && key.AlphaFunction != 6) || key.AlphaKill > 1)
                return {};
            std::memcpy(&uniforms.Fog, bytes + offsetof(Constants, FogColor), sizeof(Vector));
            std::memcpy(&uniforms.Smoke[2], bytes + offsetof(Constants, AlphaReference), sizeof(float));
            uniforms.Material = { float(modulated), float(key.AlphaFunction == 4), float(key.AlphaKill), 0 };
            Bind(draw, foliage);
            return { true, false };
        }
        if (key.AlphaKill || key.AlphaTest)
            return {};
        const bool atlas = glossy || (stride == 28 && key.StageProgram == 0x21 && key.CombinerControl == 0x11102 && key.FinalInputs0 == 0x130C0300 && key.FinalInputs1 == 0x2080 && key.ColorInputs[0] == 0xC820C940 && key.ColorInputs[1] == 0xCCD90000);
        if (!atlas && (!(sphere || plain) || (stride != 24 && stride != 36)))
            return {};
        const bool relight = atlas ? settings.Unbaked : settings.Relight;
        // The rigid version of a model may have no original environment
        // stage. Its prepared colour map still carries specular coverage.
        const bool prepared = !atlas && HasModelMap(key, draw);
        const bool mapped = sphere || glossy;
        const auto replacement = atlas ? scenery : model;
        // BLACK writes RGB only on these opaque draws. Reuse the spare
        // alpha channel in the existing scene snapshot for specular coverage.
        const bool mask = (mapped || prepared) && settings.TraceReflections && blend.WriteMask == 7 && (draw.Pipeline.ColorFormat == Format::BGRA8 || draw.Pipeline.ColorFormat == Format::RGBA16);
        if (glossy && settings.TraceReflections && !mask)
            return {};
        if (blend.Enable)
        {
            // Class 2 grime blends both albedos. Class 8's final combiner
            // (0x2080) supplies constant one, even on source-over draws.
            const bool grime = decal && settings.Relight;
            const bool opaqueGloss = glossy && mask && blend.ColorOperation == BlendOperation::Add;
            if ((!grime && !opaqueGloss) || blend.SourceColor != BlendFactor::SourceAlpha || blend.DestinationColor != BlendFactor::InverseSourceAlpha)
                return {};
        }
        if (!replacement || (!relight && !mask && !(mapped && settings.ReplaceMaps)))
            return {};
        if (((atlas || sphere) && key.Textures[1] != TextureKind::Normalized2D) || (glossy && key.Textures[2] != TextureKind::Normalized2D))
            return {};
        if (mask)
        {
            // Preserve opaque RGB when replacing constant one with the mask.
            draw.Pipeline.Blend.Enable = false;
            draw.Pipeline.Blend.WriteMask |= 8;
            if (draw.Fallback.FragmentShader)
                draw.Fallback.Blend = draw.Pipeline.Blend;
        }
        std::memcpy(&uniforms.Fog, bytes + offsetof(Constants, FogColor), sizeof(Vector));
        // An unlit set replaces the colour while relit and may add material channels.
        // A prepare observer can pair a replacement mesh with its own
        // tangent map in an unused stage. The original texture hash refers
        // to a different UV layout, so never pair it with the replacement.
        const auto* set = relight && !atlas && !prepared && base ? library.Find(base) : nullptr;
        bool channels = false;
        if (prepared && AttachMaterial(draw.Pipeline.Samples))
        {
            draw.Pipeline.MaterialWriteMask = 0xF;
            channels = true;
        }
        else if (set && set->Channels && AttachMaterial(draw.Pipeline.Samples))
        {
            try
            {
                draw.Textures[2] = { .Texture = Upload(base, *set->Channels), .Sampler = draw.Textures[0].Sampler };
                // The title's program in the fallback writes no material output.
                draw.Pipeline.MaterialWriteMask = 0xF;
                channels = true;
            }
            catch (const std::exception& error)
            {
                foundry::Logger::Warn("raster: material map unavailable, {}", error.what());
            }
        }
        uniforms.Channels = { float(channels), float(prepared), 0, 0 };
        // Only sphere-mapped models carry painted illumination in their
        // base colour and reflection mask. Atlas and plain draws share this block.
        // An unlit set has none left to reduce.
        uniforms.Reflection[3] = sphere && relight && !set && !prepared ? settings.BakedReduction : 0;
        uniforms.Material = { float(relight), float(mapped && !settings.ReplaceMaps), float(plain), float(mask) };
        Bind(draw, replacement);
        return { relight, mask, channels };
    }

    void Surfaces::Illuminate(LightSet& lights)
    {
        if (emitters && frame == renderer.GetFrameIndex())
            emitters->Resolve(lights);
    }

    Surfaces::Traced Surfaces::Apply(const foundry::host::nv2a::Kelvin& registers, const Key& key, DrawCall& draw, const scene::Geometry* level, scene::Poses& poses) noexcept
    {
        using namespace foundry::host::nv2a::kelvin;
        const auto& p = draw.Pipeline;
        if (frame != renderer.GetFrameIndex() || !p.Blend.Enable || key.StageProgram != 1 || key.CombinerControl != 0x11101 || key.Materials[0] || key.AlphaKill || p.BindingCount != 1)
            return Traced::None;
        const auto& settings = active.Shading;
        const auto stride = p.Bindings[0].Stride;
        const auto src = p.Blend.SourceColor;
        const auto dst = p.Blend.DestinationColor;
        if (emitters && !draw.State.DepthWrite && src == BlendFactor::SourceAlpha && dst == BlendFactor::One && key.Textures[0] == TextureKind::Normalized2D && Sprite(key, stride))
        {
            emitters->Capture(active.Camera, registers, draw);
            return Traced::None;
        }
        ShaderHandle replacement;
        if (!draw.State.DepthWrite && src == BlendFactor::SourceAlpha && dst == BlendFactor::InverseSourceAlpha && key.Textures[0] == TextureKind::Normalized2D)
        {
            if (settings.SoftParticles() && Sprite(key, stride))
                replacement = particle;
            else if (Pane(key, stride))
            {
                if (opaque && tint && settings.TracePanes && !draw.State.Stencil.Enable && p.DepthFormat == Format::Depth24Stencil8)
                    replacement = tint;
                else if (settings.Enhanced && settings.Reflections > 0)
                    replacement = glass;
            }
        }
        else if (water && settings.ReplacesWater() && draw.State.DepthWrite && stride == 24 && p.PrimitiveTopology == Topology::TriangleStrip && key.ColorInputs[0] == 0xC8200000 && key.FinalInputs1 == 0x1880)
        {
            // The basic_water pass projects the scene through a position-only stream.
            if (p.AttributeCount == 1 && key.Textures[0] == TextureKind::Texel2D && key.FinalInputs0 == 0x130C0300 && src == BlendFactor::One && dst == BlendFactor::Zero)
                replacement = water;
            // Traced water drops the overlay of every strip. The raster water keeps the
            // look it has always had, with only the last strip's overlay dropped.
            else if (!streams.empty() && (settings.TraceWater ? std::ranges::find(streams, registers.Value(SetVertexDataArrayOffset)) != streams.end() : registers.Value(SetVertexDataArrayOffset) == streams.back()) && src == BlendFactor::InverseSourceAlpha && dst == BlendFactor::SourceAlpha && key.FinalInputs0 == 0x13000300 && ((registers.Value(SetTextureFormat) >> 8) & 0xFFFFF) == 0x6610B)
            {
                // The repeated strip modulates the same pixels with the original 64 by 64 paletted waves.
                draw.Count = 0;
                return Traced::None;
            }
        }
        if (!replacement)
            return Traced::None;
        const auto* pass = renderer.GetCurrentPass();
        const auto& viewport = draw.State.Viewport;
        if (!pass || !pass->Color || !pass->Depth || !pass->BackBuffer || viewport.X || viewport.Y || viewport.Width != pass->Size.Width || viewport.Height != pass->Size.Height)
            return Traced::None;
        using Constants = foundry::host::shader::nv2a::FragmentConstants;
        if (draw.FragmentUniforms.Bytes.size() != sizeof(Constants))
            return Traced::None;
        const auto* bytes = draw.FragmentUniforms.Bytes.data();
        std::memcpy(&uniforms.Fog, bytes + offsetof(Constants, FogColor), sizeof(Vector));
        std::memcpy(&uniforms.Smoke[2], bytes + offsetof(Constants, AlphaReference), sizeof(float));
        const auto& camera = active.Camera;
        const auto& lens = camera.Projection;
        uniforms.Lens = { 1 / lens[0], 1 / lens[1], lens[2] + 2 * pass->Sample.X / viewport.Width, lens[3] - 2 * pass->Sample.Y / viewport.Height };
        uniforms.Depth = { camera.Depth[1], camera.Depth[0], float(viewport.Width), float(viewport.Height) };
        if (replacement == water)
        {
            if (streams.empty())
            {
                Lighting source(camera, settings, {}, viewport.Width, viewport.Height);
                source.Illuminate(camera, settings, level);
                uniforms.Sun = source.Light;
                uniforms.Sunlight = source.Colour;
            }
            streams.push_back(registers.Value(SetVertexDataArrayOffset));
            // The ray pass adds the reflection. The draw returns the light from below and its haze visibility.
            uniforms.Material = { float(settings.TraceWater), 0, 0, 0 };
            // Its alpha carries the haze visibility that the reflection blends by.
            if (settings.TraceWater)
            {
                draw.Pipeline.Blend.WriteMask |= 8;
                if (draw.Fallback.FragmentShader)
                    draw.Fallback.Blend = draw.Pipeline.Blend;
            }
        }
        const bool reflects = replacement == glass || (replacement == water && settings.Water > 0 && !settings.TraceWater);
        if (reflects)
            draw.Textures[2] = Snapshot(pass->Color, replacement == water ? 1 : 2);
        if (reflects || (replacement == particle && settings.Fade > 0))
            draw.Textures[3] = Snapshot(pass->Depth, replacement == water ? 1 : 2);
        if (replacement == tint)
        {
            if (!poses.CapturePanes(frame, draw))
                return Traced::None;
            if (!key.AlphaTest)
                uniforms.Smoke[2] = 0;
            // Premultiplied transmittance times the scene plus its clear fraction.
            draw.Pipeline.Blend.SourceColor = BlendFactor::DestinationColor;
            if (draw.Fallback.FragmentShader)
                draw.Fallback.Blend.SourceColor = BlendFactor::DestinationColor;
        }
        Bind(draw, replacement);
        if (replacement == tint)
            return Traced::Pane;
        return replacement == water && settings.TraceWater ? Traced::Water : Traced::None;
    }

    void Surfaces::Bind(DrawCall& draw, ShaderHandle replacement) noexcept
    {
        draw.Pipeline.FragmentShader = replacement;
        draw.FragmentUniforms = { std::as_bytes(std::span(&uniforms, 1)), 0 };
        if (draw.Fallback.FragmentShader)
        {
            draw.Fallback.FragmentShader = replacement;
            draw.FallbackFragmentData = {};
        }
    }
}
