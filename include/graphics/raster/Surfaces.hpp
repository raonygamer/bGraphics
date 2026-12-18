#pragma once
#include <filesystem>
#include <graphics/raster/Options.hpp>
#include <graphics/raster/ParticleLighting.hpp>
#include <graphics/scene/Camera.hpp>
#include <runner/nv2a/Kelvin.hpp>
#include <runner/render/Renderer.hpp>
#include <runner/shader/nv2a/FragmentShaderTranslator.hpp>

namespace runner::nv2a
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
    class Surfaces
    {
    public:
        /// @param recorder Command queue used by the GPU.
        /// @param source Title image mapped by the runner.
        /// @param textures Recorded texture identities.
        /// @param path Directory containing the compiled material programs.
        Surfaces(runner::render::Renderer& recorder, const bjit::guest::Machine& source, const runner::nv2a::TextureCache& textures, const std::filesystem::path& path);
        /// Releases shader handles after the final draw has been recorded.
        ~Surfaces();
        /// @param options Published material settings.
        /// @param worker Optional NV2A recorder, drained only on program lifetime changes.
        void Configure(const Options& options, runner::nv2a::GPUThread* worker);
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
        };

        /// @param key Effective game fragment program.
        /// @param draw Depth-writing draw after material classification.
        /// @param sphere The model uses a spherical environment map.
        /// @param glossy The scenery uses the three-stage gloss program.
        /// @param cutout Foliage or static coverage geometry.
        /// @return Channels supplied by the replacement material.
        Receiver ApplyReceiver(const runner::shader::nv2a::FragmentShaderKey& key, runner::render::DrawCall& draw, bool sphere, bool glossy, bool cutout) noexcept;
        /// @param lights Shader slots at the first-person boundary.
        void Illuminate(LightSet& lights);
        /// @param registers State of the texture units and input streams.
        /// @param key Combiner configuration after texture binding.
        /// @param draw Command receiving the substituted program and constants.
        /// @param level Immutable source of celestial lighting.
        /// @param poses Live glass geometry handed to the tracing pass.
        /// @return The traced receiver this draw marks in the stencil.
        Traced Apply(const runner::nv2a::Kelvin& registers, const runner::shader::nv2a::FragmentShaderKey& key, runner::render::DrawCall& draw, const scene::Geometry* level, scene::Poses& poses) noexcept;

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
        };

        /// @param draw Command whose game fragment shader is to be replaced.
        /// @param replacement Loaded material program.
        void Bind(runner::render::DrawCall& draw, runner::render::ShaderHandle replacement) noexcept;

        const bjit::guest::Machine& machine;        ///< Owner of original texture memory.
        const runner::nv2a::TextureCache& cache;    ///< Content identities.
        std::unique_ptr<ParticleLighting> emitters; ///< Only allocated while collecting local lights.
        std::filesystem::path directory;            ///< Packaged material programs.
        runner::render::Renderer& renderer;         ///< Shader owner.
        runner::render::ShaderHandle foliage;       ///< Alpha-tested coverage material.
        runner::render::ShaderHandle model;         ///< Opaque model material.
        runner::render::ShaderHandle scenery;       ///< Baked and glossy world material.
        bool opaque = false;                        ///< This frame has a ray receiver and an active material override.
        runner::render::ShaderHandle water;         ///< Water and wave replacement.
        runner::render::ShaderHandle tint;          ///< Authored pane colour and opacity before tracing.
        runner::render::ShaderHandle glass;         ///< Reflective window material.
        runner::render::ShaderHandle particle;      ///< Depth-faded smoke.
        std::uint64_t frame = UINT64_MAX;           ///< Only active for the scene that supplied the camera.
        View active = {};                           ///< Current frame parameters.
        Parameters uniforms = {};                   ///< Copied with each modified draw.
        std::vector<std::uint32_t> streams;         ///< Physical streams drawn by the water pass this frame.
    };
}
