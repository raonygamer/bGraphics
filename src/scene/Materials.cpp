#include <graphics/assets/MaterialLibrary.hpp>
#include <graphics/raster/Surfaces.hpp>
#include <graphics/scene/Effects.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <foundry/host/nv2a/TextureFormat.hpp>

namespace graphics::scene
{
    namespace
    {
        constexpr std::uint8_t Mapped = 0x02;               ///< Normal and roughness in the pass material target.
        constexpr std::uint8_t ReflectionMask = 0x04;       ///< Environment strength available in the colour snapshot.
        constexpr std::uint8_t Pattern = ReflectionMask;    ///< Nonreflective static cutout. No environment mask on these draws.
        constexpr std::uint8_t Albedo = 0x08;               ///< Opaque colour awaiting traced illumination.
        constexpr std::uint8_t Grass = 0x10;                ///< Wind-driven clumps with no authored surface normals.
        constexpr std::uint8_t FirstPerson = 0x20;          ///< Visible pixels from the viewmodel list.
        constexpr std::uint8_t Transparent = 0x80;          ///< Exclude translucent depth from occlusion.
        constexpr std::uint8_t Reflective = 0x40;           ///< Environment-mapped surface.
        constexpr std::uint8_t Glossy = Reflective | Grass; ///< Rough environment map on a static surface. Grass never reflects.
        constexpr std::uint8_t Water = 0x01;                ///< With Transparent and Reflective: water rather than glass.
        /// Water: translucent depth, traced reflection, haze visibility in scene alpha.
        constexpr std::uint8_t WaterSurface = Transparent | Reflective | ReflectionMask | Water;
        constexpr std::uint32_t Linear = 0x2601; ///< Kelvin linear fog function.
        constexpr std::size_t FogLimit = 18;     ///< Xbox vertex program constant c18.z.

        /// @param fragment Resolved material program.
        /// @return Whether the draw uses the class 8 lightmapped environment combiner.
        /// @note Vratska's cobbles and plate floors use this program on a 36-byte stream.
        /// The last two combiners multiply the environment by vertex alpha, then texture zero alpha.
        bool IsGlossy(const foundry::host::shader::nv2a::FragmentShaderKey& fragment)
        {
            return fragment.StageProgram == 0x421 && fragment.CombinerControl == 0x11104 && fragment.FinalInputs0 == 0x130C0300 && fragment.FinalInputs1 == 0x2080 &&
                   fragment.ColorInputs[0] == 0xC820C940 && fragment.ColorInputs[1] == 0xCCD90000 && fragment.ColorInputs[2] == 0xCAD40000 && fragment.ColorInputs[3] == 0xCDD820CC;
        }

        /// @param fragment Resolved material program.
        /// @return Whether BLACK binds a spherical environment map at the second stage.
        bool SphereMap(const foundry::host::shader::nv2a::FragmentShaderKey& fragment)
        {
            return fragment.StageProgram == 0x21 && fragment.CombinerControl == 0x11102 && fragment.FinalInputs0 == 0x130C0300 && fragment.FinalInputs1 == 0x2080 && fragment.ColorInputs[0] == 0xC4C80000 && fragment.ColorInputs[1] == 0xC9D820CC;
        }

        /// @param state Current Kelvin method and vertex constant state.
        /// @param atmosphere Retained fog parameters for the next camera.
        void CaptureFog(const foundry::host::nv2a::Kelvin& state, raster::Environment& atmosphere)
        {
            using namespace foundry::host::nv2a::kelvin;
            if (!state.Value(SetFogEnable) || state.Value(SetFogMode) != Linear)
                return;
            const float slope = -state.FloatValue(SetFogParams + 4);
            const float offset = 2.f - state.FloatValue(SetFogParams);
            if (!(slope > 0) || !std::isfinite(slope) || !std::isfinite(offset))
                return;
            const float limit = state.GetConstants()[FogLimit][2];
            const auto colour = state.Value(SetFogColor);
            atmosphere.Fade = { slope, offset, limit > 0 ? std::clamp(slope * limit + offset, 0.f, 1.f) : 1.f, 0 };
            atmosphere.Colour = { float(colour & 255) / 255.f, float((colour >> 8) & 255) / 255.f, float((colour >> 16) & 255) / 255.f, 0 };
        }
    }

    std::shared_ptr<const Opacity> Effects::Coverage(const foundry::host::nv2a::Kelvin& registers) noexcept
    {
        using namespace foundry::host::nv2a;
        const auto address = registers.Value(kelvin::SetVertexDataArrayOffset) & 0x0fffffffu;
        if (recordedLevel && recordedLevel->Casters && recordedLevel->Casters->Contains(address))
            return {};
        if (recordedLevel)
            for (const auto& unit : recordedLevel->Units)
                if (unit && std::ranges::find(unit->MaskedStreams, address) != unit->MaskedStreams.end())
                    return {};
        const auto stage = TextureStageState::Capture(registers, 0);
        const auto hash = host.GPU->GetTextureCache().FindFingerprint(stage);
        if (!hash)
            return {};
        auto* slot = &opacity[*hash % opacity.size()];
        for (auto& entry : opacity)
        {
            if (const auto image = entry.lock())
            {
                if (image->Hash == *hash && image->Format == stage.Format)
                    return image;
            }
            else
                slot = &entry;
        }
        const auto encoding = (stage.Format >> 8) & 255;
        const unsigned w = 1u << ((stage.Format >> 20) & 15), h = 1u << ((stage.Format >> 24) & 15);
        const auto format = GetTextureFormatInfo(encoding);
        if (!format || w > 1024 || h > 1024 || stage.GetType() != foundry::host::render::TextureType::Texture2D || (encoding != 0xc && encoding != 0xe && encoding != 0xf))
            return {};
        try
        {
            std::vector<std::byte> bytes(LevelBytes(*format, w, h, 1));
            if (!host.Runner.Machine->ReadMemory(stage.Address, bytes))
                return {};
            std::vector<std::uint32_t> pixels;
            DecodeLevel(*format, bytes, w, h, 1, 0, {}, pixels);
            if (pixels.size() != w * h)
                return {};
            auto result = std::make_shared<Opacity>();
            result->Hash = *hash;
            result->Format = stage.Format;
            result->Width = w;
            result->Height = h;
            result->Pixels.resize((pixels.size() + 3) & ~std::size_t(3));
            std::ranges::transform(pixels, result->Pixels.begin(), [](auto pixel)
            {
                return std::byte(pixel >> 24);
            });
            *slot = result;
            return result;
        }
        catch (const std::bad_alloc&)
        {
            return {};
        }
    }

    std::shared_ptr<const DiffuseMip> Effects::BaseColour(const foundry::host::nv2a::Kelvin& registers) noexcept
    {
        using namespace foundry::host::nv2a;
        const auto stage = TextureStageState::Capture(registers, 0);
        const auto hash = host.GPU->GetTextureCache().FindFingerprint(stage);
        if (!hash || stage.GetType() != foundry::host::render::TextureType::Texture2D)
            return {};
        auto& set = colours[*hash % colours.size()];
        for (auto& entry : set)
            if (entry && entry->Hash == *hash && entry->Format == stage.Format)
                return entry->Pixels.empty() ? nullptr : entry;

        // Read at most once per material, while the submitted address still
        // refers to this draw. Never copy a texture back from the renderer.
        try
        {
            auto result = std::make_shared<DiffuseMip>();
            result->Hash = *hash;
            result->Format = stage.Format;
            const unsigned width = 1u << ((stage.Format >> 20) & 15), height = 1u << ((stage.Format >> 24) & 15);
            const auto format = GetTextureFormatInfo((stage.Format >> 8) & 255);
            std::vector<std::uint32_t> palette;
            if (format && format->Encoding == TexelEncoding::I8)
            {
                // The register holds an aligned offset, with the log reduction from 256 entries in its low bits.
                palette.resize(256u >> ((stage.Palette >> 2) & 3));
                if (!host.Runner.Machine->ReadMemory(MemoryWatch::PhysicalWindow + (stage.Palette & ~0x3Fu), std::as_writable_bytes(std::span(palette))))
                    palette.clear();
            }
            if (!result->Read(*host.Runner.Machine, stage.Address, width, height, 4096, palette, colourBytes))
                result->Pixels.clear();
            std::rotate(set.begin(), set.begin() + 1, set.end());
            set.back() = result;
            return result->Pixels.empty() ? nullptr : result;
        }
        catch (const std::bad_alloc&)
        {
            return {};
        }
    }

    void Effects::SceneDraw(const foundry::host::nv2a::Kelvin& registers, const foundry::host::shader::nv2a::FragmentShaderKey& fragment, foundry::host::render::DrawCall& call) noexcept
    {
        using namespace foundry::host::render;
        auto& state = call.State;
        if (diagnosticFrame == host.Renderer->GetFrameIndex())
        {
            call.Pipeline.Blend.WriteMask = 0;
            call.Fallback.Blend.WriteMask = 0;
            return;
        }
        if (!state.DepthTest)
            return;
        const auto replaced = !foreground && call.Pipeline.Blend.Enable ? surfaces->Apply(registers, fragment, call, recordedLevel.get(), poses) : raster::Surfaces::Traced::None;
        if (replaced == raster::Surfaces::Traced::Pane)
        {
            // Keep the albedo bit. The transmitted surface still needs its own
            // lighting before the reflection is composited at the pane depth.
            state.Stencil = { .Enable = true, .Pass = StencilOperation::Replace, .Reference = Transparent | Reflective, .WriteMask = Transparent | Reflective | FirstPerson | Grass | ReflectionMask };
            atmosphere.Reflective = true;
            atmosphere.Classified = true;
            return;
        }
        if (replaced == raster::Surfaces::Traced::Water && !state.Stencil.Enable && call.Pipeline.DepthFormat == Format::Depth24Stencil8)
        {
            // Water takes no diffuse light. Its haze visibility in scene alpha
            // weights the traced reflection.
            state.Stencil = { .Enable = true, .Pass = StencilOperation::Replace, .Reference = WaterSurface, .WriteMask = WaterSurface | FirstPerson | Grass | Albedo };
            atmosphere.Reflective = true;
            atmosphere.Classified = true;
            return;
        }
        if (!call.Count || !state.DepthWrite)
            return;
        const bool motion = motionRequested.load(std::memory_order_relaxed);
        const bool materials = classify.load(std::memory_order_relaxed);
        const bool actors = actorsRequested.load(std::memory_order_relaxed);
        const auto stride = call.Pipeline.Bindings[0].Stride;
        const bool cutout = fragment.AlphaTest && (stride == sizeof(Skin::Blade) || stride == sizeof(Canopy::Vertex));
        // Reflection rays, and the visibility rays of first-person receivers,
        // intersect the first-person model. A replacement layout no longer
        // addresses the title's diffuse mip. Keep its geometry for visibility
        // and use the untextured hit colour in that case.
        const bool viewmodel = foreground && viewmodelRequested.load(std::memory_order_relaxed);
        const bool held = motion || viewmodel;
        const bool paint = actors && (!foreground || viewmodel) && !cutout && colourRequested.load(std::memory_order_relaxed) && !raster::Surfaces::HasModelMap(fragment, call) &&
                           (stride == sizeof(Skin::Vertex) || (stride == sizeof(Skin::Item) && (!recordedLevel || !recordedLevel->Casters || !recordedLevel->Casters->Contains(registers.Value(foundry::host::nv2a::kelvin::SetVertexDataArrayOffset) & 0x0fffffffu))));
        const bool animated = (motion || actors) && poses.Capture(host.Renderer->GetFrameIndex(), registers, call, foreground, held, actors && !foreground && cutout ? Coverage(registers) : nullptr, fragment.AlphaInputs[0] == 0xD8D41010, paint ? BaseColour(registers) : nullptr);
        if (!actors && !motion && !materials)
            return;
        if (materials && !foreground)
            CaptureFog(registers, atmosphere);
        if (state.Stencil.Enable || call.Pipeline.DepthFormat != Format::Depth24Stencil8)
            return;
        std::uint8_t reference = 0;
        bool layered = false;
        const bool glossy = stride == 36 && IsGlossy(fragment);
        const bool sphere = SphereMap(fragment);
        if (call.Pipeline.Blend.Enable && !foreground && !fragment.AlphaTest && !fragment.AlphaKill)
        {
            const auto address = registers.Value(foundry::host::nv2a::kelvin::SetVertexDataArrayOffset) & 0x0fffffffu;
            if (recordedLevel)
                for (const auto& unit : recordedLevel->Units)
                    if (unit && std::ranges::find(unit->LayeredStreams, address) != unit->LayeredStreams.end())
                        layered = true;
        }
        if (!layered && !(actors && cutout) && (call.Pipeline.Blend.Enable || fragment.AlphaTest || fragment.AlphaKill))
            reference = Transparent;
        else if (materials && (sphere || std::ranges::find(fragment.Textures, foundry::host::shader::nv2a::TextureKind::Cube) != fragment.Textures.end()))
            reference = Reflective;
        if (actors && !failed.load(std::memory_order_relaxed) && !(deferred && deferredFailed.load(std::memory_order_relaxed)))
        {
            // A luminous surface supplies its own radiance. Keep the title's
            // emitting texels but exclude them from diffuse lighting and AO.
            // The housing is a separate stream and remains a shadow caster.
            bool emitter = false;
            if (stride == 24 && !foreground && recordedLevel)
            {
                const auto stream = registers.Value(foundry::host::nv2a::kelvin::SetVertexDataArrayOffset) & 0x0fffffffu;
                for (const auto& unit : recordedLevel->Units)
                {
                    if (!unit)
                        continue;
                    emitter = std::ranges::binary_search(unit->Emissive, stream);
                    if (!emitter && !unit->Panels.empty() && call.Vertices[0].size() >= sizeof(Fixture::Point))
                    {
                        // A wall panel can share its buffer and material with
                        // ordinary tiles. The renderer starts at the lowest
                        // vertex index of the current draw.
                        Fixture::Point first;
                        std::memcpy(first.data(), call.Vertices[0].data(), sizeof(first));
                        emitter = std::ranges::binary_search(unit->Panels, Fixture::PanelKey{ stream, first });
                    }
                    if (emitter)
                        break;
                }
            }
            if (emitter)
                reference = Transparent;
            std::uint64_t base = 0;
            if (!emitter && library.HasMaterials())
                base = host.GPU->GetTextureCache().FindFingerprint(foundry::host::nv2a::TextureStageState::Capture(registers, 0)).value_or(0);
            const auto receiver = emitter ? raster::Surfaces::Receiver{} : surfaces->ApplyReceiver(fragment, call, sphere, glossy, cutout, base);
            if (!state.DepthWrite)
                return;
            if (receiver.Albedo)
                reference = (reference & ~Transparent) | Albedo;
            if (receiver.Mapped)
                reference |= Mapped;
            if (receiver.Mask)
            {
                // Unhandled scenery retains the game's material. Never trace
                // the whole polygon at full coverage when its mask is missing.
                if (glossy)
                    reference = (reference & ~Transparent) | Glossy;
                else if (!sphere && materials)
                    reference |= Reflective;
                reference |= ReflectionMask;
            }
        }
        if (foreground)
            reference |= FirstPerson;
        else if (actors && animated && cutout && stride == sizeof(Skin::Blade))
            reference |= Grass;
        else if (actors && cutout && !animated && stride == sizeof(Canopy::Vertex) && !(reference & Reflective))
            reference |= Pattern;
        state.Stencil = { .Enable = true, .Pass = StencilOperation::Replace, .Reference = reference, .WriteMask = static_cast<std::uint8_t>(Transparent | Reflective | FirstPerson | (actors ? Grass | Albedo | ReflectionMask | Mapped : 0)) };
        atmosphere.Reflective |= (reference & Reflective) != 0;
        atmosphere.Classified = true;
    }
}
