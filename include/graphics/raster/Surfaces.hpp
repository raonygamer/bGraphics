#pragma once

#include <graphics/Export.hpp>

#include <array>
#include <filesystem>
#include <foundry/host/nv2a/Kelvin.hpp>
#include <foundry/host/render/Renderer.hpp>
#include <foundry/host/shader/nv2a/FragmentShaderTranslator.hpp>
#include <graphics/assets/MaterialLibrary.hpp>
#include <graphics/raster/Options.hpp>
#include <graphics/raster/ParticleLighting.hpp>
#include <graphics/scene/Camera.hpp>
#include <runner/package/Path.hpp>
#include <unordered_map>

namespace foundry::host::nv2a
{
    class GPUThread;
}

namespace graphics::scene
{
    struct Geometry;
    class Poses;
}

namespace graphics::raster
{
    /// Data captured before the first world list and consumed in GPU recording order.
    struct View
    {
        scene::Camera Camera;   ///< Projection without temporal sampling.
        Options Shading;        ///< Immutable settings for this frame.
        float Time;             ///< Level time in seconds.
        std::uint64_t Snapshot; ///< Scene ticket consumed before the first world draw.
    };

    /// Material programs drawing on the game's original geometry.
    class GRAPHICS_API Surfaces
    {
    public:
        /// @param recorder Command queue used by the GPU.
        /// @param source Title image mapped by the runner.
        /// @param textures Recorded texture identities.
        /// @param path Directory containing the compiled material programs.
        /// @param sets Unlit texture sets supplying material channels.
        Surfaces(foundry::host::render::Renderer& recorder, const bjit::guest::Machine& source, const foundry::host::nv2a::TextureCache& textures, const runner::package::Path& path, const assets::MaterialLibrary& sets);
        /// Releases shader handles after the final draw has been recorded.
        ~Surfaces();
        /// @param options Published material settings.
        /// @param worker Optional NV2A recorder, drained only on program lifetime changes.
        void Configure(const Options& options, foundry::host::nv2a::GPUThread* worker);
        /// @param view Camera data ahead of the draw list.
        /// @param level Geometry available to the ray pass.
        void Begin(View view, const scene::Geometry* level) noexcept;

        /// The traced reflection a replaced translucent or water draw receives.
        enum class Traced : std::uint8_t
        {
            None,  ///< The replacement shades its own reflection, or the draw is unchanged.
            Pane,  ///< Breakable glass, located by the pane geometry.
            Water, ///< Water whose wave normal the ray pass rebuilds, with haze visibility in scene alpha.
        };

        /// Which material channels the lighting pass can use for this draw.
        struct Receiver
        {
            bool Albedo = false; ///< Diffuse colour awaiting illumination.
            bool Mask = false;   ///< Authored environment strength written to scene alpha.
            bool Mapped = false; ///< Normal and roughness written to the pass material target.
        };

        /// @param key Original combiner and texture stages.
        /// @param draw Rigid or skinned draw after scene preparation.
        /// @return Whether a replacement mesh supplied a tangent map in the unused third stage.
        static bool HasModelMap(const foundry::host::shader::nv2a::FragmentShaderKey& key, const foundry::host::render::DrawCall& draw) noexcept;

        /// @param key Effective game fragment program.
        /// @param draw Depth-writing draw after material classification.
        /// @param sphere The model uses a spherical environment map.
        /// @param glossy The scenery uses the three-stage gloss program.
        /// @param cutout Foliage or static coverage geometry.
        /// @param base Fingerprint of the base texture, zero when no unlit set can apply.
        /// @return Channels supplied by the replacement material.
        Receiver ApplyReceiver(const foundry::host::shader::nv2a::FragmentShaderKey& key, foundry::host::render::DrawCall& draw, bool sphere, bool glossy, bool cutout, std::uint64_t base) noexcept;
        /// @param lights Shader slots at the first-person boundary.
        void Illuminate(LightSet& lights);
        /// @param registers State of the texture units and input streams.
        /// @param key Combiner configuration after texture binding.
        /// @param draw Command receiving the substituted program and constants.
        /// @param level Immutable source of celestial lighting.
        /// @param poses Live glass geometry handed to the tracing pass.
        /// @return The traced receiver this draw marks in the stencil.
        Traced Apply(const foundry::host::nv2a::Kelvin& registers, const foundry::host::shader::nv2a::FragmentShaderKey& key, foundry::host::render::DrawCall& draw, const scene::Geometry* level, scene::Poses& poses) noexcept;

    private:
        using Vector = scene::Camera::Vector; ///< One shader constant register.

        /// Matches the uniform block on the translated fragment binding.
        struct Parameters
        {
            Vector Lens;                 ///< Inverse projection and jittered centre.
            Vector Depth;                ///< Linear depth conversion and scene size.
            Vector Reflection;           ///< Intensity, steps, maximum reach and model shading reduction.
            Vector Fog;                  ///< Original horizon colour.
            std::array<Vector, 3> World; ///< View to world affine rows.
            Vector Waves;                ///< Time, amplitude, spatial scale and reflection strength.
            Vector Sun;                  ///< Light direction in view space.
            Vector Sunlight;             ///< Colour and intensity.
            Vector Smoke;                ///< Intersection range, opacity and original alpha reference.
            Vector Material;             ///< Relight, retain the environment map and preserve albedo alpha.
            Vector Channels;             ///< Whether texture slot two holds a material map for the material target.
        };

        /// The material target of the passes that draw with one depth target.
        struct MaterialTarget
        {
            foundry::host::render::TargetHandle Depth;  ///< Depth target of those passes.
            foundry::host::render::TargetHandle Target; ///< RGBA16: view normal, roughness and whether roughness is authored.
            foundry::host::render::Extent Size;         ///< Size of both targets.
            std::uint8_t Samples = 1;                   ///< Raster samples of both targets.
        };

        /// Gives the current pass's depth target a material target, from its next pass on.
        /// @param samples Raster samples of the draw.
        /// @return Whether the current pass already writes one.
        bool AttachMaterial(std::uint8_t samples) noexcept;
        /// @param hash Base texture fingerprint.
        /// @param image Material map of its unlit set.
        /// @return The uploaded map, created on first use.
        foundry::host::render::TextureHandle Upload(std::uint64_t hash, const foundry::host::nv2a::TextureImage& image);

        /// @param draw Command whose game fragment shader is to be replaced.
        /// @param replacement Loaded material program.
        void Bind(foundry::host::render::DrawCall& draw, foundry::host::render::ShaderHandle replacement) noexcept;

        const bjit::guest::Machine& machine;                                          ///< Owner of original texture memory.
        const foundry::host::nv2a::TextureCache& cache;                               ///< Content identities.
        std::unique_ptr<ParticleLighting> emitters;                                   ///< Only allocated while collecting local lights.
        runner::package::Path directory;                                              ///< Packaged material programs.
        foundry::host::render::Renderer& renderer;                                    ///< Shader owner.
        foundry::host::render::ShaderHandle foliage;                                  ///< Alpha-tested coverage material.
        foundry::host::render::ShaderHandle model;                                    ///< Opaque model material.
        foundry::host::render::ShaderHandle scenery;                                  ///< Baked and glossy world material.
        bool opaque = false;                                                          ///< This frame has a ray receiver and an active material override.
        foundry::host::render::ShaderHandle water;                                    ///< Water and wave replacement.
        foundry::host::render::ShaderHandle tint;                                     ///< Authored pane colour and opacity before tracing.
        foundry::host::render::ShaderHandle glass;                                    ///< Reflective window material.
        foundry::host::render::ShaderHandle particle;                                 ///< Depth-faded smoke.
        std::uint64_t frame = UINT64_MAX;                                             ///< Only active for the scene that supplied the camera.
        View active = {};                                                             ///< Current frame parameters.
        Parameters uniforms = {};                                                     ///< Copied with each modified draw.
        std::vector<std::uint32_t> streams;                                           ///< Physical streams drawn by the water pass this frame.
        const assets::MaterialLibrary& library;                                       ///< Unlit sets, read only.
        std::unordered_map<std::uint64_t, foundry::host::render::TextureHandle> maps; ///< Uploaded material maps by base fingerprint.
        std::array<MaterialTarget, 2> materials;                                      ///< Scene and late foreground depth targets.
        std::size_t replaced = 0;                                                     ///< Next material entry to give up when both are taken.
    };
}
